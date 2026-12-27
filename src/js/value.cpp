// Value primitives and UTF-8/UTF-16 conversion for the btui JS engine.
#include "js/js.hpp"

#include <cstdint>

namespace btui::js {

Value Value::undefined() { return Value(); }

Value Value::null() {
  Value v;
  v.type_ = ValueType::Null;
  return v;
}

Value Value::boolean(bool b) {
  Value v;
  v.type_ = ValueType::Boolean;
  v.bool_ = b;
  return v;
}

Value Value::number(double d) {
  Value v;
  v.type_ = ValueType::Number;
  v.num_ = d;
  return v;
}

Value Value::string(std::u16string s) {
  Value v;
  v.type_ = ValueType::String;
  v.str_ = std::make_shared<const std::u16string>(std::move(s));
  return v;
}

Value Value::string_utf8(std::string_view s) {
  return Value::string(utf8_to_u16(s));
}

Value Value::symbol(std::shared_ptr<SymbolData> s) {
  Value v;
  v.type_ = ValueType::Symbol;
  v.sym_ = std::move(s);
  return v;
}

Value Value::object(std::shared_ptr<Object> o) {
  Value v;
  v.type_ = ValueType::Object;
  v.obj_ = std::move(o);
  return v;
}

Value Value::empty() {
  Value v;
  v.type_ = ValueType::Empty;
  return v;
}

const std::u16string& Value::str() const {
  static const std::u16string kEmpty;
  if (type_ != ValueType::String || !str_) return kEmpty;
  return *str_;
}

std::string Value::to_utf8() const { return u16_to_utf8(str()); }

std::u16string utf8_to_u16(std::string_view s) {
  std::u16string out;
  out.reserve(s.size());
  size_t i = 0;
  auto cont = [&](size_t k) -> unsigned char {
    return static_cast<unsigned char>(s[k]);
  };
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    uint32_t cp = 0xFFFD;
    size_t len = 1;
    if (c < 0x80) {
      cp = c;
    } else if ((c & 0xE0) == 0xC0 && i + 1 < s.size() && (cont(i + 1) & 0xC0) == 0x80) {
      const uint32_t v = (static_cast<uint32_t>(c & 0x1F) << 6) | static_cast<uint32_t>(cont(i + 1) & 0x3F);
      if (v >= 0x80) { cp = v; len = 2; }
    } else if ((c & 0xF0) == 0xE0 && i + 2 < s.size() && (cont(i + 1) & 0xC0) == 0x80 &&
               (cont(i + 2) & 0xC0) == 0x80) {
      const uint32_t v = (static_cast<uint32_t>(c & 0x0F) << 12) |
                         (static_cast<uint32_t>(cont(i + 1) & 0x3F) << 6) |
                         static_cast<uint32_t>(cont(i + 2) & 0x3F);
      if (v >= 0x800 && !(v >= 0xD800 && v <= 0xDFFF)) { cp = v; len = 3; }
    } else if ((c & 0xF8) == 0xF0 && i + 3 < s.size() && (cont(i + 1) & 0xC0) == 0x80 &&
               (cont(i + 2) & 0xC0) == 0x80 && (cont(i + 3) & 0xC0) == 0x80) {
      const uint32_t v = (static_cast<uint32_t>(c & 0x07) << 18) |
                         (static_cast<uint32_t>(cont(i + 1) & 0x3F) << 12) |
                         (static_cast<uint32_t>(cont(i + 2) & 0x3F) << 6) |
                         static_cast<uint32_t>(cont(i + 3) & 0x3F);
      if (v >= 0x10000 && v <= 0x10FFFF) { cp = v; len = 4; }
    }
    i += len;
    if (cp <= 0xFFFF) {
      out.push_back(static_cast<char16_t>(cp));
    } else {
      cp -= 0x10000;
      out.push_back(static_cast<char16_t>(0xD800 + (cp >> 10)));
      out.push_back(static_cast<char16_t>(0xDC00 + (cp & 0x3FF)));
    }
  }
  return out;
}

std::string u16_to_utf8(std::u16string_view s) {
  std::string out;
  out.reserve(s.size());
  auto put = [&](uint32_t cp) {
    if (cp < 0x80) {
      out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  };
  for (size_t i = 0; i < s.size(); ++i) {
    uint32_t cp = s[i];
    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i + 1] >= 0xDC00 && s[i + 1] <= 0xDFFF) {
      cp = 0x10000 + ((cp - 0xD800) << 10) + (s[i + 1] - 0xDC00);
      ++i;
    } else if (cp >= 0xD800 && cp <= 0xDFFF) {
      cp = 0xFFFD;
    }
    put(cp);
  }
  return out;
}

}  // namespace btui::js
