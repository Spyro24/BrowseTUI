// Unit tests for the WebAssembly engine (decoder, validator, interpreter).
// Built as btui_wasm_test and run via CTest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "wasm/wasm.hpp"

using namespace btui::wasm;

namespace {

using Bytes = std::vector<uint8_t>;

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
    }                                                                            \
  } while (0)

void put_u32(Bytes& b, uint32_t v) {
  do {
    uint8_t byte = static_cast<uint8_t>(v & 0x7Fu);
    v >>= 7;
    if (v != 0) byte |= 0x80u;
    b.push_back(byte);
  } while (v != 0);
}

void put_s32(Bytes& b, int32_t v) {
  for (;;) {
    uint8_t byte = static_cast<uint8_t>(v & 0x7F);
    v >>= 7;
    const bool done = (v == 0 && (byte & 0x40u) == 0) || (v == -1 && (byte & 0x40u) != 0);
    if (!done) byte |= 0x80u;
    b.push_back(byte);
    if (done) break;
  }
}

void put_name(Bytes& b, std::string_view s) {
  put_u32(b, static_cast<uint32_t>(s.size()));
  b.insert(b.end(), s.begin(), s.end());
}

void put_bytes(Bytes& b, std::string_view s) {
  b.insert(b.end(), s.begin(), s.end());
}

void put_f32(Bytes& b, float v) {
  uint32_t bits = 0;
  std::memcpy(&bits, &v, 4);
  for (int i = 0; i < 4; ++i) b.push_back(static_cast<uint8_t>(bits >> (8 * i)));
}

void emit_op(Bytes& b, Op o) {
  const uint16_t raw = static_cast<uint16_t>(o);
  if ((raw & 0xFF00u) == 0xFC00u) {
    b.push_back(0xFC);
    put_u32(b, raw & 0xFFu);
  } else {
    b.push_back(static_cast<uint8_t>(raw));
  }
}

Bytes instr_i32(int32_t v) {
  Bytes b;
  emit_op(b, Op::I32Const);
  put_s32(b, v);
  return b;
}
Bytes instr_f32(float v) {
  Bytes b;
  emit_op(b, Op::F32Const);
  put_f32(b, v);
  return b;
}
void append(Bytes& dst, const Bytes& src) { dst.insert(dst.end(), src.begin(), src.end()); }

Bytes instr_call(uint32_t idx) {
  Bytes b;
  emit_op(b, Op::Call);
  put_u32(b, idx);
  return b;
}
Bytes instr_local_get(uint32_t idx) {
  Bytes b;
  emit_op(b, Op::LocalGet);
  put_u32(b, idx);
  return b;
}
Bytes instr_global_get(uint32_t idx) {
  Bytes b;
  emit_op(b, Op::GlobalGet);
  put_u32(b, idx);
  return b;
}
Bytes instr_global_set(uint32_t idx) {
  Bytes b;
  emit_op(b, Op::GlobalSet);
  put_u32(b, idx);
  return b;
}
Bytes instr_throw(uint32_t tag) {
  Bytes b;
  emit_op(b, Op::Throw);
  put_u32(b, tag);
  return b;
}
Bytes instr_rethrow(uint32_t depth) {
  Bytes b;
  emit_op(b, Op::Rethrow);
  put_u32(b, depth);
  return b;
}
Bytes instr_catch(uint32_t tag) {
  Bytes b;
  emit_op(b, Op::Catch);
  put_u32(b, tag);
  return b;
}

void put_limits(Bytes& b, uint32_t min, int64_t max) {
  if (max < 0) {
    b.push_back(0x00);
    put_u32(b, min);
  } else {
    b.push_back(0x01);
    put_u32(b, min);
    put_u32(b, static_cast<uint32_t>(max));
  }
}

void emit_blocktype(Bytes& b, int32_t bt) {
  put_s32(b, bt);
}

void emit_memarg(Bytes& b, uint32_t align, uint32_t offset, uint32_t memidx = 0) {
  if (memidx == 0) {
    put_u32(b, align);
  } else {
    put_u32(b, align | 0x40u);
    put_u32(b, memidx);
  }
  put_u32(b, offset);
}

struct ModBuilder {
  Bytes type_entries, func_entries, table_entries, mem_entries, global_entries,
      export_entries, elem_entries, code_entries, data_entries, import_entries,
      tag_entries;
  uint32_t ntypes = 0, nfuncs = 0, ntables = 0, nmems = 0, nglobals = 0, nexports = 0,
           nelems = 0, ncodes = 0, ndatas = 0, nimports = 0, ntags = 0;
  bool has_start = false;
  uint32_t start = 0;

  uint32_t add_type(const Bytes& params, const Bytes& results) {
    type_entries.push_back(0x60);
    put_u32(type_entries, static_cast<uint32_t>(params.size()));
    append(type_entries, params);
    put_u32(type_entries, static_cast<uint32_t>(results.size()));
    append(type_entries, results);
    return ntypes++;
  }
  uint32_t add_func(uint32_t type_idx, const Bytes& body, const Bytes& locals = Bytes{0}) {
    put_u32(func_entries, type_idx);
    Bytes entry;
    append(entry, locals);
    append(entry, body);
    entry.push_back(0x0B);
    put_u32(code_entries, static_cast<uint32_t>(entry.size()));
    append(code_entries, entry);
    ++ncodes;
    return nfuncs++ + 0;
  }
  uint32_t add_table(uint8_t elem, uint32_t min, int64_t max = -1) {
    table_entries.push_back(elem);
    if (max < 0) {
      table_entries.push_back(0x00);
      put_u32(table_entries, min);
    } else {
      table_entries.push_back(0x01);
      put_u32(table_entries, min);
      put_u32(table_entries, static_cast<uint32_t>(max));
    }
    return ntables++;
  }
  uint32_t add_memory(uint32_t min, int64_t max = -1) {
    if (max < 0) {
      mem_entries.push_back(0x00);
      put_u32(mem_entries, min);
    } else {
      mem_entries.push_back(0x01);
      put_u32(mem_entries, min);
      put_u32(mem_entries, static_cast<uint32_t>(max));
    }
    return nmems++;
  }
  uint32_t add_global(uint8_t vt, bool mut, const Bytes& init) {
    global_entries.push_back(vt);
    global_entries.push_back(mut ? 0x01 : 0x00);
    append(global_entries, init);
    global_entries.push_back(0x0B);
    return nglobals++;
  }
  void add_export(std::string_view name, uint8_t kind, uint32_t index) {
    put_name(export_entries, name);
    export_entries.push_back(kind);
    put_u32(export_entries, index);
    ++nexports;
  }
  uint32_t add_tag(uint32_t type_idx) {
    tag_entries.push_back(0x00);
    put_u32(tag_entries, type_idx);
    return ntags++;
  }
  void add_import_func(std::string_view mod, std::string_view name, uint32_t type_idx) {
    put_name(import_entries, mod);
    put_name(import_entries, name);
    import_entries.push_back(0x00);
    put_u32(import_entries, type_idx);
    ++nimports;
  }
  void add_import_table(std::string_view mod, std::string_view name, uint8_t elem,
                        uint32_t min, int64_t max = -1) {
    put_name(import_entries, mod);
    put_name(import_entries, name);
    import_entries.push_back(0x01);
    import_entries.push_back(elem);
    put_limits(import_entries, min, max);
    ++nimports;
  }
  void add_import_memory(std::string_view mod, std::string_view name, uint32_t min,
                         int64_t max = -1) {
    put_name(import_entries, mod);
    put_name(import_entries, name);
    import_entries.push_back(0x02);
    put_limits(import_entries, min, max);
    ++nimports;
  }
  void add_import_global(std::string_view mod, std::string_view name, uint8_t vt, bool mut) {
    put_name(import_entries, mod);
    put_name(import_entries, name);
    import_entries.push_back(0x03);
    import_entries.push_back(vt);
    import_entries.push_back(mut ? 0x01 : 0x00);
    ++nimports;
  }
  void add_import_tag(std::string_view mod, std::string_view name, uint32_t type_idx) {
    put_name(import_entries, mod);
    put_name(import_entries, name);
    import_entries.push_back(0x04);
    import_entries.push_back(0x00);
    put_u32(import_entries, type_idx);
    ++nimports;
  }
  void add_elem_active(uint32_t table_idx, int32_t offset, const std::vector<uint32_t>& funcs) {
    if (table_idx == 0) {
      elem_entries.push_back(0x00);
      elem_entries.push_back(0x41);
      put_s32(elem_entries, offset);
      elem_entries.push_back(0x0B);
    } else {
      elem_entries.push_back(0x02);
      put_u32(elem_entries, table_idx);
      elem_entries.push_back(0x41);
      put_s32(elem_entries, offset);
      elem_entries.push_back(0x0B);
      elem_entries.push_back(0x00);
    }
    put_u32(elem_entries, static_cast<uint32_t>(funcs.size()));
    for (uint32_t f : funcs) put_u32(elem_entries, f);
    ++nelems;
  }
  void add_elem_passive(const std::vector<uint32_t>& funcs) {
    elem_entries.push_back(0x01);
    elem_entries.push_back(0x00);
    put_u32(elem_entries, static_cast<uint32_t>(funcs.size()));
    for (uint32_t f : funcs) put_u32(elem_entries, f);
    ++nelems;
  }
  void add_data_active(uint32_t mem_idx, int32_t offset, std::string_view bytes) {
    if (mem_idx == 0) {
      data_entries.push_back(0x00);
      data_entries.push_back(0x41);
      put_s32(data_entries, offset);
      data_entries.push_back(0x0B);
    } else {
      data_entries.push_back(0x02);
      put_u32(data_entries, mem_idx);
      data_entries.push_back(0x41);
      put_s32(data_entries, offset);
      data_entries.push_back(0x0B);
    }
    put_u32(data_entries, static_cast<uint32_t>(bytes.size()));
    put_bytes(data_entries, bytes);
    ++ndatas;
  }
  void add_data_passive(std::string_view bytes) {
    data_entries.push_back(0x01);
    put_u32(data_entries, static_cast<uint32_t>(bytes.size()));
    put_bytes(data_entries, bytes);
    ++ndatas;
  }
  void set_start(uint32_t func_idx) {
    has_start = true;
    start = func_idx;
  }

  static void emit_section(Bytes& out, uint8_t id, const Bytes& entries, uint32_t count) {
    Bytes payload;
    put_u32(payload, count);
    append(payload, entries);
    out.push_back(id);
    put_u32(out, static_cast<uint32_t>(payload.size()));
    append(out, payload);
  }

  Bytes build() const {
    Bytes out;
    out.push_back(0x00);
    out.push_back(0x61);
    out.push_back(0x73);
    out.push_back(0x6D);
    out.push_back(0x01);
    out.push_back(0x00);
    out.push_back(0x00);
    out.push_back(0x00);
    if (ntypes > 0) emit_section(out, 1, type_entries, ntypes);
    if (nimports > 0) emit_section(out, 2, import_entries, nimports);
    if (nfuncs > 0) emit_section(out, 3, func_entries, nfuncs);
    if (ntables > 0) emit_section(out, 4, table_entries, ntables);
    if (nmems > 0) emit_section(out, 5, mem_entries, nmems);
    if (ntags > 0) emit_section(out, 13, tag_entries, ntags);
    if (nglobals > 0) emit_section(out, 6, global_entries, nglobals);
    if (nexports > 0) emit_section(out, 7, export_entries, nexports);
    if (has_start) {
      Bytes payload;
      put_u32(payload, start);
      out.push_back(8);
      put_u32(out, static_cast<uint32_t>(payload.size()));
      append(out, payload);
    }
    if (nelems > 0) emit_section(out, 9, elem_entries, nelems);
    if (ndatas > 0) {
      Bytes payload;
      put_u32(payload, ndatas);
      out.push_back(12);
      put_u32(out, static_cast<uint32_t>(payload.size()));
      append(out, payload);
    }
    if (ncodes > 0) emit_section(out, 10, code_entries, ncodes);
    if (ndatas > 0) emit_section(out, 11, data_entries, ndatas);
    return out;
  }
};

std::string_view sv(const Bytes& b) {
  return std::string_view(reinterpret_cast<const char*>(b.data()), b.size());
}

struct RunResult {
  bool ok = false;
  std::vector<Value> vals;
  std::string err;
};

RunResult run_module(const Bytes& bin, std::string_view name, std::vector<Value> args = {},
                     const RuntimeConfig& cfg = {}) {
  RunResult rr;
  Module mod;
  if (!decode_and_validate(sv(bin), mod, rr.err)) return rr;
  auto sp = std::make_shared<Module>(std::move(mod));
  Instance inst;
  if (!instantiate(sp, inst, rr.err, cfg)) return rr;
  if (!invoke_export(inst, name, args, rr.vals, rr.err)) return rr;
  rr.ok = true;
  return rr;
}

bool decode_fails(const Bytes& bin, std::string_view expect = {}) {
  Module mod;
  std::string err;
  const bool ok = decode(sv(bin), mod, err);
  if (ok) return false;
  if (!expect.empty() && err.find(expect) == std::string::npos) return false;
  return true;
}

bool validate_fails(const Bytes& bin) {
  Module mod;
  std::string err;
  return !decode_and_validate(sv(bin), mod, err) && !err.empty();
}

Bytes bin_module(ValType param, ValType result, Op o) {
  ModBuilder m;
  const Bytes p = {static_cast<uint8_t>(param), static_cast<uint8_t>(param)};
  const uint32_t t = m.add_type(p, {static_cast<uint8_t>(result)});
  Bytes c;
  emit_op(c, Op::LocalGet);
  put_u32(c, 0);
  emit_op(c, Op::LocalGet);
  put_u32(c, 1);
  emit_op(c, o);
  m.add_func(t, c);
  m.add_export("f", 0, 0);
  return m.build();
}

Bytes un_module(ValType param, ValType result, Op o) {
  ModBuilder m;
  const uint32_t t = m.add_type({static_cast<uint8_t>(param)}, {static_cast<uint8_t>(result)});
  Bytes c;
  emit_op(c, Op::LocalGet);
  put_u32(c, 0);
  emit_op(c, o);
  m.add_func(t, c);
  m.add_export("f", 0, 0);
  return m.build();
}

void expect_i32_bin(Op o, int32_t a, int32_t b, int32_t want) {
  const RunResult r = run_module(bin_module(ValType::I32, ValType::I32, o), "f",
                                 {Value::i32(a), Value::i32(b)});
  if (!r.ok || r.vals.size() != 1 || r.vals[0].as_i32() != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL i32 bin op 0x%X (%d,%d): ok=%d err=%s\n",
                 static_cast<unsigned>(static_cast<uint16_t>(o)), a, b, r.ok ? 1 : 0,
                 r.err.c_str());
  }
  ++g_checks;
}

void expect_i64_bin(Op o, int64_t a, int64_t b, int64_t want) {
  const RunResult r = run_module(bin_module(ValType::I64, ValType::I64, o), "f",
                                 {Value::i64(a), Value::i64(b)});
  if (!r.ok || r.vals.size() != 1 || r.vals[0].as_i64() != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL i64 bin op 0x%X (%lld,%lld): ok=%d err=%s\n",
                 static_cast<unsigned>(static_cast<uint16_t>(o)), static_cast<long long>(a),
                 static_cast<long long>(b), r.ok ? 1 : 0, r.err.c_str());
  }
  ++g_checks;
}

void expect_i32_un(Op o, int32_t a, int32_t want) {
  const RunResult r = run_module(un_module(ValType::I32, ValType::I32, o), "f",
                                 {Value::i32(a)});
  CHECK(r.ok);
  CHECK(r.vals.size() == 1 && r.vals[0].as_i32() == want);
}

void expect_i64_un(Op o, int64_t a, int64_t want) {
  const RunResult r = run_module(un_module(ValType::I64, ValType::I64, o), "f",
                                 {Value::i64(a)});
  CHECK(r.ok);
  CHECK(r.vals.size() == 1 && r.vals[0].as_i64() == want);
}

void test_decode_and_validate() {
  // Minimal empty module.
  ModBuilder empty;
  Module mod;
  std::string err;
  CHECK(decode_and_validate(sv(empty.build()), mod, err));

  // Bad magic / version / truncation.
  CHECK(decode_fails(Bytes{}));
  CHECK(decode_fails(Bytes{0x00, 0x61, 0x73, 0x6E, 0x01, 0x00, 0x00, 0x00}));
  CHECK(decode_fails(Bytes{0x00, 0x61, 0x73, 0x6D, 0x02, 0x00, 0x00, 0x00}));
  {
    Bytes trunc = empty.build();
    trunc.pop_back();
    CHECK(decode_fails(trunc));
  }
  // Unterminated LEB section size.
  {
    Bytes b = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, 0x01, 0x80};
    CHECK(decode_fails(b));
  }
  // Unknown section id.
  {
    Bytes b = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, 0x0D, 0x00};
    CHECK(decode_fails(b));
  }
  // Out-of-order sections (func before type).
  {
    Bytes b = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, 0x03, 0x01, 0x00,
               0x01, 0x01, 0x00};
    CHECK(decode_fails(b));
  }
  // Section length past end.
  {
    Bytes b = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, 0x01, 0x05, 0x00};
    CHECK(decode_fails(b));
  }
  // Invalid UTF-8 in export name.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    m.add_func(t, Bytes{});
    m.add_export(std::string("a\xFF", 2), 0, 0);
    CHECK(decode_fails(m.build()));
  }
  // Section size mismatch (extra bytes in type section).
  {
    ModBuilder m;
    m.add_type({}, {});
    // Rewrite section 1 payload to claim one extra byte.
    Bytes bad = {0x00, 0x61, 0x73, 0x6D, 0x01, 0x00, 0x00, 0x00, 0x01, 0x04, 0x01, 0x60,
                 0x00, 0x00, 0x00};
    CHECK(decode_fails(bad));
  }

  // Validation: result type mismatch.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {0x7F});
    m.add_func(t, instr_f32(1.0f));
    CHECK(validate_fails(m.build()));
  }
  // Validation: operand stack underflow.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {0x7F});
    Bytes body;
    emit_op(body, Op::I32Add);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: invalid branch depth.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes body;
    body.push_back(0x02);
    body.push_back(0x40);
    emit_op(body, Op::Br);
    put_u32(body, 2);
    body.push_back(0x0B);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: alignment larger than natural.
  {
    ModBuilder m;
    m.add_memory(1);
    const uint32_t t = m.add_type({}, {0x7F});
    Bytes body = instr_i32(0);
    body.push_back(0x28);  // i32.load
    put_u32(body, 3);
    put_u32(body, 0);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: load without memory.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {0x7F});
    Bytes body = instr_i32(0);
    body.push_back(0x28);
    put_u32(body, 2);
    put_u32(body, 0);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: duplicate export names.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    m.add_func(t, Bytes{});
    m.add_export("x", 0, 0);
    m.add_export("x", 0, 0);
    CHECK(validate_fails(m.build()));
  }
  // Validation: start function with parameters.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {});
    m.add_func(t, Bytes{});
    m.set_start(0);
    CHECK(validate_fails(m.build()));
  }
  // Validation: constant expression global.get must reference an imported global.
  {
    ModBuilder m;
    Bytes init;
    emit_op(init, Op::GlobalGet);
    put_u32(init, 0);
    m.add_global(0x7F, false, init);
    CHECK(validate_fails(m.build()));
  }
  // Validation: global.set on immutable global.
  {
    ModBuilder m;
    m.add_global(0x7F, false, instr_i32(5));
    const uint32_t t = m.add_type({}, {});
    Bytes body = instr_i32(1);
    emit_op(body, Op::GlobalSet);
    put_u32(body, 0);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: call_indirect requires funcref table.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    m.add_table(0x6F, 1);  // externref table
    Bytes body = instr_i32(0);
    emit_op(body, Op::CallIndirect);
    put_u32(body, t);
    put_u32(body, 0);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
  // Validation: malformed br_table target.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes body = instr_i32(0);
    emit_op(body, Op::BrTable);
    put_u32(body, 1);
    put_u32(body, 5);
    put_u32(body, 0);
    m.add_func(t, body);
    CHECK(validate_fails(m.build()));
  }
}

void test_integer_ops() {
  expect_i32_bin(Op::I32Add, 40, 2, 42);
  expect_i32_bin(Op::I32Sub, 40, 2, 38);
  expect_i32_bin(Op::I32Mul, 6, 7, 42);
  expect_i32_bin(Op::I32DivS, -7, 2, -3);
  expect_i32_bin(Op::I32DivU, -1, 2, static_cast<int32_t>(0x7FFFFFFFu));
  expect_i32_bin(Op::I32RemS, -7, 3, -1);
  expect_i32_bin(Op::I32RemU, -1, 2, 1);
  expect_i32_bin(Op::I32And, 0xF0, 0x3C, 0x30);
  expect_i32_bin(Op::I32Or, 0xF0, 0x0F, 0xFF);
  expect_i32_bin(Op::I32Xor, 0xFF, 0x0F, 0xF0);
  expect_i32_bin(Op::I32Shl, 1, 31, static_cast<int32_t>(0x80000000u));
  expect_i32_bin(Op::I32Shl, 1, 32, 1);
  expect_i32_bin(Op::I32ShrS, -8, 1, -4);
  expect_i32_bin(Op::I32ShrU, -8, 1, static_cast<int32_t>(0x7FFFFFFCu));
  expect_i32_bin(Op::I32Rotl, 1, 1, 2);
  expect_i32_bin(Op::I32Rotr, 1, 1, static_cast<int32_t>(0x80000000u));
  expect_i32_bin(Op::I32Eq, 5, 5, 1);
  expect_i32_bin(Op::I32Ne, 5, 5, 0);
  expect_i32_bin(Op::I32LtS, -1, 0, 1);
  expect_i32_bin(Op::I32LtU, -1, 0, 0);
  expect_i32_bin(Op::I32GtS, 0, -1, 1);
  expect_i32_bin(Op::I32GtU, 0, -1, 0);
  expect_i32_bin(Op::I32LeS, -1, -1, 1);
  expect_i32_bin(Op::I32LeU, 1, 0, 0);
  expect_i32_bin(Op::I32GeS, 0, -1, 1);
  expect_i32_bin(Op::I32GeU, -1, 0, 1);
  expect_i32_un(Op::I32Eqz, 0, 1);
  expect_i32_un(Op::I32Eqz, 5, 0);
  expect_i32_un(Op::I32Clz, 1, 31);
  expect_i32_un(Op::I32Clz, 0, 32);
  expect_i32_un(Op::I32Ctz, 8, 3);
  expect_i32_un(Op::I32Ctz, 0, 32);
  expect_i32_un(Op::I32Popcnt, -1, 32);

  expect_i64_bin(Op::I64Add, 40, 2, 42);
  expect_i64_bin(Op::I64Sub, 40, 2, 38);
  expect_i64_bin(Op::I64Mul, 6, 7, 42);
  expect_i64_bin(Op::I64Mul, INT64_MAX, 2, -2);
  expect_i64_bin(Op::I64DivS, -7, 2, -3);
  expect_i64_bin(Op::I64DivU, -1, 2, static_cast<int64_t>(0x7FFFFFFFFFFFFFFFull));
  expect_i64_bin(Op::I64RemS, -7, 3, -1);
  expect_i64_bin(Op::I64RemU, -1, 2, 1);
  expect_i64_bin(Op::I64And, 0xF0, 0x3C, 0x30);
  expect_i64_bin(Op::I64Or, 0xF0, 0x0F, 0xFF);
  expect_i64_bin(Op::I64Xor, 0xFF, 0x0F, 0xF0);
  expect_i64_bin(Op::I64Shl, 1, 64, 1);
  expect_i64_bin(Op::I64Shl, 1, 63, INT64_MIN);
  expect_i64_bin(Op::I64ShrS, -8, 1, -4);
  expect_i64_bin(Op::I64ShrU, -8, 1, static_cast<int64_t>(0x7FFFFFFFFFFFFFFCull));
  expect_i64_bin(Op::I64Rotl, 1, 1, 2);
  expect_i64_bin(Op::I64Rotr, 1, 1, static_cast<int64_t>(0x8000000000000000ull));
  {
    const RunResult r = run_module(bin_module(ValType::I64, ValType::I32, Op::I64Eq), "f",
                                   {Value::i64(5), Value::i64(5)});
    CHECK(r.ok && r.vals[0].as_i32() == 1);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I64, ValType::I32, Op::I64LtS), "f",
                                   {Value::i64(-1), Value::i64(0)});
    CHECK(r.ok && r.vals[0].as_i32() == 1);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I64, ValType::I32, Op::I64LtU), "f",
                                   {Value::i64(-1), Value::i64(0)});
    CHECK(r.ok && r.vals[0].as_i32() == 0);
  }
  {
    const RunResult r = run_module(un_module(ValType::I64, ValType::I32, Op::I64Eqz), "f",
                                   {Value::i64(0)});
    CHECK(r.ok && r.vals[0].as_i32() == 1);
  }
  expect_i64_un(Op::I64Clz, 1, 63);
  expect_i64_un(Op::I64Ctz, 8, 3);
  expect_i64_un(Op::I64Popcnt, -1, 64);

  // Traps.
  {
    const RunResult r = run_module(bin_module(ValType::I32, ValType::I32, Op::I32DivS), "f",
                                   {Value::i32(1), Value::i32(0)});
    CHECK(!r.ok && r.err.find("divide by zero") != std::string::npos);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I64, ValType::I64, Op::I64DivS), "f",
                                   {Value::i64(INT64_MIN), Value::i64(-1)});
    CHECK(!r.ok && r.err.find("integer overflow") != std::string::npos);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I32, ValType::I32, Op::I32DivS), "f",
                                   {Value::i32(INT32_MIN), Value::i32(-1)});
    CHECK(!r.ok && r.err.find("integer overflow") != std::string::npos);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I32, ValType::I32, Op::I32RemS), "f",
                                   {Value::i32(INT32_MIN), Value::i32(-1)});
    CHECK(r.ok && r.vals[0].as_i32() == 0);
  }
  {
    const RunResult r = run_module(bin_module(ValType::I64, ValType::I64, Op::I64RemS), "f",
                                   {Value::i64(INT64_MIN), Value::i64(-1)});
    CHECK(r.ok && r.vals[0].as_i64() == 0);
  }
}

void test_float_ops() {
  // f32 arithmetic.
  {
    const RunResult r = run_module(bin_module(ValType::F32, ValType::F32, Op::F32Add), "f",
                                   {Value::f32(1.5f), Value::f32(2.25f)});
    CHECK(r.ok && r.vals[0].as_f32() == 3.75f);
  }
  {
    const RunResult r = run_module(bin_module(ValType::F64, ValType::F64, Op::F64Div), "f",
                                   {Value::f64(7.0), Value::f64(2.0)});
    CHECK(r.ok && r.vals[0].as_f64() == 3.5);
  }
  {
    const RunResult r = run_module(bin_module(ValType::F64, ValType::F64, Op::F64Mul), "f",
                                   {Value::f64(-3.0), Value::f64(2.0)});
    CHECK(r.ok && r.vals[0].as_f64() == -6.0);
  }
  // f32 min/max with signed zeros and NaN.
  {
    const RunResult r = run_module(bin_module(ValType::F32, ValType::F32, Op::F32Min), "f",
                                   {Value::f32(-0.0f), Value::f32(0.0f)});
    CHECK(r.ok && static_cast<uint32_t>(r.vals[0].bits) == 0x80000000u);
  }
  {
    const RunResult r = run_module(bin_module(ValType::F32, ValType::F32, Op::F32Max), "f",
                                   {Value::f32(-0.0f), Value::f32(0.0f)});
    CHECK(r.ok && static_cast<uint32_t>(r.vals[0].bits) == 0u);
  }
  {
    const RunResult r = run_module(bin_module(ValType::F64, ValType::F64, Op::F64Max), "f",
                                   {Value::f64(0.0 / 0.0), Value::f64(1.0)});
    CHECK(r.ok && std::isnan(r.vals[0].as_f64()));
  }
  {
    const RunResult r = run_module(bin_module(ValType::F32, ValType::F32, Op::F32Min), "f",
                                   {Value::f32(0.0 / 0.0f), Value::f32(1.0f)});
    CHECK(r.ok && std::isnan(r.vals[0].as_f32()));
  }
  // Unary floats.
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::F32, Op::F32Abs), "f",
                                   {Value::f32(-2.5f)});
    CHECK(r.ok && r.vals[0].as_f32() == 2.5f);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::F64, Op::F64Neg), "f",
                                   {Value::f64(2.5)});
    CHECK(r.ok && r.vals[0].as_f64() == -2.5);
  }
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::F32, Op::F32Nearest), "f",
                                   {Value::f32(2.5f)});
    CHECK(r.ok && r.vals[0].as_f32() == 2.0f);
  }
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::F32, Op::F32Nearest), "f",
                                   {Value::f32(3.5f)});
    CHECK(r.ok && r.vals[0].as_f32() == 4.0f);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::F64, Op::F64Sqrt), "f",
                                   {Value::f64(9.0)});
    CHECK(r.ok && r.vals[0].as_f64() == 3.0);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::F64, Op::F64Ceil), "f",
                                   {Value::f64(1.2)});
    CHECK(r.ok && r.vals[0].as_f64() == 2.0);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::F64, Op::F64Floor), "f",
                                   {Value::f64(-1.2)});
    CHECK(r.ok && r.vals[0].as_f64() == -2.0);
  }
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::F32, Op::F32Trunc), "f",
                                   {Value::f32(-1.9f)});
    CHECK(r.ok && r.vals[0].as_f32() == -1.0f);
  }
  {
    const RunResult r = run_module(bin_module(ValType::F64, ValType::F64, Op::F64Copysign),
                                   "f", {Value::f64(3.0), Value::f64(-0.0)});
    CHECK(r.ok && r.vals[0].as_f64() == -3.0);
  }
  // Comparisons with NaN.
  {
    const float nan = 0.0f / 0.0f;
    const RunResult eq = run_module(bin_module(ValType::F32, ValType::I32, Op::F32Eq), "f",
                                    {Value::f32(nan), Value::f32(nan)});
    CHECK(eq.ok && eq.vals[0].as_i32() == 0);
    const RunResult ne = run_module(bin_module(ValType::F32, ValType::I32, Op::F32Ne), "f",
                                    {Value::f32(nan), Value::f32(nan)});
    CHECK(ne.ok && ne.vals[0].as_i32() == 1);
    const RunResult lt = run_module(bin_module(ValType::F64, ValType::I32, Op::F64Lt), "f",
                                    {Value::f64(nan), Value::f64(1.0)});
    CHECK(lt.ok && lt.vals[0].as_i32() == 0);
  }
}

void test_conversions() {
  {
    const RunResult r = run_module(un_module(ValType::I64, ValType::I32, Op::I32WrapI64),
                                   "f", {Value::i64(0x100000001LL)});
    CHECK(r.ok && r.vals[0].as_i32() == 1);
  }
  {
    const RunResult r = run_module(un_module(ValType::I32, ValType::I64, Op::I64ExtendI32S),
                                   "f", {Value::i32(-1)});
    CHECK(r.ok && r.vals[0].as_i64() == -1);
  }
  {
    const RunResult r = run_module(un_module(ValType::I32, ValType::I64, Op::I64ExtendI32U),
                                   "f", {Value::i32(-1)});
    CHECK(r.ok && r.vals[0].as_i64() == 4294967295LL);
  }
  {
    const RunResult r = run_module(un_module(ValType::I32, ValType::F64, Op::F64ConvertI32U),
                                   "f", {Value::i32(-1)});
    CHECK(r.ok && r.vals[0].as_f64() == 4294967295.0);
  }
  {
    const RunResult r = run_module(un_module(ValType::I32, ValType::F32, Op::F32ConvertI32S),
                                   "f", {Value::i32(-2)});
    CHECK(r.ok && r.vals[0].as_f32() == -2.0f);
  }
  {
    const RunResult r = run_module(un_module(ValType::I64, ValType::F64, Op::F64ConvertI64S),
                                   "f", {Value::i64(-7)});
    CHECK(r.ok && r.vals[0].as_f64() == -7.0);
  }
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::F64, Op::F64PromoteF32),
                                   "f", {Value::f32(1.5f)});
    CHECK(r.ok && r.vals[0].as_f64() == 1.5);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::F32, Op::F32DemoteF64),
                                   "f", {Value::f64(1.5)});
    CHECK(r.ok && r.vals[0].as_f32() == 1.5f);
  }
  // Trapping truncation.
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncF64S),
                                   "f", {Value::f64(3.9)});
    CHECK(r.ok && r.vals[0].as_i32() == 3);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncF64S),
                                   "f", {Value::f64(-3.9)});
    CHECK(r.ok && r.vals[0].as_i32() == -3);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncF64S),
                                   "f", {Value::f64(1e20)});
    CHECK(!r.ok && r.err.find("integer overflow") != std::string::npos);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncF64S),
                                   "f", {Value::f64(0.0 / 0.0)});
    CHECK(!r.ok && r.err.find("invalid conversion") != std::string::npos);
  }
  {
    const RunResult r = run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncF64U),
                                   "f", {Value::f64(-1.0)});
    CHECK(!r.ok);
  }
  {
    const RunResult r = run_module(un_module(ValType::F32, ValType::I64, Op::I64TruncF32S),
                                   "f", {Value::f32(1e20f)});
    CHECK(!r.ok);
  }
  // Saturating truncation.
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncSatF64S), "f",
                   {Value::f64(0.0 / 0.0)});
    CHECK(r.ok && r.vals[0].as_i32() == 0);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncSatF64S), "f",
                   {Value::f64(-1e20)});
    CHECK(r.ok && r.vals[0].as_i32() == INT32_MIN);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncSatF64S), "f",
                   {Value::f64(1e20)});
    CHECK(r.ok && r.vals[0].as_i32() == INT32_MAX);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I32, Op::I32TruncSatF64U), "f",
                   {Value::f64(1e20)});
    CHECK(r.ok && static_cast<uint32_t>(r.vals[0].as_i32()) == 0xFFFFFFFFu);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I64, Op::I64TruncSatF64S), "f",
                   {Value::f64(1e300)});
    CHECK(r.ok && r.vals[0].as_i64() == INT64_MAX);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F32, ValType::I64, Op::I64TruncSatF32U), "f",
                   {Value::f32(-5.0f)});
    CHECK(r.ok && r.vals[0].as_i64() == 0);
  }
  // Reinterpretation.
  {
    const RunResult r =
        run_module(un_module(ValType::F32, ValType::I32, Op::I32ReinterpretF32), "f",
                   {Value::f32(1.0f)});
    CHECK(r.ok && static_cast<uint32_t>(r.vals[0].as_i32()) == 0x3F800000u);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::I32, ValType::F32, Op::F32ReinterpretI32), "f",
                   {Value::i32(0x3F800000)});
    CHECK(r.ok && r.vals[0].as_f32() == 1.0f);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::F64, ValType::I64, Op::I64ReinterpretF64), "f",
                   {Value::f64(1.0)});
    CHECK(r.ok && r.vals[0].as_i64() == 0x3FF0000000000000LL);
  }
  {
    const RunResult r =
        run_module(un_module(ValType::I64, ValType::F64, Op::F64ReinterpretI64), "f",
                   {Value::i64(0x3FF0000000000000LL)});
    CHECK(r.ok && r.vals[0].as_f64() == 1.0);
  }
  // Sign extension.
  expect_i32_un(Op::I32Extend8S, 0xFF, -1);
  expect_i32_un(Op::I32Extend16S, 0x8000, -32768);
  expect_i64_un(Op::I64Extend8S, 0xFF, -1);
  expect_i64_un(Op::I64Extend16S, 0x8000, -32768);
  expect_i64_un(Op::I64Extend32S, 0x80000000LL, -2147483648LL);
}

void test_control_flow() {
  // if/else with result.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    emit_op(body, Op::LocalGet);
    put_u32(body, 0);
    body.push_back(0x04);
    body.push_back(0x7F);
    append(body, instr_i32(10));
    body.push_back(0x05);
    append(body, instr_i32(20));
    body.push_back(0x0B);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    const Bytes bin = m.build();
    const RunResult a = run_module(bin, "f", {Value::i32(1)});
    CHECK(a.ok && a.vals[0].as_i32() == 10);
    const RunResult b = run_module(bin, "f", {Value::i32(0)});
    CHECK(b.ok && b.vals[0].as_i32() == 20);

    // if without else: false path must pop its label and skip the body.
    ModBuilder m2;
    m2.add_global(0x7F, true, instr_i32(0));
    const uint32_t t2 = m2.add_type({0x7F}, {});
    Bytes body2;
    emit_op(body2, Op::LocalGet);
    put_u32(body2, 0);
    body2.push_back(0x04);
    body2.push_back(0x40);
    append(body2, instr_i32(7));
    emit_op(body2, Op::GlobalSet);
    put_u32(body2, 0);
    body2.push_back(0x0B);
    m2.add_func(t2, body2);
    m2.add_export("f", 0, 0);
    const Bytes bin2 = m2.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin2), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "f", {Value::i32(0)}, res, err));
    CHECK(inst.globals[0]->value.as_i32() == 0);
    CHECK(invoke_export(inst, "f", {Value::i32(1)}, res, err));
    CHECK(inst.globals[0]->value.as_i32() == 7);
  }

  // Loop computing sum 1..n.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    append(body, instr_i32(0));
    emit_op(body, Op::LocalSet);
    put_u32(body, 1);
    body.push_back(0x02);  // block
    body.push_back(0x40);
    body.push_back(0x03);  // loop
    body.push_back(0x40);
    emit_op(body, Op::LocalGet);
    put_u32(body, 0);
    emit_op(body, Op::I32Eqz);
    emit_op(body, Op::BrIf);
    put_u32(body, 1);
    emit_op(body, Op::LocalGet);
    put_u32(body, 1);
    emit_op(body, Op::LocalGet);
    put_u32(body, 0);
    emit_op(body, Op::I32Add);
    emit_op(body, Op::LocalSet);
    put_u32(body, 1);
    emit_op(body, Op::LocalGet);
    put_u32(body, 0);
    append(body, instr_i32(1));
    emit_op(body, Op::I32Sub);
    emit_op(body, Op::LocalSet);
    put_u32(body, 0);
    emit_op(body, Op::Br);
    put_u32(body, 0);
    body.push_back(0x0B);  // end loop
    body.push_back(0x0B);  // end block
    emit_op(body, Op::LocalGet);
    put_u32(body, 1);
    m.add_func(t, body, Bytes{1, 1, 0x7F});
    m.add_export("f", 0, 0);
    const RunResult r = run_module(m.build(), "f", {Value::i32(10)});
    CHECK(r.ok && r.vals[0].as_i32() == 55);
    const RunResult r0 = run_module(m.build(), "f", {Value::i32(0)});
    CHECK(r0.ok && r0.vals[0].as_i32() == 0);
  }

  // br_table dispatch.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    body.push_back(0x02);  // outer block (result i32)
    body.push_back(0x7F);
    body.push_back(0x02);  // inner block (result i32)
    body.push_back(0x7F);
    append(body, instr_i32(0));
    emit_op(body, Op::LocalGet);
    put_u32(body, 0);
    emit_op(body, Op::BrTable);
    put_u32(body, 2);
    put_u32(body, 0);  // case 0 -> inner block
    put_u32(body, 0);  // case 1 -> inner block
    put_u32(body, 1);  // default -> outer block
    body.push_back(0x0B);
    append(body, instr_i32(100));
    emit_op(body, Op::Br);
    put_u32(body, 0);
    body.push_back(0x0B);
    append(body, instr_i32(200));
    emit_op(body, Op::I32Add);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    const Bytes bin = m.build();
    const RunResult r0 = run_module(bin, "f", {Value::i32(0)});
    const RunResult r1 = run_module(bin, "f", {Value::i32(1)});
    const RunResult r2 = run_module(bin, "f", {Value::i32(2)});
    CHECK(r0.ok && r0.vals[0].as_i32() == 300);
    CHECK(r1.ok && r1.vals[0].as_i32() == 300);
    CHECK(r2.ok && r2.vals[0].as_i32() == 200);
  }

  // Calls, locals.tee, drop, select, return.
  {
    ModBuilder m;
    const uint32_t t0 = m.add_type({0x7F}, {0x7F});
    const uint32_t t1 = m.add_type({}, {0x7F});
    const uint32_t t2 = m.add_type({0x7F, 0x7F, 0x7F}, {0x7F});
    // f(x) = x + 1
    Bytes fbody;
    emit_op(fbody, Op::LocalGet);
    put_u32(fbody, 0);
    append(fbody, instr_i32(1));
    emit_op(fbody, Op::I32Add);
    m.add_func(t0, fbody);
    // g() = f(41) via call, also tests call return value
    Bytes gbody;
    append(gbody, instr_i32(41));
    emit_op(gbody, Op::Call);
    put_u32(gbody, 0);
    m.add_func(t1, gbody);
    // h(): locals.tee + drop + select
    Bytes hbody;
    append(hbody, instr_i32(5));
    emit_op(hbody, Op::LocalTee);
    put_u32(hbody, 0);
    emit_op(hbody, Op::Drop);
    emit_op(hbody, Op::LocalGet);
    put_u32(hbody, 0);
    append(hbody, instr_i32(9));
    append(hbody, instr_i32(1));
    emit_op(hbody, Op::Select);
    m.add_func(t1, hbody, Bytes{1, 1, 0x7F});
    // s(a,b,c) = select(a,b,c)
    Bytes sbody;
    for (uint32_t i = 0; i < 3; ++i) {
      emit_op(sbody, Op::LocalGet);
      put_u32(sbody, i);
    }
    emit_op(sbody, Op::Select);
    m.add_func(t2, sbody);
    // early return: r(x) = if x != 0 return 7; else 8
    Bytes rbody;
    emit_op(rbody, Op::LocalGet);
    put_u32(rbody, 0);
    rbody.push_back(0x04);
    rbody.push_back(0x40);
    append(rbody, instr_i32(7));
    emit_op(rbody, Op::Return);
    rbody.push_back(0x0B);
    append(rbody, instr_i32(8));
    m.add_func(t0, rbody);
    m.add_export("g", 0, 1);
    m.add_export("h", 0, 2);
    m.add_export("s", 0, 3);
    m.add_export("r", 0, 4);
    const Bytes bin = m.build();
    const RunResult g = run_module(bin, "g");
    CHECK(g.ok && g.vals[0].as_i32() == 42);
    const RunResult h = run_module(bin, "h");
    CHECK(h.ok && h.vals[0].as_i32() == 5);
    const RunResult s1 = run_module(bin, "s",
                                   {Value::i32(11), Value::i32(22), Value::i32(1)});
    CHECK(s1.ok && s1.vals[0].as_i32() == 11);
    const RunResult s0 = run_module(bin, "s",
                                   {Value::i32(11), Value::i32(22), Value::i32(0)});
    CHECK(s0.ok && s0.vals[0].as_i32() == 22);
    const RunResult r1 = run_module(bin, "r", {Value::i32(1)});
    CHECK(r1.ok && r1.vals[0].as_i32() == 7);
    const RunResult r0 = run_module(bin, "r", {Value::i32(0)});
    CHECK(r0.ok && r0.vals[0].as_i32() == 8);
  }

  // Typed select.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F, 0x7F, 0x7F}, {0x7F});
    Bytes body;
    for (uint32_t i = 0; i < 3; ++i) {
      emit_op(body, Op::LocalGet);
      put_u32(body, i);
    }
    emit_op(body, Op::SelectT);
    body.push_back(0x01);
    body.push_back(0x7F);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    const RunResult r = run_module(m.build(), "f",
                                   {Value::i32(1), Value::i32(2), Value::i32(1)});
    CHECK(r.ok && r.vals[0].as_i32() == 1);
  }

  // Unreachable trap.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes body;
    emit_op(body, Op::Unreachable);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    const RunResult r = run_module(m.build(), "f");
    CHECK(!r.ok && r.err.find("unreachable") != std::string::npos);
  }

  // Infinite recursion -> call stack exhaustion.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes body;
    emit_op(body, Op::Call);
    put_u32(body, 0);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    RuntimeConfig cfg;
    cfg.max_call_depth = 32;
    const RunResult r = run_module(m.build(), "f", {}, cfg);
    CHECK(!r.ok && r.err.find("call stack exhausted") != std::string::npos);
  }

  // Fuel exhaustion.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({}, {0x7F});
    Bytes body;
    append(body, instr_i32(1));
    append(body, instr_i32(2));
    emit_op(body, Op::I32Add);
    m.add_func(t, body);
    m.add_export("f", 0, 0);
    RuntimeConfig cfg;
    cfg.fuel = 1;
    const RunResult r = run_module(m.build(), "f", {}, cfg);
    CHECK(!r.ok && r.err.find("out of fuel") != std::string::npos);
  }
}

void test_memory_and_bulk() {
  // Loads, stores, grow, data segment.
  {
    ModBuilder m;
    m.add_memory(1, 2);
    m.add_data_active(0, 0, std::string_view("hello", 5));
    const uint32_t t_read = m.add_type({}, {0x7F});
    const uint32_t t_store = m.add_type({0x7F, 0x7F}, {});
    const uint32_t t_grow = m.add_type({0x7F}, {0x7F});
    // read8u() -> load8_u(1)
    Bytes read;
    append(read, instr_i32(1));
    read.push_back(0x2D);
    put_u32(read, 0);
    put_u32(read, 0);
    m.add_func(t_read, read);
    // load32(addr) and store32(addr, val)
    Bytes load32;
    emit_op(load32, Op::LocalGet);
    put_u32(load32, 0);
    load32.push_back(0x28);
    put_u32(load32, 2);
    put_u32(load32, 0);
    m.add_func(m.add_type({0x7F}, {0x7F}), load32);
    Bytes store32;
    emit_op(store32, Op::LocalGet);
    put_u32(store32, 0);
    emit_op(store32, Op::LocalGet);
    put_u32(store32, 1);
    store32.push_back(0x36);
    put_u32(store32, 2);
    put_u32(store32, 0);
    m.add_func(t_store, store32);
    // load8_s(addr)
    Bytes load8s;
    emit_op(load8s, Op::LocalGet);
    put_u32(load8s, 0);
    load8s.push_back(0x2C);
    put_u32(load8s, 0);
    put_u32(load8s, 0);
    m.add_func(m.add_type({0x7F}, {0x7F}), load8s);
    // grow(delta) -> memory.grow
    Bytes grow;
    emit_op(grow, Op::LocalGet);
    put_u32(grow, 0);
    emit_op(grow, Op::MemoryGrow);
    put_u32(grow, 0);
    m.add_func(t_grow, grow);
    // size()
    Bytes size;
    emit_op(size, Op::MemorySize);
    put_u32(size, 0);
    m.add_func(t_read, size);
    m.add_export("read8u", 0, 0);
    m.add_export("load32", 0, 1);
    m.add_export("store32", 0, 2);
    m.add_export("load8s", 0, 3);
    m.add_export("grow", 0, 4);
    m.add_export("size", 0, 5);
    const Bytes bin = m.build();

    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "read8u", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 'e');
    CHECK(invoke_export(inst, "load8s", {Value::i32(0)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 'h');
    // Write negative byte and read sign-extended.
    CHECK(invoke_export(inst, "store32", {Value::i32(8), Value::i32(-1)}, res, err));
    CHECK(invoke_export(inst, "load32", {Value::i32(8)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == -1);
    CHECK(invoke_export(inst, "load8s", {Value::i32(8)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == -1);
    CHECK(invoke_export(inst, "size", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 1);
    CHECK(invoke_export(inst, "grow", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 1);
    CHECK(invoke_export(inst, "size", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 2);
    // Beyond max (2 pages) -> -1.
    CHECK(invoke_export(inst, "grow", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == -1);
    // Out of bounds load.
    CHECK(!invoke_export(inst, "load32", {Value::i32(0x7FFFFFFF)}, res, err));
    CHECK(err.find("out of bounds memory") != std::string::npos);
  }

  // Active data segment that does not fit -> instantiate failure.
  {
    ModBuilder m;
    m.add_memory(1);
    m.add_data_active(0, 65536 - 2, "abc");
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(m.build()), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(!instantiate(sp, inst, err));
  }

  // Memory config limit.
  {
    ModBuilder m;
    m.add_memory(1);
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes grow;
    emit_op(grow, Op::LocalGet);
    put_u32(grow, 0);
    emit_op(grow, Op::MemoryGrow);
    put_u32(grow, 0);
    m.add_func(t, grow);
    m.add_export("grow", 0, 0);
    RuntimeConfig cfg;
    cfg.max_memory_bytes = 65536;
    const RunResult r = run_module(m.build(), "grow", {Value::i32(1)}, cfg);
    CHECK(r.ok && r.vals[0].as_i32() == -1);
  }

  // Bulk memory: memory.init, data.drop, memory.copy, memory.fill.
  {
    ModBuilder m;
    m.add_memory(1);
    m.add_data_passive(std::string_view("ABCD", 4));
    const uint32_t t_init = m.add_type({}, {0x7F});
    // init(): memory.init dst=0 src=0 len=4; then load8_u(0)
    Bytes init;
    append(init, instr_i32(0));
    append(init, instr_i32(0));
    append(init, instr_i32(4));
    emit_op(init, Op::MemoryInit);
    put_u32(init, 0);
    put_u32(init, 0);
    append(init, instr_i32(0));
    init.push_back(0x2D);
    put_u32(init, 0);
    put_u32(init, 0);
    m.add_func(t_init, init);
    // init_after_drop(): data.drop 0; memory.init dst=0 src=0 len=4; return 0
    Bytes idrop;
    emit_op(idrop, Op::DataDrop);
    put_u32(idrop, 0);
    append(idrop, instr_i32(0));
    append(idrop, instr_i32(0));
    append(idrop, instr_i32(4));
    emit_op(idrop, Op::MemoryInit);
    put_u32(idrop, 0);
    put_u32(idrop, 0);
    append(idrop, instr_i32(0));
    m.add_func(t_init, idrop);
    // copy(): memory.copy dst=4 src=0 len=4; load8_u(5)
    Bytes copy;
    append(copy, instr_i32(4));
    append(copy, instr_i32(0));
    append(copy, instr_i32(4));
    emit_op(copy, Op::MemoryCopy);
    put_u32(copy, 0);
    put_u32(copy, 0);
    append(copy, instr_i32(5));
    copy.push_back(0x2D);
    put_u32(copy, 0);
    put_u32(copy, 0);
    m.add_func(t_init, copy);
    // fill(): memory.fill dst=8 val=0x7A n=3; load8_u(8)
    Bytes fill;
    append(fill, instr_i32(8));
    append(fill, instr_i32(0x7A));
    append(fill, instr_i32(3));
    emit_op(fill, Op::MemoryFill);
    put_u32(fill, 0);
    append(fill, instr_i32(8));
    fill.push_back(0x2D);
    put_u32(fill, 0);
    put_u32(fill, 0);
    m.add_func(t_init, fill);
    m.add_export("init", 0, 0);
    m.add_export("init_after_drop", 0, 1);
    m.add_export("copy", 0, 2);
    m.add_export("fill", 0, 3);
    const Bytes bin = m.build();

    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "init", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 'A');
    CHECK(invoke_export(inst, "copy", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 'B');
    CHECK(invoke_export(inst, "fill", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 0x7A);
    // Dropped data segment traps on non-zero init.
    CHECK(!invoke_export(inst, "init_after_drop", {}, res, err));
    CHECK(err.find("out of bounds memory") != std::string::npos);
  }
}

void test_globals_start_tables() {
  // Globals and start.
  {
    ModBuilder m;
    const uint32_t t_get = m.add_type({}, {0x7F});
    const uint32_t t_set = m.add_type({0x7F}, {});
    const uint32_t t_void = m.add_type({}, {});
    m.add_global(0x7F, true, instr_i32(5));
    m.add_global(0x7F, false, instr_i32(50));
    Bytes get;
    emit_op(get, Op::GlobalGet);
    put_u32(get, 0);
    m.add_func(t_get, get);
    Bytes set;
    emit_op(set, Op::LocalGet);
    put_u32(set, 0);
    emit_op(set, Op::GlobalSet);
    put_u32(set, 0);
    m.add_func(t_set, set);
    // start sets global 0 to 99.
    Bytes st;
    append(st, instr_i32(99));
    emit_op(st, Op::GlobalSet);
    put_u32(st, 0);
    m.add_func(t_void, st);
    m.add_export("get", 0, 0);
    m.add_export("set", 0, 1);
    m.add_export("g1", 3, 1);
    m.set_start(2);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "get", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 99);
    CHECK(invoke_export(inst, "set", {Value::i32(7)}, res, err));
    CHECK(invoke_export(inst, "get", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 7);
    CHECK(find_export(*sp, "g1") != nullptr);
    CHECK(find_export(*sp, "missing") == nullptr);
    // Wrong argument count/type.
    CHECK(!invoke_export(inst, "set", {}, res, err));
    CHECK(err.find("argument count") != std::string::npos);
    CHECK(!invoke_export(inst, "set", {Value::i64(1)}, res, err));
    CHECK(err.find("argument type") != std::string::npos);
    CHECK(!invoke_export(inst, "nope", {}, res, err));
  }

  // Tables, call_indirect, refs, bulk table operations.
  {
    ModBuilder m;
    const uint32_t t_i_i = m.add_type({0x7F}, {0x7F});  // 0
    const uint32_t t_i_i2 = m.add_type({0x7F}, {0x7F}); // 1 (same signature)
    const uint32_t t_i_v = m.add_type({0x7F}, {});      // 2
    const uint32_t t_v_i = m.add_type({}, {0x7F});      // 3
    (void)t_i_i2;
    m.add_table(0x70, 2, 4);  // funcref table min 2 max 4
    // func 0: inc(x) = x + 1
    Bytes inc;
    emit_op(inc, Op::LocalGet);
    put_u32(inc, 0);
    append(inc, instr_i32(1));
    emit_op(inc, Op::I32Add);
    m.add_func(t_i_i, inc);
    // func 1: dec(x) = x - 1
    Bytes dec;
    emit_op(dec, Op::LocalGet);
    put_u32(dec, 0);
    append(dec, instr_i32(1));
    emit_op(dec, Op::I32Sub);
    m.add_func(t_i_i2, dec);
    // func 2: voidfun(x) {}
    m.add_func(t_i_v, Bytes{});
    // func 3: call_indirect(idx) -> i32 using type 0
    Bytes ci;
    append(ci, instr_i32(10));
    emit_op(ci, Op::LocalGet);
    put_u32(ci, 0);
    ci.push_back(0x11);
    put_u32(ci, t_i_i);
    put_u32(ci, 0);
    m.add_func(m.add_type({0x7F}, {0x7F}), ci);
    // func 4: table_size() -> i32
    Bytes ts;
    emit_op(ts, Op::TableSize);
    put_u32(ts, 0);
    m.add_func(t_v_i, ts);
    // func 5: table_grow(n) -> i32 (funcref null init)
    Bytes tg;
    emit_op(tg, Op::RefNull);
    tg.push_back(0x70);
    emit_op(tg, Op::LocalGet);
    put_u32(tg, 0);
    emit_op(tg, Op::TableGrow);
    put_u32(tg, 0);
    m.add_func(t_i_i, tg);
    // table.get / null check
    Bytes tget;
    append(tget, instr_i32(0));
    emit_op(tget, Op::TableGet);
    put_u32(tget, 0);
    emit_op(tget, Op::RefIsNull);
    m.add_func(t_v_i, tget);
    // table.set(1, null) then check null
    Bytes tset;
    append(tset, instr_i32(0));
    emit_op(tset, Op::RefNull);
    tset.push_back(0x70);
    emit_op(tset, Op::TableSet);
    put_u32(tset, 0);
    m.add_func(m.add_type({}, {}), tset);
    // ref.func 0 / ref.is_null on funcref
    Bytes rfn;
    emit_op(rfn, Op::RefFunc);
    put_u32(rfn, 0);
    emit_op(rfn, Op::RefIsNull);
    m.add_func(t_v_i, rfn);
    // table.fill(1, null, 1)
    Bytes tfill;
    append(tfill, instr_i32(1));
    emit_op(tfill, Op::RefNull);
    tfill.push_back(0x70);
    append(tfill, instr_i32(1));
    emit_op(tfill, Op::TableFill);
    put_u32(tfill, 0);
    m.add_func(m.add_type({}, {}), tfill);
    // elem_drop on passive segment + table.init
    m.add_elem_active(0, 0, {0, 1});
    m.add_elem_passive({0, 1});
    m.add_export("ci", 0, 3);
    m.add_export("tsize", 0, 4);
    m.add_export("tget", 0, 6);
    m.add_export("tset", 0, 7);
    m.add_export("rfn", 0, 8);
    m.add_export("tfill", 0, 9);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "ci", {Value::i32(0)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 11);
    CHECK(invoke_export(inst, "ci", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 9);
    CHECK(invoke_export(inst, "tsize", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 2);
    CHECK(invoke_export(inst, "tget", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 0);
    CHECK(invoke_export(inst, "tset", {}, res, err));
    CHECK(invoke_export(inst, "tget", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 1);
    CHECK(invoke_export(inst, "rfn", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 0);
    // table.fill nulls slot 1; table.get(0) is function 0.
    CHECK(invoke_export(inst, "tfill", {}, res, err));
    // call_indirect on filled null slot traps.
    CHECK(!invoke_export(inst, "ci", {Value::i32(1)}, res, err));
    CHECK(err.find("uninitialized element") != std::string::npos);
    // Out of bounds call_indirect.
    CHECK(!invoke_export(inst, "ci", {Value::i32(99)}, res, err));
    CHECK(err.find("undefined element") != std::string::npos);
  }

  // call_indirect type mismatch.
  {
    ModBuilder m;
    const uint32_t t0 = m.add_type({0x7F}, {0x7F});
    const uint32_t t1 = m.add_type({}, {0x7F});
    m.add_table(0x70, 1);
    Bytes g;
    append(g, instr_i32(42));
    m.add_func(t1, g);  // func 0: () -> i32
    // func 1: call_indirect with type 0 on index 0
    Bytes ci;
    append(ci, instr_i32(1));
    append(ci, instr_i32(0));
    ci.push_back(0x11);
    put_u32(ci, t0);
    put_u32(ci, 0);
    m.add_func(m.add_type({}, {0x7F}), ci);
    m.add_elem_active(0, 0, {0});
    m.add_export("f", 0, 1);
    const RunResult r = run_module(m.build(), "f");
    CHECK(!r.ok && r.err.find("indirect call type mismatch") != std::string::npos);
  }

  // Passive element segment: table.init + elem.drop + table.fill/grow.
  {
    ModBuilder m;
    const uint32_t t_ii = m.add_type({0x7F}, {0x7F});
    m.add_table(0x70, 2, 4);
    m.add_elem_passive({0});
    Bytes id;
    emit_op(id, Op::LocalGet);
    put_u32(id, 0);
    m.add_func(t_ii, id);  // func 0: identity
    // func 1: (idx)->i32: table.init dst=0 src=0 n=1; call_indirect idx? keep simple:
    // table.init 0 0 1; then call_indirect 0 with arg 5.
    Bytes ti;
    append(ti, instr_i32(0));
    append(ti, instr_i32(0));
    append(ti, instr_i32(1));
    emit_op(ti, Op::TableInit);
    put_u32(ti, 0);
    put_u32(ti, 0);
    append(ti, instr_i32(5));
    append(ti, instr_i32(0));
    ti.push_back(0x11);
    put_u32(ti, t_ii);
    put_u32(ti, 0);
    m.add_func(m.add_type({}, {0x7F}), ti);
    // func 2: (n)->i32 table.grow with null
    Bytes tg;
    emit_op(tg, Op::RefNull);
    tg.push_back(0x70);
    emit_op(tg, Op::LocalGet);
    put_u32(tg, 0);
    emit_op(tg, Op::TableGrow);
    put_u32(tg, 0);
    m.add_func(t_ii, tg);
    // func 3: drop passive elem 0
    Bytes ed;
    emit_op(ed, Op::ElemDrop);
    put_u32(ed, 0);
    m.add_func(m.add_type({}, {}), ed);
    m.add_export("ti", 0, 1);
    m.add_export("grow", 0, 2);
    m.add_export("drop", 0, 3);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "ti", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 5);
    CHECK(invoke_export(inst, "grow", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 2);
    CHECK(invoke_export(inst, "grow", {Value::i32(5)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == -1);
    CHECK(invoke_export(inst, "drop", {}, res, err));
  }

}

void test_host_imports_and_sandbox() {
  // Host function import: explicit capability, result validation, errors.
  {
    ModBuilder m;
    const uint32_t t_add = m.add_type({0x7F, 0x7F}, {0x7F});
    const uint32_t t_call = m.add_type({0x7F, 0x7F}, {0x7F});
    m.add_import_func("env", "add", t_add);
    Bytes body;
    append(body, instr_local_get(0));
    append(body, instr_local_get(1));
    append(body, instr_call(0));
    m.add_func(t_call, body);
    m.add_export("call", 0, 1);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));

    auto cb = [](Instance&, const std::vector<Value>& args, std::vector<Value>& results,
                 std::string& herr) -> bool {
      const int32_t a = args[0].as_i32();
      const int32_t b = args[1].as_i32();
      if (a == 999) return true;  // wrong result count
      if (a == 998) {
        results.push_back(Value::i64(1));  // wrong result type
        return true;
      }
      if (a == 997) throw std::runtime_error("host boom");
      if (a == 996) {
        herr = "host refused";
        return false;
      }
      results.push_back(Value::i32(a + b));
      return true;
    };

    // Missing import fails link.
    {
      Instance inst;
      ImportObject empty;
      CHECK(!instantiate(sp, inst, err, empty));
      CHECK(err.find("unknown import") != std::string::npos);
    }
    // Wrong function type fails link.
    {
      Instance inst;
      ImportObject bad;
      bad.add_function("env", "add", FuncType{{ValType::I32}, {ValType::I32}}, cb);
      CHECK(!instantiate(sp, inst, err, bad));
      CHECK(err.find("incompatible import type") != std::string::npos);
    }
    // Uncallable import fails link.
    {
      Instance inst;
      ImportObject bad;
      bad.add_function("env", "add",
                       FuncType{{ValType::I32, ValType::I32}, {ValType::I32}}, nullptr);
      CHECK(!instantiate(sp, inst, err, bad));
      CHECK(err.find("incompatible import type") != std::string::npos);
    }
    // Correct import works.
    ImportObject io;
    io.add_function("env", "add",
                    FuncType{{ValType::I32, ValType::I32}, {ValType::I32}}, cb);
    Instance inst;
    CHECK(instantiate(sp, inst, err, io));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "call", {Value::i32(2), Value::i32(3)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 5);
    CHECK(!invoke_export(inst, "call", {Value::i32(999), Value::i32(0)}, res, err));
    CHECK(err.find("wrong number of results") != std::string::npos);
    CHECK(!invoke_export(inst, "call", {Value::i32(998), Value::i32(0)}, res, err));
    CHECK(err.find("wrong result type") != std::string::npos);
    CHECK(!invoke_export(inst, "call", {Value::i32(997), Value::i32(0)}, res, err));
    CHECK(err.find("host function threw") != std::string::npos);
    CHECK(!invoke_export(inst, "call", {Value::i32(996), Value::i32(0)}, res, err));
    CHECK(err.find("host refused") != std::string::npos);
  }

  // Shared memory between two instances and the host.
  {
    ModBuilder ma;
    ma.add_memory(1, 4);
    const uint32_t t_ss = ma.add_type({0x7F, 0x7F}, {});
    Bytes st;
    append(st, instr_local_get(0));
    append(st, instr_local_get(1));
    emit_op(st, Op::I32Store);
    emit_memarg(st, 2, 0);
    ma.add_func(t_ss, st);
    const uint32_t t_ld = ma.add_type({}, {0x7F});
    Bytes ld;
    append(ld, instr_i32(0));
    emit_op(ld, Op::I32Load);
    emit_memarg(ld, 2, 0);
    ma.add_func(t_ld, ld);
    ma.add_export("store", 0, 0);
    ma.add_export("load", 0, 1);
    Module moda;
    std::string err;
    CHECK(decode_and_validate(sv(ma.build()), moda, err));
    auto spa = std::make_shared<Module>(std::move(moda));
    Instance insta;
    CHECK(instantiate(spa, insta, err));
    std::vector<Value> res;
    CHECK(invoke_export(insta, "store", {Value::i32(0), Value::i32(123)}, res, err));
    CHECK(invoke_export(insta, "load", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 123);
    CHECK(insta.memories.size() == 1 && insta.memories[0]->bytes.size() == 65536);
    std::shared_ptr<Memory> shared_mem = insta.memories[0];

    ModBuilder mb;
    const uint32_t tb_ld = mb.add_type({}, {0x7F});
    mb.add_import_memory("env", "mem", 1, 4);
    Bytes ld2;
    append(ld2, instr_i32(4));
    emit_op(ld2, Op::I32Load);
    emit_memarg(ld2, 2, 0);
    mb.add_func(tb_ld, ld2);
    const uint32_t tb_grow = mb.add_type({0x7F}, {0x7F});
    Bytes grow;
    append(grow, instr_local_get(0));
    emit_op(grow, Op::MemoryGrow);
    put_u32(grow, 0);
    mb.add_func(tb_grow, grow);
    mb.add_export("load4", 0, 0);
    mb.add_export("grow", 0, 1);
    Module modb;
    CHECK(decode_and_validate(sv(mb.build()), modb, err));
    auto spb = std::make_shared<Module>(std::move(modb));
    ImportObject io;
    io.add_memory("env", "mem", shared_mem);
    Instance instb;
    CHECK(instantiate(spb, instb, err, io));
    const uint32_t val = 0x11223344u;
    shared_mem->bytes[4] = static_cast<uint8_t>(val);
    shared_mem->bytes[5] = static_cast<uint8_t>(val >> 8);
    shared_mem->bytes[6] = static_cast<uint8_t>(val >> 16);
    shared_mem->bytes[7] = static_cast<uint8_t>(val >> 24);
    CHECK(invoke_export(instb, "load4", {}, res, err));
    CHECK(res.size() == 1 && static_cast<uint32_t>(res[0].as_i32()) == val);
    CHECK(invoke_export(instb, "grow", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 1);
    CHECK(shared_mem->bytes.size() == 2u * 65536u);
    CHECK(invoke_export(insta, "store", {Value::i32(8), Value::i32(77)}, res, err));
    CHECK(shared_mem->bytes[8] == 77 && shared_mem->bytes[9] == 0);

    // Import memory with larger minimum than supplied fails.
    ModBuilder mc;
    mc.add_import_memory("env", "mem", 3, 4);
    Module modc;
    CHECK(decode_and_validate(sv(mc.build()), modc, err));
    auto spc = std::make_shared<Module>(std::move(modc));
    Instance instc;
    CHECK(!instantiate(spc, instc, err, io));
    CHECK(err.find("incompatible import type") != std::string::npos);
  }

  // Shared mutable global.
  {
    ModBuilder ga;
    ga.add_global(0x7F, true, instr_i32(10));
    const uint32_t t_set = ga.add_type({0x7F}, {});
    Bytes sb;
    append(sb, instr_local_get(0));
    append(sb, instr_global_set(0));
    ga.add_func(t_set, sb);
    const uint32_t t_get = ga.add_type({}, {0x7F});
    Bytes gb;
    append(gb, instr_global_get(0));
    ga.add_func(t_get, gb);
    ga.add_export("set", 0, 0);
    ga.add_export("get", 0, 1);
    Module moda;
    std::string err;
    CHECK(decode_and_validate(sv(ga.build()), moda, err));
    auto spa = std::make_shared<Module>(std::move(moda));
    Instance insta;
    CHECK(instantiate(spa, insta, err));
    std::vector<Value> res;
    CHECK(invoke_export(insta, "get", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 10);
    CHECK(invoke_export(insta, "set", {Value::i32(42)}, res, err));
    CHECK(insta.globals.size() == 1 && insta.globals[0]->value.as_i32() == 42);
    std::shared_ptr<Global> shared_glob = insta.globals[0];

    ModBuilder gb2;
    const uint32_t t_get_b = gb2.add_type({}, {0x7F});
    const uint32_t t_set_b = gb2.add_type({0x7F}, {});
    gb2.add_import_global("env", "g", 0x7F, true);
    Bytes gbb;
    append(gbb, instr_global_get(0));
    gb2.add_func(t_get_b, gbb);
    Bytes sbb;
    append(sbb, instr_local_get(0));
    append(sbb, instr_global_set(0));
    gb2.add_func(t_set_b, sbb);
    gb2.add_export("get", 0, 0);
    gb2.add_export("set", 0, 1);
    Module modb;
    CHECK(decode_and_validate(sv(gb2.build()), modb, err));
    auto spb = std::make_shared<Module>(std::move(modb));
    ImportObject io;
    io.add_global("env", "g", shared_glob);
    Instance instb;
    CHECK(instantiate(spb, instb, err, io));
    CHECK(invoke_export(instb, "get", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 42);
    CHECK(invoke_export(instb, "set", {Value::i32(7)}, res, err));
    CHECK(shared_glob->value.as_i32() == 7);
    CHECK(invoke_export(insta, "get", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 7);

    // Mutability mismatch fails.
    auto immut = make_global(ValType::I32, false, Value::i32(0));
    ImportObject bad;
    bad.add_global("env", "g", immut);
    Instance instc;
    CHECK(!instantiate(spb, instc, err, bad));
    CHECK(err.find("incompatible import type") != std::string::npos);
    auto wrong_type = make_global(ValType::I64, true, Value::i64(0));
    ImportObject bad2;
    bad2.add_global("env", "g", wrong_type);
    CHECK(!instantiate(spb, instc, err, bad2));
    CHECK(err.find("incompatible import type") != std::string::npos);
  }

  // Imported table: active elements from a module, call_indirect, cross-instance.
  {
    ModBuilder ta;
    const uint32_t t_v = ta.add_type({}, {0x7F});
    ta.add_import_table("env", "tbl", 0x70, 2, 4);
    Bytes f0;
    append(f0, instr_i32(10));
    ta.add_func(t_v, f0);
    Bytes f1;
    append(f1, instr_i32(20));
    ta.add_func(t_v, f1);
    ta.add_elem_active(0, 0, {0, 1});
    const uint32_t t_d = ta.add_type({0x7F}, {0x7F});
    Bytes disp;
    append(disp, instr_local_get(0));
    emit_op(disp, Op::CallIndirect);
    put_u32(disp, t_v);
    put_u32(disp, 0);
    ta.add_func(t_d, disp);
    ta.add_export("dispatch", 0, 2);
    Module moda;
    std::string err;
    CHECK(decode_and_validate(sv(ta.build()), moda, err));
    auto spa = std::make_shared<Module>(std::move(moda));
    auto tbl = make_table(ValType::FuncRef, 2, 4);
    CHECK(tbl != nullptr && tbl->elems.size() == 2);
    ImportObject io;
    io.add_table("env", "tbl", tbl);
    Instance insta;
    CHECK(instantiate(spa, insta, err, io));
    CHECK(!tbl->elems[0].is_null() && !tbl->elems[1].is_null());
    std::vector<Value> res;
    CHECK(invoke_export(insta, "dispatch", {Value::i32(0)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 10);
    CHECK(invoke_export(insta, "dispatch", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 20);
    CHECK(!invoke_export(insta, "dispatch", {Value::i32(2)}, res, err));
    CHECK(err.find("undefined element") != std::string::npos);

    // Second instance shares the table and calls the first instance's functions.
    ModBuilder tb;
    const uint32_t t_vb = tb.add_type({}, {0x7F});
    const uint32_t t_db = tb.add_type({0x7F}, {0x7F});
    tb.add_import_table("env", "tbl", 0x70, 2, -1);
    Bytes dispb;
    append(dispb, instr_local_get(0));
    emit_op(dispb, Op::CallIndirect);
    put_u32(dispb, t_vb);
    put_u32(dispb, 0);
    tb.add_func(t_db, dispb);
    tb.add_export("dispatch", 0, 0);
    Module modb;
    CHECK(decode_and_validate(sv(tb.build()), modb, err));
    auto spb = std::make_shared<Module>(std::move(modb));
    Instance instb;
    CHECK(instantiate(spb, instb, err, io));
    CHECK(invoke_export(instb, "dispatch", {Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 20);

    // Type/limit mismatches fail.
    ImportObject bad;
    bad.add_table("env", "tbl", make_table(ValType::FuncRef, 1));
    Instance instc;
    CHECK(!instantiate(spa, instc, err, bad));
    CHECK(err.find("incompatible import type") != std::string::npos);
    ImportObject bad2;
    bad2.add_table("env", "tbl", make_table(ValType::ExternRef, 2, 4));
    CHECK(!instantiate(spa, instc, err, bad2));
    CHECK(err.find("incompatible import type") != std::string::npos);
    ImportObject bad3;
    bad3.add_table("env", "tbl", make_table(ValType::FuncRef, 2, 5));
    CHECK(!instantiate(spa, instc, err, bad3));
    CHECK(err.find("incompatible import type") != std::string::npos);
  }

  // Imported tag and cross-instance exception propagation via a shared table.
  {
    ModBuilder ma;
    const uint32_t t_throw = ma.add_type({0x7F}, {});
    ma.add_tag(t_throw);
    ma.add_table(0x70, 1);
    ma.add_elem_active(0, 0, {0});
    Bytes th;
    append(th, instr_local_get(0));
    append(th, instr_throw(0));
    ma.add_func(t_throw, th);
    ma.add_export("thrower", 0, 0);
    ma.add_export("tag", 4, 0);
    Module moda;
    std::string err;
    CHECK(decode_and_validate(sv(ma.build()), moda, err));
    auto spa = std::make_shared<Module>(std::move(moda));
    Instance insta;
    CHECK(instantiate(spa, insta, err));
    CHECK(insta.tags.size() == 1);
    CHECK(insta.tags[0]->type.params == std::vector<ValType>{ValType::I32});
    CHECK(insta.tags[0]->type.results.empty());
    const Export* te = find_export(*spa, "tag");
    CHECK(te != nullptr && te->kind == 4 && te->index == 0);

    ModBuilder mb;
    const uint32_t t_throw_b = mb.add_type({0x7F}, {});
    const uint32_t t_ci = mb.add_type({0x7F}, {0x7F});
    mb.add_import_table("env", "tbl", 0x70, 1, -1);
    mb.add_import_tag("env", "t", t_throw_b);
    Bytes body;
    emit_op(body, Op::Try);
    emit_blocktype(body, -1);
    append(body, instr_local_get(0));
    emit_op(body, Op::I32Const);
    put_s32(body, 0);
    emit_op(body, Op::CallIndirect);
    put_u32(body, t_throw_b);
    put_u32(body, 0);
    append(body, instr_i32(-1));
    append(body, instr_catch(0));
    emit_op(body, Op::End);
    mb.add_func(t_ci, body);
    mb.add_export("catch_it", 0, 0);
    Module modb;
    CHECK(decode_and_validate(sv(mb.build()), modb, err));
    auto spb = std::make_shared<Module>(std::move(modb));
    ImportObject io;
    io.add_table("env", "tbl", insta.tables[0]);
    io.add_tag("env", "t", insta.tags[0]);
    Instance instb;
    CHECK(instantiate(spb, instb, err, io));
    std::vector<Value> res;
    CHECK(invoke_export(instb, "catch_it", {Value::i32(42)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 42);

    // Missing tag import and tag type mismatch fail link.
    ImportObject no_tag;
    no_tag.add_table("env", "tbl", insta.tables[0]);
    Instance instc;
    CHECK(!instantiate(spb, instc, err, no_tag));
    CHECK(err.find("unknown import") != std::string::npos);
    ImportObject bad_tag;
    bad_tag.add_table("env", "tbl", insta.tables[0]);
    bad_tag.add_tag("env", "t", make_tag(FuncType{{ValType::I64}, {}}));
    CHECK(!instantiate(spb, instc, err, bad_tag));
    CHECK(err.find("incompatible import type") != std::string::npos);
  }

  // Sandbox limits: fuel, memory, table, call depth, time.
  {
    // Fuel exhaustion in an infinite loop.
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes body;
    body.push_back(0x03);  // loop void
    body.push_back(0x40);
    emit_op(body, Op::Br);
    put_u32(body, 0);
    body.push_back(0x0B);
    m.add_func(t, body);
    m.add_export("spin", 0, 0);
    RuntimeConfig cfg;
    cfg.fuel = 1000;
    const RunResult r = run_module(m.build(), "spin", {}, cfg);
    CHECK(!r.ok && r.err.find("out of fuel") != std::string::npos);

    // Wall-clock limit even with unlimited fuel.
    RuntimeConfig tcfg;
    tcfg.fuel = 0;
    tcfg.time_limit_ms = 30;
    const RunResult rt = run_module(m.build(), "spin", {}, tcfg);
    CHECK(!rt.ok && rt.err.find("execution time limit exceeded") != std::string::npos);
  }
  {
    // Initial memory exceeds max_memory_bytes.
    ModBuilder m;
    m.add_memory(2);
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(m.build()), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    RuntimeConfig cfg;
    cfg.max_memory_bytes = 65536;
    Instance inst;
    CHECK(!instantiate(sp, inst, err, cfg));
    CHECK(err.find("memory size exceeds limit") != std::string::npos);
  }
  {
    // memory.grow capped by max_memory_bytes, and uncapped when 0.
    ModBuilder m;
    m.add_memory(1);
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    append(body, instr_local_get(0));
    emit_op(body, Op::MemoryGrow);
    put_u32(body, 0);
    m.add_func(t, body);
    m.add_export("grow", 0, 0);
    RuntimeConfig cfg;
    cfg.max_memory_bytes = 65536;
    const RunResult r = run_module(m.build(), "grow", {Value::i32(1)}, cfg);
    CHECK(r.ok && r.vals[0].as_i32() == -1);
    RuntimeConfig off;
    off.max_memory_bytes = 0;
    const RunResult r2 = run_module(m.build(), "grow", {Value::i32(1)}, off);
    CHECK(r2.ok && r2.vals[0].as_i32() == 1);
  }
  {
    // Initial table exceeds max_table_elems, and table.grow capped.
    ModBuilder m;
    m.add_table(0x70, 10);
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(m.build()), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    RuntimeConfig cfg;
    cfg.max_table_elems = 5;
    Instance inst;
    CHECK(!instantiate(sp, inst, err, cfg));
    CHECK(err.find("table size exceeds limit") != std::string::npos);

    ModBuilder mg;
    mg.add_table(0x70, 4);
    const uint32_t t = mg.add_type({0x7F}, {0x7F});
    Bytes body;
    emit_op(body, Op::RefNull);
    body.push_back(0x70);
    append(body, instr_local_get(0));
    emit_op(body, Op::TableGrow);
    put_u32(body, 0);
    mg.add_func(t, body);
    mg.add_export("grow", 0, 0);
    RuntimeConfig gcfg;
    gcfg.max_table_elems = 5;
    const RunResult r = run_module(mg.build(), "grow", {Value::i32(4)}, gcfg);
    CHECK(r.ok && r.vals[0].as_i32() == -1);
    const RunResult r2 = run_module(mg.build(), "grow", {Value::i32(1)}, gcfg);
    CHECK(r2.ok && r2.vals[0].as_i32() == 4);
  }
  {
    // Call depth limit (non-tail recursion) and fuel failure are clean errors.
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    append(body, instr_local_get(0));
    emit_op(body, Op::I32Eqz);
    body.push_back(0x04);  // if (result i32)
    body.push_back(0x7F);
    append(body, instr_i32(1));
    body.push_back(0x05);  // else
    append(body, instr_local_get(0));
    append(body, instr_i32(1));
    emit_op(body, Op::I32Sub);
    append(body, instr_call(0));
    append(body, instr_i32(1));
    emit_op(body, Op::I32Add);
    body.push_back(0x0B);
    m.add_func(t, body);
    m.add_export("rec", 0, 0);
    RuntimeConfig cfg;
    cfg.max_call_depth = 16;
    const RunResult r = run_module(m.build(), "rec", {Value::i32(100)}, cfg);
    CHECK(!r.ok && r.err.find("call stack exhausted") != std::string::npos);
    const RunResult r2 = run_module(m.build(), "rec", {Value::i32(5)}, cfg);
    CHECK(r2.ok && r2.vals[0].as_i32() == 6);
  }
  {
    // Traps are reported as errors, not crashes.
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    Bytes body;
    append(body, instr_local_get(0));
    append(body, instr_i32(0));
    emit_op(body, Op::I32DivS);
    m.add_func(t, body);
    m.add_export("div", 0, 0);
    const RunResult r = run_module(m.build(), "div", {Value::i32(1)});
    CHECK(!r.ok && r.err.find("integer divide by zero") != std::string::npos);
  }
}

void test_multi_memory() {
  ModBuilder m;
  m.add_memory(1, 2);
  m.add_memory(1, 2);
  m.add_data_active(1, 0, std::string_view("ABCD", 4));
  m.add_data_passive(std::string_view("WXYZ", 4));

  // store1(addr, val) and load1(addr) using explicit memidx 1.
  const uint32_t t_st = m.add_type({0x7F, 0x7F}, {});
  Bytes st;
  append(st, instr_local_get(0));
  append(st, instr_local_get(1));
  emit_op(st, Op::I32Store);
  emit_memarg(st, 2, 0, 1);
  m.add_func(t_st, st);
  const uint32_t t_ld = m.add_type({0x7F}, {0x7F});
  Bytes ld;
  append(ld, instr_local_get(0));
  emit_op(ld, Op::I32Load);
  emit_memarg(ld, 2, 0, 1);
  m.add_func(t_ld, ld);

  // store0(addr, val)
  Bytes st0;
  append(st0, instr_local_get(0));
  append(st0, instr_local_get(1));
  emit_op(st0, Op::I32Store);
  emit_memarg(st0, 2, 0, 0);
  m.add_func(t_st, st0);

  // size0(), size1(), grow1(delta)
  const uint32_t t_size = m.add_type({}, {0x7F});
  Bytes s0;
  emit_op(s0, Op::MemorySize);
  put_u32(s0, 0);
  m.add_func(t_size, s0);
  Bytes s1;
  emit_op(s1, Op::MemorySize);
  put_u32(s1, 1);
  m.add_func(t_size, s1);
  const uint32_t t_grow = m.add_type({0x7F}, {0x7F});
  Bytes g1;
  append(g1, instr_local_get(0));
  emit_op(g1, Op::MemoryGrow);
  put_u32(g1, 1);
  m.add_func(t_grow, g1);

  // copy10(dst, src, n): memory.copy dstmem=1 srcmem=0
  const uint32_t t_copy = m.add_type({0x7F, 0x7F, 0x7F}, {});
  Bytes cp;
  append(cp, instr_local_get(0));
  append(cp, instr_local_get(1));
  append(cp, instr_local_get(2));
  emit_op(cp, Op::MemoryCopy);
  put_u32(cp, 1);
  put_u32(cp, 0);
  m.add_func(t_copy, cp);

  // init1(dst, src, n): memory.init memidx=1 data=0
  Bytes ini;
  append(ini, instr_local_get(0));
  append(ini, instr_local_get(1));
  append(ini, instr_local_get(2));
  emit_op(ini, Op::MemoryInit);
  put_u32(ini, 1);
  put_u32(ini, 1);
  m.add_func(t_copy, ini);

  // fill1(dst, val, n): memory.fill memidx=1
  Bytes fil;
  append(fil, instr_local_get(0));
  append(fil, instr_local_get(1));
  append(fil, instr_local_get(2));
  emit_op(fil, Op::MemoryFill);
  put_u32(fil, 1);
  m.add_func(t_copy, fil);

  m.add_export("store1", 0, 0);
  m.add_export("load1", 0, 1);
  m.add_export("store0", 0, 2);
  m.add_export("size0", 0, 3);
  m.add_export("size1", 0, 4);
  m.add_export("grow1", 0, 5);
  m.add_export("copy10", 0, 6);
  m.add_export("init1", 0, 7);
  m.add_export("fill1", 0, 8);

  const Bytes bin = m.build();
  Module mod;
  std::string err;
  CHECK(decode_and_validate(sv(bin), mod, err));
  auto sp = std::make_shared<Module>(std::move(mod));
  Instance inst;
  CHECK(instantiate(sp, inst, err));
  CHECK(inst.memories.size() == 2);
  std::vector<Value> res;

  // Active data segment landed in memory 1 only.
  CHECK(invoke_export(inst, "load1", {Value::i32(0)}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 0x44434241);
  CHECK(inst.memories[0]->bytes[0] == 0 && inst.memories[1]->bytes[0] == 'A');

  // Writes via explicit memory index.
  CHECK(invoke_export(inst, "store1", {Value::i32(4), Value::i32(0x11223344)}, res, err));
  CHECK(inst.memories[1]->bytes[4] == 0x44 && inst.memories[1]->bytes[7] == 0x11);
  CHECK(inst.memories[0]->bytes[4] == 0);
  CHECK(invoke_export(inst, "store0", {Value::i32(0), Value::i32(0x55667788)}, res, err));
  CHECK(inst.memories[0]->bytes[0] == static_cast<uint8_t>(0x88));
  CHECK(inst.memories[1]->bytes[0] == 'A');

  // Size and grow with explicit memory index and max limits.
  CHECK(invoke_export(inst, "size0", {}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 1);
  CHECK(invoke_export(inst, "size1", {}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 1);
  CHECK(invoke_export(inst, "grow1", {Value::i32(1)}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 1);
  CHECK(invoke_export(inst, "size1", {}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 2);
  CHECK(invoke_export(inst, "grow1", {Value::i32(1)}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == -1);

  // Cross-memory copy: memory 0 -> memory 1.
  CHECK(invoke_export(inst, "copy10", {Value::i32(8), Value::i32(0), Value::i32(4)}, res, err));
  CHECK(invoke_export(inst, "load1", {Value::i32(8)}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 0x55667788);

  // memory.init into memory 1 from passive segment.
  CHECK(invoke_export(inst, "init1", {Value::i32(12), Value::i32(0), Value::i32(4)}, res, err));
  CHECK(inst.memories[1]->bytes[12] == 'W' && inst.memories[1]->bytes[15] == 'Z');
  CHECK(invoke_export(inst, "load1", {Value::i32(12)}, res, err));
  CHECK(res.size() == 1 && res[0].as_i32() == 0x5A595857);

  // memory.fill on memory 1.
  CHECK(invoke_export(inst, "fill1", {Value::i32(20), Value::i32(0x7A), Value::i32(3)}, res, err));
  CHECK(inst.memories[1]->bytes[20] == 0x7A && inst.memories[1]->bytes[22] == 0x7A);
  CHECK(inst.memories[1]->bytes[23] == 0);

  // Validation rejects an out-of-range memory index and bad alignment flags.
  {
    ModBuilder bad;
    bad.add_memory(1);
    const uint32_t t = bad.add_type({}, {0x7F});
    Bytes b;
    append(b, instr_i32(0));
    emit_op(b, Op::I32Load);
    emit_memarg(b, 2, 0, 1);
    bad.add_func(t, b);
    Module modb;
    std::string errb;
    CHECK(!decode_and_validate(sv(bad.build()), modb, errb));
    CHECK(errb.find("unknown memory") != std::string::npos);
  }
  {
    ModBuilder bad;
    bad.add_memory(1);
    const uint32_t t = bad.add_type({}, {0x7F});
    Bytes b;
    append(b, instr_i32(0));
    emit_op(b, Op::I32Load);
    emit_memarg(b, 3, 0, 0);
    bad.add_func(t, b);
    Module modb;
    std::string errb;
    CHECK(!decode_and_validate(sv(bad.build()), modb, errb));
    CHECK(errb.find("alignment") != std::string::npos);
  }
}

void test_tail_calls() {
  // Deep tail recursion beyond max_call_depth.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F, 0x7F}, {0x7F});
    Bytes body;
    append(body, instr_local_get(0));
    emit_op(body, Op::I32Eqz);
    body.push_back(0x04);
    body.push_back(0x7F);
    append(body, instr_local_get(1));
    body.push_back(0x05);
    append(body, instr_local_get(0));
    append(body, instr_i32(1));
    emit_op(body, Op::I32Sub);
    append(body, instr_local_get(1));
    append(body, instr_i32(1));
    emit_op(body, Op::I32Add);
    emit_op(body, Op::ReturnCall);
    put_u32(body, 0);
    body.push_back(0x0B);
    m.add_func(t, body);
    m.add_export("sum", 0, 0);
    RuntimeConfig cfg;
    cfg.max_call_depth = 16;
    const RunResult r = run_module(m.build(), "sum", {Value::i32(100000), Value::i32(0)}, cfg);
    CHECK(r.ok && r.vals.size() == 1 && r.vals[0].as_i32() == 100000);
  }

  // Mutual tail recursion.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F, 0x7F}, {0x7F});
    // even(n, acc): if n == 0 return acc; else return_call odd(n-1, acc+1)
    Bytes even;
    append(even, instr_local_get(0));
    emit_op(even, Op::I32Eqz);
    even.push_back(0x04);
    even.push_back(0x7F);
    append(even, instr_local_get(1));
    even.push_back(0x05);
    append(even, instr_local_get(0));
    append(even, instr_i32(1));
    emit_op(even, Op::I32Sub);
    append(even, instr_local_get(1));
    append(even, instr_i32(1));
    emit_op(even, Op::I32Add);
    emit_op(even, Op::ReturnCall);
    put_u32(even, 1);
    even.push_back(0x0B);
    m.add_func(t, even);
    Bytes odd;
    append(odd, instr_local_get(0));
    emit_op(odd, Op::I32Eqz);
    odd.push_back(0x04);
    odd.push_back(0x7F);
    append(odd, instr_local_get(1));
    odd.push_back(0x05);
    append(odd, instr_local_get(0));
    append(odd, instr_i32(1));
    emit_op(odd, Op::I32Sub);
    append(odd, instr_local_get(1));
    append(odd, instr_i32(1));
    emit_op(odd, Op::I32Add);
    emit_op(odd, Op::ReturnCall);
    put_u32(odd, 0);
    odd.push_back(0x0B);
    m.add_func(t, odd);
    m.add_export("even", 0, 0);
    RuntimeConfig cfg;
    cfg.max_call_depth = 8;
    const RunResult r = run_module(m.build(), "even", {Value::i32(50001), Value::i32(0)}, cfg);
    CHECK(r.ok && r.vals.size() == 1 && r.vals[0].as_i32() == 50001);
  }

  // return_call_indirect dispatch through a table.
  {
    ModBuilder m;
    const uint32_t tv = m.add_type({0x7F}, {0x7F});
    const uint32_t tw = m.add_type({0x7F, 0x7F}, {0x7F});
    m.add_table(0x70, 2);
    // f0(x) = x + 1
    Bytes b0;
    append(b0, instr_local_get(0));
    append(b0, instr_i32(1));
    emit_op(b0, Op::I32Add);
    m.add_func(tv, b0);
    // f1(x) = x + 100
    Bytes b1;
    append(b1, instr_local_get(0));
    append(b1, instr_i32(100));
    emit_op(b1, Op::I32Add);
    m.add_func(tv, b1);
    m.add_elem_active(0, 0, {0, 1});
    // tail_indirect(x, slot): return_call_indirect type 0 table 0
    Bytes ti;
    append(ti, instr_local_get(0));
    append(ti, instr_local_get(1));
    emit_op(ti, Op::ReturnCallIndirect);
    put_u32(ti, tv);
    put_u32(ti, 0);
    m.add_func(tw, ti);
    m.add_export("ti", 0, 2);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "ti", {Value::i32(5), Value::i32(0)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 6);
    CHECK(invoke_export(inst, "ti", {Value::i32(5), Value::i32(1)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 105);
    CHECK(!invoke_export(inst, "ti", {Value::i32(5), Value::i32(2)}, res, err));
    CHECK(err.find("undefined element") != std::string::npos);
  }

  // Tail call to a host import.
  {
    ModBuilder m;
    const uint32_t t = m.add_type({0x7F}, {0x7F});
    m.add_import_func("env", "inc", t);
    Bytes body;
    append(body, instr_local_get(0));
    emit_op(body, Op::ReturnCall);
    put_u32(body, 0);
    m.add_func(t, body);
    m.add_export("f", 0, 1);
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(m.build()), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    ImportObject io;
    io.add_function("env", "inc", FuncType{{ValType::I32}, {ValType::I32}},
                    [](Instance&, const std::vector<Value>& args, std::vector<Value>& out,
                       std::string&) -> bool {
                      out.push_back(Value::i32(args[0].as_i32() + 1));
                      return true;
                    });
    Instance inst;
    CHECK(instantiate(sp, inst, err, io));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "f", {Value::i32(41)}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 42);
  }

  // Validation failures for tail calls.
  {
    // Result type mismatch: void function tail-calls i32 function.
    ModBuilder m;
    const uint32_t t_i = m.add_type({}, {0x7F});
    const uint32_t t_v = m.add_type({}, {});
    Bytes bi;
    append(bi, instr_i32(1));
    m.add_func(t_i, bi);
    Bytes bv;
    append(bv, instr_call(0));  // call_result discarded by void return_call below
    // return_call i32 function from void function.
    Bytes bv2;
    emit_op(bv2, Op::ReturnCall);
    put_u32(bv2, 0);
    m.add_func(t_v, bv2);
    Module mod;
    std::string err;
    CHECK(!decode_and_validate(sv(m.build()), mod, err));
    CHECK(err.find("return_call result types") != std::string::npos);
  }
  {
    // return_call_indirect result mismatch.
    ModBuilder m;
    const uint32_t t_i = m.add_type({}, {0x7F});
    const uint32_t t_v = m.add_type({0x7F}, {});
    m.add_table(0x70, 1);
    Bytes b;
    append(b, instr_i32(0));
    emit_op(b, Op::ReturnCallIndirect);
    put_u32(b, t_i);
    put_u32(b, 0);
    m.add_func(t_v, b);
    Module mod;
    std::string err;
    CHECK(!decode_and_validate(sv(m.build()), mod, err));
    CHECK(err.find("return_call_indirect result types") != std::string::npos);
  }
  {
    // Unknown function in return_call.
    ModBuilder m;
    const uint32_t t = m.add_type({}, {});
    Bytes b;
    emit_op(b, Op::ReturnCall);
    put_u32(b, 5);
    m.add_func(t, b);
    Module mod;
    std::string err;
    CHECK(!decode_and_validate(sv(m.build()), mod, err));
    CHECK(err.find("unknown function") != std::string::npos);
  }
}

void test_exception_handling() {
  // Basic throw/catch, catch_all, tag ordering, nested rethrow, delegate.
  {
    ModBuilder m;
    const uint32_t t_ri = m.add_type({}, {0x7F});
    const uint32_t t_i_void = m.add_type({0x7F}, {});
    // Two tags with i32 payload, tag 0 and tag 1.
    m.add_tag(t_i_void);
    m.add_tag(t_i_void);
    // throw0(p): throw tag 0.
    Bytes th0;
    append(th0, instr_local_get(0));
    append(th0, instr_throw(0));
    m.add_func(t_i_void, th0);
    // throw1(p): throw tag 1.
    Bytes th1;
    append(th1, instr_local_get(0));
    append(th1, instr_throw(1));
    m.add_func(t_i_void, th1);

    // catch0(): try (result i32) i32.const 7 throw 0 catch 0 end
    Bytes c0;
    emit_op(c0, Op::Try);
    emit_blocktype(c0, -1);
    append(c0, instr_i32(7));
    append(c0, instr_throw(0));
    append(c0, instr_catch(0));
    emit_op(c0, Op::End);
    m.add_func(t_ri, c0);

    // catch_all_fn(): try (result i32) i32.const 99 throw 0 catch_all i32.const 5 end
    Bytes ca;
    emit_op(ca, Op::Try);
    emit_blocktype(ca, -1);
    append(ca, instr_i32(99));
    append(ca, instr_throw(0));
    emit_op(ca, Op::CatchAll);
    append(ca, instr_i32(5));
    emit_op(ca, Op::End);
    m.add_func(t_ri, ca);

    // catch_order(): try (result i32) i32.const 8 throw 1 catch 0 (returns 0? unreachable)
    // catch 1 returns param (8) end
    Bytes co;
    emit_op(co, Op::Try);
    emit_blocktype(co, -1);
    append(co, instr_i32(8));
    append(co, instr_throw(1));
    append(co, instr_catch(0));
    append(co, instr_catch(1));
    emit_op(co, Op::End);
    m.add_func(t_ri, co);

    // inner_rethrow(): outer try(result i32) { inner try(void) throw11 catch0 rethrow0 end;
    //   i32.const 0 } catch 0 { param on stack } end
    Bytes ir;
    emit_op(ir, Op::Try);
    emit_blocktype(ir, -1);  // outer result i32
    emit_op(ir, Op::Try);
    emit_blocktype(ir, -4);  // inner void blocktype -64? wait -64 is void
    // Use 0x40 for void.
    ir.pop_back();
    ir.push_back(0x40);
    append(ir, instr_i32(11));
    append(ir, instr_throw(0));
    append(ir, instr_catch(0));
    append(ir, instr_rethrow(0));
    emit_op(ir, Op::End);  // end inner try
    append(ir, instr_i32(0));
    append(ir, instr_catch(0));
    emit_op(ir, Op::End);  // end outer try
    m.add_func(t_ri, ir);

    // delegate_fn(): outer try(result i32) { inner try(void) throw14 delegate 0; i32.const 0 }
    //   catch 0 { param } end
    Bytes df;
    emit_op(df, Op::Try);
    emit_blocktype(df, -1);
    emit_op(df, Op::Try);
    df.push_back(0x40);
    append(df, instr_i32(14));
    append(df, instr_throw(0));
    emit_op(df, Op::Delegate);
    put_u32(df, 0);
    append(df, instr_i32(0));
    append(df, instr_catch(0));
    emit_op(df, Op::End);
    m.add_func(t_ri, df);

    // delegate_normal(): outer try(result i32) { inner try(void) delegate 0; i32.const 33 }
    //   catch 0 { i32.const 0 } end
    Bytes dn;
    emit_op(dn, Op::Try);
    emit_blocktype(dn, -1);
    emit_op(dn, Op::Try);
    dn.push_back(0x40);
    emit_op(dn, Op::Delegate);
    put_u32(dn, 0);
    append(dn, instr_i32(33));
    append(dn, instr_catch(0));
    emit_op(dn, Op::End);
    m.add_func(t_ri, dn);

    // rethrow_outer(): outer try(result i32) { block { inner try(void) throw21 catch0
    //   rethrow 0 end; br 1 } i32.const 0 } catch 0 { param } end
    // Verify rethrow crosses a catch and nested try.
    // (Simpler nested two tries, rethrow from inner catch caught by outer.)
    // already covered in inner_rethrow.

    // uncaught(p): throw 0 directly (exported).
    Bytes unc;
    append(unc, instr_local_get(0));
    append(unc, instr_throw(0));
    m.add_func(t_i_void, unc);

    // propagate(): calls throw0(23) without a try.
    Bytes pr;
    append(pr, instr_i32(23));
    append(pr, instr_call(0));
    emit_op(pr, Op::Unreachable);
    m.add_func(t_ri, pr);

    // rethrow across function: caller has try catch, callee rethrows? covered by propagate.

    m.add_export("catch0", 0, 2);
    m.add_export("catch_all", 0, 3);
    m.add_export("catch_order", 0, 4);
    m.add_export("inner_rethrow", 0, 5);
    m.add_export("delegate", 0, 6);
    m.add_export("delegate_normal", 0, 7);
    m.add_export("uncaught", 0, 8);
    m.add_export("propagate", 0, 9);

    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "catch0", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 7);
    CHECK(invoke_export(inst, "catch_all", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 5);
    CHECK(invoke_export(inst, "catch_order", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 8);
    CHECK(invoke_export(inst, "inner_rethrow", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 11);
    CHECK(invoke_export(inst, "delegate", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 14);
    CHECK(invoke_export(inst, "delegate_normal", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 33);

    // Uncaught exception at the API boundary is an error, not a crash.
    CHECK(!invoke_export(inst, "uncaught", {Value::i32(1)}, res, err));
    CHECK(err.find("uncaught exception") != std::string::npos);
    CHECK(!invoke_export(inst, "propagate", {}, res, err));
    CHECK(err.find("uncaught exception") != std::string::npos);
    // Instance stays usable after a trap/exception failure.
    CHECK(invoke_export(inst, "catch0", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 7);
  }

  // Catch with multiple parameters, void tag, no catch_all, cross-function throw.
  {
    ModBuilder m;
    const uint32_t t_void = m.add_type({}, {});
    const uint32_t t_two = m.add_type({0x7F, 0x7F}, {});
    const uint32_t t_ri = m.add_type({}, {0x7F});
    m.add_tag(t_void);  // tag 0, no params
    m.add_tag(t_two);   // tag 1, two i32 params
    // throw_void(): throw 0
    Bytes tv;
    append(tv, instr_throw(0));
    m.add_func(t_void, tv);
    // throw_two(a, b): throw 1
    Bytes tt;
    append(tt, instr_local_get(0));
    append(tt, instr_local_get(1));
    append(tt, instr_throw(1));
    m.add_func(t_two, tt);
    // catch_void(): try(result i32) call throw_void; i32.const 0 catch 0 i32.const 6 end
    Bytes cv;
    emit_op(cv, Op::Try);
    emit_blocktype(cv, -1);
    append(cv, instr_call(0));
    append(cv, instr_i32(0));
    append(cv, instr_catch(0));
    append(cv, instr_i32(6));
    emit_op(cv, Op::End);
    m.add_func(t_ri, cv);
    // catch_two(): try(result i32) i32.const 3 i32.const 4 call throw_two; i32.const 0
    // catch 1 (params 3,4 on stack) i32.add end
    Bytes c2;
    emit_op(c2, Op::Try);
    emit_blocktype(c2, -1);
    append(c2, instr_i32(3));
    append(c2, instr_i32(4));
    append(c2, instr_call(1));
    append(c2, instr_i32(0));
    append(c2, instr_catch(1));
    emit_op(c2, Op::I32Add);
    emit_op(c2, Op::End);
    m.add_func(t_ri, c2);
    // throw_through(): try(result i32) call throw_two(5, 6); i32.const 0 catch 1
    // i32.mul end -> 30
    Bytes c3;
    emit_op(c3, Op::Try);
    emit_blocktype(c3, -1);
    append(c3, instr_i32(5));
    append(c3, instr_i32(6));
    append(c3, instr_call(1));
    append(c3, instr_i32(0));
    append(c3, instr_catch(1));
    emit_op(c3, Op::I32Mul);
    emit_op(c3, Op::End);
    m.add_func(t_ri, c3);
    m.add_export("catch_void", 0, 2);
    m.add_export("catch_two", 0, 3);
    m.add_export("throw_through", 0, 4);
    const Bytes bin = m.build();
    Module mod;
    std::string err;
    CHECK(decode_and_validate(sv(bin), mod, err));
    auto sp = std::make_shared<Module>(std::move(mod));
    Instance inst;
    CHECK(instantiate(sp, inst, err));
    std::vector<Value> res;
    CHECK(invoke_export(inst, "catch_void", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 6);
    CHECK(invoke_export(inst, "catch_two", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 7);
    CHECK(invoke_export(inst, "throw_through", {}, res, err));
    CHECK(res.size() == 1 && res[0].as_i32() == 30);
  }

  // Exception thrown during host call is not swallowed by host error handling
  // (host function calling back into wasm is a top-level boundary).
  {
    // Validation failures.
    // 1. Tag type with results.
    {
      ModBuilder m;
      const uint32_t t_bad = m.add_type({0x7F}, {0x7F});
      m.add_tag(t_bad);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("tag type must not have results") != std::string::npos);
    }
    // 2. Try without catch or delegate.
    {
      ModBuilder m;
      const uint32_t t = m.add_type({}, {});
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      emit_op(b, Op::End);
      m.add_func(t, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("try without catch or delegate") != std::string::npos);
    }
    // 3. Throw unknown tag.
    {
      ModBuilder m;
      const uint32_t t = m.add_type({}, {});
      Bytes b;
      append(b, instr_throw(0));
      m.add_func(t, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("unknown tag") != std::string::npos);
    }
    // 4. Catch unknown tag.
    {
      ModBuilder m;
      const uint32_t t = m.add_type({}, {});
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      append(b, instr_catch(0));
      emit_op(b, Op::End);
      m.add_func(t, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("unknown tag") != std::string::npos);
    }
    // 5. Throw operand type mismatch.
    {
      ModBuilder m;
      const uint32_t t_void = m.add_type({}, {});
      const uint32_t t_tag = m.add_type({0x7C}, {});  // (f32)->()
      m.add_tag(t_tag);
      Bytes b;
      append(b, instr_i32(1));
      append(b, instr_throw(0));
      m.add_func(t_void, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("type mismatch") != std::string::npos);
    }
    // 6. Rethrow outside catch.
    {
      ModBuilder m;
      const uint32_t t_void = m.add_type({}, {});
      const uint32_t t_tag = m.add_type({}, {});
      m.add_tag(t_tag);
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      append(b, instr_rethrow(0));
      append(b, instr_catch(0));
      emit_op(b, Op::End);
      m.add_func(t_void, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("rethrow target must be a catch block label") != std::string::npos);
    }
    // 7. Rethrow depth out of range.
    {
      ModBuilder m;
      const uint32_t t_void = m.add_type({}, {});
      const uint32_t t_tag = m.add_type({}, {});
      m.add_tag(t_tag);
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      append(b, instr_throw(0));
      append(b, instr_catch(0));
      append(b, instr_rethrow(5));
      emit_op(b, Op::End);
      m.add_func(t_void, b);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("unknown label") != std::string::npos);
    }
    // 8. Catch after catch_all is a decode error.
    {
      ModBuilder m;
      const uint32_t t_void = m.add_type({}, {});
      const uint32_t t_tag = m.add_type({}, {});
      m.add_tag(t_tag);
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      emit_op(b, Op::CatchAll);
      append(b, instr_catch(0));
      emit_op(b, Op::End);
      m.add_func(t_void, b);
      Module mod;
      std::string err;
      CHECK(!decode(sv(m.build()), mod, err));
      CHECK(err.find("catch after catch_all") != std::string::npos);
    }
    // 9. Delegate after catch is a decode error.
    {
      ModBuilder m;
      const uint32_t t_void = m.add_type({}, {});
      const uint32_t t_tag = m.add_type({}, {});
      m.add_tag(t_tag);
      Bytes b;
      emit_op(b, Op::Try);
      b.push_back(0x40);
      append(b, instr_catch(0));
      emit_op(b, Op::Delegate);
      put_u32(b, 0);
      m.add_func(t_void, b);
      Module mod;
      std::string err;
      CHECK(!decode(sv(m.build()), mod, err));
      CHECK(err.find("delegate cannot follow catch") != std::string::npos);
    }
    // 10. Imported tag type with results is rejected.
    {
      ModBuilder m;
      const uint32_t t_bad = m.add_type({0x7F}, {0x7F});
      m.add_import_tag("env", "t", t_bad);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("tag type must not have results") != std::string::npos);
    }
    // 11. Export tag index out of range.
    {
      ModBuilder m;
      m.add_export("t", 4, 0);
      Module mod;
      std::string err;
      CHECK(!decode_and_validate(sv(m.build()), mod, err));
      CHECK(err.find("export index out of range") != std::string::npos);
    }
  }
}

}  // namespace

int main() {
  test_decode_and_validate();
  test_integer_ops();
  test_float_ops();
  test_conversions();
  test_control_flow();
  test_memory_and_bulk();
  test_globals_start_tables();
  test_host_imports_and_sandbox();
  test_multi_memory();
  test_tail_calls();
  test_exception_handling();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
