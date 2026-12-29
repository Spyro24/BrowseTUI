// Core JavaScript runtime: values, objects, conversions, calls, and AST evaluation.
#include "js/internal.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string_view>
#include <unordered_set>

namespace btui::js {
namespace {

template <typename T>
void erased_expired(std::vector<std::weak_ptr<T>>& v) {
  v.erase(std::remove_if(v.begin(), v.end(),
                         [](const std::weak_ptr<T>& w) { return w.expired(); }),
          v.end());
}

Value clean(const Value& v) { return v.is_empty() ? Value::undefined() : v; }

bool is_canonical_index(const std::u16string& s, uint32_t& out) {
  if (s.empty() || s.size() > 10) return false;
  if (s.size() > 1 && s[0] == u'0') return false;
  uint64_t v = 0;
  for (char16_t c : s) {
    if (c < u'0' || c > u'9') return false;
    v = v * 10u + static_cast<uint64_t>(c - u'0');
    if (v >= 0xFFFFFFFFull) return false;
  }
  out = static_cast<uint32_t>(v);
  return true;
}

[[maybe_unused]] bool is_array_index_key(const PropertyKey& k, uint32_t& idx) {
  return !k.is_symbol() && is_canonical_index(k.name, idx);
}

[[maybe_unused]] std::u16string prop_key_string(const PropertyKey& k) { return k.is_symbol() ? u"Symbol()" : k.name; }

double to_int32_num(double d) {
  if (!std::isfinite(d) || d == 0.0) return 0.0;
  const double t = std::trunc(d);
  const double m = std::fmod(t, 4294967296.0);
  return m < 0 ? m + 4294967296.0 : m;
}

[[maybe_unused]] double to_uint32_num(double d) {
  return to_int32_num(d);
}

[[maybe_unused]] uint32_t to_uint32(double d) {
  const double m = to_int32_num(d);
  return static_cast<uint32_t>(m);
}

[[maybe_unused]] int32_t to_int32(double d) {
  const double m = to_int32_num(d);
  if (m >= 2147483648.0) return static_cast<int32_t>(m - 4294967296.0);
  return static_cast<int32_t>(m);
}

std::u16string trim_js_ws(const std::u16string& s) {
  auto ws = [](char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == u'\v' || c == u'\f' ||
           c == 0x00A0 || c == 0xFEFF || c == 0x2028 || c == 0x2029;
  };
  size_t a = 0, b = s.size();
  while (a < b && ws(s[a])) ++a;
  while (b > a && ws(s[b - 1])) --b;
  return s.substr(a, b - a);
}

std::string ascii_of(const std::u16string& s) {
  std::string r;
  r.reserve(s.size());
  for (char16_t c : s) {
    if (c > 0x7F) return std::string();
    r.push_back(static_cast<char>(c));
  }
  return r;
}

bool is_expr_kind(ast::NodeKind k) {
  switch (k) {
    case ast::NodeKind::Number:
    case ast::NodeKind::String:
    case ast::NodeKind::Boolean:
    case ast::NodeKind::Null:
    case ast::NodeKind::Identifier:
    case ast::NodeKind::This:
    case ast::NodeKind::Super:
    case ast::NodeKind::NewTarget:
    case ast::NodeKind::ArrayLit:
    case ast::NodeKind::ObjectLit:
    case ast::NodeKind::FunctionExpr:
    case ast::NodeKind::Arrow:
    case ast::NodeKind::Unary:
    case ast::NodeKind::Update:
    case ast::NodeKind::Binary:
    case ast::NodeKind::Logical:
    case ast::NodeKind::Assign:
    case ast::NodeKind::Conditional:
    case ast::NodeKind::Sequence:
    case ast::NodeKind::Member:
    case ast::NodeKind::Call:
    case ast::NodeKind::New:
    case ast::NodeKind::Template:
    case ast::NodeKind::TaggedTemplate:
    case ast::NodeKind::RegExpLit:
    case ast::NodeKind::ClassExpr:
    case ast::NodeKind::Yield:
    case ast::NodeKind::Await:
    case ast::NodeKind::Spread:
      return true;
    default:
      return false;
  }
}

void collect_pattern_names(const ast::Node& pat, std::vector<std::u16string>& out) {
  switch (pat.kind) {
    case ast::NodeKind::Identifier:
      out.push_back(pat.text);
      break;
    case ast::NodeKind::AssignPattern:
      if (pat.left) collect_pattern_names(*pat.left, out);
      break;
    case ast::NodeKind::RestPattern:
      if (pat.left) collect_pattern_names(*pat.left, out);
      break;
    case ast::NodeKind::ArrayPattern:
      for (const auto& el : pat.list) {
        if (el) collect_pattern_names(*el, out);
      }
      break;
    case ast::NodeKind::ObjectPattern:
      for (const auto& p : pat.list) {
        if (p && p->right) collect_pattern_names(*p->right, out);
      }
      break;
    default:
      break;
  }
}

void collect_var_decls(const ast::Node& n, std::vector<const ast::Node*>& out) {
  switch (n.kind) {
    case ast::NodeKind::VarDecl:
      if (n.text == u"var") {
        for (const auto& d : n.list) {
          if (d && d->left) out.push_back(d->left.get());
        }
      }
      break;
    case ast::NodeKind::Block:
      for (const auto& st : n.list) collect_var_decls(*st, out);
      break;
    case ast::NodeKind::If:
      if (n.right) collect_var_decls(*n.right, out);
      if (n.third) collect_var_decls(*n.third, out);
      break;
    case ast::NodeKind::While:
    case ast::NodeKind::DoWhile:
    case ast::NodeKind::Labeled:
      if (n.right) collect_var_decls(*n.right, out);
      if (n.left && n.kind == ast::NodeKind::Labeled) collect_var_decls(*n.left, out);
      break;
    case ast::NodeKind::For:
      if (n.left) collect_var_decls(*n.left, out);
      for (const auto& st : n.list) {
        if (st) collect_var_decls(*st, out);
      }
      break;
    case ast::NodeKind::ForIn:
    case ast::NodeKind::ForOf:
      if (n.left && n.left->kind == ast::NodeKind::VarDecl) collect_var_decls(*n.left, out);
      for (const auto& st : n.list) {
        if (st) collect_var_decls(*st, out);
      }
      break;
    case ast::NodeKind::Switch:
      for (const auto& c : n.list) {
        for (const auto& st : c->list) {
          if (st) collect_var_decls(*st, out);
        }
      }
      break;
    case ast::NodeKind::Try:
      if (n.left) collect_var_decls(*n.left, out);
      if (n.right) collect_var_decls(*n.right, out);
      if (n.third) collect_var_decls(*n.third, out);
      break;
    default:
      break;
  }
}

void collect_func_decls(const ast::Node& n, std::vector<const ast::Node*>& out) {
  switch (n.kind) {
    case ast::NodeKind::FunctionDecl:
      out.push_back(&n);
      break;
    case ast::NodeKind::Block:
      for (const auto& st : n.list) collect_func_decls(*st, out);
      break;
    case ast::NodeKind::If:
      if (n.right) collect_func_decls(*n.right, out);
      if (n.third) collect_func_decls(*n.third, out);
      break;
    case ast::NodeKind::While:
    case ast::NodeKind::DoWhile:
      if (n.right) collect_func_decls(*n.right, out);
      break;
    case ast::NodeKind::Labeled:
      if (n.left) collect_func_decls(*n.left, out);
      break;
    case ast::NodeKind::For:
      for (const auto& st : n.list) {
        if (st) collect_func_decls(*st, out);
      }
      break;
    case ast::NodeKind::ForIn:
    case ast::NodeKind::ForOf:
      for (const auto& st : n.list) {
        if (st) collect_func_decls(*st, out);
      }
      break;
    case ast::NodeKind::Switch:
      for (const auto& c : n.list) {
        for (const auto& st : c->list) {
          if (st) collect_func_decls(*st, out);
        }
      }
      break;
    case ast::NodeKind::Try:
      if (n.left) collect_func_decls(*n.left, out);
      if (n.right) collect_func_decls(*n.right, out);
      if (n.third) collect_func_decls(*n.third, out);
      break;
    default:
      break;
  }
}

}  // namespace

Runtime::Impl::Impl() = default;

Runtime::Impl::~Impl() {
  for (auto& w : tracked_envs) {
    if (auto e = w.lock()) {
      e->vars.clear();
      e->parent.reset();
      e->home_object.reset();
      e->super_constructor.reset();
      e->function_object.reset();
      e->this_value = Value::undefined();
      e->new_target = Value::undefined();
    }
  }
  for (auto& w : tracked_objects) {
    if (auto o = w.lock()) {
      o->props.clear();
      o->order.clear();
      o->elements.clear();
      o->prototype.reset();
      o->func.reset();
      o->native = nullptr;
      o->bound_target.reset();
      o->bound_this = Value::undefined();
      o->bound_args.clear();
      o->primitive = Value::undefined();
      o->map_entries.clear();
      o->regex_pattern.clear();
      o->regex_flags.clear();
      o->regex_group_names.clear();
      o->iter_target.reset();
      o->iter_items.clear();
      o->reactions.clear();
      o->promise_value = Value::undefined();
    }
  }
  tracked_envs.clear();
  tracked_objects.clear();
}

void Runtime::Impl::setup() {
  stats = Stats{};
  depth = 0;
  last_regex_steps = 0;
  symbol_registry.clear();

  object_proto = new_object(ObjectKind::Ordinary, nullptr);
  function_proto = new_object(ObjectKind::Function, object_proto);
  function_proto->callable = true;
  function_proto->native = [](Runtime::Impl&, const Value&, const std::vector<Value>&, bool) {
    return Value::undefined();
  };

  array_proto = new_object(ObjectKind::Ordinary, object_proto);
  string_proto = new_object(ObjectKind::Ordinary, object_proto);
  number_proto = new_object(ObjectKind::Ordinary, object_proto);
  boolean_proto = new_object(ObjectKind::Ordinary, object_proto);
  symbol_proto = new_object(ObjectKind::Ordinary, object_proto);
  error_proto = new_object(ObjectKind::Ordinary, object_proto);
  type_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  range_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  reference_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  syntax_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  uri_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  eval_error_proto = new_object(ObjectKind::Ordinary, error_proto);
  map_proto = new_object(ObjectKind::Ordinary, object_proto);
  set_proto = new_object(ObjectKind::Ordinary, object_proto);
  weakmap_proto = new_object(ObjectKind::Ordinary, object_proto);
  weakset_proto = new_object(ObjectKind::Ordinary, object_proto);
  regexp_proto = new_object(ObjectKind::Ordinary, object_proto);
  promise_proto = new_object(ObjectKind::Ordinary, object_proto);
  iterator_proto = new_object(ObjectKind::Ordinary, object_proto);
  array_iter_proto = new_object(ObjectKind::Ordinary, iterator_proto);
  string_iter_proto = new_object(ObjectKind::Ordinary, iterator_proto);
  map_iter_proto = new_object(ObjectKind::Ordinary, iterator_proto);
  set_iter_proto = new_object(ObjectKind::Ordinary, iterator_proto);
  console_obj = new_object(ObjectKind::Ordinary, object_proto);
  math_obj = new_object(ObjectKind::Ordinary, object_proto);
  json_obj = new_object(ObjectKind::Ordinary, object_proto);
  reflect_obj = new_object(ObjectKind::Ordinary, object_proto);
  date_proto = new_object(ObjectKind::Ordinary, object_proto);
  arraybuffer_proto = new_object(ObjectKind::Ordinary, object_proto);
  typedarray_proto = new_object(ObjectKind::Ordinary, object_proto);
  dataview_proto = new_object(ObjectKind::Ordinary, object_proto);

  global = new_object(ObjectKind::Ordinary, object_proto);
  global_env = std::make_shared<Environment>();
  global_env->function_scope = true;
  global_env->strict = false;
  global_env->has_this = true;
  global_env->this_value = Value::object(global);

  install_builtins(*this);
}

void Runtime::Impl::tick(uint64_t n) {
  stats.steps += n;
  if (config.step_limit != 0 && stats.steps > config.step_limit) {
    abort_sandbox("step limit exceeded");
  }
  if ((stats.steps & 255u) == 0) check_deadline();
}

void Runtime::Impl::check_deadline() {
  if (config.time_limit_ms == 0 || deadline_ms == 0) return;
  const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                       std::chrono::steady_clock::now().time_since_epoch())
                       .count();
  if (now > static_cast<std::int64_t>(deadline_ms)) {
    abort_sandbox("execution time limit exceeded");
  }
}

void Runtime::Impl::account_alloc(uint64_t bytes) {
  stats.heap_bytes += bytes;
  if (config.max_heap_bytes != 0 && stats.heap_bytes > config.max_heap_bytes) {
    abort_sandbox("heap limit exceeded");
  }
}

[[noreturn]] void Runtime::Impl::throw_value(Value v) { throw ThrowException{std::move(v)}; }

Value Runtime::Impl::make_error(const char* type, const std::string& msg) {
  std::shared_ptr<Object> proto = error_proto;
  const std::string_view t(type);
  if (t == "TypeError") proto = type_error_proto;
  else if (t == "RangeError") proto = range_error_proto;
  else if (t == "ReferenceError") proto = reference_error_proto;
  else if (t == "SyntaxError") proto = syntax_error_proto;
  else if (t == "URIError") proto = uri_error_proto;
  else if (t == "EvalError") proto = eval_error_proto;
  auto obj = new_object(ObjectKind::Error, proto);
  define_data(obj, PropertyKey(u"name"), Value::string_utf8(type), true, false, true);
  define_data(obj, PropertyKey(u"message"), Value::string_utf8(msg), true, false, true);
  return Value::object(obj);
}

[[noreturn]] void Runtime::Impl::throw_error(const char* type, const std::string& msg) {
  throw ThrowException{make_error(type, msg)};
}

[[noreturn]] void Runtime::Impl::abort_sandbox(const std::string& msg) {
  throw SandboxAbort{msg};
}

std::shared_ptr<Object> Runtime::Impl::new_object(ObjectKind kind, std::shared_ptr<Object> proto) {
  auto o = std::make_shared<Object>();
  tracked_objects.push_back(o);
  if (tracked_objects.size() >= tracked_prune_at) {
    erased_expired(tracked_objects);
    erased_expired(tracked_envs);
    tracked_prune_at = std::max<size_t>(4096, tracked_objects.size() * 2 + 1024);
  }
  o->kind = kind;
  o->prototype = std::move(proto);
  stats.objects_allocated++;
  account_alloc(64);
  return o;
}

Value Runtime::Impl::make_string(std::u16string s) {
  if (config.max_string_length != 0 && s.size() > config.max_string_length) {
    abort_sandbox("maximum string length exceeded");
  }
  account_alloc(static_cast<uint64_t>(s.size()) * 2u + 32u);
  return Value::string(std::move(s));
}

Value Runtime::Impl::make_string_utf8(std::string_view s) {
  return make_string(utf8_to_u16(s));
}

std::shared_ptr<Object> Runtime::Impl::new_array(std::vector<Value> elems) {
  auto o = new_object(ObjectKind::Array, array_proto);
  account_alloc(static_cast<uint64_t>(elems.size()) * sizeof(Value));
  o->elements = std::move(elems);
  return o;
}

std::shared_ptr<Object> Runtime::Impl::new_native(const std::string& name, uint32_t arity,
                                                  NativeFn fn, bool constructor) {
  auto o = new_object(ObjectKind::NativeFunction, function_proto);
  o->callable = true;
  o->is_constructor = constructor;
  o->native = std::move(fn);
  define_data(o, PropertyKey(u"length"), Value::number(static_cast<double>(arity)), false, false, true);
  define_data(o, PropertyKey(u"name"), make_string_utf8(name), false, false, true);
  return o;
}

std::shared_ptr<Object> Runtime::Impl::new_function(std::shared_ptr<FunctionData> data,
                                                    const std::u16string& name, uint32_t length,
                                                    bool constructor) {
  auto o = new_object(ObjectKind::Function, function_proto);
  o->callable = true;
  o->is_constructor = constructor;
  o->func = std::move(data);
  define_data(o, PropertyKey(u"length"), Value::number(static_cast<double>(length)), false, false, true);
  define_data(o, PropertyKey(u"name"), make_string(name), false, false, true);
  if (constructor) {
    auto proto = new_object(ObjectKind::Ordinary, object_proto);
    define_data(proto, PropertyKey(u"constructor"), Value::object(o), true, false, true);
    define_data(o, PropertyKey(u"prototype"), Value::object(proto), true, false, false);
  }
  return o;
}

std::shared_ptr<SymbolData> Runtime::Impl::make_symbol(const std::u16string& description, bool has_desc) {
  auto s = std::make_shared<SymbolData>();
  s->description = description;
  s->has_description = has_desc;
  account_alloc(32 + static_cast<uint64_t>(description.size()) * 2u);
  return s;
}

bool Runtime::Impl::to_boolean(const Value& v) {
  switch (v.type()) {
    case ValueType::Undefined:
    case ValueType::Null:
    case ValueType::Empty:
      return false;
    case ValueType::Boolean:
      return v.boolean();
    case ValueType::Number:
      return v.number() != 0.0 && !std::isnan(v.number());
    case ValueType::String:
      return !v.str().empty();
    case ValueType::Symbol:
    case ValueType::Object:
      return true;
  }
  return false;
}

double Runtime::Impl::string_to_number(const std::u16string& raw) {
  const std::u16string s = trim_js_ws(raw);
  if (s.empty()) return 0.0;
  if (s == u"Infinity" || s == u"+Infinity") return std::numeric_limits<double>::infinity();
  if (s == u"-Infinity") return -std::numeric_limits<double>::infinity();
  if (s.size() > 2 && s[0] == u'0' && (s[1] == u'x' || s[1] == u'X' || s[1] == u'b' || s[1] == u'B' ||
                                        s[1] == u'o' || s[1] == u'O')) {
    int base = 10;
    if (s[1] == u'x' || s[1] == u'X') base = 16;
    else if (s[1] == u'b' || s[1] == u'B') base = 2;
    else base = 8;
    double val = 0.0;
    for (size_t i = 2; i < s.size(); ++i) {
      const char16_t c = s[i];
      int d = -1;
      if (c >= u'0' && c <= u'9') d = static_cast<int>(c - u'0');
      else if (c >= u'a' && c <= u'f') d = static_cast<int>(c - u'a' + 10);
      else if (c >= u'A' && c <= u'F') d = static_cast<int>(c - u'A' + 10);
      if (d < 0 || d >= base) return std::numeric_limits<double>::quiet_NaN();
      val = val * static_cast<double>(base) + static_cast<double>(d);
    }
    return val;
  }
  const std::string a = ascii_of(s);
  if (a.empty()) return std::numeric_limits<double>::quiet_NaN();
  // Reject C strtod extensions that JS doesn't accept (hex floats, inf/nan words).
  for (char c : a) {
    if (!((c >= '0' && c <= '9') || c == '.' || c == '+' || c == '-' || c == 'e' || c == 'E')) {
      return std::numeric_limits<double>::quiet_NaN();
    }
  }
  char* end = nullptr;
  const double v = std::strtod(a.c_str(), &end);
  if (end != a.c_str() + a.size() || end == a.c_str()) return std::numeric_limits<double>::quiet_NaN();
  return v;
}

std::u16string Runtime::Impl::number_to_string(double d) {
  if (std::isnan(d)) return u"NaN";
  if (std::isinf(d)) return d < 0 ? u"-Infinity" : u"Infinity";
  if (d == 0.0) return u"0";
  const bool neg = d < 0;
  const double a = neg ? -d : d;
  char buf[64];
  auto res = std::to_chars(buf, buf + sizeof(buf), a, std::chars_format::scientific);
  std::string s(buf, res.ptr);
  const size_t epos = s.find('e');
  std::string mant = s.substr(0, epos);
  int exp = 0;
  if (epos != std::string::npos) exp = std::atoi(s.c_str() + epos + 1);
  std::string digits;
  for (char c : mant) {
    if (c != '.') digits.push_back(c);
  }
  while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
  const int k = static_cast<int>(digits.size());
  const int n = exp + 1;
  std::string out;
  if (k <= n && n <= 21) {
    out = digits + std::string(static_cast<size_t>(n - k), '0');
  } else if (0 < n && n <= 21) {
    out = digits.substr(0, static_cast<size_t>(n)) + "." + digits.substr(static_cast<size_t>(n));
  } else if (-6 < n && n <= 0) {
    out = "0." + std::string(static_cast<size_t>(-n), '0') + digits;
  } else {
    if (k == 1) {
      out = digits;
    } else {
      out = digits.substr(0, 1) + "." + digits.substr(1);
    }
    out += "e";
    out += (n - 1 >= 0) ? "+" : "-";
    out += std::to_string(std::abs(n - 1));
  }
  if (neg) out.insert(out.begin(), '-');
  return utf8_to_u16(out);
}

std::u16string Runtime::Impl::number_to_string_radix(double d, int radix) {
  if (radix < 2 || radix > 36) throw_error("RangeError", "toString() radix argument must be between 2 and 36");
  if (std::isnan(d)) return u"NaN";
  if (std::isinf(d)) return d < 0 ? u"-Infinity" : u"Infinity";
  if (d == 0.0) return u"0";
  static const char* kDigits = "0123456789abcdefghijklmnopqrstuvwxyz";
  bool neg = d < 0;
  double a = neg ? -d : d;
  const double ip = std::floor(a);
  double fp = a - ip;
  std::string out;
  if (ip < 9007199254740992.0) {
    uint64_t iv = static_cast<uint64_t>(ip);
    if (iv == 0) out = "0";
    while (iv > 0) {
      out.push_back(kDigits[iv % static_cast<uint64_t>(radix)]);
      iv /= static_cast<uint64_t>(radix);
    }
    std::reverse(out.begin(), out.end());
  } else {
    out = number_to_string(a).substr(0) == u"" ? "0" : u16_to_utf8(number_to_string(a));
  }
  if (fp > 0) {
    out.push_back('.');
    int guard = 0;
    while (fp > 0 && guard < 52) {
      fp *= radix;
      int digit = static_cast<int>(std::floor(fp));
      if (digit >= radix) digit = radix - 1;
      out.push_back(kDigits[digit]);
      fp -= digit;
      if (fp < 1e-15) break;
      ++guard;
    }
    while (!out.empty() && out.back() == '0') out.pop_back();
    if (!out.empty() && out.back() == '.') out.pop_back();
  }
  if (neg) out.insert(out.begin(), '-');
  return utf8_to_u16(out);
}

Value Runtime::Impl::eval_call(ast::Node& node, std::shared_ptr<Environment> env) {
  Value callee;
  Value this_arg = Value::undefined();

  if (node.left && node.left->kind == ast::NodeKind::Super) {
    std::shared_ptr<Object> super_ctor;
    std::shared_ptr<Environment> target;
    for (auto e = env; e; e = e->parent) {
      if (e->super_constructor) { super_ctor = e->super_constructor; target = e; break; }
    }
    if (!super_ctor) throw_error("TypeError", "super() is not valid here");
    std::shared_ptr<Environment> fenv;
    for (auto e = env; e; e = e->parent) {
      if (e->has_this && e->function_object) { fenv = e; break; }
    }
    if (!fenv) throw_error("ReferenceError", "super() requires a derived constructor");
    if (!fenv->this_value.is_empty()) throw_error("ReferenceError", "Super constructor may only be called once");
    Value nt = fenv->new_target.is_undefined() ? Value::object(fenv->function_object) : fenv->new_target;
    std::vector<Value> args;
    for (auto& a : node.list) {
      if (a && a->kind == ast::NodeKind::Spread) {
        auto items = collect_iterable(clean(eval_expression(*a->left, env)));
        args.insert(args.end(), items.begin(), items.end());
      } else {
        args.push_back(clean(eval_expression(*a, env)));
      }
    }
    Value obj = call_object(super_ctor, Value::undefined(), args, true, nt, nullptr);
    if (!obj.is_object()) throw_error("TypeError", "Super constructor did not return an object");
    set_this_in_env(fenv, obj);
    init_instance_fields(fenv->function_object, obj.obj(), fenv);
    return obj;
  }

  if (node.left && node.left->kind == ast::NodeKind::Member) {
    ast::Node& m = *node.left;
    if (m.left && m.left->kind == ast::NodeKind::Super) {
      std::shared_ptr<Object> home;
      for (auto e = env; e; e = e->parent) {
        if (e->home_object) { home = e->home_object; break; }
      }
      if (!home) throw_error("TypeError", "super property access is not valid here");
      PropertyKey key;
      if (m.computed) key = to_property_key(clean(eval_expression(*m.right, env)));
      else key = PropertyKey(m.text);
      auto proto = home->prototype;
      Value receiver = current_this(env);
      if (m.flag2 && receiver.is_nullish()) return Value::empty();
      callee = get_property(Value::object(proto ? proto : object_proto), key);
      // Spec super lookup starts at home prototype but getters use current this.
      if (proto) {
        for (auto cur = proto; cur; cur = cur->prototype) {
          Property prop;
          if (get_own_property(cur, key, prop)) {
            if (prop.accessor) {
              if (!prop.getter.is_nullish()) callee = call(prop.getter, receiver, {});
              else callee = Value::undefined();
            }
            break;
          }
        }
      }
      this_arg = receiver;
    } else {
      Value base = eval_expression(*m.left, env);
      if (base.is_empty()) return Value::empty();
      if (m.flag2 && base.is_nullish()) return Value::empty();
      const bool nullish = base.is_nullish();
      Value key_val;
      PropertyKey key;
      if (m.computed) {
        key_val = clean(eval_expression(*m.right, env));
        key = to_property_key(key_val);
      } else {
        key = PropertyKey(m.text);
      }
      if (nullish) {
        throw_error("TypeError", std::string("Cannot read properties of ") +
                                      (base.is_undefined() ? "undefined" : "null"));
      }
      callee = get_property(base, key);
      this_arg = base;
    }
  } else {
    callee = eval_expression(*node.left, env);
  }
  if (callee.is_empty()) return Value::empty();
  if (node.flag2 && callee.is_nullish()) return Value::empty();

  // Direct eval executes in the caller's lexical environment.
  if (node.left && node.left->kind == ast::NodeKind::Identifier && node.left->text == u"eval" &&
      callee.is_object() && callee.obj() == eval_fn) {
    if (!config.allow_eval) {
      throw_error("EvalError", "eval is disabled by the sandbox");
    }
    if (node.list.empty()) return Value::undefined();
    Value src_val = clean(eval_expression(*node.list[0], env));
    if (!src_val.is_string()) return src_val;
    std::shared_ptr<ast::Program> prog;
    std::string perr;
    if (!ast::parse_program(src_val.str(), u"eval", prog, perr)) {
      throw_error("SyntaxError", perr);
    }
    auto saved = active_program;
    active_program = prog;
    const bool strict_eval = prog->strict || env->strict;
    auto eval_env = make_block_env(env);
    eval_env->strict = strict_eval;
    hoist_block_lexical(*prog->body, eval_env);
    hoist_declarations(*prog->body, strict_eval ? eval_env : var_env(env), false);
    Value res = Value::undefined();
    try {
      Completion ec = eval_block_statements(*prog->body, eval_env);
      res = ec.value.is_empty() ? Value::undefined() : clean(ec.value);
    } catch (...) {
      active_program = saved;
      throw;
    }
    active_program = saved;
    return res;
  }

  std::vector<Value> args;
  args.reserve(node.list.size());
  for (auto& a : node.list) {
    if (a && a->kind == ast::NodeKind::Spread) {
      auto items = collect_iterable(clean(eval_expression(*a->left, env)));
      args.insert(args.end(), items.begin(), items.end());
    } else {
      args.push_back(clean(eval_expression(*a, env)));
    }
  }
  tick();
  return call(callee, this_arg, args);
}

void Runtime::Impl::set_this_in_env(const std::shared_ptr<Environment>& env, const Value& v) {
  for (auto e = env; e; e = e->parent) {
    if (e->has_this) {
      e->this_value = v;
      return;
    }
  }
}

Value Runtime::Impl::current_this(const std::shared_ptr<Environment>& env) {
  for (auto e = env; e; e = e->parent) {
    if (e->has_this) {
      if (e->this_value.is_empty()) {
        throw_error("ReferenceError", "Must call super constructor in derived class before accessing 'this'");
      }
      return e->this_value;
    }
  }
  return Value::undefined();
}

bool Runtime::Impl::current_strict(const std::shared_ptr<Environment>& env) const {
  for (auto e = env; e; e = e->parent) {
    if (e->strict) return true;
    if (e->function_scope) break;
  }
  return false;
}

double Runtime::Impl::to_number(const Value& v) {
  switch (v.type()) {
    case ValueType::Undefined:
    case ValueType::Empty:
      return std::numeric_limits<double>::quiet_NaN();
    case ValueType::Null:
      return 0.0;
    case ValueType::Boolean:
      return v.boolean() ? 1.0 : 0.0;
    case ValueType::Number:
      return v.number();
    case ValueType::String:
      return string_to_number(v.str());
    case ValueType::Symbol:
      throw_error("TypeError", "Cannot convert a Symbol value to a number");
    case ValueType::Object: {
      const Value p = to_primitive(v, 1);
      if (p.is_object()) throw_error("TypeError", "Cannot convert object to primitive value");
      return to_number(p);
    }
  }
  return std::numeric_limits<double>::quiet_NaN();
}

Value Runtime::Impl::to_primitive(const Value& v, int hint) {
  if (!v.is_object()) return v;
  auto o = v.obj();
  PropertyKey sym_key = PropertyKey::from_symbol(sym_to_primitive);
  if (sym_to_primitive) {
    Property method;
    bool found = false;
    for (auto cur = o; cur && !found; cur = cur->prototype) found = get_own_property(cur, sym_key, method);
    if (found) {
      Value fn = method.accessor ? method.getter : method.value;
      if (!fn.is_nullish()) {
        if (!is_callable(fn)) throw_error("TypeError", "Symbol.toPrimitive is not a function");
        Value r = call(fn, v, {Value::string(hint == 1 ? u"number" : hint == 2 ? u"string" : u"default")});
        if (r.is_object() || r.is_symbol() || r.is_empty()) {
          throw_error("TypeError", "Cannot convert object to primitive value");
        }
        return r;
      }
    }
  }
  const char* order_num[2] = {"valueOf", "toString"};
  const char* order_str[2] = {"toString", "valueOf"};
  const char* const* order = hint == 2 ? order_str : order_num;
  for (int i = 0; i < 2; ++i) {
    Value fn = get_property(v, PropertyKey(utf8_to_u16(order[i])));
    if (is_callable(fn)) {
      Value r = call(fn, v, {});
      if (!r.is_object() && !r.is_symbol() && !r.is_empty()) return r;
    }
  }
  throw_error("TypeError", "Cannot convert object to primitive value");
}

std::u16string Runtime::Impl::to_string(const Value& v) {
  switch (v.type()) {
    case ValueType::Undefined:
    case ValueType::Empty:
      return u"undefined";
    case ValueType::Null:
      return u"null";
    case ValueType::Boolean:
      return v.boolean() ? u"true" : u"false";
    case ValueType::Number:
      return number_to_string(v.number());
    case ValueType::String:
      return v.str();
    case ValueType::Symbol:
      throw_error("TypeError", "Cannot convert a Symbol value to a string");
    case ValueType::Object: {
      const Value p = to_primitive(v, 2);
      if (p.is_symbol()) throw_error("TypeError", "Cannot convert a Symbol value to a string");
      return to_string(p);
    }
  }
  return u"";
}

std::shared_ptr<Object> Runtime::Impl::to_object(const Value& v) {
  switch (v.type()) {
    case ValueType::Undefined:
    case ValueType::Null:
    case ValueType::Empty:
      throw_error("TypeError", "Cannot convert undefined or null to object");
    case ValueType::Object:
      return v.obj();
    case ValueType::Boolean: {
      auto o = new_object(ObjectKind::Ordinary, boolean_proto);
      o->primitive = v;
      return o;
    }
    case ValueType::Number: {
      auto o = new_object(ObjectKind::Ordinary, number_proto);
      o->primitive = v;
      return o;
    }
    case ValueType::String: {
      auto o = new_object(ObjectKind::Ordinary, string_proto);
      o->primitive = v;
      return o;
    }
    case ValueType::Symbol: {
      auto o = new_object(ObjectKind::Ordinary, symbol_proto);
      o->primitive = v;
      return o;
    }
  }
  return nullptr;
}

PropertyKey Runtime::Impl::to_property_key(const Value& v) {
  const Value p = to_primitive(v, 2);
  if (p.is_symbol()) return PropertyKey::from_symbol(p.symbol());
  return PropertyKey(to_string(p));
}

bool Runtime::Impl::strict_equal(const Value& a, const Value& b) {
  if (a.type() != b.type()) return false;
  switch (a.type()) {
    case ValueType::Undefined:
    case ValueType::Null:
    case ValueType::Empty:
      return true;
    case ValueType::Boolean:
      return a.boolean() == b.boolean();
    case ValueType::Number:
      if (std::isnan(a.number()) || std::isnan(b.number())) return false;
      return a.number() == b.number();
    case ValueType::String:
      return a.str() == b.str();
    case ValueType::Symbol:
      return a.symbol() == b.symbol();
    case ValueType::Object:
      return a.obj() == b.obj();
  }
  return false;
}

bool Runtime::Impl::same_value(const Value& a, const Value& b) {
  if (a.type() != b.type()) return false;
  if (a.is_number()) {
    if (std::isnan(a.number()) && std::isnan(b.number())) return true;
    if (a.number() == 0.0 && b.number() == 0.0) return std::signbit(a.number()) == std::signbit(b.number());
    return a.number() == b.number();
  }
  return strict_equal(a, b);
}

bool Runtime::Impl::same_value_zero(const Value& a, const Value& b) {
  if (a.type() != b.type()) return false;
  if (a.is_number()) {
    if (std::isnan(a.number()) || std::isnan(b.number())) return false;
    return a.number() == b.number();
  }
  return strict_equal(a, b);
}

bool Runtime::Impl::abstract_equal(const Value& a_in, const Value& b_in) {
  const Value a = clean(a_in);
  const Value b = clean(b_in);
  if (a.type() == b.type()) return strict_equal(a, b);
  if (a.is_nullish() && b.is_nullish()) return true;
  if (a.is_number() && b.is_string()) return a.number() == string_to_number(b.str()) ||
                                                   (false);
  if (a.is_string() && b.is_number()) return string_to_number(a.str()) == b.number();
  if (a.is_boolean()) return abstract_equal(Value::number(a.boolean() ? 1.0 : 0.0), b);
  if (b.is_boolean()) return abstract_equal(a, Value::number(b.boolean() ? 1.0 : 0.0));
  if ((a.is_string() || a.is_number() || a.is_symbol()) && b.is_object()) {
    return abstract_equal(a, to_primitive(b, 0));
  }
  if (a.is_object() && (b.is_string() || b.is_number() || b.is_symbol())) {
    return abstract_equal(to_primitive(a, 0), b);
  }
  return false;
}

bool Runtime::Impl::get_own_property(const std::shared_ptr<Object>& o, const PropertyKey& key,
                                    Property& out) {
  if (!o) return false;
  auto it = o->props.find(key);
  if (it != o->props.end()) {
    out = it->second;
    if (o->frozen) {
      if (!out.accessor) out.writable = false;
      out.configurable = false;
    } else if (o->sealed) {
      out.configurable = false;
    }
    return true;
  }
  if (key.is_symbol()) return false;
  if (o->kind == ObjectKind::Array) {
    if (key.name == u"length") {
      out = Property{};
      out.value = Value::number(static_cast<double>(o->elements.size()));
      out.writable = !o->frozen;
      out.enumerable = false;
      out.configurable = false;
      return true;
    }
    uint32_t idx = 0;
    if (is_canonical_index(key.name, idx) && idx < o->elements.size() && !o->elements[idx].is_empty()) {
      out = Property{};
      out.value = o->elements[idx];
      out.writable = !o->frozen;
      out.enumerable = true;
      out.configurable = !o->sealed && !o->frozen;
      return true;
    }
  }
  if (o->primitive.is_string()) {
    const std::u16string& s = o->primitive.str();
    if (key.name == u"length") {
      out = Property{};
      out.value = Value::number(static_cast<double>(s.size()));
      out.writable = false;
      out.enumerable = false;
      out.configurable = false;
      return true;
    }
    uint32_t idx = 0;
    if (is_canonical_index(key.name, idx) && idx < s.size()) {
      out = Property{};
      std::u16string ch(1, s[idx]);
      out.value = Value::string(std::move(ch));
      out.writable = false;
      out.enumerable = true;
      out.configurable = false;
      return true;
    }
  }
  return false;
}

void Runtime::Impl::define_property(const std::shared_ptr<Object>& o, const PropertyKey& key,
                                    Property prop) {
  if (!o) return;
  if (o->kind == ObjectKind::Array && !key.is_symbol()) {
    uint32_t idx = 0;
    if (key.name == u"length") {
      if (!prop.accessor) {
        const double d = to_number(prop.value);
        if (d < 0 || std::floor(d) != d || d > 4294967295.0 || std::isnan(d)) {
          throw_error("RangeError", "Invalid array length");
        }
        const size_t n = static_cast<size_t>(d);
        if (n < o->elements.size()) o->elements.resize(n);
        else if (n > o->elements.size()) {
          account_alloc(static_cast<uint64_t>(n - o->elements.size()) * sizeof(Value));
          o->elements.resize(n, Value::empty());
        }
        return;
      }
    } else if (is_canonical_index(key.name, idx) && !prop.accessor) {
      if (o->frozen || o->sealed) {
        // Allow updating existing slots only when not frozen.
        if (o->frozen) return;
      }
      if (!o->extensible && idx >= o->elements.size()) return;
      if (idx >= o->elements.size()) {
        account_alloc(static_cast<uint64_t>(idx + 1 - o->elements.size()) * sizeof(Value));
        o->elements.resize(idx + 1, Value::empty());
      }
      o->elements[idx] = prop.value;
      return;
    }
  }
  auto it = o->props.find(key);
  if (it == o->props.end()) {
    if (!o->extensible) return;
    o->order.push_back(key);
    o->props.emplace(key, std::move(prop));
  } else {
    if (o->frozen) {
      if (!prop.accessor) it->second.writable = false;
      if (it->second.accessor) { /* keep */ }
      return;
    }
    it->second = std::move(prop);
  }
}

void Runtime::Impl::define_data(const std::shared_ptr<Object>& o, const PropertyKey& key,
                                Value value, bool writable, bool enumerable, bool configurable) {
  Property p;
  p.value = std::move(value);
  p.writable = writable;
  p.enumerable = enumerable;
  p.configurable = configurable;
  define_property(o, key, std::move(p));
}

Value Runtime::Impl::get_property(const Value& base_in, const PropertyKey& key) {
  const Value base = clean(base_in);
  if (base.is_nullish()) {
    throw_error("TypeError", std::string("Cannot read properties of ") +
                                  (base.is_undefined() ? "undefined" : "null"));
  }
  if (base.is_string() && !key.is_symbol()) {
    if (key.name == u"length") return Value::number(static_cast<double>(base.str().size()));
    uint32_t idx = 0;
    if (is_canonical_index(key.name, idx) && idx < base.str().size()) {
      return Value::string(std::u16string(1, base.str()[idx]));
    }
  }
  std::shared_ptr<Object> o;
  if (base.is_object()) o = base.obj();
  else if (base.is_string()) o = string_proto;
  else if (base.is_number()) o = number_proto;
  else if (base.is_boolean()) o = boolean_proto;
  else if (base.is_symbol()) o = symbol_proto;
  Property prop;
  for (auto cur = o; cur; cur = cur->prototype) {
    if (get_own_property(cur, key, prop)) {
      if (prop.accessor) {
        if (prop.getter.is_nullish()) return Value::undefined();
        if (!is_callable(prop.getter)) return Value::undefined();
        return clean(call(prop.getter, base, {}));
      }
      return prop.value;
    }
  }
  return Value::undefined();
}

void Runtime::Impl::set_property(const Value& base_in, const PropertyKey& key, const Value& value_in,
                                 bool strict) {
  const Value base = clean(base_in);
  const Value value = clean(value_in);
  if (base.is_nullish()) {
    throw_error("TypeError", std::string("Cannot set properties of ") +
                                  (base.is_undefined() ? "undefined" : "null"));
  }
  if (!base.is_object()) {
    if (strict) throw_error("TypeError", "Cannot create property on primitive value");
    return;
  }
  auto o = base.obj();
  Property own;
  const bool has_own = get_own_property(o, key, own);
  if (has_own && own.accessor) {
    if (!own.setter.is_nullish() && is_callable(own.setter)) call(own.setter, base, {value});
    else if (strict) throw_error("TypeError", "Cannot set property which has only a getter");
    return;
  }
  if (!has_own) {
    for (auto cur = o->prototype; cur; cur = cur->prototype) {
      Property p;
      if (get_own_property(cur, key, p)) {
        if (p.accessor) {
          if (!p.setter.is_nullish() && is_callable(p.setter)) call(p.setter, base, {value});
          else if (strict) throw_error("TypeError", "Cannot set property which has only a getter");
          return;
        }
        if (!p.writable) {
          if (strict) throw_error("TypeError", "Cannot assign to read only property");
          return;
        }
        break;
      }
    }
    if (o->frozen || o->sealed || !o->extensible) {
      if (strict) throw_error("TypeError", "Cannot add property, object is not extensible");
      return;
    }
    if (o->kind == ObjectKind::Array && !key.is_symbol()) {
      uint32_t idx = 0;
      if (key.name != u"length" && is_canonical_index(key.name, idx)) {
        Property p;
        p.value = value;
        define_property(o, key, std::move(p));
        return;
      }
    }
    Property p;
    p.value = value;
    define_property(o, key, std::move(p));
    return;
  }
  if (own.accessor) {
    if (!own.setter.is_nullish() && is_callable(own.setter)) call(own.setter, base, {value});
    else if (strict) throw_error("TypeError", "Cannot set property which has only a getter");
    return;
  }
  if (!own.writable) {
    if (strict) throw_error("TypeError", "Cannot assign to read only property '" + u16_to_utf8(key.is_symbol() ? u"Symbol()" : key.name) + "'");
    return;
  }
  // Store back according to the object's representation.
  if (o->kind == ObjectKind::Array && !key.is_symbol()) {
    if (key.name == u"length") {
      Property p;
      p.value = value;
      define_property(o, key, std::move(p));
      return;
    }
    uint32_t idx = 0;
    if (is_canonical_index(key.name, idx)) {
      if (idx < o->elements.size() && o->props.find(key) == o->props.end()) {
        o->elements[idx] = value;
        return;
      }
    }
  }
  auto it = o->props.find(key);
  if (it != o->props.end()) it->second.value = value;
  else define_data(o, key, value);
}

bool Runtime::Impl::has_property(const Value& base_in, const PropertyKey& key) {
  const Value base = clean(base_in);
  if (!base.is_object()) {
    if (base.is_nullish()) return false;
    // Primitive wrappers can have properties on their prototype / string indices.
    std::shared_ptr<Object> o;
    if (base.is_string()) o = string_proto;
    else if (base.is_number()) o = number_proto;
    else if (base.is_boolean()) o = boolean_proto;
    else if (base.is_symbol()) o = symbol_proto;
    if (base.is_string() && !key.is_symbol()) {
      if (key.name == u"length") return true;
      uint32_t idx = 0;
      if (is_canonical_index(key.name, idx) && idx < base.str().size()) return true;
    }
    Property p;
    for (auto cur = o; cur; cur = cur->prototype) {
      if (get_own_property(cur, key, p)) return true;
    }
    return false;
  }
  Property p;
  for (auto cur = base.obj(); cur; cur = cur->prototype) {
    if (get_own_property(cur, key, p)) return true;
  }
  return false;
}

bool Runtime::Impl::delete_property(const Value& base_in, const PropertyKey& key, bool strict) {
  const Value base = clean(base_in);
  if (!base.is_object()) {
    if (base.is_nullish()) throw_error("TypeError", "Cannot convert undefined or null to object");
    return true;
  }
  auto o = base.obj();
  Property p;
  if (o->kind == ObjectKind::Array && !key.is_symbol()) {
    uint32_t idx = 0;
    if (key.name == u"length") {
      if (strict) throw_error("TypeError", "Cannot delete property 'length'");
      return false;
    }
    if (is_canonical_index(key.name, idx) && idx < o->elements.size() &&
        o->props.find(key) == o->props.end()) {
      if (o->frozen || o->sealed) {
        if (strict) throw_error("TypeError", "Cannot delete property");
        return false;
      }
      o->elements[idx] = Value::empty();
      return true;
    }
  }
  if (!get_own_property(o, key, p)) return true;
  if (!p.configurable) {
    if (strict) throw_error("TypeError", "Cannot delete property");
    return false;
  }
  o->props.erase(key);
  return true;
}

std::vector<PropertyKey> Runtime::Impl::own_enumerable_keys(const std::shared_ptr<Object>& o) {
  std::vector<PropertyKey> out;
  if (!o) return out;
  if (o->kind == ObjectKind::Array) {
    for (size_t i = 0; i < o->elements.size(); ++i) {
      if (!o->elements[i].is_empty()) out.push_back(PropertyKey(number_to_string(static_cast<double>(i))));
    }
  }
  if (o->primitive.is_string()) {
    for (size_t i = 0; i < o->primitive.str().size(); ++i) {
      out.push_back(PropertyKey(number_to_string(static_cast<double>(i))));
    }
  }
  for (const auto& k : o->order) {
    auto it = o->props.find(k);
    if (it == o->props.end() || !it->second.enumerable) continue;
    out.push_back(k);
  }
  return out;
}

std::vector<PropertyKey> Runtime::Impl::own_keys(const std::shared_ptr<Object>& o) {
  std::vector<PropertyKey> out;
  if (!o) return out;
  if (o->kind == ObjectKind::Array) {
    for (size_t i = 0; i < o->elements.size(); ++i) {
      if (!o->elements[i].is_empty()) out.push_back(PropertyKey(number_to_string(static_cast<double>(i))));
    }
  }
  if (o->primitive.is_string()) {
    for (size_t i = 0; i < o->primitive.str().size(); ++i) {
      out.push_back(PropertyKey(number_to_string(static_cast<double>(i))));
    }
  }
  for (const auto& k : o->order) {
    if (o->props.find(k) != o->props.end()) out.push_back(k);
  }
  if (o->kind == ObjectKind::Array) out.push_back(PropertyKey(u"length"));
  if (o->primitive.is_string()) out.push_back(PropertyKey(u"length"));
  return out;
}

Value Runtime::Impl::get_iterator(const Value& iterable_in) {
  const Value iterable = clean(iterable_in);
  if (iterable.is_nullish()) throw_error("TypeError", "Value is not iterable");
  Value method = get_property(iterable, PropertyKey::from_symbol(sym_iterator));
  if (!is_callable(method)) throw_error("TypeError", "Value is not iterable");
  Value it = call(method, iterable, {});
  if (!it.is_object()) throw_error("TypeError", "Iterator result is not an object");
  return it;
}

bool Runtime::Impl::iterator_next(const Value& iterator, Value& value, bool& done) {
  if (!iterator.is_object()) throw_error("TypeError", "Iterator is not an object");
  Value next = get_property(iterator, PropertyKey(u"next"));
  if (!is_callable(next)) throw_error("TypeError", "Iterator next is not a function");
  Value res = call(next, iterator, {});
  if (!res.is_object()) throw_error("TypeError", "Iterator result is not an object");
  Value d = get_property(res, PropertyKey(u"done"));
  done = to_boolean(d);
  if (done) {
    value = Value::undefined();
    return false;
  }
  value = get_property(res, PropertyKey(u"value"));
  return true;
}

std::vector<Value> Runtime::Impl::collect_iterable(const Value& iterable) {
  Value it = get_iterator(iterable);
  std::vector<Value> out;
  for (;;) {
    tick();
    Value v;
    bool done = false;
    iterator_next(it, v, done);
    if (done) break;
    out.push_back(v);
    if (config.max_heap_bytes != 0 && out.size() > config.max_heap_bytes / sizeof(Value)) {
      abort_sandbox("heap limit exceeded");
    }
  }
  return out;
}

bool Runtime::Impl::is_callable(const Value& v) const {
  return v.is_object() && v.obj() && v.obj()->callable;
}

bool Runtime::Impl::is_constructor(const Value& v) const {
  if (!v.is_object() || !v.obj() || !v.obj()->callable) return false;
  if (v.obj()->is_constructor) return true;
  return false;
}

Value Runtime::Impl::call(const Value& fn, const Value& this_arg, const std::vector<Value>& args) {
  if (!is_callable(fn)) {
    throw_error("TypeError", "Value is not a function");
  }
  return call_object(fn.obj(), this_arg, args, false, Value::undefined(), nullptr);
}

Value Runtime::Impl::construct(const Value& fn, const std::vector<Value>& args) {
  if (!is_constructor(fn)) {
    throw_error("TypeError", "Value is not a constructor");
  }
  return call_object(fn.obj(), Value::undefined(), args, true, fn, nullptr);
}

Value Runtime::Impl::call_object(const std::shared_ptr<Object>& fn, const Value& this_arg,
                                const std::vector<Value>& args, bool construct_flag,
                                const Value& new_target, const std::shared_ptr<Object>& derived_home) {
  (void)derived_home;
  if (fn->bound_target) {
    std::vector<Value> all = fn->bound_args;
    all.insert(all.end(), args.begin(), args.end());
    if (construct_flag) {
      if (!is_constructor(Value::object(fn->bound_target))) throw_error("TypeError", "Bound target is not a constructor");
      Value nt = new_target.is_object() && new_target.obj() == fn ? Value::object(fn->bound_target) : new_target;
      return call_object(fn->bound_target, Value::undefined(), all, true,
                         nt.is_undefined() ? Value::object(fn->bound_target) : nt, nullptr);
    }
    return call_object(fn->bound_target, fn->bound_this.is_empty() ? this_arg : fn->bound_this, all,
                       false, Value::undefined(), nullptr);
  }
  if (config.max_call_depth != 0 && depth >= config.max_call_depth) {
    throw_error("RangeError", "Maximum call stack size exceeded");
  }
  struct DepthGuard {
    uint32_t& d;
    explicit DepthGuard(uint32_t& x) : d(x) { ++d; }
    ~DepthGuard() { --d; }
  } guard(depth);
  stats.calls++;
  tick();

  if (fn->native) {
    if (construct_flag && !fn->is_constructor) throw_error("TypeError", "Value is not a constructor");
    return fn->native(*this, construct_flag ? Value::undefined() : this_arg, args, construct_flag);
  }
  if (!fn->func) throw_error("TypeError", "Value is not a function");
  if (construct_flag && !fn->is_constructor) throw_error("TypeError", "Value is not a constructor");
  return call_function_data(fn, fn->func, this_arg, args, construct_flag, new_target);
}

Value Runtime::Impl::call_function_data(const std::shared_ptr<Object>& fn,
                                        const std::shared_ptr<FunctionData>& data,
                                        const Value& this_arg, const std::vector<Value>& args,
                                        bool construct_flag, const Value& new_target) {
  if (data->is_class_constructor && !construct_flag) {
    throw_error("TypeError", "Class constructor cannot be invoked without 'new'");
  }
  if (data->is_generator) {
    throw_error("TypeError", "Generators are not supported yet");
  }
  const bool strict = data->strict || (data->env && data->env->strict);
  auto env = std::make_shared<Environment>();
  tracked_envs.push_back(env);
  env->parent = data->env;
  env->strict = strict;
  env->home_object = data->home_object;
  env->super_constructor = data->super_constructor;
  env->function_object = fn;
  env->derived = data->derived_constructor;

  std::shared_ptr<Object> instance;
  env->function_scope = true;
  if (!data->is_arrow) {
    env->has_this = true;
    if (construct_flag) {
      const Value nt = new_target.is_object() ? new_target : Value::object(fn);
      env->new_target = nt;
      if (data->derived_constructor) {
        env->this_value = Value::empty();
      } else {
        Value proto_val = get_property(nt, PropertyKey(u"prototype"));
        std::shared_ptr<Object> proto = proto_val.is_object() ? proto_val.obj() : object_proto;
        instance = new_object(ObjectKind::Ordinary, proto);
        env->this_value = Value::object(instance);
      }
    } else {
      env->new_target = Value::undefined();
      if (strict) env->this_value = this_arg;
      else if (this_arg.is_nullish()) env->this_value = Value::object(global);
      else env->this_value = Value::object(to_object(this_arg));
    }
  }

  // Named function expression self-binding.
  if (data->node && data->node->kind == ast::NodeKind::FunctionExpr && !data->node->text.empty()) {
    Binding b;
    b.value = Value::object(fn);
    b.mutable_binding = false;
    b.initialized = true;
    env->vars[data->node->text] = b;
  }

  // arguments object.
  if (!data->is_arrow && data->node) {
    auto ao = new_object(ObjectKind::Ordinary, object_proto);
    for (size_t i = 0; i < args.size(); ++i) {
      define_data(ao, PropertyKey(number_to_string(static_cast<double>(i))), args[i], true, true, true);
    }
    define_data(ao, PropertyKey(u"length"), Value::number(static_cast<double>(args.size())), true, false, true);
    define_data(ao, PropertyKey::from_symbol(sym_iterator),
                get_property(Value::object(array_proto), PropertyKey::from_symbol(sym_iterator)), true, false, true);
    Binding ab;
    ab.value = Value::object(ao);
    ab.mutable_binding = true;
    env->vars[u"arguments"] = ab;
  }

  // Bind parameters.
  if (data->node) {
    const ast::Node& n = *data->node;
    for (size_t i = 0; i < n.params.size(); ++i) {
      Value v = i < args.size() ? args[i] : Value::undefined();
      if (v.is_undefined() && i < n.defaults.size() && n.defaults[i]) {
        v = clean(eval_expression(*n.defaults[i], env));
      }
      if (n.params[i]) bind_pattern(*n.params[i], v, env, "param", strict);
    }
    if (n.rest_param) {
      std::vector<Value> rest;
      for (size_t i = n.params.size(); i < args.size(); ++i) rest.push_back(args[i]);
      bind_pattern(*n.rest_param, Value::object(new_array(std::move(rest))), env, "param", strict);
    }
  }

  // Default class constructor (synthesized node == nullptr).
  if (!data->node) {
    if (!construct_flag) throw_error("TypeError", "Class constructor cannot be invoked without 'new'");
    if (data->derived_constructor) {
      if (!data->super_constructor) throw_error("TypeError", "Class has no super constructor");
      Value nt = env->new_target;
      Value obj = call_object(data->super_constructor, Value::undefined(), args, true, nt, nullptr);
      if (!obj.is_object()) throw_error("TypeError", "Super constructor did not return an object");
      set_this_in_env(env, obj);
      init_instance_fields(fn, obj.obj(), env);
      return obj;
    }
    init_instance_fields(fn, instance, env);
    return Value::object(instance);
  }

  if (!data->derived_constructor && construct_flag && instance) {
    init_instance_fields(fn, instance, env);
  }

  auto finish = [&](const Value& result, bool threw, Value exc) -> Value {
    if (data->is_async) {
      auto p = new_object(ObjectKind::Promise, promise_proto);
      if (threw) {
        p->promise_state = 2;
        p->promise_value = exc;
      } else {
        p->promise_state = 1;
        p->promise_value = result;
      }
      return Value::object(p);
    }
    if (threw) throw_value(exc);
    if (construct_flag) {
      if (data->derived_constructor) {
        if (result.is_object()) return result;
        return env->this_value;
      }
      if (result.is_object()) return result;
      return Value::object(instance);
    }
    return result;
  };

  try {
    Completion comp;
    if (data->is_arrow && data->expression_body && data->body) {
      comp.type = Completion::Type::Return;
      comp.value = clean(eval_expression(*const_cast<ast::Node*>(data->body), env));
    } else if (data->body) {
      hoist_declarations(*const_cast<ast::Node*>(data->body), env, true);
      comp = eval_block(*const_cast<ast::Node*>(data->body), env, true);
    }
    if (comp.type == Completion::Type::Return) {
      Value res = clean(comp.value);
      if (construct_flag) {
        if (data->derived_constructor) {
          if (res.is_object()) return finish(res, false, Value::undefined());
          if (!env->this_value.is_empty() && env->this_value.is_object()) {
            return finish(Value::object(env->this_value.obj()), false, Value::undefined());
          }
          throw_error("ReferenceError", "Must call super constructor in derived class before returning");
        }
        if (res.is_object()) return finish(res, false, Value::undefined());
        return finish(Value::object(instance), false, Value::undefined());
      }
      return finish(res, false, Value::undefined());
    }
    if (construct_flag) {
      if (data->derived_constructor) {
        if (env->this_value.is_empty() || !env->this_value.is_object()) {
          throw_error("ReferenceError", "Must call super constructor in derived class before returning");
        }
        return finish(Value::object(env->this_value.obj()), false, Value::undefined());
      }
      return finish(Value::object(instance), false, Value::undefined());
    }
    return finish(Value::undefined(), false, Value::undefined());
  } catch (const ThrowException& e) {
    if (data->is_async) return finish(Value::undefined(), true, e.value);
    throw;
  }
}



std::shared_ptr<Environment> Runtime::Impl::make_block_env(const std::shared_ptr<Environment>& parent) {
  auto e = std::make_shared<Environment>();
  tracked_envs.push_back(e);
  e->parent = parent;
  e->strict = parent ? parent->strict : false;
  e->function_scope = false;
  return e;
}

std::shared_ptr<Environment> Runtime::Impl::var_env(std::shared_ptr<Environment> env) {
  for (auto e = env; e; e = e->parent) {
    if (e->function_scope) return e;
  }
  return global_env;
}

void Runtime::Impl::declare_binding(const std::shared_ptr<Environment>& env,
                                    const std::u16string& name, const std::string& kind,
                                    bool initialized, const Value& value) {
  if (!env) return;
  if (env == global_env && (kind == "var")) {
    PropertyKey key(name);
    auto it = global->props.find(key);
    if (it == global->props.end()) {
      define_data(global, key, initialized ? value : Value::undefined(), true, true, false);
    } else if (initialized) {
      if (it->second.accessor) {
        set_property(Value::object(global), key, value, false);
      } else if (it->second.writable) {
        it->second.value = value;
      }
    }
    return;
  }
  auto it = env->vars.find(name);
  const bool is_const = kind == "const";
  if (it == env->vars.end()) {
    Binding b;
    b.value = value;
    b.mutable_binding = !is_const;
    b.initialized = initialized;
    env->vars.emplace(name, std::move(b));
  } else {
    if (is_const) it->second.mutable_binding = false;
    if (initialized) {
      it->second.value = value;
      it->second.initialized = true;
    }
    if (kind == "var" || kind == "param") it->second.mutable_binding = true;
  }
}

void Runtime::Impl::bind_function_decl(ast::Node& node, const std::shared_ptr<Environment>& env) {
  Value f = create_function(node, env);
  declare_binding(env, node.text, "var", true, f);
}

void Runtime::Impl::hoist_declarations(ast::Node& block, const std::shared_ptr<Environment>& env,
                                       bool is_function_body) {
  (void)is_function_body;
  std::vector<const ast::Node*> vars;
  collect_var_decls(block, vars);
  auto target = var_env(env);
  for (const ast::Node* pat : vars) {
    std::vector<std::u16string> names;
    collect_pattern_names(*pat, names);
    for (const auto& n : names) declare_binding(target, n, "var", true, Value::undefined());
  }
  std::vector<const ast::Node*> funcs;
  collect_func_decls(block, funcs);
  for (const ast::Node* f : funcs) bind_function_decl(const_cast<ast::Node&>(*f), target);
}

void Runtime::Impl::hoist_block_lexical(ast::Node& block, const std::shared_ptr<Environment>& env) {
  std::vector<std::u16string> seen;
  auto check_dup = [&](const std::u16string& n) {
    for (const auto& s : seen) {
      if (s == n) {
        throw_error("SyntaxError", "Identifier '" + u16_to_utf8(n) + "' has already been declared");
      }
    }
    seen.push_back(n);
  };
  for (auto& st : block.list) {
    if (!st) continue;
    if (st->kind == ast::NodeKind::VarDecl && (st->text == u"let" || st->text == u"const")) {
      const std::string kind = st->text == u"const" ? "const" : "let";
      for (auto& d : st->list) {
        if (!d || !d->left) continue;
        std::vector<std::u16string> names;
        collect_pattern_names(*d->left, names);
        for (const auto& n : names) {
          check_dup(n);
          declare_binding(env, n, kind, false, Value::undefined());
        }
      }
    } else if (st->kind == ast::NodeKind::ClassDecl) {
      check_dup(st->text);
      declare_binding(env, st->text, "let", false, Value::undefined());
    }
  }
}

Value Runtime::Impl::resolve_identifier(const std::u16string& name,
                                        const std::shared_ptr<Environment>& env) {
  for (auto e = env; e; e = e->parent) {
    auto it = e->vars.find(name);
    if (it != e->vars.end()) {
      if (!it->second.initialized) {
        throw_error("ReferenceError", "Cannot access '" + u16_to_utf8(name) + "' before initialization");
      }
      return it->second.value;
    }
  }
  PropertyKey key(name);
  if (has_property(Value::object(global), key)) {
    return get_property(Value::object(global), key);
  }
  throw_error("ReferenceError", u16_to_utf8(name) + " is not defined");
}

void Runtime::Impl::assign_identifier(const std::u16string& name, const Value& value,
                                      const std::shared_ptr<Environment>& env, bool strict) {
  for (auto e = env; e; e = e->parent) {
    auto it = e->vars.find(name);
    if (it != e->vars.end()) {
      if (!it->second.initialized) {
        throw_error("ReferenceError", "Cannot access '" + u16_to_utf8(name) + "' before initialization");
      }
      if (!it->second.mutable_binding) {
        throw_error("TypeError", "Assignment to constant variable '" + u16_to_utf8(name) + "'");
      }
      it->second.value = value;
      return;
    }
  }
  PropertyKey key(name);
  if (has_property(Value::object(global), key)) {
    set_property(Value::object(global), key, value, strict);
    return;
  }
  if (strict) {
    throw_error("ReferenceError", u16_to_utf8(name) + " is not defined");
  }
  set_property(Value::object(global), key, value, false);
}

void Runtime::Impl::assign_target(ast::Node& target, const Value& value_in,
                                  const std::shared_ptr<Environment>& env, bool strict) {
  const Value value = clean(value_in);
  switch (target.kind) {
    case ast::NodeKind::Identifier:
      assign_identifier(target.text, value, env, strict);
      break;
    case ast::NodeKind::Member: {
      if (target.left && target.left->kind == ast::NodeKind::Super) {
        std::shared_ptr<Object> home;
        for (auto e = env; e; e = e->parent) {
          if (e->home_object) { home = e->home_object; break; }
        }
        if (!home) throw_error("TypeError", "super property assignment is not valid here");
        PropertyKey key;
        if (target.computed) key = to_property_key(clean(eval_expression(*target.right, env)));
        else key = PropertyKey(target.text);
        auto proto = home->prototype;
        Value receiver = current_this(env);
        for (auto cur = proto; cur; cur = cur->prototype) {
          Property p;
          if (get_own_property(cur, key, p)) {
            if (p.accessor) {
              if (!p.setter.is_nullish() && is_callable(p.setter)) call(p.setter, receiver, {value});
              else if (strict) throw_error("TypeError", "Cannot set property which has only a getter");
              return;
            }
            if (!p.writable) {
              if (strict) throw_error("TypeError", "Cannot assign to read only property");
              return;
            }
            break;
          }
        }
        set_property(receiver, key, value, strict);
        break;
      }
      Value base = clean(eval_expression(*target.left, env));
      PropertyKey key;
      if (target.computed) key = to_property_key(clean(eval_expression(*target.right, env)));
      else key = PropertyKey(target.text);
      set_property(base, key, value, strict);
      break;
    }
    case ast::NodeKind::AssignPattern:
      if (value.is_undefined() && target.right) {
        Value def = clean(eval_expression(*target.right, env));
        if (target.left) assign_target(*target.left, def, env, strict);
      } else if (target.left) {
        assign_target(*target.left, value, env, strict);
      }
      break;
    case ast::NodeKind::RestPattern:
      if (target.left) assign_target(*target.left, value, env, strict);
      break;
    case ast::NodeKind::ArrayPattern:
    case ast::NodeKind::ObjectPattern:
      bind_pattern(target, value, env, "", strict);
      break;
    default:
      throw_error("ReferenceError", "Invalid left-hand side in assignment");
  }
}

static PropertyKey key_from_node(const ast::Node& key_node) {
  switch (key_node.kind) {
    case ast::NodeKind::Identifier:
    case ast::NodeKind::String:
      return PropertyKey(key_node.text);
    case ast::NodeKind::Number: {
      // Use the runtime-independent formatting helper via to_chars-like path is
      // not available here; property names from numeric literals are rare.
      double d = key_node.number;
      if (d == std::floor(d) && std::fabs(d) < 1e21) {
        char buf[48];
        auto res = std::to_chars(buf, buf + sizeof buf, static_cast<long long>(d));
        return PropertyKey(utf8_to_u16(std::string(buf, res.ptr)));
      }
      return PropertyKey(u"");
    }
    default:
      return PropertyKey(u"");
  }
}

void Runtime::Impl::bind_pattern(ast::Node& pattern, const Value& value_in,
                                 const std::shared_ptr<Environment>& env,
                                 const std::string& decl_kind, bool strict) {
  const Value value = clean(value_in);
  switch (pattern.kind) {
    case ast::NodeKind::Identifier: {
      if (decl_kind.empty()) {
        assign_identifier(pattern.text, value, env, strict);
      } else if (decl_kind == "var") {
        declare_binding(var_env(env), pattern.text, "var", true, value);
      } else {
        declare_binding(env, pattern.text, decl_kind, true, value);
      }
      break;
    }
    case ast::NodeKind::Member:
      assign_target(pattern, value, env, strict);
      break;
    case ast::NodeKind::AssignPattern: {
      Value v = value;
      if (v.is_undefined() && pattern.right) {
        v = clean(eval_expression(*pattern.right, env));
      }
      if (pattern.left) bind_pattern(*pattern.left, v, env, decl_kind, strict);
      break;
    }
    case ast::NodeKind::RestPattern:
      if (pattern.left) bind_pattern(*pattern.left, value, env, decl_kind, strict);
      break;
    case ast::NodeKind::ArrayPattern: {
      if (value.is_nullish()) {
        throw_error("TypeError", "Cannot destructure " + std::string(value.is_undefined() ? "undefined" : "null"));
      }
      Value it = get_iterator(value);
      bool done = false;
      for (auto& el : pattern.list) {
        if (el && el->kind == ast::NodeKind::RestPattern) {
          std::vector<Value> rest;
          while (!done) {
            tick();
            Value v;
            iterator_next(it, v, done);
            if (!done) rest.push_back(v);
          }
          if (el->left) bind_pattern(*el->left, Value::object(new_array(std::move(rest))), env, decl_kind, strict);
          break;
        }
        Value v = Value::undefined();
        if (!done) {
          tick();
          iterator_next(it, v, done);
          if (done) v = Value::undefined();
        }
        if (el) bind_pattern(*el, v, env, decl_kind, strict);
      }
      break;
    }
    case ast::NodeKind::ObjectPattern: {
      if (value.is_nullish()) {
        throw_error("TypeError", "Cannot destructure " + std::string(value.is_undefined() ? "undefined" : "null"));
      }
      std::vector<PropertyKey> used;
      for (auto& p : pattern.list) {
        if (!p) continue;
        if (p->kind == ast::NodeKind::Property && p->text == u"rest") {
          std::vector<PropertyKey> keys;
          if (value.is_object()) {
            keys = own_enumerable_keys(value.obj());
          } else {
            auto o = to_object(value);
            keys = own_enumerable_keys(o);
          }
          auto rest_obj = new_object(ObjectKind::Ordinary, object_proto);
          for (const auto& k : keys) {
            if (k.is_symbol()) continue;
            bool skip = false;
            for (const auto& u : used) {
              if (u == k) { skip = true; break; }
            }
            if (skip) continue;
            define_data(rest_obj, k, get_property(value, k));
          }
          if (p->right) bind_pattern(*p->right, Value::object(rest_obj), env, decl_kind, strict);
          continue;
        }
        if (p->kind != ast::NodeKind::Property || !p->left || !p->right) continue;
        PropertyKey key;
        if (p->computed) key = to_property_key(clean(eval_expression(*p->left, env)));
        else key = key_from_node(*p->left);
        used.push_back(key);
        Value v = get_property(value, key);
        bind_pattern(*p->right, v, env, decl_kind, strict);
      }
      break;
    }
    default:
      break;
  }
}

Value Runtime::Impl::create_function(ast::Node& node, const std::shared_ptr<Environment>& env,
                                     const std::shared_ptr<Object>& home,
                                     const std::shared_ptr<Object>& super_ctor, bool derived) {
  auto data = std::make_shared<FunctionData>();
  data->program = active_program;
  data->node = &node;
  data->env = env;
  data->strict = node.strict_mode || (env && env->strict);
  data->is_arrow = node.kind == ast::NodeKind::Arrow;
  data->is_generator = node.is_generator;
  data->is_async = node.is_async;
  data->source_name = node.text;
  if (home) {
    data->home_object = home;
  } else {
    for (auto e = env; e; e = e->parent) {
      if (e->home_object) { data->home_object = e->home_object; break; }
    }
  }
  if (super_ctor) {
    data->super_constructor = super_ctor;
  } else if (derived) {
    for (auto e = env; e; e = e->parent) {
      if (e->super_constructor) { data->super_constructor = e->super_constructor; break; }
    }
  }
  data->derived_constructor = derived;
  uint32_t length = 0;
  bool stopped = false;
  for (size_t i = 0; i < node.params.size(); ++i) {
    if (!stopped && i < node.defaults.size() && node.defaults[i]) stopped = true;
    if (!stopped) ++length;
  }
  if (node.kind == ast::NodeKind::Property || node.kind == ast::NodeKind::ClassMember) {
    data->body = node.right.get();
  } else {
    data->body = node.left.get();
  }
  data->expression_body = (node.kind == ast::NodeKind::Arrow && node.flag2);
  if (node.kind == ast::NodeKind::ClassMember && node.text == u"constructor") {
    data->is_class_constructor = true;
  }
  bool constructor = false;
  if (node.kind == ast::NodeKind::FunctionDecl || node.kind == ast::NodeKind::FunctionExpr) {
    constructor = !data->is_generator && !data->is_async;
  } else if (node.kind == ast::NodeKind::ClassMember) {
    constructor = node.text == u"constructor";
  }
  if (derived && node.kind == ast::NodeKind::ClassMember && node.text == u"constructor") {
    data->is_class_constructor = true;
  }
  std::u16string name = node.text;
  if (node.kind == ast::NodeKind::Arrow || node.kind == ast::NodeKind::ClassMember) name.clear();
  auto fn = new_function(data, name, length, constructor);
  return Value::object(fn);
}

static void set_function_name(const std::shared_ptr<Object>& fn, const std::u16string& name) {
  auto it = fn->props.find(PropertyKey(u"name"));
  if (it != fn->props.end()) it->second.value = Value::string(name);
}

static PropertyKey member_key(Runtime::Impl& rt, ast::Node& m, std::shared_ptr<Environment>& env) {
  if (m.computed && m.left) {
    Value v = rt.eval_expression(*m.left, env);
    if (v.is_empty()) v = Value::undefined();
    return rt.to_property_key(v);
  }
  if (m.left) return key_from_node(*m.left);
  return PropertyKey(u"");
}

Value Runtime::Impl::eval_class(ast::Node& node, std::shared_ptr<Environment> env) {
  const bool has_super = node.left != nullptr;
  std::shared_ptr<Object> superclass;
  if (has_super) {
    Value sv = clean(eval_expression(*node.left, env));
    if (!sv.is_null()) {
      if (!is_constructor(sv)) throw_error("TypeError", "Class extends value is not a constructor or null");
      superclass = sv.obj();
    }
  }
  ast::Node* ctor_member = nullptr;
  for (auto& m : node.list) {
    if (m && m->kind == ast::NodeKind::ClassMember && m->text == u"constructor" && !m->is_static) {
      ctor_member = m.get();
      break;
    }
  }
  std::shared_ptr<Object> ctor;
  std::shared_ptr<FunctionData> data;
  if (ctor_member) {
    Value fv = create_function(*ctor_member, env, nullptr, superclass, has_super);
    ctor = fv.obj();
    data = ctor->func;
    data->is_class_constructor = true;
    data->derived_constructor = has_super;
    data->super_constructor = superclass;
    ctor->is_constructor = true;
  } else {
    data = std::make_shared<FunctionData>();
    data->program = active_program;
    data->node = nullptr;
    data->env = env;
    data->strict = node.strict_mode || (env && env->strict);
    data->is_class_constructor = true;
    data->derived_constructor = has_super;
    data->super_constructor = superclass;
    ctor = new_function(data, u"", 0, true);
  }
  Value proto_val = get_property(Value::object(ctor), PropertyKey(u"prototype"));
  std::shared_ptr<Object> proto = proto_val.is_object() ? proto_val.obj() : object_proto;
  if (proto_val.is_object()) {
    if (has_super) {
      if (superclass) {
        Value sp = get_property(Value::object(superclass), PropertyKey(u"prototype"));
        if (sp.is_null()) proto->prototype = nullptr;
        else if (sp.is_object()) proto->prototype = sp.obj();
        else throw_error("TypeError", "Class extends value does not have valid prototype property");
      } else {
        proto->prototype = nullptr;
      }
    } else {
      proto->prototype = object_proto;
    }
  }
  ctor->prototype = has_super ? superclass : function_proto;
  data->home_object = proto;
  if (data->node) data->super_constructor = superclass;
  // Class prototype property is not writable.
  auto pit = ctor->props.find(PropertyKey(u"prototype"));
  if (pit != ctor->props.end()) pit->second.writable = false;
  if (!node.text.empty()) {
    set_function_name(ctor, node.text);
  }

  std::shared_ptr<Environment> class_env = env;
  if (!node.text.empty()) {
    class_env = make_block_env(env);
    Binding b;
    b.value = Value::object(ctor);
    b.mutable_binding = false;
    b.initialized = true;
    class_env->vars[node.text] = b;
  }

  for (auto& m : node.list) {
    if (!m || m->kind != ast::NodeKind::ClassMember) continue;
    if (m->text == u"constructor" && !m->is_static) continue;
    if (m->text == u"field") {
      PropertyKey key = member_key(*this, *m, class_env);
      if (m->is_static) {
        Value init = Value::undefined();
        if (m->right) {
          auto tenv = make_block_env(class_env);
          tenv->has_this = true;
          tenv->this_value = Value::object(ctor);
          init = clean(eval_expression(*m->right, tenv));
        }
        define_data(ctor, key, init, true, true, true);
      } else {
        FieldSpec spec;
        if (key.is_symbol()) spec.key = Value::symbol(key.sym);
        else spec.key = Value::string(key.name);
        spec.init = m->right.get();
        ctor->func->instance_fields.push_back(std::move(spec));
      }
      continue;
    }
    PropertyKey key = member_key(*this, *m, class_env);
    std::shared_ptr<Object> target = m->is_static ? ctor : proto;
    Value fv = create_function(*m, class_env, target, superclass, false);
    auto fobj = fv.obj();
    std::u16string key_name = key.is_symbol() ? u"" : key.name;
    if (m->text == u"get") set_function_name(fobj, u"get " + key_name);
    else if (m->text == u"set") set_function_name(fobj, u"set " + key_name);
    else set_function_name(fobj, key_name);
    if (m->text == u"get" || m->text == u"set") {
      Property p;
      Property existing;
      if (get_own_property(target, key, existing) && existing.accessor) p = existing;
      p.accessor = true;
      p.enumerable = false;
      p.configurable = true;
      if (m->text == u"get") p.getter = fv;
      else p.setter = fv;
      define_property(target, key, std::move(p));
    } else {
      define_data(target, key, fv, true, false, true);
    }
  }
  return Value::object(ctor);
}

void Runtime::Impl::init_instance_fields(const std::shared_ptr<Object>& fn,
                                         const std::shared_ptr<Object>& obj,
                                         const std::shared_ptr<Environment>& env) {
  if (!fn || !fn->func || !obj) return;
  auto fields = fn->func->instance_fields;
  for (const auto& spec : fields) {
    Value v = Value::undefined();
    if (spec.init) {
      v = clean(eval_expression(const_cast<ast::Node&>(*spec.init), env));
    }
    define_data(obj, to_property_key(spec.key), v, true, true, true);
  }
}



Runtime::Impl::Completion Runtime::Impl::eval_block_statements(ast::Node& block, std::shared_ptr<Environment> env) {
  Completion last;
  for (auto& st : block.list) {
    if (!st) continue;
    Completion c = eval_statement(*st, env);
    if (c.type != Completion::Type::Normal) return c;
    if (!c.value.is_empty()) last.value = c.value;
  }
  return last;
}

Runtime::Impl::Completion Runtime::Impl::eval_block(ast::Node& block, std::shared_ptr<Environment> env, bool scoped) {
  if (scoped) {
    env = make_block_env(env);
    hoist_block_lexical(block, env);
  }
  return eval_block_statements(block, env);
}

Value Runtime::Impl::eval_node(ast::Node& node, std::shared_ptr<Environment> env) {
  if (is_expr_kind(node.kind)) return eval_expression(node, env);
  Completion c = eval_statement(node, env);
  if (c.type == Completion::Type::Return || c.type == Completion::Type::Break ||
      c.type == Completion::Type::Continue) {
    throw_error("SyntaxError", "Illegal control flow");
  }
  return clean(c.value);
}

Runtime::Impl::Completion Runtime::Impl::eval_loop(ast::Node& node, std::shared_ptr<Environment> env,
                                    const std::u16string& label) {
  Completion last;
  auto handle_break = [&](const Completion& c) -> bool {
    return c.type == Completion::Type::Break && (c.label.empty() || c.label == label);
  };
  auto handle_continue = [&](const Completion& c) -> bool {
    return c.type == Completion::Type::Continue && (c.label.empty() || c.label == label);
  };
  if (node.kind == ast::NodeKind::While) {
    while (to_boolean(clean(eval_expression(*node.left, env)))) {
      tick();
      Completion c = eval_statement(*node.right, env);
      if (c.type == Completion::Type::Return) return c;
      if (c.type == Completion::Type::Break) {
        if (handle_break(c)) break;
        return c;
      }
      if (c.type == Completion::Type::Continue) {
        if (handle_continue(c)) continue;
        return c;
      }
      if (!c.value.is_empty()) last.value = c.value;
    }
    return last;
  }
  if (node.kind == ast::NodeKind::DoWhile) {
    do {
      tick();
      Completion c = eval_statement(*node.left, env);
      if (c.type == Completion::Type::Return) return c;
      if (c.type == Completion::Type::Break) {
        if (handle_break(c)) break;
        return c;
      }
      if (c.type == Completion::Type::Continue) {
        if (handle_continue(c)) {
          // still evaluate condition below
        } else {
          return c;
        }
      }
      if (!c.value.is_empty()) last.value = c.value;
    } while (to_boolean(clean(eval_expression(*node.right, env))));
    return last;
  }
  if (node.kind == ast::NodeKind::For) {
    std::shared_ptr<Environment> loop_env = env;
    bool per_iter = false;
    if (node.left) {
      if (node.left->kind == ast::NodeKind::VarDecl &&
          (node.left->text == u"let" || node.left->text == u"const")) {
        loop_env = make_block_env(env);
        per_iter = true;
        eval_statement(*node.left, loop_env);
      } else if (node.left->kind == ast::NodeKind::VarDecl) {
        eval_statement(*node.left, env);
      } else {
        eval_expression(*node.left, env);
      }
    }
    for (;;) {
      std::shared_ptr<Environment> iter_env = loop_env;
      if (per_iter) {
        iter_env = make_block_env(env);
        iter_env->vars = loop_env->vars;
      }
      if (node.right && !to_boolean(clean(eval_expression(*node.right, iter_env)))) break;
      tick();
      Completion c = eval_statement(*node.list[0], iter_env);
      if (c.type == Completion::Type::Return) return c;
      if (c.type == Completion::Type::Break) {
        if (handle_break(c)) break;
        return c;
      }
      if (c.type == Completion::Type::Continue && !handle_continue(c)) return c;
      if (!c.value.is_empty()) last.value = c.value;
      if (per_iter) {
        loop_env = make_block_env(env);
        loop_env->vars = iter_env->vars;
      }
      if (node.third) eval_expression(*node.third, per_iter ? loop_env : iter_env);
    }
    return last;
  }
  if (node.kind == ast::NodeKind::ForIn) {
    Value rhs = clean(eval_expression(*node.right, env));
    if (rhs.is_nullish()) return last;
    auto obj = to_object(rhs);
    std::vector<std::u16string> keys;
    std::unordered_set<std::u16string> seen;
    for (auto cur = obj; cur; cur = cur->prototype) {
      for (const auto& k : own_enumerable_keys(cur)) {
        if (k.is_symbol()) continue;
        if (seen.insert(k.name).second) keys.push_back(k.name);
      }
    }
    for (const auto& k : keys) {
      tick();
      bool decl_let = node.left && node.left->kind == ast::NodeKind::VarDecl &&
                      (node.left->text == u"let" || node.left->text == u"const");
      std::shared_ptr<Environment> iter_env = decl_let ? make_block_env(env) : env;
      Value v = Value::string(k);
      if (node.left && node.left->kind == ast::NodeKind::VarDecl) {
        if (node.left->list.empty() || !node.left->list[0] || !node.left->list[0]->left) continue;
        if (node.left->text == u"var") {
          bind_pattern(*node.left->list[0]->left, v, env, "var", current_strict(env));
        } else {
          bind_pattern(*node.left->list[0]->left, v, iter_env,
                       node.left->text == u"const" ? "const" : "let", current_strict(env));
        }
      } else if (node.left) {
        assign_target(*node.left, v, env, current_strict(env));
      }
      Completion c = eval_statement(*node.list[0], iter_env);
      if (c.type == Completion::Type::Return) return c;
      if (c.type == Completion::Type::Break) {
        if (handle_break(c)) break;
        return c;
      }
      if (c.type == Completion::Type::Continue) {
        if (handle_continue(c)) continue;
        return c;
      }
      if (!c.value.is_empty()) last.value = c.value;
    }
    return last;
  }
  if (node.kind == ast::NodeKind::ForOf) {
    Value rhs = clean(eval_expression(*node.right, env));
    Value it = get_iterator(rhs);
    for (;;) {
      tick();
      Value v;
      bool done = false;
      iterator_next(it, v, done);
      if (done) break;
      bool decl_let = node.left && node.left->kind == ast::NodeKind::VarDecl &&
                      (node.left->text == u"let" || node.left->text == u"const");
      std::shared_ptr<Environment> iter_env = decl_let ? make_block_env(env) : env;
      if (node.left && node.left->kind == ast::NodeKind::VarDecl) {
        if (node.left->list.empty() || !node.left->list[0] || !node.left->list[0]->left) continue;
        if (node.left->text == u"var") {
          bind_pattern(*node.left->list[0]->left, v, env, "var", current_strict(env));
        } else {
          bind_pattern(*node.left->list[0]->left, v, iter_env,
                       node.left->text == u"const" ? "const" : "let", current_strict(env));
        }
      } else if (node.left) {
        assign_target(*node.left, v, env, current_strict(env));
      }
      Completion c = eval_statement(*node.list[0], iter_env);
      if (c.type == Completion::Type::Return) return c;
      if (c.type == Completion::Type::Break) {
        if (handle_break(c)) break;
        return c;
      }
      if (c.type == Completion::Type::Continue) {
        if (handle_continue(c)) continue;
        return c;
      }
      if (!c.value.is_empty()) last.value = c.value;
    }
    return last;
  }
  return last;
}

Runtime::Impl::Completion Runtime::Impl::eval_statement(ast::Node& node, std::shared_ptr<Environment> env) {
  Completion c;
  tick();
  const bool strict = current_strict(env);
  switch (node.kind) {
    case ast::NodeKind::Block:
      return eval_block(node, env, true);
    case ast::NodeKind::Empty:
    case ast::NodeKind::FunctionDecl:
      return c;
    case ast::NodeKind::ExprStmt: {
      Value v = eval_expression(*node.left, env);
      c.value = clean(v);
      return c;
    }
    case ast::NodeKind::VarDecl: {
      const std::string kind = u16_to_utf8(node.text);
      for (auto& d : node.list) {
        if (!d) continue;
        ast::Node* pat = d->left.get();
        if (!pat) continue;
        if (d->right) {
          Value v = clean(eval_expression(*d->right, env));
          bind_pattern(*pat, v, env, kind, strict);
        } else if (pat->kind == ast::NodeKind::Identifier) {
          if (kind == "var") {
            declare_binding(var_env(env), pat->text, "var", true, Value::undefined());
          } else {
            declare_binding(env, pat->text, kind, true, Value::undefined());
          }
        } else {
          bind_pattern(*pat, Value::undefined(), env, kind, strict);
        }
      }
      return c;
    }
    case ast::NodeKind::ClassDecl: {
      Value v = eval_class(node, env);
      declare_binding(env, node.text, "let", true, v);
      return c;
    }
    case ast::NodeKind::If: {
      Value t = clean(eval_expression(*node.left, env));
      if (to_boolean(t)) return node.right ? eval_statement(*node.right, env) : c;
      return node.third ? eval_statement(*node.third, env) : c;
    }
    case ast::NodeKind::While:
    case ast::NodeKind::DoWhile:
    case ast::NodeKind::For:
    case ast::NodeKind::ForIn:
    case ast::NodeKind::ForOf:
      return eval_loop(node, env, u"");
    case ast::NodeKind::Switch: {
      Value disc = clean(eval_expression(*node.left, env));
      auto sw_env = make_block_env(env);
      for (auto& cs : node.list) {
        for (auto& st : cs->list) {
          if (!st) continue;
          if (st->kind == ast::NodeKind::VarDecl && (st->text == u"let" || st->text == u"const")) {
            const std::string kind = st->text == u"const" ? "const" : "let";
            for (auto& d : st->list) {
              if (!d || !d->left) continue;
              std::vector<std::u16string> names;
              collect_pattern_names(*d->left, names);
              for (const auto& n : names) declare_binding(sw_env, n, kind, false, Value::undefined());
            }
          } else if (st->kind == ast::NodeKind::ClassDecl) {
            declare_binding(sw_env, st->text, "let", false, Value::undefined());
          }
        }
      }
      std::vector<ast::Node*> cases;
      for (auto& cs : node.list) cases.push_back(cs.get());
      int match = -1;
      int default_idx = -1;
      for (size_t i = 0; i < cases.size(); ++i) {
        if (!cases[i]->left) {
          default_idx = static_cast<int>(i);
          continue;
        }
        Value tv = clean(eval_expression(*cases[i]->left, sw_env));
        if (strict_equal(disc, tv)) {
          match = static_cast<int>(i);
          break;
        }
      }
      if (match < 0) match = default_idx;
      Completion last;
      if (match >= 0) {
        for (size_t i = static_cast<size_t>(match); i < cases.size(); ++i) {
          for (auto& st : cases[i]->list) {
            Completion sc = eval_statement(*st, sw_env);
            if (sc.type == Completion::Type::Break && sc.label.empty()) return last;
            if (sc.type != Completion::Type::Normal) return sc;
            if (!sc.value.is_empty()) last.value = sc.value;
          }
        }
      }
      return last;
    }
    case ast::NodeKind::Try: {
      Completion result;
      bool threw = false;
      Value exc;
      try {
        result = node.left ? eval_block(*node.left, env, true) : Completion{};
      } catch (const ThrowException& e) {
        threw = true;
        exc = e.value;
        if (node.right) {
          threw = false;
          auto catch_env = make_block_env(env);
          if (!node.params.empty() && node.params[0]) {
            bind_pattern(*node.params[0], exc, catch_env, "let", strict);
          }
          hoist_block_lexical(*node.right, catch_env);
          result = eval_block_statements(*node.right, catch_env);
        }
      }
      if (node.third) {
        Completion fc = eval_block(*node.third, env, true);
        if (fc.type != Completion::Type::Normal) return fc;
      }
      if (threw) throw_value(exc);
      return result;
    }
    case ast::NodeKind::Throw: {
      Value v = clean(eval_expression(*node.left, env));
      throw_value(v);
    }
    case ast::NodeKind::Return: {
      c.type = Completion::Type::Return;
      c.value = node.left ? clean(eval_expression(*node.left, env)) : Value::undefined();
      return c;
    }
    case ast::NodeKind::Break: {
      c.type = Completion::Type::Break;
      c.label = node.text;
      return c;
    }
    case ast::NodeKind::Continue: {
      c.type = Completion::Type::Continue;
      c.label = node.text;
      return c;
    }
    case ast::NodeKind::Labeled: {
      if (node.left && (node.left->kind == ast::NodeKind::While ||
                        node.left->kind == ast::NodeKind::DoWhile ||
                        node.left->kind == ast::NodeKind::For ||
                        node.left->kind == ast::NodeKind::ForIn ||
                        node.left->kind == ast::NodeKind::ForOf)) {
        return eval_loop(*node.left, env, node.text);
      }
      Completion lc = node.left ? eval_statement(*node.left, env) : c;
      if (lc.type == Completion::Type::Break && lc.label == node.text) return c;
      return lc;
    }
    default:
      if (is_expr_kind(node.kind)) {
        c.value = clean(eval_expression(node, env));
        return c;
      }
      return c;
  }
}



static bool key_equals_name(const PropertyKey& k, const char16_t* name) {
  return !k.is_symbol() && k.name == name;
}

static std::string safe_describe(const Value& v) {
  if (v.is_string()) return u16_to_utf8(v.str());
  if (v.is_object() && v.obj()) {
    auto o = v.obj();
    std::string name = "Error";
    std::string msg;
    auto nit = o->props.find(PropertyKey(u"name"));
    if (nit != o->props.end() && nit->second.value.is_string()) name = u16_to_utf8(nit->second.value.str());
    auto mit = o->props.find(PropertyKey(u"message"));
    if (mit != o->props.end() && mit->second.value.is_string()) msg = u16_to_utf8(mit->second.value.str());
    if (!msg.empty()) return name + ": " + msg;
    return name;
  }
  if (v.is_number()) {
    char buf[48];
    auto res = std::to_chars(buf, buf + sizeof buf, v.number());
    return std::string(buf, res.ptr);
  }
  if (v.is_boolean()) return v.boolean() ? "true" : "false";
  if (v.is_null()) return "null";
  if (v.is_undefined()) return "undefined";
  if (v.is_symbol()) return "Symbol()";
  return "exception";
}

static bool instance_of_check(Runtime::Impl& rt, const Value& lhs, const Value& rhs) {
  if (!rhs.is_object() || !rt.is_callable(rhs)) {
    rt.throw_error("TypeError", "Right-hand side of 'instanceof' is not callable");
  }
  Value proto_v = rt.get_property(rhs, PropertyKey(u"prototype"));
  if (!proto_v.is_object()) {
    rt.throw_error("TypeError", "Function has non-object prototype in instanceof check");
  }
  if (!lhs.is_object()) return false;
  auto target_proto = proto_v.obj();
  for (auto cur = lhs.obj()->prototype; cur; cur = cur->prototype) {
    if (cur == target_proto) return true;
  }
  return false;
}

static Value binary_op(Runtime::Impl& rt, const std::u16string& op, const Value& l_in, const Value& r_in) {
  const Value l = l_in.is_empty() ? Value::undefined() : l_in;
  const Value r = r_in.is_empty() ? Value::undefined() : r_in;
  if (op == u"+") {
    Value lp = rt.to_primitive(l, 0);
    Value rp = rt.to_primitive(r, 0);
    if (lp.is_string() || rp.is_string()) {
      return rt.make_string(rt.to_string(lp) + rt.to_string(rp));
    }
    return Value::number(rt.to_number(lp) + rt.to_number(rp));
  }
  if (op == u"-") return Value::number(rt.to_number(l) - rt.to_number(r));
  if (op == u"*") return Value::number(rt.to_number(l) * rt.to_number(r));
  if (op == u"/") return Value::number(rt.to_number(l) / rt.to_number(r));
  if (op == u"%") return Value::number(std::fmod(rt.to_number(l), rt.to_number(r)));
  if (op == u"**") return Value::number(std::pow(rt.to_number(l), rt.to_number(r)));
  if (op == u"==") return Value::boolean(rt.abstract_equal(l, r));
  if (op == u"!=") return Value::boolean(!rt.abstract_equal(l, r));
  if (op == u"===") return Value::boolean(rt.strict_equal(l, r));
  if (op == u"!==") return Value::boolean(!rt.strict_equal(l, r));
  if (op == u"<" || op == u">" || op == u"<=" || op == u">=") {
    Value lp = rt.to_primitive(l, 1);
    Value rp = rt.to_primitive(r, 1);
    if (lp.is_string() && rp.is_string()) {
      const auto& a = lp.str();
      const auto& b = rp.str();
      if (op == u"<") return Value::boolean(a < b);
      if (op == u">") return Value::boolean(a > b);
      if (op == u"<=") return Value::boolean(a <= b);
      return Value::boolean(a >= b);
    }
    const double a = rt.to_number(lp);
    const double b = rt.to_number(rp);
    if (std::isnan(a) || std::isnan(b)) return Value::boolean(false);
    if (op == u"<") return Value::boolean(a < b);
    if (op == u">") return Value::boolean(a > b);
    if (op == u"<=") return Value::boolean(a <= b);
    return Value::boolean(a >= b);
  }
  if (op == u"in") {
    if (!r.is_object()) rt.throw_error("TypeError", "Cannot use 'in' operator to search in non-object");
    return Value::boolean(rt.has_property(r, rt.to_property_key(l)));
  }
  if (op == u"instanceof") return Value::boolean(instance_of_check(rt, l, r));
  if (op == u"&") return Value::number(static_cast<double>(static_cast<int32_t>(rt.to_number(l)) & static_cast<int32_t>(rt.to_number(r))));
  if (op == u"|") return Value::number(static_cast<double>(static_cast<int32_t>(rt.to_number(l)) | static_cast<int32_t>(rt.to_number(r))));
  if (op == u"^") return Value::number(static_cast<double>(static_cast<int32_t>(rt.to_number(l)) ^ static_cast<int32_t>(rt.to_number(r))));
  if (op == u"<<") {
    const uint32_t a = static_cast<uint32_t>(rt.to_number(l));
    const uint32_t b = static_cast<uint32_t>(rt.to_number(r)) & 31u;
    return Value::number(static_cast<double>(static_cast<int32_t>(a << b)));
  }
  if (op == u">>") {
    const uint32_t a = static_cast<uint32_t>(rt.to_number(l));
    const uint32_t b = static_cast<uint32_t>(rt.to_number(r)) & 31u;
    return Value::number(static_cast<double>(static_cast<int32_t>(a) >> b));
  }
  if (op == u">>>") {
    const uint32_t a = static_cast<uint32_t>(rt.to_number(l));
    const uint32_t b = static_cast<uint32_t>(rt.to_number(r)) & 31u;
    return Value::number(static_cast<double>(a >> b));
  }
  return Value::undefined();
}

Value Runtime::Impl::eval_expression(ast::Node& node, std::shared_ptr<Environment> env) {
  tick();
  const bool strict = current_strict(env);
  switch (node.kind) {
    case ast::NodeKind::Number:
      return Value::number(node.number);
    case ast::NodeKind::String:
      return make_string(node.text);
    case ast::NodeKind::Boolean:
      return Value::boolean(node.boolean_value);
    case ast::NodeKind::Null:
      return Value::null();
    case ast::NodeKind::Identifier:
      return resolve_identifier(node.text, env);
    case ast::NodeKind::This:
      return current_this(env);
    case ast::NodeKind::NewTarget: {
      for (auto e = env; e; e = e->parent) {
        if (e->has_this) return e->new_target;
      }
      return Value::undefined();
    }
    case ast::NodeKind::Super:
      throw_error("SyntaxError", "Unexpected super keyword");
    case ast::NodeKind::RegExpLit:
      return regexp_create(*this, node.text, node.text2);
    case ast::NodeKind::ArrayLit: {
      std::vector<Value> elems;
      for (auto& el : node.list) {
        if (!el) {
          elems.push_back(Value::empty());
          continue;
        }
        if (el->kind == ast::NodeKind::Spread) {
          auto items = collect_iterable(clean(eval_expression(*el->left, env)));
          elems.insert(elems.end(), items.begin(), items.end());
        } else {
          Value v = eval_expression(*el, env);
          elems.push_back(clean(v));
        }
      }
      return Value::object(new_array(std::move(elems)));
    }
    case ast::NodeKind::ObjectLit: {
      auto obj = new_object(ObjectKind::Ordinary, object_proto);
      for (auto& p : node.list) {
        if (!p) continue;
        if (p->text == u"spread") {
          Value sv = clean(eval_expression(*p->right, env));
          if (sv.is_nullish()) continue;
          auto src = to_object(sv);
          for (const auto& k : own_enumerable_keys(src)) {
            define_data(obj, k, get_property(Value::object(src), k), true, true, true);
          }
          continue;
        }
        PropertyKey key;
        if (p->computed) key = to_property_key(clean(eval_expression(*p->left, env)));
        else key = key_from_node(*p->left);
        if (p->text == u"init") {
          Value v = clean(eval_expression(*p->right, env));
          if (!p->computed && key_equals_name(key, u"__proto__") && (v.is_object() || v.is_null())) {
            obj->prototype = v.is_object() ? v.obj() : nullptr;
            continue;
          }
          define_data(obj, key, v, true, true, true);
        } else if (p->text == u"method" || p->text == u"get" || p->text == u"set") {
          Value fv = create_function(*p, env, obj, nullptr, false);
          auto fobj = fv.obj();
          std::u16string key_name = key.is_symbol() ? u"" : key.name;
          if (p->text == u"get") set_function_name(fobj, u"get " + key_name);
          else if (p->text == u"set") set_function_name(fobj, u"set " + key_name);
          else set_function_name(fobj, key_name);
          if (p->text == u"get" || p->text == u"set") {
            Property prop;
            Property existing;
            if (get_own_property(obj, key, existing) && existing.accessor) prop = existing;
            prop.accessor = true;
            prop.enumerable = true;
            prop.configurable = true;
            if (p->text == u"get") prop.getter = fv;
            else prop.setter = fv;
            define_property(obj, key, std::move(prop));
          } else {
            define_data(obj, key, fv, true, true, true);
          }
        }
      }
      return Value::object(obj);
    }
    case ast::NodeKind::FunctionExpr:
    case ast::NodeKind::Arrow:
      return create_function(node, env);
    case ast::NodeKind::ClassExpr:
      return eval_class(node, env);
    case ast::NodeKind::Spread:
      return clean(eval_expression(*node.left, env));
    case ast::NodeKind::Template: {
      std::u16string out;
      for (size_t i = 0; i < node.parts.size(); ++i) {
        out += node.parts[i];
        if (i < node.list.size() && node.list[i]) {
          out += to_string(clean(eval_expression(*node.list[i], env)));
        }
      }
      return make_string(std::move(out));
    }
    case ast::NodeKind::TaggedTemplate: {
      Value tag = eval_expression(*node.left, env);
      if (!node.right || node.right->kind != ast::NodeKind::Template) return Value::undefined();
      ast::Node& tmpl = *node.right;
      std::vector<Value> cooked;
      std::vector<Value> raw;
      for (size_t i = 0; i < tmpl.parts.size(); ++i) {
        cooked.push_back(make_string(tmpl.parts[i]));
        if (i < tmpl.raw_parts.size()) raw.push_back(make_string(tmpl.raw_parts[i]));
        else raw.push_back(make_string(tmpl.parts[i]));
      }
      auto tpl_obj = new_array(std::move(cooked));
      auto raw_obj = new_array(std::move(raw));
      define_data(tpl_obj, PropertyKey(u"raw"), Value::object(raw_obj), false, false, false);
      std::vector<Value> args;
      args.push_back(Value::object(tpl_obj));
      for (auto& e : tmpl.list) {
        if (e) args.push_back(clean(eval_expression(*e, env)));
      }
      return call(clean(tag), Value::undefined(), args);
    }
    case ast::NodeKind::Unary: {
      const std::u16string& op = node.text;
      if (op == u"typeof") {
        if (node.left && node.left->kind == ast::NodeKind::Identifier) {
          const std::u16string& name = node.left->text;
          bool found = false;
          for (auto e = env; e; e = e->parent) {
            if (e->vars.find(name) != e->vars.end()) { found = true; break; }
          }
          if (!found && !has_property(Value::object(global), PropertyKey(name))) {
            return make_string_utf8("undefined");
          }
        }
        Value v = clean(eval_expression(*node.left, env));
        switch (v.type()) {
          case ValueType::Undefined:
          case ValueType::Empty:
            return make_string_utf8("undefined");
          case ValueType::Null:
            return make_string_utf8("object");
          case ValueType::Boolean:
            return make_string_utf8("boolean");
          case ValueType::Number:
            return make_string_utf8("number");
          case ValueType::String:
            return make_string_utf8("string");
          case ValueType::Symbol:
            return make_string_utf8("symbol");
          case ValueType::Object:
            return make_string_utf8(v.obj() && v.obj()->callable ? "function" : "object");
        }
        return make_string_utf8("undefined");
      }
      if (op == u"delete") {
        ast::Node* target = node.left.get();
        if (!target) return Value::boolean(true);
        if (target->kind == ast::NodeKind::Member) {
          if (target->left && target->left->kind == ast::NodeKind::Super) {
            throw_error("ReferenceError", "Unsupported reference to 'super'");
          }
          Value base = eval_expression(*target->left, env);
          if (base.is_empty()) return Value::boolean(true);
          if (target->flag2 && base.is_nullish()) return Value::boolean(true);
          PropertyKey key;
          if (target->computed) key = to_property_key(clean(eval_expression(*target->right, env)));
          else key = PropertyKey(target->text);
          return Value::boolean(delete_property(base, key, strict));
        }
        if (target->kind == ast::NodeKind::Identifier) {
          if (strict) throw_error("SyntaxError", "Delete of an unqualified identifier in strict mode");
          return Value::boolean(false);
        }
        eval_expression(*target, env);
        return Value::boolean(true);
      }
      Value v = node.left ? clean(eval_expression(*node.left, env)) : Value::undefined();
      if (op == u"!") return Value::boolean(!to_boolean(v));
      if (op == u"+") return Value::number(to_number(v));
      if (op == u"-") return Value::number(-to_number(v));
      if (op == u"~") return Value::number(static_cast<double>(~static_cast<int32_t>(to_number(v))));
      if (op == u"void") return Value::undefined();
      return Value::undefined();
    }
    case ast::NodeKind::Update: {
      const double delta = node.text == u"++" ? 1.0 : -1.0;
      if (!node.left) return Value::undefined();
      ast::Node* target = node.left.get();
      if (target->kind == ast::NodeKind::Identifier) {
        const double old = to_number(resolve_identifier(target->text, env));
        const double nv = old + delta;
        assign_identifier(target->text, Value::number(nv), env, strict);
        return Value::number(node.flag ? nv : old);
      }
      if (target->kind == ast::NodeKind::Member) {
        Value base;
        PropertyKey key;
        Value receiver;
        bool is_super = target->left && target->left->kind == ast::NodeKind::Super;
        if (is_super) {
          std::shared_ptr<Object> home;
          for (auto e = env; e; e = e->parent) {
            if (e->home_object) { home = e->home_object; break; }
          }
          if (!home) throw_error("TypeError", "super property update is not valid here");
          receiver = current_this(env);
          if (target->computed) key = to_property_key(clean(eval_expression(*target->right, env)));
          else key = PropertyKey(target->text);
          base = Value::object(home->prototype ? home->prototype : object_proto);
        } else {
          base = clean(eval_expression(*target->left, env));
          if (target->computed) key = to_property_key(clean(eval_expression(*target->right, env)));
          else key = PropertyKey(target->text);
          receiver = base;
        }
        const double old = to_number(get_property(base, key));
        const double nv = old + delta;
        set_property(receiver, key, Value::number(nv), strict);
        return Value::number(node.flag ? nv : old);
      }
      throw_error("ReferenceError", "Invalid left-hand side expression in update");
    }
    case ast::NodeKind::Binary:
      return binary_op(*this, node.text, eval_expression(*node.left, env), eval_expression(*node.right, env));
    case ast::NodeKind::Logical: {
      Value l = clean(eval_expression(*node.left, env));
      if (node.text == u"&&") {
        if (!to_boolean(l)) return l;
        return clean(eval_expression(*node.right, env));
      }
      if (node.text == u"||") {
        if (to_boolean(l)) return l;
        return clean(eval_expression(*node.right, env));
      }
      if (node.text == u"?" "?") {
        if (l.is_nullish()) return clean(eval_expression(*node.right, env));
        return l;
      }
      if (l.is_nullish()) return clean(eval_expression(*node.right, env));
      return l;
    }
    case ast::NodeKind::Conditional: {
      Value t = clean(eval_expression(*node.left, env));
      if (to_boolean(t)) return clean(eval_expression(*node.right, env));
      return clean(eval_expression(*node.third, env));
    }
    case ast::NodeKind::Sequence: {
      Value last = Value::undefined();
      for (auto& e : node.list) {
        if (e) last = clean(eval_expression(*e, env));
      }
      return last;
    }
    case ast::NodeKind::Assign: {
      const std::u16string& op = node.text;
      ast::Node* target = node.left.get();
      if (!target) return Value::undefined();
      auto apply = [&](const Value& old, const Value& rhs) -> Value {
        if (op == u"=") return rhs;
        if (op == u"&&=" || op == u"||=" || op == u"?" "?=") return rhs;
        std::u16string bop = op.substr(0, op.size() - 1);
        
        return binary_op(*this, bop, old, rhs);
      };
      auto short_circuit = [&](const Value& old) -> bool {
        if (op == u"&&=") return !to_boolean(old);
        if (op == u"||=") return to_boolean(old);
        if (op == u"?" "?=") return !old.is_nullish();
        return false;
      };
      if (target->kind == ast::NodeKind::Identifier) {
        Value old = op == u"=" ? Value::undefined() : resolve_identifier(target->text, env);
        if (op != u"=" && short_circuit(old)) return old;
        Value rhs = clean(eval_expression(*node.right, env));
        Value res = apply(old, rhs);
        assign_identifier(target->text, res, env, strict);
        return res;
      }
      if (target->kind == ast::NodeKind::Member) {
        bool is_super = target->left && target->left->kind == ast::NodeKind::Super;
        Value receiver;
        Value base;
        PropertyKey key;
        if (is_super) {
          std::shared_ptr<Object> home;
          for (auto e = env; e; e = e->parent) {
            if (e->home_object) { home = e->home_object; break; }
          }
          if (!home) throw_error("TypeError", "super property assignment is not valid here");
          receiver = current_this(env);
          if (target->computed) key = to_property_key(clean(eval_expression(*target->right, env)));
          else key = PropertyKey(target->text);
          base = Value::object(home->prototype ? home->prototype : object_proto);
        } else {
          base = clean(eval_expression(*target->left, env));
          if (target->computed) key = to_property_key(clean(eval_expression(*target->right, env)));
          else key = PropertyKey(target->text);
          receiver = base;
        }
        Value old = op == u"=" ? Value::undefined() : get_property(base, key);
        if (op != u"=" && short_circuit(old)) return old;
        Value rhs = clean(eval_expression(*node.right, env));
        Value res = apply(old, rhs);
        set_property(receiver, key, res, strict);
        return res;
      }
      // Destructuring assignment.
      Value v = clean(eval_expression(*node.right, env));
      assign_target(*target, v, env, strict);
      return v;
    }
    case ast::NodeKind::Member: {
      if (node.left && node.left->kind == ast::NodeKind::Super) {
        std::shared_ptr<Object> home;
        for (auto e = env; e; e = e->parent) {
          if (e->home_object) { home = e->home_object; break; }
        }
        if (!home) throw_error("TypeError", "super property access is not valid here");
        Value receiver = current_this(env);
        if (node.flag2 && receiver.is_nullish()) return Value::empty();
        PropertyKey key;
        if (node.computed) key = to_property_key(clean(eval_expression(*node.right, env)));
        else key = PropertyKey(node.text);
        auto proto = home->prototype;
        Value result = Value::undefined();
        for (auto cur = proto; cur; cur = cur->prototype) {
          Property prop;
          if (get_own_property(cur, key, prop)) {
            if (prop.accessor) {
              if (!prop.getter.is_nullish()) result = clean(call(prop.getter, receiver, {}));
            } else {
              result = prop.value;
            }
            return result;
          }
        }
        return result;
      }
      Value base = eval_expression(*node.left, env);
      if (base.is_empty()) return Value::empty();
      if (node.flag2 && base.is_nullish()) return Value::empty();
      if (base.is_nullish()) {
        throw_error("TypeError", std::string("Cannot read properties of ") +
                                      (base.is_undefined() ? "undefined" : "null"));
      }
      PropertyKey key;
      if (node.computed) key = to_property_key(clean(eval_expression(*node.right, env)));
      else key = PropertyKey(node.text);
      return get_property(base, key);
    }
    case ast::NodeKind::Call:
      return eval_call(node, env);
    case ast::NodeKind::New: {
      Value callee = clean(eval_expression(*node.left, env));
      std::vector<Value> args;
      for (auto& a : node.list) {
        if (a && a->kind == ast::NodeKind::Spread) {
          auto items = collect_iterable(clean(eval_expression(*a->left, env)));
          args.insert(args.end(), items.begin(), items.end());
        } else {
          args.push_back(clean(eval_expression(*a, env)));
        }
      }
      return construct(callee, args);
    }
    case ast::NodeKind::Yield:
      throw_error("SyntaxError", "yield is only valid inside a generator function");
    case ast::NodeKind::Await: {
      Value v = clean(eval_expression(*node.left, env));
      if (v.is_object() && v.obj()->kind == ObjectKind::Promise) {
        if (v.obj()->promise_state == 2) throw_value(v.obj()->promise_value);
        if (v.obj()->promise_state == 1) return v.obj()->promise_value;
        return Value::undefined();
      }
      return v;
    }
    default:
      throw_error("SyntaxError", "Unsupported expression");
  }
}



Value Runtime::Impl::eval_program(const std::shared_ptr<ast::Program>& program) {
  had_error = false;
  last_error.clear();
  if (!program || !program->body) {
    had_error = true;
    last_error = "SyntaxError: empty program";
    return Value::undefined();
  }
  // Nested evaluation (a host function calling eval/invoke while script is
  // running) shares the outer call depth and execution budget.
  if (depth == 0) {
    stats.steps = 0;
    last_regex_steps = 0;
    if (config.time_limit_ms != 0) {
      const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
      deadline_ms = static_cast<uint64_t>(now) + config.time_limit_ms;
    } else {
      deadline_ms = 0;
    }
  }
  auto saved_program = active_program;
  active_program = program;
  global_env->strict = program->strict;
  hoist_block_lexical(*program->body, global_env);
  hoist_declarations(*program->body, global_env, true);
  Value result = Value::undefined();
  try {
    Completion c = eval_block_statements(*program->body, global_env);
    result = c.value.is_empty() ? Value::undefined() : clean(c.value);
    while (!microtasks.empty()) {
      std::vector<std::function<void()>> batch;
      batch.swap(microtasks);
      for (auto& task : batch) {
        tick(1);
        task();
      }
    }
  } catch (const ThrowException& e) {
    had_error = true;
    last_error = "Uncaught " + safe_describe(e.value);
    result = Value::undefined();
  } catch (const SandboxAbort& e) {
    had_error = true;
    last_error = e.message;
    result = Value::undefined();
  } catch (const std::exception& e) {
    had_error = true;
    last_error = std::string("InternalError: ") + e.what();
    result = Value::undefined();
  }
  active_program = saved_program;
  return result;
}

Runtime::Runtime(Config config) {
  impl_ = std::make_unique<Impl>();
  impl_->setup();
  impl_->config = config;
  impl_->rng.seed(config.random_seed);
  impl_->stats = Stats{};
  impl_->had_error = false;
  impl_->last_error.clear();
}

Runtime::~Runtime() = default;

bool Runtime::define_global_function(const std::string& name, uint32_t arity,
                                     HostFunction::Callback cb, std::string* err) {
  if (name.empty()) {
    if (err) *err = "function name is empty";
    return false;
  }
  if (!cb) {
    if (err) *err = "function callback is empty";
    return false;
  }
  auto native = impl_->new_native(name, arity,
                                 [cb](Impl& rt, const Value&, const std::vector<Value>& args,
                                      bool) -> Value {
      Value result = Value::undefined();
      std::string herr;
      bool ok = false;
      try {
        ok = cb(args, result, herr);
      } catch (const std::exception& e) {
        rt.throw_error("Error", e.what());
      } catch (const ThrowException&) {
        throw;
      } catch (...) {
        rt.throw_error("Error", "host function failed");
      }
      if (!ok) rt.throw_error("Error", herr.empty() ? "host function failed" : herr);
      return result;
    }, false);
  impl_->define_data(impl_->global, PropertyKey(utf8_to_u16(name)), Value::object(native), true, true, true);
  return true;
}

bool Runtime::define_global_value(const std::string& name, Value value, std::string* err) {
  if (name.empty()) {
    if (err) *err = "global name is empty";
    return false;
  }
  impl_->define_data(impl_->global, PropertyKey(utf8_to_u16(name)), std::move(value), true, true, true);
  return true;
}

bool Runtime::define_global_method(const std::string& name, uint32_t arity,
                                   HostMethod::Callback cb, std::string* err) {
  if (name.empty()) {
    if (err) *err = "function name is empty";
    return false;
  }
  if (!cb) {
    if (err) *err = "function callback is empty";
    return false;
  }
  auto native = impl_->new_native(
      name, arity,
      [cb](Impl& rt, const Value& this_arg, const std::vector<Value>& args, bool) -> Value {
        Value result = Value::undefined();
        std::string herr;
        bool ok = false;
        try {
          ok = cb(this_arg, args, result, herr);
        } catch (const ThrowException&) {
          throw;
        } catch (const std::exception& e) {
          rt.throw_error("Error", e.what());
        } catch (...) {
          rt.throw_error("Error", "host function failed");
        }
        if (!ok) rt.throw_error("Error", herr.empty() ? "host function failed" : herr);
        return result;
      },
      false);
  impl_->define_data(impl_->global, PropertyKey(utf8_to_u16(name)), Value::object(native), true, true, true);
  return true;
}

Value Runtime::make_object() {
  return Value::object(impl_->new_object(ObjectKind::Ordinary, impl_->object_proto));
}

Value Runtime::make_array(std::vector<Value> elements) {
  return Value::object(impl_->new_array(std::move(elements)));
}

Value Runtime::make_function(const std::string& name, uint32_t arity, HostMethod::Callback cb) {
  if (!cb) {
    return make_function(name, arity, [](const Value&, const std::vector<Value>&, Value&,
                                         std::string& err) {
      err = "function callback is empty";
      return false;
    });
  }
  auto native = impl_->new_native(
      name, arity,
      [cb](Impl& rt, const Value& this_arg, const std::vector<Value>& args, bool) -> Value {
        Value result = Value::undefined();
        std::string herr;
        bool ok = false;
        try {
          ok = cb(this_arg, args, result, herr);
        } catch (const ThrowException&) {
          throw;
        } catch (const std::exception& e) {
          rt.throw_error("Error", e.what());
        } catch (...) {
          rt.throw_error("Error", "host function failed");
        }
        if (!ok) rt.throw_error("Error", herr.empty() ? "host function failed" : herr);
        return result;
      },
      false);
  return Value::object(native);
}

Value Runtime::make_error(const std::string& type, const std::string& message) {
  return impl_->make_error(type.c_str(), message);
}

bool Runtime::get_property(const Value& object, const std::string& name, Value& out) const {
  out = Value::undefined();
  try {
    out = impl_->get_property(object, PropertyKey(utf8_to_u16(name)));
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::set_property(const Value& object, const std::string& name, Value value) {
  if (!object.is_object()) return false;
  try {
    impl_->set_property(object, PropertyKey(utf8_to_u16(name)), value, false);
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::has_property(const Value& object, const std::string& name) const {
  try {
    return impl_->has_property(object, PropertyKey(utf8_to_u16(name)));
  } catch (...) {
    return false;
  }
}

bool Runtime::delete_property(const Value& object, const std::string& name) {
  if (!object.is_object()) return false;
  try {
    return impl_->delete_property(object, PropertyKey(utf8_to_u16(name)), false);
  } catch (...) {
    return false;
  }
}

bool Runtime::define_property(const Value& object, const std::string& name, Value value,
                              bool writable, bool enumerable, bool configurable) {
  if (!object.is_object() || !object.obj()) return false;
  try {
    impl_->define_data(object.obj(), PropertyKey(utf8_to_u16(name)), std::move(value),
                       writable, enumerable, configurable);
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::define_accessor(const Value& object, const std::string& name, Value getter,
                              Value setter, bool enumerable, bool configurable) {
  if (!object.is_object() || !object.obj()) return false;
  Property p;
  p.accessor = true;
  p.getter = getter.is_nullish() ? Value::undefined() : std::move(getter);
  p.setter = setter.is_nullish() ? Value::undefined() : std::move(setter);
  p.enumerable = enumerable;
  p.configurable = configurable;
  try {
    impl_->define_property(object.obj(), PropertyKey(utf8_to_u16(name)), std::move(p));
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::get_element(const Value& object, uint32_t index, Value& out) const {
  return get_property(object, std::to_string(index), out);
}

bool Runtime::set_element(const Value& object, uint32_t index, Value value) {
  if (!object.is_object()) return false;
  try {
    impl_->set_property(object, PropertyKey(utf8_to_u16(std::to_string(index))), value, false);
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::define_element(const Value& object, uint32_t index, Value value) {
  if (!object.is_object() || !object.obj()) return false;
  try {
    impl_->define_data(object.obj(), PropertyKey(utf8_to_u16(std::to_string(index))),
                       std::move(value), true, true, true);
    return true;
  } catch (...) {
    return false;
  }
}

bool Runtime::is_callable_value(const Value& value) const { return impl_->is_callable(value); }

bool Runtime::to_string(const Value& value, std::string& out, std::string& err) {
  out.clear();
  err.clear();
  try {
    out = u16_to_utf8(impl_->to_string(value));
    return true;
  } catch (const ThrowException& e) {
    err = "Uncaught " + safe_describe(e.value);
    return false;
  } catch (const SandboxAbort& e) {
    err = e.message;
    return false;
  } catch (const std::exception& e) {
    err = std::string("InternalError: ") + e.what();
    return false;
  } catch (...) {
    err = "InternalError: unknown failure";
    return false;
  }
}

bool Runtime::to_number(const Value& value, double& out, std::string& err) {
  out = 0.0;
  err.clear();
  try {
    out = impl_->to_number(value);
    return true;
  } catch (const ThrowException& e) {
    err = "Uncaught " + safe_describe(e.value);
    return false;
  } catch (const SandboxAbort& e) {
    err = e.message;
    return false;
  } catch (const std::exception& e) {
    err = std::string("InternalError: ") + e.what();
    return false;
  } catch (...) {
    err = "InternalError: unknown failure";
    return false;
  }
}

bool Runtime::to_boolean(const Value& value, bool& out) const {
  try {
    out = impl_->to_boolean(value);
    return true;
  } catch (...) {
    out = false;
    return false;
  }
}

bool Runtime::invoke(const Value& fn, const Value& this_arg, const std::vector<Value>& args,
                     Value& result, std::string& err) {
  result = Value::undefined();
  err.clear();
  if (!impl_->is_callable(fn)) {
    err = "TypeError: value is not a function";
    return false;
  }
  if (impl_->depth == 0) {
    impl_->stats.steps = 0;
    impl_->last_regex_steps = 0;
    if (impl_->config.time_limit_ms != 0) {
      const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(
                           std::chrono::steady_clock::now().time_since_epoch())
                           .count();
      impl_->deadline_ms = static_cast<uint64_t>(now) + impl_->config.time_limit_ms;
    } else {
      impl_->deadline_ms = 0;
    }
  }
  try {
    result = clean(impl_->call(fn, this_arg, args));
    while (!impl_->microtasks.empty()) {
      std::vector<std::function<void()>> batch;
      batch.swap(impl_->microtasks);
      for (auto& task : batch) {
        impl_->tick(1);
        task();
      }
    }
    return true;
  } catch (const SandboxAbort& e) {
    err = e.message;
    result = Value::undefined();
    return false;
  } catch (const ThrowException& e) {
    err = "Uncaught " + safe_describe(e.value);
    result = Value::undefined();
    return false;
  } catch (const std::exception& e) {
    err = std::string("InternalError: ") + e.what();
    result = Value::undefined();
    return false;
  } catch (...) {
    err = "InternalError: unknown failure";
    result = Value::undefined();
    return false;
  }
}

bool Runtime::drain_microtasks(std::string& err) {
  err.clear();
  try {
    while (!impl_->microtasks.empty()) {
      std::vector<std::function<void()>> batch;
      batch.swap(impl_->microtasks);
      for (auto& task : batch) {
        impl_->tick(1);
        task();
      }
    }
    return true;
  } catch (const SandboxAbort& e) {
    err = e.message;
    return false;
  } catch (const ThrowException& e) {
    err = "Uncaught " + safe_describe(e.value);
    return false;
  } catch (const std::exception& e) {
    err = std::string("InternalError: ") + e.what();
    return false;
  } catch (...) {
    err = "InternalError: unknown failure";
    return false;
  }
}

bool Runtime::eval_parsed(const std::shared_ptr<ast::Program>& program, Value& result,
                          std::string& err) {
  result = Value::undefined();
  err.clear();
  try {
    result = impl_->eval_program(program);
    if (impl_->had_error) {
      err = impl_->last_error;
      result = Value::undefined();
      return false;
    }
    return true;
  } catch (const SandboxAbort& e) {
    err = e.message;
    result = Value::undefined();
    return false;
  } catch (const ThrowException& e) {
    err = "Uncaught " + safe_describe(e.value);
    result = Value::undefined();
    return false;
  } catch (const std::exception& e) {
    err = std::string("InternalError: ") + e.what();
    result = Value::undefined();
    return false;
  } catch (...) {
    err = "InternalError: unknown failure";
    result = Value::undefined();
    return false;
  }
}

bool Runtime::eval(std::string_view source, const std::string& filename, Value& result,
                   std::string& err) {
  result = Value::undefined();
  err.clear();
  std::shared_ptr<ast::Program> program;
  std::string perr;
  const std::u16string src = utf8_to_u16(source);
  const std::u16string fname = utf8_to_u16(filename);
  if (!ast::parse_program(src, fname, program, perr)) {
    err = perr;
    return false;
  }
  return eval_parsed(program, result, err);
}

bool Runtime::eval(std::string_view source, Value& result, std::string& err) {
  return eval(source, "<script>", result, err);
}

void Runtime::set_console_callback(std::function<void(const ConsoleEntry&)> cb) {
  impl_->console_cb = std::move(cb);
}

const std::vector<ConsoleEntry>& Runtime::console_output() const { return impl_->console; }

void Runtime::clear_console_output() { impl_->console.clear(); }

Value Runtime::global_object() const { return Value::object(impl_->global); }

const Config& Runtime::config() const { return impl_->config; }

void Runtime::set_config(const Config& config) {
  impl_->config = config;
  impl_->rng.seed(config.random_seed);
}

Stats Runtime::stats() const { return impl_->stats; }

uint64_t Runtime::regex_steps_last() const { return impl_->last_regex_steps; }

}  // namespace btui::js

