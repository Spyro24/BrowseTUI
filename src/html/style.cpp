#include "html/style.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::html {

namespace {

bool is_ws(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

bool is_digit(char c) { return c >= '0' && c <= '9'; }

char lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string to_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(lower(c));
  return out;
}

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (lower(a[i]) != lower(b[i])) return false;
  }
  return true;
}

std::string_view trim(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && is_ws(s[a])) ++a;
  while (b > a && is_ws(s[b - 1])) --b;
  return s.substr(a, b - a);
}

// Removes CSS comments from a piece of CSS (unterminated comments run to the end).
std::string strip_comments(std::string_view css) {
  std::string out;
  out.reserve(css.size());
  size_t i = 0;
  while (i < css.size()) {
    if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
      const size_t end = css.find("*/", i + 2);
      if (end == std::string_view::npos) break;
      i = end + 2;
      continue;
    }
    out.push_back(css[i++]);
  }
  return out;
}

}  // namespace

// ------------------------------------------------------------------- colours

int rgb_to_xterm(int r, int g, int b) {
  static const std::array<std::array<int, 3>, 256> table = [] {
    std::array<std::array<int, 3>, 256> t{};
    const int base[16][3] = {
        {0, 0, 0},       {128, 0, 0},     {0, 128, 0},     {128, 128, 0},   {0, 0, 128},     {128, 0, 128},
        {0, 128, 128},   {192, 192, 192}, {128, 128, 128}, {255, 0, 0},     {0, 255, 0},     {255, 255, 0},
        {0, 0, 255},     {255, 0, 255},   {0, 255, 255},   {255, 255, 255},
    };
    for (int i = 0; i < 16; ++i) {
      t[static_cast<size_t>(i)] = {base[i][0], base[i][1], base[i][2]};
    }
    const int levels[6] = {0, 95, 135, 175, 215, 255};
    for (int ri = 0; ri < 6; ++ri) {
      for (int gi = 0; gi < 6; ++gi) {
        for (int bi = 0; bi < 6; ++bi) {
          const int idx = 16 + ri * 36 + gi * 6 + bi;
          t[static_cast<size_t>(idx)] = {levels[ri], levels[gi], levels[bi]};
        }
      }
    }
    for (int i = 0; i < 24; ++i) {
      const int v = 8 + i * 10;
      t[static_cast<size_t>(232 + i)] = {v, v, v};
    }
    return t;
  }();
  int best = 0;
  int best_d = 1 << 30;
  for (int i = 0; i < 256; ++i) {
    const auto& c = table[static_cast<size_t>(i)];
    const int dr = r - c[0];
    const int dg = g - c[1];
    const int db = b - c[2];
    const int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
    if (d < best_d) {
      best_d = d;
      best = i;
    }
  }
  return best;
}

bool parse_css_color(std::string_view text, term::Color& out) {
  const std::string_view t = trim(text);
  if (t.empty()) return false;
  if (t[0] == '#') {
    auto hex = [](char c) -> int {
      if (c >= '0' && c <= '9') return c - '0';
      if (c >= 'a' && c <= 'f') return c - 'a' + 10;
      if (c >= 'A' && c <= 'F') return c - 'A' + 10;
      return -1;
    };
    if (t.size() == 4) {
      const int r = hex(t[1]);
      const int g = hex(t[2]);
      const int b = hex(t[3]);
      if (r < 0 || g < 0 || b < 0) return false;
      out = term::Color{rgb_to_xterm(r * 17, g * 17, b * 17)};
      return true;
    }
    if (t.size() == 7) {
      int v[6];
      for (int i = 0; i < 6; ++i) {
        v[i] = hex(t[static_cast<size_t>(1 + i)]);
        if (v[i] < 0) return false;
      }
      out = term::Color{rgb_to_xterm(v[0] * 16 + v[1], v[2] * 16 + v[3], v[4] * 16 + v[5])};
      return true;
    }
    return false;
  }
  const std::string lo = to_lower(t);
  if (lo.rfind("rgb(", 0) == 0 || lo.rfind("rgba(", 0) == 0) {
    const size_t open = lo.find('(');
    const size_t close = lo.rfind(')');
    if (open == std::string::npos || close == std::string::npos || close <= open) return false;
    std::string_view inner = t.substr(open + 1, close - open - 1);
    int comp[3] = {0, 0, 0};
    int n = 0;
    size_t pos = 0;
    while (pos <= inner.size() && n < 4) {
      const size_t comma = inner.find(',', pos);
      const std::string_view part = trim(inner.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos));
      if (n < 3) {
        if (part.empty()) return false;
        double val = 0.0;
        const bool pct = part.back() == '%';
        const std::string_view num = pct ? part.substr(0, part.size() - 1) : part;
        bool ok = !num.empty();
        bool dot = false;
        for (char c : num) {
          if (c == '.' && !dot) {
            dot = true;
            continue;
          }
          if (!is_digit(c)) {
            ok = false;
            break;
          }
          val = val * 10.0 + static_cast<double>(c - '0');
        }
        if (!ok) return false;
        if (pct) val = val * 255.0 / 100.0;
        int iv = static_cast<int>(std::lround(val));
        if (iv < 0) iv = 0;
        if (iv > 255) iv = 255;
        comp[n] = iv;
      }
      ++n;
      if (comma == std::string_view::npos) break;
      pos = comma + 1;
    }
    if (n < 3) return false;
    out = term::Color{rgb_to_xterm(comp[0], comp[1], comp[2])};
    return true;
  }
  struct Named {
    const char* name;
    int rgb;
    int xterm;  // preferred palette entry when it is one of the 16 ANSI colours
  };
  static const Named kColors[] = {
      {"black", 0x000000, 0},     {"silver", 0xc0c0c0, 7},    {"gray", 0x808080, 8},      {"grey", 0x808080, 8},
      {"white", 0xffffff, 15},    {"maroon", 0x800000, 1},    {"red", 0xff0000, 9},       {"purple", 0x800080, 5},
      {"fuchsia", 0xff00ff, 13},  {"magenta", 0xff00ff, 13},  {"green", 0x008000, 2},     {"lime", 0x00ff00, 10},
      {"olive", 0x808000, 3},     {"yellow", 0xffff00, 11},   {"navy", 0x000080, 4},      {"blue", 0x0000ff, 12},
      {"teal", 0x008080, 6},      {"aqua", 0x00ffff, 14},     {"cyan", 0x00ffff, 14},     {"orange", 0xffa500, -1},
      {"darkorange", 0xff8c00, -1}, {"orangered", 0xff4500, -1}, {"tomato", 0xff6347, -1}, {"gold", 0xffd700, -1},
      {"pink", 0xffc0cb, -1},     {"hotpink", 0xff69b4, -1},  {"deeppink", 0xff1493, -1}, {"violet", 0xee82ee, -1},
      {"indigo", 0x4b0082, -1},   {"brown", 0xa52a2a, -1},    {"saddlebrown", 0x8b4513, -1}, {"chocolate", 0xd2691e, -1},
      {"goldenrod", 0xdaa520, -1}, {"tan", 0xd2b48c, -1},     {"beige", 0xf5f5dc, -1},    {"ivory", 0xfffff0, -1},
      {"coral", 0xff7f50, -1},    {"salmon", 0xfa8072, -1},   {"crimson", 0xdc143c, -1},  {"firebrick", 0xb22222, -1},
      {"darkred", 0x8b0000, -1},  {"darkgreen", 0x006400, -1}, {"forestgreen", 0x228b22, -1}, {"seagreen", 0x2e8b57, -1},
      {"lightgreen", 0x90ee90, -1}, {"limegreen", 0x32cd32, -1}, {"darkblue", 0x00008b, -1}, {"mediumblue", 0x0000cd, -1},
      {"royalblue", 0x4169e1, -1}, {"steelblue", 0x4682b4, -1}, {"dodgerblue", 0x1e90ff, -1}, {"deepskyblue", 0x00bfff, -1},
      {"skyblue", 0x87ceeb, -1},  {"lightblue", 0xadd8e6, -1}, {"darkcyan", 0x008b8b, -1}, {"turquoise", 0x40e0d0, -1},
      {"darkgray", 0xa9a9a9, 8},  {"darkgrey", 0xa9a9a9, 8},  {"lightgray", 0xd3d3d3, 7}, {"lightgrey", 0xd3d3d3, 7},
      {"dimgray", 0x696969, 8},   {"dimgrey", 0x696969, 8},   {"whitesmoke", 0xf5f5f5, 15}, {"snow", 0xfffafa, 15},
      {"rebeccapurple", 0x663399, -1}, {"darkviolet", 0x9400d3, -1}, {"darkmagenta", 0x8b008b, -1}, {"orchid", 0xda70d6, -1},
      {"plum", 0xdda0dd, -1},     {"khaki", 0xf0e68c, -1},    {"wheat", 0xf5deb3, -1},    {"peru", 0xcd853f, -1},
      {"sienna", 0xa0522d, -1},   {"darkkhaki", 0xbdb76b, -1}, {"lightyellow", 0xffffe0, -1}, {"lightcyan", 0xe0ffff, -1},
      {"lightpink", 0xffb6c1, -1}, {"lightcoral", 0xf08080, -1}, {"darkslategray", 0x2f4f4f, -1}, {"slategray", 0x708090, -1},
  };
  for (const Named& n : kColors) {
    if (lo == n.name) {
      if (n.xterm >= 0) {
        out = term::Color{n.xterm};
      } else {
        const int r = (n.rgb >> 16) & 0xFF;
        const int g = (n.rgb >> 8) & 0xFF;
        const int b = n.rgb & 0xFF;
        out = term::Color{rgb_to_xterm(r, g, b)};
      }
      return true;
    }
  }
  if (lo == "transparent") {
    out = term::Color{-1};
    return true;
  }
  return false;
}

// --------------------------------------------------------------- declarations

namespace {

// Parses a CSS length into cells (1 cell = 8 px, 1 line = 16 px). Returns false
// for values that are not lengths (auto, %, etc.).
bool length_cells(std::string_view v, int& out, bool vertical) {
  v = trim(v);
  if (v.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (v[i] == '-' || v[i] == '+') {
    neg = v[i] == '-';
    ++i;
  }
  double num = 0.0;
  bool digits = false;
  while (i < v.size() && (is_digit(v[i]) || v[i] == '.')) {
    if (v[i] != '.') num = num * 10.0 + static_cast<double>(v[i] - '0');
    digits = true;
    ++i;
  }
  if (!digits) return false;
  const std::string_view unit = trim(v.substr(i));
  double cells = 0.0;
  if (unit.empty()) {
    if (num != 0.0) return false;
  } else if (iequals(unit, "px")) {
    cells = vertical ? num / 16.0 : num / 8.0;
  } else if (iequals(unit, "em") || iequals(unit, "rem")) {
    cells = vertical ? num : num * 2.0;
  } else if (iequals(unit, "ch")) {
    cells = vertical ? num * 0.5 : num;
  } else if (iequals(unit, "pt")) {
    cells = vertical ? num * (4.0 / 3.0) / 16.0 : num * (4.0 / 3.0) / 8.0;
  } else {
    return false;
  }
  long iv = std::lround(cells);
  if (neg) iv = -iv;
  if (iv < 0) iv = 0;
  if (iv > 60) iv = 60;
  out = static_cast<int>(iv);
  return true;
}

std::vector<std::string_view> split_space(std::string_view s) {
  std::vector<std::string_view> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && is_ws(s[i])) ++i;
    const size_t a = i;
    while (i < s.size() && !is_ws(s[i])) ++i;
    if (i > a) out.push_back(s.substr(a, i - a));
  }
  return out;
}

void parse_display(std::string_view v, StylePatch& p) {
  const std::string lo = to_lower(trim(v));
  if (lo == "none") p.display = Display::None;
  else if (lo == "block" || lo == "flex" || lo == "grid" || lo == "flow-root" || lo == "list-item") {
    p.display = lo == "list-item" ? Display::ListItem : Display::Block;
  }
  else if (lo == "inline") p.display = Display::Inline;
  else if (lo == "inline-block" || lo == "inline-flex" || lo == "inline-grid") p.display = Display::InlineBlock;
  else if (lo == "table" || lo == "inline-table") p.display = Display::Table;
  else if (lo == "table-row-group" || lo == "table-header-group" || lo == "table-footer-group") p.display = Display::TableRowGroup;
  else if (lo == "table-row") p.display = Display::TableRow;
  else if (lo == "table-cell") p.display = Display::TableCell;
  else if (lo == "table-caption") p.display = Display::TableCaption;
}

void parse_white_space(std::string_view v, StylePatch& p) {
  const std::string lo = to_lower(trim(v));
  if (lo == "normal") p.white_space = 0;
  else if (lo == "pre") p.white_space = 1;
  else if (lo == "pre-wrap" || lo == "break-spaces") p.white_space = 2;
  else if (lo == "pre-line") p.white_space = 3;
  else if (lo == "nowrap") p.white_space = 4;
}

void parse_background(std::string_view v, StylePatch& p) {
  for (const std::string_view tok : split_space(v)) {
    term::Color c;
    if (parse_css_color(tok, c)) {
      p.bg = c;
      return;
    }
    if (v.find("url(") != std::string_view::npos) return;
  }
  if (to_lower(trim(v)) == "none") p.bg = term::Color{-1};
}

void parse_shorthand_indent(std::string_view v, bool padding, StylePatch& p) {
  const auto toks = split_space(v);
  if (toks.empty()) return;
  // top right bottom left; left index by count (1:0, 2:1, 3:2, 4:3).
  size_t left_idx = 0;
  if (toks.size() == 2 || toks.size() == 3) left_idx = 1;
  else if (toks.size() >= 4) left_idx = 3;
  int cells = 0;
  if (length_cells(toks[left_idx], cells, false)) {
    if (padding) p.padding_left = cells;
    else p.margin_left = cells;
  }
  // Vertical padding has no effect on the terminal layout; only margins
  // produce blank lines.
  if (padding) return;
  int top = 0;
  if (length_cells(toks[0], top, true)) {
    p.margin_before = top > 0 ? 1 : 0;
    if (toks.size() < 3) p.margin_after = p.margin_before;
  }
  if (toks.size() >= 3) {
    int bottom = 0;
    if (length_cells(toks[2], bottom, true)) p.margin_after = bottom > 0 ? 1 : 0;
  }
}

}  // namespace

void parse_declarations(std::string_view text, StylePatch& p) {
  size_t i = 0;
  while (i < text.size()) {
    size_t semi = i;
    int paren = 0;
    while (semi < text.size()) {
      const char c = text[semi];
      if (c == '(') ++paren;
      else if (c == ')' && paren > 0) --paren;
      else if (c == ';' && paren == 0) break;
      ++semi;
    }
    const std::string_view decl = trim(text.substr(i, semi - i));
    i = semi + 1;
    if (decl.empty()) continue;
    const size_t colon = decl.find(':');
    if (colon == std::string_view::npos) continue;
    const std::string name = to_lower(trim(decl.substr(0, colon)));
    std::string_view val = trim(decl.substr(colon + 1));
    // Drop a trailing !important marker (we do not need priority beyond order).
    const size_t bang = val.rfind('!');
    if (bang != std::string_view::npos && iequals(trim(val.substr(bang + 1)), "important")) {
      val = trim(val.substr(0, bang));
    }
    if (val.empty()) continue;

    if (name == "display") {
      parse_display(val, p);
    } else if (name == "visibility") {
      const std::string lo = to_lower(val);
      if (lo == "hidden" || lo == "collapse") p.visible = false;
      else if (lo == "visible") p.visible = true;
    } else if (name == "color") {
      term::Color c;
      if (parse_css_color(val, c)) p.fg = c;
    } else if (name == "background-color") {
      term::Color c;
      if (parse_css_color(val, c)) p.bg = c;
    } else if (name == "background") {
      parse_background(val, p);
    } else if (name == "font-weight") {
      const std::string lo = to_lower(val);
      if (lo == "bold" || lo == "bolder") p.bold = true;
      else if (lo == "normal" || lo == "lighter") p.bold = false;
      else {
        int num = 0;
        bool ok = !lo.empty();
        for (char c : lo) {
          if (!is_digit(c)) {
            ok = false;
            break;
          }
          num = num * 10 + (c - '0');
        }
        if (ok) p.bold = num >= 600;
      }
    } else if (name == "font-style") {
      const std::string lo = to_lower(val);
      if (lo == "italic" || lo == "oblique") p.italic = true;
      else if (lo == "normal") p.italic = false;
    } else if (name == "text-decoration" || name == "text-decoration-line") {
      const std::string lo = to_lower(val);
      if (lo.find("underline") != std::string::npos) p.underline = true;
      else if (lo == "none") p.underline = false;
    } else if (name == "text-align") {
      const std::string lo = to_lower(val);
      if (lo == "left" || lo == "start" || lo == "justify") p.align = TextAlign::Left;
      else if (lo == "center") p.align = TextAlign::Center;
      else if (lo == "right" || lo == "end") p.align = TextAlign::Right;
    } else if (name == "white-space") {
      parse_white_space(val, p);
    } else if (name == "margin-left") {
      int cells = 0;
      if (length_cells(val, cells, false)) p.margin_left = cells;
    } else if (name == "padding-left") {
      int cells = 0;
      if (length_cells(val, cells, false)) p.padding_left = cells;
    } else if (name == "text-indent") {
      int cells = 0;
      if (length_cells(val, cells, false)) p.text_indent = cells;
    } else if (name == "list-style" || name == "list-style-type") {
      const std::string lo = to_lower(val);
      if (lo == "none" || lo.rfind("none ", 0) == 0) p.list_none = true;
      else if (lo == "disc" || lo == "circle" || lo == "square" || lo == "decimal" || lo.rfind("decimal ", 0) == 0) {
        p.list_none = false;
      }
    } else if (name == "margin-top") {
      int lines = 0;
      if (length_cells(val, lines, true)) p.margin_before = lines > 0 ? 1 : 0;
    } else if (name == "margin-bottom") {
      int lines = 0;
      if (length_cells(val, lines, true)) p.margin_after = lines > 0 ? 1 : 0;
    } else if (name == "margin") {
      parse_shorthand_indent(val, false, p);
    } else if (name == "padding") {
      parse_shorthand_indent(val, true, p);
    }
  }
}

bool patch_empty(const StylePatch& p) {
  return !p.display && !p.visible && !p.bold && !p.italic && !p.underline && !p.fg && !p.bg && !p.align &&
         !p.white_space && !p.margin_left && !p.padding_left && !p.text_indent && !p.margin_before &&
         !p.margin_after && !p.list_none;
}

void StylePatch::apply_to(ComputedStyle& st) const {
  if (display) st.display = *display;
  if (visible) st.visible = *visible;
  if (bold) st.bold = *bold;
  if (italic) st.italic = *italic;
  if (underline) st.underline = *underline;
  if (fg) {
    st.fg = *fg;
    // An author colour replaces the default link colour.
    if (fg->v >= 0) st.link = false;
  }
  if (bg) st.bg = *bg;
  if (align) st.align = *align;
  if (white_space) {
    st.pre_space = *white_space == 1 || *white_space == 2;
    st.pre_line = *white_space == 3;
    st.nowrap = *white_space == 4;
  }
  if (margin_left) st.indent += *margin_left;
  if (padding_left) st.indent += *padding_left;
  if (text_indent) st.text_indent = *text_indent;
  if (margin_before) st.margin_before = *margin_before;
  if (margin_after) st.margin_after = *margin_after;
  if (list_none) st.list_none = *list_none;
}

// ------------------------------------------------------------- selector parse

namespace {

bool is_ident_char(char c) {
  const unsigned char u = static_cast<unsigned char>(c);
  return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '-' || c == '_' ||
         u >= 0x80;
}

// Parses one compound selector at s[i]; returns false if it is unsupported
// (pseudo-classes, pseudo-elements) or malformed. Advances i.
bool parse_compound(std::string_view s, size_t& i, StyleRule::Compound& out) {
  if (i >= s.size()) return false;
  bool any = false;
  if (s[i] == '*') {
    StyleRule::Simple simple;
    simple.kind = StyleRule::Simple::Kind::Universal;
    out.parts.push_back(simple);
    ++i;
    any = true;
  } else if (is_ident_char(s[i]) && s[i] != '-') {
    const size_t a = i;
    while (i < s.size() && is_ident_char(s[i])) ++i;
    StyleRule::Simple simple;
    simple.kind = StyleRule::Simple::Kind::Tag;
    simple.name = to_lower(s.substr(a, i - a));
    out.parts.push_back(simple);
    any = true;
  }
  while (i < s.size()) {
    const char c = s[i];
    if (c == '#') {
      ++i;
      const size_t a = i;
      while (i < s.size() && is_ident_char(s[i])) ++i;
      if (i == a) return false;
      StyleRule::Simple simple;
      simple.kind = StyleRule::Simple::Kind::Id;
      simple.name = std::string(s.substr(a, i - a));
      out.parts.push_back(simple);
      any = true;
    } else if (c == '.') {
      ++i;
      const size_t a = i;
      while (i < s.size() && is_ident_char(s[i])) ++i;
      if (i == a) return false;
      StyleRule::Simple simple;
      simple.kind = StyleRule::Simple::Kind::Class;
      simple.name = std::string(s.substr(a, i - a));
      out.parts.push_back(simple);
      any = true;
    } else if (c == '[') {
      ++i;
      while (i < s.size() && is_ws(s[i])) ++i;
      const size_t a = i;
      while (i < s.size() && (is_ident_char(s[i]) || s[i] == ':')) ++i;
      const std::string name = to_lower(s.substr(a, i - a));
      if (name.empty()) return false;
      while (i < s.size() && is_ws(s[i])) ++i;
      StyleRule::Simple simple;
      simple.kind = StyleRule::Simple::Kind::Attr;
      simple.name = name;
      if (i < s.size() && (s[i] == '=' || s[i] == '~')) {
        char op = s[i];
        ++i;
        if (op == '~') {
          if (i >= s.size() || s[i] != '=') return false;
          ++i;
        }
        while (i < s.size() && is_ws(s[i])) ++i;
        std::string val;
        if (i < s.size() && (s[i] == '"' || s[i] == '\'')) {
          const char q = s[i++];
          while (i < s.size() && s[i] != q) val.push_back(s[i++]);
          if (i >= s.size()) return false;
          ++i;
        } else {
          while (i < s.size() && !is_ws(s[i]) && s[i] != ']') val.push_back(s[i++]);
        }
        simple.value = val;
        simple.kind = op == '~' ? StyleRule::Simple::Kind::AttrWord : StyleRule::Simple::Kind::AttrEquals;
      }
      while (i < s.size() && is_ws(s[i])) ++i;
      if (i >= s.size() || s[i] != ']') return false;
      ++i;
      out.parts.push_back(simple);
      any = true;
    } else {
      break;
    }
  }
  return any;
}

// Parses a complex selector up to the end of s. Returns false for unsupported
// syntax (combinators + ~, pseudo-classes, namespaces, escape sequences).
bool parse_complex(std::string_view s, StyleRule::Complex& out) {
  size_t i = 0;
  while (i < s.size() && is_ws(s[i])) ++i;
  if (i >= s.size()) return false;
  for (;;) {
    StyleRule::Compound comp;
    if (!parse_compound(s, i, comp)) return false;
    out.compounds.push_back(std::move(comp));
    bool saw_ws = false;
    while (i < s.size() && is_ws(s[i])) {
      saw_ws = true;
      ++i;
    }
    if (i >= s.size()) break;
    if (s[i] == '>') {
      out.combinators.push_back('>');
      ++i;
      while (i < s.size() && is_ws(s[i])) ++i;
      if (i >= s.size()) return false;
    } else if (s[i] == '+' || s[i] == '~' || s[i] == ',' || s[i] == ':') {
      return false;
    } else if (saw_ws) {
      out.combinators.push_back(' ');
    } else {
      return false;
    }
  }
  return !out.compounds.empty();
}

uint32_t specificity_of(const StyleRule::Complex& sel) {
  uint32_t ids = 0;
  uint32_t classes = 0;
  uint32_t tags = 0;
  for (const auto& comp : sel.compounds) {
    for (const auto& part : comp.parts) {
      switch (part.kind) {
        case StyleRule::Simple::Kind::Id: ++ids; break;
        case StyleRule::Simple::Kind::Class:
        case StyleRule::Simple::Kind::Attr:
        case StyleRule::Simple::Kind::AttrEquals:
        case StyleRule::Simple::Kind::AttrWord: ++classes; break;
        case StyleRule::Simple::Kind::Tag: ++tags; break;
        case StyleRule::Simple::Kind::Universal: break;
      }
    }
  }
  return (ids << 20) | (classes << 10) | tags;
}

bool has_class(const Node& el, std::string_view name) {
  const std::string* cls = el.attr("class");
  if (cls == nullptr) return false;
  size_t i = 0;
  while (i < cls->size()) {
    while (i < cls->size() && is_ws((*cls)[i])) ++i;
    const size_t a = i;
    while (i < cls->size() && !is_ws((*cls)[i])) ++i;
    if (i > a && std::string_view(*cls).substr(a, i - a) == name) return true;
  }
  return false;
}

bool word_contains(std::string_view list, std::string_view word) {
  size_t i = 0;
  while (i < list.size()) {
    while (i < list.size() && is_ws(list[i])) ++i;
    const size_t a = i;
    while (i < list.size() && !is_ws(list[i])) ++i;
    if (i > a && list.substr(a, i - a) == word) return true;
  }
  return false;
}

bool matches_compound(const StyleRule::Compound& comp, const Node& el) {
  if (el.type != NodeType::Element || el.ns != Namespace::Html || el.name.empty()) return false;
  for (const auto& part : comp.parts) {
    switch (part.kind) {
      case StyleRule::Simple::Kind::Universal: break;
      case StyleRule::Simple::Kind::Tag:
        if (el.name != part.name) return false;
        break;
      case StyleRule::Simple::Kind::Id: {
        const std::string* id = el.attr("id");
        if (id == nullptr || *id != part.name) return false;
        break;
      }
      case StyleRule::Simple::Kind::Class:
        if (!has_class(el, part.name)) return false;
        break;
      case StyleRule::Simple::Kind::Attr:
        if (!el.has_attr(part.name)) return false;
        break;
      case StyleRule::Simple::Kind::AttrEquals: {
        const std::string* v = el.attr(part.name);
        if (v == nullptr || *v != part.value) return false;
        break;
      }
      case StyleRule::Simple::Kind::AttrWord: {
        const std::string* v = el.attr(part.name);
        if (v == nullptr || !word_contains(*v, part.value)) return false;
        break;
      }
    }
  }
  return true;
}

bool matches_complex(const StyleRule::Complex& sel, const Node& el) {
  const size_t n = sel.compounds.size();
  if (n == 0 || !matches_compound(sel.compounds[n - 1], el)) return false;
  // Match the compounds to the left, right to left.
  const Node* cur = &el;
  for (size_t idx = n - 1; idx > 0; --idx) {
    const char comb = sel.combinators[idx - 1];
    const Node* anc = cur->parent;
    bool found = false;
    while (anc != nullptr) {
      if (matches_compound(sel.compounds[idx - 1], *anc)) {
        found = true;
        break;
      }
      if (comb == '>') break;
      anc = anc->parent;
    }
    if (!found) return false;
    cur = anc;
  }
  return true;
}

}  // namespace

void StyleSheet::add_css(std::string_view raw) {
  const std::string css = strip_comments(raw);
  size_t i = 0;
  const size_t n = css.size();
  while (i < n) {
    while (i < n && is_ws(css[i])) ++i;
    if (i >= n) break;
    if (css[i] == '}') {
      ++i;
      continue;
    }
    if (css[i] == '@') {
      // At-rule: skip to ';' or the matching '}'.
      int depth = 0;
      bool in_str = false;
      char q = 0;
      while (i < n) {
        const char c = css[i++];
        if (in_str) {
          if (c == q) in_str = false;
          continue;
        }
        if (c == '"' || c == '\'') {
          in_str = true;
          q = c;
        } else if (c == '{') {
          ++depth;
        } else if (c == '}') {
          if (depth == 0) break;
          --depth;
          if (depth == 0) break;
        } else if (c == ';' && depth == 0) {
          break;
        }
      }
      continue;
    }
    // Selector prelude up to '{'.
    const size_t sel_start = i;
    int paren = 0;
    while (i < n) {
      const char c = css[i];
      if (c == '(') ++paren;
      else if (c == ')' && paren > 0) --paren;
      else if (c == '{' && paren == 0) break;
      else if (c == '}' && paren == 0) break;
      ++i;
    }
    if (i >= n) break;
    if (css[i] == '}') {
      ++i;
      continue;
    }
    const std::string_view prelude = trim(std::string_view(css).substr(sel_start, i - sel_start));
    // Declaration block up to the matching '}'.
    const size_t body_start = i + 1;
    int depth = 1;
    bool in_str = false;
    char q = 0;
    ++i;
    const size_t body_begin = i;
    while (i < n && depth > 0) {
      const char c = css[i++];
      if (in_str) {
        if (c == '\\' && i < n) ++i;
        else if (c == q) in_str = false;
        continue;
      }
      if (c == '"' || c == '\'') {
        in_str = true;
        q = c;
      } else if (c == '{') {
        ++depth;
      } else if (c == '}') {
        --depth;
        if (depth == 0) break;
      }
    }
    const std::string_view body = std::string_view(css).substr(body_begin, (i > 0 ? i - 1 : i) - body_begin);
    (void)body_start;

    StyleRule rule;
    parse_declarations(body, rule.patch);
    if (patch_empty(rule.patch)) continue;

    // Comma-separated selector list.
    size_t pos = 0;
    while (pos <= prelude.size()) {
      size_t comma = prelude.find(',', pos);
      if (comma == std::string_view::npos) comma = prelude.size();
      const std::string_view part = trim(prelude.substr(pos, comma - pos));
      pos = comma + 1;
      if (part.empty()) continue;
      StyleRule::Complex sel;
      if (!parse_complex(part, sel)) continue;
      rule.specificity.push_back(specificity_of(sel));
      rule.selectors.push_back(std::move(sel));
    }
    if (rule.selectors.empty()) continue;
    rule.order = next_order_++;
    rules_.push_back(std::move(rule));
  }
}

void StyleSheet::apply(const Node& element, ComputedStyle& st) const {
  if (rules_.empty()) return;
  struct Hit {
    uint32_t spec;
    uint32_t order;
    const StylePatch* patch;
  };
  std::vector<Hit> hits;
  for (const StyleRule& rule : rules_) {
    uint32_t best = 0;
    bool matched = false;
    for (size_t si = 0; si < rule.selectors.size(); ++si) {
      if (matches_complex(rule.selectors[si], element)) {
        matched = true;
        if (rule.specificity[si] > best) best = rule.specificity[si];
      }
    }
    if (matched) hits.push_back(Hit{best, rule.order, &rule.patch});
  }
  std::sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) {
    if (a.spec != b.spec) return a.spec < b.spec;
    return a.order < b.order;
  });
  for (const Hit& h : hits) h.patch->apply_to(st);
}

void collect_style_sheets(const Document& doc, StyleSheet& sheet) {
  if (doc.root == nullptr) return;
  // Iterative pre-order walk.
  std::vector<const Node*> stack;
  stack.push_back(doc.root.get());
  while (!stack.empty()) {
    const Node* n = stack.back();
    stack.pop_back();
    if (n->type == NodeType::Element && n->ns == Namespace::Html && n->name == "style") {
      if (const std::string* media = n->attr("media"); media != nullptr && !media->empty()) {
        const std::string lo = to_lower(*media);
        if (lo.find("screen") == std::string::npos && lo.find("all") == std::string::npos) continue;
      }
      std::string css;
      for (const auto& c : n->children) {
        if (c->type == NodeType::Text) css += c->text;
      }
      sheet.add_css(css);
      continue;
    }
    for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) stack.push_back(it->get());
  }
}

// ------------------------------------------------------------------ UA sheet

namespace {

bool in_tags(std::string_view tag, std::initializer_list<std::string_view> list) {
  for (const std::string_view v : list) {
    if (v == tag) return true;
  }
  return false;
}

}  // namespace

ComputedStyle root_style() {
  ComputedStyle st;
  st.display = Display::Block;
  return st;
}

ComputedStyle ua_style(const Node& el, const ComputedStyle& parent) {
  ComputedStyle st = parent;
  // Non-inherited properties reset; inherited ones (colour, weight, style,
  // decoration, alignment, white-space, visibility, link look, background for
  // painting) come from the parent.
  st.display = Display::Inline;
  st.indent = 0;
  st.text_indent = 0;
  st.margin_before = 0;
  st.margin_after = 0;

  if (el.type != NodeType::Element) return st;
  const std::string& tag = el.name;
  const bool html = el.ns == Namespace::Html;
  if (!html) {
    if (el.ns == Namespace::Svg) st.display = Display::InlineBlock;
    return st;
  }

  if (in_tags(tag, {"head", "title", "meta", "link", "style", "script", "template", "iframe", "noembed", "noframes",
                    "canvas", "audio", "video", "source", "track", "datalist", "map", "param", "base", "area",
                    "embed"})) {
    st.display = Display::None;
    return st;
  }
  if (el.has_attr("hidden")) {
    st.display = Display::None;
    return st;
  }

  if (in_tags(tag, {"html", "body", "div", "address", "article", "aside", "blockquote", "center", "details",
                    "dialog", "dir", "fieldset", "figcaption", "figure", "footer", "form", "header", "hgroup",
                    "main", "menu", "nav", "noscript", "p", "search", "section", "h1", "h2", "h3", "h4", "h5",
                    "h6", "pre", "listing", "xmp", "plaintext", "hr", "ul", "ol", "dl", "dt", "dd", "caption",
                    "legend", "summary", "frameset", "isindex"})) {
    st.display = Display::Block;
  }
  if (tag == "li") st.display = Display::ListItem;
  if (tag == "table") st.display = Display::Table;
  if (in_tags(tag, {"thead", "tbody", "tfoot"})) st.display = Display::TableRowGroup;
  if (tag == "tr") st.display = Display::TableRow;
  if (tag == "td" || tag == "th") st.display = Display::TableCell;
  if (tag == "textarea") {
    st.display = Display::Block;
    st.pre_space = true;
  }
  if (in_tags(tag, {"input", "select", "button", "img", "svg", "math", "object"})) st.display = Display::InlineBlock;
  if (tag == "dialog" && !el.has_attr("open")) st.display = Display::None;
  // Note: <input type=hidden> keeps its display value so the layout engine
  // still sees it and registers it for form submission; it draws nothing.

  if (in_tags(tag, {"b", "strong", "th"})) st.bold = true;
  if (in_tags(tag, {"i", "em", "cite", "var", "dfn", "address"})) st.italic = true;
  if (in_tags(tag, {"u", "ins"})) st.underline = true;
  // Headings are bold (HTML rendering: font-weight: bold, no underline).
  if (in_tags(tag, {"h1", "h2", "h3", "h4", "h5", "h6"})) st.bold = true;
  if (tag == "th") st.align = TextAlign::Center;
  if (tag == "center") st.align = TextAlign::Center;
  // Presentational hint from old pages: <p align=center>, <div align=right>...
  if (const std::string* al = el.attr("align"); al != nullptr) {
    const std::string lo = to_lower(trim(*al));
    if (lo == "center") st.align = TextAlign::Center;
    else if (lo == "right") st.align = TextAlign::Right;
    else if (lo == "left" || lo == "justify") st.align = TextAlign::Left;
  }
  if (tag == "mark") {
    st.bg = term::Color{11};
    st.fg = term::Color{0};
  }
  if (in_tags(tag, {"pre", "listing", "xmp", "plaintext"})) st.pre_space = true;
  if (tag == "a") {
    if (const std::string* href = el.attr("href"); href != nullptr && !href->empty()) {
      st.underline = true;
      st.link = true;
    }
  }
  if (in_tags(tag, {"p", "ul", "ol", "menu", "dir", "dl", "pre", "blockquote", "table", "figure", "fieldset", "hr",
                    "listing", "xmp", "plaintext", "form", "isindex"})) {
    st.margin_after = 1;
  }
  if (in_tags(tag, {"h1", "h2", "h3", "h4", "h5", "h6"})) {
    st.margin_before = 1;
    st.margin_after = 1;
  }
  if (tag == "blockquote") st.indent = 2;
  if (tag == "dd") st.indent = 2;
  return st;
}

}  // namespace btui::html
