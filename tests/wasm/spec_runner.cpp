// Minimal WAST runner for btui's WebAssembly engine.
//
// Supports the binary-module subset of the wasm spec test script format:
//   (module $id? binary "...")
//   (register "name" $id?)
//   (invoke "export" consts...) / (get "export")
//   (assert_return action expected...)
//   (assert_return_canonical_nan action) / (assert_return_arithmetic_nan action)
//   (assert_trap action "msg") / (assert_trap (module binary "...") "msg")
//   (assert_exhaustion action "msg")
//   (assert_malformed (module binary "...") "msg")
//   (assert_invalid (module binary "...") "msg")
//   (assert_unlinkable (module binary "...") "msg")
//   (assert_uninstantiable (module binary "...") "msg")
//
// Text-format modules require a WAT assembler, which is out of scope here.
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "wasm/wasm.hpp"

namespace {

using btui::wasm::Export;
using btui::wasm::FuncType;
using btui::wasm::Import;
using btui::wasm::ImportObject;
using btui::wasm::Instance;
using btui::wasm::Module;
using btui::wasm::RuntimeConfig;
using btui::wasm::ValType;
using btui::wasm::Value;

struct Token {
  enum class Kind { LParen, RParen, Atom, Str, End };
  Kind kind = Kind::End;
  std::string text;
  int line = 0;
};

int hex_digit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool lex_all(std::string_view src, std::vector<Token>& out, std::string& err) {
  size_t i = 0;
  int line = 1;
  const size_t n = src.size();
  auto is_space = [](unsigned char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f' || c == '\v';
  };
  while (i < n) {
    const char c = src[i];
    if (c == '\n') {
      ++line;
      ++i;
      continue;
    }
    if (is_space(static_cast<unsigned char>(c))) {
      ++i;
      continue;
    }
    if (c == ';' && i + 1 < n && src[i + 1] == ';') {
      i += 2;
      while (i < n && src[i] != '\n') ++i;
      continue;
    }
    if (c == '(' && i + 1 < n && src[i + 1] == ';') {
      int depth = 1;
      i += 2;
      while (i < n && depth > 0) {
        if (src[i] == '(' && i + 1 < n && src[i + 1] == ';') {
          ++depth;
          i += 2;
        } else if (src[i] == ';' && i + 1 < n && src[i + 1] == ')') {
          --depth;
          i += 2;
        } else {
          if (src[i] == '\n') ++line;
          ++i;
        }
      }
      if (depth > 0) {
        err = "unterminated block comment";
        return false;
      }
      continue;
    }
    if (c == '(') {
      out.push_back(Token{Token::Kind::LParen, "(", line});
      ++i;
      continue;
    }
    if (c == ')') {
      out.push_back(Token{Token::Kind::RParen, ")", line});
      ++i;
      continue;
    }
    if (c == '"') {
      const int start_line = line;
      ++i;
      std::string s;
      bool closed = false;
      while (i < n) {
        char ch = src[i++];
        if (ch == '"') {
          closed = true;
          break;
        }
        if (ch != '\\') {
          if (ch == '\n') ++line;
          s.push_back(ch);
          continue;
        }
        if (i >= n) break;
        const char e = src[i++];
        switch (e) {
          case 'n': s.push_back('\n'); break;
          case 't': s.push_back('\t'); break;
          case 'r': s.push_back('\r'); break;
          case '"': s.push_back('"'); break;
          case '\'': s.push_back('\''); break;
          case '\\': s.push_back('\\'); break;
          case 'u': {
            if (i < n && src[i] == '{') {
              ++i;
              uint32_t cp = 0;
              bool any = false;
              while (i < n && src[i] != '}') {
                const int d = hex_digit(src[i++]);
                if (d < 0) {
                  err = "invalid \\u escape";
                  return false;
                }
                cp = cp * 16u + static_cast<uint32_t>(d);
                any = true;
              }
              if (i < n && src[i] == '}') ++i;
              if (!any || cp > 0x10FFFFu) {
                err = "invalid \\u escape";
                return false;
              }
              if (cp < 0x80u) {
                s.push_back(static_cast<char>(cp));
              } else if (cp < 0x800u) {
                s.push_back(static_cast<char>(0xC0u | (cp >> 6)));
                s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
              } else if (cp < 0x10000u) {
                s.push_back(static_cast<char>(0xE0u | (cp >> 12)));
                s.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
              } else {
                s.push_back(static_cast<char>(0xF0u | (cp >> 18)));
                s.push_back(static_cast<char>(0x80u | ((cp >> 12) & 0x3Fu)));
                s.push_back(static_cast<char>(0x80u | ((cp >> 6) & 0x3Fu)));
                s.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
              }
            } else {
              s.push_back('u');
            }
            break;
          }
          default: {
            const int h1 = hex_digit(e);
            if (h1 >= 0 && i < n) {
              const int h2 = hex_digit(src[i]);
              if (h2 >= 0) {
                ++i;
                s.push_back(static_cast<char>((h1 << 4) | h2));
                break;
              }
            }
            s.push_back(e);
            break;
          }
        }
      }
      if (!closed) {
        err = "unterminated string literal";
        return false;
      }
      out.push_back(Token{Token::Kind::Str, std::move(s), start_line});
      continue;
    }
    const int start_line = line;
    const size_t start = i;
    while (i < n) {
      const unsigned char ch = static_cast<unsigned char>(src[i]);
      if (is_space(ch) || ch == '(' || ch == ')' || ch == '"') break;
      if (ch == ';' && i + 1 < n && src[i + 1] == ';') break;
      ++i;
    }
    if (i == start) {
      err = "unexpected character in input";
      return false;
    }
    out.push_back(Token{Token::Kind::Atom, std::string(src.substr(start, i - start)), start_line});
  }
  out.push_back(Token{Token::Kind::End, "", line});
  return true;
}

struct SExpr {
  enum class Kind { Atom, Str, List };
  Kind kind = Kind::Atom;
  std::string text;
  std::vector<SExpr> list;
  int line = 0;
};

bool parse_expr(const std::vector<Token>& toks, size_t& pos, SExpr& out, std::string& err) {
  const Token& t = toks[pos];
  if (t.kind == Token::Kind::LParen) {
    out.kind = SExpr::Kind::List;
    out.line = t.line;
    ++pos;
    for (;;) {
      if (toks[pos].kind == Token::Kind::End) {
        err = "unexpected end of input inside list";
        return false;
      }
      if (toks[pos].kind == Token::Kind::RParen) {
        ++pos;
        return true;
      }
      SExpr child;
      if (!parse_expr(toks, pos, child, err)) return false;
      out.list.push_back(std::move(child));
    }
  }
  if (t.kind == Token::Kind::RParen) {
    err = "unexpected ')'";
    return false;
  }
  if (t.kind == Token::Kind::Atom || t.kind == Token::Kind::Str) {
    out.kind = t.kind == Token::Kind::Atom ? SExpr::Kind::Atom : SExpr::Kind::Str;
    out.text = t.text;
    out.line = t.line;
    ++pos;
    return true;
  }
  err = "unexpected token";
  return false;
}

bool parse_all(std::string_view src, std::vector<SExpr>& forms, std::string& err) {
  std::vector<Token> toks;
  if (!lex_all(src, toks, err)) return false;
  size_t pos = 0;
  while (toks[pos].kind != Token::Kind::End) {
    SExpr e;
    if (!parse_expr(toks, pos, e, err)) return false;
    forms.push_back(std::move(e));
  }
  return true;
}

bool is_atom(const SExpr& e, const char* s) {
  return e.kind == SExpr::Kind::Atom && e.text == s;
}

bool is_list_head(const SExpr& e, const char* s) {
  return e.kind == SExpr::Kind::List && !e.list.empty() && is_atom(e.list[0], s);
}

std::string strip_underscores(const std::string& in) {
  std::string out;
  out.reserve(in.size());
  for (char c : in) {
    if (c != '_') out.push_back(c);
  }
  return out;
}

bool parse_uint_literal(const std::string& raw, uint64_t& out) {
  const std::string s = strip_underscores(raw);
  size_t i = 0;
  bool neg = false;
  if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
    neg = s[i] == '-';
    ++i;
  }
  if (i >= s.size()) return false;
  int base = 10;
  if (i + 1 < s.size() && s[i] == '0' && (s[i + 1] == 'x' || s[i + 1] == 'X')) {
    base = 16;
    i += 2;
  }
  if (i >= s.size()) return false;
  uint64_t v = 0;
  for (; i < s.size(); ++i) {
    const int d = hex_digit(s[i]);
    if (d < 0 || d >= base) return false;
    v = v * static_cast<uint64_t>(base) + static_cast<uint64_t>(d);
  }
  out = neg ? (0u - v) : v;
  return true;
}

bool parse_hex_u64(const std::string& raw, uint64_t& out) {
  const std::string s = strip_underscores(raw);
  uint64_t v = 0;
  bool any = false;
  for (char c : s) {
    const int d = hex_digit(c);
    if (d < 0) return false;
    v = v * 16u + static_cast<uint64_t>(d);
    any = true;
  }
  if (!any) return false;
  out = v;
  return true;
}

enum class NanMode { None, Canonical, Arithmetic };

bool make_nan32(bool neg, uint32_t payload, Value& out) {
  if (payload == 0 || payload > 0x7FFFFFu) return false;
  out.type = ValType::F32;
  out.bits = (neg ? 0x80000000u : 0u) | 0x7F800000u | payload;
  return true;
}

bool make_nan64(bool neg, uint64_t payload, Value& out) {
  if (payload == 0 || payload > 0xFFFFFFFFFFFFFull) return false;
  out.type = ValType::F64;
  out.bits = (neg ? 0x8000000000000000ull : 0ull) | 0x7FF0000000000000ull | payload;
  return true;
}

bool parse_f32_literal(const std::string& raw, Value& out, NanMode& nan, std::string& err) {
  nan = NanMode::None;
  const std::string s = strip_underscores(raw);
  std::string low = s;
  for (char& c : low) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  bool neg = false;
  std::string body = low;
  if (!body.empty() && (body[0] == '+' || body[0] == '-')) {
    neg = body[0] == '-';
    body.erase(0, 1);
  }
  if (body == "nan") return make_nan32(neg, 0x400000u, out);
  if (body == "nan:canonical") {
    nan = NanMode::Canonical;
    return make_nan32(neg, 0x400000u, out);
  }
  if (body == "nan:arithmetic") {
    nan = NanMode::Arithmetic;
    return make_nan32(neg, 0x400000u, out);
  }
  if (body.rfind("nan:0x", 0) == 0) {
    uint64_t payload = 0;
    if (!parse_hex_u64(body.substr(6), payload)) {
      err = "invalid f32 nan payload: " + raw;
      return false;
    }
    return make_nan32(neg, static_cast<uint32_t>(payload), out);
  }
  if (body == "inf") {
    out.type = ValType::F32;
    out.bits = (neg ? 0x80000000u : 0u) | 0x7F800000u;
    return true;
  }
  errno = 0;
  char* end = nullptr;
  const float f = std::strtof(low.c_str(), &end);
  if (end == low.c_str() || *end != '\0') {
    err = "invalid f32 literal: " + raw;
    return false;
  }
  out = Value::f32(f);
  return true;
}

bool parse_f64_literal(const std::string& raw, Value& out, NanMode& nan, std::string& err) {
  nan = NanMode::None;
  const std::string s = strip_underscores(raw);
  std::string low = s;
  for (char& c : low) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  bool neg = false;
  std::string body = low;
  if (!body.empty() && (body[0] == '+' || body[0] == '-')) {
    neg = body[0] == '-';
    body.erase(0, 1);
  }
  if (body == "nan") return make_nan64(neg, 0x8000000000000ull, out);
  if (body == "nan:canonical") {
    nan = NanMode::Canonical;
    return make_nan64(neg, 0x8000000000000ull, out);
  }
  if (body == "nan:arithmetic") {
    nan = NanMode::Arithmetic;
    return make_nan64(neg, 0x8000000000000ull, out);
  }
  if (body.rfind("nan:0x", 0) == 0) {
    uint64_t payload = 0;
    if (!parse_hex_u64(body.substr(6), payload)) {
      err = "invalid f64 nan payload: " + raw;
      return false;
    }
    return make_nan64(neg, payload, out);
  }
  if (body == "inf") {
    out.type = ValType::F64;
    out.bits = (neg ? 0x8000000000000000ull : 0ull) | 0x7FF0000000000000ull;
    return true;
  }
  errno = 0;
  char* end = nullptr;
  const double d = std::strtod(low.c_str(), &end);
  if (end == low.c_str() || *end != '\0') {
    err = "invalid f64 literal: " + raw;
    return false;
  }
  out = Value::f64(d);
  return true;
}

struct Expected {
  Value value;
  NanMode nan = NanMode::None;
};

bool parse_const(const SExpr& e, Expected& out, std::string& err) {
  if (e.kind != SExpr::Kind::List || e.list.size() != 2 || e.list[0].kind != SExpr::Kind::Atom ||
      e.list[1].kind != SExpr::Kind::Atom) {
    err = "malformed constant expression";
    return false;
  }
  const std::string& op = e.list[0].text;
  const std::string& lit = e.list[1].text;
  out = Expected{};
  if (op == "i32.const") {
    uint64_t u = 0;
    if (!parse_uint_literal(lit, u)) {
      err = "invalid i32 literal: " + lit;
      return false;
    }
    out.value = Value::i32(static_cast<int32_t>(static_cast<uint32_t>(u)));
    return true;
  }
  if (op == "i64.const") {
    uint64_t u = 0;
    if (!parse_uint_literal(lit, u)) {
      err = "invalid i64 literal: " + lit;
      return false;
    }
    out.value = Value::i64(static_cast<int64_t>(u));
    return true;
  }
  if (op == "f32.const") {
    return parse_f32_literal(lit, out.value, out.nan, err);
  }
  if (op == "f64.const") {
    return parse_f64_literal(lit, out.value, out.nan, err);
  }
  if (op == "ref.null") {
    if (lit == "func") {
      out.value = Value::null_ref(ValType::FuncRef);
      return true;
    }
    if (lit == "extern") {
      out.value = Value::null_ref(ValType::ExternRef);
      return true;
    }
    err = "invalid ref.null type: " + lit;
    return false;
  }
  if (op == "ref.extern") {
    uint64_t u = 0;
    if (!parse_uint_literal(lit, u)) {
      err = "invalid ref.extern literal: " + lit;
      return false;
    }
    out.value = Value::ref(ValType::ExternRef, u);
    return true;
  }
  err = "unsupported constant: " + op;
  return false;
}

struct Action {
  bool is_get = false;
  std::string module_id;
  std::string name;
  std::vector<Value> args;
};

bool parse_action(const SExpr& e, Action& out, std::string& err) {
  if (e.kind != SExpr::Kind::List || e.list.empty() || e.list[0].kind != SExpr::Kind::Atom) {
    err = "expected action";
    return false;
  }
  const std::string& kind = e.list[0].text;
  if (kind != "invoke" && kind != "get") {
    err = "expected invoke or get, got: " + kind;
    return false;
  }
  out = Action{};
  out.is_get = kind == "get";
  size_t i = 1;
  if (i < e.list.size() && e.list[i].kind == SExpr::Kind::Atom && !e.list[i].text.empty() &&
      e.list[i].text[0] == '$') {
    out.module_id = e.list[i].text;
    ++i;
  }
  if (i >= e.list.size() || e.list[i].kind != SExpr::Kind::Str) {
    err = "expected export name string in action";
    return false;
  }
  out.name = e.list[i].text;
  ++i;
  for (; i < e.list.size(); ++i) {
    Expected c;
    if (!parse_const(e.list[i], c, err)) return false;
    out.args.push_back(c.value);
  }
  if (out.is_get && !out.args.empty()) {
    err = "get action takes no arguments";
    return false;
  }
  return true;
}

const FuncType* func_type_of(const Module& m, uint32_t index) {
  const uint32_t imported = m.imported_funcs();
  if (index < imported) {
    uint32_t k = 0;
    for (const Import& imp : m.imports) {
      if (imp.kind != 0) continue;
      if (k == index) {
        return imp.type_index < m.types.size() ? &m.types[imp.type_index] : nullptr;
      }
      ++k;
    }
    return nullptr;
  }
  const uint32_t d = index - imported;
  if (d >= m.func_types.size()) return nullptr;
  const uint32_t ti = m.func_types[d];
  return ti < m.types.size() ? &m.types[ti] : nullptr;
}

struct RunnerInstance {
  std::shared_ptr<const Module> mod;
  Instance inst;
};

struct Runner {
  std::string file;
  RuntimeConfig config;
  std::vector<std::unique_ptr<RunnerInstance>> owned;
  std::unordered_map<std::string, RunnerInstance*> named;
  std::unordered_map<std::string, RunnerInstance*> registered;
  RunnerInstance* current = nullptr;
  int passed = 0;
  int failed = 0;

  void fail(int line, const std::string& msg) {
    ++failed;
    std::printf("%s:%d: FAIL: %s\n", file.c_str(), line, msg.c_str());
  }

  void pass() { ++passed; }

  bool extract_module(const SExpr& form, std::string& id, std::string& bytes,
                      std::string& err) const {
    if (!is_list_head(form, "module")) {
      err = "expected (module ...)";
      return false;
    }
    size_t i = 1;
    id.clear();
    if (i < form.list.size() && form.list[i].kind == SExpr::Kind::Atom &&
        !form.list[i].text.empty() && form.list[i].text[0] == '$') {
      id = form.list[i].text;
      ++i;
    }
    if (i >= form.list.size()) {
      err = "empty module form (text format unsupported)";
      return false;
    }
    if (!is_atom(form.list[i], "binary")) {
      if (is_atom(form.list[i], "quote")) {
        err = "quoted modules are not supported";
      } else {
        err = "text-format modules are not supported (binary only)";
      }
      return false;
    }
    ++i;
    if (i + 1 != form.list.size() || form.list[i].kind != SExpr::Kind::Str) {
      err = "module binary expects a single string";
      return false;
    }
    bytes = form.list[i].text;
    return true;
  }

  void build_imports(const Module& mod, ImportObject& imports) const {
    for (const Import& imp : mod.imports) {
      const auto it = registered.find(imp.module);
      if (it == registered.end()) continue;
      RunnerInstance* prov = it->second;
      const Export* e = btui::wasm::find_export(*prov->mod, imp.name);
      if (e == nullptr || e->kind != imp.kind) continue;
      switch (imp.kind) {
        case 0: {
          const FuncType* ft = func_type_of(*prov->mod, e->index);
          if (ft == nullptr) continue;
          RunnerInstance* p = prov;
          const uint32_t fi = e->index;
          imports.add_function(
              imp.module, imp.name, *ft,
              [p, fi](Instance&, const std::vector<Value>& args, std::vector<Value>& results,
                      std::string& err) {
                return btui::wasm::invoke(p->inst, fi, args, results, err);
              });
          break;
        }
        case 1:
          if (e->index >= prov->inst.tables.size()) continue;
          imports.add_table(imp.module, imp.name, prov->inst.tables[e->index]);
          break;
        case 2:
          if (e->index >= prov->inst.memories.size()) continue;
          imports.add_memory(imp.module, imp.name, prov->inst.memories[e->index]);
          break;
        case 3:
          if (e->index >= prov->inst.globals.size()) continue;
          imports.add_global(imp.module, imp.name, prov->inst.globals[e->index]);
          break;
        case 4:
          if (e->index >= prov->inst.tags.size()) continue;
          imports.add_tag(imp.module, imp.name, prov->inst.tags[e->index]);
          break;
        default:
          break;
      }
    }
  }

  // Loads a top-level module command and registers it as the current instance.
  bool eval_module_command(const SExpr& form, std::string& err) {
    std::string id;
    std::string bytes;
    if (!extract_module(form, id, bytes, err)) return false;
    auto mod = std::make_shared<Module>();
    if (!btui::wasm::decode(bytes, *mod, err)) return false;
    if (!btui::wasm::validate(*mod, err)) return false;
    ImportObject imports;
    build_imports(*mod, imports);
    auto ri = std::make_unique<RunnerInstance>();
    ri->mod = mod;
    if (!btui::wasm::instantiate(mod, ri->inst, err, imports, config)) return false;
    RunnerInstance* ptr = ri.get();
    owned.push_back(std::move(ri));
    if (!id.empty()) named[id] = ptr;
    current = ptr;
    return true;
  }

  bool run_action(const Action& a, std::vector<Value>& results, std::string& err) {
    RunnerInstance* inst = nullptr;
    if (!a.module_id.empty()) {
      const auto it = named.find(a.module_id);
      if (it == named.end()) {
        err = "unknown module " + a.module_id;
        return false;
      }
      inst = it->second;
    } else {
      inst = current;
    }
    if (inst == nullptr) {
      err = "no current module";
      return false;
    }
    const Export* e = btui::wasm::find_export(*inst->mod, a.name);
    if (a.is_get) {
      if (e == nullptr || e->kind != 3) {
        err = "unknown global export: " + a.name;
        return false;
      }
      if (e->index >= inst->inst.globals.size()) {
        err = "global index out of range";
        return false;
      }
      results.clear();
      results.push_back(inst->inst.globals[e->index]->value);
      return true;
    }
    if (e == nullptr || e->kind != 0) {
      err = "unknown function export: " + a.name;
      return false;
    }
    return btui::wasm::invoke(inst->inst, e->index, a.args, results, err);
  }

  static bool is_nan_canonical(const Value& v) {
    if (v.type == ValType::F32) {
      return (static_cast<uint32_t>(v.bits) & 0x7FFFFFFFu) == 0x7FC00000u;
    }
    if (v.type == ValType::F64) {
      return (v.bits & 0x7FFFFFFFFFFFFFFFull) == 0x7FF8000000000000ull;
    }
    return false;
  }

  static bool is_nan_arithmetic(const Value& v) {
    if (v.type == ValType::F32) {
      return (static_cast<uint32_t>(v.bits) & 0x7FC00000u) == 0x7FC00000u;
    }
    if (v.type == ValType::F64) {
      return (v.bits & 0x7FF8000000000000ull) == 0x7FF8000000000000ull;
    }
    return false;
  }

  static std::string describe_value(const Value& v) {
    char buf[80];
    switch (v.type) {
      case ValType::I32:
        std::snprintf(buf, sizeof(buf), "i32:%d", v.as_i32());
        return buf;
      case ValType::I64:
        std::snprintf(buf, sizeof(buf), "i64:%lld", static_cast<long long>(v.as_i64()));
        return buf;
      case ValType::F32: {
        std::snprintf(buf, sizeof(buf), "f32:0x%08x",
                      static_cast<unsigned>(static_cast<uint32_t>(v.bits)));
        return buf;
      }
      case ValType::F64: {
        std::snprintf(buf, sizeof(buf), "f64:0x%016llx",
                      static_cast<unsigned long long>(v.bits));
        return buf;
      }
      case ValType::FuncRef:
        return v.is_null() ? "funcref:null" : "funcref";
      case ValType::ExternRef:
        return v.is_null() ? "externref:null" : "externref";
      default:
        return "?";
    }
  }

  bool check_results(const std::vector<Value>& results, const std::vector<Expected>& expected,
                     std::string& why) const {
    if (results.size() != expected.size()) {
      why = "result count mismatch: got " + std::to_string(results.size()) + ", expected " +
            std::to_string(expected.size());
      return false;
    }
    for (size_t i = 0; i < expected.size(); ++i) {
      const Value& got = results[i];
      const Expected& exp = expected[i];
      if (got.type != exp.value.type) {
        why = "result " + std::to_string(i) + " type mismatch: got " + describe_value(got) +
              ", expected " + describe_value(exp.value);
        return false;
      }
      bool ok = false;
      if (exp.nan == NanMode::Canonical) {
        ok = is_nan_canonical(got);
      } else if (exp.nan == NanMode::Arithmetic) {
        ok = is_nan_arithmetic(got);
      } else if (got.type == ValType::I32) {
        ok = got.as_i32() == exp.value.as_i32();
      } else if (got.type == ValType::I64) {
        ok = got.as_i64() == exp.value.as_i64();
      } else if (got.type == ValType::F32 || got.type == ValType::F64) {
        ok = got.bits == exp.value.bits;
      } else if (got.type == ValType::FuncRef || got.type == ValType::ExternRef) {
        if (exp.value.is_null()) {
          ok = got.is_null();
        } else if (got.is_null()) {
          ok = false;
        } else if (got.type == ValType::ExternRef) {
          ok = got.bits == exp.value.bits;
        } else {
          ok = true;
        }
      }
      if (!ok) {
        why = "result " + std::to_string(i) + " mismatch: got " + describe_value(got) +
              ", expected " + describe_value(exp.value);
        return false;
      }
    }
    return true;
  }

  void do_assert_return(const SExpr& form) {
    if (form.list.size() < 2) {
      fail(form.line, "assert_return needs an action");
      return;
    }
    Action a;
    std::string err;
    if (!parse_action(form.list[1], a, err)) {
      fail(form.line, "assert_return: " + err);
      return;
    }
    std::vector<Expected> expected;
    for (size_t i = 2; i < form.list.size(); ++i) {
      Expected e;
      if (!parse_const(form.list[i], e, err)) {
        fail(form.line, "assert_return: " + err);
        return;
      }
      expected.push_back(e);
    }
    std::vector<Value> results;
    if (!run_action(a, results, err)) {
      fail(form.line, "assert_return: action failed: " + err);
      return;
    }
    std::string why;
    if (!check_results(results, expected, why)) {
      fail(form.line, "assert_return: " + why);
      return;
    }
    pass();
  }

  void do_assert_nan(const SExpr& form, bool canonical) {
    if (form.list.size() != 2) {
      fail(form.line, std::string(canonical ? "assert_return_canonical_nan" : "assert_return_arithmetic_nan") + " expects one action");
      return;
    }
    Action a;
    std::string err;
    if (!parse_action(form.list[1], a, err)) {
      fail(form.line, "assert_nan: " + err);
      return;
    }
    std::vector<Value> results;
    if (!run_action(a, results, err)) {
      fail(form.line, "assert_nan: action failed: " + err);
      return;
    }
    if (results.size() != 1) {
      fail(form.line, "assert_nan: expected one result, got " + std::to_string(results.size()));
      return;
    }
    const bool ok = canonical ? is_nan_canonical(results[0]) : is_nan_arithmetic(results[0]);
    if (!ok) {
      fail(form.line, "assert_nan: result is not " + std::string(canonical ? "canonical" : "arithmetic") +
                          " NaN: " + describe_value(results[0]));
      return;
    }
    pass();
  }

  void do_assert_trap(const SExpr& form) {
    if (form.list.size() < 2) {
      fail(form.line, "assert_trap needs an action or module");
      return;
    }
    if (is_list_head(form.list[1], "module")) {
      std::string err;
      std::string id;
      std::string bytes;
      if (!extract_module(form.list[1], id, bytes, err)) {
        fail(form.line, "assert_trap: " + err);
        return;
      }
      auto mod = std::make_shared<Module>();
      if (!btui::wasm::decode(bytes, *mod, err) || !btui::wasm::validate(*mod, err)) {
        fail(form.line, "assert_trap: module did not validate: " + err);
        return;
      }
      ImportObject imports;
      build_imports(*mod, imports);
      Instance inst;
      if (btui::wasm::instantiate(mod, inst, err, imports, config)) {
        fail(form.line, "assert_trap: module instantiated without trapping");
        return;
      }
      pass();
      return;
    }
    Action a;
    std::string err;
    if (!parse_action(form.list[1], a, err)) {
      fail(form.line, "assert_trap: " + err);
      return;
    }
    std::vector<Value> results;
    if (run_action(a, results, err)) {
      fail(form.line, "assert_trap: action did not trap");
      return;
    }
    if (err.empty()) {
      fail(form.line, "assert_trap: action failed without an error message");
      return;
    }
    pass();
  }

  void do_assert_exhaustion(const SExpr& form) {
    if (form.list.size() < 2) {
      fail(form.line, "assert_exhaustion needs an action");
      return;
    }
    Action a;
    std::string err;
    if (!parse_action(form.list[1], a, err)) {
      fail(form.line, "assert_exhaustion: " + err);
      return;
    }
    std::vector<Value> results;
    if (run_action(a, results, err)) {
      fail(form.line, "assert_exhaustion: action did not exhaust resources");
      return;
    }
    pass();
  }

  void do_module_assert(const SExpr& form, const std::string& kind) {
    if (form.list.size() < 2) {
      fail(form.line, kind + " needs a module");
      return;
    }
    std::string err;
    std::string id;
    std::string bytes;
    if (!extract_module(form.list[1], id, bytes, err)) {
      fail(form.line, kind + ": " + err);
      return;
    }
    auto mod = std::make_shared<Module>();
    if (kind == "assert_malformed") {
      if (btui::wasm::decode(bytes, *mod, err)) {
        fail(form.line, "assert_malformed: module decoded successfully");
        return;
      }
      pass();
      return;
    }
    if (!btui::wasm::decode(bytes, *mod, err)) {
      fail(form.line, kind + ": module is malformed: " + err);
      return;
    }
    if (kind == "assert_invalid") {
      if (btui::wasm::validate(*mod, err)) {
        fail(form.line, "assert_invalid: module validated successfully");
        return;
      }
      pass();
      return;
    }
    if (!btui::wasm::validate(*mod, err)) {
      fail(form.line, kind + ": module is invalid: " + err);
      return;
    }
    ImportObject imports;
    build_imports(*mod, imports);
    Instance inst;
    const bool ok = btui::wasm::instantiate(mod, inst, err, imports, config);
    if (kind == "assert_unlinkable") {
      if (ok) {
        fail(form.line, "assert_unlinkable: module instantiated successfully");
        return;
      }
      if (err.find("import") == std::string::npos) {
        fail(form.line, "assert_unlinkable: instantiation failed for another reason: " + err);
        return;
      }
      pass();
      return;
    }
    // assert_uninstantiable
    if (ok) {
      fail(form.line, "assert_uninstantiable: module instantiated successfully");
      return;
    }
    if (err.find("import") != std::string::npos) {
      fail(form.line, "assert_uninstantiable: module failed to link instead: " + err);
      return;
    }
    pass();
  }

  void run(const std::vector<SExpr>& forms) {
    for (const SExpr& form : forms) {
      if (form.kind != SExpr::Kind::List || form.list.empty() ||
          form.list[0].kind != SExpr::Kind::Atom) {
        fail(form.line, "malformed top-level command");
        continue;
      }
      const std::string& cmd = form.list[0].text;
      if (cmd == "module") {
        std::string err;
        if (!eval_module_command(form, err)) {
          fail(form.line, "module failed: " + err);
        } else {
          pass();
        }
      } else if (cmd == "register") {
        if (form.list.size() < 2 || form.list[1].kind != SExpr::Kind::Str) {
          fail(form.line, "register expects a module name string");
          continue;
        }
        RunnerInstance* inst = current;
        if (form.list.size() >= 3 && form.list[2].kind == SExpr::Kind::Atom) {
          const auto it = named.find(form.list[2].text);
          if (it == named.end()) {
            fail(form.line, "register: unknown module " + form.list[2].text);
            continue;
          }
          inst = it->second;
        }
        if (inst == nullptr) {
          fail(form.line, "register: no current module");
          continue;
        }
        registered[form.list[1].text] = inst;
        pass();
      } else if (cmd == "invoke" || cmd == "get") {
        Action a;
        std::string err;
        if (!parse_action(form, a, err)) {
          fail(form.line, err);
          continue;
        }
        std::vector<Value> results;
        if (!run_action(a, results, err)) {
          fail(form.line, cmd + " failed: " + err);
        } else {
          pass();
        }
      } else if (cmd == "assert_return") {
        do_assert_return(form);
      } else if (cmd == "assert_return_canonical_nan") {
        do_assert_nan(form, true);
      } else if (cmd == "assert_return_arithmetic_nan") {
        do_assert_nan(form, false);
      } else if (cmd == "assert_trap") {
        do_assert_trap(form);
      } else if (cmd == "assert_exhaustion") {
        do_assert_exhaustion(form);
      } else if (cmd == "assert_malformed" || cmd == "assert_invalid" ||
                 cmd == "assert_unlinkable" || cmd == "assert_uninstantiable") {
        do_module_assert(form, cmd);
      } else {
        fail(form.line, "unsupported command: " + cmd);
      }
    }
  }
};

}  // namespace

int main(int argc, char** argv) {
  if (argc != 2) {
    std::fprintf(stderr, "usage: %s <file.wast>\n", argc > 0 ? argv[0] : "wasm_spec");
    return 2;
  }
  std::ifstream in(argv[1], std::ios::binary);
  if (!in) {
    std::fprintf(stderr, "%s: cannot open %s\n", argv[0], argv[1]);
    return 2;
  }
  std::string src((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::vector<SExpr> forms;
  std::string err;
  if (!parse_all(src, forms, err)) {
    std::fprintf(stderr, "%s: parse error: %s\n", argv[1], err.c_str());
    return 1;
  }
  Runner runner;
  runner.file = argv[1];
  runner.run(forms);
  std::printf("%s: %d passed, %d failed\n", argv[1], runner.passed, runner.failed);
  return runner.failed == 0 ? 0 : 1;
}
