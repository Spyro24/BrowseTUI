#include "wasm/wasm.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <utility>

namespace btui::wasm {
namespace {

struct Ctx {
  const Module& mod;
  std::vector<uint32_t> func_types;  // imported + defined type indices
  std::vector<TableType> tables;
  std::vector<MemoryType> memories;
  std::vector<GlobalType> globals;
  std::vector<uint32_t> tag_types;  // imported + defined tag function type indices
  uint32_t imported_globals = 0;
  mutable std::string err;

  bool fail(const std::string& msg) const {
    if (err.empty()) err = msg;
    return false;
  }
};

bool const_expr_value(const Ctx& ctx, const std::vector<Instr>& expr, ValType& out) {
  if (expr.size() != 1) {
    ctx.fail("constant expression must contain exactly one instruction");
    return false;
  }
  const Instr& ins = expr[0];
  switch (ins.op) {
    case Op::I32Const: out = ValType::I32; return true;
    case Op::I64Const: out = ValType::I64; return true;
    case Op::F32Const: out = ValType::F32; return true;
    case Op::F64Const: out = ValType::F64; return true;
    case Op::RefNull: out = ins.val; return true;
    case Op::RefFunc:
      if (ins.a >= ctx.func_types.size()) {
        ctx.fail("ref.func function index out of range in constant expression");
        return false;
      }
      out = ValType::FuncRef;
      return true;
    case Op::GlobalGet: {
      if (ins.a >= ctx.imported_globals) {
        ctx.fail("global.get in constant expression must reference an imported global");
        return false;
      }
      if (ctx.globals[ins.a].mut) {
        ctx.fail("global.get in constant expression must reference an immutable global");
        return false;
      }
      out = ctx.globals[ins.a].type;
      return true;
    }
    default:
      ctx.fail("constant expression required");
      return false;
  }
}

bool check_const_i32(const Ctx& ctx, const std::vector<Instr>& expr, const char* what) {
  ValType t = ValType::Void;
  if (!const_expr_value(ctx, expr, t)) return false;
  if (t != ValType::I32) {
    ctx.fail(std::string(what) + " expression must be i32");
    return false;
  }
  return true;
}

bool limits_ok(const Ctx& ctx, const Limits& l, uint64_t max_limit, const char* what) {
  if (l.min > max_limit) {
    ctx.fail(std::string(what) + " minimum is too large");
    return false;
  }
  if (l.has_max && (l.max > max_limit || l.max < l.min)) {
    ctx.fail(std::string(what) + " maximum is invalid");
    return false;
  }
  return true;
}

struct Frame {
  Op op = Op::Block;
  std::vector<ValType> start;
  std::vector<ValType> end;
  size_t height = 0;
  bool unreachable = false;
  bool has_else = false;
  bool in_catch = false;
  bool has_catch = false;
  bool has_catch_all = false;
};

class BodyValidator {
 public:
  BodyValidator(const Ctx& ctx, const std::vector<ValType>& locals, const std::vector<ValType>& results)
      : ctx_(ctx), locals_(locals) {
    Frame fn;
    fn.op = Op::Block;
    fn.end = results;
    fn.height = 0;
    frames_.push_back(std::move(fn));
  }

  bool run(const std::vector<Instr>& code) {
    for (size_t i = 0; i < code.size(); ++i) {
      if (!step(code[i])) return false;
    }
    if (frames_.size() != 1) {
      ctx_.fail("unexpected end of function body");
      return false;
    }
    Frame& fn = frames_.back();
    if (!pop_vals(fn.end)) return false;
    if (stack_.size() != fn.height) {
      ctx_.fail("type mismatch at end of function");
      return false;
    }
    return true;
  }

 private:
  Frame& frame() { return frames_.back(); }

  bool push_val(ValType t) {
    stack_.push_back(t);
    return true;
  }
  bool push_vals(const std::vector<ValType>& ts) {
    for (ValType t : ts) stack_.push_back(t);
    return true;
  }
  bool pop_any(ValType& out) {
    Frame& f = frame();
    if (stack_.size() == f.height && f.unreachable) {
      out = ValType::Void;
      return true;
    }
    if (stack_.size() <= f.height) {
      ctx_.fail("type mismatch: operand stack underflow");
      return false;
    }
    out = stack_.back();
    stack_.pop_back();
    return true;
  }
  bool pop_expect(ValType expected) {
    ValType got = ValType::Void;
    if (!pop_any(got)) return false;
    if (got == ValType::Void) return true;  // polymorphic stack
    if (expected == ValType::Void) return true;
    if (got != expected) {
      ctx_.fail("type mismatch: expected value type does not match");
      return false;
    }
    return true;
  }
  bool pop_vals(const std::vector<ValType>& ts) {
    for (auto it = ts.rbegin(); it != ts.rend(); ++it) {
      if (!pop_expect(*it)) return false;
    }
    return true;
  }
  void mark_unreachable() {
    Frame& f = frame();
    stack_.resize(f.height);
    f.unreachable = true;
  }

  bool block_sig(const Instr& ins, std::vector<ValType>& in, std::vector<ValType>& out) {
    in.clear();
    out.clear();
    if (ins.type_index != kNoIndex) {
      if (ins.type_index >= ctx_.mod.types.size()) {
        ctx_.fail("block type index out of range");
        return false;
      }
      const FuncType& ft = ctx_.mod.types[ins.type_index];
      in = ft.params;
      out = ft.results;
      return true;
    }
    if (ins.val != ValType::Void) out.push_back(ins.val);
    return true;
  }

  bool target_frame(uint32_t depth, size_t& idx) {
    if (depth >= frames_.size()) {
      ctx_.fail("unknown label");
      return false;
    }
    idx = frames_.size() - 1 - depth;
    return true;
  }
  const std::vector<ValType>& label_types(size_t idx) const {
    const Frame& f = frames_[idx];
    return f.op == Op::Loop ? f.start : f.end;
  }

  bool numeric_sig(const Instr& ins, int& arity, ValType& in1, ValType& in2, ValType& out) {
    const uint16_t op = static_cast<uint16_t>(ins.op);
    arity = 0;
    in1 = in2 = out = ValType::Void;
    if (op == 0x45) { arity = 1; in1 = ValType::I32; out = ValType::I32; return true; }
    if (op >= 0x46 && op <= 0x4F) { arity = 2; in1 = in2 = ValType::I32; out = ValType::I32; return true; }
    if (op == 0x50) { arity = 1; in1 = ValType::I64; out = ValType::I32; return true; }
    if (op >= 0x51 && op <= 0x5A) { arity = 2; in1 = in2 = ValType::I64; out = ValType::I32; return true; }
    if (op >= 0x5B && op <= 0x60) { arity = 2; in1 = in2 = ValType::F32; out = ValType::I32; return true; }
    if (op >= 0x61 && op <= 0x66) { arity = 2; in1 = in2 = ValType::F64; out = ValType::I32; return true; }
    if (op >= 0x67 && op <= 0x69) { arity = 1; in1 = ValType::I32; out = ValType::I32; return true; }
    if (op >= 0x6A && op <= 0x78) { arity = 2; in1 = in2 = ValType::I32; out = ValType::I32; return true; }
    if (op >= 0x79 && op <= 0x7B) { arity = 1; in1 = ValType::I64; out = ValType::I64; return true; }
    if (op >= 0x7C && op <= 0x8A) { arity = 2; in1 = in2 = ValType::I64; out = ValType::I64; return true; }
    if (op >= 0x8B && op <= 0x91) { arity = 1; in1 = ValType::F32; out = ValType::F32; return true; }
    if (op >= 0x92 && op <= 0x98) { arity = 2; in1 = in2 = ValType::F32; out = ValType::F32; return true; }
    if (op >= 0x99 && op <= 0x9F) { arity = 1; in1 = ValType::F64; out = ValType::F64; return true; }
    if (op >= 0xA0 && op <= 0xA6) { arity = 2; in1 = in2 = ValType::F64; out = ValType::F64; return true; }
    switch (op) {
      case 0xA7: arity = 1; in1 = ValType::I64; out = ValType::I32; return true;
      case 0xA8: case 0xA9: arity = 1; in1 = ValType::F32; out = ValType::I32; return true;
      case 0xAA: case 0xAB: arity = 1; in1 = ValType::F64; out = ValType::I32; return true;
      case 0xAC: case 0xAD: arity = 1; in1 = ValType::I32; out = ValType::I64; return true;
      case 0xAE: case 0xAF: arity = 1; in1 = ValType::F32; out = ValType::I64; return true;
      case 0xB0: case 0xB1: arity = 1; in1 = ValType::F64; out = ValType::I64; return true;
      case 0xB2: case 0xB3: arity = 1; in1 = ValType::I32; out = ValType::F32; return true;
      case 0xB4: case 0xB5: arity = 1; in1 = ValType::I64; out = ValType::F32; return true;
      case 0xB6: arity = 1; in1 = ValType::F64; out = ValType::F32; return true;
      case 0xB7: case 0xB8: arity = 1; in1 = ValType::I32; out = ValType::F64; return true;
      case 0xB9: case 0xBA: arity = 1; in1 = ValType::I64; out = ValType::F64; return true;
      case 0xBB: arity = 1; in1 = ValType::F32; out = ValType::F64; return true;
      case 0xBC: arity = 1; in1 = ValType::F32; out = ValType::I32; return true;
      case 0xBD: arity = 1; in1 = ValType::F64; out = ValType::I64; return true;
      case 0xBE: arity = 1; in1 = ValType::I32; out = ValType::F32; return true;
      case 0xBF: arity = 1; in1 = ValType::I64; out = ValType::F64; return true;
      case 0xC0: case 0xC1: arity = 1; in1 = ValType::I32; out = ValType::I32; return true;
      case 0xC2: case 0xC3: case 0xC4: arity = 1; in1 = ValType::I64; out = ValType::I64; return true;
      case 0xFC00: case 0xFC01: arity = 1; in1 = ValType::F32; out = ValType::I32; return true;
      case 0xFC02: case 0xFC03: arity = 1; in1 = ValType::F64; out = ValType::I32; return true;
      case 0xFC04: case 0xFC05: arity = 1; in1 = ValType::F32; out = ValType::I64; return true;
      case 0xFC06: case 0xFC07: arity = 1; in1 = ValType::F64; out = ValType::I64; return true;
      default: return false;
    }
  }

  bool load_sig(Op op, ValType& out, uint32_t& natural_align, uint32_t& size) {
    natural_align = 0;
    size = 0;
    switch (op) {
      case Op::I32Load: out = ValType::I32; natural_align = 2; size = 4; return true;
      case Op::I64Load: out = ValType::I64; natural_align = 3; size = 8; return true;
      case Op::F32Load: out = ValType::F32; natural_align = 2; size = 4; return true;
      case Op::F64Load: out = ValType::F64; natural_align = 3; size = 8; return true;
      case Op::I32Load8S: case Op::I32Load8U: out = ValType::I32; natural_align = 0; size = 1; return true;
      case Op::I32Load16S: case Op::I32Load16U: out = ValType::I32; natural_align = 1; size = 2; return true;
      case Op::I64Load8S: case Op::I64Load8U: out = ValType::I64; natural_align = 0; size = 1; return true;
      case Op::I64Load16S: case Op::I64Load16U: out = ValType::I64; natural_align = 1; size = 2; return true;
      case Op::I64Load32S: case Op::I64Load32U: out = ValType::I64; natural_align = 2; size = 4; return true;
      default: return false;
    }
  }

  bool store_sig(Op op, ValType& val, uint32_t& natural_align, uint32_t& size) {
    natural_align = 0;
    size = 0;
    switch (op) {
      case Op::I32Store: val = ValType::I32; natural_align = 2; size = 4; return true;
      case Op::I64Store: val = ValType::I64; natural_align = 3; size = 8; return true;
      case Op::F32Store: val = ValType::F32; natural_align = 2; size = 4; return true;
      case Op::F64Store: val = ValType::F64; natural_align = 3; size = 8; return true;
      case Op::I32Store8: val = ValType::I32; natural_align = 0; size = 1; return true;
      case Op::I32Store16: val = ValType::I32; natural_align = 1; size = 2; return true;
      case Op::I64Store8: val = ValType::I64; natural_align = 0; size = 1; return true;
      case Op::I64Store16: val = ValType::I64; natural_align = 1; size = 2; return true;
      case Op::I64Store32: val = ValType::I64; natural_align = 2; size = 4; return true;
      default: return false;
    }
  }

  bool memarg_ok(const Instr& ins, uint32_t natural_align) {
    if (ins.b >= ctx_.memories.size()) {
      ctx_.fail("unknown memory");
      return false;
    }
    if (ins.a > natural_align) {
      ctx_.fail("alignment must not be larger than natural");
      return false;
    }
    return true;
  }

  bool step(const Instr& ins) {
    const Op op = ins.op;
    switch (op) {
      case Op::Unreachable:
        mark_unreachable();
        return true;
      case Op::Nop:
        return true;
      case Op::Block:
      case Op::Loop:
      case Op::If:
      case Op::Try: {
        std::vector<ValType> in, out;
        if (!block_sig(ins, in, out)) return false;
        if (op == Op::If) {
          if (!pop_expect(ValType::I32)) return false;
        }
        if (!pop_vals(in)) return false;
        Frame f;
        f.op = op;
        f.start = in;
        f.end = out;
        f.height = stack_.size();
        frames_.push_back(std::move(f));
        push_vals(in);
        return true;
      }
      case Op::Catch:
      case Op::CatchAll: {
        if (frames_.size() <= 1 || frame().op != Op::Try) {
          ctx_.fail("catch without matching try");
          return false;
        }
        Frame& f = frame();
        if (f.has_catch_all) {
          ctx_.fail("catch after catch_all");
          return false;
        }
        if (!pop_vals(f.end)) return false;
        if (stack_.size() != f.height) {
          ctx_.fail("type mismatch at catch");
          return false;
        }
        if (op == Op::Catch) {
          if (ins.a >= ctx_.tag_types.size()) {
            ctx_.fail("unknown tag");
            return false;
          }
          const FuncType& tt = ctx_.mod.types[ctx_.tag_types[ins.a]];
          if (!tt.results.empty()) {
            ctx_.fail("tag type must not have results");
            return false;
          }
          push_vals(tt.params);
        } else {
          f.has_catch_all = true;
        }
        f.unreachable = false;
        f.has_catch = true;
        f.in_catch = true;
        return true;
      }
      case Op::Throw: {
        if (ins.a >= ctx_.tag_types.size()) {
          ctx_.fail("unknown tag");
          return false;
        }
        const FuncType& tt = ctx_.mod.types[ctx_.tag_types[ins.a]];
        if (!tt.results.empty()) {
          ctx_.fail("tag type must not have results");
          return false;
        }
        if (!pop_vals(tt.params)) return false;
        mark_unreachable();
        return true;
      }
      case Op::Rethrow: {
        size_t idx = 0;
        if (!target_frame(ins.a, idx)) return false;
        if (frames_[idx].op != Op::Try || !frames_[idx].in_catch) {
          ctx_.fail("rethrow target must be a catch block label");
          return false;
        }
        mark_unreachable();
        return true;
      }
      case Op::Delegate: {
        if (frames_.size() <= 1 || frame().op != Op::Try) {
          ctx_.fail("delegate without matching try");
          return false;
        }
        Frame& f = frame();
        if (f.has_catch || f.in_catch) {
          ctx_.fail("delegate cannot follow catch");
          return false;
        }
        if (!pop_vals(f.end)) return false;
        if (stack_.size() != f.height) {
          ctx_.fail("type mismatch at delegate");
          return false;
        }
        frames_.pop_back();
        if (ins.a >= frames_.size()) {
          ctx_.fail("unknown label in delegate");
          return false;
        }
        push_vals(f.end);
        return true;
      }
      case Op::Else: {
        if (frames_.size() <= 1 || frame().op != Op::If) {
          ctx_.fail("else without matching if");
          return false;
        }
        Frame& f = frame();
        if (!pop_vals(f.end)) return false;
        if (stack_.size() != f.height) {
          ctx_.fail("type mismatch at else");
          return false;
        }
        f.op = Op::Block;
        f.unreachable = false;
        f.has_else = true;
        push_vals(f.start);
        return true;
      }
      case Op::End: {
        if (frames_.size() <= 1) {
          ctx_.fail("unexpected end");
          return false;
        }
        Frame& cur = frames_.back();
        if (!pop_vals(cur.end)) return false;
        if (stack_.size() != cur.height) {
          ctx_.fail("type mismatch at end of block");
          return false;
        }
        if (cur.op == Op::If && !cur.has_else) {
          if (cur.start != cur.end) {
            ctx_.fail("if without else must have matching parameter and result types");
            return false;
          }
        }
        if (cur.op == Op::Try && !cur.has_catch) {
          ctx_.fail("try without catch or delegate");
          return false;
        }
        Frame f = std::move(frames_.back());
        frames_.pop_back();
        push_vals(f.end);
        return true;
      }
      case Op::Br: {
        size_t idx = 0;
        if (!target_frame(ins.a, idx)) return false;
        if (!pop_vals(label_types(idx))) return false;
        mark_unreachable();
        return true;
      }
      case Op::BrIf: {
        size_t idx = 0;
        if (!target_frame(ins.a, idx)) return false;
        if (!pop_expect(ValType::I32)) return false;
        const std::vector<ValType> lt = label_types(idx);
        if (!pop_vals(lt)) return false;
        push_vals(lt);
        return true;
      }
      case Op::BrTable: {
        size_t def = 0;
        if (!target_frame(ins.b, def)) return false;
        const std::vector<ValType> def_types = label_types(def);
        for (uint32_t depth : ins.labels) {
          size_t idx = 0;
          if (!target_frame(depth, idx)) return false;
          if (label_types(idx) != def_types) {
            ctx_.fail("br_table labels have inconsistent types");
            return false;
          }
        }
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_vals(def_types)) return false;
        mark_unreachable();
        return true;
      }
      case Op::Return: {
        if (!pop_vals(label_types(0))) return false;
        mark_unreachable();
        return true;
      }
      case Op::Call: {
        if (ins.a >= ctx_.func_types.size()) {
          ctx_.fail("unknown function");
          return false;
        }
        const FuncType& ft = ctx_.mod.types[ctx_.func_types[ins.a]];
        if (!pop_vals(ft.params)) return false;
        push_vals(ft.results);
        return true;
      }
      case Op::CallIndirect: {
        if (ins.b >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (ctx_.tables[ins.b].elem != ValType::FuncRef) {
          ctx_.fail("call_indirect table must have funcref element type");
          return false;
        }
        if (ins.a >= ctx_.mod.types.size()) {
          ctx_.fail("unknown type");
          return false;
        }
        const FuncType& ft = ctx_.mod.types[ins.a];
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_vals(ft.params)) return false;
        push_vals(ft.results);
        return true;
      }
      case Op::ReturnCall: {
        if (ins.a >= ctx_.func_types.size()) {
          ctx_.fail("unknown function");
          return false;
        }
        const FuncType& ft = ctx_.mod.types[ctx_.func_types[ins.a]];
        if (ft.results != frames_.front().end) {
          ctx_.fail("return_call result types do not match caller");
          return false;
        }
        if (!pop_vals(ft.params)) return false;
        mark_unreachable();
        return true;
      }
      case Op::ReturnCallIndirect: {
        if (ins.b >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (ctx_.tables[ins.b].elem != ValType::FuncRef) {
          ctx_.fail("return_call_indirect table must have funcref element type");
          return false;
        }
        if (ins.a >= ctx_.mod.types.size()) {
          ctx_.fail("unknown type");
          return false;
        }
        const FuncType& ft = ctx_.mod.types[ins.a];
        if (ft.results != frames_.front().end) {
          ctx_.fail("return_call_indirect result types do not match caller");
          return false;
        }
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_vals(ft.params)) return false;
        mark_unreachable();
        return true;
      }
      case Op::Drop: {
        ValType t = ValType::Void;
        return pop_any(t);
      }
      case Op::Select: {
        if (!pop_expect(ValType::I32)) return false;
        ValType a = ValType::Void, b = ValType::Void;
        if (!pop_any(a) || !pop_any(b)) return false;
        if (a != ValType::Void && b != ValType::Void && a != b) {
          ctx_.fail("type mismatch in select");
          return false;
        }
        const ValType t = a != ValType::Void ? a : b;
        if (t != ValType::Void && !is_num(t)) {
          ctx_.fail("select without type only supports numeric types");
          return false;
        }
        return push_val(t);
      }
      case Op::SelectT: {
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_expect(ins.val) || !pop_expect(ins.val)) return false;
        return push_val(ins.val);
      }
      case Op::LocalGet: {
        if (ins.a >= locals_.size()) {
          ctx_.fail("unknown local");
          return false;
        }
        return push_val(locals_[ins.a]);
      }
      case Op::LocalSet: {
        if (ins.a >= locals_.size()) {
          ctx_.fail("unknown local");
          return false;
        }
        return pop_expect(locals_[ins.a]);
      }
      case Op::LocalTee: {
        if (ins.a >= locals_.size()) {
          ctx_.fail("unknown local");
          return false;
        }
        return pop_expect(locals_[ins.a]) && push_val(locals_[ins.a]);
      }
      case Op::GlobalGet: {
        if (ins.a >= ctx_.globals.size()) {
          ctx_.fail("unknown global");
          return false;
        }
        return push_val(ctx_.globals[ins.a].type);
      }
      case Op::GlobalSet: {
        if (ins.a >= ctx_.globals.size()) {
          ctx_.fail("unknown global");
          return false;
        }
        if (!ctx_.globals[ins.a].mut) {
          ctx_.fail("global is immutable");
          return false;
        }
        return pop_expect(ctx_.globals[ins.a].type);
      }
      case Op::TableGet: {
        if (ins.a >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (!pop_expect(ValType::I32)) return false;
        return push_val(ctx_.tables[ins.a].elem);
      }
      case Op::TableSet: {
        if (ins.a >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (!pop_expect(ctx_.tables[ins.a].elem)) return false;
        return pop_expect(ValType::I32);
      }
      case Op::I32Const: return push_val(ValType::I32);
      case Op::I64Const: return push_val(ValType::I64);
      case Op::F32Const: return push_val(ValType::F32);
      case Op::F64Const: return push_val(ValType::F64);
      case Op::MemorySize: {
        if (ins.a >= ctx_.memories.size()) {
          ctx_.fail("unknown memory");
          return false;
        }
        return push_val(ValType::I32);
      }
      case Op::MemoryGrow: {
        if (ins.a >= ctx_.memories.size()) {
          ctx_.fail("unknown memory");
          return false;
        }
        if (!pop_expect(ValType::I32)) return false;
        return push_val(ValType::I32);
      }
      case Op::RefNull: return push_val(ins.val);
      case Op::RefIsNull: {
        ValType t = ValType::Void;
        if (!pop_any(t)) return false;
        if (t != ValType::Void && !is_ref(t)) {
          ctx_.fail("ref.is_null requires a reference type");
          return false;
        }
        return push_val(ValType::I32);
      }
      case Op::RefFunc: {
        if (ins.a >= ctx_.func_types.size()) {
          ctx_.fail("unknown function");
          return false;
        }
        return push_val(ValType::FuncRef);
      }
      case Op::MemoryInit: {
        if (ins.a >= ctx_.mod.data.size()) {
          ctx_.fail("unknown data segment");
          return false;
        }
        if (ins.b >= ctx_.memories.size()) {
          ctx_.fail("unknown memory");
          return false;
        }
        if (ctx_.mod.has_data_count && ctx_.mod.data_count != ctx_.mod.data.size()) {
          ctx_.fail("data count segment does not match data section");
          return false;
        }
        if (!pop_expect(ValType::I32) || !pop_expect(ValType::I32) || !pop_expect(ValType::I32)) return false;
        return true;
      }
      case Op::DataDrop: {
        if (ins.a >= ctx_.mod.data.size()) {
          ctx_.fail("unknown data segment");
          return false;
        }
        return true;
      }
      case Op::MemoryCopy: {
        if (ins.a >= ctx_.memories.size() || ins.b >= ctx_.memories.size()) {
          ctx_.fail("unknown memory");
          return false;
        }
        if (!pop_expect(ValType::I32) || !pop_expect(ValType::I32) || !pop_expect(ValType::I32)) return false;
        return true;
      }
      case Op::MemoryFill: {
        if (ins.a >= ctx_.memories.size()) {
          ctx_.fail("unknown memory");
          return false;
        }
        if (!pop_expect(ValType::I32) || !pop_expect(ValType::I32) || !pop_expect(ValType::I32)) return false;
        return true;
      }
      case Op::TableInit: {
        if (ins.a >= ctx_.mod.elems.size()) {
          ctx_.fail("unknown element segment");
          return false;
        }
        if (ins.b >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (ctx_.tables[ins.b].elem != ctx_.mod.elems[ins.a].ref_type) {
          ctx_.fail("table and element segment types do not match");
          return false;
        }
        if (!pop_expect(ValType::I32) || !pop_expect(ValType::I32) || !pop_expect(ValType::I32)) return false;
        return true;
      }
      case Op::ElemDrop: {
        if (ins.a >= ctx_.mod.elems.size()) {
          ctx_.fail("unknown element segment");
          return false;
        }
        return true;
      }
      case Op::TableCopy: {
        if (ins.a >= ctx_.tables.size() || ins.b >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (ctx_.tables[ins.a].elem != ctx_.tables[ins.b].elem) {
          ctx_.fail("table copy types do not match");
          return false;
        }
        if (!pop_expect(ValType::I32) || !pop_expect(ValType::I32) || !pop_expect(ValType::I32)) return false;
        return true;
      }
      case Op::TableGrow: {
        if (ins.a >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_expect(ctx_.tables[ins.a].elem)) return false;
        return push_val(ValType::I32);
      }
      case Op::TableSize: {
        if (ins.a >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        return push_val(ValType::I32);
      }
      case Op::TableFill: {
        if (ins.a >= ctx_.tables.size()) {
          ctx_.fail("unknown table");
          return false;
        }
        if (!pop_expect(ValType::I32)) return false;
        if (!pop_expect(ctx_.tables[ins.a].elem)) return false;
        return pop_expect(ValType::I32);
      }
      default: {
        ValType out = ValType::Void;
        uint32_t natural_align = 0, size = 0;
        if (load_sig(op, out, natural_align, size)) {
          if (!memarg_ok(ins, natural_align)) return false;
          if (!pop_expect(ValType::I32)) return false;
          return push_val(out);
        }
        ValType val = ValType::Void;
        if (store_sig(op, val, natural_align, size)) {
          if (!memarg_ok(ins, natural_align)) return false;
          if (!pop_expect(val)) return false;
          return pop_expect(ValType::I32);
        }
        int arity = 0;
        ValType in1 = ValType::Void, in2 = ValType::Void;
        if (numeric_sig(ins, arity, in1, in2, out)) {
          if (arity == 1) {
            if (!pop_expect(in1)) return false;
          } else {
            if (!pop_expect(in2)) return false;
            if (!pop_expect(in1)) return false;
          }
          return push_val(out);
        }
        ctx_.fail("illegal or unsupported instruction in function body");
        return false;
      }
    }
  }

  const Ctx& ctx_;
  const std::vector<ValType>& locals_;
  std::vector<ValType> stack_;
  std::vector<Frame> frames_;
};

bool build_ctx(const Module& mod, Ctx& ctx) {
  ctx.func_types.clear();
  ctx.tables.clear();
  ctx.memories.clear();
  ctx.globals.clear();
  ctx.tag_types.clear();
  ctx.imported_globals = 0;
  for (const Import& imp : mod.imports) {
    switch (imp.kind) {
      case 0:
        if (imp.type_index >= mod.types.size()) return ctx.fail("function import type index out of range");
        ctx.func_types.push_back(imp.type_index);
        break;
      case 1:
        if (!is_ref(imp.table.elem)) return ctx.fail("invalid table element type");
        if (!limits_ok(ctx, imp.table.limits, 0xFFFFFFFFull, "table")) return false;
        ctx.tables.push_back(imp.table);
        break;
      case 2:
        if (!limits_ok(ctx, imp.memory.limits, 65536, "memory")) return false;
        ctx.memories.push_back(imp.memory);
        break;
      case 3:
        if (!is_num(imp.global.type) && !is_ref(imp.global.type)) return ctx.fail("invalid global type");
        ctx.globals.push_back(imp.global);
        ++ctx.imported_globals;
        break;
      case 4:
        if (imp.type_index >= mod.types.size()) return ctx.fail("tag import type index out of range");
        if (!mod.types[imp.type_index].results.empty()) return ctx.fail("tag type must not have results");
        ctx.tag_types.push_back(imp.type_index);
        break;
      default:
        return ctx.fail("invalid import kind");
    }
  }
  for (uint32_t ti : mod.func_types) {
    if (ti >= mod.types.size()) return ctx.fail("function type index out of range");
    ctx.func_types.push_back(ti);
  }
  for (const TableType& t : mod.tables) {
    if (!is_ref(t.elem)) return ctx.fail("invalid table element type");
    if (!limits_ok(ctx, t.limits, 0x40400000ull, "table")) return false;
    ctx.tables.push_back(t);
  }
  for (const MemoryType& m : mod.memories) {
    if (!limits_ok(ctx, m.limits, 65536, "memory")) return false;
    ctx.memories.push_back(m);
  }
  for (const GlobalDef& g : mod.globals) {
    if (!is_num(g.type.type) && !is_ref(g.type.type)) return ctx.fail("invalid global type");
    ctx.globals.push_back(g.type);
  }
  for (uint32_t ti : mod.tags) {
    if (ti >= mod.types.size()) return ctx.fail("tag type index out of range");
    if (!mod.types[ti].results.empty()) return ctx.fail("tag type must not have results");
    ctx.tag_types.push_back(ti);
  }
  return true;
}

}  // namespace

bool validate(const Module& mod, std::string& err) {
  err.clear();
  Ctx ctx{mod, {}, {}, {}, {}, {}, 0, {}};
  if (!build_ctx(mod, ctx)) {
    err = ctx.err;
    return false;
  }
  // Global initialisers may only refer to imported globals.
  Ctx init_ctx = ctx;
  init_ctx.globals.resize(init_ctx.imported_globals);
  for (const GlobalDef& g : mod.globals) {
    ValType t = ValType::Void;
    if (!const_expr_value(init_ctx, g.init, t)) {
      err = init_ctx.err;
      return false;
    }
    if (t != g.type.type) {
      err = "global initialiser type mismatch";
      return false;
    }
  }
  // Export names must be unique and indices in range.
  std::set<std::string> names;
  for (const Export& e : mod.exports) {
    if (!names.insert(e.name).second) {
      err = "duplicate export name";
      return false;
    }
    bool ok = false;
    switch (e.kind) {
      case 0: ok = e.index < ctx.func_types.size(); break;
      case 1: ok = e.index < ctx.tables.size(); break;
      case 2: ok = e.index < ctx.memories.size(); break;
      case 3: ok = e.index < ctx.globals.size(); break;
      case 4: ok = e.index < ctx.tag_types.size(); break;
      default: ok = false; break;
    }
    if (!ok) {
      err = "export index out of range";
      return false;
    }
  }
  if (mod.has_start) {
    if (mod.start >= ctx.func_types.size()) {
      err = "start function index out of range";
      return false;
    }
    const FuncType& ft = mod.types[ctx.func_types[mod.start]];
    if (!ft.params.empty() || !ft.results.empty()) {
      err = "start function must have type [] -> []";
      return false;
    }
  }
  for (const ElemSegment& seg : mod.elems) {
    if (!is_ref(seg.ref_type)) {
      err = "invalid element segment type";
      return false;
    }
    if (!seg.passive && !seg.declarative) {
      if (seg.table_index >= ctx.tables.size()) {
        err = "unknown table in element segment";
        return false;
      }
      if (ctx.tables[seg.table_index].elem != seg.ref_type) {
        err = "element segment type does not match table";
        return false;
      }
      if (!check_const_i32(ctx, seg.offset, "element offset")) {
        err = ctx.err;
        return false;
      }
    }
    for (const auto& expr : seg.init) {
      ValType t = ValType::Void;
      if (!const_expr_value(ctx, expr, t)) {
        err = ctx.err;
        return false;
      }
      if (t != seg.ref_type) {
        err = "element segment initialiser type mismatch";
        return false;
      }
    }
  }
  if (mod.has_data_count && mod.data_count != mod.data.size()) {
    err = "data count and data section have inconsistent lengths";
    return false;
  }
  for (const DataSegment& seg : mod.data) {
    if (!seg.passive) {
      if (seg.memory_index >= ctx.memories.size()) {
        err = "unknown memory in data segment";
        return false;
      }
      if (!check_const_i32(ctx, seg.offset, "data offset")) {
        err = ctx.err;
        return false;
      }
    }
  }
  for (uint32_t i = 0; i < mod.func_types.size(); ++i) {
    const FuncType& ft = mod.types[mod.func_types[i]];
    std::vector<ValType> locals = ft.params;
    locals.insert(locals.end(), mod.codes[i].locals.begin(), mod.codes[i].locals.end());
    BodyValidator bv(ctx, locals, ft.results);
    if (!bv.run(mod.codes[i].code)) {
      err = "function " + std::to_string(i) + ": " + ctx.err;
      return false;
    }
  }
  return true;
}

bool decode_and_validate(std::string_view bytes, Module& out, std::string& err) {
  if (!decode(bytes, out, err)) return false;
  return validate(out, err);
}

}  // namespace btui::wasm
