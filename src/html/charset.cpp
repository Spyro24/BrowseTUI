#include "html/charset.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>

namespace btui::html {

namespace {

#include "charset_tables.inc"

const char32_t* single_byte_map(Encoding enc) {
  switch (enc) {
    case Encoding::Cp1250: return kMapCp1250;
    case Encoding::Cp1251: return kMapCp1251;
    case Encoding::Cp1252: return kMapCp1252;
    case Encoding::Cp1253: return kMapCp1253;
    case Encoding::Cp1254: return kMapCp1254;
    case Encoding::Cp1255: return kMapCp1255;
    case Encoding::Cp1256: return kMapCp1256;
    case Encoding::Cp1257: return kMapCp1257;
    case Encoding::Cp1258: return kMapCp1258;
    case Encoding::Cp874: return kMapCp874;
    case Encoding::Iso8859_2: return kMapIso8859_2;
    case Encoding::Iso8859_3: return kMapIso8859_3;
    case Encoding::Iso8859_4: return kMapIso8859_4;
    case Encoding::Iso8859_5: return kMapIso8859_5;
    case Encoding::Iso8859_6: return kMapIso8859_6;
    case Encoding::Iso8859_7: return kMapIso8859_7;
    case Encoding::Iso8859_8: return kMapIso8859_8;
    case Encoding::Iso8859_10: return kMapIso8859_10;
    case Encoding::Iso8859_13: return kMapIso8859_13;
    case Encoding::Iso8859_14: return kMapIso8859_14;
    case Encoding::Iso8859_15: return kMapIso8859_15;
    case Encoding::Iso8859_16: return kMapIso8859_16;
    case Encoding::Koi8R: return kMapKoi8R;
    case Encoding::Koi8U: return kMapKoi8U;
    case Encoding::MacRoman: return kMapMacRoman;
    case Encoding::Ibm866: return kMapIbm866;
    case Encoding::Utf8:
    case Encoding::Utf16Le:
    case Encoding::Utf16Be:
      return nullptr;
  }
  return nullptr;
}

void append_cp(std::string& out, char32_t cp) {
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

// WHATWG UTF-8 decoder: invalid sequences become U+FFFD, consuming the
// maximal valid subpart of the failed sequence.
std::string decode_utf8(std::string_view bytes) {
  std::string out;
  out.reserve(bytes.size());
  const size_t n = bytes.size();
  size_t i = 0;
  while (i < n) {
    const unsigned char b0 = static_cast<unsigned char>(bytes[i]);
    if (b0 < 0x80) {
      out.push_back(static_cast<char>(b0));
      ++i;
      continue;
    }
    int need = 0;
    unsigned char lo = 0x80;
    unsigned char hi = 0xBF;
    char32_t cp = 0;
    if (b0 >= 0xC2 && b0 <= 0xDF) {
      need = 2;
      cp = b0 & 0x1F;
    } else if (b0 == 0xE0) {
      need = 3;
      cp = b0 & 0x0F;
      lo = 0xA0;
    } else if (b0 >= 0xE1 && b0 <= 0xEC) {
      need = 3;
      cp = b0 & 0x0F;
    } else if (b0 == 0xED) {
      need = 3;
      cp = b0 & 0x0F;
      hi = 0x9F;
    } else if (b0 >= 0xEE && b0 <= 0xEF) {
      need = 3;
      cp = b0 & 0x0F;
    } else if (b0 == 0xF0) {
      need = 4;
      cp = b0 & 0x07;
      lo = 0x90;
    } else if (b0 >= 0xF1 && b0 <= 0xF3) {
      need = 4;
      cp = b0 & 0x07;
    } else if (b0 == 0xF4) {
      need = 4;
      cp = b0 & 0x07;
      hi = 0x8F;
    } else {
      out.append("\xEF\xBF\xBD");
      ++i;
      continue;
    }
    int got = 1;
    bool ok = true;
    for (; got < need; ++got) {
      if (i + static_cast<size_t>(got) >= n) {
        ok = false;
        break;
      }
      const unsigned char b = static_cast<unsigned char>(bytes[i + static_cast<size_t>(got)]);
      const unsigned char l = (got == 1) ? lo : static_cast<unsigned char>(0x80);
      const unsigned char h = (got == 1) ? hi : static_cast<unsigned char>(0xBF);
      if (b < l || b > h) {
        ok = false;
        break;
      }
      cp = (cp << 6) | (b & 0x3F);
    }
    if (!ok) {
      out.append("\xEF\xBF\xBD");
      i += static_cast<size_t>(got);
      continue;
    }
    append_cp(out, cp);
    i += static_cast<size_t>(need);
  }
  return out;
}

std::string decode_utf16(std::string_view bytes, bool big_endian) {
  std::string out;
  out.reserve(bytes.size());
  auto unit_at = [&](size_t off) -> uint32_t {
    const unsigned char a = static_cast<unsigned char>(bytes[off]);
    const unsigned char b = static_cast<unsigned char>(bytes[off + 1]);
    return big_endian ? (static_cast<uint32_t>(a) << 8) | b : (static_cast<uint32_t>(b) << 8) | a;
  };
  const size_t n = bytes.size();
  size_t i = 0;
  while (i + 1 < n) {
    const uint32_t u = unit_at(i);
    i += 2;
    if (u >= 0xD800 && u <= 0xDBFF) {
      if (i + 1 < n) {
        const uint32_t u2 = unit_at(i);
        if (u2 >= 0xDC00 && u2 <= 0xDFFF) {
          i += 2;
          const char32_t cp = 0x10000 + ((static_cast<char32_t>(u - 0xD800) << 10) | (u2 - 0xDC00));
          append_cp(out, cp);
          continue;
        }
      }
      out.append("\xEF\xBF\xBD");
    } else if (u >= 0xDC00 && u <= 0xDFFF) {
      out.append("\xEF\xBF\xBD");
    } else {
      append_cp(out, static_cast<char32_t>(u));
    }
  }
  if (i < n) out.append("\xEF\xBF\xBD");  // odd trailing byte
  return out;
}

bool is_ascii_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && is_ascii_space(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ascii_space(s.back())) s.remove_suffix(1);
  return s;
}

char ascii_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
  }
  return true;
}

const std::unordered_map<std::string_view, Encoding>& label_map() {
  static const std::unordered_map<std::string_view, Encoding> kLabels = {
      // UTF-8
      {"unicode-1-1-utf-8", Encoding::Utf8},
      {"unicode11utf8", Encoding::Utf8},
      {"unicode20utf8", Encoding::Utf8},
      {"utf-8", Encoding::Utf8},
      {"utf8", Encoding::Utf8},
      {"x-unicode20utf8", Encoding::Utf8},
      // UTF-16
      {"csunicode", Encoding::Utf16Le},
      {"iso-10646-ucs-2", Encoding::Utf16Le},
      {"ucs-2", Encoding::Utf16Le},
      {"unicode", Encoding::Utf16Le},
      {"unicodefeff", Encoding::Utf16Le},
      {"utf-16", Encoding::Utf16Le},
      {"utf-16le", Encoding::Utf16Le},
      {"unicodefffe", Encoding::Utf16Be},
      {"utf-16be", Encoding::Utf16Be},
      // IBM866
      {"866", Encoding::Ibm866},
      {"cp866", Encoding::Ibm866},
      {"csibm866", Encoding::Ibm866},
      {"ibm866", Encoding::Ibm866},
      // ISO-8859-2
      {"csisolatin2", Encoding::Iso8859_2},
      {"iso-8859-2", Encoding::Iso8859_2},
      {"iso-ir-101", Encoding::Iso8859_2},
      {"iso8859-2", Encoding::Iso8859_2},
      {"iso88592", Encoding::Iso8859_2},
      {"iso_8859-2", Encoding::Iso8859_2},
      {"iso_8859-2:1987", Encoding::Iso8859_2},
      {"l2", Encoding::Iso8859_2},
      {"latin2", Encoding::Iso8859_2},
      // ISO-8859-3
      {"csisolatin3", Encoding::Iso8859_3},
      {"iso-8859-3", Encoding::Iso8859_3},
      {"iso-ir-109", Encoding::Iso8859_3},
      {"iso8859-3", Encoding::Iso8859_3},
      {"iso88593", Encoding::Iso8859_3},
      {"iso_8859-3", Encoding::Iso8859_3},
      {"iso_8859-3:1988", Encoding::Iso8859_3},
      {"l3", Encoding::Iso8859_3},
      {"latin3", Encoding::Iso8859_3},
      // ISO-8859-4
      {"csisolatin4", Encoding::Iso8859_4},
      {"iso-8859-4", Encoding::Iso8859_4},
      {"iso-ir-110", Encoding::Iso8859_4},
      {"iso8859-4", Encoding::Iso8859_4},
      {"iso88594", Encoding::Iso8859_4},
      {"iso_8859-4", Encoding::Iso8859_4},
      {"iso_8859-4:1988", Encoding::Iso8859_4},
      {"l4", Encoding::Iso8859_4},
      {"latin4", Encoding::Iso8859_4},
      // ISO-8859-5
      {"csisolatincyrillic", Encoding::Iso8859_5},
      {"cyrillic", Encoding::Iso8859_5},
      {"iso-8859-5", Encoding::Iso8859_5},
      {"iso-ir-144", Encoding::Iso8859_5},
      {"iso8859-5", Encoding::Iso8859_5},
      {"iso88595", Encoding::Iso8859_5},
      {"iso_8859-5", Encoding::Iso8859_5},
      {"iso_8859-5:1988", Encoding::Iso8859_5},
      // ISO-8859-6
      {"arabic", Encoding::Iso8859_6},
      {"asmo-708", Encoding::Iso8859_6},
      {"csiso88596e", Encoding::Iso8859_6},
      {"csiso88596i", Encoding::Iso8859_6},
      {"csisolatinarabic", Encoding::Iso8859_6},
      {"ecma-114", Encoding::Iso8859_6},
      {"iso-8859-6", Encoding::Iso8859_6},
      {"iso-8859-6-e", Encoding::Iso8859_6},
      {"iso-8859-6-i", Encoding::Iso8859_6},
      {"iso-ir-127", Encoding::Iso8859_6},
      {"iso8859-6", Encoding::Iso8859_6},
      {"iso88596", Encoding::Iso8859_6},
      {"iso_8859-6", Encoding::Iso8859_6},
      {"iso_8859-6:1987", Encoding::Iso8859_6},
      // ISO-8859-7
      {"csisolatingreek", Encoding::Iso8859_7},
      {"ecma-118", Encoding::Iso8859_7},
      {"elot_928", Encoding::Iso8859_7},
      {"greek", Encoding::Iso8859_7},
      {"greek8", Encoding::Iso8859_7},
      {"iso-8859-7", Encoding::Iso8859_7},
      {"iso-ir-126", Encoding::Iso8859_7},
      {"iso8859-7", Encoding::Iso8859_7},
      {"iso88597", Encoding::Iso8859_7},
      {"iso_8859-7", Encoding::Iso8859_7},
      {"iso_8859-7:1987", Encoding::Iso8859_7},
      {"sun_eu_greek", Encoding::Iso8859_7},
      // ISO-8859-8 (logical order is treated as visual: no bidi shaping yet)
      {"csiso88598e", Encoding::Iso8859_8},
      {"csiso88598i", Encoding::Iso8859_8},
      {"csisolatinhebrew", Encoding::Iso8859_8},
      {"hebrew", Encoding::Iso8859_8},
      {"iso-8859-8", Encoding::Iso8859_8},
      {"iso-8859-8-e", Encoding::Iso8859_8},
      {"iso-8859-8-i", Encoding::Iso8859_8},
      {"iso-ir-138", Encoding::Iso8859_8},
      {"iso8859-8", Encoding::Iso8859_8},
      {"iso88598", Encoding::Iso8859_8},
      {"iso_8859-8", Encoding::Iso8859_8},
      {"iso_8859-8:1988", Encoding::Iso8859_8},
      {"logical", Encoding::Iso8859_8},
      {"visual", Encoding::Iso8859_8},
      // ISO-8859-10
      {"csisolatin6", Encoding::Iso8859_10},
      {"iso-8859-10", Encoding::Iso8859_10},
      {"iso-ir-157", Encoding::Iso8859_10},
      {"iso8859-10", Encoding::Iso8859_10},
      {"iso885910", Encoding::Iso8859_10},
      {"l6", Encoding::Iso8859_10},
      {"latin6", Encoding::Iso8859_10},
      // ISO-8859-13
      {"iso-8859-13", Encoding::Iso8859_13},
      {"iso8859-13", Encoding::Iso8859_13},
      {"iso885913", Encoding::Iso8859_13},
      // ISO-8859-14
      {"iso-8859-14", Encoding::Iso8859_14},
      {"iso8859-14", Encoding::Iso8859_14},
      {"iso885914", Encoding::Iso8859_14},
      // ISO-8859-15
      {"csisolatin9", Encoding::Iso8859_15},
      {"iso-8859-15", Encoding::Iso8859_15},
      {"iso8859-15", Encoding::Iso8859_15},
      {"iso885915", Encoding::Iso8859_15},
      {"iso_8859-15", Encoding::Iso8859_15},
      {"l9", Encoding::Iso8859_15},
      // ISO-8859-16
      {"iso-8859-16", Encoding::Iso8859_16},
      // KOI8-R / KOI8-U
      {"cskoi8r", Encoding::Koi8R},
      {"koi", Encoding::Koi8R},
      {"koi8", Encoding::Koi8R},
      {"koi8-r", Encoding::Koi8R},
      {"koi8_r", Encoding::Koi8R},
      {"koi8-ru", Encoding::Koi8U},
      {"koi8-u", Encoding::Koi8U},
      // macintosh
      {"csmacintosh", Encoding::MacRoman},
      {"mac", Encoding::MacRoman},
      {"macintosh", Encoding::MacRoman},
      {"x-mac-roman", Encoding::MacRoman},
      // windows-874
      {"dos-874", Encoding::Cp874},
      {"iso-8859-11", Encoding::Cp874},
      {"iso8859-11", Encoding::Cp874},
      {"iso885911", Encoding::Cp874},
      {"tis-620", Encoding::Cp874},
      {"windows-874", Encoding::Cp874},
      // windows-1250..1258
      {"cp1250", Encoding::Cp1250},
      {"windows-1250", Encoding::Cp1250},
      {"x-cp1250", Encoding::Cp1250},
      {"cp1251", Encoding::Cp1251},
      {"windows-1251", Encoding::Cp1251},
      {"x-cp1251", Encoding::Cp1251},
      {"ansi_x3.4-1968", Encoding::Cp1252},
      {"ascii", Encoding::Cp1252},
      {"cp1252", Encoding::Cp1252},
      {"cp819", Encoding::Cp1252},
      {"csisolatin1", Encoding::Cp1252},
      {"ibm819", Encoding::Cp1252},
      {"iso-8859-1", Encoding::Cp1252},
      {"iso-ir-100", Encoding::Cp1252},
      {"iso8859-1", Encoding::Cp1252},
      {"iso88591", Encoding::Cp1252},
      {"iso_8859-1", Encoding::Cp1252},
      {"iso_8859-1:1987", Encoding::Cp1252},
      {"l1", Encoding::Cp1252},
      {"latin1", Encoding::Cp1252},
      {"us-ascii", Encoding::Cp1252},
      {"windows-1252", Encoding::Cp1252},
      {"x-cp1252", Encoding::Cp1252},
      {"cp1253", Encoding::Cp1253},
      {"windows-1253", Encoding::Cp1253},
      {"x-cp1253", Encoding::Cp1253},
      {"cp1254", Encoding::Cp1254},
      {"csisolatin5", Encoding::Cp1254},
      {"iso-8859-9", Encoding::Cp1254},
      {"iso-ir-148", Encoding::Cp1254},
      {"iso8859-9", Encoding::Cp1254},
      {"iso88599", Encoding::Cp1254},
      {"iso_8859-9", Encoding::Cp1254},
      {"iso_8859-9:1989", Encoding::Cp1254},
      {"l5", Encoding::Cp1254},
      {"latin5", Encoding::Cp1254},
      {"windows-1254", Encoding::Cp1254},
      {"x-cp1254", Encoding::Cp1254},
      {"cp1255", Encoding::Cp1255},
      {"windows-1255", Encoding::Cp1255},
      {"x-cp1255", Encoding::Cp1255},
      {"cp1256", Encoding::Cp1256},
      {"windows-1256", Encoding::Cp1256},
      {"x-cp1256", Encoding::Cp1256},
      {"cp1257", Encoding::Cp1257},
      {"windows-1257", Encoding::Cp1257},
      {"x-cp1257", Encoding::Cp1257},
      {"cp1258", Encoding::Cp1258},
      {"windows-1258", Encoding::Cp1258},
      {"x-cp1258", Encoding::Cp1258},
  };
  return kLabels;
}

bool starts_ci(std::string_view s, size_t pos, std::string_view what) {
  if (pos + what.size() > s.size()) return false;
  for (size_t i = 0; i < what.size(); ++i) {
    if (ascii_lower(s[pos + i]) != ascii_lower(what[i])) return false;
  }
  return true;
}

// Finds "charset" in a meta content attribute value and returns its label.
std::string_view charset_from_content(std::string_view content) {
  for (size_t i = 0; i + 7 <= content.size(); ++i) {
    if (!starts_ci(content, i, "charset")) continue;
    size_t j = i + 7;
    while (j < content.size() && is_ascii_space(content[j])) ++j;
    if (j >= content.size() || content[j] != '=') continue;
    ++j;
    while (j < content.size() && is_ascii_space(content[j])) ++j;
    if (j >= content.size()) return {};
    if (content[j] == '"' || content[j] == '\'') {
      const char q = content[j];
      ++j;
      const size_t start = j;
      while (j < content.size() && content[j] != q) ++j;
      return content.substr(start, j - start);
    }
    const size_t start = j;
    while (j < content.size() && !is_ascii_space(content[j]) && content[j] != ';' && content[j] != '>' &&
           content[j] != '\'' && content[j] != '"') {
      ++j;
    }
    return content.substr(start, j - start);
  }
  return {};
}

}  // namespace

std::optional<Encoding> encoding_from_label(std::string_view label) {
  const std::string_view t = trim(label);
  if (t.empty() || t.size() > 40) return std::nullopt;
  std::string low;
  low.reserve(t.size());
  for (char c : t) low.push_back(ascii_lower(c));
  const auto& m = label_map();
  const auto it = m.find(std::string_view(low));
  if (it == m.end()) return std::nullopt;
  return it->second;
}

std::string_view encoding_name(Encoding enc) {
  switch (enc) {
    case Encoding::Utf8: return "utf-8";
    case Encoding::Utf16Le: return "utf-16le";
    case Encoding::Utf16Be: return "utf-16be";
    case Encoding::Cp1250: return "windows-1250";
    case Encoding::Cp1251: return "windows-1251";
    case Encoding::Cp1252: return "windows-1252";
    case Encoding::Cp1253: return "windows-1253";
    case Encoding::Cp1254: return "windows-1254";
    case Encoding::Cp1255: return "windows-1255";
    case Encoding::Cp1256: return "windows-1256";
    case Encoding::Cp1257: return "windows-1257";
    case Encoding::Cp1258: return "windows-1258";
    case Encoding::Cp874: return "windows-874";
    case Encoding::Iso8859_2: return "iso-8859-2";
    case Encoding::Iso8859_3: return "iso-8859-3";
    case Encoding::Iso8859_4: return "iso-8859-4";
    case Encoding::Iso8859_5: return "iso-8859-5";
    case Encoding::Iso8859_6: return "iso-8859-6";
    case Encoding::Iso8859_7: return "iso-8859-7";
    case Encoding::Iso8859_8: return "iso-8859-8";
    case Encoding::Iso8859_10: return "iso-8859-10";
    case Encoding::Iso8859_13: return "iso-8859-13";
    case Encoding::Iso8859_14: return "iso-8859-14";
    case Encoding::Iso8859_15: return "iso-8859-15";
    case Encoding::Iso8859_16: return "iso-8859-16";
    case Encoding::Koi8R: return "koi8-r";
    case Encoding::Koi8U: return "koi8-u";
    case Encoding::MacRoman: return "macintosh";
    case Encoding::Ibm866: return "ibm866";
  }
  return "windows-1252";
}

std::string decode_bytes(std::string_view bytes, Encoding enc, size_t skip_bom) {
  if (skip_bom > bytes.size()) skip_bom = bytes.size();
  bytes.remove_prefix(skip_bom);
  switch (enc) {
    case Encoding::Utf8:
      return decode_utf8(bytes);
    case Encoding::Utf16Le:
      return decode_utf16(bytes, false);
    case Encoding::Utf16Be:
      return decode_utf16(bytes, true);
    default:
      break;
  }
  const char32_t* map = single_byte_map(enc);
  std::string out;
  out.reserve(bytes.size());
  for (char ch : bytes) {
    const unsigned char b = static_cast<unsigned char>(ch);
    if (b < 0x80) {
      out.push_back(static_cast<char>(b));
    } else {
      append_cp(out, map[b - 0x80]);
    }
  }
  return out;
}

CssDecodeResult decode_stylesheet(std::string_view bytes, std::string_view content_type,
                                  std::optional<Encoding> environment) {
  CssDecodeResult out;
  // The Encoding Standard's decode algorithm gives a BOM precedence over the
  // fallback encoding.
  if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
      static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
    out.encoding = Encoding::Utf8;
    out.bom_len = 3;
  } else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE &&
             static_cast<unsigned char>(bytes[1]) == 0xFF) {
    out.encoding = Encoding::Utf16Be;
    out.bom_len = 2;
  } else if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF &&
             static_cast<unsigned char>(bytes[1]) == 0xFE) {
    out.encoding = Encoding::Utf16Le;
    out.bom_len = 2;
  } else {
    // Determine the fallback encoding: transport charset, then a strict
    // @charset "label"; prefix in the first 1024 bytes, then environment.
    Encoding fallback = Encoding::Utf8;
    bool have_fallback = false;
    const std::string_view transport = content_type_charset(content_type);
    if (!transport.empty()) {
      if (const auto enc = encoding_from_label(transport)) {
        fallback = *enc;
        have_fallback = true;
      }
    }
    if (!have_fallback) {
      constexpr std::string_view kPrefix = "@charset \"";
      const size_t limit = std::min<size_t>(bytes.size(), 1024);
      if (limit > kPrefix.size() + 1 &&
          bytes.substr(0, kPrefix.size()) == kPrefix) {
        std::string label;
        bool closed = false;
        size_t i = kPrefix.size();
        while (i < limit) {
          const unsigned char b = static_cast<unsigned char>(bytes[i]);
          if (b == '"') {
            closed = i + 1 < limit && bytes[i + 1] == ';';
            break;
          }
          // Spec: each label byte is 00-21 or 23-7F; bytes above 7F (and the
          // double quote already handled) invalidate the declaration.
          if (b > 0x7F) break;
          label.push_back(static_cast<char>(b));
          ++i;
        }
        if (closed) {
          if (const auto enc = encoding_from_label(label)) {
            // An ASCII-compatible declaration cannot actually be UTF-16.
            fallback = (*enc == Encoding::Utf16Be || *enc == Encoding::Utf16Le) ? Encoding::Utf8 : *enc;
            have_fallback = true;
          }
        }
      }
    }
    if (!have_fallback && environment.has_value()) {
      fallback = *environment;
      have_fallback = true;
    }
    if (!have_fallback) fallback = Encoding::Utf8;
    out.encoding = fallback;
  }
  out.text = decode_bytes(bytes, out.encoding, out.bom_len);
  return out;
}

std::string_view content_type_charset(std::string_view content_type) {
  size_t i = 0;
  while (i < content_type.size()) {
    const size_t semi = content_type.find(';', i);
    const std::string_view part =
        content_type.substr(i, semi == std::string_view::npos ? std::string_view::npos : semi - i);
    const size_t eq = part.find('=');
    if (eq != std::string_view::npos && iequals(trim(part.substr(0, eq)), "charset")) {
      std::string_view val = trim(part.substr(eq + 1));
      if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'') && val.back() == val.front()) {
        val = val.substr(1, val.size() - 2);
      } else {
        const size_t sp = val.find_first_of(" \t\r\n\f");
        if (sp != std::string_view::npos) val = val.substr(0, sp);
      }
      return trim(val);
    }
    if (semi == std::string_view::npos) break;
    i = semi + 1;
  }
  return {};
}

std::optional<Encoding> prescan_meta_encoding(std::string_view bytes, size_t limit) {
  const std::string_view s = bytes.substr(0, std::min(bytes.size(), limit));
  size_t i = 0;
  while (i < s.size()) {
    if (s[i] != '<') {
      ++i;
      continue;
    }
    if (starts_ci(s, i, "<!--")) {
      const size_t end = s.find("-->", i + 4);
      if (end == std::string_view::npos) return std::nullopt;
      i = end + 3;
      continue;
    }
    if (starts_ci(s, i, "<meta")) {
      size_t j = i + 5;
      const bool boundary = j >= s.size() || is_ascii_space(s[j]) || s[j] == '/' || s[j] == '>';
      if (!boundary) {
        ++i;
        continue;
      }
      std::string_view charset_attr;
      std::string_view http_equiv;
      std::string_view content;
      bool got_charset = false;
      while (j < s.size()) {
        while (j < s.size() && is_ascii_space(s[j])) ++j;
        if (j >= s.size()) break;
        if (s[j] == '>') {
          ++j;
          break;
        }
        if (s[j] == '/') {
          ++j;
          continue;
        }
        const size_t n0 = j;
        while (j < s.size() && !is_ascii_space(s[j]) && s[j] != '=' && s[j] != '>' && s[j] != '/') ++j;
        const std::string_view name = s.substr(n0, j - n0);
        if (name.empty()) {
          ++j;  // stray '=' or quote: skip to guarantee progress
          continue;
        }
        while (j < s.size() && is_ascii_space(s[j])) ++j;
        std::string_view value;
        if (j < s.size() && s[j] == '=') {
          ++j;
          while (j < s.size() && is_ascii_space(s[j])) ++j;
          if (j < s.size() && (s[j] == '"' || s[j] == '\'')) {
            const char q = s[j];
            ++j;
            const size_t v0 = j;
            while (j < s.size() && s[j] != q) ++j;
            value = s.substr(v0, j - v0);
            if (j < s.size()) ++j;
          } else {
            const size_t v0 = j;
            while (j < s.size() && !is_ascii_space(s[j]) && s[j] != '>') ++j;
            value = s.substr(v0, j - v0);
          }
        }
        if (iequals(name, "charset")) {
          charset_attr = value;
          got_charset = true;
        } else if (iequals(name, "http-equiv")) {
          http_equiv = value;
        } else if (iequals(name, "content")) {
          content = value;
        }
      }
      if (got_charset) {
        if (const auto e = encoding_from_label(charset_attr)) return e;
      }
      if (iequals(trim(http_equiv), "content-type") && !content.empty()) {
        const std::string_view label = charset_from_content(content);
        if (!label.empty()) {
          if (const auto e = encoding_from_label(label)) return e;
        }
      }
      i = j;
      continue;
    }
    if (starts_ci(s, i, "<?xml")) {
      size_t j = i + 5;
      if (j < s.size() && !(is_ascii_space(s[j]) || s[j] == '?')) {
        ++i;
        continue;
      }
      const size_t end = s.find("?>", j);
      const std::string_view decl = s.substr(j, end == std::string_view::npos ? std::string_view::npos : end - j);
      // Look for encoding="..." / encoding='...'
      for (size_t k = 0; k + 8 <= decl.size(); ++k) {
        if (!starts_ci(decl, k, "encoding")) continue;
        size_t p = k + 8;
        while (p < decl.size() && is_ascii_space(decl[p])) ++p;
        if (p >= decl.size() || decl[p] != '=') continue;
        ++p;
        while (p < decl.size() && is_ascii_space(decl[p])) ++p;
        if (p >= decl.size() || (decl[p] != '"' && decl[p] != '\'')) continue;
        const char q = decl[p];
        ++p;
        const size_t v0 = p;
        while (p < decl.size() && decl[p] != q) ++p;
        const std::string_view label = decl.substr(v0, p - v0);
        if (const auto e = encoding_from_label(label)) return e;
      }
      i = end == std::string_view::npos ? s.size() : end + 2;
      continue;
    }
    ++i;
  }
  return std::nullopt;
}

SniffResult sniff_encoding(std::string_view bytes, std::string_view content_type) {
  SniffResult r;
  if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
      static_cast<unsigned char>(bytes[1]) == 0xBB && static_cast<unsigned char>(bytes[2]) == 0xBF) {
    r.encoding = Encoding::Utf8;
    r.bom_len = 3;
    return r;
  }
  if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFF && static_cast<unsigned char>(bytes[1]) == 0xFE) {
    r.encoding = Encoding::Utf16Le;
    r.bom_len = 2;
    return r;
  }
  if (bytes.size() >= 2 && static_cast<unsigned char>(bytes[0]) == 0xFE && static_cast<unsigned char>(bytes[1]) == 0xFF) {
    r.encoding = Encoding::Utf16Be;
    r.bom_len = 2;
    return r;
  }
  const std::string_view label = content_type_charset(content_type);
  if (!label.empty()) {
    if (const auto e = encoding_from_label(label)) {
      r.encoding = *e;
      r.from_transport = true;
      return r;
    }
  }
  if (const auto e = prescan_meta_encoding(bytes)) {
    r.encoding = *e;
    r.from_prescan = true;
    return r;
  }
  r.encoding = Encoding::Cp1252;
  return r;
}

}  // namespace btui::html
