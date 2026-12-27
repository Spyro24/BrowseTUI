// Built-in ECMAScript objects and functions for the btui JS runtime.
#include "js/internal.hpp"

#include <algorithm>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace btui::js {
namespace {

using Args = std::vector<Value>;

[[maybe_unused]] Value make_undefined() { return Value::undefined(); }

void define_method(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, const char16_t* name,
                   uint32_t arity, NativeFn fn) {
  auto n = rt.new_native(u16_to_utf8(name), arity, std::move(fn), false);
  rt.define_data(obj, PropertyKey(name), Value::object(n), true, false, true);
}

void define_method_sym(Runtime::Impl& rt, const std::shared_ptr<Object>& obj,
                       const std::shared_ptr<SymbolData>& sym, uint32_t arity, NativeFn fn) {
  auto n = rt.new_native("", arity, std::move(fn), false);
  rt.define_data(obj, PropertyKey::from_symbol(sym), Value::object(n), true, false, true);
}

void define_getter(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, const char16_t* name,
                   NativeFn fn) {
  auto g = rt.new_native(std::string("get ") + u16_to_utf8(name), 0, std::move(fn), false);
  Property p;
  p.accessor = true;
  p.getter = Value::object(g);
  p.enumerable = false;
  p.configurable = true;
  rt.define_property(obj, PropertyKey(name), std::move(p));
}

void define_value(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, const char16_t* name,
                  Value v, bool writable = true, bool enumerable = false,
                  bool configurable = true) {
  rt.define_data(obj, PropertyKey(name), std::move(v), writable, enumerable, configurable);
}

std::shared_ptr<Object> setup_ctor(Runtime::Impl& rt, const char16_t* name, uint32_t arity,
                                   NativeFn fn, const std::shared_ptr<Object>& proto) {
  auto ctor = rt.new_native(u16_to_utf8(name), arity, std::move(fn), true);
  rt.define_data(proto, PropertyKey(u"constructor"), Value::object(ctor), true, false, true);
  rt.define_data(ctor, PropertyKey(u"prototype"), Value::object(proto), false, false, false);
  rt.define_data(rt.global, PropertyKey(name), Value::object(ctor), true, false, true);
  return ctor;
}

std::shared_ptr<Object> make_error_object(Runtime::Impl& rt, const std::shared_ptr<Object>& proto) {
  return rt.new_object(ObjectKind::Error, proto);
}

Value error_ctor(Runtime::Impl& rt, const Args& args, const std::shared_ptr<Object>& proto) {
  auto e = make_error_object(rt, proto);
  if (!args.empty() && !args[0].is_undefined()) {
    rt.define_data(e, PropertyKey(u"message"), rt.make_string(rt.to_string(args[0])), true, false, true);
  }
  return Value::object(e);
}

double to_integer_or_infinity(Runtime::Impl& rt, const Value& v) {
  const double n = rt.to_number(v);
  if (std::isnan(n) || n == 0.0) return 0.0;
  if (std::isinf(n)) return n;
  return std::trunc(n);
}

double to_length_num(Runtime::Impl& rt, const Value& v) {
  const double n = to_integer_or_infinity(rt, v);
  if (n <= 0) return 0.0;
  return std::min(n, 9007199254740991.0);
}

[[maybe_unused]] uint64_t to_index_arg(Runtime::Impl& rt, const Value& v, double fallback, double len) {
  double n = to_integer_or_infinity(rt, v);
  if (n < 0) n = std::max(0.0, len + n);
  if (n > len) n = len;
  (void)fallback;
  return static_cast<uint64_t>(std::min(n, static_cast<double>(len)));
}

double to_integer_arg(Runtime::Impl& rt, const Value& v, double fallback) {
  if (v.is_undefined()) return fallback;
  return to_integer_or_infinity(rt, v);
}

bool is_array_value(const Value& v) {
  return v.is_object() && v.obj()->kind == ObjectKind::Array;
}

Value get_elem(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, uint64_t idx) {
  return rt.get_property(Value::object(obj), PropertyKey(rt.number_to_string(static_cast<double>(idx))));
}

bool has_elem(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, uint64_t idx) {
  return rt.has_property(Value::object(obj), PropertyKey(rt.number_to_string(static_cast<double>(idx))));
}

void set_elem(Runtime::Impl& rt, const std::shared_ptr<Object>& obj, uint64_t idx, const Value& v) {
  rt.set_property(Value::object(obj), PropertyKey(rt.number_to_string(static_cast<double>(idx))), v, true);
}

[[maybe_unused]] std::u16string key_string(Runtime::Impl& rt, const Value& v) {
  return rt.to_string(v);
}

[[maybe_unused]] std::shared_ptr<Object> make_iterator(Runtime::Impl& rt, std::shared_ptr<Object> target, int kind,
                                      const std::shared_ptr<Object>& proto) {
  auto it = rt.new_object(ObjectKind::Iterator, proto);
  it->iter_target = std::move(target);
  it->iter_kind = kind;
  it->iter_index = 0;
  return it;
}

Value iterator_result(Runtime::Impl& rt, const Value& value, bool done) {
  auto res = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
  rt.define_data(res, PropertyKey(u"value"), value, true, true, true);
  rt.define_data(res, PropertyKey(u"done"), Value::boolean(done), true, true, true);
  return Value::object(res);
}

Value iterator_next_impl(Runtime::Impl& rt, const Value& this_arg) {
  if (!this_arg.is_object() || this_arg.obj()->kind != ObjectKind::Iterator) {
    rt.throw_error("TypeError", "Iterator next called on incompatible receiver");
  }
  auto it = this_arg.obj();
  if (it->iter_target) {
    auto tgt = it->iter_target;
    if (tgt->kind == ObjectKind::Array) {
      const double len_d = to_length_num(rt, rt.get_property(Value::object(tgt), PropertyKey(u"length")));
      const uint64_t len = static_cast<uint64_t>(len_d);
      if (it->iter_index >= len) {
        it->iter_done = true;
        return iterator_result(rt, Value::undefined(), true);
      }
      const uint64_t idx = it->iter_index++;
      const uint64_t limit = it->iter_index;
      (void)limit;
      if (it->iter_kind == 1) {
        return iterator_result(rt, Value::number(static_cast<double>(idx)), false);
      }
      Value v = get_elem(rt, tgt, idx);
      if (it->iter_kind == 2) {
        auto pair = rt.new_array({Value::number(static_cast<double>(idx)), v});
        return iterator_result(rt, Value::object(pair), false);
      }
      return iterator_result(rt, v, false);
    }
    if (tgt->kind == ObjectKind::Map || tgt->kind == ObjectKind::Set) {
      if (it->iter_index >= tgt->map_entries.size()) {
        it->iter_done = true;
        return iterator_result(rt, Value::undefined(), true);
      }
      const auto& entry = tgt->map_entries[it->iter_index++];
      if (it->iter_kind == 1) return iterator_result(rt, entry.first, false);
      if (it->iter_kind == 2) {
        auto pair = rt.new_array({entry.first, tgt->kind == ObjectKind::Map ? entry.second : entry.first});
        return iterator_result(rt, Value::object(pair), false);
      }
      return iterator_result(rt, tgt->kind == ObjectKind::Map ? entry.second : entry.first, false);
    }
    const double len_d = to_length_num(rt, rt.get_property(Value::object(tgt), PropertyKey(u"length")));
    const uint64_t len = static_cast<uint64_t>(len_d);
    if (it->iter_index >= len) {
      it->iter_done = true;
      return iterator_result(rt, Value::undefined(), true);
    }
    const uint64_t idx = it->iter_index++;
    if (it->iter_kind == 1) return iterator_result(rt, Value::number(static_cast<double>(idx)), false);
    Value v = get_elem(rt, tgt, idx);
    if (it->iter_kind == 2) {
      auto pair = rt.new_array({Value::number(static_cast<double>(idx)), v});
      return iterator_result(rt, Value::object(pair), false);
    }
    return iterator_result(rt, v, false);
  }
  if (it->iter_index >= it->iter_items.size()) {
    it->iter_done = true;
    return iterator_result(rt, Value::undefined(), true);
  }
  Value v = it->iter_items[it->iter_index++];
  if (it->iter_kind == 2) {
    auto pair = rt.new_array({rt.make_string(rt.number_to_string(static_cast<double>(it->iter_index - 1))), v});
    return iterator_result(rt, Value::object(pair), false);
  }
  return iterator_result(rt, v, false);
}

std::shared_ptr<Object> string_iterator(Runtime::Impl& rt, const std::u16string& s) {
  auto it = rt.new_object(ObjectKind::Iterator, rt.string_iter_proto);
  size_t i = 0;
  while (i < s.size()) {
    const char16_t c = s[i];
    if (c >= 0xD800 && c <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
      it->iter_items.push_back(rt.make_string(s.substr(i, 2)));
      i += 2;
    } else {
      it->iter_items.push_back(rt.make_string(s.substr(i, 1)));
      ++i;
    }
  }
  it->iter_kind = 0;
  return it;
}

std::u16string string_this(Runtime::Impl& rt, const Value& v) {
  if (v.is_nullish()) {
    rt.throw_error("TypeError", "String.prototype method called on null or undefined");
  }
  return rt.to_string(v);
}

double number_this(Runtime::Impl& rt, const Value& v) {
  if (v.is_number()) return v.number();
  if (v.is_object() && v.obj()->primitive.is_number()) return v.obj()->primitive.number();
  rt.throw_error("TypeError", "Number.prototype method called on incompatible receiver");
}

Value make_string_wrapper(Runtime::Impl& rt, const Value& v) {
  auto o = rt.new_object(ObjectKind::Ordinary, rt.string_proto);
  o->primitive = v;
  return Value::object(o);
}

Value string_ctor(Runtime::Impl& rt, const Args& args, bool construct) {
  std::u16string s;
  if (!args.empty()) {
    if (args[0].is_symbol()) {
      auto sym = args[0].symbol();
      s = u"Symbol(";
      if (sym && sym->has_description) s += sym->description;
      s += u")";
    } else {
      s = rt.to_string(args[0]);
    }
  }
  Value v = rt.make_string(std::move(s));
  if (construct) return make_string_wrapper(rt, v);
  return v;
}

Value number_ctor(Runtime::Impl& rt, const Args& args, bool construct) {
  const double n = args.empty() ? 0.0 : rt.to_number(args[0]);
  Value v = Value::number(n);
  if (construct) {
    auto o = rt.new_object(ObjectKind::Ordinary, rt.number_proto);
    o->primitive = v;
    return Value::object(o);
  }
  return v;
}

Value boolean_ctor(Runtime::Impl& rt, const Args& args, bool construct) {
  Value v = Value::boolean(!args.empty() && rt.to_boolean(args[0]));
  if (construct) {
    auto o = rt.new_object(ObjectKind::Ordinary, rt.boolean_proto);
    o->primitive = v;
    return Value::object(o);
  }
  return v;
}

struct ArrayIterState {
  std::vector<Value> values;
  std::vector<bool> present;
};

ArrayIterState collect_array_like(Runtime::Impl& rt, const std::shared_ptr<Object>& obj,
                                  uint64_t len) {
  ArrayIterState st;
  if (len > 100000000ull) rt.abort_sandbox("heap limit exceeded");
  st.values.resize(static_cast<size_t>(len));
  st.present.assign(static_cast<size_t>(len), false);
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    if (has_elem(rt, obj, i)) {
      st.values[static_cast<size_t>(i)] = get_elem(rt, obj, i);
      st.present[static_cast<size_t>(i)] = true;
    }
  }
  return st;
}

std::shared_ptr<Object> new_array_from_state(Runtime::Impl& rt, const ArrayIterState& st) {
  std::vector<Value> elems(static_cast<size_t>(st.values.size()));
  for (size_t i = 0; i < st.values.size(); ++i) {
    elems[i] = st.present[i] ? st.values[i] : Value::empty();
  }
  return rt.new_array(std::move(elems));
}

std::u16string apply_replace_string(Runtime::Impl& rt, const std::u16string& repl,
                                    const std::u16string& matched, size_t match_start,
                                    const std::u16string& whole,
                                    const std::vector<std::u16string>& captures,
                                    const std::vector<bool>& capture_matched) {
  (void)rt;
  std::u16string out;
  for (size_t i = 0; i < repl.size(); ++i) {
    if (repl[i] != u'$' || i + 1 >= repl.size()) {
      out.push_back(repl[i]);
      continue;
    }
    const char16_t n = repl[i + 1];
    if (n == u'$') { out.push_back(u'$'); ++i; }
    else if (n == u'&') { out += matched; ++i; }
    else if (n == u'`') { out += whole.substr(0, match_start); ++i; }
    else if (n == u'\'') { out += whole.substr(match_start + matched.size()); ++i; }
    else if (n >= u'0' && n <= u'9') {
      size_t num_len = 1;
      int idx = static_cast<int>(n - u'0');
      if (i + 2 < repl.size() && repl[i + 2] >= u'0' && repl[i + 2] <= u'9') {
        const int two = idx * 10 + static_cast<int>(repl[i + 2] - u'0');
        if (two >= 1 && static_cast<size_t>(two) < captures.size()) {
          idx = two;
          num_len = 2;
        }
      }
      if (idx == 0) {
        out += matched;
      } else if (static_cast<size_t>(idx) < captures.size()) {
        if (idx < static_cast<int>(capture_matched.size()) && !capture_matched[static_cast<size_t>(idx)]) {
          // unmatched group expands to empty
        } else {
          out += captures[static_cast<size_t>(idx)];
        }
      } else {
        out.push_back(u'$');
        out.push_back(n);
        num_len = 1;
      }
      i += num_len;
    } else {
      out.push_back(u'$');
    }
  }
  return out;
}

std::u16string to_replacement(Runtime::Impl& rt, const Value& replacer,
                              const std::u16string& matched, size_t match_start,
                              const std::vector<std::u16string>& captures,
                              const std::vector<bool>& capture_matched,
                              const std::u16string& whole) {
  if (rt.is_callable(replacer)) {
    Args args;
    args.push_back(rt.make_string(matched));
    for (size_t i = 1; i < captures.size(); ++i) {
      if (i < capture_matched.size() && !capture_matched[i]) args.push_back(Value::undefined());
      else args.push_back(rt.make_string(captures[i]));
    }
    args.push_back(Value::number(static_cast<double>(match_start)));
    args.push_back(rt.make_string(whole));
    return rt.to_string(rt.call(replacer, Value::undefined(), args));
  }
  return apply_replace_string(rt, rt.to_string(replacer), matched, match_start, whole, captures,
                              capture_matched);
}

std::u16string string_replace_regexp(Runtime::Impl& rt, const std::shared_ptr<Object>& re,
                                     const std::u16string& input, const Value& replacer,
                                     bool all) {
  std::u16string out;
  size_t last = 0;
  size_t count = 0;
  rt.set_property(Value::object(re), PropertyKey(u"lastIndex"), Value::number(0.0), true);
  for (;;) {
    std::vector<std::u16string> captures;
    std::vector<bool> matched_flags;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, input, captures, ms, me, idx, &matched_flags)) break;
    if (ms < last) break;
    out += input.substr(last, ms - last);
    out += to_replacement(rt, replacer, captures[0], ms, captures, matched_flags, input);
    last = me;
    ++count;
    bool global = false;
    for (char16_t f : re->regex_flags) if (f == u'g') global = true;
    if (!all || !global) break;
    if (me == ms) {
      if (ms >= input.size()) break;
      out.push_back(input[ms]);
      last = ms + 1;
      rt.set_property(Value::object(re), PropertyKey(u"lastIndex"),
                      Value::number(static_cast<double>(ms + 1)), true);
    }
    if (count > input.size() + 1) break;
  }
  if (last <= input.size()) out += input.substr(last);
  return out;
}

}  // namespace


// Helper: error constructors, Object, Function, Array built-ins.
namespace {

[[maybe_unused]] bool is_array_index_name(const std::u16string& s, uint32_t& out) {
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

double to_int32_d(double d) {
  if (!std::isfinite(d) || d == 0.0) return 0.0;
  const double t = std::trunc(d);
  const double m = std::fmod(t, 4294967296.0);
  return m < 0 ? m + 4294967296.0 : m;
}

int32_t to_i32(Runtime::Impl& rt, const Value& v) {
  const double m = to_int32_d(rt.to_number(v));
  if (m >= 2147483648.0) return static_cast<int32_t>(m - 4294967296.0);
  return static_cast<int32_t>(m);
}

uint32_t to_u32(Runtime::Impl& rt, const Value& v) {
  return static_cast<uint32_t>(to_int32_d(rt.to_number(v)));
}

std::u16string trim_ws(const std::u16string& s) {
  auto ws = [](char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == u'\v' || c == u'\f' ||
           c == 0x00A0 || c == 0xFEFF || c == 0x2028 || c == 0x2029;
  };
  size_t a = 0, b = s.size();
  while (a < b && ws(s[a])) ++a;
  while (b > a && ws(s[b - 1])) --b;
  return s.substr(a, b - a);
}

Value throw_type(Runtime::Impl& rt, const char* msg) {
  rt.throw_error("TypeError", msg);
}

std::shared_ptr<Object> create_iterator_object(Runtime::Impl& rt, std::shared_ptr<Object> target,
                                               int kind, const std::shared_ptr<Object>& proto) {
  auto it = rt.new_object(ObjectKind::Iterator, proto);
  it->iter_target = std::move(target);
  it->iter_kind = kind;
  it->iter_index = 0;
  return it;
}

[[maybe_unused]] Value make_iterator_result(Runtime::Impl& rt, const Value& v, bool done) {
  return iterator_result(rt, v, done);
}

// ---- Object ----

Value object_ctor(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || args[0].is_nullish()) {
    return Value::object(rt.new_object(ObjectKind::Ordinary, rt.object_proto));
  }
  if (args[0].is_object()) return args[0];
  return Value::object(rt.to_object(args[0]));
}

Value object_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (this_arg.is_undefined()) return rt.make_string(u"[object Undefined]");
  if (this_arg.is_null()) return rt.make_string(u"[object Null]");
  if (this_arg.is_object()) {
    auto o = this_arg.obj();
    Value tag = rt.get_property(this_arg, PropertyKey::from_symbol(rt.sym_to_string_tag));
    if (tag.is_string()) return rt.make_string(u"[object " + tag.str() + u"]");
    const char16_t* name = u"Object";
    switch (o->kind) {
      case ObjectKind::Array: name = u"Array"; break;
      case ObjectKind::Function:
      case ObjectKind::NativeFunction: name = u"Function"; break;
      case ObjectKind::Error: name = u"Error"; break;
      case ObjectKind::Map: name = u"Map"; break;
      case ObjectKind::Set: name = u"Set"; break;
      case ObjectKind::WeakMap: name = u"WeakMap"; break;
      case ObjectKind::WeakSet: name = u"WeakSet"; break;
      case ObjectKind::RegExp: name = u"RegExp"; break;
      case ObjectKind::Promise: name = u"Promise"; break;
      default: {
        if (o->primitive.is_string()) name = u"String";
        else if (o->primitive.is_number()) name = u"Number";
        else if (o->primitive.is_boolean()) name = u"Boolean";
        else if (o->primitive.is_symbol()) name = u"Symbol";
        break;
      }
    }
    return rt.make_string(std::u16string(u"[object ") + name + u"]");
  }
  return rt.make_string(u"[object Object]");
}

Value object_proto_value_of(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return Value::object(rt.to_object(this_arg));
}

Value object_proto_has_own(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = rt.to_object(this_arg);
  PropertyKey key = rt.to_property_key(args.empty() ? Value::undefined() : args[0]);
  Property p;
  return Value::boolean(rt.get_own_property(o, key, p));
}

Value object_proto_is_proto_of(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) return Value::boolean(false);
  auto target = rt.to_object(this_arg);
  for (auto cur = args[0].obj()->prototype; cur; cur = cur->prototype) {
    if (cur == target) return Value::boolean(true);
  }
  return Value::boolean(false);
}

Value object_proto_prop_is_enum(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = rt.to_object(this_arg);
  PropertyKey key = rt.to_property_key(args.empty() ? Value::undefined() : args[0]);
  Property p;
  if (!rt.get_own_property(o, key, p)) return Value::boolean(false);
  return Value::boolean(p.enumerable);
}

Value object_proto_to_locale(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  Value to_str = rt.get_property(this_arg, PropertyKey(u"toString"));
  return rt.call(to_str, this_arg, {});
}

Value object_keys_common(Runtime::Impl& rt, const Value& arg, int mode) {
  auto o = rt.to_object(arg);
  std::vector<Value> out;
  for (const auto& k : rt.own_enumerable_keys(o)) {
    if (k.is_symbol()) continue;
    Value key_val = rt.make_string(k.name);
    if (mode == 0) out.push_back(key_val);
    else if (mode == 1) out.push_back(rt.get_property(Value::object(o), k));
    else {
      auto pair = rt.new_array({key_val, rt.get_property(Value::object(o), k)});
      out.push_back(Value::object(pair));
    }
  }
  return Value::object(rt.new_array(std::move(out)));
}

Value object_keys(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty()) throw_type(rt, "Cannot convert undefined or null to object");
  return object_keys_common(rt, args[0], 0);
}
Value object_values(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty()) throw_type(rt, "Cannot convert undefined or null to object");
  return object_keys_common(rt, args[0], 1);
}
Value object_entries(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty()) throw_type(rt, "Cannot convert undefined or null to object");
  return object_keys_common(rt, args[0], 2);
}

Value object_assign(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || args[0].is_nullish()) throw_type(rt, "Cannot convert undefined or null to object");
  auto target = rt.to_object(args[0]);
  for (size_t i = 1; i < args.size(); ++i) {
    if (args[i].is_nullish()) continue;
    auto src = rt.to_object(args[i]);
    for (const auto& k : rt.own_enumerable_keys(src)) {
      Value v = rt.get_property(Value::object(src), k);
      rt.set_property(Value::object(target), k, v, true);
    }
  }
  return Value::object(target);
}

Value object_create(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  Value proto_v = args.empty() ? Value::undefined() : args[0];
  if (!proto_v.is_null() && !proto_v.is_object()) throw_type(rt, "Object prototype may only be an Object or null");
  auto o = rt.new_object(ObjectKind::Ordinary, proto_v.is_object() ? proto_v.obj() : nullptr);
  if (args.size() > 1 && !args[1].is_undefined()) {
    // Apply property descriptors.
    auto props = rt.to_object(args[1]);
    for (const auto& k : rt.own_enumerable_keys(props)) {
      Value desc = rt.get_property(Value::object(props), k);
      if (!desc.is_object()) throw_type(rt, "Property description must be an object");
      Property p;
      const bool is_acc = rt.has_property(desc, PropertyKey(u"get")) || rt.has_property(desc, PropertyKey(u"set"));
      if (is_acc) {
        p.accessor = true;
        p.getter = rt.get_property(desc, PropertyKey(u"get"));
        p.setter = rt.get_property(desc, PropertyKey(u"set"));
      } else {
        p.accessor = false;
        p.value = rt.has_property(desc, PropertyKey(u"value")) ? rt.get_property(desc, PropertyKey(u"value")) : Value::undefined();
        Value w = rt.get_property(desc, PropertyKey(u"writable"));
        p.writable = rt.to_boolean(w);
      }
      Value en = rt.get_property(desc, PropertyKey(u"enumerable"));
      Value co = rt.get_property(desc, PropertyKey(u"configurable"));
      p.enumerable = rt.to_boolean(en);
      p.configurable = rt.to_boolean(co);
      rt.define_property(o, k, std::move(p));
    }
  }
  return Value::object(o);
}

std::shared_ptr<Object> descriptor_from_property(Runtime::Impl& rt, const PropertyKey& key, const Property& p) {
  (void)key;
  auto d = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
  if (p.accessor) {
    define_value(rt, d, u"get", p.getter, true, true, true);
    define_value(rt, d, u"set", p.setter, true, true, true);
  } else {
    define_value(rt, d, u"value", p.value, true, true, true);
    define_value(rt, d, u"writable", Value::boolean(p.writable), true, true, true);
  }
  define_value(rt, d, u"enumerable", Value::boolean(p.enumerable), true, true, true);
  define_value(rt, d, u"configurable", Value::boolean(p.configurable), true, true, true);
  return d;
}

// Returns Pending sentinel in prop_info; helper for defineProperty.
void apply_descriptor(Runtime::Impl& rt, const std::shared_ptr<Object>& o, const PropertyKey& key,
                      const Value& desc, bool throw_on_error) {
  if (!desc.is_object()) {
    if (throw_on_error) throw_type(rt, "Property description must be an object");
    return;
  }
  auto dobj = desc.obj();
  const bool has_get = rt.has_property(desc, PropertyKey(u"get"));
  const bool has_set = rt.has_property(desc, PropertyKey(u"set"));
  const bool has_value = rt.has_property(desc, PropertyKey(u"value"));
  const bool has_writable = rt.has_property(desc, PropertyKey(u"writable"));
  if ((has_get || has_set) && (has_value || has_writable)) {
    throw_type(rt, "Invalid property descriptor. Cannot both specify accessors and a value or writable attribute");
  }
  Property cur;
  const bool exists = rt.get_own_property(o, key, cur);
  Property p;
  if (exists) p = cur;
  if (has_get || has_set) {
    if (!exists || !p.accessor) {
      p = Property{};
      p.accessor = true;
      p.getter = Value::undefined();
      p.setter = Value::undefined();
      p.enumerable = false;
      p.configurable = false;
    }
    if (has_get) p.getter = rt.get_property(desc, PropertyKey(u"get"));
    if (has_set) p.setter = rt.get_property(desc, PropertyKey(u"set"));
    if (!rt.is_callable(p.getter) && !p.getter.is_undefined()) throw_type(rt, "Getter must be a function");
    if (!rt.is_callable(p.setter) && !p.setter.is_undefined()) throw_type(rt, "Setter must be a function");
  } else if (has_value || has_writable) {
    if (!exists || p.accessor) {
      p = Property{};
      p.accessor = false;
      p.value = Value::undefined();
    }
    if (has_value) p.value = rt.get_property(desc, PropertyKey(u"value"));
    if (has_writable) p.writable = rt.to_boolean(rt.get_property(desc, PropertyKey(u"writable")));
  } else {
    if (!exists) {
      p = Property{};
      p.value = Value::undefined();
      p.writable = false;
      p.enumerable = false;
      p.configurable = false;
    }
  }
  if (rt.has_property(desc, PropertyKey(u"enumerable"))) p.enumerable = rt.to_boolean(rt.get_property(desc, PropertyKey(u"enumerable")));
  if (rt.has_property(desc, PropertyKey(u"configurable"))) p.configurable = rt.to_boolean(rt.get_property(desc, PropertyKey(u"configurable")));
  (void)dobj;
  if (!exists && !o->extensible) {
    if (throw_on_error) throw_type(rt, "Cannot define property, object is not extensible");
    return;
  }
  rt.define_property(o, key, std::move(p));
}

Value object_define_property(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) throw_type(rt, "Object.defineProperty called on non-object");
  if (args.size() < 3) throw_type(rt, "Property description must be an object");
  PropertyKey key = rt.to_property_key(args[1]);
  apply_descriptor(rt, args[0].obj(), key, args[2], true);
  return args[0];
}

Value object_define_properties(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) throw_type(rt, "Object.defineProperties called on non-object");
  if (args.size() < 2) throw_type(rt, "Property description must be an object");
  auto props = rt.to_object(args[1]);
  for (const auto& k : rt.own_enumerable_keys(props)) {
    apply_descriptor(rt, args[0].obj(), k, rt.get_property(Value::object(props), k), true);
  }
  return args[0];
}

Value object_get_own_prop_desc(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto o = rt.to_object(args.empty() ? Value::undefined() : args[0]);
  PropertyKey key = rt.to_property_key(args.size() > 1 ? args[1] : Value::undefined());
  Property p;
  if (!rt.get_own_property(o, key, p)) return Value::undefined();
  return Value::object(descriptor_from_property(rt, key, p));
}

Value object_get_own_prop_descs(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto o = rt.to_object(args.empty() ? Value::undefined() : args[0]);
  auto out = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
  for (const auto& k : rt.own_keys(o)) {
    Property p;
    if (rt.get_own_property(o, k, p)) {
      rt.define_data(out, k, Value::object(descriptor_from_property(rt, k, p)), true, true, true);
    }
  }
  return Value::object(out);
}

Value object_get_own_prop_names(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto o = rt.to_object(args.empty() ? Value::undefined() : args[0]);
  std::vector<Value> out;
  for (const auto& k : rt.own_keys(o)) {
    if (!k.is_symbol()) out.push_back(rt.make_string(k.name));
  }
  return Value::object(rt.new_array(std::move(out)));
}

Value object_get_own_prop_symbols(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto o = rt.to_object(args.empty() ? Value::undefined() : args[0]);
  std::vector<Value> out;
  for (const auto& k : rt.own_keys(o)) {
    if (k.is_symbol()) out.push_back(Value::symbol(k.sym));
  }
  return Value::object(rt.new_array(std::move(out)));
}

Value object_get_prototype_of(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto o = rt.to_object(args.empty() ? Value::undefined() : args[0]);
  if (!o->prototype) return Value::null();
  return Value::object(o->prototype);
}

Value object_set_prototype_of(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) throw_type(rt, "Object.setPrototypeOf called on null or undefined");
  Value proto = args.size() > 1 ? args[1] : Value::undefined();
  if (!proto.is_null() && !proto.is_object()) throw_type(rt, "Object prototype may only be an Object or null");
  if (!args[0].obj()->extensible && args[0].obj()->prototype != (proto.is_object() ? proto.obj() : nullptr)) {
    throw_type(rt, "Object is not extensible");
  }
  args[0].obj()->prototype = proto.is_object() ? proto.obj() : nullptr;
  return args[0];
}

Value object_freeze(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_object()) return args.empty() ? Value::undefined() : args[0];
  auto o = args[0].obj();
  o->frozen = true;
  o->sealed = true;
  o->extensible = false;
  return args[0];
}
Value object_seal(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_object()) return args.empty() ? Value::undefined() : args[0];
  auto o = args[0].obj();
  o->sealed = true;
  o->extensible = false;
  return args[0];
}
Value object_prevent_ext(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_object()) return args.empty() ? Value::undefined() : args[0];
  args[0].obj()->extensible = false;
  return args[0];
}
Value object_is_frozen(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) return Value::boolean(true);
  auto o = args[0].obj();
  if (!o->frozen) {
    if (o->extensible) return Value::boolean(false);
    for (const auto& k : o->order) {
      auto it = o->props.find(k);
      if (it == o->props.end()) continue;
      if (it->second.configurable) return Value::boolean(false);
      if (!it->second.accessor && it->second.writable) return Value::boolean(false);
    }
    if (o->kind == ObjectKind::Array) {
      for (const auto& e : o->elements) {
        if (e.is_empty()) continue;
        Property p;
        if (rt.get_own_property(o, PropertyKey(u"0"), p) && (p.writable || p.configurable)) return Value::boolean(false);
      }
    }
    return Value::boolean(false);
  }
  return Value::boolean(true);
}
Value object_is_sealed(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_object()) return Value::boolean(true);
  auto o = args[0].obj();
  if (o->sealed) return Value::boolean(true);
  if (o->extensible) return Value::boolean(false);
  for (const auto& k : o->order) {
    auto it = o->props.find(k);
    if (it != o->props.end() && it->second.configurable) return Value::boolean(false);
  }
  return Value::boolean(false);
}
Value object_is_extensible(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_object()) return Value::boolean(false);
  return Value::boolean(args[0].obj()->extensible);
}
Value object_is(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const Value a = args.size() > 0 ? args[0] : Value::undefined();
  const Value b = args.size() > 1 ? args[1] : Value::undefined();
  return Value::boolean(rt.same_value(a, b));
}
Value object_from_entries(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto out = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
  if (args.empty() || args[0].is_nullish()) throw_type(rt, "Cannot convert undefined or null to object");
  auto items = rt.collect_iterable(args[0]);
  for (auto& item : items) {
    if (!item.is_object()) throw_type(rt, "Iterator value is not an entry object");
    Value k = rt.get_property(item, PropertyKey(u"0"));
    Value v = rt.get_property(item, PropertyKey(u"1"));
    PropertyKey pk = rt.to_property_key(k);
    rt.define_data(out, pk, v, true, true, true);
  }
  return Value::object(out);
}
Value object_has_own(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty()) throw_type(rt, "Cannot convert undefined or null to object");
  auto o = rt.to_object(args[0]);
  PropertyKey key = rt.to_property_key(args.size() > 1 ? args[1] : Value::undefined());
  Property p;
  return Value::boolean(rt.get_own_property(o, key, p));
}

}  // namespace


// ---- Function ----

Value function_ctor(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (!rt.config.allow_eval) {
    rt.throw_error("EvalError", "Function constructor is disabled by the sandbox");
  }
  std::u16string params;
  std::u16string body;
  if (!args.empty()) {
    for (size_t i = 0; i + 1 < args.size(); ++i) {
      if (i) params += u",";
      params += rt.to_string(args[i]);
    }
    body = rt.to_string(args.back());
  }
  const std::u16string src = u"(function anonymous(" + params + u") {" + body + u"})";
  std::shared_ptr<ast::Program> prog;
  std::string perr;
  if (!ast::parse_program(src, u"anonymous", prog, perr)) {
    rt.throw_error("SyntaxError", perr);
  }
  auto env = rt.make_block_env(rt.global_env);
  env->strict = false;
  auto saved = rt.active_program;
  rt.active_program = prog;
  try {
    if (!prog || !prog->body || prog->body->list.empty() || !prog->body->list[0] ||
        prog->body->list[0]->kind != ast::NodeKind::ExprStmt || !prog->body->list[0]->left) {
      rt.throw_error("SyntaxError", "Invalid function body");
    }
    Value fn = rt.eval_expression(*prog->body->list[0]->left, env);
    rt.active_program = saved;
    return fn;
  } catch (...) {
    rt.active_program = saved;
    throw;
  }
}

Value function_proto_call(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (!rt.is_callable(this_arg)) throw_type(rt, "Function.prototype.call called on non-callable");
  Value this_binding = args.empty() ? Value::undefined() : args[0];
  Args rest;
  for (size_t i = 1; i < args.size(); ++i) rest.push_back(args[i]);
  return rt.call(this_arg, this_binding, rest);
}

Value function_proto_apply(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (!rt.is_callable(this_arg)) throw_type(rt, "Function.prototype.apply called on non-callable");
  Value this_binding = args.empty() ? Value::undefined() : args[0];
  Args rest;
  if (args.size() > 1 && !args[1].is_nullish()) {
    if (!args[1].is_object()) throw_type(rt, "CreateListFromArrayLike called on non-object");
    auto arr = args[1].obj();
    const uint64_t len = static_cast<uint64_t>(to_length_num(rt, rt.get_property(Value::object(arr), PropertyKey(u"length"))));
    for (uint64_t i = 0; i < len; ++i) {
      rt.tick();
      rest.push_back(get_elem(rt, arr, i));
    }
  }
  return rt.call(this_arg, this_binding, rest);
}

Value function_proto_bind(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (!rt.is_callable(this_arg)) throw_type(rt, "Function.prototype.bind called on non-callable");
  Value bound_this = args.empty() ? Value::undefined() : args[0];
  Args bound_args;
  for (size_t i = 1; i < args.size(); ++i) bound_args.push_back(args[i]);
  auto target = this_arg.obj();
  auto bound = rt.new_object(ObjectKind::NativeFunction, rt.function_proto);
  bound->callable = true;
  bound->is_constructor = target->is_constructor;
  bound->bound_target = target;
  bound->bound_this = bound_this;
  bound->bound_args = bound_args;
  Value len_v = rt.get_property(this_arg, PropertyKey(u"length"));
  double len = to_length_num(rt, len_v) - static_cast<double>(bound_args.size());
  if (len < 0 || std::isnan(len)) len = 0;
  rt.define_data(bound, PropertyKey(u"length"), Value::number(len), false, false, true);
  Value name_v = rt.get_property(this_arg, PropertyKey(u"name"));
  std::u16string name = name_v.is_string() ? name_v.str() : u"";
  rt.define_data(bound, PropertyKey(u"name"), rt.make_string(u"bound " + name), false, false, true);
  return Value::object(bound);
}

Value function_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (!rt.is_callable(this_arg)) throw_type(rt, "Function.prototype.toString requires that 'this' be a Function");
  Value name_v = rt.get_property(this_arg, PropertyKey(u"name"));
  std::u16string name = name_v.is_string() ? name_v.str() : u"";
  return rt.make_string(u"function " + name + u"() { [native code] }");
}

// ---- Array ----

uint64_t array_like_len(Runtime::Impl& rt, const std::shared_ptr<Object>& o) {
  if (o->kind == ObjectKind::Array) return static_cast<uint64_t>(o->elements.size());
  return static_cast<uint64_t>(to_length_num(rt, rt.get_property(Value::object(o), PropertyKey(u"length"))));
}

void set_array_len(Runtime::Impl& rt, const std::shared_ptr<Object>& o, uint64_t len) {
  rt.set_property(Value::object(o), PropertyKey(u"length"), Value::number(static_cast<double>(len)), true);
}

std::shared_ptr<Object> array_ctor_obj(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.size() == 1 && args[0].is_number()) {
    const double d = args[0].number();
    if (d < 0 || std::floor(d) != d || d > 4294967295.0 || std::isnan(d)) {
      rt.throw_error("RangeError", "Invalid array length");
    }
    const size_t n = static_cast<size_t>(d);
    auto o = rt.new_object(ObjectKind::Array, rt.array_proto);
    rt.account_alloc(static_cast<uint64_t>(n) * sizeof(Value));
    o->elements.resize(n, Value::empty());
    return o;
  }
  return rt.new_array(args);
}

Value array_ctor(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool construct) {
  return Value::object(array_ctor_obj(rt, this_arg, args, construct));
}

Value array_is_array(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  return Value::boolean(args.size() > 0 && is_array_value(args[0]));
}

Value array_of(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  (void)this_arg;
  return Value::object(rt.new_array(args));
}

Value array_from(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || args[0].is_nullish()) throw_type(rt, "Array.from requires an array-like object");
  Value map_fn = args.size() > 1 ? args[1] : Value::undefined();
  Value this_arg = args.size() > 2 ? args[2] : Value::undefined();
  const bool has_map = !map_fn.is_undefined();
  if (has_map && !rt.is_callable(map_fn)) throw_type(rt, "Array.from mapFn is not a function");
  std::vector<Value> out;
  Value iter_method = rt.get_property(args[0], PropertyKey::from_symbol(rt.sym_iterator));
  if (!iter_method.is_nullish()) {
    auto items = rt.collect_iterable(args[0]);
    for (size_t i = 0; i < items.size(); ++i) {
      rt.tick();
      Value v = items[i];
      if (has_map) v = rt.call(map_fn, this_arg, {v, Value::number(static_cast<double>(i))});
      out.push_back(v);
    }
  } else {
    auto o = rt.to_object(args[0]);
    const uint64_t len = array_like_len(rt, o);
    for (uint64_t i = 0; i < len; ++i) {
      rt.tick();
      Value v = get_elem(rt, o, i);
      if (has_map) v = rt.call(map_fn, this_arg, {v, Value::number(static_cast<double>(i))});
      out.push_back(v);
    }
  }
  return Value::object(rt.new_array(std::move(out)));
}

std::shared_ptr<Object> array_this_obj(Runtime::Impl& rt, const Value& this_arg) {
  return rt.to_object(this_arg);
}

Value array_push(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  uint64_t len = array_like_len(rt, o);
  for (size_t i = 0; i < args.size(); ++i) {
    rt.tick();
    set_elem(rt, o, len + i, args[i]);
  }
  const uint64_t new_len = len + args.size();
  if (o->kind != ObjectKind::Array) set_array_len(rt, o, new_len);
  return Value::number(static_cast<double>(new_len));
}

Value array_pop(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  if (len == 0) {
    set_array_len(rt, o, 0);
    return Value::undefined();
  }
  Value v = get_elem(rt, o, len - 1);
  rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(len - 1))), true);
  set_array_len(rt, o, len - 1);
  return v;
}

Value array_shift(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  if (len == 0) {
    set_array_len(rt, o, 0);
    return Value::undefined();
  }
  Value first = get_elem(rt, o, 0);
  for (uint64_t i = 1; i < len; ++i) {
    rt.tick();
    const PropertyKey from_key(rt.number_to_string(static_cast<double>(i)));
    const PropertyKey to_key(rt.number_to_string(static_cast<double>(i - 1)));
    if (rt.has_property(Value::object(o), from_key)) {
      rt.set_property(Value::object(o), to_key, rt.get_property(Value::object(o), from_key), true);
    } else {
      rt.delete_property(Value::object(o), to_key, true);
    }
  }
  rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(len - 1))), true);
  set_array_len(rt, o, len - 1);
  return first;
}

Value array_unshift(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  const uint64_t n = args.size();
  if (n > 0) {
    for (uint64_t i = len; i > 0; --i) {
      rt.tick();
      const uint64_t from_idx = i - 1;
      const uint64_t to_idx = from_idx + n;
      const PropertyKey from_key(rt.number_to_string(static_cast<double>(from_idx)));
      const PropertyKey to_key(rt.number_to_string(static_cast<double>(to_idx)));
      if (rt.has_property(Value::object(o), from_key)) {
        rt.set_property(Value::object(o), to_key, rt.get_property(Value::object(o), from_key), true);
      } else {
        rt.delete_property(Value::object(o), to_key, true);
      }
    }
    for (size_t i = 0; i < args.size(); ++i) set_elem(rt, o, i, args[i]);
    set_array_len(rt, o, len + n);
  }
  return Value::number(static_cast<double>(len + n));
}

Value array_join(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  std::u16string sep = args.empty() || args[0].is_undefined() ? u"," : rt.to_string(args[0]);
  std::u16string out;
  const size_t max_len = rt.config.max_string_length;
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    if (i) {
      out += sep;
      if (max_len != 0 && out.size() > max_len) rt.abort_sandbox("maximum string length exceeded");
    }
    Value v = get_elem(rt, o, i);
    if (!v.is_nullish()) {
      std::u16string piece = rt.to_string(v);
      out += piece;
      if (max_len != 0 && out.size() > max_len) rt.abort_sandbox("maximum string length exceeded");
    }
  }
  return rt.make_string(std::move(out));
}

Value array_to_string(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  Value join = rt.get_property(Value::object(o), PropertyKey(u"join"));
  if (rt.is_callable(join)) return rt.call(join, Value::object(o), args);
  return object_proto_to_string(rt, Value::object(o), {}, false);
}

Value array_to_locale_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return array_join(rt, this_arg, {}, false);
}

Value array_slice(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const int64_t len = static_cast<int64_t>(array_like_len(rt, o));
  int64_t start = 0;
  if (!args.empty() && !args[0].is_undefined()) {
    double s = to_integer_or_infinity(rt, args[0]);
    if (s < 0) start = std::max<int64_t>(len + static_cast<int64_t>(s), 0);
    else start = std::min<int64_t>(static_cast<int64_t>(s), len);
  }
  int64_t end = len;
  if (args.size() > 1 && !args[1].is_undefined()) {
    double e = to_integer_or_infinity(rt, args[1]);
    if (e < 0) end = std::max<int64_t>(len + static_cast<int64_t>(e), 0);
    else end = std::min<int64_t>(static_cast<int64_t>(e), len);
  }
  ArrayIterState st;
  const int64_t count = end > start ? end - start : 0;
  st.values.resize(static_cast<size_t>(count));
  st.present.assign(static_cast<size_t>(count), false);
  for (int64_t i = 0; i < count; ++i) {
    rt.tick();
    const uint64_t idx = static_cast<uint64_t>(start + i);
    if (has_elem(rt, o, idx)) {
      st.values[static_cast<size_t>(i)] = get_elem(rt, o, idx);
      st.present[static_cast<size_t>(i)] = true;
    }
  }
  return Value::object(new_array_from_state(rt, st));
}

Value array_splice(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  int64_t start = 0;
  if (!args.empty() && !args[0].is_undefined()) {
    double s = to_integer_or_infinity(rt, args[0]);
    if (s < 0) start = std::max<int64_t>(static_cast<int64_t>(len) + static_cast<int64_t>(s), 0);
    else start = std::min<int64_t>(static_cast<int64_t>(s), static_cast<int64_t>(len));
  } else if (!args.empty() && args[0].is_undefined()) {
    start = 0;
  }
  double dc = args.size() > 1 ? to_integer_or_infinity(rt, args[1]) : static_cast<double>(len - static_cast<uint64_t>(start));
  if (args.size() <= 1) dc = static_cast<double>(len - static_cast<uint64_t>(start));
  if (dc < 0) dc = 0;
  uint64_t delete_count = static_cast<uint64_t>(std::min<double>(dc, static_cast<double>(len - static_cast<uint64_t>(start))));
  ArrayIterState cur = collect_array_like(rt, o, len);
  ArrayIterState removed;
  removed.values.assign(cur.values.begin() + static_cast<long>(start),
                        cur.values.begin() + static_cast<long>(start) + static_cast<long>(delete_count));
  removed.present.assign(cur.present.begin() + static_cast<long>(start),
                         cur.present.begin() + static_cast<long>(start) + static_cast<long>(delete_count));
  std::vector<Value> new_vals;
  std::vector<bool> new_pres;
  for (int64_t i = 0; i < start; ++i) {
    new_vals.push_back(cur.values[static_cast<size_t>(i)]);
    new_pres.push_back(cur.present[static_cast<size_t>(i)]);
  }
  for (size_t i = 2; i < args.size(); ++i) {
    new_vals.push_back(args[i]);
    new_pres.push_back(true);
  }
  for (uint64_t i = static_cast<uint64_t>(start) + delete_count; i < len; ++i) {
    new_vals.push_back(cur.values[static_cast<size_t>(i)]);
    new_pres.push_back(cur.present[static_cast<size_t>(i)]);
  }
  const uint64_t new_len = new_vals.size();
  set_array_len(rt, o, new_len);
  for (uint64_t i = 0; i < new_len; ++i) {
    rt.tick();
    if (new_pres[static_cast<size_t>(i)]) set_elem(rt, o, i, new_vals[static_cast<size_t>(i)]);
    else rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(i))), true);
  }
  return Value::object(new_array_from_state(rt, removed));
}

Value array_concat(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  std::vector<Value> elems;
  auto append_one = [&](const Value& item) {
    if (is_array_value(item)) {
      auto a = item.obj();
      for (size_t i = 0; i < a->elements.size(); ++i) {
        rt.tick();
        elems.push_back(a->elements[i]);
      }
      // include named props? spec only indexed props; fine.
    } else {
      elems.push_back(item);
    }
  };
  append_one(Value::object(o));
  for (const auto& a : args) {
    rt.tick();
    append_one(a);
  }
  return Value::object(rt.new_array(std::move(elems)));
}

Value array_index_of_common(Runtime::Impl& rt, const Value& this_arg, const Args& args, int mode, bool reverse) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  if (len == 0) return Value::number(reverse || mode == 2 ? -1.0 : (mode == 1 ? -1.0 : -1.0));
  Value search = args.empty() ? Value::undefined() : args[0];
  int64_t from = reverse ? static_cast<int64_t>(len) - 1 : 0;
  if (reverse) {
    if (args.size() > 1 && !args[1].is_undefined()) {
      double n = to_integer_or_infinity(rt, args[1]);
      if (n < 0) from = static_cast<int64_t>(len) + static_cast<int64_t>(n);
      else from = std::min<int64_t>(static_cast<int64_t>(n), static_cast<int64_t>(len) - 1);
    }
  } else {
    if (args.size() > 1 && !args[1].is_undefined()) {
      double n = to_integer_or_infinity(rt, args[1]);
      if (n < 0) from = std::max<int64_t>(static_cast<int64_t>(len) + static_cast<int64_t>(n), 0);
      else from = std::min<int64_t>(static_cast<int64_t>(n), static_cast<int64_t>(len));
    }
  }
  if (!reverse) {
    for (int64_t i = from; i < static_cast<int64_t>(len); ++i) {
      rt.tick();
      const uint64_t idx = static_cast<uint64_t>(i);
      if (mode == 2) {
        Value v = get_elem(rt, o, idx);
        if (rt.same_value_zero(v, search)) return Value::number(static_cast<double>(idx));
      } else {
        if (!has_elem(rt, o, idx)) continue;
        Value v = get_elem(rt, o, idx);
        if (rt.strict_equal(v, search)) return Value::number(static_cast<double>(idx));
      }
    }
  } else {
    for (int64_t i = from; i >= 0; --i) {
      rt.tick();
      const uint64_t idx = static_cast<uint64_t>(i);
      if (!has_elem(rt, o, idx)) continue;
      Value v = get_elem(rt, o, idx);
      if (rt.strict_equal(v, search)) return Value::number(static_cast<double>(idx));
    }
  }
  return Value::number(-1.0);
}

Value array_index_of(Runtime::Impl& rt, const Value& t, const Args& a, bool b) {
  (void)b;
  return array_index_of_common(rt, t, a, 0, false);
}
Value array_last_index_of(Runtime::Impl& rt, const Value& t, const Args& a, bool b) {
  (void)b;
  return array_index_of_common(rt, t, a, 0, true);
}
Value array_includes(Runtime::Impl& rt, const Value& t, const Args& a, bool b) {
  (void)b;
  return Value::boolean(array_index_of_common(rt, t, a, 2, false).number() >= 0);
}

Value array_iter_callback(Runtime::Impl& rt, const Value& this_arg, const Args& args, int mode) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  if (args.empty() || !rt.is_callable(args[0])) throw_type(rt, "Callback is not a function");
  Value cb = args[0];
  Value cb_this = args.size() > 1 ? args[1] : Value::undefined();
  std::vector<Value> out;
  ArrayIterState st;
  if (mode == 1) {
    st.values.resize(static_cast<size_t>(std::min<uint64_t>(len, 100000000ull)));
    st.present.assign(st.values.size(), false);
  }
  const bool skip_holes = mode != 5 && mode != 6;
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    const bool present = has_elem(rt, o, i);
    if (skip_holes && !present) continue;
    Value v = present ? get_elem(rt, o, i) : Value::undefined();
    Value r = rt.call(cb, cb_this, {v, Value::number(static_cast<double>(i)), Value::object(o)});
    if (mode == 0) {
      // forEach
    } else if (mode == 1) {
      if (i < st.present.size()) {
        st.values[static_cast<size_t>(i)] = r;
        st.present[static_cast<size_t>(i)] = true;
      } else {
        st.values.resize(static_cast<size_t>(i) + 1);
        st.present.resize(static_cast<size_t>(i) + 1, false);
        st.values[static_cast<size_t>(i)] = r;
        st.present[static_cast<size_t>(i)] = true;
      }
    } else if (mode == 2) {
      if (rt.to_boolean(r)) out.push_back(v);
    } else if (mode == 3) {
      if (rt.to_boolean(r)) return Value::boolean(true);
    } else if (mode == 4) {
      if (!rt.to_boolean(r)) return Value::boolean(false);
    } else if (mode == 5) {
      if (rt.to_boolean(r)) return Value::number(static_cast<double>(i));
    } else if (mode == 6) {
      if (rt.to_boolean(r)) return v;
    }
  }
  if (mode == 0) return Value::undefined();
  if (mode == 1) {
    st.values.resize(static_cast<size_t>(len));
    st.present.resize(static_cast<size_t>(len), false);
    return Value::object(new_array_from_state(rt, st));
  }
  if (mode == 2) return Value::object(rt.new_array(std::move(out)));
  if (mode == 3) return Value::boolean(false);
  if (mode == 4) return Value::boolean(true);
  if (mode == 5) return Value::number(-1.0);
  return Value::undefined();
}

Value array_for_each(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 0); }
Value array_map(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 1); }
Value array_filter(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 2); }
Value array_some(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 3); }
Value array_every(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 4); }
Value array_find_index(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 5); }
Value array_find(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_iter_callback(rt, t, a, 6); }

Value array_reduce_common(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool right) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  if (args.empty() || !rt.is_callable(args[0])) throw_type(rt, "Callback is not a function");
  Value cb = args[0];
  bool has_acc = args.size() > 1;
  Value acc = has_acc ? args[1] : Value::undefined();
  if (!right) {
    for (uint64_t i = 0; i < len; ++i) {
      rt.tick();
      if (!has_elem(rt, o, i)) continue;
      Value v = get_elem(rt, o, i);
      if (!has_acc) { acc = v; has_acc = true; continue; }
      acc = rt.call(cb, Value::undefined(), {acc, v, Value::number(static_cast<double>(i)), Value::object(o)});
    }
  } else {
    for (uint64_t j = len; j > 0; --j) {
      const uint64_t i = j - 1;
      rt.tick();
      if (!has_elem(rt, o, i)) continue;
      Value v = get_elem(rt, o, i);
      if (!has_acc) { acc = v; has_acc = true; continue; }
      acc = rt.call(cb, Value::undefined(), {acc, v, Value::number(static_cast<double>(i)), Value::object(o)});
    }
  }
  if (!has_acc) throw_type(rt, "Reduce of empty array with no initial value");
  return acc;
}
Value array_reduce(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_reduce_common(rt, t, a, false); }
Value array_reduce_right(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return array_reduce_common(rt, t, a, true); }

Value array_reverse(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  for (uint64_t i = 0; i < len / 2; ++i) {
    rt.tick();
    const uint64_t j = len - 1 - i;
    const bool hi = has_elem(rt, o, i), hj = has_elem(rt, o, j);
    Value vi = hi ? get_elem(rt, o, i) : Value::undefined();
    Value vj = hj ? get_elem(rt, o, j) : Value::undefined();
    if (hj) set_elem(rt, o, i, vj);
    else rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(i))), true);
    if (hi) set_elem(rt, o, j, vi);
    else rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(j))), true);
  }
  return Value::object(o);
}

Value array_sort(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  Value cmp = args.empty() ? Value::undefined() : args[0];
  if (!cmp.is_undefined() && !rt.is_callable(cmp)) throw_type(rt, "The comparison function must be either a function or undefined");
  std::vector<Value> present;
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    if (has_elem(rt, o, i)) present.push_back(get_elem(rt, o, i));
  }
  auto undef_count = [&]() {
    std::vector<Value> rest;
    for (auto& v : present) if (!v.is_undefined()) rest.push_back(v);
    return rest;
  };
  std::vector<Value> arr = undef_count();
  std::stable_sort(arr.begin(), arr.end(), [&](const Value& a, const Value& b) {
    if (cmp.is_undefined()) {
      const std::u16string sa = rt.to_string(a);
      const std::u16string sb = rt.to_string(b);
      return sa < sb;
    }
    Value r = rt.call(cmp, Value::undefined(), {a, b});
    const double n = rt.to_number(r);
    if (std::isnan(n)) return false;
    return n < 0;
  });
  const size_t undef_n = present.size() - arr.size();
  for (uint64_t i = 0; i < len; ++i) rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(i))), true);
  for (size_t i = 0; i < arr.size(); ++i) set_elem(rt, o, static_cast<uint64_t>(i), arr[i]);
  for (size_t i = 0; i < undef_n; ++i) set_elem(rt, o, static_cast<uint64_t>(arr.size() + i), Value::undefined());
  return Value::object(o);
}

Value array_fill(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const uint64_t len = array_like_len(rt, o);
  Value fill_v = args.empty() ? Value::undefined() : args[0];
  uint64_t start = 0;
  if (args.size() > 1 && !args[1].is_undefined()) {
    double s = to_integer_or_infinity(rt, args[1]);
    if (s < 0) start = static_cast<uint64_t>(std::max<double>(static_cast<double>(len) + s, 0.0));
    else start = std::min<uint64_t>(static_cast<uint64_t>(s), len);
  }
  uint64_t end = len;
  if (args.size() > 2 && !args[2].is_undefined()) {
    double e = to_integer_or_infinity(rt, args[2]);
    if (e < 0) end = static_cast<uint64_t>(std::max<double>(static_cast<double>(len) + e, 0.0));
    else end = std::min<uint64_t>(static_cast<uint64_t>(e), len);
  }
  for (uint64_t i = start; i < end; ++i) {
    rt.tick();
    set_elem(rt, o, i, fill_v);
  }
  return Value::object(o);
}

Value array_copy_within(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const int64_t len = static_cast<int64_t>(array_like_len(rt, o));
  auto rel = [&](const Value& v, int64_t def) -> int64_t {
    if (v.is_undefined()) return def;
    double n = to_integer_or_infinity(rt, v);
    if (n < 0) return std::max<int64_t>(len + static_cast<int64_t>(n), 0);
    return std::min<int64_t>(static_cast<int64_t>(n), len);
  };
  int64_t to = args.empty() ? 0 : rel(args[0], 0);
  int64_t from = args.size() > 1 ? rel(args[1], 0) : 0;
  int64_t end = args.size() > 2 ? rel(args[2], len) : len;
  int64_t count = std::min<int64_t>(end - from, len - to);
  if (count <= 0) return Value::object(o);
  ArrayIterState src;
  src.values.resize(static_cast<size_t>(count));
  src.present.assign(static_cast<size_t>(count), false);
  for (int64_t i = 0; i < count; ++i) {
    rt.tick();
    const uint64_t idx = static_cast<uint64_t>(from + i);
    if (has_elem(rt, o, idx)) {
      src.values[static_cast<size_t>(i)] = get_elem(rt, o, idx);
      src.present[static_cast<size_t>(i)] = true;
    }
  }
  for (int64_t i = 0; i < count; ++i) {
    rt.tick();
    const uint64_t idx = static_cast<uint64_t>(to + i);
    if (src.present[static_cast<size_t>(i)]) set_elem(rt, o, idx, src.values[static_cast<size_t>(i)]);
    else rt.delete_property(Value::object(o), PropertyKey(rt.number_to_string(static_cast<double>(idx))), true);
  }
  return Value::object(o);
}

Value array_at(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  const double len = static_cast<double>(array_like_len(rt, o));
  double n = args.empty() ? 0 : to_integer_or_infinity(rt, args[0]);
  if (n < 0) n = len + n;
  if (n < 0 || n >= len) return Value::undefined();
  return get_elem(rt, o, static_cast<uint64_t>(n));
}

Value array_flat_into(Runtime::Impl& rt, const std::shared_ptr<Object>& o, uint64_t len, double depth,
                      std::vector<Value>& out) {
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    if (!has_elem(rt, o, i)) continue;
    Value v = get_elem(rt, o, i);
    if (depth > 0 && is_array_value(v)) {
      const uint64_t sub_len = array_like_len(rt, v.obj());
      array_flat_into(rt, v.obj(), sub_len, depth - 1, out);
    } else {
      out.push_back(v);
    }
  }
  return Value::undefined();
}

Value array_flat(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = array_this_obj(rt, this_arg);
  double depth = 1;
  if (!args.empty() && !args[0].is_undefined()) depth = to_integer_or_infinity(rt, args[0]);
  const uint64_t len = array_like_len(rt, o);
  std::vector<Value> out;
  array_flat_into(rt, o, len, depth, out);
  return Value::object(rt.new_array(std::move(out)));
}

Value array_flat_map(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  Value mapped = array_iter_callback(rt, this_arg, args, 1);
  auto o = mapped.obj();
  const uint64_t len = array_like_len(rt, o);
  std::vector<Value> out;
  array_flat_into(rt, o, len, 1, out);
  return Value::object(rt.new_array(std::move(out)));
}

Value array_values_iter(Runtime::Impl& rt, const Value& this_arg, int kind) {
  auto o = rt.to_object(this_arg);
  return Value::object(create_iterator_object(rt, o, kind, rt.array_iter_proto));
}
Value array_keys(Runtime::Impl& rt, const Value& t, const Args&, bool) { return array_values_iter(rt, t, 1); }
Value array_values(Runtime::Impl& rt, const Value& t, const Args&, bool) { return array_values_iter(rt, t, 0); }
Value array_entries(Runtime::Impl& rt, const Value& t, const Args&, bool) { return array_values_iter(rt, t, 2); }



// ---- String ----

std::u16string strict_string_this(Runtime::Impl& rt, const Value& v) {
  if (v.is_string()) return v.str();
  if (v.is_object() && v.obj()->primitive.is_string()) return v.obj()->primitive.str();
  rt.throw_error("TypeError", "String.prototype method called on incompatible receiver");
}

Value string_from_char_code(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  std::u16string out;
  out.reserve(args.size());
  for (const auto& a : args) {
    const double n = rt.to_number(a);
    const uint32_t u = static_cast<uint32_t>(to_int32_d(n));
    out.push_back(static_cast<char16_t>(u & 0xFFFFu));
  }
  return rt.make_string(std::move(out));
}

Value string_from_code_point(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  std::u16string out;
  for (const auto& a : args) {
    const double n = rt.to_number(a);
    if (std::isnan(n) || std::isinf(n) || std::floor(n) != n || n < 0 || n > 0x10FFFF) {
      rt.throw_error("RangeError", "Invalid code point");
    }
    const uint32_t cp = static_cast<uint32_t>(n);
    if (cp <= 0xFFFF) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      const uint32_t v = cp - 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (v >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (v & 0x3FF)));
    }
  }
  return rt.make_string(std::move(out));
}

Value string_raw(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_object()) throw_type(rt, "String.raw requires a template object");
  Value raw_v = rt.get_property(args[0], PropertyKey(u"raw"));
  if (raw_v.is_nullish()) throw_type(rt, "String.raw template raw is not an object");
  auto raw = rt.to_object(raw_v);
  const uint64_t len = array_like_len(rt, raw);
  std::u16string out;
  for (uint64_t i = 0; i < len; ++i) {
    rt.tick();
    out += rt.to_string(get_elem(rt, raw, i));
    if (i + 1 < len) {
      if (i + 1 < args.size()) out += rt.to_string(args[static_cast<size_t>(i + 1)]);
    }
  }
  return rt.make_string(std::move(out));
}

Value string_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return rt.make_string(strict_string_this(rt, this_arg));
}

Value string_char_at(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const double pos = to_integer_arg(rt, args.empty() ? Value::undefined() : args[0], 0.0);
  if (pos < 0 || pos >= static_cast<double>(s.size())) return rt.make_string(u"");
  return rt.make_string(std::u16string(1, s[static_cast<size_t>(pos)]));
}

Value string_char_code_at(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const double pos = to_integer_arg(rt, args.empty() ? Value::undefined() : args[0], 0.0);
  if (pos < 0 || pos >= static_cast<double>(s.size())) return Value::number(std::numeric_limits<double>::quiet_NaN());
  return Value::number(static_cast<double>(s[static_cast<size_t>(pos)]));
}

Value string_code_point_at(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  double pos = args.empty() ? 0.0 : to_integer_or_infinity(rt, args[0]);
  if (pos < 0 || pos >= static_cast<double>(s.size())) return Value::undefined();
  const size_t i = static_cast<size_t>(pos);
  uint32_t cp = s[i];
  if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size()) {
    const uint32_t lo = s[i + 1];
    if (lo >= 0xDC00 && lo <= 0xDFFF) cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
  }
  return Value::number(static_cast<double>(cp));
}

Value string_at(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  double idx = args.empty() ? 0.0 : to_integer_or_infinity(rt, args[0]);
  if (idx < 0) idx += static_cast<double>(s.size());
  if (idx < 0 || idx >= static_cast<double>(s.size())) return Value::undefined();
  return rt.make_string(std::u16string(1, s[static_cast<size_t>(idx)]));
}

Value string_concat(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  std::u16string s = string_this(rt, this_arg);
  for (const auto& a : args) {
    s += rt.to_string(a);
    if (rt.config.max_string_length != 0 && s.size() > rt.config.max_string_length) {
      rt.abort_sandbox("maximum string length exceeded");
    }
  }
  return rt.make_string(std::move(s));
}

Value string_includes(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const std::u16string needle = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  double pos = args.size() > 1 ? to_integer_or_infinity(rt, args[1]) : 0.0;
  pos = std::min(std::max(pos, 0.0), static_cast<double>(s.size()));
  return Value::boolean(s.find(needle, static_cast<size_t>(pos)) != std::u16string::npos);
}

Value string_starts_with(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const std::u16string needle = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  double pos = args.size() > 1 ? to_integer_or_infinity(rt, args[1]) : 0.0;
  pos = std::min(std::max(pos, 0.0), static_cast<double>(s.size()));
  const size_t p = static_cast<size_t>(pos);
  return Value::boolean(p + needle.size() <= s.size() && s.compare(p, needle.size(), needle) == 0);
}

Value string_ends_with(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const std::u16string needle = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  double end_pos = args.size() > 1 && !args[1].is_undefined()
                       ? to_integer_or_infinity(rt, args[1])
                       : static_cast<double>(s.size());
  end_pos = std::min(std::max(end_pos, 0.0), static_cast<double>(s.size()));
  const size_t end = static_cast<size_t>(end_pos);
  if (needle.size() > end) return Value::boolean(false);
  return Value::boolean(s.compare(end - needle.size(), needle.size(), needle) == 0);
}

Value string_index_of(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const std::u16string needle = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  double pos = args.size() > 1 ? to_integer_or_infinity(rt, args[1]) : 0.0;
  pos = std::min(std::max(pos, 0.0), static_cast<double>(s.size()));
  const size_t idx = s.find(needle, static_cast<size_t>(pos));
  return Value::number(idx == std::u16string::npos ? -1.0 : static_cast<double>(idx));
}

Value string_last_index_of(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const std::u16string needle = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  double num_pos = args.size() > 1 ? rt.to_number(args[1]) : std::numeric_limits<double>::quiet_NaN();
  double pos = std::isnan(num_pos) ? static_cast<double>(s.size()) : std::trunc(num_pos);
  pos = std::min(std::max(pos, 0.0), static_cast<double>(s.size()));
  const size_t from = static_cast<size_t>(pos);
  const size_t idx = s.rfind(needle, from);
  return Value::number(idx == std::u16string::npos ? -1.0 : static_cast<double>(idx));
}

Value string_slice(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const int64_t len = static_cast<int64_t>(s.size());
  int64_t start = 0;
  if (!args.empty() && !args[0].is_undefined()) {
    double n = to_integer_or_infinity(rt, args[0]);
    if (n < 0) start = std::max<int64_t>(len + static_cast<int64_t>(n), 0);
    else start = std::min<int64_t>(static_cast<int64_t>(n), len);
  }
  int64_t end = len;
  if (args.size() > 1 && !args[1].is_undefined()) {
    double n = to_integer_or_infinity(rt, args[1]);
    if (n < 0) end = std::max<int64_t>(len + static_cast<int64_t>(n), 0);
    else end = std::min<int64_t>(static_cast<int64_t>(n), len);
  }
  if (end <= start) return rt.make_string(u"");
  return rt.make_string(s.substr(static_cast<size_t>(start), static_cast<size_t>(end - start)));
}

Value string_substring(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const int64_t len = static_cast<int64_t>(s.size());
  int64_t a = args.empty() || args[0].is_undefined() ? 0 : static_cast<int64_t>(to_integer_or_infinity(rt, args[0]));
  int64_t b = args.size() < 2 || args[1].is_undefined() ? len : static_cast<int64_t>(to_integer_or_infinity(rt, args[1]));
  a = std::min(std::max<int64_t>(a, 0), len);
  b = std::min(std::max<int64_t>(b, 0), len);
  if (a > b) std::swap(a, b);
  return rt.make_string(s.substr(static_cast<size_t>(a), static_cast<size_t>(b - a)));
}

Value string_substr(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const int64_t len = static_cast<int64_t>(s.size());
  double start_d = args.empty() ? 0.0 : to_integer_or_infinity(rt, args[0]);
  int64_t start = static_cast<int64_t>(start_d);
  if (start < 0) start = std::max<int64_t>(len + start, 0);
  if (start > len) start = len;
  int64_t count = len - start;
  if (args.size() > 1 && !args[1].is_undefined()) {
    double c = to_integer_or_infinity(rt, args[1]);
    if (c <= 0) return rt.make_string(u"");
    count = std::min<int64_t>(static_cast<int64_t>(c), len - start);
  }
  return rt.make_string(s.substr(static_cast<size_t>(start), static_cast<size_t>(count)));
}

std::u16string map_case(const std::u16string& s, bool upper) {
  std::u16string out = s;
  for (auto& c : out) {
    if (upper && c >= u'a' && c <= u'z') c = static_cast<char16_t>(c - u'a' + u'A');
    else if (!upper && c >= u'A' && c <= u'Z') c = static_cast<char16_t>(c - u'A' + u'a');
  }
  return out;
}

Value string_to_upper(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return rt.make_string(map_case(string_this(rt, this_arg), true));
}
Value string_to_lower(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return rt.make_string(map_case(string_this(rt, this_arg), false));
}

Value string_trim(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return rt.make_string(trim_ws(string_this(rt, this_arg)));
}

Value string_trim_start(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  const std::u16string s = string_this(rt, this_arg);
  auto ws = [](char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == u'\v' || c == u'\f' ||
           c == 0x00A0 || c == 0xFEFF || c == 0x2028 || c == 0x2029;
  };
  size_t a = 0;
  while (a < s.size() && ws(s[a])) ++a;
  return rt.make_string(s.substr(a));
}

Value string_trim_end(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  const std::u16string s = string_this(rt, this_arg);
  auto ws = [](char16_t c) {
    return c == u' ' || c == u'\t' || c == u'\n' || c == u'\r' || c == u'\v' || c == u'\f' ||
           c == 0x00A0 || c == 0xFEFF || c == 0x2028 || c == 0x2029;
  };
  size_t b = s.size();
  while (b > 0 && ws(s[b - 1])) --b;
  return rt.make_string(s.substr(0, b));
}

Value string_pad(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool start) {
  const std::u16string s = string_this(rt, this_arg);
  const double target = args.empty() ? 0.0 : to_length_num(rt, args[0]);
  if (target <= static_cast<double>(s.size())) return rt.make_string(s);
  std::u16string fill = args.size() > 1 && !args[1].is_undefined() ? rt.to_string(args[1]) : u" ";
  if (fill.empty()) return rt.make_string(s);
  const uint64_t need = static_cast<uint64_t>(target) - s.size();
  if (rt.config.max_string_length != 0 && static_cast<uint64_t>(target) > rt.config.max_string_length) {
    rt.abort_sandbox("maximum string length exceeded");
  }
  std::u16string pad;
  pad.reserve(static_cast<size_t>(need));
  while (pad.size() < need) {
    const size_t add = std::min(fill.size(), static_cast<size_t>(need) - pad.size());
    pad.append(fill, 0, add);
  }
  return rt.make_string(start ? pad + s : s + pad);
}
Value string_pad_start(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return string_pad(rt, t, a, true); }
Value string_pad_end(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return string_pad(rt, t, a, false); }

Value string_repeat(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  const double n = args.empty() ? 0.0 : to_integer_or_infinity(rt, args[0]);
  if (n < 0 || std::isinf(n)) rt.throw_error("RangeError", "Invalid count value");
  const uint64_t count = static_cast<uint64_t>(n);
  if (!s.empty() && rt.config.max_string_length != 0 &&
      count > rt.config.max_string_length / s.size()) {
    rt.abort_sandbox("maximum string length exceeded");
  }
  std::u16string out;
  if (count > 0 && !s.empty()) {
    out.reserve(s.size() * static_cast<size_t>(count));
    for (uint64_t i = 0; i < count; ++i) {
      rt.tick();
      out += s;
    }
  }
  return rt.make_string(std::move(out));
}

Value string_split_string(Runtime::Impl& rt, const std::u16string& s, const std::u16string& sep,
                          uint64_t limit) {
  std::vector<Value> out;
  if (limit == 0) return Value::object(rt.new_array(std::move(out)));
  if (sep.empty()) {
    for (size_t i = 0; i < s.size() && out.size() < limit; ++i) {
      out.push_back(rt.make_string(std::u16string(1, s[i])));
    }
    return Value::object(rt.new_array(std::move(out)));
  }
  size_t pos = 0;
  while (out.size() < limit) {
    rt.tick();
    const size_t idx = s.find(sep, pos);
    if (idx == std::u16string::npos) {
      out.push_back(rt.make_string(s.substr(pos)));
      break;
    }
    out.push_back(rt.make_string(s.substr(pos, idx - pos)));
    pos = idx + sep.size();
  }
  return Value::object(rt.new_array(std::move(out)));
}

Value build_match_array(Runtime::Impl& rt, const std::u16string& input,
                        const std::vector<std::u16string>& captures,
                        const std::vector<bool>& matched_flags, size_t index,
                        const std::shared_ptr<Object>& re = nullptr,
                        const std::vector<int64_t>& cap_starts = {},
                        const std::vector<int64_t>& cap_ends = {}) {
  std::vector<Value> elems;
  for (size_t i = 0; i < captures.size(); ++i) {
    if (i < matched_flags.size() && !matched_flags[i]) elems.push_back(Value::undefined());
    else elems.push_back(rt.make_string(captures[i]));
  }
  auto arr = rt.new_array(std::move(elems));
  rt.define_data(arr, PropertyKey(u"index"), Value::number(static_cast<double>(index)), true, true, true);
  rt.define_data(arr, PropertyKey(u"input"), rt.make_string(input), true, true, true);
  Value groups_val = Value::undefined();
  if (re && !re->regex_group_names.empty()) {
    auto groups = rt.new_object(ObjectKind::Ordinary, nullptr);
    for (const auto& gn : re->regex_group_names) {
      const int gi = gn.first;
      Value gv = Value::undefined();
      if (gi >= 0 && static_cast<size_t>(gi) < captures.size() &&
          (static_cast<size_t>(gi) >= matched_flags.size() || matched_flags[static_cast<size_t>(gi)])) {
        gv = rt.make_string(captures[static_cast<size_t>(gi)]);
      }
      rt.define_data(groups, PropertyKey(gn.second), gv, true, true, true);
    }
    groups_val = Value::object(groups);
  }
  rt.define_data(arr, PropertyKey(u"groups"), groups_val, true, true, true);
  if (re && re->regex_flags.find(u'd') != std::u16string::npos) {
    std::vector<Value> idx_elems;
    for (size_t i = 0; i < captures.size(); ++i) {
      if ((i < matched_flags.size() && !matched_flags[i]) || i >= cap_starts.size() || cap_starts[i] < 0 ||
          i >= cap_ends.size() || cap_ends[i] < 0) {
        idx_elems.push_back(Value::undefined());
      } else {
        idx_elems.push_back(Value::object(rt.new_array(
            {Value::number(static_cast<double>(cap_starts[i])),
             Value::number(static_cast<double>(cap_ends[i]))})));
      }
    }
    auto idx_arr = rt.new_array(std::move(idx_elems));
    rt.define_data(arr, PropertyKey(u"indices"), Value::object(idx_arr), true, true, true);
  }
  return Value::object(arr);
}

Value string_split(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  Value sep = args.empty() ? Value::undefined() : args[0];
  Value limit_v = args.size() > 1 ? args[1] : Value::undefined();
  uint64_t limit = limit_v.is_undefined() ? 4294967295ull
                                          : static_cast<uint64_t>(std::min(to_length_num(rt, limit_v), 4294967295.0));
  if (sep.is_object() && !sep.is_null()) {
    Value split_fn = rt.get_property(sep, PropertyKey::from_symbol(rt.sym_split));
    if (rt.is_callable(split_fn)) return rt.call(split_fn, sep, {rt.make_string(s), limit_v});
  }
  if (sep.is_undefined()) return Value::object(rt.new_array({rt.make_string(s)}));
  return string_split_string(rt, s, rt.to_string(sep), limit);
}

Value string_replace_impl(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool all) {
  const std::u16string s = string_this(rt, this_arg);
  Value search = args.empty() ? Value::undefined() : args[0];
  Value replacer = args.size() > 1 ? args[1] : Value::undefined();
  if (search.is_object() && !search.is_null()) {
    const bool is_re = search.obj()->kind == ObjectKind::RegExp;
    if (all && is_re) {
      bool global = false;
      for (char16_t f : search.obj()->regex_flags) if (f == u'g') global = true;
      if (!global) throw_type(rt, "String.prototype.replaceAll called with a non-global RegExp argument");
    }
    Value replace_fn = rt.get_property(search, PropertyKey::from_symbol(rt.sym_replace));
    if (rt.is_callable(replace_fn)) return rt.call(replace_fn, search, {rt.make_string(s), replacer});
  }
  const std::u16string needle = rt.to_string(search);
  std::u16string out;
  size_t pos = 0;
  bool done = false;
  while (!done) {
    rt.tick();
    const size_t idx = s.find(needle, pos);
    if (idx == std::u16string::npos) {
      out += s.substr(pos);
      break;
    }
    out += s.substr(pos, idx - pos);
    std::vector<bool> flags{true};
    std::vector<std::u16string> caps{needle};
    out += to_replacement(rt, replacer, needle, idx, caps, flags, s);
    pos = idx + needle.size();
    if (!all) {
      out += s.substr(pos);
      done = true;
    } else if (needle.empty()) {
      if (pos >= s.size()) {
        done = true;
        break;
      }
      out.push_back(s[pos]);
      ++pos;
    }
  }
  return rt.make_string(std::move(out));
}

Value string_replace(Runtime::Impl& rt, const Value& t, const Args& a, bool) {
  return string_replace_impl(rt, t, a, false);
}
Value string_replace_all(Runtime::Impl& rt, const Value& t, const Args& a, bool) {
  return string_replace_impl(rt, t, a, true);
}

Value string_match_impl(Runtime::Impl& rt, const std::u16string& s, const Value& arg, bool all) {
  if (arg.is_object() && !arg.is_null()) {
    const auto sym = all ? rt.sym_match_all : rt.sym_match;
    Value fn = rt.get_property(arg, PropertyKey::from_symbol(sym));
    if (rt.is_callable(fn)) return rt.call(fn, arg, {rt.make_string(s)});
  }
  std::u16string flags = all ? u"g" : u"";
  Value re_val = regexp_create(rt, arg.is_undefined() ? u"" : rt.to_string(arg), flags);
  auto re = re_val.obj();
  if (!all) {
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    std::vector<int64_t> cs, ce;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, s, caps, ms, me, idx, &flags_m, &cs, &ce)) return Value::null();
    return build_match_array(rt, s, caps, flags_m, ms, re, cs, ce);
  }
  std::vector<Value> matches;
  for (;;) {
    rt.tick();
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    std::vector<int64_t> cs, ce;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, s, caps, ms, me, idx, &flags_m, &cs, &ce)) break;
    matches.push_back(build_match_array(rt, s, caps, flags_m, ms, re, cs, ce));
    if (me == ms) {
      if (ms >= s.size()) break;
      rt.set_property(re_val, PropertyKey(u"lastIndex"), Value::number(static_cast<double>(ms + 1)), true);
    }
  }
  if (matches.empty()) return Value::null();
  return Value::object(rt.new_array(std::move(matches)));
}

Value string_match(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  return string_match_impl(rt, string_this(rt, this_arg), args.empty() ? Value::undefined() : args[0], false);
}

Value string_match_all(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  Value arg = args.empty() ? Value::undefined() : args[0];
  if (arg.is_object() && !arg.is_null()) {
    Value fn = rt.get_property(arg, PropertyKey::from_symbol(rt.sym_match_all));
    if (rt.is_callable(fn)) return rt.call(fn, arg, {rt.make_string(s)});
  }
  Value re_val = regexp_create(rt, arg.is_undefined() ? u"" : rt.to_string(arg), u"g");
  auto re = re_val.obj();
  std::vector<Value> matches;
  for (;;) {
    rt.tick();
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    std::vector<int64_t> cs, ce;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, s, caps, ms, me, idx, &flags_m, &cs, &ce)) break;
    matches.push_back(build_match_array(rt, s, caps, flags_m, ms, re, cs, ce));
    if (me == ms) {
      if (ms >= s.size()) break;
      rt.set_property(re_val, PropertyKey(u"lastIndex"), Value::number(static_cast<double>(ms + 1)), true);
    }
  }
  auto arr = rt.new_array(std::move(matches));
  return Value::object(create_iterator_object(rt, arr, 0, rt.array_iter_proto));
}

Value string_search(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  Value arg = args.empty() ? Value::undefined() : args[0];
  if (arg.is_object() && !arg.is_null()) {
    Value fn = rt.get_property(arg, PropertyKey::from_symbol(rt.sym_search));
    if (rt.is_callable(fn)) return rt.call(fn, arg, {rt.make_string(s)});
  }
  Value re_val = regexp_create(rt, arg.is_undefined() ? u"" : rt.to_string(arg), u"");
  auto re = re_val.obj();
  std::vector<std::u16string> caps;
  std::vector<bool> flags_m;
  size_t ms = 0, me = 0;
  int idx = 0;
  if (!regexp_exec(rt, re, s, caps, ms, me, idx, &flags_m)) return Value::number(-1.0);
  return Value::number(static_cast<double>(ms));
}

Value string_locale_compare(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string a = string_this(rt, this_arg);
  const std::u16string b = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  if (a < b) return Value::number(-1.0);
  if (a > b) return Value::number(1.0);
  return Value::number(0.0);
}

Value string_normalize(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const std::u16string s = string_this(rt, this_arg);
  if (!args.empty() && !args[0].is_undefined()) {
    const std::u16string form = rt.to_string(args[0]);
    if (form != u"NFC" && form != u"NFD" && form != u"NFKC" && form != u"NFKD") {
      rt.throw_error("RangeError", "The normalization form should be one of NFC, NFD, NFKC, NFKD.");
    }
  }
  return rt.make_string(s);
}

Value string_iterator_method(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return Value::object(string_iterator(rt, string_this(rt, this_arg)));
}

// ---- Number and Boolean ----

Value number_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const double n = number_this(rt, this_arg);
  int radix = 10;
  if (!args.empty() && !args[0].is_undefined()) {
    const double r = to_integer_or_infinity(rt, args[0]);
    if (r < 2 || r > 36) rt.throw_error("RangeError", "toString() radix argument must be between 2 and 36");
    radix = static_cast<int>(r);
  }
  if (radix == 10) return rt.make_string(rt.number_to_string(n));
  return rt.make_string(rt.number_to_string_radix(n, radix));
}

Value number_proto_value_of(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return Value::number(number_this(rt, this_arg));
}

std::string normalize_exp(std::string s) {
  const size_t e = s.find('e');
  if (e == std::string::npos) return s;
  std::string mant = s.substr(0, e);
  std::string exp = s.substr(e + 1);
  char sign = '+';
  size_t i = 0;
  if (!exp.empty() && (exp[0] == '+' || exp[0] == '-')) { sign = exp[0]; i = 1; }
  while (i + 1 < exp.size() && exp[i] == '0') ++i;
  std::string digits = exp.substr(i);
  if (digits == "0") sign = '+';
  return mant + "e" + std::string(1, sign) + digits;
}

Value number_proto_to_fixed(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const double x = number_this(rt, this_arg);
  double f = args.empty() ? 0.0 : to_integer_or_infinity(rt, args[0]);
  if (f < 0 || f > 100) rt.throw_error("RangeError", "toFixed() digits argument must be between 0 and 100");
  if (std::isnan(x) || std::isinf(x)) return rt.make_string(rt.number_to_string(x));
  if (std::abs(x) >= 1e21) return rt.make_string(rt.number_to_string(x));
  char buf[512];
  const double v = (x == 0.0) ? 0.0 : x;
  const int r = std::snprintf(buf, sizeof(buf), "%.*f", static_cast<int>(f), v);
  if (r < 0) return rt.make_string(u"");
  return rt.make_string(utf8_to_u16(std::string(buf, static_cast<size_t>(r))));
}

Value number_proto_to_exponential(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const double x = number_this(rt, this_arg);
  if (std::isnan(x) || std::isinf(x)) return rt.make_string(rt.number_to_string(x));
  char buf[512];
  int r = 0;
  if (args.empty() || args[0].is_undefined()) {
    r = std::snprintf(buf, sizeof(buf), "%.15e", x);
    if (r > 0) {
      std::string s(buf, static_cast<size_t>(r));
      const size_t e = s.find('e');
      if (e != std::string::npos) {
        std::string mant = s.substr(0, e);
        if (mant.find('.') != std::string::npos) {
          while (!mant.empty() && mant.back() == '0') mant.pop_back();
          if (!mant.empty() && mant.back() == '.') mant.pop_back();
        }
        s = mant + s.substr(e);
      }
      return rt.make_string(utf8_to_u16(normalize_exp(s)));
    }
  } else {
    const double f = to_integer_or_infinity(rt, args[0]);
    if (f < 0 || f > 100) rt.throw_error("RangeError", "toExponential() argument must be between 0 and 100");
    r = std::snprintf(buf, sizeof(buf), "%.*e", static_cast<int>(f), x);
  }
  if (r < 0) return rt.make_string(u"");
  return rt.make_string(utf8_to_u16(normalize_exp(std::string(buf, static_cast<size_t>(r)))));
}

Value number_proto_to_precision(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  const double x = number_this(rt, this_arg);
  if (args.empty() || args[0].is_undefined()) return rt.make_string(rt.number_to_string(x));
  if (std::isnan(x) || std::isinf(x)) return rt.make_string(rt.number_to_string(x));
  const double p = to_integer_or_infinity(rt, args[0]);
  if (p < 1 || p > 100) rt.throw_error("RangeError", "toPrecision() argument must be between 1 and 100");
  char buf[512];
  const int r = std::snprintf(buf, sizeof(buf), "%.*g", static_cast<int>(p), x);
  if (r < 0) return rt.make_string(u"");
  return rt.make_string(utf8_to_u16(normalize_exp(std::string(buf, static_cast<size_t>(r)))));
}

Value number_is_nan(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  return Value::boolean(!args.empty() && args[0].is_number() && std::isnan(args[0].number()));
}
Value number_is_finite(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  return Value::boolean(!args.empty() && args[0].is_number() && std::isfinite(args[0].number()));
}
Value number_is_integer(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_number()) return Value::boolean(false);
  const double n = args[0].number();
  return Value::boolean(std::isfinite(n) && std::floor(n) == n);
}
Value number_is_safe_integer(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  (void)rt;
  if (args.empty() || !args[0].is_number()) return Value::boolean(false);
  const double n = args[0].number();
  return Value::boolean(std::isfinite(n) && std::floor(n) == n && std::abs(n) <= 9007199254740991.0);
}

Value boolean_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  bool b = false;
  if (this_arg.is_boolean()) b = this_arg.boolean();
  else if (this_arg.is_object() && this_arg.obj()->primitive.is_boolean()) b = this_arg.obj()->primitive.boolean();
  else rt.throw_error("TypeError", "Boolean.prototype method called on incompatible receiver");
  return rt.make_string(b ? u"true" : u"false");
}

Value boolean_proto_value_of(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (this_arg.is_boolean()) return this_arg;
  if (this_arg.is_object() && this_arg.obj()->primitive.is_boolean()) return this_arg.obj()->primitive;
  rt.throw_error("TypeError", "Boolean.prototype method called on incompatible receiver");
}



// ---- Math ----

double math_num(Runtime::Impl& rt, const Args& args, size_t i) {
  return i < args.size() ? rt.to_number(args[i]) : std::numeric_limits<double>::quiet_NaN();
}

Value math_round(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const double x = math_num(rt, args, 0);
  if (std::isnan(x) || std::isinf(x) || x == 0.0) return Value::number(x);
  if (x >= -0.5 && x < 0.0) return Value::number(-0.0);
  if (std::abs(x) >= 4503599627370496.0) return Value::number(x);
  const double r = std::floor(x + 0.5);
  if (r == 0.0 && x < 0.0) return Value::number(-0.0);
  return Value::number(r);
}

Value math_max_min(Runtime::Impl& rt, const Value&, const Args& args, bool is_max) {
  double best = is_max ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity();
  bool any_nan = false;
  for (const auto& a : args) {
    const double n = rt.to_number(a);
    if (std::isnan(n)) { any_nan = true; continue; }
    if (is_max) {
      if (n > best || (n == 0.0 && best == 0.0 && !std::signbit(n))) best = n;
    } else {
      if (n < best || (n == 0.0 && best == 0.0 && std::signbit(n))) best = n;
    }
  }
  if (any_nan) return Value::number(std::numeric_limits<double>::quiet_NaN());
  return Value::number(best);
}
Value math_max(Runtime::Impl& rt, const Value& t, const Args& a, bool b) { (void)b; return math_max_min(rt, t, a, true); }
Value math_min(Runtime::Impl& rt, const Value& t, const Args& a, bool b) { (void)b; return math_max_min(rt, t, a, false); }

Value math_clz32(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const uint32_t x = to_u32(rt, args.empty() ? Value::undefined() : args[0]);
  if (x == 0) return Value::number(32.0);
  int c = 0;
  uint32_t v = x;
  while ((v & 0x80000000u) == 0) { v <<= 1; ++c; }
  return Value::number(static_cast<double>(c));
}

Value math_imul(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const int32_t a = to_i32(rt, args.size() > 0 ? args[0] : Value::undefined());
  const int32_t b = to_i32(rt, args.size() > 1 ? args[1] : Value::undefined());
  const int64_t p = static_cast<int64_t>(a) * static_cast<int64_t>(b);
  const uint32_t u = static_cast<uint32_t>(p & 0xFFFFFFFFll);
  const int32_t s = static_cast<int32_t>(u);
  return Value::number(static_cast<double>(s));
}

Value math_fround(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const double x = math_num(rt, args, 0);
  const float f = static_cast<float>(x);
  return Value::number(static_cast<double>(f));
}

Value math_hypot(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  double max_abs = 0.0;
  std::vector<double> vals;
  vals.reserve(args.size());
  for (const auto& a : args) {
    double n = rt.to_number(a);
    if (std::isinf(n)) return Value::number(std::numeric_limits<double>::infinity());
    if (std::isnan(n)) return Value::number(std::numeric_limits<double>::quiet_NaN());
    n = std::fabs(n);
    if (n > max_abs) max_abs = n;
    vals.push_back(n);
  }
  if (max_abs == 0.0) return Value::number(0.0);
  double sum = 0.0;
  for (double v : vals) {
    const double r = v / max_abs;
    sum += r * r;
  }
  return Value::number(max_abs * std::sqrt(sum));
}

Value math_random(Runtime::Impl& rt, const Value&, const Args&, bool) {
  const double r = static_cast<double>(rt.rng() >> 11) * (1.0 / 9007199254740992.0);
  return Value::number(r);
}

Value math_sign(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const double x = math_num(rt, args, 0);
  if (std::isnan(x) || x == 0.0) return Value::number(x);
  return Value::number(x < 0 ? -1.0 : 1.0);
}

// ---- Symbol ----

Value symbol_ctor(Runtime::Impl& rt, const Value&, const Args& args, bool construct) {
  if (construct) rt.throw_error("TypeError", "Symbol is not a constructor");
  bool has_desc = false;
  std::u16string desc;
  if (!args.empty() && !args[0].is_undefined()) {
    has_desc = true;
    desc = rt.to_string(args[0]);
  }
  auto s = rt.make_symbol(desc, has_desc);
  return Value::symbol(s);
}

Value symbol_for(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const std::u16string key = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  auto it = rt.symbol_registry.find(key);
  if (it != rt.symbol_registry.end()) return Value::symbol(it->second);
  auto s = rt.make_symbol(key, true);
  s->is_registered = true;
  rt.symbol_registry[key] = s;
  return Value::symbol(s);
}

Value symbol_key_for(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (args.empty() || !args[0].is_symbol()) throw_type(rt, "Symbol.keyFor requires a symbol");
  for (const auto& kv : rt.symbol_registry) {
    if (kv.second == args[0].symbol()) return rt.make_string(kv.first);
  }
  return Value::undefined();
}

Value symbol_this(Runtime::Impl& rt, const Value& v) {
  if (v.is_symbol()) return v;
  if (v.is_object() && v.obj()->primitive.is_symbol()) return v.obj()->primitive;
  rt.throw_error("TypeError", "Symbol.prototype method called on incompatible receiver");
}

Value symbol_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  Value s = symbol_this(rt, this_arg);
  auto sym = s.symbol();
  std::u16string out = u"Symbol(";
  if (sym && sym->has_description) out += sym->description;
  out += u")";
  return rt.make_string(std::move(out));
}

Value symbol_proto_value_of(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return symbol_this(rt, this_arg);
}

Value symbol_proto_description(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  Value s = symbol_this(rt, this_arg);
  auto sym = s.symbol();
  if (!sym || !sym->has_description) return Value::undefined();
  return rt.make_string(sym->description);
}

Value symbol_to_primitive(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  return symbol_this(rt, this_arg);
}

// ---- Errors ----

Value error_proto_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (!this_arg.is_object()) throw_type(rt, "Error.prototype.toString called on non-object");
  Value name_v = rt.get_property(this_arg, PropertyKey(u"name"));
  std::u16string name = name_v.is_undefined() ? u"Error" : rt.to_string(name_v);
  Value msg_v = rt.get_property(this_arg, PropertyKey(u"message"));
  std::u16string msg = msg_v.is_undefined() ? u"" : rt.to_string(msg_v);
  if (name.empty()) return rt.make_string(std::move(msg));
  if (msg.empty()) return rt.make_string(std::move(name));
  return rt.make_string(name + u": " + msg);
}



// ---- Map / Set / WeakMap / WeakSet ----

bool same_map_key(Runtime::Impl& rt, const Value& a, const Value& b) {
  return rt.same_value_zero(a, b);
}

long find_map_entry(Runtime::Impl& rt, const std::shared_ptr<Object>& o, const Value& key) {
  for (size_t i = 0; i < o->map_entries.size(); ++i) {
    if (same_map_key(rt, o->map_entries[i].first, key)) return static_cast<long>(i);
  }
  return -1;
}

bool is_map_kind(const std::shared_ptr<Object>& o, bool weak) {
  if (!o) return false;
  if (weak) return o->kind == ObjectKind::WeakMap || o->kind == ObjectKind::WeakSet;
  return o->kind == ObjectKind::Map || o->kind == ObjectKind::Set;
}

std::shared_ptr<Object> require_map_set(Runtime::Impl& rt, const Value& v, ObjectKind kind) {
  if (!v.is_object() || !v.obj() || v.obj()->kind != kind) {
    rt.throw_error("TypeError", "Method called on incompatible receiver");
  }
  return v.obj();
}

Value map_set_impl(Runtime::Impl& rt, const std::shared_ptr<Object>& o, const Value& key, const Value& value) {
  const long idx = find_map_entry(rt, o, key);
  if (idx >= 0) {
    o->map_entries[static_cast<size_t>(idx)].second = value;
  } else {
    o->map_entries.emplace_back(key.is_number() && key.number() == 0.0 ? Value::number(0.0) : key, value);
  }
  return Value::object(o);
}

Value map_ctor_common(Runtime::Impl& rt, const Args& args, bool construct, ObjectKind kind) {
  if (!construct) rt.throw_error("TypeError", "Constructor requires 'new'");
  const bool weak = kind == ObjectKind::WeakMap || kind == ObjectKind::WeakSet;
  const bool is_set = kind == ObjectKind::Set || kind == ObjectKind::WeakSet;
  const std::shared_ptr<Object> proto = kind == ObjectKind::Map ? rt.map_proto
                                      : kind == ObjectKind::Set ? rt.set_proto
                                      : kind == ObjectKind::WeakMap ? rt.weakmap_proto
                                                                    : rt.weakset_proto;
  auto o = rt.new_object(kind, proto);
  if (!args.empty() && !args[0].is_nullish()) {
    auto items = rt.collect_iterable(args[0]);
    for (const auto& item : items) {
      rt.tick();
      if (is_set) {
        if (weak && !item.is_object() && !item.is_symbol()) throw_type(rt, "Invalid value used in weak set");
        if (find_map_entry(rt, o, item) < 0) o->map_entries.emplace_back(item, Value::undefined());
      } else {
        if (!item.is_object()) throw_type(rt, "Iterator value is not an entry object");
        Value k = rt.get_property(item, PropertyKey(u"0"));
        Value v = rt.get_property(item, PropertyKey(u"1"));
        if (weak && !k.is_object() && !k.is_symbol()) throw_type(rt, "Invalid value used as weak map key");
        map_set_impl(rt, o, k, v);
      }
    }
  }
  return Value::object(o);
}

Value map_ctor(Runtime::Impl& rt, const Value&, const Args& a, bool c) { return map_ctor_common(rt, a, c, ObjectKind::Map); }
Value set_ctor(Runtime::Impl& rt, const Value&, const Args& a, bool c) { return map_ctor_common(rt, a, c, ObjectKind::Set); }
Value weakmap_ctor(Runtime::Impl& rt, const Value&, const Args& a, bool c) { return map_ctor_common(rt, a, c, ObjectKind::WeakMap); }
Value weakset_ctor(Runtime::Impl& rt, const Value&, const Args& a, bool c) { return map_ctor_common(rt, a, c, ObjectKind::WeakSet); }

Value map_get(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::Map);
  Value key = args.empty() ? Value::undefined() : args[0];
  const long idx = find_map_entry(rt, o, key);
  if (idx < 0) return Value::undefined();
  return o->map_entries[static_cast<size_t>(idx)].second;
}

Value weakmap_get(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::WeakMap);
  Value key = args.empty() ? Value::undefined() : args[0];
  const long idx = find_map_entry(rt, o, key);
  if (idx < 0) return Value::undefined();
  return o->map_entries[static_cast<size_t>(idx)].second;
}

Value map_set_method(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::Map);
  Value key = args.empty() ? Value::undefined() : args[0];
  Value value = args.size() > 1 ? args[1] : Value::undefined();
  return map_set_impl(rt, o, key, value);
}

Value weakmap_set_method(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::WeakMap);
  Value key = args.empty() ? Value::undefined() : args[0];
  if (!key.is_object() && !key.is_symbol()) throw_type(rt, "Invalid value used as weak map key");
  Value value = args.size() > 1 ? args[1] : Value::undefined();
  return map_set_impl(rt, o, key, value);
}

Value map_has_impl(Runtime::Impl& rt, const Value& this_arg, const Args& args, ObjectKind kind) {
  auto o = require_map_set(rt, this_arg, kind);
  Value key = args.empty() ? Value::undefined() : args[0];
  return Value::boolean(find_map_entry(rt, o, key) >= 0);
}
Value map_has(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_has_impl(rt, t, a, ObjectKind::Map); }
Value weakmap_has(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_has_impl(rt, t, a, ObjectKind::WeakMap); }
Value set_has(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_has_impl(rt, t, a, ObjectKind::Set); }
Value weakset_has(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_has_impl(rt, t, a, ObjectKind::WeakSet); }

Value map_delete_impl(Runtime::Impl& rt, const Value& this_arg, const Args& args, ObjectKind kind) {
  auto o = require_map_set(rt, this_arg, kind);
  Value key = args.empty() ? Value::undefined() : args[0];
  const long idx = find_map_entry(rt, o, key);
  if (idx < 0) return Value::boolean(false);
  o->map_entries.erase(o->map_entries.begin() + idx);
  return Value::boolean(true);
}
Value map_delete(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_delete_impl(rt, t, a, ObjectKind::Map); }
Value weakmap_delete(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_delete_impl(rt, t, a, ObjectKind::WeakMap); }
Value set_delete(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_delete_impl(rt, t, a, ObjectKind::Set); }
Value weakset_delete(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_delete_impl(rt, t, a, ObjectKind::WeakSet); }

Value map_clear_impl(Runtime::Impl& rt, const Value& this_arg, ObjectKind kind) {
  auto o = require_map_set(rt, this_arg, kind);
  o->map_entries.clear();
  return Value::undefined();
}
Value map_clear(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_clear_impl(rt, t, ObjectKind::Map); }
Value set_clear(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_clear_impl(rt, t, ObjectKind::Set); }

Value set_add(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::Set);
  Value v = args.empty() ? Value::undefined() : args[0];
  if (find_map_entry(rt, o, v) < 0) {
    o->map_entries.emplace_back(v.is_number() && v.number() == 0.0 ? Value::number(0.0) : v, Value::undefined());
  }
  return Value::object(o);
}
Value weakset_add(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::WeakSet);
  Value v = args.empty() ? Value::undefined() : args[0];
  if (!v.is_object() && !v.is_symbol()) throw_type(rt, "Invalid value used in weak set");
  if (find_map_entry(rt, o, v) < 0) o->map_entries.emplace_back(v, Value::undefined());
  return Value::object(o);
}

Value map_for_each_impl(Runtime::Impl& rt, const Value& this_arg, const Args& args, ObjectKind kind) {
  auto o = require_map_set(rt, this_arg, kind);
  if (args.empty() || !rt.is_callable(args[0])) throw_type(rt, "Callback is not a function");
  Value cb = args[0];
  Value this_binding = args.size() > 1 ? args[1] : Value::undefined();
  for (size_t i = 0; i < o->map_entries.size(); ++i) {
    rt.tick();
    if (i >= o->map_entries.size()) break;
    const auto entry = o->map_entries[i];
    const bool is_set = kind == ObjectKind::Set;
    rt.call(cb, this_binding, {is_set ? entry.first : entry.second, is_set ? entry.first : entry.first, Value::object(o)});
  }
  return Value::undefined();
}
Value map_for_each(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_for_each_impl(rt, t, a, ObjectKind::Map); }
Value set_for_each(Runtime::Impl& rt, const Value& t, const Args& a, bool) { return map_for_each_impl(rt, t, a, ObjectKind::Set); }

Value map_size_getter(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::Map);
  return Value::number(static_cast<double>(o->map_entries.size()));
}
Value set_size_getter(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  auto o = require_map_set(rt, this_arg, ObjectKind::Set);
  return Value::number(static_cast<double>(o->map_entries.size()));
}

Value map_iter(Runtime::Impl& rt, const Value& this_arg, int kind, int map_kind) {
  auto o = require_map_set(rt, this_arg, static_cast<ObjectKind>(map_kind));
  const std::shared_ptr<Object> proto = map_kind == static_cast<int>(ObjectKind::Map) ? rt.map_iter_proto : rt.set_iter_proto;
  return Value::object(create_iterator_object(rt, o, kind, proto));
}
Value map_entries_m(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_iter(rt, t, 2, static_cast<int>(ObjectKind::Map)); }
Value map_keys_m(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_iter(rt, t, 1, static_cast<int>(ObjectKind::Map)); }
Value map_values_m(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_iter(rt, t, 0, static_cast<int>(ObjectKind::Map)); }
Value set_entries_m(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_iter(rt, t, 2, static_cast<int>(ObjectKind::Set)); }
Value set_values_m(Runtime::Impl& rt, const Value& t, const Args&, bool) { return map_iter(rt, t, 0, static_cast<int>(ObjectKind::Set)); }

Value iterator_self(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  (void)rt;
  return this_arg;
}

// ---- RegExp ----

Value regexp_ctor(Runtime::Impl& rt, const Value&, const Args& args, bool construct) {
  const bool has_pat = !args.empty() && !args[0].is_undefined();
  const bool has_flags = args.size() > 1 && !args[1].is_undefined();
  if (args.size() > 1 && args[1].is_undefined()) { /* treated as no flags */ }
  if (has_pat && args[0].is_object() && args[0].obj()->kind == ObjectKind::RegExp && !has_flags) {
    if (!construct) return args[0];
    return regexp_create(rt, args[0].obj()->regex_pattern, args[0].obj()->regex_flags);
  }
  std::u16string pattern;
  if (has_pat) {
    if (args[0].is_object() && args[0].obj()->kind == ObjectKind::RegExp) pattern = args[0].obj()->regex_pattern;
    else pattern = rt.to_string(args[0]);
  }
  std::u16string flags;
  if (has_flags) flags = rt.to_string(args[1]);
  return regexp_create(rt, pattern, flags);
}

std::shared_ptr<Object> require_regexp(Runtime::Impl& rt, const Value& v) {
  if (!v.is_object() || !v.obj() || v.obj()->kind != ObjectKind::RegExp) {
    rt.throw_error("TypeError", "Method called on incompatible receiver");
  }
  return v.obj();
}

Value regexp_exec_method(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  std::vector<std::u16string> caps;
  std::vector<bool> flags_m;
  std::vector<int64_t> cs, ce;
  size_t ms = 0, me = 0;
  int idx = 0;
  if (!regexp_exec(rt, re, input, caps, ms, me, idx, &flags_m, &cs, &ce)) return Value::null();
  return build_match_array(rt, input, caps, flags_m, ms, re, cs, ce);
}

Value regexp_test_method(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  return Value::boolean(regexp_test(rt, re, input));
}

Value regexp_to_string(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (!this_arg.is_object()) throw_type(rt, "RegExp.prototype.toString requires an object");
  Value src = rt.get_property(this_arg, PropertyKey(u"source"));
  Value fl = rt.get_property(this_arg, PropertyKey(u"flags"));
  return rt.make_string(u"/" + rt.to_string(src) + u"/" + rt.to_string(fl));
}

bool regexp_has_flag(const std::shared_ptr<Object>& re, char16_t f) {
  for (char16_t c : re->regex_flags) if (c == f) return true;
  return false;
}

Value regexp_getter_flag(Runtime::Impl& rt, const Value& this_arg, char16_t flag, const char16_t* name) {
  if (!this_arg.is_object()) {
    (void)name;
    return Value::undefined();
  }
  Value v = rt.get_property(this_arg, PropertyKey(u"flags"));
  if (v.is_string()) {
    for (char16_t c : v.str()) if (c == flag) return Value::boolean(true);
    return Value::boolean(false);
  }
  return Value::boolean(false);
}

Value regexp_source_getter(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (!this_arg.is_object() || this_arg.obj()->kind != ObjectKind::RegExp) {
    return rt.make_string(u"(?:)");
  }
  return rt.make_string(this_arg.obj()->regex_pattern.empty() ? u"(?:)" : this_arg.obj()->regex_pattern);
}

Value regexp_flags_getter(Runtime::Impl& rt, const Value& this_arg, const Args&, bool) {
  if (!this_arg.is_object()) return rt.make_string(u"");
  std::u16string flags;
  static const char16_t order[6] = {u'd', u'g', u'i', u'm', u's', u'u'};
  static const char16_t* names[6] = {u"hasIndices", u"global", u"ignoreCase", u"multiline", u"dotAll", u"unicode"};
  for (int i = 0; i < 6; ++i) {
    Value v = rt.get_property(this_arg, PropertyKey(names[i]));
    if (rt.to_boolean(v)) flags.push_back(order[i]);
  }
  Value vy = rt.get_property(this_arg, PropertyKey(u"sticky"));
  if (rt.to_boolean(vy)) flags.push_back(u'y');
  return rt.make_string(std::move(flags));
}

Value regexp_sym_match(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  if (!regexp_has_flag(re, u'g')) return regexp_exec_method(rt, this_arg, {rt.make_string(input)}, false);
  rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(0.0), true);
  std::vector<Value> matches;
  for (;;) {
    rt.tick();
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, input, caps, ms, me, idx, &flags_m)) break;
    matches.push_back(rt.make_string(caps.empty() ? u"" : caps[0]));
    if (me == ms) {
      if (ms >= input.size()) break;
      rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(static_cast<double>(ms + 1)), true);
    }
  }
  rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(0.0), true);
  if (matches.empty()) return Value::null();
  return Value::object(rt.new_array(std::move(matches)));
}

Value regexp_sym_replace(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  Value replacer = args.size() > 1 ? args[1] : Value::undefined();
  return rt.make_string(string_replace_regexp(rt, re, input, replacer, true));
}

Value regexp_sym_search(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  Value prev = rt.get_property(this_arg, PropertyKey(u"lastIndex"));
  rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(0.0), true);
  std::vector<std::u16string> caps;
  size_t ms = 0, me = 0;
  int idx = 0;
  const bool found = regexp_exec(rt, re, input, caps, ms, me, idx, nullptr);
  rt.set_property(this_arg, PropertyKey(u"lastIndex"), prev, true);
  return Value::number(found ? static_cast<double>(ms) : -1.0);
}

Value regexp_sym_split(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  const uint32_t lim = args.size() > 1 && !args[1].is_undefined() ? to_u32(rt, args[1]) : 0xFFFFFFFFu;
  std::vector<Value> out;
  if (lim == 0) return Value::object(rt.new_array(std::move(out)));
  std::u16string flags = re->regex_flags;
  if (!regexp_has_flag(re, u'y')) flags.push_back(u'y');
  auto clone_val = regexp_create(rt, re->regex_pattern, flags);
  auto clone = clone_val.obj();
  if (input.empty()) {
    std::vector<std::u16string> caps;
    size_t ms = 0, me = 0;
    int idx = 0;
    rt.set_property(clone_val, PropertyKey(u"lastIndex"), Value::number(0.0), true);
    if (regexp_exec(rt, clone, input, caps, ms, me, idx, nullptr)) return Value::object(rt.new_array(std::move(out)));
    out.push_back(rt.make_string(u""));
    return Value::object(rt.new_array(std::move(out)));
  }
  size_t p = 0, q = 0;
  while (q < input.size()) {
    rt.tick();
    rt.set_property(clone_val, PropertyKey(u"lastIndex"), Value::number(static_cast<double>(q)), true);
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, clone, input, caps, ms, me, idx, &flags_m) || ms != q) {
      ++q;
      continue;
    }
    size_t e = std::min(me, input.size());
    if (e == p) {
      ++q;
      continue;
    }
    if (out.size() >= lim) break;
    out.push_back(rt.make_string(input.substr(p, q - p)));
    if (out.size() >= lim) break;
    for (size_t i = 1; i < caps.size(); ++i) {
      if (out.size() >= lim) break;
      if (i < flags_m.size() && !flags_m[i]) out.push_back(Value::undefined());
      else out.push_back(rt.make_string(caps[i]));
    }
    p = e;
    q = p;
  }
  if (out.size() < lim) out.push_back(rt.make_string(input.substr(p)));
  return Value::object(rt.new_array(std::move(out)));
}

Value regexp_sym_match_all(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  auto re = require_regexp(rt, this_arg);
  if (!regexp_has_flag(re, u'g')) throw_type(rt, "String.prototype.matchAll called with a non-global RegExp argument");
  const std::u16string input = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(0.0), true);
  std::vector<Value> matches;
  for (;;) {
    rt.tick();
    std::vector<std::u16string> caps;
    std::vector<bool> flags_m;
    std::vector<int64_t> cs, ce;
    size_t ms = 0, me = 0;
    int idx = 0;
    if (!regexp_exec(rt, re, input, caps, ms, me, idx, &flags_m, &cs, &ce)) break;
    matches.push_back(build_match_array(rt, input, caps, flags_m, ms, re, cs, ce));
    if (me == ms) {
      if (ms >= input.size()) break;
      rt.set_property(this_arg, PropertyKey(u"lastIndex"), Value::number(static_cast<double>(ms + 1)), true);
    }
  }
  auto arr = rt.new_array(std::move(matches));
  return Value::object(create_iterator_object(rt, arr, 0, rt.array_iter_proto));
}



// ---- Promise ----

std::shared_ptr<Object> promise_new(Runtime::Impl& rt) {
  auto p = rt.new_object(ObjectKind::Promise, rt.promise_proto);
  p->promise_state = 0;
  p->promise_value = Value::undefined();
  return p;
}

void enqueue_promise_reaction(Runtime::Impl& rt, int state, const Value& value,
                              const std::shared_ptr<PromiseReaction>& reaction) {
  rt.microtasks.push_back([&rt, state, value, reaction]() {
    if (state == 1) {
      if (rt.is_callable(reaction->on_fulfilled)) {
        try {
          Value r = rt.call(reaction->on_fulfilled, Value::undefined(), {value});
          if (reaction->resolve_result) reaction->resolve_result(r);
        } catch (const ThrowException& e) {
          if (reaction->reject_result) reaction->reject_result(e.value);
        }
      } else if (reaction->resolve_result) {
        reaction->resolve_result(value);
      }
    } else {
      if (rt.is_callable(reaction->on_rejected)) {
        try {
          Value r = rt.call(reaction->on_rejected, Value::undefined(), {value});
          if (reaction->resolve_result) reaction->resolve_result(r);
        } catch (const ThrowException& e) {
          if (reaction->reject_result) reaction->reject_result(e.value);
        }
      } else if (reaction->reject_result) {
        reaction->reject_result(value);
      }
    }
  });
}

void flush_promise_reactions(Runtime::Impl& rt, const std::shared_ptr<Object>& p) {
  auto reactions = std::move(p->reactions);
  p->reactions.clear();
  for (const auto& r : reactions) enqueue_promise_reaction(rt, p->promise_state, p->promise_value, r);
}

void resolve_promise(Runtime::Impl& rt, const std::shared_ptr<Object>& p, const Value& value);
void reject_promise(Runtime::Impl& rt, const std::shared_ptr<Object>& p, const Value& reason);

std::pair<Value, Value> make_promise_resolvers(Runtime::Impl& rt, const std::shared_ptr<Object>& p,
                                               std::shared_ptr<bool> guard) {
  if (!guard) guard = std::make_shared<bool>(false);
  auto resolve_fn = rt.new_native("", 1,
      [p, guard](Runtime::Impl& rt2, const Value&, const Args& args, bool) -> Value {
        if (*guard) return Value::undefined();
        *guard = true;
        resolve_promise(rt2, p, args.empty() ? Value::undefined() : args[0]);
        return Value::undefined();
      }, false);
  auto reject_fn = rt.new_native("", 1,
      [p, guard](Runtime::Impl& rt2, const Value&, const Args& args, bool) -> Value {
        if (*guard) return Value::undefined();
        *guard = true;
        reject_promise(rt2, p, args.empty() ? Value::undefined() : args[0]);
        return Value::undefined();
      }, false);
  return {Value::object(resolve_fn), Value::object(reject_fn)};
}

void reject_promise(Runtime::Impl& rt, const std::shared_ptr<Object>& p, const Value& reason) {
  if (p->promise_state != 0) return;
  p->promise_state = 2;
  p->promise_value = reason;
  flush_promise_reactions(rt, p);
}

void resolve_promise(Runtime::Impl& rt, const std::shared_ptr<Object>& p, const Value& value) {
  if (p->promise_state != 0) return;
  if (value.is_object()) {
    auto vo = value.obj();
    if (vo == p) {
      reject_promise(rt, p, rt.make_error("TypeError", "Chaining cycle detected for promise"));
      return;
    }
    if (vo->kind == ObjectKind::Promise) {
      if (vo->promise_state == 1) {
        resolve_promise(rt, p, vo->promise_value);
        return;
      }
      if (vo->promise_state == 2) {
        reject_promise(rt, p, vo->promise_value);
        return;
      }
      vo->promise_handled = true;
      auto reaction = std::make_shared<PromiseReaction>();
      std::weak_ptr<Object> wp = p;
      Runtime::Impl* rtp = &rt;
      reaction->resolve_result = [rtp, wp](const Value& v) {
        auto sp = wp.lock();
        if (sp) resolve_promise(*rtp, sp, v);
      };
      reaction->reject_result = [rtp, wp](const Value& v) {
        auto sp = wp.lock();
        if (sp) reject_promise(*rtp, sp, v);
      };
      vo->reactions.push_back(reaction);
      return;
    }
    Value then_v;
    try {
      then_v = rt.get_property(value, PropertyKey(u"then"));
    } catch (const ThrowException& e) {
      reject_promise(rt, p, e.value);
      return;
    }
    if (rt.is_callable(then_v)) {
      auto guard = std::make_shared<bool>(false);
      auto res = make_promise_resolvers(rt, p, guard);
      try {
        rt.call(then_v, value, {res.first, res.second});
      } catch (const ThrowException& e) {
        if (!*guard) {
          *guard = true;
          reject_promise(rt, p, e.value);
        }
      }
      return;
    }
  }
  p->promise_state = 1;
  p->promise_value = value;
  flush_promise_reactions(rt, p);
}

Value promise_resolve_value(Runtime::Impl& rt, const Value& v) {
  if (v.is_object() && v.obj()->kind == ObjectKind::Promise) return v;
  auto p = promise_new(rt);
  resolve_promise(rt, p, v);
  return Value::object(p);
}

Value promise_ctor(Runtime::Impl& rt, const Value&, const Args& args, bool construct) {
  if (!construct) rt.throw_error("TypeError", "Promise constructor cannot be invoked without 'new'");
  Value executor = args.empty() ? Value::undefined() : args[0];
  if (!rt.is_callable(executor)) throw_type(rt, "Promise resolver is not a function");
  auto p = promise_new(rt);
  auto guard = std::make_shared<bool>(false);
  auto res = make_promise_resolvers(rt, p, guard);
  try {
    rt.call(executor, Value::undefined(), {res.first, res.second});
  } catch (const ThrowException& e) {
    if (!*guard) {
      *guard = true;
      reject_promise(rt, p, e.value);
    }
  }
  return Value::object(p);
}

Value promise_then_impl(Runtime::Impl& rt, const Value& this_arg, const Value& on_fulfilled,
                        const Value& on_rejected) {
  if (!this_arg.is_object() || this_arg.obj()->kind != ObjectKind::Promise) {
    rt.throw_error("TypeError", "Promise.prototype.then called on incompatible receiver");
  }
  auto p = this_arg.obj();
  p->promise_handled = true;
  auto child = promise_new(rt);
  auto guard = std::make_shared<bool>(false);
  auto res = make_promise_resolvers(rt, child, guard);
  auto reaction = std::make_shared<PromiseReaction>();
  reaction->on_fulfilled = on_fulfilled;
  reaction->on_rejected = on_rejected;
  Runtime::Impl* rtp = &rt;
  reaction->resolve_result = [rtp, res](const Value& v) {
    try {
      rtp->call(res.first, Value::undefined(), {v});
    } catch (const ThrowException&) {
    }
  };
  reaction->reject_result = [rtp, res](const Value& v) {
    try {
      rtp->call(res.second, Value::undefined(), {v});
    } catch (const ThrowException&) {
    }
  };
  if (p->promise_state == 0) p->reactions.push_back(reaction);
  else enqueue_promise_reaction(rt, p->promise_state, p->promise_value, reaction);
  return Value::object(child);
}

Value promise_proto_then(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  return promise_then_impl(rt, this_arg,
                           args.size() > 0 ? args[0] : Value::undefined(),
                           args.size() > 1 ? args[1] : Value::undefined());
}

Value promise_proto_catch(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (!this_arg.is_object()) throw_type(rt, "Promise.prototype.catch called on incompatible receiver");
  Value then_fn = rt.get_property(this_arg, PropertyKey(u"then"));
  if (!rt.is_callable(then_fn)) throw_type(rt, "then is not a function");
  return rt.call(then_fn, this_arg, {Value::undefined(), args.empty() ? Value::undefined() : args[0]});
}

Value promise_proto_finally(Runtime::Impl& rt, const Value& this_arg, const Args& args, bool) {
  if (!this_arg.is_object()) throw_type(rt, "Promise.prototype.finally called on incompatible receiver");
  Value then_fn = rt.get_property(this_arg, PropertyKey(u"then"));
  if (!rt.is_callable(then_fn)) throw_type(rt, "then is not a function");
  Value on_finally = args.empty() ? Value::undefined() : args[0];
  auto on_ok = rt.new_native("", 1, [on_finally](Runtime::Impl& r, const Value&, const Args& a, bool) -> Value {
    if (r.is_callable(on_finally)) r.call(on_finally, Value::undefined(), {});
    return a.empty() ? Value::undefined() : a[0];
  }, false);
  auto on_err = rt.new_native("", 1, [on_finally](Runtime::Impl& r, const Value&, const Args& a, bool) -> Value {
    if (r.is_callable(on_finally)) r.call(on_finally, Value::undefined(), {});
    if (!a.empty()) r.throw_value(a[0]);
    return Value::undefined();
  }, false);
  return rt.call(then_fn, this_arg, {Value::object(on_ok), Value::object(on_err)});
}

Value promise_static_resolve(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return promise_resolve_value(rt, args.empty() ? Value::undefined() : args[0]);
}

Value promise_static_reject(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  auto p = promise_new(rt);
  reject_promise(rt, p, args.empty() ? Value::undefined() : args[0]);
  return Value::object(p);
}

Value promise_static_all(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const Value iter = args.empty() ? Value::undefined() : args[0];
  auto child = promise_new(rt);
  auto items = rt.collect_iterable(iter);
  if (items.empty()) {
    resolve_promise(rt, child, Value::object(rt.new_array({})));
    return Value::object(child);
  }
  auto results = std::make_shared<std::vector<Value>>(items.size(), Value::undefined());
  auto remaining = std::make_shared<size_t>(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    Value resolved = promise_resolve_value(rt, items[i]);
    auto on_ok = rt.new_native("", 1,
        [results, remaining, child, i](Runtime::Impl& r, const Value&, const Args& a, bool) -> Value {
          (*results)[i] = a.empty() ? Value::undefined() : a[0];
          if (--(*remaining) == 0) {
            resolve_promise(r, child, Value::object(r.new_array(*results)));
          }
          return Value::undefined();
        }, false);
    auto on_err = rt.new_native("", 1,
        [child](Runtime::Impl& r, const Value&, const Args& a, bool) -> Value {
          reject_promise(r, child, a.empty() ? Value::undefined() : a[0]);
          return Value::undefined();
        }, false);
    promise_then_impl(rt, resolved, Value::object(on_ok), Value::object(on_err));
  }
  return Value::object(child);
}

Value promise_static_race(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const Value iter = args.empty() ? Value::undefined() : args[0];
  auto child = promise_new(rt);
  auto items = rt.collect_iterable(iter);
  auto guard = std::make_shared<bool>(false);
  auto res = make_promise_resolvers(rt, child, guard);
  for (const auto& item : items) {
    Value resolved = promise_resolve_value(rt, item);
    promise_then_impl(rt, resolved, res.first, res.second);
  }
  return Value::object(child);
}

// ---- JSON ----

Value json_parse_method(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const std::u16string text = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  return json_parse(rt, text);
}

Value json_stringify_method(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  const Value value = args.size() > 0 ? args[0] : Value::undefined();
  const Value replacer = args.size() > 1 ? args[1] : Value::undefined();
  const Value space = args.size() > 2 ? args[2] : Value::undefined();
  bool ok = true;
  std::u16string out = json_stringify(rt, value, replacer, space, ok);
  if (!ok) return Value::undefined();
  return rt.make_string(std::move(out));
}

// ---- Console ----

Value console_write(Runtime::Impl& rt, ConsoleLevel level, const Args& args) {
  std::u16string line;
  for (size_t i = 0; i < args.size(); ++i) {
    if (i) line.push_back(u' ');
    try {
      line += rt.to_string(args[i]);
    } catch (const ThrowException&) {
      line += u"[unprintable]";
    }
  }
  ConsoleEntry entry;
  entry.level = level;
  entry.text = u16_to_utf8(line);
  if (rt.console.size() >= 1000) rt.console.erase(rt.console.begin());
  rt.console.push_back(entry);
  if (rt.console_cb) rt.console_cb(entry);
  return Value::undefined();
}

Value console_log(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return console_write(rt, ConsoleLevel::Log, args);
}
Value console_warn(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return console_write(rt, ConsoleLevel::Warn, args);
}
Value console_error(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return console_write(rt, ConsoleLevel::Error, args);
}

// ---- Global numeric / URI functions ----

Value parse_int_impl(Runtime::Impl& rt, const Args& args) {
  const std::u16string s = trim_ws(rt.to_string(args.empty() ? Value::undefined() : args[0]));
  size_t i = 0;
  bool neg = false;
  if (i < s.size() && (s[i] == u'+' || s[i] == u'-')) {
    neg = s[i] == u'-';
    ++i;
  }
  int radix = 0;
  if (args.size() > 1 && !args[1].is_undefined()) {
    radix = static_cast<int>(to_i32(rt, args[1]));
  }
  bool strip_prefix = true;
  if (radix != 0) {
    if (radix < 2 || radix > 36) return Value::number(std::numeric_limits<double>::quiet_NaN());
    if (radix != 16) strip_prefix = false;
  } else {
    radix = 10;
  }
  if (strip_prefix && i + 1 < s.size() && s[i] == u'0' && (s[i + 1] == u'x' || s[i + 1] == u'X')) {
    radix = 16;
    i += 2;
  }
  double result = 0.0;
  bool any = false;
  for (; i < s.size(); ++i) {
    const char16_t c = s[i];
    int d = -1;
    if (c >= u'0' && c <= u'9') d = static_cast<int>(c - u'0');
    else if (c >= u'a' && c <= u'z') d = static_cast<int>(c - u'a') + 10;
    else if (c >= u'A' && c <= u'Z') d = static_cast<int>(c - u'A') + 10;
    if (d < 0 || d >= radix) break;
    any = true;
    result = result * static_cast<double>(radix) + static_cast<double>(d);
  }
  if (!any) return Value::number(std::numeric_limits<double>::quiet_NaN());
  return Value::number(neg ? -result : result);
}

Value global_parse_int(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return parse_int_impl(rt, args);
}

Value global_parse_float(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  std::u16string s = trim_ws(rt.to_string(args.empty() ? Value::undefined() : args[0]));
  size_t i = 0;
  std::string prefix;
  bool neg = false;
  if (i < s.size() && (s[i] == u'+' || s[i] == u'-')) {
    if (s[i] == u'-') { neg = true; prefix.push_back('-'); }
    ++i;
  }
  if (s.compare(i, 8, u"Infinity") == 0) {
    return Value::number(neg ? -std::numeric_limits<double>::infinity() : std::numeric_limits<double>::infinity());
  }
  const size_t int_start = i;
  while (i < s.size() && s[i] >= u'0' && s[i] <= u'9') {
    prefix.push_back(static_cast<char>(s[i]));
    ++i;
  }
  const bool has_int = i > int_start;
  bool has_frac = false;
  if (i < s.size() && s[i] == u'.') {
    const size_t frac_pos = i;
    ++i;
    std::string frac;
    while (i < s.size() && s[i] >= u'0' && s[i] <= u'9') {
      frac.push_back(static_cast<char>(s[i]));
      ++i;
    }
    if (has_int || !frac.empty()) {
      prefix.push_back('.');
      prefix += frac;
      has_frac = true;
    } else {
      i = frac_pos;
    }
  }
  if (!has_int && !has_frac) {
    // No digits yet: may still be ".5" handled above; otherwise invalid.
    return Value::number(std::numeric_limits<double>::quiet_NaN());
  }
  if (i < s.size() && (s[i] == u'e' || s[i] == u'E')) {
    size_t j = i + 1;
    std::string exp;
    exp.push_back('e');
    if (j < s.size() && (s[j] == u'+' || s[j] == u'-')) {
      exp.push_back(static_cast<char>(s[j]));
      ++j;
    }
    size_t digits = 0;
    while (j < s.size() && s[j] >= u'0' && s[j] <= u'9') {
      exp.push_back(static_cast<char>(s[j]));
      ++j;
      ++digits;
    }
    if (digits > 0) {
      prefix += exp;
      i = j;
    }
  }
  (void)i;
  char* end = nullptr;
  const double d = std::strtod(prefix.c_str(), &end);
  if (end == prefix.c_str()) return Value::number(std::numeric_limits<double>::quiet_NaN());
  return Value::number(d);
}

Value global_is_nan(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return Value::boolean(std::isnan(rt.to_number(args.empty() ? Value::undefined() : args[0])));
}
Value global_is_finite(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  return Value::boolean(std::isfinite(rt.to_number(args.empty() ? Value::undefined() : args[0])));
}

std::u16string percent_encode(const std::u16string& str, bool component) {
  const std::string bytes = u16_to_utf8(str);
  static const char* hex = "0123456789ABCDEF";
  auto unreserved = [](unsigned char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
           c == '-' || c == '_' || c == '.' || c == '!' || c == '~' || c == '*' || c == '\'' ||
           c == '(' || c == ')';
  };
  auto reserved = [](unsigned char c) {
    switch (c) {
      case ';': case ',': case '/': case '?': case ':': case '@': case '&': case '=':
      case '+': case '$': case '#': return true;
      default: return false;
    }
  };
  std::string out;
  for (char ch : bytes) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (unreserved(c) || (!component && reserved(c))) {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(hex[(c >> 4) & 0xF]);
      out.push_back(hex[c & 0xF]);
    }
  }
  return utf8_to_u16(out);
}

bool valid_utf8(const std::string& s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) { ++i; continue; }
    size_t n = 0;
    if ((c & 0xE0) == 0xC0) n = 1;
    else if ((c & 0xF0) == 0xE0) n = 2;
    else if ((c & 0xF8) == 0xF0) n = 3;
    else return false;
    if (i + n >= s.size()) return false;
    for (size_t k = 1; k <= n; ++k) {
      if ((static_cast<unsigned char>(s[i + k]) & 0xC0) != 0x80) return false;
    }
    i += n + 1;
  }
  return true;
}

int hex_val(char16_t c) {
  if (c >= u'0' && c <= u'9') return static_cast<int>(c - u'0');
  if (c >= u'a' && c <= u'f') return static_cast<int>(c - u'a') + 10;
  if (c >= u'A' && c <= u'F') return static_cast<int>(c - u'A') + 10;
  return -1;
}

Value percent_decode(Runtime::Impl& rt, const std::u16string& s, bool component) {
  std::u16string out;
  std::string pending;
  auto flush = [&]() {
    if (pending.empty()) return;
    if (!valid_utf8(pending)) rt.throw_error("URIError", "URI malformed");
    out += utf8_to_u16(pending);
    pending.clear();
  };
  auto reserved_uri = [](unsigned char c) {
    switch (c) {
      case ';': case ',': case '/': case '?': case ':': case '@': case '&': case '=':
      case '+': case '$': case '#': return true;
      default: return false;
    }
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == u'%') {
      if (i + 2 >= s.size()) rt.throw_error("URIError", "URI malformed");
      const int h1 = hex_val(s[i + 1]);
      const int h2 = hex_val(s[i + 2]);
      if (h1 < 0 || h2 < 0) rt.throw_error("URIError", "URI malformed");
      const unsigned char b = static_cast<unsigned char>((h1 << 4) | h2);
      if (!component && reserved_uri(b)) {
        flush();
        out.push_back(u'%');
        out.push_back(s[i + 1]);
        out.push_back(s[i + 2]);
      } else {
        pending.push_back(static_cast<char>(b));
      }
      i += 2;
    } else {
      flush();
      out.push_back(s[i]);
    }
  }
  flush();
  return rt.make_string(std::move(out));
}

Value uri_wrapper(Runtime::Impl& rt, const Args& args, int mode) {
  const std::u16string s = rt.to_string(args.empty() ? Value::undefined() : args[0]);
  if (mode == 0) return rt.make_string(percent_encode(s, false));
  if (mode == 1) return rt.make_string(percent_encode(s, true));
  if (mode == 2) return percent_decode(rt, s, false);
  return percent_decode(rt, s, true);
}
Value encode_uri(Runtime::Impl& rt, const Value&, const Args& a, bool) { return uri_wrapper(rt, a, 0); }
Value encode_uri_component(Runtime::Impl& rt, const Value&, const Args& a, bool) { return uri_wrapper(rt, a, 1); }
Value decode_uri(Runtime::Impl& rt, const Value&, const Args& a, bool) { return uri_wrapper(rt, a, 2); }
Value decode_uri_component(Runtime::Impl& rt, const Value&, const Args& a, bool) { return uri_wrapper(rt, a, 3); }

// ---- eval ----

Value eval_native(Runtime::Impl& rt, const Value&, const Args& args, bool) {
  if (!rt.config.allow_eval) {
    rt.throw_error("EvalError", "eval is disabled by the sandbox");
  }
  if (args.empty()) return Value::undefined();
  if (!args[0].is_string()) return args[0];
  std::shared_ptr<ast::Program> prog;
  std::string perr;
  if (!ast::parse_program(args[0].str(), u"eval", prog, perr)) {
    rt.throw_error("SyntaxError", perr);
  }
  if (!prog || !prog->body) return Value::undefined();
  auto saved = rt.active_program;
  rt.active_program = prog;
  auto res = std::make_shared<Value>(Value::undefined());
  try {
    const bool strict_eval = prog->strict;
    auto eval_env = rt.make_block_env(rt.global_env);
    eval_env->strict = strict_eval;
    rt.hoist_block_lexical(*prog->body, eval_env);
    rt.hoist_declarations(*prog->body, strict_eval ? eval_env : rt.global_env, false);
    Runtime::Impl::Completion c = rt.eval_block_statements(*prog->body, eval_env);
    *res = c.value.is_empty() ? Value::undefined() : c.value;
  } catch (...) {
    rt.active_program = saved;
    throw;
  }
  rt.active_program = saved;
  return *res;
}



void install_builtins(Runtime::Impl& rt) {
  // Well-known symbols must exist before any prototype that references them.
  rt.sym_iterator = rt.make_symbol(u"Symbol.iterator", true);
  rt.sym_async_iterator = rt.make_symbol(u"Symbol.asyncIterator", true);
  rt.sym_to_string_tag = rt.make_symbol(u"Symbol.toStringTag", true);
  rt.sym_has_instance = rt.make_symbol(u"Symbol.hasInstance", true);
  rt.sym_to_primitive = rt.make_symbol(u"Symbol.toPrimitive", true);
  rt.sym_is_concat_spreadable = rt.make_symbol(u"Symbol.isConcatSpreadable", true);
  rt.sym_species = rt.make_symbol(u"Symbol.species", true);
  rt.sym_match = rt.make_symbol(u"Symbol.match", true);
  rt.sym_match_all = rt.make_symbol(u"Symbol.matchAll", true);
  rt.sym_replace = rt.make_symbol(u"Symbol.replace", true);
  rt.sym_search = rt.make_symbol(u"Symbol.search", true);
  rt.sym_split = rt.make_symbol(u"Symbol.split", true);
  rt.sym_unscopables = rt.make_symbol(u"Symbol.unscopables", true);

  // ---- Object ----
  auto objectCtor = setup_ctor(rt, u"Object", 1, object_ctor, rt.object_proto);
  define_method(rt, objectCtor, u"keys", 1, object_keys);
  define_method(rt, objectCtor, u"values", 1, object_values);
  define_method(rt, objectCtor, u"entries", 1, object_entries);
  define_method(rt, objectCtor, u"assign", 2, object_assign);
  define_method(rt, objectCtor, u"create", 2, object_create);
  define_method(rt, objectCtor, u"defineProperty", 3, object_define_property);
  define_method(rt, objectCtor, u"defineProperties", 2, object_define_properties);
  define_method(rt, objectCtor, u"getOwnPropertyDescriptor", 2, object_get_own_prop_desc);
  define_method(rt, objectCtor, u"getOwnPropertyDescriptors", 1, object_get_own_prop_descs);
  define_method(rt, objectCtor, u"getOwnPropertyNames", 1, object_get_own_prop_names);
  define_method(rt, objectCtor, u"getOwnPropertySymbols", 1, object_get_own_prop_symbols);
  define_method(rt, objectCtor, u"getPrototypeOf", 1, object_get_prototype_of);
  define_method(rt, objectCtor, u"setPrototypeOf", 2, object_set_prototype_of);
  define_method(rt, objectCtor, u"freeze", 1, object_freeze);
  define_method(rt, objectCtor, u"seal", 1, object_seal);
  define_method(rt, objectCtor, u"preventExtensions", 1, object_prevent_ext);
  define_method(rt, objectCtor, u"isFrozen", 1, object_is_frozen);
  define_method(rt, objectCtor, u"isSealed", 1, object_is_sealed);
  define_method(rt, objectCtor, u"isExtensible", 1, object_is_extensible);
  define_method(rt, objectCtor, u"is", 2, object_is);
  define_method(rt, objectCtor, u"fromEntries", 1, object_from_entries);
  define_method(rt, objectCtor, u"hasOwn", 2, object_has_own);
  define_method(rt, rt.object_proto, u"toString", 0, object_proto_to_string);
  define_method(rt, rt.object_proto, u"toLocaleString", 0, object_proto_to_locale);
  define_method(rt, rt.object_proto, u"valueOf", 0, object_proto_value_of);
  define_method(rt, rt.object_proto, u"hasOwnProperty", 1, object_proto_has_own);
  define_method(rt, rt.object_proto, u"isPrototypeOf", 1, object_proto_is_proto_of);
  define_method(rt, rt.object_proto, u"propertyIsEnumerable", 1, object_proto_prop_is_enum);
  {
    auto get_proto_fn = rt.new_native("get __proto__", 0, [](Runtime::Impl& r, const Value& t, const Args&, bool) -> Value {
      auto o = r.to_object(t);
      return o->prototype ? Value::object(o->prototype) : Value::null();
    }, false);
    auto set_proto_fn = rt.new_native("set __proto__", 1, [](Runtime::Impl& r, const Value& t, const Args& a, bool) -> Value {
      (void)r;
      if (!t.is_object() || a.empty()) return Value::undefined();
      if (a[0].is_null()) t.obj()->prototype = nullptr;
      else if (a[0].is_object()) t.obj()->prototype = a[0].obj();
      else return Value::undefined();
      return Value::undefined();
    }, false);
    Property p;
    p.accessor = true;
    p.getter = Value::object(get_proto_fn);
    p.setter = Value::object(set_proto_fn);
    p.enumerable = false;
    p.configurable = true;
    rt.define_property(rt.object_proto, PropertyKey(u"__proto__"), std::move(p));
  }

  // ---- Function ----
  auto functionCtor = setup_ctor(rt, u"Function", 1, function_ctor, rt.function_proto);
  rt.define_data(rt.function_proto, PropertyKey(u"length"), Value::number(0.0), false, false, true);
  rt.define_data(rt.function_proto, PropertyKey(u"name"), rt.make_string(u""), false, false, true);
  define_method(rt, rt.function_proto, u"call", 1, function_proto_call);
  define_method(rt, rt.function_proto, u"apply", 2, function_proto_apply);
  define_method(rt, rt.function_proto, u"bind", 1, function_proto_bind);
  define_method(rt, rt.function_proto, u"toString", 0, function_proto_to_string);
  (void)functionCtor;

  // ---- Array ----
  auto arrayCtor = setup_ctor(rt, u"Array", 1, array_ctor, rt.array_proto);
  define_method(rt, arrayCtor, u"isArray", 1, array_is_array);
  define_method(rt, arrayCtor, u"of", 0, array_of);
  define_method(rt, arrayCtor, u"from", 1, array_from);
  define_method(rt, rt.array_proto, u"at", 1, array_at);
  define_method(rt, rt.array_proto, u"concat", 1, array_concat);
  define_method(rt, rt.array_proto, u"copyWithin", 2, array_copy_within);
  define_method(rt, rt.array_proto, u"entries", 0, array_entries);
  define_method(rt, rt.array_proto, u"every", 1, array_every);
  define_method(rt, rt.array_proto, u"fill", 1, array_fill);
  define_method(rt, rt.array_proto, u"filter", 1, array_filter);
  define_method(rt, rt.array_proto, u"find", 1, array_find);
  define_method(rt, rt.array_proto, u"findIndex", 1, array_find_index);
  define_method(rt, rt.array_proto, u"flat", 0, array_flat);
  define_method(rt, rt.array_proto, u"flatMap", 1, array_flat_map);
  define_method(rt, rt.array_proto, u"forEach", 1, array_for_each);
  define_method(rt, rt.array_proto, u"includes", 1, array_includes);
  define_method(rt, rt.array_proto, u"indexOf", 1, array_index_of);
  define_method(rt, rt.array_proto, u"join", 1, array_join);
  define_method(rt, rt.array_proto, u"keys", 0, array_keys);
  define_method(rt, rt.array_proto, u"lastIndexOf", 1, array_last_index_of);
  define_method(rt, rt.array_proto, u"map", 1, array_map);
  define_method(rt, rt.array_proto, u"pop", 0, array_pop);
  define_method(rt, rt.array_proto, u"push", 1, array_push);
  define_method(rt, rt.array_proto, u"reduce", 1, array_reduce);
  define_method(rt, rt.array_proto, u"reduceRight", 1, array_reduce_right);
  define_method(rt, rt.array_proto, u"reverse", 0, array_reverse);
  define_method(rt, rt.array_proto, u"shift", 0, array_shift);
  define_method(rt, rt.array_proto, u"slice", 2, array_slice);
  define_method(rt, rt.array_proto, u"some", 1, array_some);
  define_method(rt, rt.array_proto, u"sort", 1, array_sort);
  define_method(rt, rt.array_proto, u"splice", 2, array_splice);
  define_method(rt, rt.array_proto, u"toLocaleString", 0, array_to_locale_string);
  define_method(rt, rt.array_proto, u"toString", 0, array_to_string);
  define_method(rt, rt.array_proto, u"unshift", 1, array_unshift);
  define_method(rt, rt.array_proto, u"values", 0, array_values);
  define_method_sym(rt, rt.array_proto, rt.sym_iterator, 0, array_values);
  rt.define_data(rt.array_proto, PropertyKey::from_symbol(rt.sym_unscopables), Value::undefined(), false, false, true);

  // ---- String ----
  auto stringCtor = setup_ctor(rt, u"String", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool c) { return string_ctor(r, a, c); }, rt.string_proto);
  define_method(rt, stringCtor, u"fromCharCode", 1, string_from_char_code);
  define_method(rt, stringCtor, u"fromCodePoint", 1, string_from_code_point);
  define_method(rt, stringCtor, u"raw", 1, string_raw);
  define_method(rt, rt.string_proto, u"at", 1, string_at);
  define_method(rt, rt.string_proto, u"charAt", 1, string_char_at);
  define_method(rt, rt.string_proto, u"charCodeAt", 1, string_char_code_at);
  define_method(rt, rt.string_proto, u"codePointAt", 1, string_code_point_at);
  define_method(rt, rt.string_proto, u"concat", 1, string_concat);
  define_method(rt, rt.string_proto, u"endsWith", 1, string_ends_with);
  define_method(rt, rt.string_proto, u"includes", 1, string_includes);
  define_method(rt, rt.string_proto, u"indexOf", 1, string_index_of);
  define_method(rt, rt.string_proto, u"lastIndexOf", 1, string_last_index_of);
  define_method(rt, rt.string_proto, u"localeCompare", 1, string_locale_compare);
  define_method(rt, rt.string_proto, u"match", 1, string_match);
  define_method(rt, rt.string_proto, u"matchAll", 1, string_match_all);
  define_method(rt, rt.string_proto, u"normalize", 0, string_normalize);
  define_method(rt, rt.string_proto, u"padEnd", 1, string_pad_end);
  define_method(rt, rt.string_proto, u"padStart", 1, string_pad_start);
  define_method(rt, rt.string_proto, u"repeat", 1, string_repeat);
  define_method(rt, rt.string_proto, u"replace", 2, string_replace);
  define_method(rt, rt.string_proto, u"replaceAll", 2, string_replace_all);
  define_method(rt, rt.string_proto, u"search", 1, string_search);
  define_method(rt, rt.string_proto, u"slice", 2, string_slice);
  define_method(rt, rt.string_proto, u"split", 2, string_split);
  define_method(rt, rt.string_proto, u"startsWith", 1, string_starts_with);
  define_method(rt, rt.string_proto, u"substr", 2, string_substr);
  define_method(rt, rt.string_proto, u"substring", 2, string_substring);
  define_method(rt, rt.string_proto, u"toLocaleLowerCase", 0, string_to_lower);
  define_method(rt, rt.string_proto, u"toLocaleUpperCase", 0, string_to_upper);
  define_method(rt, rt.string_proto, u"toLowerCase", 0, string_to_lower);
  define_method(rt, rt.string_proto, u"toString", 0, string_proto_to_string);
  define_method(rt, rt.string_proto, u"toUpperCase", 0, string_to_upper);
  define_method(rt, rt.string_proto, u"trim", 0, string_trim);
  define_method(rt, rt.string_proto, u"trimEnd", 0, string_trim_end);
  define_method(rt, rt.string_proto, u"trimStart", 0, string_trim_start);
  define_method(rt, rt.string_proto, u"valueOf", 0, string_proto_to_string);
  define_method_sym(rt, rt.string_proto, rt.sym_iterator, 0, string_iterator_method);

  // ---- Number ----
  auto numberCtor = setup_ctor(rt, u"Number", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool c) { return number_ctor(r, a, c); }, rt.number_proto);
  define_method(rt, numberCtor, u"isNaN", 1, number_is_nan);
  define_method(rt, numberCtor, u"isFinite", 1, number_is_finite);
  define_method(rt, numberCtor, u"isInteger", 1, number_is_integer);
  define_method(rt, numberCtor, u"isSafeInteger", 1, number_is_safe_integer);
  define_method(rt, numberCtor, u"parseInt", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return parse_int_impl(r, a); });
  define_method(rt, numberCtor, u"parseFloat", 1, global_parse_float);
  define_value(rt, numberCtor, u"EPSILON", Value::number(2.220446049250313e-16), false, false, false);
  define_value(rt, numberCtor, u"MAX_VALUE", Value::number(1.7976931348623157e308), false, false, false);
  define_value(rt, numberCtor, u"MIN_VALUE", Value::number(5e-324), false, false, false);
  define_value(rt, numberCtor, u"MAX_SAFE_INTEGER", Value::number(9007199254740991.0), false, false, false);
  define_value(rt, numberCtor, u"MIN_SAFE_INTEGER", Value::number(-9007199254740991.0), false, false, false);
  define_value(rt, numberCtor, u"NaN", Value::number(std::numeric_limits<double>::quiet_NaN()), false, false, false);
  define_value(rt, numberCtor, u"POSITIVE_INFINITY", Value::number(std::numeric_limits<double>::infinity()), false, false, false);
  define_value(rt, numberCtor, u"NEGATIVE_INFINITY", Value::number(-std::numeric_limits<double>::infinity()), false, false, false);
  define_method(rt, rt.number_proto, u"toExponential", 1, number_proto_to_exponential);
  define_method(rt, rt.number_proto, u"toFixed", 1, number_proto_to_fixed);
  define_method(rt, rt.number_proto, u"toLocaleString", 0, number_proto_to_string);
  define_method(rt, rt.number_proto, u"toPrecision", 1, number_proto_to_precision);
  define_method(rt, rt.number_proto, u"toString", 1, number_proto_to_string);
  define_method(rt, rt.number_proto, u"valueOf", 0, number_proto_value_of);

  // ---- Boolean ----
  setup_ctor(rt, u"Boolean", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool c) { return boolean_ctor(r, a, c); }, rt.boolean_proto);
  define_method(rt, rt.boolean_proto, u"toString", 0, boolean_proto_to_string);
  define_method(rt, rt.boolean_proto, u"valueOf", 0, boolean_proto_value_of);

  // ---- Symbol ----
  auto symbolCtor = setup_ctor(rt, u"Symbol", 0, symbol_ctor, rt.symbol_proto);
  symbolCtor->is_constructor = false;
  define_method(rt, symbolCtor, u"for", 1, symbol_for);
  define_method(rt, symbolCtor, u"keyFor", 1, symbol_key_for);
  define_value(rt, symbolCtor, u"iterator", Value::symbol(rt.sym_iterator), false, false, false);
  define_value(rt, symbolCtor, u"asyncIterator", Value::symbol(rt.sym_async_iterator), false, false, false);
  define_value(rt, symbolCtor, u"toStringTag", Value::symbol(rt.sym_to_string_tag), false, false, false);
  define_value(rt, symbolCtor, u"hasInstance", Value::symbol(rt.sym_has_instance), false, false, false);
  define_value(rt, symbolCtor, u"toPrimitive", Value::symbol(rt.sym_to_primitive), false, false, false);
  define_value(rt, symbolCtor, u"isConcatSpreadable", Value::symbol(rt.sym_is_concat_spreadable), false, false, false);
  define_value(rt, symbolCtor, u"species", Value::symbol(rt.sym_species), false, false, false);
  define_value(rt, symbolCtor, u"match", Value::symbol(rt.sym_match), false, false, false);
  define_value(rt, symbolCtor, u"matchAll", Value::symbol(rt.sym_match_all), false, false, false);
  define_value(rt, symbolCtor, u"replace", Value::symbol(rt.sym_replace), false, false, false);
  define_value(rt, symbolCtor, u"search", Value::symbol(rt.sym_search), false, false, false);
  define_value(rt, symbolCtor, u"split", Value::symbol(rt.sym_split), false, false, false);
  define_value(rt, symbolCtor, u"unscopables", Value::symbol(rt.sym_unscopables), false, false, false);
  define_method(rt, rt.symbol_proto, u"toString", 0, symbol_proto_to_string);
  define_method(rt, rt.symbol_proto, u"valueOf", 0, symbol_proto_value_of);
  define_getter(rt, rt.symbol_proto, u"description", symbol_proto_description);
  define_method_sym(rt, rt.symbol_proto, rt.sym_to_primitive, 1, symbol_to_primitive);
  rt.define_data(rt.symbol_proto, PropertyKey::from_symbol(rt.sym_to_string_tag),
                 rt.make_string(u"Symbol"), false, false, true);

  // ---- Math ----
  define_method(rt, rt.math_obj, u"abs", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::fabs(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"acos", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::acos(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"acosh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::acosh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"asin", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::asin(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"asinh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::asinh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"atan", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::atan(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"atanh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::atanh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"atan2", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::atan2(math_num(r, a, 0), math_num(r, a, 1))); });
  define_method(rt, rt.math_obj, u"cbrt", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::cbrt(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"ceil", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::ceil(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"clz32", 1, math_clz32);
  define_method(rt, rt.math_obj, u"cos", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::cos(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"cosh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::cosh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"exp", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::exp(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"expm1", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::expm1(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"floor", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::floor(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"fround", 1, math_fround);
  define_method(rt, rt.math_obj, u"hypot", 2, math_hypot);
  define_method(rt, rt.math_obj, u"imul", 2, math_imul);
  define_method(rt, rt.math_obj, u"log", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::log(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"log1p", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::log1p(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"log10", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::log10(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"log2", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::log2(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"max", 2, math_max);
  define_method(rt, rt.math_obj, u"min", 2, math_min);
  define_method(rt, rt.math_obj, u"pow", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::pow(math_num(r, a, 0), math_num(r, a, 1))); });
  define_method(rt, rt.math_obj, u"random", 0, math_random);
  define_method(rt, rt.math_obj, u"round", 1, math_round);
  define_method(rt, rt.math_obj, u"sign", 1, math_sign);
  define_method(rt, rt.math_obj, u"sin", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::sin(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"sinh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::sinh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"sqrt", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::sqrt(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"tan", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::tan(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"tanh", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::tanh(math_num(r, a, 0))); });
  define_method(rt, rt.math_obj, u"trunc", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return Value::number(std::trunc(math_num(r, a, 0))); });
  define_value(rt, rt.math_obj, u"E", Value::number(2.718281828459045), false, false, false);
  define_value(rt, rt.math_obj, u"LN10", Value::number(2.302585092994046), false, false, false);
  define_value(rt, rt.math_obj, u"LN2", Value::number(0.6931471805599453), false, false, false);
  define_value(rt, rt.math_obj, u"LOG10E", Value::number(0.4342944819032518), false, false, false);
  define_value(rt, rt.math_obj, u"LOG2E", Value::number(1.4426950408889634), false, false, false);
  define_value(rt, rt.math_obj, u"PI", Value::number(3.141592653589793), false, false, false);
  define_value(rt, rt.math_obj, u"SQRT1_2", Value::number(0.7071067811865476), false, false, false);
  define_value(rt, rt.math_obj, u"SQRT2", Value::number(1.4142135623730951), false, false, false);
  rt.define_data(rt.global, PropertyKey(u"Math"), Value::object(rt.math_obj), true, false, true);

  // ---- Errors ----
  auto errorCtor = setup_ctor(rt, u"Error", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) { return error_ctor(r, a, r.error_proto); }, rt.error_proto);
  rt.define_data(rt.error_proto, PropertyKey(u"name"), rt.make_string(u"Error"), true, false, true);
  rt.define_data(rt.error_proto, PropertyKey(u"message"), rt.make_string(u""), true, false, true);
  define_method(rt, rt.error_proto, u"toString", 0, error_proto_to_string);
  auto add_error_type = [&rt](const char16_t* name, const std::shared_ptr<Object>& proto) {
    setup_ctor(rt, name, 1, [proto](Runtime::Impl& r, const Value&, const Args& a, bool) { return error_ctor(r, a, proto); }, proto);
    rt.define_data(proto, PropertyKey(u"name"), rt.make_string(name), true, false, true);
    rt.define_data(proto, PropertyKey(u"message"), rt.make_string(u""), true, false, true);
  };
  add_error_type(u"TypeError", rt.type_error_proto);
  add_error_type(u"RangeError", rt.range_error_proto);
  add_error_type(u"ReferenceError", rt.reference_error_proto);
  add_error_type(u"SyntaxError", rt.syntax_error_proto);
  add_error_type(u"URIError", rt.uri_error_proto);
  add_error_type(u"EvalError", rt.eval_error_proto);
  (void)errorCtor;

  // ---- Map / Set / WeakMap / WeakSet ----
  auto mapCtor = setup_ctor(rt, u"Map", 0, map_ctor, rt.map_proto);
  auto setCtor = setup_ctor(rt, u"Set", 0, set_ctor, rt.set_proto);
  setup_ctor(rt, u"WeakMap", 0, weakmap_ctor, rt.weakmap_proto);
  setup_ctor(rt, u"WeakSet", 0, weakset_ctor, rt.weakset_proto);
  define_method(rt, rt.map_proto, u"clear", 0, map_clear);
  define_method(rt, rt.map_proto, u"delete", 1, map_delete);
  define_method(rt, rt.map_proto, u"entries", 0, map_entries_m);
  define_method(rt, rt.map_proto, u"forEach", 1, map_for_each);
  define_method(rt, rt.map_proto, u"get", 1, map_get);
  define_method(rt, rt.map_proto, u"has", 1, map_has);
  define_method(rt, rt.map_proto, u"keys", 0, map_keys_m);
  define_method(rt, rt.map_proto, u"set", 2, map_set_method);
  define_method(rt, rt.map_proto, u"values", 0, map_values_m);
  define_method_sym(rt, rt.map_proto, rt.sym_iterator, 0, map_entries_m);
  define_getter(rt, rt.map_proto, u"size", map_size_getter);
  define_method(rt, rt.set_proto, u"add", 1, set_add);
  define_method(rt, rt.set_proto, u"clear", 0, set_clear);
  define_method(rt, rt.set_proto, u"delete", 1, set_delete);
  define_method(rt, rt.set_proto, u"entries", 0, set_entries_m);
  define_method(rt, rt.set_proto, u"forEach", 1, set_for_each);
  define_method(rt, rt.set_proto, u"has", 1, set_has);
  define_method(rt, rt.set_proto, u"keys", 0, set_values_m);
  define_method(rt, rt.set_proto, u"values", 0, set_values_m);
  define_method_sym(rt, rt.set_proto, rt.sym_iterator, 0, set_values_m);
  define_getter(rt, rt.set_proto, u"size", set_size_getter);
  define_method(rt, rt.weakmap_proto, u"get", 1, weakmap_get);
  define_method(rt, rt.weakmap_proto, u"set", 2, weakmap_set_method);
  define_method(rt, rt.weakmap_proto, u"has", 1, weakmap_has);
  define_method(rt, rt.weakmap_proto, u"delete", 1, weakmap_delete);
  define_method(rt, rt.weakset_proto, u"add", 1, weakset_add);
  define_method(rt, rt.weakset_proto, u"has", 1, weakset_has);
  define_method(rt, rt.weakset_proto, u"delete", 1, weakset_delete);
  (void)mapCtor;
  (void)setCtor;

  // Iterator prototypes.
  auto iter_next = [](Runtime::Impl& r, const Value& t, const Args&, bool) { return iterator_next_impl(r, t); };
  define_method(rt, rt.array_iter_proto, u"next", 0, iter_next);
  define_method(rt, rt.string_iter_proto, u"next", 0, iter_next);
  define_method(rt, rt.map_iter_proto, u"next", 0, iter_next);
  define_method(rt, rt.set_iter_proto, u"next", 0, iter_next);
  define_method_sym(rt, rt.iterator_proto, rt.sym_iterator, 0, iterator_self);

  // ---- RegExp ----
  auto regexpCtor = setup_ctor(rt, u"RegExp", 2, regexp_ctor, rt.regexp_proto);
  define_method(rt, rt.regexp_proto, u"exec", 1, regexp_exec_method);
  define_method(rt, rt.regexp_proto, u"test", 1, regexp_test_method);
  define_method(rt, rt.regexp_proto, u"toString", 0, regexp_to_string);
  define_getter(rt, rt.regexp_proto, u"source", regexp_source_getter);
  define_getter(rt, rt.regexp_proto, u"flags", regexp_flags_getter);
  define_getter(rt, rt.regexp_proto, u"global", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'g', u"global"); });
  define_getter(rt, rt.regexp_proto, u"ignoreCase", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'i', u"ignoreCase"); });
  define_getter(rt, rt.regexp_proto, u"multiline", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'm', u"multiline"); });
  define_getter(rt, rt.regexp_proto, u"dotAll", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u's', u"dotAll"); });
  define_getter(rt, rt.regexp_proto, u"unicode", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'u', u"unicode"); });
  define_getter(rt, rt.regexp_proto, u"sticky", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'y', u"sticky"); });
  define_getter(rt, rt.regexp_proto, u"hasIndices", [](Runtime::Impl& r, const Value& t, const Args&, bool) { return regexp_getter_flag(r, t, u'd', u"hasIndices"); });
  define_method_sym(rt, rt.regexp_proto, rt.sym_match, 1, regexp_sym_match);
  define_method_sym(rt, rt.regexp_proto, rt.sym_match_all, 1, regexp_sym_match_all);
  define_method_sym(rt, rt.regexp_proto, rt.sym_replace, 2, regexp_sym_replace);
  define_method_sym(rt, rt.regexp_proto, rt.sym_search, 1, regexp_sym_search);
  define_method_sym(rt, rt.regexp_proto, rt.sym_split, 2, regexp_sym_split);
  (void)regexpCtor;

  // ---- Promise ----
  auto promiseCtor = setup_ctor(rt, u"Promise", 1, promise_ctor, rt.promise_proto);
  define_method(rt, promiseCtor, u"resolve", 1, promise_static_resolve);
  define_method(rt, promiseCtor, u"reject", 1, promise_static_reject);
  define_method(rt, promiseCtor, u"all", 1, promise_static_all);
  define_method(rt, promiseCtor, u"race", 1, promise_static_race);
  define_method(rt, rt.promise_proto, u"then", 2, promise_proto_then);
  define_method(rt, rt.promise_proto, u"catch", 1, promise_proto_catch);
  define_method(rt, rt.promise_proto, u"finally", 1, promise_proto_finally);
  rt.define_data(rt.promise_proto, PropertyKey::from_symbol(rt.sym_to_string_tag),
                 rt.make_string(u"Promise"), false, false, true);

  // ---- JSON ----
  define_method(rt, rt.json_obj, u"parse", 2, json_parse_method);
  define_method(rt, rt.json_obj, u"stringify", 3, json_stringify_method);
  rt.define_data(rt.global, PropertyKey(u"JSON"), Value::object(rt.json_obj), true, false, true);

  // ---- console ----
  define_method(rt, rt.console_obj, u"log", 0, console_log);
  define_method(rt, rt.console_obj, u"info", 0, console_log);
  define_method(rt, rt.console_obj, u"debug", 0, console_log);
  define_method(rt, rt.console_obj, u"warn", 0, console_warn);
  define_method(rt, rt.console_obj, u"error", 0, console_error);
  rt.define_data(rt.global, PropertyKey(u"console"), Value::object(rt.console_obj), true, false, true);

  // ---- Reflect ----
  define_method(rt, rt.reflect_obj, u"get", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    return r.get_property(Value::object(t), r.to_property_key(a.size() > 1 ? a[1] : Value::undefined()));
  });
  define_method(rt, rt.reflect_obj, u"set", 3, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    r.set_property(Value::object(t), r.to_property_key(a.size() > 1 ? a[1] : Value::undefined()),
                   a.size() > 2 ? a[2] : Value::undefined(), false);
    return Value::boolean(true);
  });
  define_method(rt, rt.reflect_obj, u"has", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    return Value::boolean(r.has_property(Value::object(t), r.to_property_key(a.size() > 1 ? a[1] : Value::undefined())));
  });
  define_method(rt, rt.reflect_obj, u"deleteProperty", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    return Value::boolean(r.delete_property(Value::object(t), r.to_property_key(a.size() > 1 ? a[1] : Value::undefined()), false));
  });
  define_method(rt, rt.reflect_obj, u"ownKeys", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    std::vector<Value> keys;
    for (const auto& k : r.own_keys(t)) {
      if (k.is_symbol()) keys.push_back(Value::symbol(k.sym));
      else keys.push_back(r.make_string(k.name));
    }
    return Value::object(r.new_array(std::move(keys)));
  });
  define_method(rt, rt.reflect_obj, u"getPrototypeOf", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    return t->prototype ? Value::object(t->prototype) : Value::null();
  });
  define_method(rt, rt.reflect_obj, u"setPrototypeOf", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !a[0].is_object()) r.throw_error("TypeError", "Reflect.setPrototypeOf called on non-object");
    Value p = a.size() > 1 ? a[1] : Value::undefined();
    if (!p.is_null() && !p.is_object()) r.throw_error("TypeError", "Object prototype may only be an Object or null");
    a[0].obj()->prototype = p.is_object() ? p.obj() : nullptr;
    return Value::boolean(true);
  });
  define_method(rt, rt.reflect_obj, u"isExtensible", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !a[0].is_object()) return Value::boolean(false);
    (void)r;
    return Value::boolean(a[0].obj()->extensible);
  });
  define_method(rt, rt.reflect_obj, u"preventExtensions", 1, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !a[0].is_object()) return Value::boolean(false);
    (void)r;
    a[0].obj()->extensible = false;
    return Value::boolean(true);
  });
  define_method(rt, rt.reflect_obj, u"defineProperty", 3, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !a[0].is_object()) r.throw_error("TypeError", "Reflect.defineProperty called on non-object");
    apply_descriptor(r, a[0].obj(), r.to_property_key(a.size() > 1 ? a[1] : Value::undefined()),
                     a.size() > 2 ? a[2] : Value::undefined(), false);
    return Value::boolean(true);
  });
  define_method(rt, rt.reflect_obj, u"getOwnPropertyDescriptor", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    auto t = r.to_object(a.empty() ? Value::undefined() : a[0]);
    PropertyKey key = r.to_property_key(a.size() > 1 ? a[1] : Value::undefined());
    Property p;
    if (!r.get_own_property(t, key, p)) return Value::undefined();
    return Value::object(descriptor_from_property(r, key, p));
  });
  define_method(rt, rt.reflect_obj, u"apply", 3, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !r.is_callable(a[0])) r.throw_error("TypeError", "Reflect.apply target is not callable");
    Args list;
    if (a.size() > 2) {
      auto arr = r.to_object(a[2]);
      const uint64_t len = array_like_len(r, arr);
      for (uint64_t i = 0; i < len; ++i) list.push_back(get_elem(r, arr, i));
    }
    return r.call(a[0], a.size() > 1 ? a[1] : Value::undefined(), list);
  });
  define_method(rt, rt.reflect_obj, u"construct", 2, [](Runtime::Impl& r, const Value&, const Args& a, bool) {
    if (a.empty() || !r.is_constructor(a[0])) r.throw_error("TypeError", "Reflect.construct target is not a constructor");
    Args list;
    if (a.size() > 1) {
      auto arr = r.to_object(a[1]);
      const uint64_t len = array_like_len(r, arr);
      for (uint64_t i = 0; i < len; ++i) list.push_back(get_elem(r, arr, i));
    }
    return r.construct(a[0], list);
  });
  rt.define_data(rt.global, PropertyKey(u"Reflect"), Value::object(rt.reflect_obj), true, false, true);

  // ---- Iterator prototype symbol ----
  define_method_sym(rt, rt.iterator_proto, rt.sym_iterator, 0, iterator_self);

  // ---- globals ----
  rt.define_data(rt.global, PropertyKey(u"undefined"), Value::undefined(), false, false, false);
  rt.define_data(rt.global, PropertyKey(u"NaN"), Value::number(std::numeric_limits<double>::quiet_NaN()), false, false, false);
  rt.define_data(rt.global, PropertyKey(u"Infinity"), Value::number(std::numeric_limits<double>::infinity()), false, false, false);
  rt.define_data(rt.global, PropertyKey(u"globalThis"), Value::object(rt.global), true, false, true);
  define_value(rt, rt.global, u"parseInt", Value::object(rt.new_native("parseInt", 2, global_parse_int, false)), true, false, true);
  define_value(rt, rt.global, u"parseFloat", Value::object(rt.new_native("parseFloat", 1, global_parse_float, false)), true, false, true);
  define_method(rt, rt.global, u"isNaN", 1, global_is_nan);
  define_method(rt, rt.global, u"isFinite", 1, global_is_finite);
  define_method(rt, rt.global, u"encodeURI", 1, encode_uri);
  define_method(rt, rt.global, u"encodeURIComponent", 1, encode_uri_component);
  define_method(rt, rt.global, u"decodeURI", 1, decode_uri);
  define_method(rt, rt.global, u"decodeURIComponent", 1, decode_uri_component);
  auto eval_fn = rt.new_native("eval", 1, eval_native, false);
  rt.eval_fn = eval_fn;
  define_value(rt, rt.global, u"eval", Value::object(eval_fn), true, false, true);
}

}  // namespace btui::js

