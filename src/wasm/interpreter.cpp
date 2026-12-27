#include "wasm/wasm.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <utility>

namespace btui::wasm {

// Opaque handle for a callable function (host import or wasm-defined). Tables
// and funcref values hold shared handles so they work across instances.
struct FunctionRef {
  FuncType type;
  bool is_host = false;
  HostFunction host;
  Instance* instance = nullptr;
  uint32_t defined_index = 0;
};

namespace {

struct Trap {
  std::string msg;
};

[[noreturn]] void trap(std::string msg) { throw Trap{std::move(msg)}; }

struct WasmException {
  std::shared_ptr<Tag> tag;
  std::vector<Value> values;
};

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

uint64_t now_ms() {
  using namespace std::chrono;
  return static_cast<uint64_t>(
      duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
}

bool deadline_passed(const Instance& inst) {
  return inst.deadline_ms != 0 && now_ms() >= inst.deadline_ms;
}

bool eval_const_value(Instance& inst, const Module& mod, const std::vector<Instr>& expr,
                      Value& out, std::string& err) {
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
      out = Value::null_ref(ins.val);
      return true;
    case Op::RefFunc:
      if (ins.a >= inst.function_refs.size()) {
        err = "unknown function in constant expression";
        return false;
      }
      out = Value::func_ref(inst.function_refs[ins.a]);
      return true;
    case Op::GlobalGet:
      if (ins.a >= inst.globals.size()) {
        err = "unknown global in constant expression";
        return false;
      }
      out = inst.globals[ins.a]->value;
      return true;
    default:
      (void)mod;
      err = "unsupported constant expression";
      return false;
  }
}

struct Label {
  enum class Kind : uint8_t { Function, Block, Loop, If, Try };
  Kind kind = Kind::Block;
  uint32_t start_pc = 0;
  uint32_t end_pc = 0;
  size_t stack_height = 0;
  uint32_t arity = 0;
  bool in_catch = false;
  bool has_caught = false;
  std::shared_ptr<Tag> caught_tag;
  std::vector<Value> caught_values;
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
    Value v = std::move(stack.back());
    stack.pop_back();
    return v;
  }
  int32_t pop_i32() { return pop().as_i32(); }
  int64_t pop_i64() { return pop().as_i64(); }
  float pop_f32() { return pop().as_f32(); }
  double pop_f64() { return pop().as_f64(); }
  void push(Value v) { stack.push_back(std::move(v)); }
  void push_i32(int32_t v) { stack.push_back(Value::i32(v)); }
  void push_i64(int64_t v) { stack.push_back(Value::i64(v)); }
  void push_f32(float v) { stack.push_back(Value::f32(v)); }
  void push_f64(double v) { stack.push_back(Value::f64(v)); }

  std::vector<uint8_t>& mem(uint32_t idx) {
    if (idx >= inst.memories.size()) trap("unknown memory");
    return inst.memories[idx]->bytes;
  }
  std::vector<Value>& table(uint32_t idx) {
    if (idx >= inst.tables.size()) trap("unknown table");
    return inst.tables[idx]->elems;
  }
};

struct TailCall {
  std::shared_ptr<const FunctionRef> ref;
  std::vector<Value> args;
};

bool numeric_op(Exec& ex, const Instr& ins);

bool run_body(Instance& inst, uint32_t defined_index, const std::vector<Value>& args,
              std::vector<Value>& results, std::string& err, uint32_t depth,
              TailCall* tail);

bool invoke_ref(Instance& caller, const std::shared_ptr<const FunctionRef>& ref,
                const std::vector<Value>& args, std::vector<Value>& results,
                std::string& err, uint32_t depth);

bool run_body(Instance& inst, uint32_t defined_index, const std::vector<Value>& args,
              std::vector<Value>& results, std::string& err, uint32_t depth,
              TailCall* tail) {
  const Module& mod = *inst.module;
  const FuncBody& body = mod.codes[defined_index];
  const FuncType& type = mod.types[mod.func_types[defined_index]];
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
    std::vector<uint8_t>& m = ex.mem(ins.b);
    if (ea > m.size() || size > m.size() - static_cast<size_t>(ea)) {
      trap("out of bounds memory access");
    }
    return static_cast<size_t>(ea);
  };

  uint32_t tick = 0;
  for (;;) {
    if (inst.deadline_ms != 0 && (++tick & 0xFFu) == 0 && deadline_passed(inst)) {
      err = "execution time limit exceeded";
      return false;
    }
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
        case Op::If:
        case Op::Try: {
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
          l.kind = ins.op == Op::Loop ? Label::Kind::Loop
                   : ins.op == Op::Try ? Label::Kind::Try
                                       : Label::Kind::Block;
          l.start_pc = pc + 1;
          l.end_pc = ins.match;
          l.stack_height = ex.stack.size() - sig.first;
          l.arity = ins.op == Op::Loop ? sig.first : sig.second;
          labels.push_back(l);
          ++pc;
          break;
        }
        case Op::Catch:
        case Op::CatchAll:
          // Reached in normal flow only after the preceding arm completed.
          pc = ins.match;
          break;
        case Op::Delegate:
          if (labels.size() <= 1) trap("unexpected delegate");
          labels.pop_back();
          ++pc;
          break;
        case Op::Throw: {
          if (ins.a >= inst.tags.size()) trap("unknown tag");
          const FuncType& tt = inst.tags[ins.a]->type;
          std::vector<Value> vals(tt.params.size());
          for (size_t i = tt.params.size(); i > 0; --i) vals[i - 1] = ex.pop();
          throw WasmException{inst.tags[ins.a], std::move(vals)};
        }
        case Op::Rethrow: {
          if (ins.a >= labels.size()) trap("invalid rethrow target");
          const Label& target = labels[labels.size() - 1 - ins.a];
          if (target.kind != Label::Kind::Try || !target.has_caught) {
            trap("invalid rethrow target");
          }
          throw WasmException{target.caught_tag, target.caught_values};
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
          if (ins.a >= inst.function_refs.size()) trap("unknown function");
          const std::shared_ptr<const FunctionRef> ref = inst.function_refs[ins.a];
          const FuncType& ft = ref->type;
          std::vector<Value> call_args(ft.params.size());
          for (size_t i = ft.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          std::vector<Value> call_results;
          if (!invoke_ref(inst, ref, call_args, call_results, err, depth + 1)) {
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
          std::vector<Value>& tab = ex.table(ins.b);
          const uint32_t slot = static_cast<uint32_t>(ex.pop_i32());
          if (slot >= tab.size()) trap("undefined element");
          const Value refv = tab[slot];
          if (refv.is_null() || refv.type != ValType::FuncRef || !refv.ref_handle) {
            trap("uninitialized element");
          }
          const FuncType& expected = mod.types[ins.a];
          if (refv.ref_handle->type != expected) trap("indirect call type mismatch");
          std::vector<Value> call_args(expected.params.size());
          for (size_t i = expected.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          std::vector<Value> call_results;
          if (!invoke_ref(inst, refv.ref_handle, call_args, call_results, err, depth + 1)) {
            return false;
          }
          for (Value& v : call_results) ex.push(std::move(v));
          ++pc;
          break;
        }
        case Op::ReturnCall: {
          if (ins.a >= inst.function_refs.size()) trap("unknown function");
          const std::shared_ptr<const FunctionRef> ref = inst.function_refs[ins.a];
          std::vector<Value> call_args(ref->type.params.size());
          for (size_t i = ref->type.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          if (tail == nullptr) {
            std::vector<Value> call_results;
            if (!invoke_ref(inst, ref, call_args, call_results, err, depth)) return false;
            results = std::move(call_results);
            return true;
          }
          results.clear();
          tail->ref = ref;
          tail->args = std::move(call_args);
          return true;
        }
        case Op::ReturnCallIndirect: {
          if (ins.b >= inst.tables.size() || ins.a >= mod.types.size()) {
            trap("unknown table or type");
          }
          std::vector<Value>& tab = ex.table(ins.b);
          const uint32_t slot = static_cast<uint32_t>(ex.pop_i32());
          if (slot >= tab.size()) trap("undefined element");
          const Value refv = tab[slot];
          if (refv.is_null() || refv.type != ValType::FuncRef || !refv.ref_handle) {
            trap("uninitialized element");
          }
          const FuncType& expected = mod.types[ins.a];
          if (refv.ref_handle->type != expected) trap("indirect call type mismatch");
          std::vector<Value> call_args(expected.params.size());
          for (size_t i = expected.params.size(); i > 0; --i) call_args[i - 1] = ex.pop();
          if (tail == nullptr) {
            std::vector<Value> call_results;
            if (!invoke_ref(inst, refv.ref_handle, call_args, call_results, err, depth)) {
              return false;
            }
            results = std::move(call_results);
            return true;
          }
          results.clear();
          tail->ref = refv.ref_handle;
          tail->args = std::move(call_args);
          return true;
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
          ex.push(inst.globals[ins.a]->value);
          ++pc;
          break;
        }
        case Op::GlobalSet: {
          if (ins.a >= inst.globals.size()) trap("unknown global");
          if (!inst.globals[ins.a]->type.mut) trap("global is immutable");
          inst.globals[ins.a]->value = ex.pop();
          ++pc;
          break;
        }
        case Op::TableGet: {
          std::vector<Value>& tab = ex.table(ins.a);
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i >= tab.size()) trap("out of bounds table access");
          Value v = tab[i];
          v.type = inst.tables[ins.a]->type.elem;
          ex.push(std::move(v));
          ++pc;
          break;
        }
        case Op::TableSet: {
          std::vector<Value>& tab = ex.table(ins.a);
          Value val = ex.pop();
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i >= tab.size()) trap("out of bounds table access");
          val.type = inst.tables[ins.a]->type.elem;
          tab[i] = std::move(val);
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
          ex.push_i32(static_cast<int32_t>(inst.memories[ins.a]->bytes.size() / kPageSize));
          ++pc;
          break;
        }
        case Op::MemoryGrow: {
          if (ins.a >= inst.memories.size()) trap("unknown memory");
          const uint32_t delta = static_cast<uint32_t>(ex.pop_i32());
          std::vector<uint8_t>& m = inst.memories[ins.a]->bytes;
          const uint64_t old_pages = m.size() / kPageSize;
          const uint64_t new_pages = old_pages + delta;
          const MemoryType& mt = inst.memories[ins.a]->type;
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
          ex.push(Value::null_ref(ins.val));
          ++pc;
          break;
        case Op::RefIsNull: {
          const Value v = ex.pop();
          ex.push_i32(v.is_null() ? 1 : 0);
          ++pc;
          break;
        }
        case Op::RefFunc:
          if (ins.a >= inst.function_refs.size()) trap("unknown function");
          ex.push(Value::func_ref(inst.function_refs[ins.a]));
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
          std::vector<Value>& tab = ex.table(ins.b);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t src = static_cast<uint32_t>(ex.pop_i32());
          const uint32_t dst = static_cast<uint32_t>(ex.pop_i32());
          const ElemSegment& seg = mod.elems[ins.a];
          const size_t avail = inst.elem_dropped[ins.a] ? 0u : seg.init.size();
          if (src > avail || n > avail - src || dst > tab.size() || n > tab.size() - dst) {
            trap("out of bounds table access");
          }
          for (uint32_t i = 0; i < n; ++i) {
            Value v;
            if (!eval_const_value(inst, mod, seg.init[src + i], v, err)) return false;
            tab[dst + i] = std::move(v);
          }
          ++pc;
          break;
        }
        case Op::ElemDrop:
          inst.elem_dropped[ins.a] = true;
          ++pc;
          break;
        case Op::TableCopy: {
          std::vector<Value>& dstt = ex.table(ins.a);
          std::vector<Value>& srct = ex.table(ins.b);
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
          std::vector<Value>& tab = ex.table(ins.a);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const Value init = ex.pop();
          const uint64_t old_size = tab.size();
          const uint64_t new_size = old_size + n;
          const TableType& tt = inst.tables[ins.a]->type;
          bool ok = new_size <= inst.config.max_table_elems;
          if (tt.limits.has_max && new_size > tt.limits.max) ok = false;
          if (!ok) {
            ex.push_i32(-1);
          } else {
            tab.resize(static_cast<size_t>(new_size), init);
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
          std::vector<Value>& tab = ex.table(ins.a);
          const uint32_t n = static_cast<uint32_t>(ex.pop_i32());
          const Value val = ex.pop();
          const uint32_t i = static_cast<uint32_t>(ex.pop_i32());
          if (i > tab.size() || n > tab.size() - i) trap("out of bounds table access");
          for (uint32_t k = 0; k < n; ++k) tab[i + k] = val;
          ++pc;
          break;
        }
        default: {
          const auto load = [&](ValType vt, size_t size, bool sign_ext, int bits) {
            const uint32_t addr = static_cast<uint32_t>(ex.pop_i32());
            const size_t ea = effective_addr(ins, addr, size);
            const uint8_t* m = inst.memories[ins.b]->bytes.data();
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
            uint8_t* m = inst.memories[ins.b]->bytes.data();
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
    } catch (const WasmException& we) {
      bool handled = false;
      size_t scan = labels.size();
      while (scan > 1) {
        const size_t idx = scan - 1;
        Label& l = labels[idx];
        if (l.kind == Label::Kind::Try && !l.in_catch) {
          const Instr& opener = body.code[l.start_pc - 1];
          uint32_t target_pc = kNoIndex;
          for (uint32_t ci : opener.labels) {
            const Instr& cins = body.code[ci];
            if (cins.op == Op::Catch) {
              if (cins.a < inst.tags.size() &&
                  inst.tags[cins.a].get() == we.tag.get()) {
                target_pc = ci;
                break;
              }
            } else if (cins.op == Op::CatchAll) {
              target_pc = ci;
              break;
            }
          }
          if (target_pc != kNoIndex) {
            labels.resize(idx + 1);
            ex.stack.resize(l.stack_height);
            l.in_catch = true;
            l.has_caught = true;
            l.caught_tag = we.tag;
            l.caught_values = we.values;
            const Instr& cins = body.code[target_pc];
            if (cins.op == Op::Catch) {
              for (const Value& v : we.values) ex.stack.push_back(v);
            }
            pc = target_pc + 1;
            handled = true;
            break;
          }
          if (opener.match < body.code.size() &&
              body.code[opener.match].op == Op::Delegate) {
            const uint32_t d = body.code[opener.match].a;
            if (d > idx - 1) throw;
            scan = (idx - 1 - d) + 1;
            continue;
          }
        }
        --scan;
      }
      if (!handled) throw;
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

bool invoke_ref(Instance& caller, const std::shared_ptr<const FunctionRef>& ref,
                const std::vector<Value>& args, std::vector<Value>& results,
                std::string& err, uint32_t depth) {
  if (!ref) {
    err = "invalid function reference";
    return false;
  }
  std::shared_ptr<const FunctionRef> current = ref;
  std::vector<Value> cur_args = args;
  for (;;) {
    if (depth > caller.config.max_call_depth) {
      err = "call stack exhausted";
      return false;
    }
    if (current->is_host) {
      if (!current->host.call) {
        err = "host function is not callable";
        return false;
      }
      if (cur_args.size() != current->type.params.size()) {
        err = "argument count mismatch";
        return false;
      }
      for (size_t i = 0; i < cur_args.size(); ++i) {
        if (cur_args[i].type != current->type.params[i]) {
          err = "argument type mismatch";
          return false;
        }
      }
      results.clear();
      err.clear();
      bool ok = false;
      try {
        ok = current->host.call(caller, cur_args, results, err);
      } catch (...) {
        err = "host function threw an exception";
        results.clear();
        return false;
      }
      if (!ok) {
        if (err.empty()) err = "host function failed";
        results.clear();
        return false;
      }
      if (results.size() != current->type.results.size()) {
        err = "host function returned wrong number of results";
        results.clear();
        return false;
      }
      for (size_t i = 0; i < results.size(); ++i) {
        if (results[i].type != current->type.results[i]) {
          err = "host function returned wrong result type";
          results.clear();
          return false;
        }
      }
      if (deadline_passed(caller)) {
        err = "execution time limit exceeded";
        results.clear();
        return false;
      }
      return true;
    }
    if (current->instance == nullptr) {
      err = "invalid function reference";
      return false;
    }
    Instance& target = *current->instance;
    if (depth > target.config.max_call_depth) {
      err = "call stack exhausted";
      return false;
    }
    if (deadline_passed(target)) {
      err = "execution time limit exceeded";
      return false;
    }
    TailCall tail;
    if (!run_body(target, current->defined_index, cur_args, results, err, depth, &tail)) {
      return false;
    }
    if (!tail.ref) return true;
    current = std::move(tail.ref);
    cur_args = std::move(tail.args);
  }
}

bool exec_function(Instance& inst, uint32_t func_index, const std::vector<Value>& args,
                   std::vector<Value>& results, std::string& err, uint32_t depth) {
  if (func_index >= inst.function_refs.size()) {
    err = "unknown function";
    return false;
  }
  return invoke_ref(inst, inst.function_refs[func_index], args, results, err, depth);
}

}  // namespace

std::shared_ptr<Memory> make_memory(uint32_t min_pages, int64_t max_pages, bool shared,
                                    std::string* err) {
  if (err) err->clear();
  constexpr uint64_t kMaxPages = 65536;
  if (min_pages > kMaxPages) {
    if (err) *err = "memory size must be at most 65536 pages";
    return nullptr;
  }
  if (max_pages >= 0) {
    if (static_cast<uint64_t>(max_pages) > kMaxPages ||
        static_cast<uint64_t>(max_pages) < min_pages) {
      if (err) *err = "memory maximum invalid";
      return nullptr;
    }
  }
  if (shared && max_pages < 0) {
    if (err) *err = "shared memory requires a maximum";
    return nullptr;
  }
  auto mem = std::make_shared<Memory>();
  mem->type.limits.min = min_pages;
  mem->type.limits.has_max = max_pages >= 0;
  if (max_pages >= 0) mem->type.limits.max = static_cast<uint64_t>(max_pages);
  mem->type.shared = shared;
  mem->bytes.assign(static_cast<size_t>(min_pages) * kPageSize, static_cast<uint8_t>(0));
  return mem;
}

std::shared_ptr<Table> make_table(ValType elem, uint32_t min, int64_t max, std::string* err) {
  if (err) err->clear();
  if (!is_ref(elem)) {
    if (err) *err = "invalid table element type";
    return nullptr;
  }
  if (max >= 0 && static_cast<uint64_t>(max) < min) {
    if (err) *err = "table maximum invalid";
    return nullptr;
  }
  auto table = std::make_shared<Table>();
  table->type.elem = elem;
  table->type.limits.min = min;
  table->type.limits.has_max = max >= 0;
  if (max >= 0) table->type.limits.max = static_cast<uint64_t>(max);
  table->elems.assign(min, Value::null_ref(elem));
  return table;
}

std::shared_ptr<Tag> make_tag(FuncType type) {
  auto tag = std::make_shared<Tag>();
  tag->type = std::move(type);
  return tag;
}

std::shared_ptr<Global> make_global(ValType type, bool mut, Value value) {
  auto glob = std::make_shared<Global>();
  glob->type.type = type;
  glob->type.mut = mut;
  value.type = type;
  glob->value = std::move(value);
  return glob;
}

void ImportObject::add_function(std::string module, std::string name, FuncType type,
                                HostFunction::Callback call) {
  HostImport imp;
  imp.module = std::move(module);
  imp.name = std::move(name);
  imp.kind = HostImport::Kind::Function;
  imp.func_type = std::move(type);
  imp.function.call = std::move(call);
  imports.push_back(std::move(imp));
}

void ImportObject::add_table(std::string module, std::string name,
                             std::shared_ptr<Table> table) {
  HostImport imp;
  imp.module = std::move(module);
  imp.name = std::move(name);
  imp.kind = HostImport::Kind::Table;
  imp.table = std::move(table);
  imports.push_back(std::move(imp));
}

void ImportObject::add_memory(std::string module, std::string name,
                              std::shared_ptr<Memory> memory) {
  HostImport imp;
  imp.module = std::move(module);
  imp.name = std::move(name);
  imp.kind = HostImport::Kind::Memory;
  imp.memory = std::move(memory);
  imports.push_back(std::move(imp));
}

void ImportObject::add_global(std::string module, std::string name,
                              std::shared_ptr<Global> global) {
  HostImport imp;
  imp.module = std::move(module);
  imp.name = std::move(name);
  imp.kind = HostImport::Kind::Global;
  imp.global = std::move(global);
  imports.push_back(std::move(imp));
}

void ImportObject::add_tag(std::string module, std::string name,
                           std::shared_ptr<Tag> tag) {
  HostImport imp;
  imp.module = std::move(module);
  imp.name = std::move(name);
  imp.kind = HostImport::Kind::Tag;
  imp.tag = std::move(tag);
  imports.push_back(std::move(imp));
}

namespace {

bool limits_match(const Limits& expected, const Limits& actual) {
  if (actual.min < expected.min) return false;
  if (expected.has_max) {
    if (!actual.has_max || actual.max > expected.max) return false;
  }
  return true;
}

const HostImport* find_host_import(const ImportObject* obj, const std::string& module,
                                   const std::string& name, uint8_t kind) {
  if (obj == nullptr) return nullptr;
  for (size_t i = obj->imports.size(); i > 0; --i) {
    const HostImport& hi = obj->imports[i - 1];
    if (static_cast<uint8_t>(hi.kind) == kind && hi.module == module && hi.name == name) {
      return &hi;
    }
  }
  return nullptr;
}

bool instantiate_impl(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                      const ImportObject* imports, const RuntimeConfig& config) {
  out = Instance{};
  err.clear();
  if (!mod) {
    err = "null module";
    return false;
  }
  if (!validate(*mod, err)) return false;
  out.module = std::move(mod);
  out.config = config;
  out.fuel = config.fuel;
  if (config.time_limit_ms != 0) out.deadline_ms = now_ms() + config.time_limit_ms;
  const Module& m = *out.module;

  const auto fail = [&](std::string msg) -> bool {
    err = std::move(msg);
    out = Instance{};
    return false;
  };

  // Resolve imports explicitly supplied by the host. There is no ambient
  // import provider: anything not present in the ImportObject fails to link.
  for (const Import& imp : m.imports) {
    const HostImport* hi = find_host_import(imports, imp.module, imp.name, imp.kind);
    if (hi == nullptr) return fail("unknown import: " + imp.module + "." + imp.name);
    const std::string bad = "incompatible import type: " + imp.module + "." + imp.name;
    switch (imp.kind) {
      case 0: {
        if (imp.type_index >= m.types.size()) return fail("invalid function import type");
        const FuncType& expected = m.types[imp.type_index];
        if (hi->func_type != expected || !hi->function.call) return fail(bad);
        auto ref = std::make_shared<FunctionRef>();
        ref->type = expected;
        ref->is_host = true;
        ref->host = hi->function;
        out.function_refs.push_back(std::move(ref));
        break;
      }
      case 1: {
        if (!hi->table) return fail(bad);
        const TableType& actual = hi->table->type;
        if (actual.elem != imp.table.elem || !limits_match(imp.table.limits, actual.limits)) {
          return fail(bad);
        }
        if (hi->table->elems.size() < actual.limits.min) return fail(bad);
        if (actual.limits.has_max && hi->table->elems.size() > actual.limits.max) {
          return fail(bad);
        }
        out.tables.push_back(hi->table);
        break;
      }
      case 2: {
        if (!hi->memory) return fail(bad);
        const MemoryType& actual = hi->memory->type;
        if (actual.shared != imp.memory.shared ||
            !limits_match(imp.memory.limits, actual.limits)) {
          return fail(bad);
        }
        const size_t bytes = hi->memory->bytes.size();
        if (bytes % kPageSize != 0) return fail(bad);
        const uint64_t pages = bytes / kPageSize;
        if (pages < actual.limits.min || pages > 65536 ||
            (actual.limits.has_max && pages > actual.limits.max)) {
          return fail(bad);
        }
        out.memories.push_back(hi->memory);
        break;
      }
      case 3: {
        if (!hi->global) return fail(bad);
        if (!(hi->global->type == imp.global) || hi->global->value.type != imp.global.type) {
          return fail(bad);
        }
        out.globals.push_back(hi->global);
        break;
      }
      case 4: {
        if (!hi->tag) return fail(bad);
        if (imp.type_index >= m.types.size()) return fail("invalid tag import type");
        if (!(hi->tag->type == m.types[imp.type_index])) return fail(bad);
        out.tags.push_back(hi->tag);
        break;
      }
      default:
        return fail("invalid import kind");
    }
  }

  // Function handles: imported functions first, then defined functions.
  for (uint32_t d = 0; d < m.codes.size(); ++d) {
    const uint32_t ti = m.func_types[d];
    if (ti >= m.types.size()) return fail("function type index out of range");
    auto ref = std::make_shared<FunctionRef>();
    ref->type = m.types[ti];
    ref->is_host = false;
    ref->instance = &out;
    ref->defined_index = d;
    out.function_refs.push_back(std::move(ref));
  }

  for (const GlobalDef& g : m.globals) {
    Value v;
    if (!eval_const_value(out, m, g.init, v, err)) {
      out = Instance{};
      return false;
    }
    v.type = g.type.type;
    auto glob = std::make_shared<Global>();
    glob->type = g.type;
    glob->value = std::move(v);
    out.globals.push_back(std::move(glob));
  }

  for (const MemoryType& mt : m.memories) {
    const uint64_t bytes = mt.limits.min * static_cast<uint64_t>(kPageSize);
    if (config.max_memory_bytes != 0 && bytes > config.max_memory_bytes) {
      return fail("memory size exceeds limit");
    }
    auto mem = std::make_shared<Memory>();
    mem->type = mt;
    mem->bytes.assign(static_cast<size_t>(bytes), static_cast<uint8_t>(0));
    out.memories.push_back(std::move(mem));
  }

  for (const TableType& tt : m.tables) {
    const uint64_t n = tt.limits.min;
    if (n > config.max_table_elems) return fail("table size exceeds limit");
    auto table = std::make_shared<Table>();
    table->type = tt;
    table->elems.assign(static_cast<size_t>(n), Value::null_ref(tt.elem));
    out.tables.push_back(std::move(table));
  }

  for (uint32_t ti : m.tags) {
    if (ti >= m.types.size()) return fail("tag type index out of range");
    auto tag = std::make_shared<Tag>();
    tag->type = m.types[ti];
    out.tags.push_back(std::move(tag));
  }

  out.elem_dropped.assign(m.elems.size(), false);
  out.data_dropped.assign(m.data.size(), false);

  // Active element segments.
  for (size_t i = 0; i < m.elems.size(); ++i) {
    const ElemSegment& seg = m.elems[i];
    if (seg.passive || seg.declarative) continue;
    Value off;
    if (!eval_const_value(out, m, seg.offset, off, err)) {
      out = Instance{};
      return false;
    }
    const uint64_t dst = static_cast<uint32_t>(off.as_i32());
    std::vector<Value>& tab = out.tables[seg.table_index]->elems;
    if (dst > tab.size() || seg.init.size() > tab.size() - dst) {
      return fail("element segment does not fit");
    }
    for (size_t k = 0; k < seg.init.size(); ++k) {
      Value v;
      if (!eval_const_value(out, m, seg.init[k], v, err)) {
        out = Instance{};
        return false;
      }
      v.type = seg.ref_type;
      tab[static_cast<size_t>(dst) + k] = std::move(v);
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
    if (!eval_const_value(out, m, seg.offset, off, err)) {
      out = Instance{};
      return false;
    }
    const uint64_t dst = static_cast<uint32_t>(off.as_i32());
    std::vector<uint8_t>& mem = out.memories[seg.memory_index]->bytes;
    if (dst > mem.size() || seg.bytes.size() > mem.size() - dst) {
      return fail("data segment does not fit");
    }
    if (!seg.bytes.empty()) {
      std::memcpy(mem.data() + dst, seg.bytes.data(), seg.bytes.size());
    }
    out.data_dropped[i] = true;
  }

  if (m.has_start) {
    std::vector<Value> results;
    bool started = false;
    try {
      started = exec_function(out, m.start, {}, results, err, 0);
    } catch (const WasmException&) {
      err = "uncaught exception";
      out = Instance{};
      return false;
    }
    if (!started) {
      out = Instance{};
      return false;
    }
  }
  return true;
}

}  // namespace

bool instantiate(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                 const RuntimeConfig& config) {
  return instantiate_impl(std::move(mod), out, err, nullptr, config);
}

bool instantiate(std::shared_ptr<const Module> mod, Instance& out, std::string& err,
                 const ImportObject& imports, const RuntimeConfig& config) {
  return instantiate_impl(std::move(mod), out, err, &imports, config);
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
  if (func_index >= m.total_funcs() || func_index >= inst.function_refs.size()) {
    err = "unknown function";
    return false;
  }
  const std::shared_ptr<const FunctionRef> ref = inst.function_refs[func_index];
  if (!ref) {
    err = "unknown function";
    return false;
  }
  if (args.size() != ref->type.params.size()) {
    err = "argument count mismatch";
    return false;
  }
  for (size_t i = 0; i < args.size(); ++i) {
    if (args[i].type != ref->type.params[i]) {
      err = "argument type mismatch";
      return false;
    }
  }
  inst.fuel = inst.config.fuel;
  inst.deadline_ms = inst.config.time_limit_ms != 0
                         ? now_ms() + inst.config.time_limit_ms
                         : 0;
  bool ok = false;
  try {
    ok = invoke_ref(inst, ref, args, results, err, 0);
  } catch (const WasmException&) {
    err = "uncaught exception";
    results.clear();
    return false;
  }
  if (ok) {
    results.resize(ref->type.results.size());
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
