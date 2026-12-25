#include "html/entities.hpp"

#include <algorithm>
#include <cstdint>

namespace btui::html {

namespace {

struct EntityEntry {
  const char* name;
  const char* value;
};

#include "entities.inc"

bool is_ascii_alnum(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

const EntityEntry* find_entity(std::string_view name) {
  size_t lo = 0;
  size_t hi = kEntityCount;
  while (lo < hi) {
    const size_t mid = lo + (hi - lo) / 2;
    const std::string_view entry(kEntities[mid].name);
    const int c = entry.compare(name);
    if (c == 0) return &kEntities[mid];
    if (c < 0) {
      lo = mid + 1;
    } else {
      hi = mid;
    }
  }
  return nullptr;
}

// WHATWG numeric character reference replacements for 0x80..0x9F.
constexpr char32_t kC1Replacements[32] = {
    0x20AC, 0x0081, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
    0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x008D, 0x017D, 0x008F,
    0x0090, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
    0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x009D, 0x017E, 0x0178,
};

}  // namespace

bool decode_named_ref(std::string_view rest, bool in_attribute, size_t& consumed, std::string& out) {
  const size_t max_len = std::min(rest.size(), kMaxEntityNameLength);
  size_t limit = 0;
  while (limit < max_len && is_ascii_alnum(rest[limit])) ++limit;
  if (limit < max_len && rest[limit] == ';') ++limit;
  // Longest match wins: some names are prefixes of others (not / notin;).
  for (size_t len = limit; len >= 2; --len) {
    const EntityEntry* e = find_entity(rest.substr(0, len));
    if (e == nullptr) continue;
    if (rest[len - 1] != ';' && in_attribute && len < rest.size()) {
      const char next = rest[len];
      if (is_ascii_alnum(next) || next == '=') return false;
    }
    out.append(e->value);
    consumed = len;
    return true;
  }
  return false;
}

bool decode_numeric_ref(std::string_view rest, size_t& consumed, std::string& out) {
  size_t i = 0;
  bool hex = false;
  if (i < rest.size() && (rest[i] == 'x' || rest[i] == 'X')) {
    hex = true;
    ++i;
  }
  const size_t digits_start = i;
  uint32_t value = 0;
  while (i < rest.size()) {
    const char c = rest[i];
    int d = -1;
    if (c >= '0' && c <= '9') {
      d = c - '0';
    } else if (hex && c >= 'a' && c <= 'f') {
      d = c - 'a' + 10;
    } else if (hex && c >= 'A' && c <= 'F') {
      d = c - 'A' + 10;
    }
    if (d < 0) break;
    // Saturate above the Unicode range so very long digit runs stay cheap.
    if (value <= 0x10FFFF) value = value * (hex ? 16u : 10u) + static_cast<uint32_t>(d);
    ++i;
  }
  if (i == digits_start) return false;
  if (i < rest.size() && rest[i] == ';') ++i;  // missing ';' is a parse error, still decoded
  consumed = i;
  char32_t cp = value;
  if (value == 0 || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) {
    cp = 0xFFFD;
  } else if (value >= 0x80 && value <= 0x9F) {
    cp = kC1Replacements[value - 0x80];
  }
  append_code_point(out, cp);
  return true;
}

void append_code_point(std::string& out, char32_t cp) {
  if (cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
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
}

}  // namespace btui::html
