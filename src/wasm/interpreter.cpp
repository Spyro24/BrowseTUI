#include "wasm/wasm.hpp"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace btui::wasm {
namespace {

struct Trap {
  std::string msg;
};

[[noreturn]] void trap(std::string msg) { throw Trap{std::move(msg)}; }

uint32_t shift32(uint32_t s) { return s & 31u; }
uint32_t shift64(uint64_t s) { return static_cast<uint32_t>(s & 63u); }

double wasm_fmin(double a, double b) {
  if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<double>::quiet_NaN();
  if (a == 0.0 && b == 0.0) return (std::signbit(a) || std::signbit(b)) ? -0.0 : 0.0;
  return a < b ? a : b;
}
double wasm_fmax(double a, double b) {
  if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<double>::quiet_NaN();
  if (a == 0.0 && b == 0.0) return (std::signbit(a) && std::signbit(b)) ? -0.0 : 0.0;
  return a > b ? a : b;
}
float wasm_fminf(float a, float b) {
  if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
  if (a == 0.0f && b == 0.0f) return (std::signbit(a) || std::signbit(b)) ? -0.0f : 0.0f;
  return a < b ? a : b;
}
float wasm_fmaxf(float a, float b) {
  if (std::isnan(a) || std::isnan(b)) return std::numeric_limits<float>::quiet_NaN();
  if (a == 0.0f && b == 0.0f) return (std::signbit(a) && std::signbit(b)) ? -0.0f : 0.0f;
  return a > b ? a : b;
}

int32_t trunc_to_i32_s(double x) {
  if (std::isnan(x) || std::isinf(x)) trap("invalid conversion to integer");
  const double t = std::trunc(x);
  if (t < -2147483648.0 || t > 2147483647.0) trap("integer overflow");
  return static_cast<int32_t>(t);
}
uint32_t trunc_to_i32_u(double x) {
  if (std::isnan(x) || std::isinf(x)) trap("invalid conversion to integer");
  const double t = std::trunc(x);
  if (t < 0.0 || t > 4294967295.0) trap("integer overflow");
  return static_cast<uint32_t>(t);
}
int64_t trunc_to_i64_s(double x) {
  if (std::isnan(x) || std::isinf(x)) trap("invalid conversion to integer");
  const double t = std::trunc(x);
  if (t < -9223372036854775808.0 || t >= 9223372036854775808.0) trap("integer overflow");
  return static_cast<int64_t>(t);
}
uint64_t trunc_to_i64_u(double x) {
  if (std::isnan(x) || std::isinf(x)) trap("invalid conversion to integer");
  const double t = std::trunc(x);
  if (t < 0.0 || t >= 18446744073709551616.0) trap("integer overflow");
  return static_cast<uint64_t>(t);
}
int32_t trunc_sat_i32_s(double x) {
  if (std::isnan(x)) return 0;
  const double t = std::trunc(x);
  if (t <= -2147483648.0) return std::numeric_limits<int32_t>::min();
  if (t >= 2147483647.0) return std::numeric_limits<int32_t>::max();
  return static_cast<int32_t>(t);
}
uint32_t trunc_sat_i32_u(double x) {
  if (std::isnan(x)) return 0;
  const double t = std::trunc(x);
  if (t <= 0.0) return 0;
  if (t >= 4294967295.0) return std::numeric_limits<uint32_t>::max();
  return static_cast<uint32_t>(t);
}
int64_t trunc_sat_i64_s(double x) {
  if (std::isnan(x)) return 0;
  const double t = std::trunc(x);
  if (t <= -9223372036854775808.0) return std::numeric_limits<int64_t>::min();
  if (t >= 9223372036854775808.0) return std::numeric_limits<int64_t>::max();
  return static_cast<int64_t>(t);
}
uint64_t trunc_sat_i64_u(double x) {
  if (std::isnan(x)) return 0;
  const double t = std::trunc(x);
  if (t <= 0.0) return 0;
  if (t >= 18446744073709551616.0) return std::numeric_limits<uint64_t>::max();
  return static_cast<uint64_t>(t);
}

uint64_t eval_const_ref(const Module& mod, const std::vector<Instr>& expr) {
  if (expr.empty()) return kNoIndex;
  const Instr& ins = expr[0];
  switch (ins.op) {
    case Op::RefFunc:
      return ins.a;
    case Op::RefNull:
      return kNoIndex;
    case Op::GlobalGet:
      if (ins.a < mod.imports.size()) return 0;
      return kNoIndex;
    default:
      return kNoIndex;
  }
}

bool const_expr_value(const Module& mod, const std::vector<Instr>& expr, Value& out,
                      std::string& err) {
  if (expr.size() != 1) {
    err = "malformed constant expression";
    return false;
  }
  const Instr& ins = expr[0];
  switch (ins.op) {
    case Op::I32Const:
      out = Value::i32(static_cast<int32_t>(static_cast<uint32_t>(ins.imm)));
      return true;
    case Op::I64Const:
      out = Value::i64(static_cast<int64_t>(ins.imm));
      return true;
    case Op::F32Const: {
      Value v;
      v.type = ValType::F32;
      v.bits = static_cast<uint32_t>(ins.imm);
      out = v;
      return true;
    }
    case Op::F64Const: {
      Value v;
      v.type = ValType::F64;
      v.bits = ins.imm;
      out = v;
      return true;
    }
    case Op::RefNull:
      out = Value::ref(ins.val, kNoIndex);
      return true;
    case Op::RefFunc:
      out = Value::ref(ValType::FuncRef, ins.a);
      return true;
    default:
      (void)mod;
      err = "unsupported constant expression";
      return false;
  }
}

struct Label {
  enum class Kind : uint8_t { Function, Block, Loop, If };
  Kind kind = Kind::Block;
  uint32_t start_pc = 0;
  uint32_t end_pc = 0;
  size_t stack_height = 0;
  uint32_t arity = 0;
};

struct Exec {
  Instance& inst;
  const Module& mod;
  std::string& err;
  const FuncBody& body;
  const FuncType& type;
  std::vector<Value>& stack;
  std::vector<Label>& labels;
  uint32_t result_count = 0;

  Value pop() {
    if (stack.empty()) trap("operand stack underflow");
    Value v = stack.back();
    stack.pop_back();
    return v;
  }
  int32_t pop_i32() { return pop().as_i32(); }
  int64_t pop_i64() { return pop().as_i64(); }
  float pop_f32() { return pop().as_f32(); }
  double pop_f64() { return pop().as_f64(); }
  void push(Value v) { stack.push_back(v); }
  void push_i32(int32_t v) { stack.push_back(Value::i32(v)); }
  void push_i64(int64_t v) { stack.push_back(Value::i64(v)); }
  void push_f32(float v) { stack.push_back(Value::f32(v)); }
  void push_f64(double v) { stack.push_back(Value::f64(v)); }

  std::vector<uint8_t>& mem(uint32_t idx) {
    if (idx >= inst.memories.size()) trap("unknown memory");
    return inst.memories[idx];
  }
  std::vector<uint64_t>& table(uint32_t idx) {
    if (idx >= inst.tables.size()) trap("unknown table");
    return inst.tables[idx];
  }
};

bool numeric_op(Exec& ex, const Instr& ins);

bool exec_function(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
                   std::vector<Value>& results, std::string& err, uint32_t depth);

bool run_body(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
              std::vector<Value>& results, std::string& err, uint32_t depth) {
  const Module& mod = *inst.module;
  const FuncBody& body = mod.codes[func_index];
  const FuncType& type = mod.types[mod.func_types[func_index]];
  if (args.size() != type.params.size()) {
    err = "argument count mismatch";
    return false;
  }
  std::vector<Value> locals;
  locals.reserve(type.params.size() + body.locals.size());
  for (size_t i = 0; i < type.params.size(); ++i) {
    Value v = args[i];
    v.type = type.params[i];
    locals.push_back(v);
  }
  for (ValType lt : body.locals) {
    Value v;
    v.type = lt;
    if (is_num(lt)) v.bits = 0;
    else v.bits = kNoIndex;
    locals.push_back(v);
  }
  std::vector<Value> stack;
  std::vector<Label> labels;
  Label fn;
  fn.kind = Label::Kind::Function;
  fn.start_pc = 0;
  fn.end_pc = static_cast<uint32_t>(body.code.size());
  fn.stack_height = 0;
  fn.arity = static_cast<uint32_t>(type.results.size());
  labels.push_back(fn);
  Exec ex{inst, mod, err, body, type, stack, labels, fn.arity};
  uint32_t pc = 0;

  const auto branch = [&](uint32_t depth_idx) -> bool {
    if (depth_idx >= labels.size()) trap("invalid branch target");
    const size_t idx = labels.size() - 1 - static_cast<size_t>(depth_idx);
    const Label target = labels[idx];
    std::vector<Value> vals(static_cast<size_t>(target.arity));
    for (size_t i = static_cast<size_t>(target.arity); i > 0; --i) {
      vals[i - 1] = ex.pop();
    }
    ex.stack.resize(target.stack_height);
    if (target.kind == Label::Kind::Function) {
      results = std::move(vals);
      return true;
    }
    if (target.kind == Label::Kind::Loop) {
      labels.resize(idx + 1);
      for (Value& v : vals) ex.stack.push_back(std::move(v));
      pc = target.start_pc;
    } else {
      labels.resize(idx);
      for (Value& v : vals) ex.stack.push_back(std::move(v));
      pc = target.end_pc + 1;
    }
    return false;
  };

  const auto block_sig = [&](const Instr& ins) -> std::pair<uint32_t, uint32_t> {
    if (ins.type_index != kNoIndex) {
      if (ins.type_index >= mod.types.size()) trap("unknown block type");
      const FuncType& ft = mod.types[ins.type_index];
      return {static_cast<uint32_t>(ft.params.size()),
              static_cast<uint32_t>(ft.results.size())};
    }
    const uint32_t res = ins.val == ValType::Void ? 0u : 1u;
    return {0u, res};
  };

  const auto effective_addr = [&](const Instr& ins, uint32_t addr, size_t size) -> size_t {
    const uint64_t ea = static_cast<uint64_t>(addr) + ins.imm;
    std::vector<uint8_t>& m = ex.mem(0);
    if (ea > m.size() || size > m.size() - static_cast<size_t>(ea)) {
      trap("out of bounds memory access");
    }
    return static_cast<size_t>(ea);
  };

  for (;;) {
    if (pc >= body.code.size()) {
      std::vector<Value> vals(static_cast<size_t>(ex.result_count));
      for (size_t i = vals.size(); i > 0; --i) vals[i - 1] = ex.pop();
      results = std::move(vals);
      return true;
    }
    if (inst.config.fuel != 0) {
      if (inst.fuel == 0) {
        err = "out of fuel";
        return false;
      }
      --inst.fuel;
    }
    const Instr& ins = body.code[pc];
    try {
      switch (ins.op) {
        case Op::Unreachable:
          trap("unreachable executed");
        case Op::Nop:
          ++pc;
          break;
        case Op::Block:
        case Op::Loop:
        case Op::If: {
          if (ins.op == Op::If) {
            const int32_t cond = ex.pop_i32();
            const auto sig = block_sig(ins);
            Label l;
            l.kind = Label::Kind::If;
            l.start_pc = pc + 1;
            l.end_pc = ins.match;
            l.stack_height = ex.stack.size() - sig.first;
            l.arity = sig.second;
            labels.push_back(l);
            if (cond == 0) {
              if (ins.match2 != ins.match) {
                pc = ins.match2 + 1;
              } else {
                labels.pop_back();
                pc = ins.match + 1;
              }
            } else {
              ++pc;
            }
            break;
          }
          const auto sig = block_sig(ins);
          Label l;
          l.kind = ins.op == Op::Loop ? Label::Kind::Loop : Label::Kind::Block;
          l.start_pc = pc + 1;
          l.end_pc = ins.match;
          l.stack_height = ex.stack.size() - sig.first;
          l.arity = ins.op == Op::Loop ? sig.first : sig.second;
          labels.push_back(l);
          ++pc;
          break;
        }
        case Op::Else:
          pc = ins.match;
          break;
        case Op::End:
          if (labels.size() <= 1) trap("unexpected end");
          labels.pop_back();
          ++pc;
          break;
        case Op::Br:
          if (branch(ins.a)) return true;
          break;
        case Op::BrIf: {
          const int32_t cond = ex.pop_i32();
          if (cond != 0) {
            if (branch(ins.a)) return true;
          } else {
            ++pc;
          }
          break;
        }
        case Op::BrTable: {
          const uint32_t idx = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t depth_idx = idx < ins.labels.size() ? ins.labels[idx] : ins.b;
          if (branch(depth_idx)) return true;
          break;
        }
        case Op::Return:
          if (branch(static_cast<uint32_t>(labels.size() - 1))) return true;
          break;
        case Op::Call: {
          if (ins.a >= mod.total_funcs()) trap("unknown function");
          if (ins.a < mod.imported_funcs()) trap("imported functions are not supported yet");
          const uint32_t defined = ins.a - mod.imported_funcs();
          const FuncType& ft = mod.types[mod.func_types[defined]];
          std::vector<Value> call_args(ft.params.size());
          for (size_t i = ft.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          std::vector<Value> call_results;
          if (!exec_function(inst, ins.a, call_args, call_results, err, depth + 1)) {
            return false;
          }
          for (Value& v : call_results) ex.push(std::move(v));
          ++pc;
          break;
        }
        case Op::CallIndirect: {
          if (ins.b >= inst.tables.size() || ins.a >= mod.types.size()) {
            trap("unknown table or type");
          }
          std::vector<uint64_t>& tab = inst.tables[ins.b];
          const uint32_t slot = static_cast<uint32_t>(ex.pop_i32());
          if (slot >= tab.size()) trap("undefined element");
          const uint64_t fn_idx = tab[slot];
          if (fn_idx == kNoIndex) trap("uninitialized element");
          if (fn_idx >= mod.total_funcs()) trap("invalid function index in table");
          if (fn_idx < mod.imported_funcs()) trap("imported functions are not supported yet");
          const FuncType& expected = mod.types[ins.a];
          const FuncType& actual = mod.types[mod.func_types[fn_idx - mod.imported_funcs()]];
          if (actual.params != expected.params || actual.results != expected.results) {
            trap("indirect call type mismatch");
          }
          std::vector<Value> call_args(expected.params.size());
          for (size_t i = expected.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          std::vector<Value> call_results;
          if (!exec_function(inst, static_cast<uint32_t>(fn_idx), call_args, call_results, err,
                             depth + 1)) {
            return false;
          }
          for (Value& v : call_results) ex.push(std::move(v));
          ++pc;
          break;
        }
        case Op::Drop:
          (void)ex.pop();
          ++pc;
          break;
        case Op::Select:
        case Op::SelectT: {
          const int32_t cond = ex.pop_i32();
          const Value v2 = ex.pop();
          const Value v1 = ex.pop();
          ex.push(cond != 0 ? v1 : v2);
          ++pc;
          break;
        }
        case Op::LocalGet: {
          if (ins.a >= locals.size()) trap("unknown local");
          ex.push(locals[ins.a]);
          ++pc;
          break;
        }
        case Op::LocalSet: {
          if (ins.a >= locals.size()) trap("unknown local");
          locals[ins.a] = ex.pop();
          ++pc;
          break;
        }
        case Op::LocalTee: {
          if (ins.a >= locals.size()) trap("unknown local");
          if (ex.stack.empty()) trap("operand stack underflow");
          locals[ins.a] = ex.stack.back();
          ++pc;
          break;
        }
        case Op::GlobalGet: {
          if (ins.a >= inst.globals.size()) trap("unknown global");
          ex.push(inst.globals[ins.a]);
          ++pc;
          break;
        }
        case Op::GlobalSet: {
          if (ins.a >= inst.globals.size()) trap("unknown global");
          inst.globals[ins.a] = ex.pop();
          ++pc;
          break;
        }
        case Op::TableGet: {
          std::vector<uint64_t>& tab = ex.table(ins.a);
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i >= tab.size()) trap("out of bounds table access");
          const ValType et = mod.tables[ins.a].elem;
          ex.push(Value::ref(et, tab[i]));
          ++pc;
          break;
        }
        case Op::TableSet: {
          std::vector<uint64_t>& tab = ex.table(ins.a);
          const Value val = ex.pop();
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i >= tab.size()) trap("out of bounds table access");
          tab[i] = val.bits;
          ++pc;
          break;
        }
        case Op::I32Const:
          ex.push_i32(static_cast<int32_t>(static_cast<uint32_t>(ins.imm)));
          ++pc;
          break;
        case Op::I64Const:
          ex.push_i64(static_cast<int64_t>(ins.imm));
          ++pc;
          break;
        case Op::F32Const: {
          Value v;
          v.type = ValType::F32;
          v.bits = static_cast<uint32_t>(ins.imm);
          ex.push(v);
          ++pc;
          break;
        }
        case Op::F64Const: {
          Value v;
          v.type = ValType::F64;
          v.bits = ins.imm;
          ex.push(v);
          ++pc;
          break;
        }
        case Op::MemorySize: {
          if (ins.a >= inst.memories.size()) trap("unknown memory");
          ex.push_i32(static_cast<int32_t>(inst.memories[ins.a].size() / kPageSize));
          ++pc;
          break;
        }
        case Op::MemoryGrow: {
          if (ins.a >= inst.memories.size()) trap("unknown memory");
          const uint32_t delta = static_cast<uint32_t>(ex.pop_i32());
          std::vector<uint8_t>& m = inst.memories[ins.a];
          const uint64_t old_pages = m.size() / kPageSize;
          const uint64_t new_pages = old_pages + delta;
          const MemoryType& mt = mod.memories[ins.a];
          bool ok = new_pages <= 65536;
          if (mt.limits.has_max && new_pages > mt.limits.max) ok = false;
          if (inst.config.max_memory_bytes != 0 &&
              new_pages * static_cast<uint64_t>(kPageSize) > inst.config.max_memory_bytes) {
            ok = false;
          }
          if (!ok) {
            ex.push_i32(-1);
          } else {
            if (delta > 0) m.resize(static_cast<size_t>(new_pages * kPageSize), 0);
            ex.push_i32(static_cast<int32_t>(old_pages));
          }
          ++pc;
          break;
        }
        case Op::RefNull:
          ex.push(Value::ref(ins.val, kNoIndex));
          ++pc;
          break;
        case Op::RefIsNull: {
          const Value v = ex.pop();
          ex.push_i32(v.bits == kNoIndex ? 1 : 0);
          ++pc;
          break;
        }
        case Op::RefFunc:
          ex.push(Value::ref(ValType::FuncRef, ins.a));
          ++pc;
          break;
        case Op::MemoryInit: {
          if (ins.a >= mod.data.size()) trap("unknown data segment");
          std::vector<uint8_t>& m = ex.mem(ins.b);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t src = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          const size_t avail = inst.data_dropped[ins.a] ? 0u : mod.data[ins.a].bytes.size();
          if (src > avail || n > avail - src || dst > m.size() || n > m.size() - dst) {
            trap("out of bounds memory access");
          }
          if (n > 0) std::memcpy(m.data() + dst, mod.data[ins.a].bytes.data() + src, n);
          ++pc;
          break;
        }
        case Op::DataDrop:
          inst.data_dropped[ins.a] = true;
          ++pc;
          break;
        case Op::MemoryCopy: {
          std::vector<uint8_t>& dstm = ex.mem(ins.a);
          std::vector<uint8_t>& srcm = ex.mem(ins.b);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t src = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          if (src > srcm.size() || n > srcm.size() - src || dst > dstm.size() ||
              n > dstm.size() - dst) {
            trap("out of bounds memory access");
          }
          if (n > 0) {
            if (dstm.data() == srcm.data()) {
              std::memmove(dstm.data() + dst, srcm.data() + src, n);
            } else {
              std::memcpy(dstm.data() + dst, srcm.data() + src, n);
            }
          }
          ++pc;
          break;
        }
        case Op::MemoryFill: {
          std::vector<uint8_t>& m = ex.mem(ins.a);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint8_t val = static_cast<uint8_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          if (dst > m.size() || n > m.size() - dst) trap("out of bounds memory access");
          if (n > 0) std::memset(m.data() + dst, val, n);
          ++pc;
          break;
        }
        case Op::TableInit: {
          if (ins.a >= mod.elems.size()) trap("unknown element segment");
          std::vector<uint64_t>& tab = ex.table(ins.b);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t src = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          const ElemSegment& seg = mod.elems[ins.a];
          const size_t avail = inst.elem_dropped[ins.a] ? 0u : seg.init.size();
          if (src > avail || n > avail - src || dst > tab.size() || n > tab.size() - dst) {
            trap("out of bounds table access");
          }
          for (uint32_t i = 0; i < n; ++i) {
            tab[dst + i] = eval_const_ref(mod, seg.init[src + i]);
          }
          ++pc;
          break;
        }
        case Op::ElemDrop:
          inst.elem_dropped[ins.a] = true;
          ++pc;
          break;
        case Op::TableCopy: {
          std::vector<uint64_t>& dstt = ex.table(ins.a);
          std::vector<uint64_t>& srct = ex.table(ins.b);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t src = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          if (src > srct.size() || n > srct.size() - src || dst > dstt.size() ||
              n > dstt.size() - dst) {
            trap("out of bounds table access");
          }
          if (n > 0) {
            if (&dstt == &srct) {
              if (dst <= src) {
                for (uint32_t i = 0; i < n; ++i) dstt[dst + i] = srct[src + i];
              } else {
                for (uint32_t i = n; i > 0; --i) dstt[dst + i - 1] = srct[src + i - 1];
              }
            } else {
              for (uint32_t i = 0; i < n; ++i) dstt[dst + i] = srct[src + i];
            }
          }
          ++pc;
          break;
        }
        case Op::TableGrow: {
          std::vector<uint64_t>& tab = ex.table(ins.a);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const Value init = ex.pop();
          const uint64_t old_size = tab.size();
          const uint64_t new_size = old_size + n;
          const TableType& tt = mod.tables[ins.a];
          bool ok = new_size <= inst.config.max_table_elems;
          if (tt.limits.has_max && new_size > tt.limits.max) ok = false;
          if (!ok) {
            ex.push_i32(-1);
          } else {
            tab.resize(static_cast<size_t>(new_size), init.bits);
            ex.push_i32(static_cast<int32_t>(old_size));
          }
          ++pc;
          break;
        }
        case Op::TableSize:
          ex.push_i32(static_cast<int32_t>(ex.table(ins.a).size()));
          ++pc;
          break;
        case Op::TableFill: {
          std::vector<uint64_t>& tab = ex.table(ins.a);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const Value val = ex.pop();
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i > tab.size() || n > tab.size() - i) trap("out of bounds table access");
          for (uint32_t k = 0; k < n; ++k) tab[i + k] = val.bits;
          ++pc;
          break;
        }
        default: {
          const auto load = [&](ValType vt, size_t size, bool sign_ext, int bits) {
            const uint32_t addr = static_cast<uint32_t>(ex.pop_i32());
            const size_t ea = effective_addr(ins, addr, size);
            const uint8_t* m = inst.memories[0].data();
            uint64_t raw = 0;
            for (size_t i = 0; i < size; ++i) {
              raw |= static_cast<uint64_t>(m[ea + i]) << (8 * i);
            }
            if (sign_ext && bits < 64) {
              const uint64_t sign = 1ull << (bits - 1);
              if (raw & sign) raw |= ~((1ull << bits) - 1);
            }
            Value v;
            v.type = vt;
            v.bits = raw;
            ex.push(v);
          };
          const auto store = [&](const Value& val, size_t size) {
            const uint32_t addr = static_cast<uint32_t>(ex.pop_i32());
            const size_t ea = effective_addr(ins, addr, size);
            uint8_t* m = inst.memories[0].data();
            for (size_t i = 0; i < size; ++i) {
              m[ea + i] = static_cast<uint8_t>(val.bits >> (8 * i));
            }
          };
          switch (ins.op) {
            case Op::I32Load: load(ValType::I32, 4, false, 32); break;
            case Op::I64Load: load(ValType::I64, 8, false, 64); break;
            case Op::F32Load: load(ValType::F32, 4, false, 32); break;
            case Op::F64Load: load(ValType::F64, 8, false, 64); break;
            case Op::I32Load8S: load(ValType::I32, 1, true, 8); break;
            case Op::I32Load8U: load(ValType::I32, 1, false, 8); break;
            case Op::I32Load16S: load(ValType::I32, 2, true, 16); break;
            case Op::I32Load16U: load(ValType::I32, 2, false, 16); break;
            case Op::I64Load8S: load(ValType::I64, 1, true, 8); break;
            case Op::I64Load8U: load(ValType::I64, 1, false, 8); break;
            case Op::I64Load16S: load(ValType::I64, 2, true, 16); break;
            case Op::I64Load16U: load(ValType::I64, 2, false, 16); break;
            case Op::I64Load32S: load(ValType::I64, 4, true, 32); break;
            case Op::I64Load32U: load(ValType::I64, 4, false, 32); break;
            case Op::I32Store: { const Value v = ex.pop(); store(v, 4); break; }
            case Op::I64Store: { const Value v = ex.pop(); store(v, 8); break; }
            case Op::F32Store: { const Value v = ex.pop(); store(v, 4); break; }
            case Op::F64Store: { const Value v = ex.pop(); store(v, 8); break; }
            case Op::I32Store8: { const Value v = ex.pop(); store(v, 1); break; }
            case Op::I32Store16: { const Value v = ex.pop(); store(v, 2); break; }
            case Op::I64Store8: { const Value v = ex.pop(); store(v, 1); break; }
            case Op::I64Store16: { const Value v = ex.pop(); store(v, 2); break; }
            case Op::I64Store32: { const Value v = ex.pop(); store(v, 4); break; }
            default:
              if (!numeric_op(ex, ins)) trap("unsupported instruction");
              break;
          }
          ++pc;
          break;
        }
      }
    } catch (const Trap& t) {
      err = t.msg;
      return false;
    }
  }
}

bool numeric_op(Exec& ex, const Instr& ins) {
  const auto u32 = [](int32_t v) { return static_cast<uint32_t>(v); };
  const auto u64 = [](int64_t v) { return static_cast<uint64_t>(v); };
  const auto push_bool = [&](bool b) { ex.push_i32(b ? 1 : 0); };

  switch (ins.op) {
    // i32 comparisons.
    case Op::I32Eqz: { const uint32_t a = u32(ex.pop_i32()); push_bool(a == 0); break; }
    case Op::I32Eq: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a == b); break; }
    case Op::I32Ne: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a != b); break; }
    case Op::I32LtS: { const int32_t b = ex.pop_i32(); const int32_t a = ex.pop_i32(); push_bool(a < b); break; }
    case Op::I32LtU: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a < b); break; }
    case Op::I32GtS: { const int32_t b = ex.pop_i32(); const int32_t a = ex.pop_i32(); push_bool(a > b); break; }
    case Op::I32GtU: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a > b); break; }
    case Op::I32LeS: { const int32_t b = ex.pop_i32(); const int32_t a = ex.pop_i32(); push_bool(a <= b); break; }
    case Op::I32LeU: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a <= b); break; }
    case Op::I32GeS: { const int32_t b = ex.pop_i32(); const int32_t a = ex.pop_i32(); push_bool(a >= b); break; }
    case Op::I32GeU: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); push_bool(a >= b); break; }

    // i64 comparisons.
    case Op::I64Eqz: { const uint64_t a = u64(ex.pop_i64()); push_bool(a == 0); break; }
    case Op::I64Eq: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a == b); break; }
    case Op::I64Ne: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a != b); break; }
    case Op::I64LtS: { const int64_t b = ex.pop_i64(); const int64_t a = ex.pop_i64(); push_bool(a < b); break; }
    case Op::I64LtU: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a < b); break; }
    case Op::I64GtS: { const int64_t b = ex.pop_i64(); const int64_t a = ex.pop_i64(); push_bool(a > b); break; }
    case Op::I64GtU: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a > b); break; }
    case Op::I64LeS: { const int64_t b = ex.pop_i64(); const int64_t a = ex.pop_i64(); push_bool(a <= b); break; }
    case Op::I64LeU: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a <= b); break; }
    case Op::I64GeS: { const int64_t b = ex.pop_i64(); const int64_t a = ex.pop_i64(); push_bool(a >= b); break; }
    case Op::I64GeU: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); push_bool(a >= b); break; }

    // f32 comparisons.
    case Op::F32Eq: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a == b); break; }
    case Op::F32Ne: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a != b); break; }
    case Op::F32Lt: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a < b); break; }
    case Op::F32Gt: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a > b); break; }
    case Op::F32Le: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a <= b); break; }
    case Op::F32Ge: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); push_bool(a >= b); break; }

    // f64 comparisons.
    case Op::F64Eq: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a == b); break; }
    case Op::F64Ne: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a != b); break; }
    case Op::F64Lt: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a < b); break; }
    case Op::F64Gt: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a > b); break; }
    case Op::F64Le: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a <= b); break; }
    case Op::F64Ge: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); push_bool(a >= b); break; }

    // i32 arithmetic.
    case Op::I32Clz: ex.push_i32(static_cast<int32_t>(std::countl_zero(u32(ex.pop_i32())))); break;
    case Op::I32Ctz: ex.push_i32(static_cast<int32_t>(std::countr_zero(u32(ex.pop_i32())))); break;
    case Op::I32Popcnt: ex.push_i32(static_cast<int32_t>(std::popcount(u32(ex.pop_i32())))); break;
    case Op::I32Add: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a + b)); break; }
    case Op::I32Sub: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a - b)); break; }
    case Op::I32Mul: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a * b)); break; }
    case Op::I32DivS: {
      const int32_t b = ex.pop_i32();
      const int32_t a = ex.pop_i32();
      if (b == 0) trap("integer divide by zero");
      if (a == std::numeric_limits<int32_t>::min() && b == -1) trap("integer overflow");
      ex.push_i32(a / b);
      break;
    }
    case Op::I32DivU: {
      const uint32_t b = u32(ex.pop_i32());
      const uint32_t a = u32(ex.pop_i32());
      if (b == 0) trap("integer divide by zero");
      ex.push_i32(static_cast<int32_t>(a / b));
      break;
    }
    case Op::I32RemS: {
      const int32_t b = ex.pop_i32();
      const int32_t a = ex.pop_i32();
      if (b == 0) trap("integer divide by zero");
      if (a == std::numeric_limits<int32_t>::min() && b == -1) {
        ex.push_i32(0);
      } else {
        ex.push_i32(a % b);
      }
      break;
    }
    case Op::I32RemU: {
      const uint32_t b = u32(ex.pop_i32());
      const uint32_t a = u32(ex.pop_i32());
      if (b == 0) trap("integer divide by zero");
      ex.push_i32(static_cast<int32_t>(a % b));
      break;
    }
    case Op::I32And: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a & b)); break; }
    case Op::I32Or: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a | b)); break; }
    case Op::I32Xor: { const uint32_t b = u32(ex.pop_i32()); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a ^ b)); break; }
    case Op::I32Shl: { const uint32_t s = shift32(u32(ex.pop_i32())); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a << s)); break; }
    case Op::I32ShrS: { const uint32_t s = shift32(u32(ex.pop_i32())); const int32_t a = ex.pop_i32(); ex.push_i32(a >> s); break; }
    case Op::I32ShrU: { const uint32_t s = shift32(u32(ex.pop_i32())); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(a >> s)); break; }
    case Op::I32Rotl: { const uint32_t s = shift32(u32(ex.pop_i32())); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(std::rotl(a, static_cast<int>(s)))); break; }
    case Op::I32Rotr: { const uint32_t s = shift32(u32(ex.pop_i32())); const uint32_t a = u32(ex.pop_i32()); ex.push_i32(static_cast<int32_t>(std::rotr(a, static_cast<int>(s)))); break; }

    // i64 arithmetic.
    case Op::I64Clz: ex.push_i64(static_cast<int64_t>(std::countl_zero(u64(ex.pop_i64())))); break;
    case Op::I64Ctz: ex.push_i64(static_cast<int64_t>(std::countr_zero(u64(ex.pop_i64())))); break;
    case Op::I64Popcnt: ex.push_i64(static_cast<int64_t>(std::popcount(u64(ex.pop_i64())))); break;
    case Op::I64Add: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a + b)); break; }
    case Op::I64Sub: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a - b)); break; }
    case Op::I64Mul: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a * b)); break; }
    case Op::I64DivS: {
      const int64_t b = ex.pop_i64();
      const int64_t a = ex.pop_i64();
      if (b == 0) trap("integer divide by zero");
      if (a == std::numeric_limits<int64_t>::min() && b == -1) trap("integer overflow");
      ex.push_i64(a / b);
      break;
    }
    case Op::I64DivU: {
      const uint64_t b = u64(ex.pop_i64());
      const uint64_t a = u64(ex.pop_i64());
      if (b == 0) trap("integer divide by zero");
      ex.push_i64(static_cast<int64_t>(a / b));
      break;
    }
    case Op::I64RemS: {
      const int64_t b = ex.pop_i64();
      const int64_t a = ex.pop_i64();
      if (b == 0) trap("integer divide by zero");
      if (a == std::numeric_limits<int64_t>::min() && b == -1) {
        ex.push_i64(0);
      } else {
        ex.push_i64(a % b);
      }
      break;
    }
    case Op::I64RemU: {
      const uint64_t b = u64(ex.pop_i64());
      const uint64_t a = u64(ex.pop_i64());
      if (b == 0) trap("integer divide by zero");
      ex.push_i64(static_cast<int64_t>(a % b));
      break;
    }
    case Op::I64And: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a & b)); break; }
    case Op::I64Or: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a | b)); break; }
    case Op::I64Xor: { const uint64_t b = u64(ex.pop_i64()); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a ^ b)); break; }
    case Op::I64Shl: { const uint32_t s = shift64(u64(ex.pop_i64())); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a << s)); break; }
    case Op::I64ShrS: { const uint32_t s = shift64(u64(ex.pop_i64())); const int64_t a = ex.pop_i64(); ex.push_i64(a >> s); break; }
    case Op::I64ShrU: { const uint32_t s = shift64(u64(ex.pop_i64())); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(a >> s)); break; }
    case Op::I64Rotl: { const uint32_t s = shift64(u64(ex.pop_i64())); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(std::rotl(a, static_cast<int>(s)))); break; }
    case Op::I64Rotr: { const uint32_t s = shift64(u64(ex.pop_i64())); const uint64_t a = u64(ex.pop_i64()); ex.push_i64(static_cast<int64_t>(std::rotr(a, static_cast<int>(s)))); break; }

    // f32 arithmetic.
    case Op::F32Abs: { Value v = ex.pop(); v.bits = static_cast<uint32_t>(v.bits) & 0x7FFFFFFFu; ex.push(v); break; }
    case Op::F32Neg: { Value v = ex.pop(); v.bits = static_cast<uint32_t>(v.bits) ^ 0x80000000u; ex.push(v); break; }
    case Op::F32Ceil: ex.push_f32(std::ceil(ex.pop_f32())); break;
    case Op::F32Floor: ex.push_f32(std::floor(ex.pop_f32())); break;
    case Op::F32Trunc: ex.push_f32(std::trunc(ex.pop_f32())); break;
    case Op::F32Nearest: ex.push_f32(std::nearbyint(ex.pop_f32())); break;
    case Op::F32Sqrt: ex.push_f32(std::sqrt(ex.pop_f32())); break;
    case Op::F32Add: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(a + b); break; }
    case Op::F32Sub: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(a - b); break; }
    case Op::F32Mul: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(a * b); break; }
    case Op::F32Div: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(a / b); break; }
    case Op::F32Min: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(wasm_fminf(a, b)); break; }
    case Op::F32Max: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(wasm_fmaxf(a, b)); break; }
    case Op::F32Copysign: { const float b = ex.pop_f32(); const float a = ex.pop_f32(); ex.push_f32(std::copysign(a, b)); break; }

    // f64 arithmetic.
    case Op::F64Abs: { Value v = ex.pop(); v.bits &= 0x7FFFFFFFFFFFFFFFull; ex.push(v); break; }
    case Op::F64Neg: { Value v = ex.pop(); v.bits ^= 0x8000000000000000ull; ex.push(v); break; }
    case Op::F64Ceil: ex.push_f64(std::ceil(ex.pop_f64())); break;
    case Op::F64Floor: ex.push_f64(std::floor(ex.pop_f64())); break;
    case Op::F64Trunc: ex.push_f64(std::trunc(ex.pop_f64())); break;
    case Op::F64Nearest: ex.push_f64(std::nearbyint(ex.pop_f64())); break;
    case Op::F64Sqrt: ex.push_f64(std::sqrt(ex.pop_f64())); break;
    case Op::F64Add: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(a + b); break; }
    case Op::F64Sub: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(a - b); break; }
    case Op::F64Mul: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(a * b); break; }
    case Op::F64Div: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(a / b); break; }
    case Op::F64Min: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(wasm_fmin(a, b)); break; }
    case Op::F64Max: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(wasm_fmax(a, b)); break; }
    case Op::F64Copysign: { const double b = ex.pop_f64(); const double a = ex.pop_f64(); ex.push_f64(std::copysign(a, b)); break; }

    // Conversions.
    case Op::I32WrapI64:
      ex.push_i32(static_cast<int32_t>(static_cast<uint32_t>(ex.pop_i64())));
      break;
    case Op::I32TruncF32S:
      ex.push_i32(trunc_to_i32_s(static_cast<double>(ex.pop_f32())));
      break;
    case Op::I32TruncF32U:
      ex.push_i32(static_cast<int32_t>(trunc_to_i32_u(static_cast<double>(ex.pop_f32()))));
      break;
    case Op::I32TruncF64S:
      ex.push_i32(trunc_to_i32_s(ex.pop_f64()));
      break;
    case Op::I32TruncF64U:
      ex.push_i32(static_cast<int32_t>(trunc_to_i32_u(ex.pop_f64())));
      break;
    case Op::I64ExtendI32S:
      ex.push_i64(static_cast<int64_t>(ex.pop_i32()));
      break;
    case Op::I64ExtendI32U:
      ex.push_i64(static_cast<int64_t>(static_cast<uint64_t>(u32(ex.pop_i32()))));
      break;
    case Op::I64TruncF32S:
      ex.push_i64(trunc_to_i64_s(static_cast<double>(ex.pop_f32())));
      break;
    case Op::I64TruncF32U:
      ex.push_i64(static_cast<int64_t>(trunc_to_i64_u(static_cast<double>(ex.pop_f32()))));
      break;
    case Op::I64TruncF64S:
      ex.push_i64(trunc_to_i64_s(ex.pop_f64()));
      break;
    case Op::I64TruncF64U:
      ex.push_i64(static_cast<int64_t>(trunc_to_i64_u(ex.pop_f64())));
      break;
    case Op::F32ConvertI32S:
      ex.push_f32(static_cast<float>(ex.pop_i32()));
      break;
    case Op::F32ConvertI32U:
      ex.push_f32(static_cast<float>(u32(ex.pop_i32())));
      break;
    case Op::F32ConvertI64S:
      ex.push_f32(static_cast<float>(ex.pop_i64()));
      break;
    case Op::F32ConvertI64U:
      ex.push_f32(static_cast<float>(u64(ex.pop_i64())));
      break;
    case Op::F32DemoteF64:
      ex.push_f32(static_cast<float>(ex.pop_f64()));
      break;
    case Op::F64ConvertI32S:
      ex.push_f64(static_cast<double>(ex.pop_i32()));
      break;
    case Op::F64ConvertI32U:
      ex.push_f64(static_cast<double>(u32(ex.pop_i32())));
      break;
    case Op::F64ConvertI64S:
      ex.push_f64(static_cast<double>(ex.pop_i64()));
      break;
    case Op::F64ConvertI64U:
      ex.push_f64(static_cast<double>(u64(ex.pop_i64())));
      break;
    case Op::F64PromoteF32:
      ex.push_f64(static_cast<double>(ex.pop_f32()));
      break;
    case Op::I32ReinterpretF32: {
      const Value v = ex.pop();
      ex.push_i32(static_cast<int32_t>(static_cast<uint32_t>(v.bits)));
      break;
    }
    case Op::I64ReinterpretF64: {
      const Value v = ex.pop();
      ex.push_i64(static_cast<int64_t>(v.bits));
      break;
    }
    case Op::F32ReinterpretI32: {
      const Value v = ex.pop();
      Value out;
      out.type = ValType::F32;
      out.bits = static_cast<uint32_t>(v.bits);
      ex.push(out);
      break;
    }
    case Op::F64ReinterpretI64: {
      const Value v = ex.pop();
      Value out;
      out.type = ValType::F64;
      out.bits = v.bits;
      ex.push(out);
      break;
    }

    // Sign extension.
    case Op::I32Extend8S: {
      const int32_t a = ex.pop_i32();
      ex.push_i32(static_cast<int32_t>(static_cast<int8_t>(static_cast<uint8_t>(u32(a) & 0xFFu))));
      break;
    }
    case Op::I32Extend16S: {
      const int32_t a = ex.pop_i32();
      ex.push_i32(static_cast<int32_t>(
          static_cast<int16_t>(static_cast<uint16_t>(u32(a) & 0xFFFFu))));
      break;
    }
    case Op::I64Extend8S: {
      const int64_t a = ex.pop_i64();
      ex.push_i64(static_cast<int64_t>(
          static_cast<int8_t>(static_cast<uint8_t>(u64(a) & 0xFFu))));
      break;
    }
    case Op::I64Extend16S: {
      const int64_t a = ex.pop_i64();
      ex.push_i64(static_cast<int64_t>(
          static_cast<int16_t>(static_cast<uint16_t>(u64(a) & 0xFFFFu))));
      break;
    }
    case Op::I64Extend32S: {
      const int64_t a = ex.pop_i64();
      ex.push_i64(static_cast<int64_t>(
          static_cast<int32_t>(static_cast<uint32_t>(u64(a) & 0xFFFFFFFFu))));
      break;
    }

    // Saturating truncation.
    case Op::I32TruncSatF32S:
      ex.push_i32(trunc_sat_i32_s(static_cast<double>(ex.pop_f32())));
      break;
    case Op::I32TruncSatF32U:
      ex.push_i32(static_cast<int32_t>(trunc_sat_i32_u(static_cast<double>(ex.pop_f32()))));
      break;
    case Op::I32TruncSatF64S:
      ex.push_i32(trunc_sat_i32_s(ex.pop_f64()));
      break;
    case Op::I32TruncSatF64U:
      ex.push_i32(static_cast<int32_t>(trunc_sat_i32_u(ex.pop_f64())));
      break;
    case Op::I64TruncSatF32S:
      ex.push_i64(trunc_sat_i64_s(static_cast<double>(ex.pop_f32())));
      break;
    case Op::I64TruncSatF32U:
      ex.push_i64(static_cast<int64_t>(trunc_sat_i64_u(static_cast<double>(ex.pop_f32()))));
      break;
    case Op::I64TruncSatF64S:
      ex.push_i64(trunc_sat_i64_s(ex.pop_f64()));
      break;
    case Op::I64TruncSatF64U:
      ex.push_i64(static_cast<int64_t>(trunc_sat_i64_u(ex.pop_f64())));
      break;

    default:
      return false;
  }
  return true;
}

bool exec_function(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
                   std::vector<Value>& results, std::string& err, uint32_t depth) {
  const Module& m = *inst.module;
  if (depth > inst.config.max_call_depth) {
    err = "call stack exhausted";
    return false;
  }
  if (func_index < m.imported_funcs()) {
    err = "imported functions are not supported yet";
    return false;
  }
  const uint32_t defined = func_index - m.imported_funcs();
  if (defined >= m.codes.size()) {
    err = "unknown function";
    return false;
  }
  return run_body(inst, defined, args, results, err, depth);
}

}  // namespace

bool instantiate(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                 const RuntimeConfig& config) {
  out = Instance{};
  err.clear();
  if (!mod) {
    err = "null module";
    return false;
  }
  if (!validate(*mod, err)) return false;
  out.module = std::move(mod);
  out.config = config;
  const Module& m = *out.module;
  if (!m.imports.empty()) {
    err = "imports are not supported yet";
    return false;
  }
  out.globals.resize(m.globals.size());
  for (size_t i = 0; i < m.globals.size(); ++i) {
    if (!const_expr_value(m, m.globals[i].init, out.globals[i], err)) return false;
    out.globals[i].type = m.globals[i].type.type;
  }
  out.memories.resize(m.memories.size());
  for (size_t i = 0; i < m.memories.size(); ++i) {
    const MemoryType& mt = m.memories[i];
    const uint64_t bytes = mt.limits.min * static_cast<uint64_t>(kPageSize);
    if (config.max_memory_bytes != 0 && bytes > config.max_memory_bytes) {
      err = "memory size exceeds limit";
      out = Instance{};
      return false;
    }
    out.memories[i].assign(static_cast<size_t>(bytes), static_cast<uint8_t>(0));
  }
  out.tables.resize(m.tables.size());
  for (size_t i = 0; i < m.tables.size(); ++i) {
    const uint64_t n = m.tables[i].limits.min;
    if (n > config.max_table_elems) {
      err = "table size exceeds limit";
      out = Instance{};
      return false;
    }
    out.tables[i].assign(static_cast<size_t>(n), kNoIndex);
  }
  out.elem_dropped.assign(m.elems.size(), false);
  out.data_dropped.assign(m.data.size(), false);
  // Active element segments.
  for (size_t i = 0; i < m.elems.size(); ++i) {
    const ElemSegment& seg = m.elems[i];
    if (seg.passive || seg.declarative) continue;
    Value off;
    if (!const_expr_value(m, seg.offset, off, err)) {
      out = Instance{};
      return false;
    }
    const uint64_t dst = static_cast<uint32_t>(off.as_i32());
    std::vector<uint64_t>& tab = out.tables[seg.table_index];
    if (dst > tab.size() || seg.init.size() > tab.size() - dst) {
      err = "element segment does not fit";
      out = Instance{};
      return false;
    }
    for (size_t k = 0; k < seg.init.size(); ++k) {
      tab[dst + k] = eval_const_ref(m, seg.init[k]);
    }
    out.elem_dropped[i] = true;
  }
  for (size_t i = 0; i < m.elems.size(); ++i) {
    if (m.elems[i].declarative) out.elem_dropped[i] = true;
  }
  // Active data segments.
  for (size_t i = 0; i < m.data.size(); ++i) {
    const DataSegment& seg = m.data[i];
    if (seg.passive) continue;
    Value off;
    if (!const_expr_value(m, seg.offset, off, err)) {
      out = Instance{};
      return false;
    }
    const uint64_t dst = static_cast<uint32_t>(off.as_i32());
    std::vector<uint8_t>& mem = out.memories[seg.memory_index];
    if (dst > mem.size() || seg.bytes.size() > mem.size() - dst) {
      err = "data segment does not fit";
      out = Instance{};
      return false;
    }
    if (!seg.bytes.empty()) {
      std::memcpy(mem.data() + dst, seg.bytes.data(), seg.bytes.size());
    }
    out.data_dropped[i] = true;
  }
  if (m.has_start) {
    std::vector<Value> results;
    out.fuel = config.fuel;
    if (!exec_function(out, m.start, {}, results, err, 0)) {
      out = Instance{};
      return false;
    }
  }
  return true;
}

bool invoke(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
            std::vector<Value>& results, std::string& err) {
  results.clear();
  err.clear();
  if (!inst.module) {
    err = "instance has no module";
    return false;
  }
  const Module& m = *inst.module;
  if (func_index >= m.total_funcs()) {
    err = "unknown function";
    return false;
  }
  if (func_index < m.imported_funcs()) {
    err = "imported functions are not supported yet";
    return false;
  }
  const uint32_t defined = func_index - m.imported_funcs();
  const FuncType& ft = m.types[m.func_types[defined]];
  if (args.size() != ft.params.size()) {
    err = "argument count mismatch";
    return false;
  }
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i].type != ft.params[i]) {
      err = "argument type mismatch";
      return false;
    }
  }
  inst.fuel = inst.config.fuel;
  const bool ok = exec_function(inst, func_index, args, results, err, 0);
  if (ok) {
    results.resize(ft.results.size());
  } else {
    results.clear();
  }
  return ok;
}

bool invoke_export(Instance& inst, std::string_view name, const std::vector<Value>& args,
                   std::vector<Value>& results, std::string& err) {
  if (!inst.module) {
    err = "instance has no module";
    return false;
  }
  const Export* e = find_export(*inst.module, name);
  if (e == nullptr || e->kind != 0) {
    err = "exported function not found";
    return false;
  }
  return invoke(inst, e->index, args, results, err);
}

}  // namespace btui::wasm
