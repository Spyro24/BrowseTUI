#include "html/style_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <limits>
#include <map>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace btui::html::detail {

bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower_str(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(ascii_lower(c));
  return out;
}

bool ieq(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
  }
  return true;
}

std::string_view trim_sv(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && is_ws(s[a])) ++a;
  while (b > a && is_ws(s[b - 1])) --b;
  return s.substr(a, b - a);
}

std::string strip_css_comments(std::string_view css) {
  std::string out;
  out.reserve(css.size());
  size_t i = 0;
  while (i < css.size()) {
    const char c = css[i];
    if (c == '"' || c == '\'') {
      const char q = c;
      out.push_back(c);
      ++i;
      while (i < css.size()) {
        const char d = css[i++];
        out.push_back(d);
        if (d == '\\' && i < css.size()) {
          out.push_back(css[i++]);
          continue;
        }
        if (d == q) break;
      }
      continue;
    }
    if (c == '\\' && i + 1 < css.size()) {
      out.push_back(c);
      out.push_back(css[i + 1]);
      i += 2;
      continue;
    }
    if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      const size_t end = css.find("*/", i + 2);
      if (end == std::string_view::npos) break;
      i = end + 2;
      out.push_back(' ');
      continue;
    }
    out.push_back(c);
    ++i;
  }
  return out;
}

std::vector<std::string_view> split_top_level(std::string_view s, char sep) {
  std::vector<std::string_view> out;
  int paren = 0;
  int bracket = 0;
  int brace = 0;
  char quote = 0;
  size_t start = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\' && i + 1 < s.size()) {
        ++i;
        continue;
      }
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\' && i + 1 < s.size()) {
      ++i;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '[') ++bracket;
    else if (c == ']' && bracket > 0) --bracket;
    else if (c == '{') ++brace;
    else if (c == '}' && brace > 0) --brace;
    else if (c == sep && paren == 0 && bracket == 0 && brace == 0) {
      out.push_back(s.substr(start, i - start));
      start = i + 1;
    }
  }
  out.push_back(s.substr(start));
  return out;
}

std::vector<std::string_view> split_top_level_ws(std::string_view s) {
  std::vector<std::string_view> out;
  int paren = 0;
  int bracket = 0;
  char quote = 0;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && is_ws(s[i])) ++i;
    if (i >= s.size()) break;
    const size_t a = i;
    paren = 0;
    bracket = 0;
    while (i < s.size()) {
      const char c = s[i];
      if (quote != 0) {
        if (c == '\\' && i + 1 < s.size()) {
          i += 2;
          continue;
        }
        if (c == quote) quote = 0;
        ++i;
        continue;
      }
      if (c == '\\' && i + 1 < s.size()) {
        i += 2;
        continue;
      }
      if (c == '"' || c == '\'') quote = c;
      else if (c == '(') ++paren;
      else if (c == ')' && paren > 0) --paren;
      else if (c == '[') ++bracket;
      else if (c == ']' && bracket > 0) --bracket;
      else if (paren == 0 && bracket == 0 && is_ws(c)) break;
      ++i;
    }
    out.push_back(s.substr(a, i - a));
  }
  return out;
}

void append_utf8_cp(std::string& out, char32_t cp) {
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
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

static int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static bool is_ident_start(char c) {
  const unsigned char u = static_cast<unsigned char>(c);
  return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || c == '_' || u >= 0x80 || c == '\\';
}

bool is_ident_char(char c) {
  const unsigned char u = static_cast<unsigned char>(c);
  return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '-' || c == '_' ||
         u >= 0x80 || c == '\\';
}

bool read_css_ident(std::string_view s, size_t& i, std::string& out) {
  out.clear();
  size_t p = i;
  if (p >= s.size()) return false;
  if (s[p] == '-') {
    if (p + 1 >= s.size()) return false;
    const char n = s[p + 1];
    if (!(is_ident_start(n) || n == '-')) return false;
    out.push_back('-');
    ++p;
  } else if (!is_ident_start(s[p])) {
    return false;
  }
  while (p < s.size()) {
    const char c = s[p];
    if (c == '\\' && p + 1 < s.size()) {
      ++p;
      const int h = hex_val(s[p]);
      if (h >= 0) {
        char32_t cp = 0;
        int n = 0;
        while (p < s.size() && n < 6) {
          const int hv = hex_val(s[p]);
          if (hv < 0) break;
          cp = cp * 16 + static_cast<char32_t>(hv);
          ++p;
          ++n;
        }
        if (p < s.size() && is_ws(s[p])) ++p;
        if (cp == 0 || cp > 0x10FFFF) cp = 0xFFFD;
        append_utf8_cp(out, cp);
      } else {
        out.push_back(s[p]);
        ++p;
      }
      continue;
    }
    if (!is_ident_char(c)) break;
    out.push_back(c);
    ++p;
  }
  if (out.empty()) return false;
  i = p;
  return true;
}

// ------------------------------------------------------------------ colours

struct NamedColor {
  const char* name;
  uint32_t rgb;
};

static const NamedColor kNamedColors[] = {
    {"aliceblue", 0xF0F8FF},       {"antiquewhite", 0xFAEBD7},    {"aqua", 0x00FFFF},
    {"aquamarine", 0x7FFFD4},      {"azure", 0xF0FFFF},           {"beige", 0xF5F5DC},
    {"bisque", 0xFFE4C4},          {"black", 0x000000},           {"blanchedalmond", 0xFFEBCD},
    {"blue", 0x0000FF},            {"blueviolet", 0x8A2BE2},      {"brown", 0xA52A2A},
    {"burlywood", 0xDEB887},       {"cadetblue", 0x5F9EA0},       {"chartreuse", 0x7FFF00},
    {"chocolate", 0xD2691E},       {"coral", 0xFF7F50},           {"cornflowerblue", 0x6495ED},
    {"cornsilk", 0xFFF8DC},        {"crimson", 0xDC143C},         {"cyan", 0x00FFFF},
    {"darkblue", 0x00008B},        {"darkcyan", 0x008B8B},        {"darkgoldenrod", 0xB8860B},
    {"darkgray", 0xA9A9A9},        {"darkgreen", 0x006400},       {"darkgrey", 0xA9A9A9},
    {"darkkhaki", 0xBDB76B},       {"darkmagenta", 0x8B008B},     {"darkolivegreen", 0x556B2F},
    {"darkorange", 0xFF8C00},      {"darkorchid", 0x9932CC},      {"darkred", 0x8B0000},
    {"darksalmon", 0xE9967A},      {"darkseagreen", 0x8FBC8F},    {"darkslateblue", 0x483D8B},
    {"darkslategray", 0x2F4F4F},   {"darkslategrey", 0x2F4F4F},   {"darkturquoise", 0x00CED1},
    {"darkviolet", 0x9400D3},      {"deeppink", 0xFF1493},        {"deepskyblue", 0x00BFFF},
    {"dimgray", 0x696969},         {"dimgrey", 0x696969},         {"dodgerblue", 0x1E90FF},
    {"firebrick", 0xB22222},       {"floralwhite", 0xFFFAF0},     {"forestgreen", 0x228B22},
    {"fuchsia", 0xFF00FF},         {"gainsboro", 0xDCDCDC},       {"ghostwhite", 0xF8F8FF},
    {"gold", 0xFFD700},            {"goldenrod", 0xDAA520},       {"gray", 0x808080},
    {"green", 0x008000},           {"greenyellow", 0xADFF2F},     {"grey", 0x808080},
    {"honeydew", 0xF0FFF0},        {"hotpink", 0xFF69B4},         {"indianred", 0xCD5C5C},
    {"indigo", 0x4B0082},          {"ivory", 0xFFFFF0},           {"khaki", 0xF0E68C},
    {"lavender", 0xE6E6FA},        {"lavenderblush", 0xFFF0F5},   {"lawngreen", 0x7CFC00},
    {"lemonchiffon", 0xFFFACD},    {"lightblue", 0xADD8E6},       {"lightcoral", 0xF08080},
    {"lightcyan", 0xE0FFFF},       {"lightgoldenrodyellow", 0xFAFAD2}, {"lightgray", 0xD3D3D3},
    {"lightgreen", 0x90EE90},      {"lightgrey", 0xD3D3D3},       {"lightpink", 0xFFB6C1},
    {"lightsalmon", 0xFFA07A},     {"lightseagreen", 0x20B2AA},   {"lightskyblue", 0x87CEFA},
    {"lightslategray", 0x778899},  {"lightslategrey", 0x778899},  {"lightsteelblue", 0xB0C4DE},
    {"lightyellow", 0xFFFFE0},     {"lime", 0x00FF00},            {"limegreen", 0x32CD32},
    {"linen", 0xFAF0E6},           {"magenta", 0xFF00FF},         {"maroon", 0x800000},
    {"mediumaquamarine", 0x66CDAA}, {"mediumblue", 0x0000CD},     {"mediumorchid", 0xBA55D3},
    {"mediumpurple", 0x9370DB},    {"mediumseagreen", 0x3CB371},  {"mediumslateblue", 0x7B68EE},
    {"mediumspringgreen", 0x00FA9A}, {"mediumturquoise", 0x48D1CC}, {"mediumvioletred", 0xC71585},
    {"midnightblue", 0x191970},    {"mintcream", 0xF5FFFA},       {"mistyrose", 0xFFE4E1},
    {"moccasin", 0xFFE4B5},        {"navajowhite", 0xFFDEAD},     {"navy", 0x000080},
    {"oldlace", 0xFDF5E6},         {"olive", 0x808000},           {"olivedrab", 0x6B8E23},
    {"orange", 0xFFA500},          {"orangered", 0xFF4500},       {"orchid", 0xDA70D6},
    {"palegoldenrod", 0xEEE8AA},   {"palegreen", 0x98FB98},       {"paleturquoise", 0xAFEEEE},
    {"palevioletred", 0xDB7093},   {"papayawhip", 0xFFEFD5},      {"peachpuff", 0xFFDAB9},
    {"peru", 0xCD853F},            {"pink", 0xFFC0CB},            {"plum", 0xDDA0DD},
    {"powderblue", 0xB0E0E6},      {"purple", 0x800080},          {"rebeccapurple", 0x663399},
    {"red", 0xFF0000},             {"rosybrown", 0xBC8F8F},       {"royalblue", 0x4169E1},
    {"saddlebrown", 0x8B4513},     {"salmon", 0xFA8072},          {"sandybrown", 0xF4A460},
    {"seagreen", 0x2E8B57},        {"seashell", 0xFFF5EE},        {"sienna", 0xA0522D},
    {"silver", 0xC0C0C0},          {"skyblue", 0x87CEEB},         {"slateblue", 0x6A5ACD},
    {"slategray", 0x708090},       {"slategrey", 0x708090},       {"snow", 0xFFFAFA},
    {"springgreen", 0x00FF7F},     {"steelblue", 0x4682B4},       {"tan", 0xD2B48C},
    {"teal", 0x008080},            {"thistle", 0xD8BFD8},         {"tomato", 0xFF6347},
    {"turquoise", 0x40E0D0},       {"violet", 0xEE82EE},          {"wheat", 0xF5DEB3},
    {"white", 0xFFFFFF},           {"whitesmoke", 0xF5F5F5},      {"yellow", 0xFFFF00},
    {"yellowgreen", 0x9ACD32},
};

static bool lookup_named(std::string_view lo, double& r, double& g, double& b) {
  // CSS system colours approximated with the terminal palette.
  struct Sys {
    const char* name;
    int rgb;  // -1 = terminal default text, -2 = terminal default background
  };
  static const Sys kSys[] = {
      {"canvas", -2},       {"canvastext", -1},  {"linktext", 0x0000ee},   {"visitedtext", 0x551a8b},
      {"activetext", 0xee0000}, {"buttonface", -2}, {"buttontext", -1},    {"field", -2},
      {"fieldtext", -1},    {"highlight", 0xffff00}, {"highlighttext", 0x000000}, {"graytext", 0x808080},
      {"mark", 0xffff00},   {"marktext", 0x000000}, {"selecteditem", 0xffff00}, {"selecteditemtext", 0x000000},
      {"buttonborder", 0x808080}, {"accentcolor", 0x0066cc}, {"activetext", 0xee0000},
      {"accentcolortext", 0xffffff}, {"activeborder", 0x808080}, {"activecaption", 0x000080},
      {"appworkspace", 0x808080}, {"background", 0x000000}, {"buttonhighlight", 0xffffff},
      {"buttonshadow", 0x404040}, {"captiontext", -1}, {"inactiveborder", 0x808080},
      {"inactivecaption", 0x808080}, {"inactivecaptiontext", 0xffffff}, {"infobackground", 0xffffe1},
      {"infotext", 0x000000}, {"menu", -2}, {"menutext", -1}, {"scrollbar", 0xc0c0c0},
      {"threeddarkshadow", 0x404040}, {"threedface", 0xc0c0c0}, {"threedhighlight", 0xffffff},
      {"threedlightshadow", 0xe0e0e0}, {"threedshadow", 0x808080}, {"window", -2},
      {"windowframe", 0x404040}, {"windowtext", -1},
  };
  for (const Sys& s : kSys) {
    if (lo == s.name) {
      if (s.rgb == -1) { r = -1; g = 0; b = 0; return true; }
      if (s.rgb == -2) { r = -2; g = -2; b = -2; return true; }
      r = static_cast<double>((s.rgb >> 16) & 0xFF);
      g = static_cast<double>((s.rgb >> 8) & 0xFF);
      b = static_cast<double>(s.rgb & 0xFF);
      return true;
    }
  }
  for (const NamedColor& n : kNamedColors) {
    if (lo == n.name) {
      r = static_cast<double>((n.rgb >> 16) & 0xFF);
      g = static_cast<double>((n.rgb >> 8) & 0xFF);
      b = static_cast<double>(n.rgb & 0xFF);
      return true;
    }
  }
  return false;
}

static bool parse_number(std::string_view t, double& v) {
  t = trim_sv(t);
  if (t.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (t[i] == '+' || t[i] == '-') {
    neg = t[i] == '-';
    ++i;
  }
  bool digits = false;
  double whole = 0.0;
  while (i < t.size() && is_digit(t[i])) {
    whole = whole * 10.0 + static_cast<double>(t[i] - '0');
    digits = true;
    ++i;
  }
  double frac = 0.0;
  double scale = 0.1;
  if (i < t.size() && t[i] == '.') {
    ++i;
    while (i < t.size() && is_digit(t[i])) {
      frac += static_cast<double>(t[i] - '0') * scale;
      scale *= 0.1;
      digits = true;
      ++i;
    }
  }
  if (!digits) return false;
  double exp_part = 1.0;
  if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
    ++i;
    bool eneg = false;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
      eneg = t[i] == '-';
      ++i;
    }
    int e = 0;
    bool edig = false;
    while (i < t.size() && is_digit(t[i])) {
      edig = true;
      if (e < 1000) e = e * 10 + (t[i] - '0');
      ++i;
    }
    if (!edig) return false;
    exp_part = std::pow(10.0, static_cast<double>(eneg ? -e : e));
  }
  if (i != t.size()) return false;
  v = (whole + frac) * exp_part;
  if (neg) v = -v;
  return true;
}

static bool eval_calc_number(std::string_view t, double& out);

static bool parse_pct_or_num(std::string_view t, double pct_scale, double& val) {
  t = trim_sv(t);
  if (t.empty()) return false;
  if (t.back() == '%') {
    double n = 0.0;
    if (!parse_number(t.substr(0, t.size() - 1), n)) return false;
    val = n * pct_scale / 100.0;
    return true;
  }
  if (parse_number(t, val)) return true;
  if (t.find('(') != std::string_view::npos) return eval_calc_number(t, val);
  return false;
}

static bool parse_angle_deg(std::string_view t, double& deg) {
  t = trim_sv(t);
  if (t.empty()) return false;
  double n = 0.0;
  if (parse_number(t, n)) {
    deg = n;
    return true;
  }
  size_t i = 0;
  while (i < t.size() && (is_digit(t[i]) || t[i] == '.' || t[i] == '+' || t[i] == '-' || t[i] == 'e' || t[i] == 'E')) ++i;
  if (i == 0 || i >= t.size()) return false;
  if (!parse_number(t.substr(0, i), n)) return false;
  const std::string unit = lower_str(trim_sv(t.substr(i)));
  if (unit == "deg") deg = n;
  else if (unit == "rad") deg = n * 180.0 / 3.14159265358979323846;
  else if (unit == "grad") deg = n * 0.9;
  else if (unit == "turn") deg = n * 360.0;
  else return false;
  return true;
}

static void clamp_rgb(double& r, double& g, double& b) {
  r = std::clamp(r, 0.0, 255.0);
  g = std::clamp(g, 0.0, 255.0);
  b = std::clamp(b, 0.0, 255.0);
}

static void hsl_to_rgb(double h, double s, double l, double& r, double& g, double& b) {
  h = std::fmod(h, 360.0);
  if (h < 0) h += 360.0;
  s = std::clamp(s, 0.0, 1.0);
  l = std::clamp(l, 0.0, 1.0);
  const double c = (1.0 - std::fabs(2.0 * l - 1.0)) * s;
  const double hp = h / 60.0;
  const double x = c * (1.0 - std::fabs(std::fmod(hp, 2.0) - 1.0));
  double r1 = 0, g1 = 0, b1 = 0;
  if (hp < 1) { r1 = c; g1 = x; }
  else if (hp < 2) { r1 = x; g1 = c; }
  else if (hp < 3) { g1 = c; b1 = x; }
  else if (hp < 4) { g1 = x; b1 = c; }
  else if (hp < 5) { r1 = x; b1 = c; }
  else { r1 = c; b1 = x; }
  const double m = l - c / 2.0;
  r = (r1 + m) * 255.0;
  g = (g1 + m) * 255.0;
  b = (b1 + m) * 255.0;
}

static double srgb_encode(double c) {
  c = std::clamp(c, 0.0, 1.0);
  const double v = c <= 0.0031308 ? 12.92 * c : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
  return std::clamp(v, 0.0, 1.0) * 255.0;
}

static bool split_color_args(std::string_view inner, std::vector<std::string_view>& comps, std::string_view& alpha) {
  std::string_view alpha_part;
  // Find a top-level slash.
  int paren = 0;
  char quote = 0;
  size_t slash = std::string_view::npos;
  for (size_t i = 0; i < inner.size(); ++i) {
    const char c = inner[i];
    if (quote != 0) {
      if (c == '\\') { ++i; continue; }
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '/' && paren == 0) {
      slash = i;
      break;
    }
  }
  if (slash != std::string_view::npos) {
    alpha_part = trim_sv(inner.substr(slash + 1));
    inner = inner.substr(0, slash);
  }
  const auto commas = split_top_level(inner, ',');
  if (commas.size() > 1) {
    for (std::string_view p : commas) comps.push_back(trim_sv(p));
  } else {
    for (std::string_view p : split_top_level_ws(inner)) comps.push_back(p);
  }
  if (!alpha_part.empty()) alpha = alpha_part;
  else if (comps.size() == 4) {
    alpha = comps[3];
    comps.pop_back();
  }
  return !comps.empty();
}

static bool parse_alpha(std::string_view t, double& a) {
  if (t.empty()) return true;
  double v = 1.0;
  if (!parse_pct_or_num(t, 1.0, v)) return false;
  a = std::clamp(v, 0.0, 1.0);
  return true;
}

static bool color_function(std::string_view name, std::string_view inner, double& r, double& g, double& b, double& a);

bool parse_color_rgb(std::string_view text, double& r, double& g, double& b, double& a) {
  r = g = b = 0.0;
  a = 1.0;
  std::string_view t = trim_sv(text);
  if (t.empty()) return false;
  if (t[0] == '#') {
    int hv[8];
    const size_t n = t.size() - 1;
    if (n != 3 && n != 4 && n != 6 && n != 8) return false;
    for (size_t i = 0; i < n; ++i) {
      hv[i] = hex_val(t[1 + i]);
      if (hv[i] < 0) return false;
    }
    auto dup = [&](int v) { return static_cast<double>(v * 16 + v); };
    if (n == 3 || n == 4) {
      r = dup(hv[0]);
      g = dup(hv[1]);
      b = dup(hv[2]);
      if (n == 4) a = dup(hv[3]) / 255.0;
    } else {
      r = static_cast<double>(hv[0] * 16 + hv[1]);
      g = static_cast<double>(hv[2] * 16 + hv[3]);
      b = static_cast<double>(hv[4] * 16 + hv[5]);
      if (n == 8) a = static_cast<double>(hv[6] * 16 + hv[7]) / 255.0;
    }
    return true;
  }
  const std::string lo = lower_str(t);
  if (lo == "transparent") {
    a = 0.0;
    return true;
  }
  if (lookup_named(lo, r, g, b)) {
    if (r == -1.0 || r == -2.0) {
      r = -1.0; g = 0.0; b = 0.0;  // caller treats negative as terminal default
    }
    return true;
  }
  if (t.back() != ')') return false;
  const size_t open = t.find('(');
  if (open == std::string_view::npos || open == 0) return false;
  const std::string fname = lower_str(trim_sv(t.substr(0, open)));
  const std::string_view inner = trim_sv(t.substr(open + 1, t.size() - open - 2));
  return color_function(fname, inner, r, g, b, a);
}

static bool gradient_avg_color(std::string_view inner, double& r, double& g, double& b, double& a) {
  double sr = 0, sg = 0, sb = 0;
  int n = 0;
  for (const std::string_view stop : split_top_level(inner, ',')) {
    const auto toks = split_top_level_ws(stop);
    if (toks.empty()) continue;
    double cr = 0, cg = 0, cb = 0, ca = 1;
    if (parse_color_rgb(toks[0], cr, cg, cb, ca) && cr >= 0) {
      sr += cr; sg += cg; sb += cb; ++n;
    }
  }
  if (n == 0) return false;
  r = sr / n; g = sg / n; b = sb / n; a = 1.0;
  return true;
}

static double norm_hue(double h) {
  h = std::fmod(h, 360.0);
  if (h < 0.0) h += 360.0;
  return h;
}

static double srgb_dec_unit(double v) {
  v = std::clamp(v, 0.0, 255.0) / 255.0;
  return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

static double srgb_enc_unit(double v) {
  v = std::clamp(v, 0.0, 1.0);
  const double e = v <= 0.0031308 ? 12.92 * v : 1.055 * std::pow(v, 1.0 / 2.4) - 0.055;
  return std::clamp(e, 0.0, 1.0) * 255.0;
}

struct MixColor {
  double x = 0.0;
  double y = 0.0;
  double z = 0.0;
};

static MixColor rgb_to_oklab(double r, double g, double b) {
  const double lr = srgb_dec_unit(r), lg = srgb_dec_unit(g), lb = srgb_dec_unit(b);
  const double l = 0.4122214708 * lr + 0.5363325363 * lg + 0.0514459929 * lb;
  const double m = 0.2119034982 * lr + 0.6806995451 * lg + 0.1073969566 * lb;
  const double s = 0.0883024619 * lr + 0.2817188376 * lg + 0.6299787005 * lb;
  const double l_ = std::cbrt(l), m_ = std::cbrt(m), s_ = std::cbrt(s);
  return MixColor{0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
                  1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
                  0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_};
}

static void oklab_to_rgb(const MixColor& c, double& r, double& g, double& b) {
  const double l_ = c.x + 0.3963377774 * c.y + 0.2158037573 * c.z;
  const double m_ = c.x - 0.1055613458 * c.y - 0.0638541728 * c.z;
  const double s_ = c.x - 0.0894841775 * c.y - 1.2914855480 * c.z;
  const double l3 = l_ * l_ * l_, m3 = m_ * m_ * m_, s3 = s_ * s_ * s_;
  r = srgb_encode(4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3);
  g = srgb_encode(-1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3);
  b = srgb_encode(-0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3);
}

static MixColor rgb_to_lab(double r, double g, double b) {
  const double lr = srgb_dec_unit(r), lg = srgb_dec_unit(g), lb = srgb_dec_unit(b);
  const double X = 0.4124564 * lr + 0.3575761 * lg + 0.1804375 * lb;
  const double Y = 0.2126729 * lr + 0.7151522 * lg + 0.0721750 * lb;
  const double Z = 0.0193339 * lr + 0.1191920 * lg + 0.9503041 * lb;
  const double X2 = 1.0478112 * X + 0.0228866 * Y - 0.0501270 * Z;
  const double Y2 = 0.0295424 * X + 0.9904844 * Y - 0.0170491 * Z;
  const double Z2 = -0.0092345 * X + 0.0150436 * Y + 0.7521316 * Z;
  auto f = [](double t) { return t > 0.008856 ? std::cbrt(t) : 7.787 * t + 16.0 / 116.0; };
  const double fx = f(X2 / 0.96422), fy = f(Y2), fz = f(Z2 / 0.82521);
  return MixColor{116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)};
}

static void lab_to_rgb(const MixColor& c, double& r, double& g, double& b) {
  const double fy = (c.x + 16.0) / 116.0;
  const double fx = fy + c.y / 500.0;
  const double fz = fy - c.z / 200.0;
  auto finv = [](double t) {
    const double t3 = t * t * t;
    return t3 > 0.008856 ? t3 : (t - 16.0 / 116.0) / 7.787;
  };
  const double X = 0.96422 * finv(fx), Y = 1.0 * finv(fy), Z = 0.82521 * finv(fz);
  const double X2 = 0.9555766 * X - 0.0230393 * Y + 0.0631636 * Z;
  const double Y2 = -0.0282895 * X + 1.0099416 * Y + 0.0210077 * Z;
  const double Z2 = 0.0122982 * X - 0.0204830 * Y + 1.3299098 * Z;
  r = srgb_encode(3.2404542 * X2 - 1.5371385 * Y2 - 0.4985314 * Z2);
  g = srgb_encode(-0.9692660 * X2 + 1.8760108 * Y2 + 0.0415560 * Z2);
  b = srgb_encode(0.0556434 * X2 - 0.2040259 * Y2 + 1.0572252 * Z2);
}

static void rgb_to_hsl(double r, double g, double b, double& h, double& s, double& l) {
  r /= 255.0; g /= 255.0; b /= 255.0;
  const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
  const double d = mx - mn;
  l = (mx + mn) / 2.0;
  s = d == 0.0 ? 0.0 : d / (1.0 - std::fabs(2.0 * l - 1.0));
  if (d == 0.0) h = 0.0;
  else if (mx == r) h = 60.0 * std::fmod((g - b) / d, 6.0);
  else if (mx == g) h = 60.0 * ((b - r) / d + 2.0);
  else h = 60.0 * ((r - g) / d + 4.0);
  h = norm_hue(h);
}

static void rgb_to_hwb(double r, double g, double b, double& h, double& w, double& bl) {
  double s = 0.0, l = 0.0;
  rgb_to_hsl(r, g, b, h, s, l);
  w = std::min({r, g, b}) / 255.0;
  bl = 1.0 - std::max({r, g, b}) / 255.0;
}

static void hwb_to_rgb(double h, double w, double bl, double& r, double& g, double& b) {
  w = std::clamp(w, 0.0, 1.0);
  bl = std::clamp(bl, 0.0, 1.0);
  if (w + bl >= 1.0) {
    const double gray = w / (w + bl) * 255.0;
    r = g = b = gray;
    return;
  }
  hsl_to_rgb(h, 1.0, 0.5, r, g, b);
  r = r * (1.0 - w - bl) + w * 255.0;
  g = g * (1.0 - w - bl) + w * 255.0;
  b = b * (1.0 - w - bl) + w * 255.0;
}

enum class HueMethod { Shorter, Longer, Increasing, Decreasing };

static double adjust_hue_for_method(double h1, double h2, HueMethod m) {
  h1 = norm_hue(h1);
  h2 = norm_hue(h2);
  const double diff = h2 - h1;
  if (m == HueMethod::Shorter) {
    if (diff > 180.0) h2 -= 360.0;
    else if (diff < -180.0) h2 += 360.0;
  } else if (m == HueMethod::Longer) {
    if (diff > 0.0 && diff < 180.0) h2 -= 360.0;
    else if (diff > -180.0 && diff <= 0.0) h2 += 360.0;
  } else if (m == HueMethod::Increasing) {
    if (h2 < h1) h2 += 360.0;
  } else {
    if (h2 > h1) h2 -= 360.0;
  }
  return h2;
}

static double mix_hue(double h1, double h2, double w1, double w2, HueMethod m, bool powerless1, bool powerless2) {
  if (powerless1 && powerless2) return 0.0;
  if (powerless1) return norm_hue(h2);
  if (powerless2) return norm_hue(h1);
  const double h2adj = adjust_hue_for_method(h1, h2, m);
  return norm_hue(norm_hue(h1) * w1 + h2adj * w2);
}

enum class MixSpace { Srgb, SrgbLinear, DisplayP3, Lab, Lch, Oklab, Oklch, Hsl, Hwb, XyzD65, XyzD50, A98Rgb, ProphotoRgb, Rec2020 };

static bool parse_mix_space(std::string_view s, MixSpace& out) {
  if (s == "srgb") out = MixSpace::Srgb;
  else if (s == "srgb-linear") out = MixSpace::SrgbLinear;
  else if (s == "display-p3") out = MixSpace::DisplayP3;
  else if (s == "lab") out = MixSpace::Lab;
  else if (s == "lch") out = MixSpace::Lch;
  else if (s == "oklab") out = MixSpace::Oklab;
  else if (s == "oklch") out = MixSpace::Oklch;
  else if (s == "hsl") out = MixSpace::Hsl;
  else if (s == "hwb") out = MixSpace::Hwb;
  else if (s == "xyz" || s == "xyz-d65") out = MixSpace::XyzD65;
  else if (s == "xyz-d50") out = MixSpace::XyzD50;
  else if (s == "a98-rgb") out = MixSpace::A98Rgb;
  else if (s == "prophoto-rgb") out = MixSpace::ProphotoRgb;
  else if (s == "rec2020") out = MixSpace::Rec2020;
  else return false;
  return true;
}

static bool mix_space_polar(MixSpace sp) {
  return sp == MixSpace::Lch || sp == MixSpace::Oklch || sp == MixSpace::Hsl || sp == MixSpace::Hwb;
}

static void linear_to_xyz(double lr, double lg, double lb, double& X, double& Y, double& Z) {
  X = 0.4124564 * lr + 0.3575761 * lg + 0.1804375 * lb;
  Y = 0.2126729 * lr + 0.7151522 * lg + 0.0721750 * lb;
  Z = 0.0193339 * lr + 0.1191920 * lg + 0.9503041 * lb;
}

static void xyz_to_linear(double X, double Y, double Z, double& lr, double& lg, double& lb) {
  lr = 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
  lg = -0.9692660 * X + 1.8760108 * Y + 0.0415560 * Z;
  lb = 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;
}

// Converts normalized (0..1) coordinates in a CSS color() RGB/XYZ space to
// gamma-encoded sRGB (0..255). Returns false for non-RGB/XYZ spaces.
static bool is_color_fn_space(MixSpace sp) {
  return sp == MixSpace::Srgb || sp == MixSpace::SrgbLinear || sp == MixSpace::DisplayP3 ||
         sp == MixSpace::A98Rgb || sp == MixSpace::ProphotoRgb || sp == MixSpace::Rec2020 ||
         sp == MixSpace::XyzD65 || sp == MixSpace::XyzD50;
}

static double srgb_decode_unclamped(double v) {
  const double a = std::fabs(v);
  const double l = a <= 0.04045 ? a / 12.92 : std::pow((a + 0.055) / 1.055, 2.4);
  return v < 0.0 ? -l : l;
}

static double sign_pow(double v, double e) {
  const double a = std::pow(std::fabs(v), e);
  return v < 0.0 ? -a : a;
}

static double srgb_encode_unit_unclamped(double v) {
  const double a = std::fabs(v);
  const double e = a <= 0.0031308 ? 12.92 * a : 1.055 * std::pow(a, 1.0 / 2.4) - 0.055;
  return (v < 0.0 ? -e : e) * 255.0;
}

static bool color_space_unit_to_srgb(MixSpace sp, const double in[3], double& r, double& g, double& b) {
  if (!is_color_fn_space(sp)) return false;
  double lr = 0, lg = 0, lb = 0;
  if (sp == MixSpace::Srgb) {
    r = std::clamp(in[0], 0.0, 1.0) * 255.0;
    g = std::clamp(in[1], 0.0, 1.0) * 255.0;
    b = std::clamp(in[2], 0.0, 1.0) * 255.0;
    return true;
  }
  if (sp == MixSpace::SrgbLinear) {
    lr = in[0]; lg = in[1]; lb = in[2];
  } else if (sp == MixSpace::DisplayP3) {
    const double pr = srgb_decode_unclamped(in[0]), pg = srgb_decode_unclamped(in[1]), pb = srgb_decode_unclamped(in[2]);
    const double X = 0.4865709486 * pr + 0.2656676932 * pg + 0.1982172852 * pb;
    const double Y = 0.2289745641 * pr + 0.6917385218 * pg + 0.0792869141 * pb;
    const double Z = 0.0 * pr + 0.0451133819 * pg + 1.0439443689 * pb;
    xyz_to_linear(X, Y, Z, lr, lg, lb);
  } else if (sp == MixSpace::A98Rgb) {
    const double ar = sign_pow(in[0], 563.0 / 256.0), ag = sign_pow(in[1], 563.0 / 256.0), ab = sign_pow(in[2], 563.0 / 256.0);
    const double X = 0.5766690429 * ar + 0.1855582379 * ag + 0.1882286462 * ab;
    const double Y = 0.2973449753 * ar + 0.6273635663 * ag + 0.0752914585 * ab;
    const double Z = 0.0270313614 * ar + 0.0706888525 * ag + 0.9913375368 * ab;
    xyz_to_linear(X, Y, Z, lr, lg, lb);
  } else if (sp == MixSpace::ProphotoRgb) {
    auto dec = [](double v) {
      const double a = std::fabs(v);
      const double l = a <= 16.0 / 512.0 ? a / 16.0 : std::pow(a, 1.8);
      return v < 0.0 ? -l : l;
    };
    const double pr = dec(in[0]), pg = dec(in[1]), pb = dec(in[2]);
    const double X50 = 0.7977604897 * pr + 0.1351858372 * pg + 0.0313493496 * pb;
    const double Y50 = 0.2880711282 * pr + 0.7118432178 * pg + 0.0000856540 * pb;
    const double Z50 = 0.8251046025 * pb;
    const double X = 0.9555766 * X50 - 0.0230393 * Y50 + 0.0631636 * Z50;
    const double Y = -0.0282895 * X50 + 1.0099416 * Y50 + 0.0210077 * Z50;
    const double Z = 0.0122982 * X50 - 0.0204830 * Y50 + 1.3299098 * Z50;
    xyz_to_linear(X, Y, Z, lr, lg, lb);
  } else if (sp == MixSpace::Rec2020) {
    auto dec = [](double v) {
      const double a = std::fabs(v);
      const double l = a < 0.0812428582986315 ? a / 4.5 : std::pow((a + 0.09929682680944) / 1.09929682680944, 1.0 / 0.45);
      return v < 0.0 ? -l : l;
    };
    const double rr = dec(in[0]), rg = dec(in[1]), rb = dec(in[2]);
    const double X = 0.6369580483 * rr + 0.1446169036 * rg + 0.1688809752 * rb;
    const double Y = 0.2627002120 * rr + 0.6779980715 * rg + 0.0593017165 * rb;
    const double Z = 0.0 * rr + 0.0280726930 * rg + 1.0609850577 * rb;
    xyz_to_linear(X, Y, Z, lr, lg, lb);
  } else if (sp == MixSpace::XyzD65) {
    xyz_to_linear(in[0], in[1], in[2], lr, lg, lb);
  } else if (sp == MixSpace::XyzD50) {
    const double X = 0.9555766 * in[0] - 0.0230393 * in[1] + 0.0631636 * in[2];
    const double Y = -0.0282895 * in[0] + 1.0099416 * in[1] + 0.0210077 * in[2];
    const double Z = 0.0122982 * in[0] - 0.0204830 * in[1] + 1.3299098 * in[2];
    xyz_to_linear(X, Y, Z, lr, lg, lb);
  }
  r = srgb_encode_unit_unclamped(lr);
  g = srgb_encode_unit_unclamped(lg);
  b = srgb_encode_unit_unclamped(lb);
  clamp_rgb(r, g, b);
  return true;
}

// Converts gamma-encoded sRGB (0..255) to normalized coordinates in a
// color() RGB/XYZ space.
static bool srgb_to_color_space_unit(MixSpace sp, double r, double g, double b, double out[3]) {
  if (!is_color_fn_space(sp)) return false;
  if (sp == MixSpace::Srgb) {
    out[0] = std::clamp(r / 255.0, 0.0, 1.0);
    out[1] = std::clamp(g / 255.0, 0.0, 1.0);
    out[2] = std::clamp(b / 255.0, 0.0, 1.0);
    return true;
  }
  const double lr = srgb_dec_unit(r), lg = srgb_dec_unit(g), lb = srgb_dec_unit(b);
  if (sp == MixSpace::SrgbLinear) {
    out[0] = lr; out[1] = lg; out[2] = lb;
    return true;
  }
  double X = 0, Y = 0, Z = 0;
  linear_to_xyz(lr, lg, lb, X, Y, Z);
  if (sp == MixSpace::XyzD65) {
    out[0] = X; out[1] = Y; out[2] = Z;
    return true;
  }
  if (sp == MixSpace::XyzD50) {
    out[0] = 1.0478112 * X + 0.0228866 * Y - 0.0501270 * Z;
    out[1] = 0.0295424 * X + 0.9904844 * Y - 0.0170491 * Z;
    out[2] = -0.0092345 * X + 0.0150436 * Y + 0.7521316 * Z;
    return true;
  }
  if (sp == MixSpace::ProphotoRgb) {
    const double X50 = 1.0478112 * X + 0.0228866 * Y - 0.0501270 * Z;
    const double Y50 = 0.0295424 * X + 0.9904844 * Y - 0.0170491 * Z;
    const double Z50 = -0.0092345 * X + 0.0150436 * Y + 0.7521316 * Z;
    const double pr = 1.3457989731 * X50 - 0.2555801001 * Y50 - 0.0511062851 * Z50;
    const double pg = -0.5446224938 * X50 + 1.5082327413 * Y50 + 0.0205360323 * Z50;
    const double pb = 0.0 * X50 + 0.0 * Y50 + 1.2119675457 * Z50;
    auto enc = [](double v) {
      const double a = std::fabs(v);
      const double e = a <= 1.0 / 512.0 ? 16.0 * a : std::pow(a, 1.0 / 1.8);
      return v < 0.0 ? -e : e;
    };
    out[0] = enc(pr); out[1] = enc(pg); out[2] = enc(pb);
    return true;
  }
  double lr2 = 0, lg2 = 0, lb2 = 0;
  if (sp == MixSpace::DisplayP3) {
    const double pr = 2.4934969124 * X - 0.9313836182 * Y - 0.4027107844 * Z;
    const double pg = -0.8294889699 * X + 1.7626640606 * Y + 0.0236246858 * Z;
    const double pb = 0.0358458303 * X - 0.0761723893 * Y + 0.9568845240 * Z;
    lr2 = pr; lg2 = pg; lb2 = pb;
  } else if (sp == MixSpace::A98Rgb) {
    const double ar = 2.0415879039 * X - 0.5650069743 * Y - 0.3447313507 * Z;
    const double ag = -0.9692436364 * X + 1.8759675014 * Y + 0.0415550574 * Z;
    const double ab = 0.0134442806 * X - 0.1183623922 * Y + 1.0151749944 * Z;
    lr2 = ar; lg2 = ag; lb2 = ab;
  } else if (sp == MixSpace::Rec2020) {
    const double rr = 1.7166511880 * X - 0.3556707838 * Y - 0.2533662814 * Z;
    const double rg = -0.6666843518 * X + 1.6164812367 * Y + 0.0157685458 * Z;
    const double rb = 0.0176398574 * X - 0.0427706132 * Y + 0.9421031212 * Z;
    lr2 = rr; lg2 = rg; lb2 = rb;
  }
  auto enc = [sp](double v) {
    if (sp == MixSpace::A98Rgb) return sign_pow(v, 256.0 / 563.0);
    if (sp == MixSpace::Rec2020) {
      const double a = std::fabs(v);
      const double e = a < 0.018053968510807 ? 4.5 * a : 1.09929682680944 * std::pow(a, 0.45) - 0.09929682680944;
      return v < 0.0 ? -e : e;
    }
    return srgb_encode_unit_unclamped(v) / 255.0;
  };
  out[0] = enc(lr2); out[1] = enc(lg2); out[2] = enc(lb2);
  return true;
}

static void rgb_to_mix_space(MixSpace sp, double r, double g, double b, double out[3], bool& powerless) {
  powerless = false;
  if (sp == MixSpace::Srgb) { out[0] = r; out[1] = g; out[2] = b; return; }
  if (sp == MixSpace::SrgbLinear) { out[0] = srgb_dec_unit(r); out[1] = srgb_dec_unit(g); out[2] = srgb_dec_unit(b); return; }
  if (is_color_fn_space(sp)) {
    srgb_to_color_space_unit(sp, r, g, b, out);
    return;
  }
  switch (sp) {
    case MixSpace::Lab: {
      const MixColor c = rgb_to_lab(r, g, b); out[0] = c.x; out[1] = c.y; out[2] = c.z; return;
    }
    case MixSpace::Oklab: {
      const MixColor c = rgb_to_oklab(r, g, b); out[0] = c.x; out[1] = c.y; out[2] = c.z; return;
    }
    case MixSpace::Lch: {
      const MixColor c = rgb_to_lab(r, g, b);
      out[0] = c.x; out[1] = std::hypot(c.y, c.z); out[2] = norm_hue(std::atan2(c.z, c.y) * 180.0 / 3.14159265358979323846);
      powerless = out[1] < 1e-6;
      return;
    }
    case MixSpace::Oklch: {
      const MixColor c = rgb_to_oklab(r, g, b);
      out[0] = c.x; out[1] = std::hypot(c.y, c.z); out[2] = norm_hue(std::atan2(c.z, c.y) * 180.0 / 3.14159265358979323846);
      powerless = out[1] < 1e-6;
      return;
    }
    case MixSpace::Hsl: {
      double s = 0, l = 0;
      rgb_to_hsl(r, g, b, out[0], s, l);
      out[1] = s; out[2] = l; powerless = s < 1e-6;
      return;
    }
    case MixSpace::Hwb: {
      double w = 0, bl = 0;
      rgb_to_hwb(r, g, b, out[0], w, bl);
      out[1] = w; out[2] = bl; powerless = (w + bl) > 1.0 - 1e-6;
      return;
    }
    default: out[0] = 0; out[1] = 0; out[2] = 0; return;
  }
}

static void mix_space_to_rgb(MixSpace sp, const double in[3], double& r, double& g, double& b) {
  if (sp == MixSpace::Srgb) { r = in[0]; g = in[1]; b = in[2]; return; }
  if (sp == MixSpace::SrgbLinear) { r = srgb_enc_unit(in[0]); g = srgb_enc_unit(in[1]); b = srgb_enc_unit(in[2]); return; }
  if (is_color_fn_space(sp)) {
    color_space_unit_to_srgb(sp, in, r, g, b);
    return;
  }
  switch (sp) {
    case MixSpace::Lab: lab_to_rgb(MixColor{in[0], in[1], in[2]}, r, g, b); break;
    case MixSpace::Lch: {
      const double rad = in[2] * 3.14159265358979323846 / 180.0;
      lab_to_rgb(MixColor{in[0], in[1] * std::cos(rad), in[1] * std::sin(rad)}, r, g, b); break;
    }
    case MixSpace::Oklab: oklab_to_rgb(MixColor{in[0], in[1], in[2]}, r, g, b); break;
    case MixSpace::Oklch: {
      const double rad = in[2] * 3.14159265358979323846 / 180.0;
      oklab_to_rgb(MixColor{in[0], in[1] * std::cos(rad), in[1] * std::sin(rad)}, r, g, b); break;
    }
    case MixSpace::Hsl: hsl_to_rgb(in[0], in[1], in[2], r, g, b); break;
    case MixSpace::Hwb: hwb_to_rgb(in[0], in[1], in[2], r, g, b); break;
    default: break;
  }
  clamp_rgb(r, g, b);
}

static bool split_first_top_token(std::string_view s, std::string_view& first, std::string_view& rest) {
  s = trim_sv(s);
  int paren = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (paren == 0 && is_ws(c)) {
      first = s.substr(0, i);
      rest = trim_sv(s.substr(i));
      return !first.empty();
    }
  }
  first = s;
  rest = {};
  return !first.empty();
}

static std::string format_rel_num(double v) {
  char buf[64];
  std::snprintf(buf, sizeof buf, "%.10g", v);
  return std::string(buf);
}

static bool eval_rel_value(std::string_view expr, const std::map<std::string, double>& vars, double pct_scale,
                           double& out, bool allow_angle = false) {
  const std::string_view t = trim_sv(expr);
  if (t.empty()) return false;
  const std::string lo = lower_str(t);
  if (lo == "none") { out = 0.0; return true; }
  const auto vit = vars.find(lo);
  if (vit != vars.end()) { out = vit->second; return true; }
  if (allow_angle) {
    struct AngleUnit { const char* suffix; double scale; };
    static const AngleUnit kUnits[] = {{"deg", 1.0}, {"grad", 0.9}, {"rad", 57.2957795130823208768}, {"turn", 360.0}};
    for (const AngleUnit& u : kUnits) {
      const size_t len = std::char_traits<char>::length(u.suffix);
      if (lo.size() > len && lo.compare(lo.size() - len, len, u.suffix) == 0) {
        double n = 0.0;
        if (parse_number(t.substr(0, t.size() - len), n)) { out = n * u.scale; return true; }
      }
    }
  }
  double num = 0.0;
  if (t.back() == '%' && parse_number(t.substr(0, t.size() - 1), num)) {
    out = num * pct_scale / 100.0;
    return true;
  }
  if (parse_number(t, num)) { out = num; return true; }
  if (t.find('(') != std::string_view::npos) {
    std::string sub;
    sub.reserve(t.size() + 16);
    for (size_t i = 0; i < t.size();) {
      const char c = t[i];
      const bool ident_start = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
      if (ident_start) {
        size_t j = i + 1;
        while (j < t.size()) {
          const char d = t[j];
          const bool id = (d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z') || (d >= '0' && d <= '9') || d == '_' || d == '-';
          if (!id) break;
          ++j;
        }
        const std::string id = lower_str(t.substr(i, j - i));
        const bool followed_open = j < t.size() && t[j] == '(';
        static const char* const kMathFns[] = {"calc", "min", "max", "clamp", "abs", "sign", "sqrt", "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "pow", "mod", "rem", "hypot", "log", "exp", "round", "progress", "random", "calc-size", "anchor", "anchor-size"};
        bool is_math_fn = false;
        if (followed_open) {
          for (const char* fn : kMathFns) if (id == fn) { is_math_fn = true; break; }
        }
        if (is_math_fn) {
          sub.append(t.substr(i, j - i));
          i = j;
          continue;
        }
        const auto it = vars.find(id);
        if (it == vars.end()) return false;
        sub += format_rel_num(it->second);
        i = j;
        continue;
      }
      sub.push_back(c);
      ++i;
    }
    if (!eval_calc_number(sub, num)) return false;
    out = num;
    return true;
  }
  return false;
}

static bool color_function(std::string_view name, std::string_view inner, double& r, double& g, double& b, double& a) {
  if (name == "contrast-color") {
    const auto parts = split_top_level(inner, ',');
    if (parts.empty() || !parse_color_rgb(parts[0], r, g, b, a)) return false;
    if (r < 0) { r = g = b = 0; }
    auto lin = [](double x) { x /= 255.0; return x <= 0.04045 ? x / 12.92 : std::pow((x + 0.055) / 1.055, 2.4); };
    const double lum = 0.2126 * lin(r) + 0.7152 * lin(g) + 0.0722 * lin(b);
    r = g = b = lum > 0.179 ? 0.0 : 255.0; a = 1.0; return true;
  }
  if (name == "device-cmyk") {
    std::vector<std::string_view> cc; std::string_view al;
    if (!split_color_args(inner, cc, al)) return false;
    if (cc.size() == 3 && !al.empty()) cc.push_back(al);
    if (cc.size() != 4) return false;
    al = {};
    double c = 0, m = 0, y = 0, k = 0;
    if (!parse_pct_or_num(cc[0], 1, c) || !parse_pct_or_num(cc[1], 1, m) || !parse_pct_or_num(cc[2], 1, y) || !parse_pct_or_num(cc[3], 1, k)) return false;
    if (c > 1) c /= 100;
    if (m > 1) m /= 100;
    if (y > 1) y /= 100;
    if (k > 1) k /= 100;
    r = 255 * (1 - std::clamp(c + k, 0.0, 1.0)); g = 255 * (1 - std::clamp(m + k, 0.0, 1.0)); b = 255 * (1 - std::clamp(y + k, 0.0, 1.0));
    a = 1; if (!al.empty() && !parse_alpha(al, a)) return false; return true;
  }
  if (name == "light-dark") {
    const auto parts = split_top_level(inner, ',');
    if (parts.size() < 2) return false;
    return parse_color_rgb(parts[0], r, g, b, a);
  }
  if (name == "color-mix") {
    const auto parts = split_top_level(inner, ',');
    if (parts.size() < 2) return false;
    const auto head = split_top_level_ws(parts[0]);
    const bool has_method = !head.empty() && ieq(head[0], "in");
    if (has_method && parts.size() != 3) return false;
    if (!has_method && parts.size() != 2) return false;
    MixSpace space = MixSpace::Oklab;
    HueMethod hue_method = HueMethod::Shorter;
    bool has_hue = false;
    if (has_method) {
      if (head.size() < 2 || !parse_mix_space(lower_str(head[1]), space)) return false;
      if (head.size() > 2) {
        if (head.size() != 4 || !ieq(head[3], "hue")) return false;
        const std::string hm = lower_str(head[2]);
        if (hm == "shorter") hue_method = HueMethod::Shorter;
        else if (hm == "longer") hue_method = HueMethod::Longer;
        else if (hm == "increasing") hue_method = HueMethod::Increasing;
        else if (hm == "decreasing") hue_method = HueMethod::Decreasing;
        else return false;
        has_hue = true;
      }
    }
    if (has_hue && !mix_space_polar(space)) return false;
    auto parse_part = [](std::string_view p, double& cr, double& cg, double& cb, double& ca, double& weight, bool& has_w) {
      p = trim_sv(p);
      const auto toks = split_top_level_ws(p);
      has_w = false;
      weight = 0;
      if (toks.empty()) return false;
      if (toks.size() >= 2) {
        double w = 0;
        const std::string_view last = trim_sv(toks.back());
        if (last.size() > 1 && last.back() == '%' && parse_number(last.substr(0, last.size() - 1), w)) {
          has_w = true;
          weight = std::clamp(w / 100.0, 0.0, 1.0);
          p = trim_sv(p.substr(0, p.size() - last.size()));
        }
      }
      return parse_color_rgb(p, cr, cg, cb, ca);
    };
    double r1 = 0, g1 = 0, b1 = 0, a1 = 1, w1 = 0;
    double r2 = 0, g2 = 0, b2 = 0, a2 = 1, w2 = 0;
    bool h1 = false, h2 = false;
    const std::string_view color1 = has_method ? parts[1] : parts[0];
    const std::string_view color2 = has_method ? parts[2] : parts[1];
    if (!parse_part(color1, r1, g1, b1, a1, w1, h1)) return false;
    if (!parse_part(color2, r2, g2, b2, a2, w2, h2)) return false;
    if (!h1 && !h2) { w1 = 0.5; w2 = 0.5; }
    else if (!h1) w1 = 1.0 - w2;
    else if (!h2) w2 = 1.0 - w1;
    const double sum = w1 + w2;
    if (sum <= 0) return false;
    const double alpha_mult = sum < 1.0 ? sum : 1.0;
    w1 /= sum;
    w2 /= sum;
    double c1[3] = {0, 0, 0}, c2[3] = {0, 0, 0};
    bool p1 = false, p2 = false;
    rgb_to_mix_space(space, r1, g1, b1, c1, p1);
    rgb_to_mix_space(space, r2, g2, b2, c2, p2);
    double out[3] = {0, 0, 0};
    const double out_alpha = a1 * w1 + a2 * w2;
    const bool polar = mix_space_polar(space);
    const int hue_idx = (space == MixSpace::Hsl || space == MixSpace::Hwb) ? 0 : 2;
    for (int j = 0; j < 3; ++j) {
      if (polar && j == hue_idx) {
        double ww1 = w1, ww2 = w2;
        if (a1 <= 0.0 && a2 > 0.0) { ww1 = 0.0; ww2 = 1.0; }
        else if (a2 <= 0.0 && a1 > 0.0) { ww1 = 1.0; ww2 = 0.0; }
        out[j] = mix_hue(c1[hue_idx], c2[hue_idx], ww1, ww2, hue_method, p1 || a1 <= 0.0, p2 || a2 <= 0.0);
      } else {
        const double prem = c1[j] * (a1 * w1) + c2[j] * (a2 * w2);
        out[j] = out_alpha > 0.0 ? prem / out_alpha : 0.0;
      }
    }
    mix_space_to_rgb(space, out, r, g, b);
    a = std::clamp(out_alpha * alpha_mult, 0.0, 1.0);
    return true;
  }
  if (name == "linear-gradient" || name == "radial-gradient" || name == "conic-gradient" ||
      name == "repeating-linear-gradient" || name == "repeating-radial-gradient" ||
      name == "repeating-conic-gradient") {
    return gradient_avg_color(inner, r, g, b, a);
  }
  if (inner.size() > 5 && ieq(inner.substr(0, 5), "from ")) {
    std::string_view origin_sv, tail;
    if (!split_first_top_token(inner.substr(5), origin_sv, tail)) return false;
    double or_ = 0, og = 0, ob = 0, oa = 1;
    if (!parse_color_rgb(origin_sv, or_, og, ob, oa)) return false;
    // Relative color() keeps the destination color space token before channels.
    if (name == "color") {
      std::string_view space_sv, chan_sv;
      if (!split_first_top_token(tail, space_sv, chan_sv)) return false;
      MixSpace sp;
      if (!parse_mix_space(lower_str(space_sv), sp) || !is_color_fn_space(sp)) return false;
      std::vector<std::string_view> ch;
      std::string_view av;
      if (!split_color_args(chan_sv, ch, av) || ch.size() != 3) return false;
      double coords[3] = {0, 0, 0};
      srgb_to_color_space_unit(sp, or_, og, ob, coords);
      std::map<std::string, double> vars;
      vars["alpha"] = oa;
      if (sp == MixSpace::XyzD65 || sp == MixSpace::XyzD50) {
        vars["x"] = coords[0]; vars["y"] = coords[1]; vars["z"] = coords[2];
      } else {
        vars["r"] = coords[0]; vars["g"] = coords[1]; vars["b"] = coords[2];
      }
      double vals[3] = {0, 0, 0};
      for (size_t j = 0; j < 3; ++j) {
        if (!eval_rel_value(ch[j], vars, 1.0, vals[j])) return false;
      }
      if (!color_space_unit_to_srgb(sp, vals, r, g, b)) return false;
      clamp_rgb(r, g, b);
      if (av.empty()) a = oa;
      else {
        if (!eval_rel_value(av, vars, 1.0, a)) return false;
        a = std::clamp(a, 0.0, 1.0);
      }
      return true;
    }
    // Relative lab()/lch()/oklab()/oklch() channel keywords.
    if (name == "lab" || name == "lch" || name == "oklab" || name == "oklch") {
      const bool lchlike = name == "lch" || name == "oklch";
      const bool oklab_space = name == "oklab" || name == "oklch";
      std::vector<std::string_view> ch;
      std::string_view av;
      if (!split_color_args(tail, ch, av) || ch.size() != 3) return false;
      std::map<std::string, double> vars;
      vars["alpha"] = oa;
      double L = 0.0, A = 0.0, B = 0.0;
      if (oklab_space) {
        const MixColor c = rgb_to_oklab(or_, og, ob);
        L = c.x; A = c.y; B = c.z;
      } else {
        const MixColor c = rgb_to_lab(or_, og, ob);
        L = c.x; A = c.y; B = c.z;
      }
      vars["l"] = L;
      if (lchlike) {
        vars["c"] = std::hypot(A, B);
        vars["h"] = norm_hue(std::atan2(B, A) * 180.0 / 3.14159265358979323846);
      } else {
        vars["a"] = A; vars["b"] = B;
      }
      double vals[3] = {0, 0, 0};
      const double pct0 = oklab_space ? 1.0 : 100.0;
      const double pct1 = oklab_space ? 0.4 : (lchlike ? 150.0 : 125.0);
      const double pct2 = oklab_space ? 0.4 : 125.0;
      if (!eval_rel_value(ch[0], vars, pct0, vals[0])) return false;
      if (lchlike) {
        if (!eval_rel_value(ch[1], vars, pct1, vals[1])) return false;
        if (!eval_rel_value(ch[2], vars, 360.0, vals[2], true)) return false;
        const double rad = vals[2] * 3.14159265358979323846 / 180.0;
        const double aa = vals[1] * std::cos(rad);
        const double bb = vals[1] * std::sin(rad);
        if (oklab_space) oklab_to_rgb(MixColor{vals[0], aa, bb}, r, g, b);
        else lab_to_rgb(MixColor{vals[0], aa, bb}, r, g, b);
      } else {
        if (!eval_rel_value(ch[1], vars, pct1, vals[1])) return false;
        if (!eval_rel_value(ch[2], vars, pct2, vals[2])) return false;
        if (oklab_space) oklab_to_rgb(MixColor{vals[0], vals[1], vals[2]}, r, g, b);
        else lab_to_rgb(MixColor{vals[0], vals[1], vals[2]}, r, g, b);
      }
      clamp_rgb(r, g, b);
      if (av.empty()) a = oa;
      else {
        if (!eval_rel_value(av, vars, 1.0, a)) return false;
        a = std::clamp(a, 0.0, 1.0);
      }
      return true;
    }
    std::vector<std::string_view> ch; std::string_view av;
    if (!split_color_args(tail, ch, av) || ch.size() != 3) return false;
    std::map<std::string, double> vars;
    vars["alpha"] = oa;
    vars["a"] = oa;
    double vals[3] = {0, 0, 0};
    if (name == "rgb" || name == "rgba") {
      vars["r"] = or_;
      vars["g"] = og;
      vars["b"] = ob;
      for (size_t j = 0; j < 3; ++j) {
        if (!eval_rel_value(ch[j], vars, 255.0, vals[j])) return false;
      }
      r = vals[0]; g = vals[1]; b = vals[2];
      clamp_rgb(r, g, b);
    } else if (name == "hsl" || name == "hsla" || name == "hwb") {
      double oh = 0, os = 0, ol = 0, ow = 0, obl = 0;
      rgb_to_hsl(or_, og, ob, oh, os, ol);
      rgb_to_hwb(or_, og, ob, oh, ow, obl);
      if (name == "hwb") {
        vars["h"] = oh; vars["w"] = ow * 100.0; vars["b"] = obl * 100.0;
        if (!eval_rel_value(ch[0], vars, 360.0, vals[0], true) ||
            !eval_rel_value(ch[1], vars, 100.0, vals[1]) ||
            !eval_rel_value(ch[2], vars, 100.0, vals[2])) return false;
        hwb_to_rgb(vals[0], vals[1] / 100.0, vals[2] / 100.0, r, g, b);
      } else {
        vars["h"] = oh; vars["s"] = os * 100.0; vars["l"] = ol * 100.0;
        if (!eval_rel_value(ch[0], vars, 360.0, vals[0], true) ||
            !eval_rel_value(ch[1], vars, 100.0, vals[1]) ||
            !eval_rel_value(ch[2], vars, 100.0, vals[2])) return false;
        hsl_to_rgb(vals[0], vals[1] / 100.0, vals[2] / 100.0, r, g, b);
      }
      clamp_rgb(r, g, b);
    } else {
      return false;
    }
    if (av.empty()) a = oa;
    else {
      if (!eval_rel_value(av, vars, 1.0, a)) return false;
      a = std::clamp(a, 0.0, 1.0);
    }
    return true;
  }
  if (name == "color") {
    // color() uses space-separated unit channels with an optional / alpha; the
    // fourth token is the third channel, not a legacy alpha value.
    std::string_view body = trim_sv(inner);
    std::string_view alpha_sv;
    int paren = 0;
    char quote = 0;
    for (size_t j = 0; j < body.size(); ++j) {
      const char d = body[j];
      if (quote != 0) {
        if (d == '\\') ++j;
        else if (d == quote) quote = 0;
        continue;
      }
      if (d == '"' || d == '\'') quote = d;
      else if (d == '(') ++paren;
      else if (d == ')' && paren > 0) --paren;
      else if (d == '/' && paren == 0) {
        alpha_sv = trim_sv(body.substr(j + 1));
        body = trim_sv(body.substr(0, j));
        break;
      }
    }
    if (!parse_alpha(alpha_sv, a)) return false;
    const auto toks = split_top_level_ws(body);
    if (toks.size() != 4) return false;
    MixSpace sp;
    if (!parse_mix_space(lower_str(toks[0]), sp) || !is_color_fn_space(sp)) return false;
    double vals[3] = {0, 0, 0};
    for (size_t j = 0; j < 3; ++j) {
      if (ieq(trim_sv(toks[j + 1]), "none")) vals[j] = 0.0;
      else if (!parse_pct_or_num(toks[j + 1], 1.0, vals[j])) return false;
    }
    if (!color_space_unit_to_srgb(sp, vals, r, g, b)) return false;
    clamp_rgb(r, g, b);
    return true;
  }
  std::vector<std::string_view> comps;
  std::string_view alpha_sv;
  if (!split_color_args(inner, comps, alpha_sv)) return false;
  if (!parse_alpha(alpha_sv, a)) return false;
  if (name == "rgb" || name == "rgba") {
    if (comps.size() != 3) return false;
    double cr = 0, cg = 0, cb = 0;
    if (!parse_pct_or_num(comps[0], 255.0, cr) || !parse_pct_or_num(comps[1], 255.0, cg) ||
        !parse_pct_or_num(comps[2], 255.0, cb)) return false;
    r = cr; g = cg; b = cb;
    clamp_rgb(r, g, b);
    return true;
  }
  if (name == "hsl" || name == "hsla") {
    if (comps.size() != 3) return false;
    double h = 0, s = 0, l = 0;
    if (!parse_angle_deg(comps[0], h)) return false;
    if (!parse_pct_or_num(comps[1], 1.0, s) || !parse_pct_or_num(comps[2], 1.0, l)) return false;
    if (s > 1.0) s = s / 100.0;
    if (l > 1.0) l = l / 100.0;
    hsl_to_rgb(h, s, l, r, g, b);
    return true;
  }
  if (name == "hwb") {
    if (comps.size() != 3) return false;
    double h = 0, w = 0, bl = 0;
    if (!parse_angle_deg(comps[0], h)) return false;
    if (!parse_pct_or_num(comps[1], 1.0, w) || !parse_pct_or_num(comps[2], 1.0, bl)) return false;
    if (w > 1.0) w /= 100.0;
    if (bl > 1.0) bl /= 100.0;
    if (w + bl >= 1.0) {
      const double gray = w / (w + bl) * 255.0;
      r = g = b = gray;
      return true;
    }
    hsl_to_rgb(h, 1.0, 0.5, r, g, b);
    r = r * (1.0 - w - bl) + w * 255.0;
    g = g * (1.0 - w - bl) + w * 255.0;
    b = b * (1.0 - w - bl) + w * 255.0;
    return true;
  }
  if (name == "lab" || name == "lch" || name == "oklab" || name == "oklch") {
    if (comps.size() != 3) return false;
    const bool lchlike = name == "lch" || name == "oklch";
    const bool oklab_space = name == "oklab" || name == "oklch";
    double c1 = 0, c2 = 0, c3 = 0;
    if (!parse_pct_or_num(comps[0], oklab_space ? 1.0 : 100.0, c1)) return false;
    if (lchlike) {
      if (!parse_pct_or_num(comps[1], oklab_space ? 0.4 : 150.0, c2)) return false;
      if (!parse_angle_deg(comps[2], c3)) return false;
    } else {
      if (!parse_pct_or_num(comps[1], oklab_space ? 0.4 : 125.0, c2)) return false;
      if (!parse_pct_or_num(comps[2], oklab_space ? 0.4 : 125.0, c3)) return false;
    }
    if (oklab_space) {
      double L = c1, aa = 0, bb = 0;
      if (c1 > 1.0) L /= 100.0;
      if (lchlike) {
        const double rad = c3 * 3.14159265358979323846 / 180.0;
        aa = c2 * std::cos(rad);
        bb = c2 * std::sin(rad);
      } else {
        aa = c2;
        bb = c3;
      }
      const double l_ = L + 0.3963377774 * aa + 0.2158037573 * bb;
      const double m_ = L - 0.1055613458 * aa - 0.0638541728 * bb;
      const double s_ = L - 0.0894841775 * aa - 1.2914855480 * bb;
      const double l3 = l_ * l_ * l_;
      const double m3 = m_ * m_ * m_;
      const double s3 = s_ * s_ * s_;
      const double lr = 4.0767416621 * l3 - 3.3077115913 * m3 + 0.2309699292 * s3;
      const double lg = -1.2684380046 * l3 + 2.6097574011 * m3 - 0.3413193965 * s3;
      const double lb = -0.0041960863 * l3 - 0.7034186147 * m3 + 1.7076147010 * s3;
      r = srgb_encode(lr);
      g = srgb_encode(lg);
      b = srgb_encode(lb);
      return true;
    }
    double L = c1, aa = 0, bb = 0;
    if (c1 > 100.0) L = 100.0;
    if (lchlike) {
      const double rad = c3 * 3.14159265358979323846 / 180.0;
      aa = c2 * std::cos(rad);
      bb = c2 * std::sin(rad);
    } else {
      aa = c2;
      bb = c3;
    }
    const double fy = (L + 16.0) / 116.0;
    const double fx = fy + aa / 500.0;
    const double fz = fy - bb / 200.0;
    auto finv = [](double t) {
      const double t3 = t * t * t;
      return t3 > 0.008856 ? t3 : (t - 16.0 / 116.0) / 7.787;
    };
    const double X = 0.96422 * finv(fx);
    const double Y = 1.0 * finv(fy);
    const double Z = 0.82521 * finv(fz);
    const double X2 = 0.9555766 * X - 0.0230393 * Y + 0.0631636 * Z;
    const double Y2 = -0.0282895 * X + 1.0099416 * Y + 0.0210077 * Z;
    const double Z2 = 0.0122982 * X - 0.0204830 * Y + 1.3299098 * Z;
    const double lr = 3.2404542 * X2 - 1.5371385 * Y2 - 0.4985314 * Z2;
    const double lg = -0.9692660 * X2 + 1.8760108 * Y2 + 0.0415560 * Z2;
    const double lb = 0.0556434 * X2 - 0.2040259 * Y2 + 1.0572252 * Z2;
    r = srgb_encode(lr);
    g = srgb_encode(lg);
    b = srgb_encode(lb);
    return true;
  }
  return false;
}

std::optional<term::Color> resolve_color(std::string_view value, const PropEnv& env, term::Color current_color) {
  std::string_view v = trim_sv(value);
  if (v.empty()) return std::nullopt;
  if (ieq(v, "currentcolor")) return current_color;
  // light-dark() picks its branch from the colour scheme.
  if (v.size() > 11 && ieq(v.substr(0, 11), "light-dark(") && v.back() == ')') {
    const auto parts = split_top_level(v.substr(11, v.size() - 12), ',');
    if (parts.size() == 2) return resolve_color(env.prefers_dark ? parts[1] : parts[0], env, current_color);
  }
  double r = 0, g = 0, b = 0, a = 1;
  if (!parse_color_rgb(v, r, g, b, a)) return std::nullopt;
  if (a <= 0.0 || r < 0.0) return term::Color{-1};
  if (!env.prefers_dark && (v.find('(') == std::string_view::npos)) {
    term::Color preferred;
    if (parse_css_color(v, preferred)) return preferred;
  }
  return term::Color{rgb_to_xterm(static_cast<int>(std::lround(r)), static_cast<int>(std::lround(g)),
                                  static_cast<int>(std::lround(b)))};
}

// ------------------------------------------------------------------ lengths

namespace {

struct CalcVal {
  double v = 0.0;
  bool num = true;
};

struct CalcParser {
  std::string_view s;
  size_t i = 0;
  double em_px = 16.0;
  double base_px = 0.0;
  int vw = 640;
  int vh = 384;
  double root_px = 16.0;
  double ch_px = 0.0;
  double ex_px = 0.0;
  double cap_px = 0.0;
  double ic_px = 0.0;
  double lh_px = 0.0;
  double rch_px = 0.0;
  double rex_px = 0.0;
  double rcap_px = 0.0;
  double ric_px = 0.0;
  double rlh_px = 0.0;
  int cqw = 640;
  int cqh = 384;
  bool ok = true;

  void skip_ws() {
    while (i < s.size() && is_ws(s[i])) ++i;
  }

  bool starts_ident() const {
    if (i >= s.size()) return false;
    const char c = s[i];
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-';
  }

  CalcVal parse_expr() {
    CalcVal left = parse_term();
    for (;;) {
      skip_ws();
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
        const bool add = s[i] == '+';
        ++i;
        CalcVal right = parse_term();
        if (!ok) return left;
        if (left.num != right.num) {
          // Allow a unitless zero on either side.
          if (left.num && left.v == 0.0) left.num = right.num;
          else if (right.num && right.v == 0.0) right.num = left.num;
          else { ok = false; return left; }
        }
        left.v = add ? left.v + right.v : left.v - right.v;
      } else {
        return left;
      }
    }
  }

  CalcVal parse_term() {
    CalcVal left = parse_factor();
    for (;;) {
      skip_ws();
      if (i < s.size() && (s[i] == '*' || s[i] == '/')) {
        const bool mul = s[i] == '*';
        ++i;
        CalcVal right = parse_factor();
        if (!ok) return left;
        if (mul) {
          if (left.num) {
            left.v *= right.v;
            left.num = right.num;
          } else if (right.num) {
            left.v *= right.v;
          } else {
            ok = false;
          }
        } else {
          if (right.v == 0.0) { ok = false; return left; }
          if (right.num) left.v /= right.v;
          else if (left.num) { left.v /= right.v; left.num = false; }
          else ok = false;
        }
      } else {
        return left;
      }
    }
  }

  CalcVal parse_factor() {
    skip_ws();
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) {
      const bool neg = s[i] == '-';
      ++i;
      CalcVal v = parse_factor();
      if (neg) v.v = -v.v;
      return v;
    }
    CalcVal v = parse_primary();
    return v;
  }

  bool parse_args(std::vector<CalcVal>& out) {
    for (;;) {
      out.push_back(parse_expr());
      if (!ok) return false;
      skip_ws();
      if (i < s.size() && s[i] == ',') {
        ++i;
        continue;
      }
      if (i < s.size() && s[i] == ')') {
        ++i;
        return true;
      }
      ok = false;
      return false;
    }
  }

  static bool unify(std::vector<CalcVal>& args) {
    bool any_len = false;
    bool any_num = false;
    for (const CalcVal& a : args) {
      if (a.num) any_num = true;
      else any_len = true;
    }
    if (any_len && any_num) {
      for (CalcVal& a : args) {
        if (a.num && a.v != 0.0) return false;
        a.num = false;
      }
    }
    return true;
  }

  CalcVal parse_primary() {
    skip_ws();
    if (i >= s.size()) {
      ok = false;
      return {};
    }
    const char c = s[i];
    if (c == '(') {
      ++i;
      CalcVal v = parse_expr();
      skip_ws();
      if (i >= s.size() || s[i] != ')') {
        ok = false;
        return {};
      }
      ++i;
      return v;
    }
    if (starts_ident()) {
      const size_t a = i;
      while (i < s.size() && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z') || s[i] == '-')) ++i;
      const std::string fn = lower_str(s.substr(a, i - a));
      skip_ws();
      if (i < s.size() && s[i] == '(') {
        ++i;
        auto extract_call_args = [&](std::string_view& inner) -> bool {
          size_t depth = 1;
          char q = 0;
          size_t j = i;
          while (j < s.size()) {
            const char d = s[j];
            if (q != 0) {
              if (d == '\\') { j += 2; continue; }
              if (d == q) q = 0;
              ++j;
              continue;
            }
            if (d == '"' || d == '\'') { q = d; ++j; continue; }
            if (d == '(') ++depth;
            else if (d == ')') {
              --depth;
              if (depth == 0) {
                inner = s.substr(i, j - i);
                i = j + 1;
                return true;
              }
            }
            ++j;
          }
          return false;
        };
        auto parse_sub_calc = [&](std::string_view piece, CalcVal& out) -> bool {
          CalcParser sub;
          sub.s = trim_sv(piece);
          sub.em_px = em_px;
          sub.base_px = base_px;
          sub.vw = vw;
          sub.vh = vh;
          sub.root_px = root_px;
          sub.ch_px = ch_px;
          sub.ex_px = ex_px;
          sub.cap_px = cap_px;
          sub.ic_px = ic_px;
          sub.lh_px = lh_px;
          sub.rch_px = rch_px;
          sub.rex_px = rex_px;
          sub.rcap_px = rcap_px;
          sub.ric_px = ric_px;
          sub.rlh_px = rlh_px;
          sub.cqw = cqw;
          sub.cqh = cqh;
          if (sub.s.empty()) return false;
          out = sub.parse_expr();
          sub.skip_ws();
          if (!sub.ok || sub.i != sub.s.size()) return false;
          return true;
        };
        if (fn == "random") {
          std::string_view inner;
          if (!extract_call_args(inner)) { ok = false; return {}; }
          const auto raw_parts = split_top_level(inner, ',');
          if (raw_parts.size() < 2 || raw_parts.size() > 4) { ok = false; return {}; }
          std::vector<std::string_view> parts;
          for (std::string_view p : raw_parts) parts.push_back(trim_sv(p));
          // Optional <random-key> prefix: dashed-ident or keyword tokens that do
          // not parse as a calc-sum.
          size_t start_arg = 0;
          CalcVal probe;
          if (parts.size() >= 3 && !parse_sub_calc(parts[0], probe)) start_arg = 1;
          if (parts.size() - start_arg < 2 || parts.size() - start_arg > 3) { ok = false; return {}; }
          CalcVal lo_val, hi_val;
          if (!parse_sub_calc(parts[start_arg], lo_val) || !parse_sub_calc(parts[start_arg + 1], hi_val)) {
            ok = false;
            return {};
          }
          if (lo_val.num != hi_val.num) { ok = false; return {}; }
          bool has_step = parts.size() - start_arg == 3;
          CalcVal step_val;
          if (has_step) {
            std::string_view st = parts[start_arg + 2];
            if (st.size() > 2 && ieq(st.substr(0, 2), "by") && is_ws(st[2])) st = trim_sv(st.substr(2));
            if (!parse_sub_calc(st, step_val)) { ok = false; return {}; }
            if (step_val.num != lo_val.num || step_val.v <= 0.0) { ok = false; return {}; }
          }
          // Deterministic random value derived from the function text (FNV-1a).
          uint64_t h = 1469598103934665603ULL;
          for (char ch : inner) {
            h ^= static_cast<unsigned char>(ch);
            h *= 1099511628211ULL;
          }
          const double u = static_cast<double>(h >> 11) * (1.0 / 9007199254740992.0);
          double v = lo_val.v;
          if (hi_val.v > lo_val.v) {
            v = lo_val.v + (hi_val.v - lo_val.v) * u;
            if (has_step) {
              const double span = (hi_val.v - lo_val.v) / step_val.v;
              const double max_steps = std::floor(span + 1e-12);
              double k = std::floor((v - lo_val.v) / step_val.v + 1e-12);
              if (k > max_steps) k = max_steps;
              if (k < 0.0) k = 0.0;
              v = lo_val.v + k * step_val.v;
              if (v > hi_val.v) v = hi_val.v;
            }
          }
          CalcVal out;
          out.num = lo_val.num;
          out.v = v;
          return out;
        }
        if (fn == "calc-size") {
          std::string_view inner;
          if (!extract_call_args(inner)) { ok = false; return {}; }
          const auto raw_parts = split_top_level(inner, ',');
          if (raw_parts.size() != 2) { ok = false; return {}; }
          const std::string basis = lower_str(trim_sv(raw_parts[0]));
          double basis_px = 0.0;
          if (basis == "auto" || basis == "fit-content" || basis == "stretch" || basis == "max-content") {
            basis_px = base_px;
          } else if (basis == "min-content") {
            basis_px = 0.0;
          } else {
            ok = false;
            return {};
          }
          const std::string_view expr = trim_sv(raw_parts[1]);
          if (expr.empty()) { ok = false; return {}; }
          char numbuf[64];
          std::snprintf(numbuf, sizeof numbuf, "%.10gpx", basis_px);
          std::string sub;
          sub.reserve(expr.size() + 16);
          for (size_t j = 0; j < expr.size();) {
            const char ec = expr[j];
            const bool ident_start = (ec >= 'a' && ec <= 'z') || (ec >= 'A' && ec <= 'Z') || ec == '_' || ec == '-';
            if (ident_start) {
              size_t k = j + 1;
              while (k < expr.size()) {
                const char d = expr[k];
                const bool id = (d >= 'a' && d <= 'z') || (d >= 'A' && d <= 'Z') ||
                                (d >= '0' && d <= '9') || d == '_' || d == '-';
                if (!id) break;
                ++k;
              }
              const std::string_view id = expr.substr(j, k - j);
              if (ieq(id, "size")) sub += numbuf;
              else sub.append(id);
              j = k;
            } else {
              sub.push_back(ec);
              ++j;
            }
          }
          CalcVal out;
          if (!parse_sub_calc(sub, out)) { ok = false; return {}; }
          // A calc-size() result behaves as a length in sizing contexts.
          if (out.num && out.v == 0.0) out.num = false;
          return out;
        }
        if (fn == "anchor" || fn == "anchor-size") {
          std::string_view inner;
          if (!extract_call_args(inner)) { ok = false; return {}; }
          if (trim_sv(inner).empty()) { ok = false; return {}; }
          const auto parts = split_top_level(inner, ',');
          CalcVal out;
          out.num = false;
          out.v = 0.0;
          if (parts.size() > 2) { ok = false; return {}; }
          if (parts.size() == 2) {
            std::string_view fb = trim_sv(parts[1]);
            if (fb.empty() || !parse_sub_calc(fb, out)) { ok = false; return {}; }
          }
          return out;
        }
        if (fn == "calc") {
          CalcVal v = parse_expr();
          skip_ws();
          if (i >= s.size() || s[i] != ')') { ok = false; return {}; }
          ++i;
          return v;
        }
        if (fn == "env") { // Unsupported environment variables have the specified zero value.
          size_t depth = 1;
          while (i < s.size() && depth != 0) { if (s[i] == '(') ++depth; else if (s[i] == ')') --depth; ++i; }
          CalcVal zero; zero.num = true; zero.v = 0.0; return zero;
        }
        if (fn == "progress") {
          bool no_clamp = false;
          skip_ws();
          if (i + 8 <= s.size() && ieq(s.substr(i, 8), "no-clamp") &&
              (i + 8 == s.size() || is_ws(s[i + 8]))) {
            i += 8;
            no_clamp = true;
          }
          std::vector<CalcVal> args;
          if (!parse_args(args) || args.size() != 3 || !unify(args)) { ok = false; return {}; }
          const double value = args[0].v;
          const double start = args[1].v;
          const double end = args[2].v;
          double ratio = 0.0;
          if (end == start) {
            if (value == start) ratio = 0.0;
            else ratio = value < start ? -std::numeric_limits<double>::infinity()
                                       : std::numeric_limits<double>::infinity();
          } else {
            ratio = (value - start) / (end - start);
          }
          if (!no_clamp) ratio = std::clamp(ratio, 0.0, 1.0);
          CalcVal out;
          out.num = true;
          out.v = ratio;
          return out;
        }
        std::vector<CalcVal> args;
        if (!parse_args(args)) { ok = false; return {}; }
        if (args.empty() || !unify(args)) { ok = false; return {}; }
        CalcVal out = args[0];
        if (fn == "min") {
          for (const CalcVal& v : args) out.v = std::min(out.v, v.v);
        } else if (fn == "max") {
          for (const CalcVal& v : args) out.v = std::max(out.v, v.v);
        } else if (fn == "clamp") {
          if (args.size() != 3) { ok = false; return {}; }
          out.v = std::max(args[0].v, std::min(args[1].v, args[2].v));
        } else if (fn == "abs") {
          if (args.size() != 1) { ok = false; return {}; }
          out.v = std::fabs(out.v);
        } else if (fn == "sign") {
          if (args.size() != 1) { ok = false; return {}; }
          out.num = true;
          out.v = (out.v > 0.0) - (out.v < 0.0);
        } else if (fn == "sqrt" || fn == "sin" || fn == "cos" || fn == "tan" || fn == "asin" || fn == "acos" || fn == "atan" || fn == "exp" || fn == "log") {
          if (args.size() != 1 || !args[0].num) { ok = false; return {}; }
          out.num = true;
          if (fn == "sqrt") { if (out.v < 0.0) { ok = false; return {}; } out.v = std::sqrt(out.v); }
          else if (fn == "sin") out.v = std::sin(out.v);
          else if (fn == "cos") out.v = std::cos(out.v);
          else if (fn == "tan") out.v = std::tan(out.v);
          else if (fn == "asin") out.v = std::asin(out.v);
          else if (fn == "acos") out.v = std::acos(out.v);
          else if (fn == "atan") out.v = std::atan(out.v);
          else if (fn == "exp") out.v = std::exp(out.v);
          else { if (out.v <= 0.0) { ok = false; return {}; } out.v = std::log(out.v); }
        } else if (fn == "pow" || fn == "atan2" || fn == "mod" || fn == "rem" || fn == "hypot") {
          if (args.size() < 2 || (fn != "hypot" && args.size() != 2)) { ok = false; return {}; }
          if (fn == "pow" || fn == "atan2") {
            if (!args[0].num || !args[1].num) { ok = false; return {}; }
            out.num = true;
            out.v = fn == "pow" ? std::pow(args[0].v, args[1].v) : std::atan2(args[0].v, args[1].v);
          } else {
            for (const auto& v : args) out.v = fn == "hypot" ? std::hypot(out.v, v.v) : (fn == "mod" ? std::fmod(out.v, v.v) : std::remainder(out.v, v.v));
          }
        } else if (fn == "round") {
          if (args.empty() || args.size() > 2) { ok = false; return {}; }
          const double step = args.size() == 2 ? args[1].v : 1.0;
          if (step == 0.0) { ok = false; return {}; }
          out.v = std::round(args[0].v / step) * step;
        } else {
          ok = false;
          return {};
        }
        return out;
      }
      ok = false;
      return {};
    }
    // Number with optional unit.
    const size_t start = i;
    bool digits = false;
    while (i < s.size() && is_digit(s[i])) { digits = true; ++i; }
    if (i < s.size() && s[i] == '.') {
      ++i;
      while (i < s.size() && is_digit(s[i])) { digits = true; ++i; }
    }
    if (!digits) { ok = false; return {}; }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      const size_t save = i;
      ++i;
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
      bool ed = false;
      while (i < s.size() && is_digit(s[i])) { ed = true; ++i; }
      if (!ed) i = save;
    }
    double num = 0.0;
    if (!parse_number(s.substr(start, i - start), num)) { ok = false; return {}; }
    std::string unit;
    if (i < s.size() && s[i] == '%') {
      unit = "%";
      ++i;
    } else {
      const size_t ua = i;
      while (i < s.size() && ((s[i] >= 'a' && s[i] <= 'z') || (s[i] >= 'A' && s[i] <= 'Z'))) ++i;
      unit = lower_str(s.substr(ua, i - ua));
    }
    CalcVal out;
    if (unit.empty()) {
      out.v = num;
      out.num = true;
      return out;
    }
    out.num = false;
    if (unit == "px") out.v = num;
    else if (unit == "em") out.v = num * em_px;
    else if (unit == "lh") out.v = num * (lh_px > 0.0 ? lh_px : em_px);
    else if (unit == "rlh") out.v = num * (rlh_px > 0.0 ? rlh_px : root_px);
    else if (unit == "rem") out.v = num * root_px;
    else if (unit == "rex") out.v = num * (rex_px > 0.0 ? rex_px : root_px * 0.5);
    else if (unit == "rch") out.v = num * (rch_px > 0.0 ? rch_px : root_px * 0.5);
    else if (unit == "ric") out.v = num * (ric_px > 0.0 ? ric_px : root_px);
    else if (unit == "rcap") out.v = num * (rcap_px > 0.0 ? rcap_px : root_px * 0.7);
    else if (unit == "ch") out.v = num * (ch_px > 0.0 ? ch_px : em_px * 0.5);
    else if (unit == "ex") out.v = num * (ex_px > 0.0 ? ex_px : em_px * 0.5);
    else if (unit == "ic") out.v = num * (ic_px > 0.0 ? ic_px : em_px);
    else if (unit == "cap") out.v = num * (cap_px > 0.0 ? cap_px : em_px * 0.7);
    else if (unit == "pt") out.v = num * (4.0 / 3.0);
    else if (unit == "pc") out.v = num * 16.0;
    else if (unit == "in") out.v = num * 96.0;
    else if (unit == "cm") out.v = num * 96.0 / 2.54;
    else if (unit == "mm") out.v = num * 96.0 / 25.4;
    else if (unit == "q") out.v = num * 96.0 / 101.6;
    else if (unit == "vw" || unit == "vi" || unit == "svw" || unit == "lvw" || unit == "dvw") out.v = num * vw / 100.0;
    else if (unit == "vh" || unit == "vb" || unit == "svh" || unit == "lvh" || unit == "dvh") out.v = num * vh / 100.0;
    else if (unit == "vmin" || unit == "svmin" || unit == "lvmin" || unit == "dvmin") out.v = num * std::min(vw, vh) / 100.0;
    else if (unit == "vmax" || unit == "svmax" || unit == "lvmax" || unit == "dvmax") out.v = num * std::max(vw, vh) / 100.0;
    else if (unit == "cqw" || unit == "cqi") out.v = num * cqw / 100.0;
    else if (unit == "cqh" || unit == "cqb") out.v = num * cqh / 100.0;
    else if (unit == "cqmin") out.v = num * std::min(cqw, cqh) / 100.0;
    else if (unit == "cqmax") out.v = num * std::max(cqw, cqh) / 100.0;
    else if (unit == "%") out.v = num * base_px / 100.0;
    else {
      ok = false;
      return {};
    }
    return out;
  }
};

}  // namespace

static bool eval_calc_number(std::string_view t, double& out) {
  CalcParser p;
  p.s = trim_sv(t);
  if (p.s.empty()) return false;
  CalcVal v = p.parse_expr();
  p.skip_ws();
  if (!p.ok || p.i != p.s.size() || !v.num) return false;
  out = v.v;
  return true;
}

std::optional<double> eval_length_px(std::string_view text, double em_px, double base_px, int vw_px, int vh_px,
                                     double root_px, int container_w_px, int container_h_px,
                                     const ComputedStyle* style) {
  const std::string_view t = trim_sv(text);
  if (t.empty()) return std::nullopt;
  CalcParser p;
  p.s = t;
  p.em_px = em_px;
  p.base_px = base_px;
  p.vw = vw_px;
  p.vh = vh_px;
  p.root_px = root_px;
  p.cqw = container_w_px;
  p.cqh = container_h_px;
  if (style != nullptr && style->font_size_px > 0) {
    p.ch_px = style->font_ch_px;
    p.ex_px = style->font_ex_px;
    p.cap_px = style->font_cap_px;
    p.ic_px = style->font_ic_px;
    p.lh_px = style->font_lh_px;
    const double zoom = root_px / static_cast<double>(style->font_size_px);
    p.rch_px = style->font_ch_px * zoom;
    p.rex_px = style->font_ex_px * zoom;
    p.rcap_px = style->font_cap_px * zoom;
    p.ric_px = style->font_ic_px * zoom;
    p.rlh_px = style->font_lh_px * zoom;
  }
  CalcVal v = p.parse_expr();
  p.skip_ws();
  if (!p.ok || p.i != t.size()) return std::nullopt;
  if (v.num && v.v != 0.0) return std::nullopt;
  return v.v;
}

std::optional<int> len_cells(std::string_view text, bool vertical, const PropEnv& env, const ComputedStyle& st,
                             bool allow_negative) {
  const double rows = env.percent_rows >= 0 ? static_cast<double>(env.percent_rows)
                                             : static_cast<double>(env.viewport_h_px) / 16.0;
  const double base_px = vertical ? rows * 16.0
                                  : static_cast<double>(env.percent_cols) * 8.0;
  const auto px = eval_length_px(text, static_cast<double>(st.font_size_px), base_px, env.viewport_w_px, env.viewport_h_px,
                                 static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px, &st);
  if (!px) return std::nullopt;
  const double cells = vertical ? *px / 16.0 : *px / 8.0;
  long v = std::lround(cells);
  if (!allow_negative && v < 0) v = 0;
  if (v < -5000) v = -5000;
  if (v > 100000) v = 100000;
  return static_cast<int>(v);
}

bool parse_css_number(std::string_view text, double& out) {
  const std::string_view t = trim_sv(text);
  if (t.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (t[i] == '+' || t[i] == '-') {
    neg = (t[i] == '-');
    ++i;
  }
  double v = 0.0;
  bool digits = false;
  while (i < t.size() && is_digit(t[i])) {
    v = v * 10.0 + static_cast<double>(t[i] - '0');
    digits = true;
    ++i;
  }
  if (i < t.size() && t[i] == '.') {
    ++i;
    double scale = 0.1;
    while (i < t.size() && is_digit(t[i])) {
      v += static_cast<double>(t[i] - '0') * scale;
      scale *= 0.1;
      digits = true;
      ++i;
    }
  }
  if (digits && i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
    ++i;
    bool eneg = false;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) {
      eneg = (t[i] == '-');
      ++i;
    }
    int exp = 0;
    bool edig = false;
    while (i < t.size() && is_digit(t[i])) {
      exp = std::min(300, exp * 10 + (t[i] - '0'));
      edig = true;
      ++i;
    }
    if (!edig) return false;
    v *= std::pow(10.0, eneg ? -exp : exp);
  }
  if (!digits || i != t.size() || !std::isfinite(v)) return false;
  out = neg ? -v : v;
  return true;
}

bool is_css_wide_or_reserved_name(std::string_view lo) {
  return lo == "none" || lo == "initial" || lo == "inherit" || lo == "unset" || lo == "revert" ||
         lo == "revert-layer" || lo == "default";
}

bool parse_css_time_s(std::string_view token, double& out_seconds) {
  const std::string_view t = trim_sv(token);
  if (t.empty()) return false;
  std::string_view num_part;
  double scale = 1.0;
  if (t.size() >= 2 && ieq(t.substr(t.size() - 2), "ms")) {
    num_part = t.substr(0, t.size() - 2);
    scale = 0.001;
  } else if (t.size() >= 1 && (t.back() == 's' || t.back() == 'S')) {
    num_part = t.substr(0, t.size() - 1);
    scale = 1.0;
  } else {
    return false;
  }
  double val = 0.0;
  if (!parse_css_number(num_part, val)) return false;
  out_seconds = val * scale;
  return std::isfinite(out_seconds);
}

bool parse_timing_function(std::string_view token, TimingFunction& out) {
  const std::string_view t = trim_sv(token);
  if (t.empty()) return false;
  const std::string lo = lower_str(t);
  out = TimingFunction{};
  if (lo == "ease") {
    out.kind = TimingFunction::Kind::Ease;
    out.x1 = 0.25; out.y1 = 0.1; out.x2 = 0.25; out.y2 = 1.0;
    return true;
  }
  if (lo == "linear") {
    out.kind = TimingFunction::Kind::Linear;
    out.x1 = 0.0; out.y1 = 0.0; out.x2 = 1.0; out.y2 = 1.0;
    return true;
  }
  if (lo == "ease-in") {
    out.kind = TimingFunction::Kind::EaseIn;
    out.x1 = 0.42; out.y1 = 0.0; out.x2 = 1.0; out.y2 = 1.0;
    return true;
  }
  if (lo == "ease-out") {
    out.kind = TimingFunction::Kind::EaseOut;
    out.x1 = 0.0; out.y1 = 0.0; out.x2 = 0.58; out.y2 = 1.0;
    return true;
  }
  if (lo == "ease-in-out") {
    out.kind = TimingFunction::Kind::EaseInOut;
    out.x1 = 0.42; out.y1 = 0.0; out.x2 = 0.58; out.y2 = 1.0;
    return true;
  }
  if (lo == "step-start") {
    out.kind = TimingFunction::Kind::StepStart;
    out.steps = 1;
    out.step_position = TimingFunction::StepPosition::Start;
    return true;
  }
  if (lo == "step-end") {
    out.kind = TimingFunction::Kind::StepEnd;
    out.steps = 1;
    out.step_position = TimingFunction::StepPosition::End;
    return true;
  }
  if (lo.rfind("steps(", 0) == 0 && lo.back() == ')') {
    const std::string_view arg = trim_sv(std::string_view(lo).substr(6, lo.size() - 7));
    const auto parts = split_top_level(arg, ',');
    if (parts.empty() || parts.size() > 2) return false;
    double n = 0.0;
    if (!parse_css_number(parts[0], n)) return false;
    const int ni = static_cast<int>(std::llround(n));
    if (std::fabs(n - static_cast<double>(ni)) > 1e-9 || ni < 1) return false;
    TimingFunction::StepPosition pos = TimingFunction::StepPosition::End;
    if (parts.size() == 2) {
      const std::string_view p = trim_sv(parts[1]);
      if (p == "jump-start") pos = TimingFunction::StepPosition::JumpStart;
      else if (p == "jump-end") pos = TimingFunction::StepPosition::JumpEnd;
      else if (p == "jump-none") pos = TimingFunction::StepPosition::JumpNone;
      else if (p == "jump-both") pos = TimingFunction::StepPosition::JumpBoth;
      else if (p == "start") pos = TimingFunction::StepPosition::Start;
      else if (p == "end") pos = TimingFunction::StepPosition::End;
      else return false;
    }
    if (pos == TimingFunction::StepPosition::JumpNone && ni < 2) return false;
    out.kind = TimingFunction::Kind::Steps;
    out.steps = ni;
    out.step_position = pos;
    return true;
  }
  if (lo.rfind("cubic-bezier(", 0) == 0 && lo.back() == ')') {
    const std::string_view arg = trim_sv(std::string_view(lo).substr(13, lo.size() - 14));
    const auto parts = split_top_level(arg, ',');
    if (parts.size() != 4) return false;
    double vals[4];
    for (int k = 0; k < 4; ++k) {
      if (!parse_css_number(parts[static_cast<size_t>(k)], vals[k])) return false;
    }
    if (vals[0] < 0.0 || vals[0] > 1.0 || vals[2] < 0.0 || vals[2] > 1.0) return false;
    out.kind = TimingFunction::Kind::CubicBezier;
    out.x1 = vals[0];
    out.y1 = vals[1];
    out.x2 = vals[2];
    out.y2 = vals[3];
    return true;
  }
  return false;
}

bool parse_animation_iteration_count(std::string_view token, double& out) {
  const std::string_view t = trim_sv(token);
  if (ieq(t, "infinite")) {
    out = -1.0;
    return true;
  }
  double val = 0.0;
  if (!parse_css_number(t, val) || val < 0.0) return false;
  out = val;
  return true;
}

bool parse_animation_direction(std::string_view token, AnimationDirection& out) {
  const std::string lo = lower_str(trim_sv(token));
  if (lo == "normal") { out = AnimationDirection::Normal; return true; }
  if (lo == "reverse") { out = AnimationDirection::Reverse; return true; }
  if (lo == "alternate") { out = AnimationDirection::Alternate; return true; }
  if (lo == "alternate-reverse") { out = AnimationDirection::AlternateReverse; return true; }
  return false;
}

bool parse_animation_fill_mode(std::string_view token, AnimationFillMode& out) {
  const std::string lo = lower_str(trim_sv(token));
  if (lo == "none") { out = AnimationFillMode::None; return true; }
  if (lo == "forwards") { out = AnimationFillMode::Forwards; return true; }
  if (lo == "backwards") { out = AnimationFillMode::Backwards; return true; }
  if (lo == "both") { out = AnimationFillMode::Both; return true; }
  return false;
}

bool parse_animation_play_state(std::string_view token, AnimationPlayState& out) {
  const std::string lo = lower_str(trim_sv(token));
  if (lo == "running") { out = AnimationPlayState::Running; return true; }
  if (lo == "paused") { out = AnimationPlayState::Paused; return true; }
  return false;
}

bool parse_transition_behavior(std::string_view token, TransitionBehavior& out) {
  const std::string lo = lower_str(trim_sv(token));
  if (lo == "normal") { out = TransitionBehavior::Normal; return true; }
  if (lo == "allow-discrete") { out = TransitionBehavior::AllowDiscrete; return true; }
  return false;
}

bool is_valid_keyframe_name(std::string_view raw, std::string& out_name) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  if (t.size() >= 2 && (t.front() == '"' || t.front() == '\'') && t.back() == t.front()) {
    out_name = std::string(t.substr(1, t.size() - 2));
    return !out_name.empty();
  }
  const std::string lo = lower_str(t);
  if (is_css_wide_or_reserved_name(lo)) return false;
  // Must be a single valid CSS identifier (no leading digit, no whitespace/punctuation).
  if (is_digit(t[0])) return false;
  if (t.size() >= 2 && t[0] == '-' && is_digit(t[1])) return false;
  for (char c : t) {
    if (!is_ident_char(c)) return false;
  }
  out_name = std::string(t);
  return true;
}

bool parse_animation_timeline_token(std::string_view token, std::string& out) {
  const std::string_view t = trim_sv(token);
  if (t.empty()) return false;
  const std::string lo = lower_str(t);
  if (lo == "auto" || lo == "none") {
    out = lo;
    return true;
  }
  if ((lo.rfind("scroll(", 0) == 0 || lo.rfind("view(", 0) == 0) && t.back() == ')') {
    out = std::string(t);
    return true;
  }
  if (t.size() >= 3 && t[0] == '-' && t[1] == '-') {
    for (char c : t) {
      if (!is_ident_char(c)) return false;
    }
    out = std::string(t);
    return true;
  }
  return false;
}

bool parse_animation_range_token(std::string_view token, std::string& out) {
  const std::string_view t = trim_sv(token);
  if (t.empty()) return false;
  const std::string lo = lower_str(t);
  if (lo == "normal") {
    out = "normal";
    return true;
  }
  auto is_range_name = [](std::string_view s) {
    return s == "cover" || s == "contain" || s == "entry" || s == "exit" ||
           s == "entry-crossing" || s == "exit-crossing";
  };
  const auto parts = split_top_level_ws(t);
  if (parts.empty() || parts.size() > 2) return false;
  if (parts.size() == 1) {
    const std::string p0 = lower_str(parts[0]);
    if (is_range_name(p0) || eval_length_px(parts[0], 16.0, 100.0, 640, 384).has_value()) {
      out = std::string(t);
      return true;
    }
    return false;
  }
  const std::string p0 = lower_str(parts[0]);
  if (is_range_name(p0) && eval_length_px(parts[1], 16.0, 100.0, 640, 384).has_value()) {
    out = std::string(t);
    return true;
  }
  return false;
}

namespace {

std::string decode_attr_fallback(std::string_view raw, bool& ok) {
  raw = trim_sv(raw);
  ok = true;
  if (raw.empty()) return std::string();
  if (raw.front() == '"' || raw.front() == '\'') {
    std::string out;
    if (!parse_css_symbol_token(raw, false, out)) {
      ok = false;
      return std::string();
    }
    return out;
  }
  return std::string(raw);
}

std::string_view split_first_top_comma(std::string_view s, std::string_view& rest, bool& has_comma) {
  has_comma = false;
  int depth = 0;
  char q = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (q != 0) {
      if (c == '\\') ++i;
      else if (c == q) q = 0;
      continue;
    }
    if (c == '"' || c == '\'') { q = c; continue; }
    if (c == '(') ++depth;
    else if (c == ')') { if (depth > 0) --depth; }
    else if (c == ',' && depth == 0) {
      has_comma = true;
      rest = s.substr(i + 1);
      return s.substr(0, i);
    }
  }
  return s;
}

bool scan_balanced(std::string_view s, size_t open_paren, size_t& close_paren) {
  int depth = 1;
  char q = 0;
  for (size_t j = open_paren + 1; j < s.size(); ++j) {
    const char d = s[j];
    if (q != 0) {
      if (d == '\\') { ++j; continue; }
      if (d == q) q = 0;
      continue;
    }
    if (d == '"' || d == '\'') { q = d; continue; }
    if (d == '(') ++depth;
    else if (d == ')') {
      --depth;
      if (depth == 0) {
        close_paren = j;
        return true;
      }
    }
  }
  return false;
}

}  // namespace

bool parse_attr_ref(std::string_view spec, ContentAttrRef& out) {
  out = ContentAttrRef{};
  size_t i = 0;
  const size_t n = spec.size();
  while (i < n && is_ws(spec[i])) ++i;
  if (!read_css_ident(spec, i, out.name) || out.name.empty()) return false;
  while (i < n && is_ws(spec[i])) ++i;
  if (i < n && spec[i] != ',') {
    const size_t save = i;
    std::string kw;
    if (!read_css_ident(spec, i, kw) || !ieq(kw, "type") || i >= n || spec[i] != '(') {
      i = save;
    } else {
      size_t close = 0;
      if (!scan_balanced(spec, i, close)) return false;
      const std::string_view inner = spec.substr(i + 1, close - i - 1);
      std::string_view rest;
      bool has_comma = false;
      const std::string_view syn = split_first_top_comma(inner, rest, has_comma);
      std::string norm;
      for (char ch : trim_sv(syn)) {
        if (!is_ws(ch)) norm.push_back(ascii_lower(ch));
      }
      if (norm.size() >= 2 && norm.front() == '<' && norm.back() == '>') norm = norm.substr(1, norm.size() - 2);
      if (norm == "string") out.kind = ContentAttrKind::String;
      else if (norm == "url") out.kind = ContentAttrKind::Url;
      else if (norm == "integer") out.kind = ContentAttrKind::Integer;
      else if (norm == "number") out.kind = ContentAttrKind::Number;
      else return false;
      if (has_comma) {
        bool ok = false;
        std::string fb = decode_attr_fallback(rest, ok);
        if (!ok) return false;
        out.has_fallback = true;
        out.fallback = std::move(fb);
      }
      i = close + 1;
      while (i < n && is_ws(spec[i])) ++i;
    }
  }
  if (i < n) {
    if (spec[i] != ',') return false;
    ++i;
    bool ok = false;
    std::string fb = decode_attr_fallback(spec.substr(i), ok);
    if (!ok) return false;
    out.has_fallback = true;
    out.fallback = std::move(fb);
  }
  return true;
}

bool parse_content_tokens(std::string_view text, std::vector<ContentToken>& out) {
  out.clear();
  size_t i = 0;
  const size_t n = text.size();
  while (true) {
    while (i < n && is_ws(text[i])) ++i;
    if (i >= n) break;
    const char c = text[i];
    if (c == '"' || c == '\'') {
      const char q = c;
      size_t j = i + 1;
      bool closed = false;
      while (j < n) {
        const char d = text[j++];
        if (d == '\\') {
          if (j < n) ++j;
          continue;
        }
        if (d == q) {
          closed = true;
          break;
        }
      }
      if (!closed) return false;
      std::string s;
      if (!parse_css_symbol_token(text.substr(i, j - i), false, s)) return false;
      ContentToken t;
      t.kind = ContentToken::Kind::Text;
      t.text = std::move(s);
      out.push_back(std::move(t));
      i = j;
      continue;
    }
    if (c == '/') return false;
    std::string ident;
    if (!read_css_ident(text, i, ident)) return false;
    const std::string lo = lower_str(ident);
    if (i < n && text[i] == '(') {
      size_t close = 0;
      if (!scan_balanced(text, i, close)) return false;
      const std::string_view inner = text.substr(i + 1, close - i - 1);
      i = close + 1;
      if (lo == "url") {
        const std::string_view raw = trim_sv(inner);
        if (raw.empty()) return false;
        std::string url;
        if (raw.front() == '"' || raw.front() == '\'') {
          if (!parse_css_symbol_token(raw, false, url)) return false;
        } else {
          for (char ch : raw) {
            if (is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' ||
                static_cast<unsigned char>(ch) < 0x20)
              return false;
          }
          url = std::string(raw);
        }
        if (url.empty()) return false;
        ContentToken t;
        t.kind = ContentToken::Kind::Url;
        t.text = std::move(url);
        out.push_back(std::move(t));
      } else if (lo == "attr") {
        ContentAttrRef ref;
        if (!parse_attr_ref(inner, ref)) return false;
        ContentToken t;
        t.kind = ContentToken::Kind::Attr;
        t.attr = std::move(ref);
        out.push_back(std::move(t));
      } else if (lo == "counter" || lo == "counters") {
        const std::string_view arg = trim_sv(inner);
        if (arg.empty()) return false;
        ContentToken t;
        t.kind = lo == "counter" ? ContentToken::Kind::Counter : ContentToken::Kind::Counters;
        t.arg = std::string(arg);
        out.push_back(std::move(t));
      } else {
        return false;
      }
      continue;
    }
    if (lo == "open-quote" || lo == "close-quote" || lo == "no-open-quote" || lo == "no-close-quote") {
      ContentToken t;
      t.kind = ContentToken::Kind::Quote;
      t.text = lo;
      out.push_back(std::move(t));
    } else {
      return false;
    }
  }
  return true;
}

bool parse_content_declaration(std::string_view text, ContentDecl& out) {
  out = ContentDecl{};
  text = trim_sv(text);
  if (text.empty()) return false;
  size_t slash = std::string_view::npos;
  int depth = 0;
  char q = 0;
  for (size_t i = 0; i < text.size(); ++i) {
    const char c = text[i];
    if (q != 0) {
      if (c == '\\') ++i;
      else if (c == q) q = 0;
      continue;
    }
    if (c == '"' || c == '\'') { q = c; continue; }
    if (c == '(') ++depth;
    else if (c == ')') { if (depth > 0) --depth; }
    else if (c == '/' && depth == 0) {
      if (slash != std::string_view::npos) return false;
      slash = i;
    }
  }
  std::string_view main = text;
  if (slash != std::string_view::npos) {
    main = trim_sv(text.substr(0, slash));
    const std::string_view alt_raw = trim_sv(text.substr(slash + 1));
    if (alt_raw.empty()) return false;
    std::string decoded;
    if (!parse_css_symbol_token(alt_raw, false, decoded)) return false;
    out.alt = std::move(decoded);
    out.has_alt = true;
  }
  out.main = std::string(main);
  if (main.empty()) return out.has_alt;
  if (!parse_content_tokens(main, out.tokens)) return false;
  return !out.tokens.empty();
}

namespace {

bool syntax_type_supported(std::string_view t) {
  static const char* const kTypes[] = {
      "<color>", "<number>", "<integer>", "<percentage>", "<length>", "<length-percentage>",
      "<angle>", "<time>", "<frequency>", "<resolution>", "<url>", "<string>", "<custom-ident>",
      "<image>", "<transform-function>", "<transform-list>", "<alpha-value>",
  };
  for (const char* k : kTypes) if (t == k) return true;
  return false;
}

bool syntax_ident_token(std::string_view t) {
  if (t.empty()) return false;
  const unsigned char f = static_cast<unsigned char>(t[0]);
  if ((f >= '0' && f <= '9') || t == "-") return false;
  for (char c : t) {
    const unsigned char u = static_cast<unsigned char>(c);
    if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '-' || c == '_' ||
          u >= 0x80)) return false;
  }
  return true;
}

struct SyntaxComponent {
  std::string type;
  char mult = 0;  // 0, '+', '#', '?'
};

bool parse_syntax_alternative(std::string_view alt, std::vector<SyntaxComponent>& out) {
  out.clear();
  for (const std::string_view raw : split_top_level_ws(alt)) {
    std::string_view tok = trim_sv(raw);
    if (tok.empty()) continue;
    char mult = 0;
    if (tok.size() > 1 && (tok.back() == '+' || tok.back() == '#' || tok.back() == '?')) {
      mult = tok.back();
      tok.remove_suffix(1);
    }
    if (tok.empty() || tok == "*") return false;
    if (tok.front() == '<') {
      if (tok.back() != '>' || !syntax_type_supported(tok)) return false;
    } else if (!syntax_ident_token(tok)) {
      return false;
    }
    out.push_back(SyntaxComponent{std::string(tok), mult});
  }
  return !out.empty();
}

bool syntax_angle_value(std::string_view t) {
  t = trim_sv(t);
  if (t.empty()) return false;
  if (t.find('(') != std::string_view::npos) {
    return t.find("deg") != std::string_view::npos || t.find("rad") != std::string_view::npos ||
           t.find("grad") != std::string_view::npos || t.find("turn") != std::string_view::npos;
  }
  for (const std::string_view unit : {"deg", "rad", "grad", "turn"}) {
    if (t.size() > unit.size() && ieq(t.substr(t.size() - unit.size()), unit)) {
      double n = 0.0;
      return parse_number(t.substr(0, t.size() - unit.size()), n);
    }
  }
  return false;
}

bool syntax_quoted_string(std::string_view t) {
  t = trim_sv(t);
  if (t.size() < 2 || (t.front() != '"' && t.front() != '\'') || t.back() != t.front()) return false;
  for (size_t i = 1; i + 1 < t.size(); ++i) {
    if (t[i] == '\\') { ++i; continue; }
    if (t[i] == t.front()) return false;
  }
  return true;
}

bool syntax_match_atom(std::string_view type, std::string_view raw) {
  const std::string_view value = trim_sv(raw);
  if (value.empty()) return false;
  if (type == "<color>") {
    if (ieq(value, "currentcolor")) return true;
    double r = 0, g = 0, b = 0, a = 1;
    return parse_color_rgb(value, r, g, b, a);
  }
  if (type == "<number>" || type == "<alpha-value>") {
    double d = 0;
    if (parse_number(value, d)) return true;
    if (value.find('(') != std::string_view::npos && eval_calc_number(value, d)) return true;
    if (type == "<alpha-value>" && value.find('%') != std::string_view::npos) return parse_pct_or_num(value, 1.0, d);
    return false;
  }
  if (type == "<integer>") {
    double d = 0;
    if (parse_number(value, d)) return std::floor(d) == d;
    if (value.find('(') != std::string_view::npos && eval_calc_number(value, d)) return std::floor(d) == d;
    return false;
  }
  if (type == "<percentage>") {
    if (value.find('%') == std::string_view::npos) return false;
    return eval_length_px(value, 16.0, 100.0, 640, 384, 16.0, 640, 384).has_value();
  }
  if (type == "<length>" || type == "<length-percentage>") {
    if (type == "<length>" && value.find('%') != std::string_view::npos) return false;
    return eval_length_px(value, 16.0, type == "<length>" ? 0.0 : 100.0, 640, 384, 16.0, 640, 384).has_value();
  }
  if (type == "<angle>") return syntax_angle_value(value);
  if (type == "<time>") {
    if (value.find('(') != std::string_view::npos) return value.find("ms") != std::string_view::npos || value.find('s') != std::string_view::npos;
    if (value.size() > 2 && ieq(value.substr(value.size() - 2), "ms")) {
      double n = 0;
      return parse_number(value.substr(0, value.size() - 2), n);
    }
    if (value.size() > 1 && (value.back() == 's' || value.back() == 'S')) {
      double n = 0;
      return parse_number(value.substr(0, value.size() - 1), n);
    }
    return false;
  }
  if (type == "<frequency>") {
    for (const std::string_view unit : {"hz", "khz"}) {
      if (value.size() > unit.size() && ieq(value.substr(value.size() - unit.size()), unit)) {
        double n = 0;
        return parse_number(value.substr(0, value.size() - unit.size()), n);
      }
    }
    return false;
  }
  if (type == "<resolution>") {
    for (const std::string_view unit : {"dpi", "dpcm", "dppx", "x"}) {
      if (value.size() > unit.size() && ieq(value.substr(value.size() - unit.size()), unit)) {
        double n = 0;
        return parse_number(value.substr(0, value.size() - unit.size()), n);
      }
    }
    return false;
  }
  if (type == "<url>") return value.size() > 5 && ieq(value.substr(0, 4), "url(") && value.back() == ')';
  if (type == "<string>") return syntax_quoted_string(value);
  if (type == "<custom-ident>") {
    if (!syntax_ident_token(value)) return false;
    return !ieq(value, "initial") && !ieq(value, "inherit") && !ieq(value, "unset") &&
           !ieq(value, "revert") && !ieq(value, "revert-layer") && !ieq(value, "default");
  }
  if (type == "<image>") {
    const std::string lo = lower_str(value);
    return (value.size() > 5 && lo.rfind("url(", 0) == 0 && value.back() == ')') ||
           lo.find("-gradient(") != std::string::npos || lo.rfind("image-set(", 0) == 0;
  }
  if (type == "<transform-function>") {
    const std::string lo = lower_str(value);
    if (lo.empty() || value.back() != ')') return false;
    static const char* const kFns[] = {"matrix", "translate", "scale", "rotate", "skew", "perspective"};
    for (const char* fn : kFns) if (lo.rfind(std::string(fn) + "(", 0) == 0) return true;
    if (lo.rfind("translate3d(", 0) == 0 || lo.rfind("scale3d(", 0) == 0 ||
        lo.rfind("rotate3d(", 0) == 0 || lo.rfind("matrix3d(", 0) == 0) return true;
    return false;
  }
  if (type == "<transform-list>") {
    return value.find('(') != std::string_view::npos && value.find(')') != std::string_view::npos;
  }
  // Literal keyword.
  return value.find_first_of(" \t\r\n\f") == std::string_view::npos && ieq(type, value);
}

bool syntax_match_alternative(const std::vector<SyntaxComponent>& comps, std::string_view value) {
  if (comps.size() == 1) {
    const SyntaxComponent& c = comps[0];
    if (c.mult == '#') {
      const auto parts = split_top_level(value, ',');
      if (parts.empty()) return false;
      for (const std::string_view p : parts) if (!syntax_match_atom(c.type, p)) return false;
      return true;
    }
    if (c.mult == '+') {
      const auto parts = split_top_level_ws(value);
      if (parts.empty()) return false;
      for (const std::string_view p : parts) if (!syntax_match_atom(c.type, p)) return false;
      return true;
    }
    if (c.mult == '?' && trim_sv(value).empty()) return true;
    return syntax_match_atom(c.type, value);
  }
  const auto tokens = split_top_level_ws(value);
  if (tokens.empty()) return false;
  std::function<bool(size_t, size_t)> rec = [&](size_t ci, size_t ti) -> bool {
    if (ci == comps.size()) return ti == tokens.size();
    const SyntaxComponent& c = comps[ci];
    if (c.mult == '?') {
      if (rec(ci + 1, ti)) return true;
      return ti < tokens.size() && syntax_match_atom(c.type, tokens[ti]) && rec(ci + 1, ti + 1);
    }
    if (c.mult == '+') {
      size_t t = ti;
      while (t < tokens.size() && syntax_match_atom(c.type, tokens[t])) {
        ++t;
        if (rec(ci + 1, t)) return true;
      }
      return t > ti && rec(ci + 1, t);
    }
    if (c.mult == '#') {
      // Consume one comma-split group represented by the remaining string.
      return ti < tokens.size() && syntax_match_atom(c.type, tokens[ti]) && rec(ci + 1, ti + 1);
    }
    return ti < tokens.size() && syntax_match_atom(c.type, tokens[ti]) && rec(ci + 1, ti + 1);
  };
  return rec(0, 0);
}

}  // namespace

bool property_syntax_valid(std::string_view syntax) {
  syntax = trim_sv(syntax);
  if (syntax.empty()) return false;
  if (syntax == "*") return true;
  const auto alternatives = split_top_level(syntax, '|');
  for (const std::string_view raw_alt : alternatives) {
    const std::string_view alt = trim_sv(raw_alt);
    if (alt.empty()) return false;
    std::vector<SyntaxComponent> comps;
    if (!parse_syntax_alternative(alt, comps)) return false;
  }
  return !alternatives.empty();
}

bool property_value_accepts_syntax(std::string_view syntax, std::string_view value) {
  syntax = trim_sv(syntax);
  if (syntax == "*") return true;
  if (!property_syntax_valid(syntax)) return false;
  for (const std::string_view raw_alt : split_top_level(syntax, '|')) {
    std::vector<SyntaxComponent> comps;
    if (!parse_syntax_alternative(trim_sv(raw_alt), comps)) continue;
    if (syntax_match_alternative(comps, value)) return true;
  }
  return false;
}

}  // namespace btui::html::detail
