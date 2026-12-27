// JSON.parse and JSON.stringify for the btui JS runtime.
#include "js/internal.hpp"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace btui::js {
namespace {

struct JsonParser {
  Runtime::Impl& rt;
  const std::u16string& s;
  size_t pos = 0;
  int depth = 0;

  JsonParser(Runtime::Impl& r, const std::u16string& text) : rt(r), s(text) {}

  [[noreturn]] void fail(const std::string& msg) {
    rt.throw_error("SyntaxError", "JSON.parse: " + msg);
  }

  void ws() {
    while (pos < s.size()) {
      const char16_t c = s[pos];
      if (c == u' ' || c == u'\t' || c == u'\n' || c == u'\r') ++pos;
      else break;
    }
  }

  Value parse() {
    ws();
    Value v = parse_value();
    ws();
    if (pos != s.size()) fail("unexpected trailing characters");
    return v;
  }

  char16_t hex4() {
    if (pos + 4 > s.size()) fail("unexpected end of \\u escape");
    uint32_t v = 0;
    for (int i = 0; i < 4; ++i) {
      const char16_t c = s[pos++];
      int d = -1;
      if (c >= u'0' && c <= u'9') d = static_cast<int>(c - u'0');
      else if (c >= u'a' && c <= u'f') d = static_cast<int>(c - u'a' + 10);
      else if (c >= u'A' && c <= u'F') d = static_cast<int>(c - u'A' + 10);
      if (d < 0) fail("invalid \\u escape");
      v = v * 16 + static_cast<uint32_t>(d);
    }
    return static_cast<char16_t>(v);
  }

  std::u16string parse_string() {
    if (pos >= s.size() || s[pos] != u'"') fail("expected string");
    ++pos;
    std::u16string out;
    while (pos < s.size()) {
      const char16_t c = s[pos++];
      if (c == u'"') return out;
      if (c < 0x20) fail("unescaped control character in string");
      if (c == u'\\') {
        if (pos >= s.size()) fail("unterminated escape");
        const char16_t e = s[pos++];
        switch (e) {
          case u'"': out.push_back(u'"'); break;
          case u'\\': out.push_back(u'\\'); break;
          case u'/': out.push_back(u'/'); break;
          case u'b': out.push_back(u'\b'); break;
          case u'f': out.push_back(u'\f'); break;
          case u'n': out.push_back(u'\n'); break;
          case u'r': out.push_back(u'\r'); break;
          case u't': out.push_back(u'\t'); break;
          case u'u': {
            char16_t u1 = hex4();
            if (u1 >= 0xD800 && u1 <= 0xDBFF && pos + 2 <= s.size() && s[pos] == u'\\' &&
                s[pos + 1] == u'u') {
              const size_t save = pos;
              pos += 2;
              char16_t u2 = hex4();
              if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
                out.push_back(u1);
                out.push_back(u2);
              } else {
                pos = save;
                out.push_back(u1);
              }
            } else {
              out.push_back(u1);
            }
            break;
          }
          default: fail("invalid escape sequence");
        }
      } else {
        out.push_back(c);
      }
    }
    fail("unterminated string");
  }

  Value parse_number() {
    const size_t start = pos;
    if (pos < s.size() && s[pos] == u'-') ++pos;
    if (pos >= s.size()) fail("invalid number");
    if (s[pos] == u'0') {
      ++pos;
      if (pos < s.size() && s[pos] >= u'0' && s[pos] <= u'9') fail("leading zero in number");
    } else if (s[pos] >= u'1' && s[pos] <= u'9') {
      while (pos < s.size() && s[pos] >= u'0' && s[pos] <= u'9') ++pos;
    } else {
      fail("invalid number");
    }
    if (pos < s.size() && s[pos] == u'.') {
      ++pos;
      if (pos >= s.size() || s[pos] < u'0' || s[pos] > u'9') fail("invalid fraction");
      while (pos < s.size() && s[pos] >= u'0' && s[pos] <= u'9') ++pos;
    }
    if (pos < s.size() && (s[pos] == u'e' || s[pos] == u'E')) {
      ++pos;
      if (pos < s.size() && (s[pos] == u'+' || s[pos] == u'-')) ++pos;
      if (pos >= s.size() || s[pos] < u'0' || s[pos] > u'9') fail("invalid exponent");
      while (pos < s.size() && s[pos] >= u'0' && s[pos] <= u'9') ++pos;
    }
    const std::u16string num = s.substr(start, pos - start);
    return Value::number(rt.string_to_number(num));
  }

  Value parse_value() {
    ws();
    if (pos >= s.size()) fail("unexpected end of input");
    const char16_t c = s[pos];
    if (c == u'{') {
      if (++depth > 512) fail("nesting too deep");
      ++pos;
      auto obj = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
      ws();
      if (pos < s.size() && s[pos] == u'}') {
        ++pos;
        --depth;
        return Value::object(obj);
      }
      for (;;) {
        ws();
        if (pos >= s.size() || s[pos] != u'"') fail("expected property name string");
        std::u16string key = parse_string();
        ws();
        if (pos >= s.size() || s[pos] != u':') fail("expected ':' after property name");
        ++pos;
        Value v = parse_value();
        rt.define_data(obj, PropertyKey(std::move(key)), v, true, true, true);
        ws();
        if (pos < s.size() && s[pos] == u',') {
          ++pos;
          continue;
        }
        if (pos < s.size() && s[pos] == u'}') {
          ++pos;
          break;
        }
        fail("expected ',' or '}' in object");
      }
      --depth;
      return Value::object(obj);
    }
    if (c == u'[') {
      if (++depth > 512) fail("nesting too deep");
      ++pos;
      std::vector<Value> elems;
      ws();
      if (pos < s.size() && s[pos] == u']') {
        ++pos;
        --depth;
        return Value::object(rt.new_array(std::move(elems)));
      }
      for (;;) {
        elems.push_back(parse_value());
        ws();
        if (pos < s.size() && s[pos] == u',') {
          ++pos;
          continue;
        }
        if (pos < s.size() && s[pos] == u']') {
          ++pos;
          break;
        }
        fail("expected ',' or ']' in array");
      }
      --depth;
      return Value::object(rt.new_array(std::move(elems)));
    }
    if (c == u'"') {
      std::u16string str = parse_string();
      return rt.make_string(std::move(str));
    }
    if (c == u't') {
      if (s.compare(pos, 4, u"true") == 0) { pos += 4; return Value::boolean(true); }
      fail("invalid literal");
    }
    if (c == u'f') {
      if (s.compare(pos, 5, u"false") == 0) { pos += 5; return Value::boolean(false); }
      fail("invalid literal");
    }
    if (c == u'n') {
      if (s.compare(pos, 4, u"null") == 0) { pos += 4; return Value::null(); }
      fail("invalid literal");
    }
    if (c == u'-' || (c >= u'0' && c <= u'9')) return parse_number();
    fail("unexpected character");
  }
};

std::u16string escape_json_string(const std::u16string& s) {
  std::u16string out;
  out.push_back(u'"');
  for (size_t i = 0; i < s.size(); ++i) {
    const char16_t c = s[i];
    switch (c) {
      case u'"': out += u"\\\""; break;
      case u'\\': out += u"\\\\"; break;
      case u'\b': out += u"\\b"; break;
      case u'\f': out += u"\\f"; break;
      case u'\n': out += u"\\n"; break;
      case u'\r': out += u"\\r"; break;
      case u'\t': out += u"\\t"; break;
      default:
        if (c < 0x20) {
          static const char16_t* hex = u"0123456789abcdef";
          out += u"\\u00";
          out.push_back(hex[(c >> 4) & 0xF]);
          out.push_back(hex[c & 0xF]);
        } else if (c >= 0xD800 && c <= 0xDBFF) {
          if (i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
            out.push_back(c);
            out.push_back(s[++i]);
          } else {
            static const char16_t* hex = u"0123456789abcdef";
            out += u"\\u";
            out.push_back(hex[(c >> 12) & 0xF]);
            out.push_back(hex[(c >> 8) & 0xF]);
            out.push_back(hex[(c >> 4) & 0xF]);
            out.push_back(hex[c & 0xF]);
          }
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
          static const char16_t* hex = u"0123456789abcdef";
          out += u"\\u";
          out.push_back(hex[(c >> 12) & 0xF]);
          out.push_back(hex[(c >> 8) & 0xF]);
          out.push_back(hex[(c >> 4) & 0xF]);
          out.push_back(hex[c & 0xF]);
        } else {
          out.push_back(c);
        }
        break;
    }
  }
  out.push_back(u'"');
  return out;
}

struct Stringifier {
  Runtime::Impl& rt;
  Value replacer;
  bool has_replacer_fn = false;
  std::vector<std::u16string> property_list;
  bool has_property_list = false;
  std::u16string gap;
  std::u16string indent;
  std::vector<const Object*> stack;

  Stringifier(Runtime::Impl& r, Value rep, std::u16string g)
      : rt(r), replacer(std::move(rep)), gap(std::move(g)) {}

  // Returns false when the value should be omitted.
  bool serialize(const std::u16string& key, const Value& holder, const Value& raw, bool& out_ok,
                 std::u16string& out) {
    out_ok = true;
    Value value = raw;
    if (value.is_object() || value.is_symbol()) {
      Value to_json = rt.get_property(value, PropertyKey(u"toJSON"));
      if (rt.is_callable(to_json)) {
        value = rt.call(to_json, value, {rt.make_string(key)});
      }
    }
    if (has_replacer_fn) {
      value = rt.call(replacer, holder, {rt.make_string(key), value});
    }
    if (value.is_object()) {
      auto o = value.obj();
      if (o->kind == ObjectKind::NativeFunction || o->kind == ObjectKind::Function || o->callable) {
        return false;
      }
      if (o->primitive.is_number()) value = o->primitive;
      else if (o->primitive.is_string()) value = o->primitive;
      else if (o->primitive.is_boolean()) value = o->primitive;
    }
    if (value.is_null()) { out = u"null"; return true; }
    if (value.is_boolean()) { out = value.boolean() ? u"true" : u"false"; return true; }
    if (value.is_string()) { out = escape_json_string(value.str()); return true; }
    if (value.is_number()) {
      if (!std::isfinite(value.number())) out = u"null";
      else out = rt.number_to_string(value.number());
      return true;
    }
    if (value.is_undefined() || value.is_symbol()) return false;
    if (!value.is_object()) return false;
    auto obj = value.obj();
    for (const Object* p : stack) {
      if (p == obj.get()) rt.throw_error("TypeError", "Converting circular structure to JSON");
    }
    stack.push_back(obj.get());
    const std::u16string stepback = indent;
    indent += gap;
    if (obj->kind == ObjectKind::Array) {
      const size_t len = obj->elements.size();
      std::vector<std::u16string> parts;
      for (size_t i = 0; i < len; ++i) {
        Value elem = rt.get_property(value, PropertyKey(rt.number_to_string(static_cast<double>(i))));
        std::u16string piece;
        bool ok = true;
        if (!serialize(rt.number_to_string(static_cast<double>(i)), value, elem, ok, piece) || !ok) {
          piece = u"null";
        }
        parts.push_back(std::move(piece));
      }
      if (parts.empty()) {
        out = u"[]";
      } else if (gap.empty()) {
        out = u"[";
        for (size_t i = 0; i < parts.size(); ++i) {
          if (i) out.push_back(u',');
          out += parts[i];
        }
        out.push_back(u']');
      } else {
        out = u"[\n" + indent;
        for (size_t i = 0; i < parts.size(); ++i) {
          if (i) out += u",\n" + indent;
          out += parts[i];
        }
        out += u"\n" + stepback + u"]";
      }
    } else {
      std::vector<std::u16string> keys;
      if (has_property_list) {
        keys = property_list;
      } else {
        for (const auto& k : rt.own_enumerable_keys(obj)) {
          if (!k.is_symbol()) keys.push_back(k.name);
        }
      }
      std::vector<std::u16string> pieces;
      for (const auto& k : keys) {
        Value v = rt.get_property(value, PropertyKey(k));
        std::u16string piece;
        bool ok = true;
        if (!serialize(k, value, v, ok, piece) || !ok) continue;
        std::u16string item = escape_json_string(k);
        item += gap.empty() ? u":" : u": ";
        item += piece;
        pieces.push_back(std::move(item));
      }
      if (pieces.empty()) {
        out = u"{}";
      } else if (gap.empty()) {
        out = u"{";
        for (size_t i = 0; i < pieces.size(); ++i) {
          if (i) out.push_back(u',');
          out += pieces[i];
        }
        out.push_back(u'}');
      } else {
        out = u"{\n" + indent;
        for (size_t i = 0; i < pieces.size(); ++i) {
          if (i) out += u",\n" + indent;
          out += pieces[i];
        }
        out += u"\n" + stepback + u"}";
      }
    }
    indent = stepback;
    stack.pop_back();
    return true;
  }
};

}  // namespace

Value json_parse(Runtime::Impl& rt, const std::u16string& text) {
  JsonParser p(rt, text);
  return p.parse();
}

std::u16string json_stringify(Runtime::Impl& rt, const Value& v, const Value& replacer,
                              const Value& space, bool& ok) {
  ok = true;
  std::u16string gap;
  Value sp = space;
  if (sp.is_object()) {
    if (sp.obj()->primitive.is_number()) sp = sp.obj()->primitive;
    else if (sp.obj()->primitive.is_string()) sp = sp.obj()->primitive;
  }
  if (sp.is_number()) {
    const double n = rt.to_number(sp);
    if (std::isfinite(n)) {
      const int count = static_cast<int>(std::min(10.0, std::max(0.0, std::floor(n))));
      gap.assign(static_cast<size_t>(count), u' ');
    }
  } else if (sp.is_string()) {
    gap = sp.str().substr(0, 10);
  }
  Stringifier st(rt, replacer, gap);
  if (rt.is_callable(replacer)) {
    st.has_replacer_fn = true;
  } else if (replacer.is_object() && replacer.obj()->kind == ObjectKind::Array) {
    st.has_property_list = true;
    std::vector<std::u16string> seen;
    for (const auto& el : replacer.obj()->elements) {
      if (el.is_empty()) continue;
      std::u16string key;
      if (el.is_string()) key = el.str();
      else if (el.is_number()) key = rt.number_to_string(el.number());
      else if (el.is_object() && (el.obj()->primitive.is_string() || el.obj()->primitive.is_number())) {
        key = rt.to_string(el.obj()->primitive);
      } else {
        continue;
      }
      bool dup = false;
      for (const auto& s : seen) {
        if (s == key) { dup = true; break; }
      }
      if (!dup) {
        seen.push_back(key);
        st.property_list.push_back(std::move(key));
      }
    }
  }
  auto holder = rt.new_object(ObjectKind::Ordinary, rt.object_proto);
  rt.define_data(holder, PropertyKey(u""), v, true, true, true);
  std::u16string out;
  bool out_ok = true;
  const bool emitted = st.serialize(u"", Value::object(holder), v, out_ok, out);
  if (!out_ok) {
    ok = false;
    return u"";
  }
  // Top-level undefined/function/symbol serializes to undefined (empty result
  // indicated by ok with empty string and a marker handled by caller).
  if (!emitted) {
    ok = false;
    return u"";
  }
  return out;
}

}  // namespace btui::js

