#include "html/layout.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "html/style_internal.hpp"
#include "html/text.hpp"
#include "image/art.hpp"
#include "image/decode.hpp"
#include "net/url.hpp"
#include "svg/svg.hpp"
#include "term/screen.hpp"

namespace btui::html {

namespace {

constexpr int kMaxDepth = 128;
constexpr size_t kMaxLines = 40000;
constexpr size_t kMaxControls = 4000;
constexpr size_t kMaxLinks = 8000;
constexpr int kLinkColor = 75;       // bright blue, readable on dark and light terminals
constexpr int kFieldDefaultCells = 20;  // default text field width in cells (HTML "size" default)
constexpr int kMinTabCols = 4;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::string to_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  return out;
}

bool iequals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    const char x = (a[i] >= 'A' && a[i] <= 'Z') ? static_cast<char>(a[i] - 'A' + 'a') : a[i];
    const char y = (b[i] >= 'A' && b[i] <= 'Z') ? static_cast<char>(b[i] - 'A' + 'a') : b[i];
    if (x != y) return false;
  }
  return true;
}

std::string_view trim_view(std::string_view s) {
  size_t a = 0;
  size_t b = s.size();
  while (a < b && is_space(s[a])) ++a;
  while (b > a && is_space(s[b - 1])) --b;
  return s.substr(a, b - a);
}

// HTML dimension attributes (input size, textarea cols/rows): leading
// whitespace, an optional '+', then decimal digits. Anything else -> def.
int dim_attr(const Node* el, const char* name, int def, int lo, int hi) {
  const std::string* sv = el->attr(name);
  if (sv == nullptr) return def;
  size_t i = 0;
  while (i < sv->size() && is_space((*sv)[i])) ++i;
  if (i < sv->size() && (*sv)[i] == '+') ++i;
  long long v = 0;
  bool digits = false;
  while (i < sv->size() && (*sv)[i] >= '0' && (*sv)[i] <= '9') {
    digits = true;
    if (v <= 1000000) v = v * 10 + ((*sv)[i] - '0');
    ++i;
  }
  if (!digits) return def;
  if (v < lo) return lo;
  if (v > hi) return hi;
  return static_cast<int>(v);
}

// Marker for an unordered list at nesting level 0 (disc), 1 (circle), 2+ (square).
const char* bullet_marker(int level) {
  if (level == 0) return "\xE2\x80\xA2 ";  // U+2022 bullet
  if (level == 1) return "\xE2\x97\xA6 ";  // U+25E6 white bullet
  return "\xE2\x96\xAA ";                   // U+25AA black small square
}

// Collapses runs of ASCII whitespace into single spaces and trims both ends.
std::string collapse_ws(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  bool pending = false;
  for (char c : s) {
    if (is_space(c)) {
      pending = !out.empty();
      continue;
    }
    if (pending && !out.empty()) out.push_back(' ');
    pending = false;
    out.push_back(c);
  }
  return out;
}

int cells_of(std::string_view utf8) {
  int w = 0;
  size_t i = 0;
  while (i < utf8.size()) {
    const unsigned char c = static_cast<unsigned char>(utf8[i]);
    if (c >= 0x20 && c < 0x7f) {
      ++w;
      ++i;
      continue;
    }
    if (c < 0x80) {
      ++i;
      continue;
    }
    const char32_t cp = term::next_cp(utf8, i);
    const int cw = term::char_width(cp);
    if (cw > 0) w += cw;
  }
  return w;
}

// ------------------------------------------------------ unicode text helpers

char32_t simple_upper(char32_t cp) {
  if (cp >= U'a' && cp <= U'z') return cp - 32;
  if (cp >= 0xE0 && cp <= 0xFE && cp != 0xF7) return cp - 32;  // Latin-1
  if (cp >= 0x3B1 && cp <= 0x3C9 && cp != 0x3C2) return cp - 32;  // Greek
  if (cp >= 0x430 && cp <= 0x44F) return cp - 32;  // Cyrillic
  return cp;
}

char32_t simple_lower(char32_t cp) {
  if (cp >= U'A' && cp <= U'Z') return cp + 32;
  if (cp >= 0xC0 && cp <= 0xDE && cp != 0xD7) return cp + 32;
  if (cp >= 0x391 && cp <= 0x3A9 && cp != 0x3A2) return cp + 32;
  if (cp >= 0x410 && cp <= 0x42F) return cp + 32;
  return cp;
}

bool simple_is_letter(char32_t cp) {
  if (cp >= U'a' && cp <= U'z') return true;
  if (cp >= U'A' && cp <= U'Z') return true;
  if (cp >= 0xC0 && cp <= 0x24F && cp != 0xD7 && cp != 0xF7) return true;
  if (cp >= 0x370 && cp <= 0x4FF) return true;
  return false;
}

std::string apply_text_transform(std::string_view s, TextTransform tt, bool small_caps) {
  std::string out;
  out.reserve(s.size());
  size_t i = 0;
  bool word_start = true;
  while (i < s.size()) {
    const char32_t cp = term::next_cp(s, i);
    char32_t mapped = cp;
    if (tt == TextTransform::Uppercase || small_caps) mapped = simple_upper(cp);
    else if (tt == TextTransform::Lowercase) mapped = simple_lower(cp);
    else if (tt == TextTransform::Capitalize) {
      if (simple_is_letter(cp)) {
        if (word_start) mapped = simple_upper(cp);
        word_start = false;
      } else {
        word_start = true;
      }
    }
    term::append_utf8(out, mapped);
  }
  return out;
}

// ------------------------------------------------------- bidi text reorder
// A compact subset of UAX #9 for the cell grid: strong RTL script runs
// (Hebrew, Arabic, Syriac, Thaana, ...), European/Arabic numbers kept LTR,
// and neutrals resolved from their surroundings. Two embedding levels are
// enough for terminal text: RTL runs at level 1, LTR runs at level 2 inside
// an RTL paragraph. Rule L2 then produces the visual order.

enum class BidiCat { L, R, AN, EN, WS, ON };

BidiCat bidi_cat(char32_t cp) {
  if (cp == U' ' || cp == U'\t') return BidiCat::WS;
  if (cp >= U'0' && cp <= U'9') return BidiCat::EN;
  if (cp >= 0x06F0 && cp <= 0x06F9) return BidiCat::EN;
  if (cp >= 0x0660 && cp <= 0x0669) return BidiCat::AN;
  if (cp >= 0x0590 && cp <= 0x08FF) return BidiCat::R;
  if (cp >= 0xFB1D && cp <= 0xFDFF) return BidiCat::R;
  if (cp >= 0xFE70 && cp <= 0xFEFF) return BidiCat::R;
  if (cp >= 0x10800 && cp <= 0x10FFF) return BidiCat::R;
  if (cp >= 0x1E800 && cp <= 0x1EFFF) return BidiCat::R;
  if ((cp >= U'A' && cp <= U'Z') || (cp >= U'a' && cp <= U'z')) return BidiCat::L;
  if (cp >= 0x00C0 && cp <= 0x02AF) return BidiCat::L;
  if (cp >= 0x0370 && cp <= 0x058F) return BidiCat::L;
  if (cp >= 0x0900 && cp <= 0x1FFF) return BidiCat::L;
  if (cp >= 0x2C60 && cp <= 0xA4CF) return BidiCat::L;
  if (cp >= 0xAC00 && cp <= 0xD7A3) return BidiCat::L;
  if (cp >= 0xF900 && cp <= 0xFAFF) return BidiCat::L;
  if (cp >= 0xFF21 && cp <= 0xFF3A) return BidiCat::L;
  if (cp >= 0xFF41 && cp <= 0xFF5A) return BidiCat::L;
  return BidiCat::ON;
}

ListStyleType list_type_from_name(std::string_view lo) {
  if (lo == "none") return ListStyleType::None;
  if (lo == "disc") return ListStyleType::Disc;
  if (lo == "circle") return ListStyleType::Circle;
  if (lo == "square") return ListStyleType::Square;
  if (lo == "decimal") return ListStyleType::Decimal;
  if (lo == "decimal-leading-zero") return ListStyleType::DecimalLeadingZero;
  if (lo == "lower-alpha" || lo == "lower-latin") return ListStyleType::LowerAlpha;
  if (lo == "upper-alpha" || lo == "upper-latin") return ListStyleType::UpperAlpha;
  if (lo == "lower-roman") return ListStyleType::LowerRoman;
  if (lo == "upper-roman") return ListStyleType::UpperRoman;
  if (lo == "lower-greek") return ListStyleType::LowerGreek;
  return ListStyleType::Decimal;
}

int line_cells_used(const PageLine& line) {
  int w = 0;
  for (const PageRun& r : line.runs) w += cells_of(r.text);
  return w;
}

void add_run_pl(PageLine& line, const PageRun& run) {
  if (run.text.empty()) return;
  if (!line.runs.empty() && line.runs.back().style == run.style && line.runs.back().link == run.link &&
      line.runs.back().control == run.control && line.runs.back().widget == run.widget &&
      line.runs.back().field_text == run.field_text && line.runs.back().caret == run.caret &&
      line.runs.back().text_shadows == run.text_shadows) {
    line.runs.back().text += run.text;
    return;
  }
  line.runs.push_back(run);
}

struct CellGlyph {
  int col = 0;
  std::string text;
  term::Style style;
  int link = -1;
  int control = -1;
  bool widget = false;
  bool field_text = false;
  bool caret = false;
  std::vector<TextShadowPaint> text_shadows;
};

void line_to_glyphs(const PageLine& line, std::vector<CellGlyph>& out) {
  int col = 0;
  for (const PageRun& r : line.runs) {
    size_t i = 0;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int cw = std::max(1, term::char_width(cp));
      CellGlyph g;
      g.col = col;
      g.text = r.text.substr(s0, i - s0);
      g.style = r.style;
      g.link = r.link;
      g.control = r.control;
      g.widget = r.widget;
      g.field_text = r.field_text;
      g.caret = r.caret;
      g.text_shadows = r.text_shadows;
      out.push_back(std::move(g));
      col += cw;
    }
  }
}

void glyphs_to_line(std::vector<CellGlyph> cells, PageLine& line) {
  std::stable_sort(cells.begin(), cells.end(), [](const CellGlyph& a, const CellGlyph& b) { return a.col < b.col; });
  line.runs.clear();
  int col = 0;
  for (const CellGlyph& g : cells) {
    if (g.col < col) continue;
    if (g.col > col) {
      PageRun pad;
      pad.text.assign(static_cast<size_t>(g.col - col), ' ');
      add_run_pl(line, pad);
      col = g.col;
    }
    PageRun r;
    r.text = g.text;
    r.style = g.style;
    r.link = g.link;
    r.control = g.control;
    r.widget = g.widget;
    r.field_text = g.field_text;
    r.caret = g.caret;
    r.text_shadows = g.text_shadows;
    add_run_pl(line, r);
    col += std::max(1, cells_of(g.text));
  }
}

// Replaces the background colour of specific cells on a line, preserving all
// glyphs and extending the line with empty cells when the changes reach past
// its current end.
void set_line_backgrounds(PageLine& line, const std::map<int, term::Color>& changes) {
  if (changes.empty()) return;
  std::vector<CellGlyph> glyphs;
  line_to_glyphs(line, glyphs);
  int end_col = 0;
  for (const CellGlyph& g : glyphs) end_col = std::max(end_col, g.col + std::max(1, cells_of(g.text)));
  for (const auto& kv : changes) end_col = std::max(end_col, kv.first + 1);
  if (end_col > 20000) end_col = 20000;
  std::vector<bool> covered(static_cast<size_t>(end_col), false);
  for (CellGlyph& g : glyphs) {
    const int gw = std::max(1, cells_of(g.text));
    for (int c = g.col; c < g.col + gw && c < end_col; ++c) covered[static_cast<size_t>(c)] = true;
    const auto it = changes.find(g.col);
    if (it != changes.end()) g.style.bg = it->second;
  }
  for (int c = 0; c < end_col; ++c) {
    if (covered[static_cast<size_t>(c)]) continue;
    CellGlyph g;
    g.col = c;
    g.text = " ";
    const auto it = changes.find(c);
    if (it != changes.end()) g.style.bg = it->second;
    glyphs.push_back(std::move(g));
  }
  glyphs_to_line(std::move(glyphs), line);
}

// ------------------------------------------------------- CSS transforms

struct TransformMat {
  double a = 1.0, b = 0.0, c = 0.0, d = 1.0, e = 0.0, f = 0.0;
};

TransformMat tf_mul(const TransformMat& m, const TransformMat& n) {
  TransformMat r;
  r.a = m.a * n.a + m.c * n.b;
  r.b = m.b * n.a + m.d * n.b;
  r.c = m.a * n.c + m.c * n.d;
  r.d = m.b * n.c + m.d * n.d;
  r.e = m.a * n.e + m.c * n.f + m.e;
  r.f = m.b * n.e + m.d * n.f + m.f;
  return r;
}

TransformMat tf_translate(double x, double y) {
  TransformMat r;
  r.e = x;
  r.f = y;
  return r;
}

TransformMat tf_rotate(double radians) {
  double cs = std::cos(radians);
  double sn = std::sin(radians);
  // Snap exact right-angle rotations so grid bounds do not pick up floating
  // point noise (e.g. sin(pi) ~ 1e-16 forcing an extra row).
  auto snap = [](double v) {
    if (std::fabs(v) < 1e-12) return 0.0;
    if (std::fabs(v - 1.0) < 1e-12) return 1.0;
    if (std::fabs(v + 1.0) < 1e-12) return -1.0;
    return v;
  };
  cs = snap(cs);
  sn = snap(sn);
  TransformMat r;
  r.a = cs;
  r.b = sn;
  r.c = -sn;
  r.d = cs;
  return r;
}

double tf_arg(const TransformFunction& fn, size_t i, double def) {
  return i < fn.args.size() ? fn.args[i] : def;
}

double tf_len_x(const TransformFunction& fn, size_t i, double box_w) {
  const double v = tf_arg(fn, i, 0.0);
  if (i < fn.percent.size() && fn.percent[i] != 0) return v / 100.0 * box_w;
  return v / 8.0;
}

double tf_len_y(const TransformFunction& fn, size_t i, double box_h) {
  const double v = tf_arg(fn, i, 0.0);
  if (i < fn.percent.size() && fn.percent[i] != 0) return v / 100.0 * box_h;
  return v / 16.0;
}

TransformMat tf_from_function(const TransformFunction& fn, double box_w, double box_h) {
  TransformMat r;
  switch (fn.kind) {
    case TransformFunctionKind::Translate:
      return tf_translate(tf_len_x(fn, 0, box_w), tf_len_y(fn, 1, box_h));
    case TransformFunctionKind::TranslateX:
      return tf_translate(tf_len_x(fn, 0, box_w), 0.0);
    case TransformFunctionKind::TranslateY:
      return tf_translate(0.0, tf_len_y(fn, 0, box_h));
    case TransformFunctionKind::TranslateZ:
      return r;
    case TransformFunctionKind::Translate3d:
      return tf_translate(tf_len_x(fn, 0, box_w), tf_len_y(fn, 1, box_h));
    case TransformFunctionKind::Scale: {
      r.a = tf_arg(fn, 0, 1.0);
      r.d = tf_arg(fn, 1, 1.0);
      return r;
    }
    case TransformFunctionKind::ScaleX:
      r.a = tf_arg(fn, 0, 1.0);
      return r;
    case TransformFunctionKind::ScaleY:
      r.d = tf_arg(fn, 0, 1.0);
      return r;
    case TransformFunctionKind::ScaleZ:
      return r;
    case TransformFunctionKind::Scale3d:
      r.a = tf_arg(fn, 0, 1.0);
      r.d = tf_arg(fn, 1, 1.0);
      return r;
    case TransformFunctionKind::Rotate:
    case TransformFunctionKind::RotateZ:
      return tf_rotate(tf_arg(fn, 0, 0.0));
    case TransformFunctionKind::RotateX:
      r.d = std::cos(tf_arg(fn, 0, 0.0));
      return r;
    case TransformFunctionKind::RotateY:
      r.a = std::cos(tf_arg(fn, 0, 0.0));
      return r;
    case TransformFunctionKind::Rotate3d: {
      const double x = tf_arg(fn, 0, 0.0);
      const double y = tf_arg(fn, 1, 0.0);
      const double z = tf_arg(fn, 2, 0.0);
      const double ang = tf_arg(fn, 3, 0.0);
      const double len = std::sqrt(x * x + y * y + z * z);
      if (len <= 0.0) return r;
      const double nx = x / len;
      const double ny = y / len;
      const double nz = z / len;
      const double cs = std::cos(ang);
      const double sn = std::sin(ang);
      const double om = 1.0 - cs;
      r.a = cs + nx * nx * om;
      r.b = ny * nx * om + nz * sn;
      r.c = nx * ny * om - nz * sn;
      r.d = cs + ny * ny * om;
      return r;
    }
    case TransformFunctionKind::Skew: {
      const double ax = tf_arg(fn, 0, 0.0);
      const double ay = tf_arg(fn, 1, 0.0);
      r.b = std::tan(ay);
      r.c = std::tan(ax);
      return r;
    }
    case TransformFunctionKind::SkewX:
      r.c = std::tan(tf_arg(fn, 0, 0.0));
      return r;
    case TransformFunctionKind::SkewY:
      r.b = std::tan(tf_arg(fn, 0, 0.0));
      return r;
    case TransformFunctionKind::Matrix:
      r.a = tf_arg(fn, 0, 1.0);
      r.b = tf_arg(fn, 1, 0.0);
      r.c = tf_arg(fn, 2, 0.0);
      r.d = tf_arg(fn, 3, 1.0);
      r.e = tf_arg(fn, 4, 0.0) / 8.0;
      r.f = tf_arg(fn, 5, 0.0) / 16.0;
      return r;
    case TransformFunctionKind::Matrix3d:
      r.a = tf_arg(fn, 0, 1.0);
      r.b = tf_arg(fn, 1, 0.0);
      r.c = tf_arg(fn, 4, 0.0);
      r.d = tf_arg(fn, 5, 1.0);
      r.e = tf_arg(fn, 12, 0.0) / 8.0;
      r.f = tf_arg(fn, 13, 0.0) / 16.0;
      return r;
  }
  return r;
}

bool tf_is_identity(const TransformMat& m) {
  constexpr double kEps = 1e-9;
  return std::fabs(m.a - 1.0) < kEps && std::fabs(m.b) < kEps && std::fabs(m.c) < kEps &&
         std::fabs(m.d - 1.0) < kEps && std::fabs(m.e) < kEps && std::fabs(m.f) < kEps;
}

bool style_has_transform(const ComputedStyle& st) {
  return !st.transform_functions.empty() || st.has_translate_prop || st.has_rotate_prop || st.has_scale_prop ||
         (st.offset_path != "none" && !st.offset_path.empty());
}

// ---------------------------------------------------------- CSS motion path
// Evaluates offset-path/offset-distance/offset-rotate/offset-anchor into a
// cell-grid transform. Coordinates are CSS px (converted from cells using the
// 8x16 terminal cell grid); basic shapes and path()/shape() polylines are
// sampled by arc length.
struct MotionPoint {
  bool active = false;
  double x_cells = 0.0;
  double y_cells = 0.0;
  double angle = 0.0;
  double anchor_x = 0.0;
  double anchor_y = 0.0;
};

bool motion_len(std::string_view tok, double base, double fs, const ComputedStyle& st, double& out) {
  const std::string t = detail::lower_str(detail::trim_sv(tok));
  if (t.empty()) return false;
  if (t.back() == '%') {
    double n = 0.0;
    if (!detail::parse_css_number(std::string_view(t).substr(0, t.size() - 1), n)) return false;
    out = n / 100.0 * base;
    return true;
  }
  const auto px = detail::eval_length_px(t, fs, 0.0, 640, 384, 16.0, 640, 384, &st);
  if (!px) return false;
  out = *px;
  return true;
}

bool motion_angle(std::string_view tok, double& out) {
  const std::string t = detail::lower_str(detail::trim_sv(tok));
  if (t.empty()) return false;
  auto with = [&](std::string_view suf, double scale) -> bool {
    if (t.size() <= suf.size() || t.compare(t.size() - suf.size(), suf.size(), suf) != 0) return false;
    double n = 0.0;
    if (!detail::parse_css_number(std::string_view(t).substr(0, t.size() - suf.size()), n)) return false;
    out = n * scale;
    return true;
  };
  constexpr double kPi = 3.14159265358979323846;
  if (with("deg", kPi / 180.0)) return true;
  if (with("grad", kPi / 200.0)) return true;
  if (with("rad", 1.0)) return true;
  if (with("turn", 2.0 * kPi)) return true;
  double n = 0.0;
  if (detail::parse_css_number(std::string_view(t), n) && n == 0.0) { out = 0.0; return true; }
  return false;
}

struct MotionPoly {
  struct Pt { double x = 0.0; double y = 0.0; };
  std::vector<Pt> pts;
  bool closed = false;
};

void motion_add_pt(MotionPoly& poly, double x, double y) { poly.pts.push_back(MotionPoly::Pt{x, y}); }

bool motion_path_poly(std::string_view data, MotionPoly& poly) {
  std::string d = std::string(detail::trim_sv(data));
  if (d.size() >= 2 && (d.front() == '"' || d.front() == '\'')) {
    const char q = d.front();
    if (d.back() != q) return false;
    d = d.substr(1, d.size() - 2);
  }
  size_t i = 0;
  double cx = 0.0, cy = 0.0, sx = 0.0, sy = 0.0;
  char cmd = 0;
  auto skip = [&]() {
    while (i < d.size() && (d[i] == ' ' || d[i] == '\t' || d[i] == '\n' || d[i] == '\r' || d[i] == ',')) ++i;
  };
  auto next_num = [&](double& v) -> bool {
    skip();
    if (i >= d.size()) return false;
    const size_t st = i;
    if (d[i] == '+' || d[i] == '-') ++i;
    bool dig = false;
    while (i < d.size() && d[i] >= '0' && d[i] <= '9') { dig = true; ++i; }
    if (i < d.size() && d[i] == '.') { ++i; while (i < d.size() && d[i] >= '0' && d[i] <= '9') { dig = true; ++i; } }
    if (!dig) return false;
    if (i < d.size() && (d[i] == 'e' || d[i] == 'E')) {
      const size_t save = i;
      ++i;
      if (i < d.size() && (d[i] == '+' || d[i] == '-')) ++i;
      bool ed = false;
      while (i < d.size() && d[i] >= '0' && d[i] <= '9') { ed = true; ++i; }
      if (!ed) i = save;
    }
    double n = 0.0;
    if (!detail::parse_css_number(std::string_view(d).substr(st, i - st), n)) return false;
    v = n;
    return true;
  };
  skip();
  if (i >= d.size() || !((d[i] >= 'A' && d[i] <= 'Z') || (d[i] >= 'a' && d[i] <= 'z'))) return false;
  cmd = d[i++];
  while (i < d.size()) {
    skip();
    if (i >= d.size()) break;
    if ((d[i] >= 'A' && d[i] <= 'Z') || (d[i] >= 'a' && d[i] <= 'z')) {
      cmd = d[i++];
      if (cmd == 'Z' || cmd == 'z') {
        motion_add_pt(poly, sx, sy);
        cx = sx; cy = sy;
        poly.closed = true;
        skip();
        continue;
      }
    }
    const bool rel = cmd >= 'a' && cmd <= 'z';
    const char uc = rel ? static_cast<char>(cmd - 'a' + 'A') : cmd;
    if (uc == 'M') {
      double x = 0.0, y = 0.0;
      if (!next_num(x) || !next_num(y)) return false;
      if (rel) { x += cx; y += cy; }
      cx = sx = x; cy = sy = y;
      motion_add_pt(poly, cx, cy);
      cmd = rel ? 'l' : 'L';
    } else if (uc == 'L' || uc == 'T') {
      double x = 0.0, y = 0.0;
      if (!next_num(x) || !next_num(y)) return false;
      if (rel) { x += cx; y += cy; }
      cx = x; cy = y;
      motion_add_pt(poly, cx, cy);
    } else if (uc == 'H') {
      double x = 0.0;
      if (!next_num(x)) return false;
      if (rel) x += cx;
      cx = x;
      motion_add_pt(poly, cx, cy);
    } else if (uc == 'V') {
      double y = 0.0;
      if (!next_num(y)) return false;
      if (rel) y += cy;
      cy = y;
      motion_add_pt(poly, cx, cy);
    } else if (uc == 'C' || uc == 'S' || uc == 'Q') {
      const int cnt = uc == 'C' ? 6 : 4;
      double v[6] = {0, 0, 0, 0, 0, 0};
      for (int k = 0; k < cnt; ++k) if (!next_num(v[k])) return false;
      double x = v[cnt - 2], y = v[cnt - 1];
      if (rel) { x += cx; y += cy; }
      cx = x; cy = y;
      motion_add_pt(poly, cx, cy);
    } else if (uc == 'A') {
      double v[7] = {0, 0, 0, 0, 0, 0, 0};
      for (int k = 0; k < 7; ++k) if (!next_num(v[k])) return false;
      double x = v[5], y = v[6];
      if (rel) { x += cx; y += cy; }
      cx = x; cy = y;
      motion_add_pt(poly, cx, cy);
    } else {
      return false;
    }
    skip();
    if (i < d.size() && d[i] != 'Z' && d[i] != 'z' && !((d[i] >= 'A' && d[i] <= 'Z') || (d[i] >= 'a' && d[i] <= 'z'))) {
      // Continue the same command with another argument group.
      continue;
    }
  }
  return poly.pts.size() >= 2;
}

MotionPoint evaluate_motion_path(const ComputedStyle& st, int box_w, int box_h) {
  MotionPoint out;
  if (st.offset_path.empty() || st.offset_path == "none" || box_w <= 0 || box_h <= 0) return out;
  const double w_px = static_cast<double>(box_w) * 8.0;
  const double h_px = static_cast<double>(box_h) * 16.0;
  const double fs = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
  const std::string path = st.offset_path;
  const size_t open = path.find('(');
  if (open == std::string::npos || path.back() != ')') return out;
  const std::string fn = detail::lower_str(detail::trim_sv(std::string_view(path).substr(0, open)));
  const std::string inner = std::string(detail::trim_sv(std::string_view(path).substr(open + 1, path.size() - open - 2)));
  if (fn == "url") return out;
  MotionPoly poly;
  if (fn == "path" || fn == "shape") {
    if (!motion_path_poly(inner, poly)) return out;
  } else if (fn == "polygon") {
    std::vector<std::string> toks;
    for (const std::string_view t : detail::split_top_level_ws(inner)) {
      std::string tok(detail::trim_sv(t));
      if (!tok.empty() && tok.back() == ',') tok.pop_back();
      if (!tok.empty()) toks.push_back(std::move(tok));
    }
    std::vector<double> xs, ys;
    for (size_t k = 0; k + 1 < toks.size(); k += 2) {
      double x = 0.0, y = 0.0;
      if (!motion_len(toks[k], w_px, fs, st, x) || !motion_len(toks[k + 1], h_px, fs, st, y)) return out;
      xs.push_back(x); ys.push_back(y);
      motion_add_pt(poly, x, y);
    }
    if (poly.pts.size() < 2) return out;
    poly.closed = true;
  } else if (fn == "circle" || fn == "ellipse") {
    const auto toks = detail::split_top_level_ws(inner);
    double cx = w_px * 0.5, cy = h_px * 0.5;
    double rx = std::min(w_px, h_px) * 0.5, ry = rx;
    bool at_seen = false;
    std::vector<std::string> before_at;
    for (size_t k = 0; k < toks.size(); ++k) {
      const std::string t = detail::lower_str(detail::trim_sv(toks[k]));
      if (t == "at") {
        at_seen = true;
        if (k + 2 < toks.size()) {
          motion_len(std::string(toks[k + 1]), w_px, fs, st, cx);
          motion_len(std::string(toks[k + 2]), h_px, fs, st, cy);
        }
        break;
      }
      before_at.push_back(t);
    }
    (void)at_seen;
    auto radius_val = [&](const std::string& tok, double base) -> double {
      double v = 0.0;
      if (motion_len(tok, base, fs, st, v)) return v;
      if (tok == "closest-side") return base * 0.5;
      if (tok == "farthest-side") return base * 0.5;
      return 0.0;
    };
    if (fn == "circle") {
      if (!before_at.empty()) {
        const double r = radius_val(before_at[0], std::min(w_px, h_px));
        if (r > 0.0) rx = ry = r;
      }
    } else {
      if (!before_at.empty()) rx = radius_val(before_at[0], w_px);
      if (before_at.size() > 1) ry = radius_val(before_at[1], h_px);
      if (rx <= 0.0) rx = w_px * 0.5;
      if (ry <= 0.0) ry = h_px * 0.5;
    }
    const int segs = 96;
    for (int k = 0; k <= segs; ++k) {
      const double a = static_cast<double>(k) * 2.0 * 3.14159265358979323846 / static_cast<double>(segs);
      motion_add_pt(poly, cx + rx * std::cos(a), cy + ry * std::sin(a));
    }
    poly.closed = true;
  } else if (fn == "inset" || fn == "rect" || fn == "xywh" || fn == "ray") {
    double x0 = 0.0, y0 = 0.0, x1 = w_px, y1 = h_px;
    if (fn == "inset") {
      const auto parts = detail::split_top_level(inner, ' ');
      const auto toks = detail::split_top_level_ws(inner);
      (void)parts;
      double t = 0, r = 0, b = 0, l = 0;
      if (!toks.empty()) motion_len(std::string(toks[0]), h_px, fs, st, t);
      if (toks.size() > 1) motion_len(std::string(toks[1]), w_px, fs, st, r); else r = t;
      if (toks.size() > 2) motion_len(std::string(toks[2]), h_px, fs, st, b); else b = t;
      if (toks.size() > 3) motion_len(std::string(toks[3]), w_px, fs, st, l); else l = r;
      x0 = l; y0 = t; x1 = w_px - r; y1 = h_px - b;
    } else if (fn == "rect") {
      const auto toks = detail::split_top_level_ws(inner);
      if (toks.size() >= 4) {
        motion_len(std::string(toks[0]), h_px, fs, st, y0);
        motion_len(std::string(toks[1]), w_px, fs, st, x1);
        motion_len(std::string(toks[2]), h_px, fs, st, y1);
        motion_len(std::string(toks[3]), w_px, fs, st, x0);
      }
    } else if (fn == "xywh") {
      const auto toks = detail::split_top_level_ws(inner);
      double x = 0, y = 0, w = 0, h = 0;
      if (toks.size() >= 4) {
        motion_len(std::string(toks[0]), w_px, fs, st, x);
        motion_len(std::string(toks[1]), h_px, fs, st, y);
        motion_len(std::string(toks[2]), w_px, fs, st, w);
        motion_len(std::string(toks[3]), h_px, fs, st, h);
      }
      x0 = x; y0 = y; x1 = x + w; y1 = y + h;
    } else if (fn == "ray") {
      const auto toks = detail::split_top_level_ws(inner);
      double ang = 0.0;
      if (!toks.empty()) motion_angle(std::string(toks[0]), ang);
      const double len = std::hypot(w_px, h_px);
      motion_add_pt(poly, w_px * 0.5, h_px * 0.5);
      motion_add_pt(poly, w_px * 0.5 + std::cos(ang) * len, h_px * 0.5 + std::sin(ang) * len);
    }
    if (fn != "ray") {
      motion_add_pt(poly, x0, y0);
      motion_add_pt(poly, x1, y0);
      motion_add_pt(poly, x1, y1);
      motion_add_pt(poly, x0, y1);
      motion_add_pt(poly, x0, y0);
      poly.closed = true;
    }
  } else {
    return out;
  }
  if (poly.pts.size() < 2) return out;
  std::vector<double> seg_len;
  double total = 0.0;
  for (size_t k = 1; k < poly.pts.size(); ++k) {
    const double dx = poly.pts[k].x - poly.pts[k - 1].x;
    const double dy = poly.pts[k].y - poly.pts[k - 1].y;
    const double l = std::hypot(dx, dy);
    seg_len.push_back(l);
    total += l;
  }
  if (total <= 1e-9) return out;
  double dist = 0.0;
  const auto dp = detail::eval_length_px(st.offset_distance, fs, total, 640, 384, 16.0, 640, 384, &st);
  if (dp) dist = *dp;
  if (dist < 0.0) dist = 0.0;
  dist = std::fmod(dist, total);
  double acc = 0.0, px = poly.pts[0].x, py = poly.pts[0].y, tangent = 0.0;
  for (size_t k = 0; k < seg_len.size(); ++k) {
    const double l = seg_len[k];
    if (dist <= acc + l || k + 1 == seg_len.size()) {
      const double t = l > 1e-9 ? (dist - acc) / l : 0.0;
      const MotionPoly::Pt& a = poly.pts[k];
      const MotionPoly::Pt& b = poly.pts[k + 1];
      px = a.x + (b.x - a.x) * t;
      py = a.y + (b.y - a.y) * t;
      tangent = std::atan2(b.y - a.y, b.x - a.x);
      break;
    }
    acc += l;
  }
  double rot = tangent;
  const std::string rt = detail::lower_str(detail::trim_sv(st.offset_rotate));
  const auto rtoks = detail::split_top_level_ws(rt);
  if (!rtoks.empty()) {
    if (rtoks[0] == "auto") {
      rot = tangent;
      if (rtoks.size() > 1) { double a = 0.0; if (motion_angle(std::string(rtoks[1]), a)) rot += a; }
    } else if (rtoks[0] == "reverse") {
      rot = tangent + 3.14159265358979323846;
      if (rtoks.size() > 1) { double a = 0.0; if (motion_angle(std::string(rtoks[1]), a)) rot += a; }
    } else {
      double a = 0.0;
      if (motion_angle(rt, a)) rot = a;
    }
  }
  // Offset anchor defaults to the element center (50% 50%).
  double ax = w_px * 0.5, ay = h_px * 0.5;
  const std::string at = detail::lower_str(detail::trim_sv(st.offset_anchor));
  if (at != "auto" && !at.empty()) {
    const auto atoks = detail::split_top_level_ws(at);
    for (size_t k = 0; k < atoks.size() && k < 2; ++k) {
      const std::string tok = std::string(atoks[k]);
      double v = 0.0;
      if (tok == "left" || tok == "top") v = 0.0;
      else if (tok == "center") v = 0.5;
      else if (tok == "right" || tok == "bottom") v = 1.0;
      else if (tok.back() == '%') {
        double n = 0.0;
        if (detail::parse_css_number(std::string_view(tok).substr(0, tok.size() - 1), n)) v = n / 100.0;
      } else {
        motion_len(tok, k == 0 ? w_px : h_px, fs, st, v);
        v = k == 0 ? (w_px > 0.0 ? v / w_px : 0.0) : (h_px > 0.0 ? v / h_px : 0.0);
      }
      if (k == 0) ax = v * w_px; else ay = v * h_px;
    }
  }
  out.active = true;
  out.x_cells = px / 8.0;
  out.y_cells = py / 16.0;
  out.angle = rot;
  // Save anchor in cell units for apply_box_transform via negative x/y? No:
  // store anchor as cell offsets in dedicated members not needed: derive from
  // box size using the same default; callers pass anchor ratio resolved here.
  out.anchor_x = ax / 8.0;
  out.anchor_y = ay / 16.0;
  return out;
}

int transform_total_width(const ComputedStyle& st, int content_w) {
  return std::max(1, content_w) + std::max(0, st.padding_left) + std::max(0, st.padding_right) +
         (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
}

struct TransformedBox {
  std::vector<PageLine> lines;
  int x_offset = 0;
};

TransformedBox apply_box_transform(const ComputedStyle& st, std::vector<PageLine> lines, int total_w,
                                   bool ignore_motion_path = false) {
  TransformedBox result;
  result.lines = std::move(lines);
  if (!style_has_transform(st) || result.lines.empty()) return result;
  int max_line_w = 0;
  for (const PageLine& ln : result.lines) max_line_w = std::max(max_line_w, line_cells_used(ln));
  const bool box_sized = st.width >= 0 || st.own_bg || st.has_bg_image || st.outline.painted() ||
                         st.padding_left > 0 || st.padding_right > 0 || st.padding_top > 0 || st.padding_bottom > 0 ||
                         st.border_left.visible() || st.border_right.visible() || st.border_top.visible() ||
                         st.border_bottom.visible();
  int box_w = (box_sized && total_w > 0) ? total_w : max_line_w;
  if (box_w <= 0) box_w = 1;
  const int box_h = static_cast<int>(result.lines.size());
  TransformMat m;
  if (st.has_translate_prop) m = tf_mul(m, tf_from_function(st.translate_prop, box_w, box_h));
  if (st.has_rotate_prop) m = tf_mul(m, tf_from_function(st.rotate_prop, box_w, box_h));
  if (st.has_scale_prop) m = tf_mul(m, tf_from_function(st.scale_prop, box_w, box_h));
  for (const TransformFunction& fn : st.transform_functions) {
    m = tf_mul(m, tf_from_function(fn, box_w, box_h));
  }
  const TransformOrigin& org = st.transform_origin;
  const double ox = org.x.percent ? org.x.value / 100.0 * box_w : org.x.value / 8.0;
  const double oy = org.y.percent ? org.y.value / 100.0 * box_h : org.y.value / 16.0;
  TransformMat local = tf_mul(tf_translate(ox, oy), tf_mul(m, tf_translate(-ox, -oy)));
  const MotionPoint mp = ignore_motion_path ? MotionPoint{} : evaluate_motion_path(st, box_w, box_h);
  if (mp.active) {
    TransformMat motion = tf_rotate(mp.angle);
    motion.e = mp.x_cells - (motion.a * mp.anchor_x + motion.c * mp.anchor_y);
    motion.f = mp.y_cells - (motion.b * mp.anchor_x + motion.d * mp.anchor_y);
    local = tf_mul(motion, local);
  }
  const TransformMat affine = local;
  if (tf_is_identity(affine)) return result;
  const double det = affine.a * affine.d - affine.b * affine.c;
  if (std::fabs(det) < 1e-12) {
    result.lines.clear();
    result.x_offset = 0;
    return result;
  }
  const double inv_a = affine.d / det;
  const double inv_b = -affine.b / det;
  const double inv_c = -affine.c / det;
  const double inv_d = affine.a / det;
  const double inv_e = (affine.c * affine.f - affine.d * affine.e) / det;
  const double inv_f = (affine.b * affine.e - affine.a * affine.f) / det;

  const double ext_w = std::max(static_cast<double>(box_w), static_cast<double>(max_line_w));
  const double ext_h = static_cast<double>(box_h);
  double bx0 = 0.0, by0 = 0.0, bx1 = 0.0, by1 = 0.0;
  bool first = true;
  for (int ci = 0; ci < 2; ++ci) {
    for (int ri = 0; ri < 2; ++ri) {
      const double x = ci == 0 ? 0.0 : ext_w;
      const double y = ri == 0 ? 0.0 : ext_h;
      const double tx = affine.a * x + affine.c * y + affine.e;
      const double ty = affine.b * x + affine.d * y + affine.f;
      if (first) {
        bx0 = bx1 = tx;
        by0 = by1 = ty;
        first = false;
      } else {
        bx0 = std::min(bx0, tx);
        bx1 = std::max(bx1, tx);
        by0 = std::min(by0, ty);
        by1 = std::max(by1, ty);
      }
    }
  }
  int gx0 = std::min(0, static_cast<int>(std::floor(bx0)));
  int gy0 = std::min(0, static_cast<int>(std::floor(by0)));
  int gx1 = static_cast<int>(std::ceil(bx1));
  int gy1 = static_cast<int>(std::ceil(by1));
  constexpr int kMaxCols = 2048;
  constexpr int kMaxRows = 4000;
  if (gx1 - gx0 > kMaxCols) {
    if (gx0 < 0 && gx1 == 0) gx0 = -kMaxCols;
    else gx1 = gx0 + kMaxCols;
  }
  if (gy1 - gy0 > kMaxRows) gy1 = gy0 + kMaxRows;
  if (gx1 <= gx0 || gy1 <= gy0) {
    result.lines.clear();
    return result;
  }

  const int src_cols = std::max(1, max_line_w);
  std::vector<CellGlyph> src_glyphs;
  std::vector<std::vector<int>> src_cells(static_cast<size_t>(box_h), std::vector<int>(static_cast<size_t>(src_cols), -1));
  for (int r = 0; r < box_h; ++r) {
    std::vector<CellGlyph> gl;
    line_to_glyphs(result.lines[static_cast<size_t>(r)], gl);
    for (CellGlyph& g : gl) {
      if (g.col < 0 || g.col >= src_cols) continue;
      const int col = g.col;
      const int gw = std::max(1, cells_of(g.text));
      const int idx = static_cast<int>(src_glyphs.size());
      src_glyphs.push_back(std::move(g));
      for (int k = 0; k < gw && col + k < src_cols; ++k) {
        src_cells[static_cast<size_t>(r)][static_cast<size_t>(col + k)] = idx;
      }
    }
  }
  const int out_w = gx1 - gx0;
  const int out_h = gy1 - gy0;
  std::vector<std::vector<CellGlyph>> target_rows(static_cast<size_t>(out_h));
  for (int r = gy0; r < gy1; ++r) {
    const double ty = static_cast<double>(r) + 0.5;
    auto& row_glyphs = target_rows[static_cast<size_t>(r - gy0)];
    for (int c = gx0; c < gx1; ++c) {
      const double tx = static_cast<double>(c) + 0.5;
      const double sx = inv_a * tx + inv_c * ty + inv_e;
      const double sy = inv_b * tx + inv_d * ty + inv_f;
      const int sc = static_cast<int>(std::floor(sx));
      const int sr = static_cast<int>(std::floor(sy));
      if (sc < 0 || sc >= src_cols || sr < 0 || sr >= box_h) continue;
      const int gi = src_cells[static_cast<size_t>(sr)][static_cast<size_t>(sc)];
      if (gi < 0) continue;
      CellGlyph g = src_glyphs[static_cast<size_t>(gi)];
      g.col = c - gx0;
      row_glyphs.push_back(std::move(g));
    }
  }
  (void)out_w;
  result.lines.clear();
  result.lines.resize(static_cast<size_t>(out_h));
  for (int r = 0; r < out_h; ++r) {
    if (target_rows[static_cast<size_t>(r)].empty()) continue;
    glyphs_to_line(std::move(target_rows[static_cast<size_t>(r)]), result.lines[static_cast<size_t>(r)]);
  }
  result.x_offset = gx0;
  return result;
}

void crop_lines_left(std::vector<PageLine>& lines, int cols) {
  if (cols <= 0) return;
  for (PageLine& ln : lines) {
    if (ln.runs.empty()) continue;
    std::vector<CellGlyph> cells;
    line_to_glyphs(ln, cells);
    std::vector<CellGlyph> kept;
    kept.reserve(cells.size());
    for (CellGlyph& g : cells) {
      const int gw = std::max(1, cells_of(g.text));
      if (g.col + gw <= cols) continue;
      if (g.col < cols) {
        g.col = 0;
        if (gw > 1 && g.col < cols) g.text = " ";
      } else {
        g.col -= cols;
      }
      kept.push_back(std::move(g));
    }
    PageLine out;
    if (!kept.empty()) glyphs_to_line(std::move(kept), out);
    ln = std::move(out);
  }
}

// Paints content over a base line at a horizontal cell offset, replacing any
// background glyphs under the content while keeping background visible in gaps.
void overlay_line_content(PageLine& base, const PageLine& content, int col_shift) {
  if (content.runs.empty()) return;
  std::vector<CellGlyph> bg;
  line_to_glyphs(base, bg);
  std::vector<CellGlyph> fg;
  line_to_glyphs(content, fg);
  std::vector<CellGlyph> outg;
  outg.reserve(bg.size() + fg.size());
  for (CellGlyph& g : bg) {
    const int gw = std::max(1, cells_of(g.text));
    bool hidden_by_content = false;
    for (const CellGlyph& c : fg) {
      const int cs = c.col + col_shift;
      const int cw = std::max(1, cells_of(c.text));
      if (g.col < cs + cw && g.col + gw > cs) {
        hidden_by_content = true;
        break;
      }
    }
    if (!hidden_by_content) outg.push_back(std::move(g));
  }
  for (CellGlyph& c : fg) {
    c.col += col_shift;
    outg.push_back(std::move(c));
  }
  glyphs_to_line(std::move(outg), base);
}

// Like overlay_line_content, but cells covered by content inherit the base
// background colour (used to keep per-cell gradient backgrounds visible).
void overlay_line_content_keep_bg(PageLine& base, const PageLine& content, int col_shift) {
  if (content.runs.empty()) return;
  std::vector<CellGlyph> bg;
  line_to_glyphs(base, bg);
  std::vector<CellGlyph> fg;
  line_to_glyphs(content, fg);
  auto bg_at = [&](int col) -> term::Color {
    for (const CellGlyph& g : bg) {
      const int gw = std::max(1, cells_of(g.text));
      if (col >= g.col && col < g.col + gw) return g.style.bg;
    }
    return term::Color{-1};
  };
  std::vector<CellGlyph> outg;
  outg.reserve(bg.size() + fg.size());
  for (CellGlyph& g : bg) {
    const int gw = std::max(1, cells_of(g.text));
    bool hidden_by_content = false;
    for (const CellGlyph& c : fg) {
      const int cs = c.col + col_shift;
      const int cw = std::max(1, cells_of(c.text));
      if (g.col < cs + cw && g.col + gw > cs) {
        hidden_by_content = true;
        break;
      }
    }
    if (!hidden_by_content) outg.push_back(std::move(g));
  }
  for (CellGlyph& c : fg) {
    const int target = c.col + col_shift;
    if (c.style.bg.v < 0) c.style.bg = bg_at(target);
    c.col = target;
    outg.push_back(std::move(c));
  }
  glyphs_to_line(std::move(outg), base);
}

void bidi_reorder_runs(std::vector<PageRun>& runs, bool base_rtl) {
  if (runs.empty()) return;
  if (!base_rtl) {
    bool non_ascii = false;
    for (const PageRun& r : runs) {
      for (char ch : r.text) {
        if (static_cast<unsigned char>(ch) >= 0x80) {
          non_ascii = true;
          break;
        }
      }
      if (non_ascii) break;
    }
    if (!non_ascii) return;
  }
  PageLine tmp;
  tmp.runs = runs;
  std::vector<CellGlyph> cells;
  line_to_glyphs(tmp, cells);
  if (cells.size() < 2) return;
  const size_t n = cells.size();
  std::vector<BidiCat> cats(n);
  std::vector<char32_t> cps(n);
  bool any_r = false;
  for (size_t k = 0; k < n; ++k) {
    size_t i = 0;
    cps[k] = term::next_cp(cells[k].text, i);
    cats[k] = bidi_cat(cps[k]);
    if (cats[k] == BidiCat::R) any_r = true;
  }
  if (!any_r && !base_rtl) return;
  // Strong direction context for neutrals: 1 = RTL, 0 = LTR, -1 = none.
  std::vector<int> strong(n, -1);
  for (size_t k = 0; k < n; ++k) {
    if (cats[k] == BidiCat::L) {
      strong[k] = 0;
    } else if (cats[k] == BidiCat::R) {
      strong[k] = 1;
    } else if (cats[k] == BidiCat::EN || cats[k] == BidiCat::AN) {
      // W7: a number after a strong L behaves as L for neutral resolution.
      int prev = -1;
      for (size_t j = k; j > 0 && prev < 0; --j) {
        if (cats[j - 1] == BidiCat::L) prev = 0;
        else if (cats[j - 1] == BidiCat::R) prev = 1;
      }
      strong[k] = prev == 0 ? 0 : 1;
    }
  }
  const int embed = base_rtl ? 1 : 0;
  std::vector<int> levels(n, embed);
  for (size_t k = 0; k < n; ++k) {
    const BidiCat c = cats[k];
    if (c == BidiCat::L) {
      levels[k] = base_rtl ? 2 : 0;
    } else if (c == BidiCat::R) {
      levels[k] = 1;
    } else if (c == BidiCat::EN || c == BidiCat::AN) {
      // Numbers read left-to-right; look back for the surrounding letter.
      int prev = -1;
      for (size_t j = k; j > 0 && prev < 0; --j) {
        const BidiCat p = cats[j - 1];
        if (p == BidiCat::L) prev = 0;
        else if (p == BidiCat::R) prev = 1;
      }
      if (prev < 0) prev = embed;
      levels[k] = (base_rtl || prev == 1) ? 2 : 0;
    } else {
      int prev = -1;
      int next = -1;
      for (size_t j = k; j > 0 && prev < 0; --j) prev = strong[j - 1];
      for (size_t j = k + 1; j < n && next < 0; ++j) next = strong[j];
      const int left = prev < 0 ? embed : prev;
      const int right = next < 0 ? embed : next;
      const int dir = (left == right) ? left : embed;
      levels[k] = (dir == 1) ? 1 : (base_rtl ? 2 : 0);
    }
  }
  const int max_level = base_rtl ? 2 : 1;
  for (int lev = max_level; lev >= 1; --lev) {
    size_t k = 0;
    while (k < n) {
      if (levels[k] >= lev) {
        size_t e = k;
        while (e + 1 < n && levels[e + 1] >= lev) ++e;
        size_t a = k;
        size_t b = e;
        while (a < b) {
          std::swap(cells[a], cells[b]);
          ++a;
          --b;
        }
        k = e + 1;
      } else {
        ++k;
      }
    }
  }
  int col = 0;
  for (CellGlyph& g : cells) {
    g.col = col;
    col += std::max(1, cells_of(g.text));
  }
  PageLine rebuilt;
  glyphs_to_line(std::move(cells), rebuilt);
  runs = std::move(rebuilt.runs);
}

void place_run_at(PageLine& line, int col, const PageRun& run) {
  if (run.text.empty()) return;
  if (col < 0) col = 0;
  const int run_w = cells_of(run.text);
  const int keep_after = col + run_w;
  PageLine out;
  int out_col = 0;
  // Remember the background behind each target cell so gaps we synthesise
  // preserve it instead of punching holes in the underlying paint.
  int old_cols = 0;
  for (const PageRun& r : line.runs) old_cols += cells_of(r.text);
  std::vector<term::Color> old_bg(static_cast<size_t>(std::max(0, old_cols)), term::Color{-1});
  {
    int c = 0;
    for (const PageRun& r : line.runs) {
      const int w = cells_of(r.text);
      for (int k = 0; k < w && c + k < old_cols; ++k) old_bg[static_cast<size_t>(c + k)] = r.style.bg;
      c += w;
    }
  }
  auto add_pad = [&](int count) {
    while (count > 0) {
      const term::Color bg = out_col < old_cols ? old_bg[static_cast<size_t>(out_col)] : term::Color{-1};
      int len = 1;
      while (len < count && out_col + len < old_cols &&
             old_bg[static_cast<size_t>(out_col + len)].v == bg.v) {
        ++len;
      }
      PageRun pad;
      pad.text.assign(static_cast<size_t>(len), ' ');
      pad.style.bg = bg;
      add_run_pl(out, pad);
      out_col += len;
      count -= len;
    }
  };
  // Keep the part of every run that ends at or before col.
  int rstart = 0;
  for (const PageRun& r : line.runs) {
    if (r.text.empty()) continue;
    size_t i = 0;
    int c = rstart;
    std::string text;
    int first_col = -1;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int gw = std::max(1, term::char_width(cp));
      if (c + gw > col) break;
      if (first_col < 0) first_col = c;
      text.append(r.text.substr(s0, i - s0));
      c += gw;
    }
    if (!text.empty()) {
      if (first_col > out_col) add_pad(first_col - out_col);
      PageRun nr = r;
      nr.text = std::move(text);
      add_run_pl(out, nr);
      out_col = c;
    }
    size_t k = 0;
    while (k < r.text.size()) {
      const char32_t cp = term::next_cp(r.text, k);
      rstart += std::max(1, term::char_width(cp));
    }
    if (rstart >= col) break;
  }
  if (out_col < col) add_pad(col - out_col);
  add_run_pl(out, run);
  // Zero-width marks do not consume cells, so use the cell width here; a
  // following glyph that starts at the next cell must stay after the run.
  out_col = keep_after;
  // Keep glyphs that start after the overwritten range.
  rstart = 0;
  for (const PageRun& r : line.runs) {
    if (r.text.empty()) continue;
    size_t i = 0;
    int c = rstart;
    std::string text;
    int first_col = -1;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int gw = std::max(1, term::char_width(cp));
      if (c >= keep_after && c >= out_col) {
        if (first_col < 0) first_col = c;
        text.append(r.text.substr(s0, i - s0));
      }
      c += gw;
    }
    if (!text.empty()) {
      if (first_col > out_col) add_pad(first_col - out_col);
      PageRun nr = r;
      nr.text = std::move(text);
      add_run_pl(out, nr);
      out_col = c;
    }
    rstart = c;
  }
  line = std::move(out);
}

void clip_line_cells(PageLine& line, int max_cells, bool ellipsis) {
  if (max_cells < 0) max_cells = 0;
  const int total = line_cells_used(line);
  if (total <= max_cells) return;
  const int keep = ellipsis ? std::max(0, max_cells - 1) : max_cells;
  PageLine out;
  int w = 0;
  for (const PageRun& r : line.runs) {
    std::string text;
    size_t i = 0;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int cw = std::max(1, term::char_width(cp));
      if (w + cw > keep) break;
      text.append(r.text.substr(s0, i - s0));
      w += cw;
    }
    if (!text.empty()) {
      PageRun nr = r;
      nr.text = text;
      add_run_pl(out, nr);
    }
    if (w >= keep) break;
  }
  if (ellipsis && max_cells >= 1) {
    PageRun el;
    el.text = "\xE2\x80\xA6";  // U+2026 horizontal ellipsis
    if (!out.runs.empty()) el.style = out.runs.back().style;
    add_run_pl(out, el);
  }
  line = std::move(out);
}

struct RoundedGeom {
  bool active = false;
  double rx[4] = {0.0, 0.0, 0.0, 0.0};  // TL, TR, BR, BL in cells
  double ry[4] = {0.0, 0.0, 0.0, 0.0};  // TL, TR, BR, BL in rows
  bool corner_rounded(int i) const { return rx[i] > 0.0 && ry[i] > 0.0; }
};

RoundedGeom make_clamped_rounded(const double in_rx[4], const double in_ry[4], double w, double h) {
  RoundedGeom g;
  if (!(w > 0.0) || !(h > 0.0)) return g;
  double rx[4], ry[4];
  for (int i = 0; i < 4; ++i) {
    rx[i] = std::isfinite(in_rx[i]) ? std::max(0.0, in_rx[i]) : 0.0;
    ry[i] = std::isfinite(in_ry[i]) ? std::max(0.0, in_ry[i]) : 0.0;
  }
  double f = 1.0;
  auto limit = [&](double sum, double side) {
    if (sum > 0.0) f = std::min(f, side / sum);
  };
  limit(rx[0] + rx[1], w);
  limit(rx[3] + rx[2], w);
  limit(ry[0] + ry[3], h);
  limit(ry[1] + ry[2], h);
  if (f < 0.0) f = 0.0;
  for (int i = 0; i < 4; ++i) {
    g.rx[i] = rx[i] * f;
    g.ry[i] = ry[i] * f;
    if (g.rx[i] > 0.0 && g.ry[i] > 0.0) g.active = true;
  }
  return g;
}

RoundedGeom make_rounded_geom(const ComputedStyle& st, int total_w, int box_h) {
  double rx[4], ry[4];
  for (int i = 0; i < 4; ++i) {
    const CornerRadius& c = st.border_radius[static_cast<size_t>(i)];
    rx[i] = c.x.percent ? c.x.value * 0.01 * static_cast<double>(total_w) : c.x.value / 8.0;
    ry[i] = c.y.percent ? c.y.value * 0.01 * static_cast<double>(box_h) : c.y.value / 16.0;
  }
  return make_clamped_rounded(rx, ry, static_cast<double>(total_w), static_cast<double>(box_h));
}

RoundedGeom make_expanded_rounded_geom(const RoundedGeom& base, double add_x, double add_y, int w, int h) {
  RoundedGeom g;
  if (!base.active) return g;
  double rx[4], ry[4];
  for (int i = 0; i < 4; ++i) {
    rx[i] = base.rx[i] + add_x;
    ry[i] = base.ry[i] + add_y;
  }
  g = make_clamped_rounded(rx, ry, static_cast<double>(w), static_cast<double>(h));
  return g;
}

bool style_has_border_radius(const ComputedStyle& st) {
  for (const CornerRadius& c : st.border_radius) {
    if (c.x.value > 0.0 || c.y.value > 0.0) return true;
  }
  return false;
}

bool rounded_contains(const RoundedGeom& g, double cx, double cy, double w, double h) {
  if (!g.active) return true;
  if (cx < 0.0 || cx > w || cy < 0.0 || cy > h) return false;
  const double eps = 1e-9;
  if (g.corner_rounded(0) && cx < g.rx[0] && cy < g.ry[0]) {
    const double dx = (cx - g.rx[0]) / g.rx[0];
    const double dy = (cy - g.ry[0]) / g.ry[0];
    if (dx * dx + dy * dy > 1.0 + eps) return false;
  }
  if (g.corner_rounded(1) && cx > w - g.rx[1] && cy < g.ry[1]) {
    const double dx = (cx - (w - g.rx[1])) / g.rx[1];
    const double dy = (cy - g.ry[1]) / g.ry[1];
    if (dx * dx + dy * dy > 1.0 + eps) return false;
  }
  if (g.corner_rounded(2) && cx > w - g.rx[2] && cy > h - g.ry[2]) {
    const double dx = (cx - (w - g.rx[2])) / g.rx[2];
    const double dy = (cy - (h - g.ry[2])) / g.ry[2];
    if (dx * dx + dy * dy > 1.0 + eps) return false;
  }
  if (g.corner_rounded(3) && cx < g.rx[3] && cy > h - g.ry[3]) {
    const double dx = (cx - g.rx[3]) / g.rx[3];
    const double dy = (cy - (h - g.ry[3])) / g.ry[3];
    if (dx * dx + dy * dy > 1.0 + eps) return false;
  }
  return true;
}

// Sub-cell coverage mask for a cell crossing a rounded corner. Samples a
// 4x4 grid inside the cell and picks a Unicode quadrant/half block glyph so
// the corner keeps fractional coverage instead of disappearing per cell.
char32_t rounded_subcell_glyph(const RoundedGeom& g, int col, int y, int total_w, int box_h) {
  bool quad[4] = {false, false, false, false};  // TL, TR, BL, BR
  int inside_count = 0;
  for (int sy = 0; sy < 4; ++sy) {
    for (int sx = 0; sx < 4; ++sx) {
      const double cx = static_cast<double>(col) + (static_cast<double>(sx) + 0.5) / 4.0;
      const double cy = static_cast<double>(y) + (static_cast<double>(sy) + 0.5) / 4.0;
      if (!rounded_contains(g, cx, cy, static_cast<double>(total_w), static_cast<double>(box_h))) continue;
      ++inside_count;
      const int q = (sy < 2 ? 0 : 2) + (sx < 2 ? 0 : 1);
      quad[q] = true;
    }
  }
  if (inside_count == 0 || inside_count >= 16) return U' ';
  const int mask = (quad[0] ? 1 : 0) | (quad[1] ? 2 : 0) | (quad[2] ? 4 : 0) | (quad[3] ? 8 : 0);
  switch (mask) {
    case 0: return U' ';
    case 1: return U'\x2598';   // quadrant upper left
    case 2: return U'\x259D';   // quadrant upper right
    case 4: return U'\x2596';   // quadrant lower left
    case 8: return U'\x2597';   // quadrant lower right
    case 3: return U'\x2580';   // upper half
    case 12: return U'\x2584';  // lower half
    case 5: return U'\x258C';   // left half
    case 10: return U'\x2590';  // right half
    case 9: return U'\x259A';   // UL + LR
    case 6: return U'\x259E';   // UR + BL
    case 7: return U'\x259B';   // missing LR
    case 11: return U'\x259C';  // missing LL
    case 13: return U'\x2599';  // missing UR
    case 14: return U'\x259F';  // missing UL
    case 15: return U'\x2588';  // full block
    default: return U' ';
  }
}

void apply_rounded_clip_to_line(PageLine& line, int y, const RoundedGeom& g, int total_w, int box_h) {
  if (!g.active) return;
  PageLine out;
  int col = 0;
  for (const PageRun& r : line.runs) {
    if (r.text.empty()) continue;
    size_t i = 0;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int gw = std::max(1, term::char_width(cp));
      bool inside = rounded_contains(g, col + 0.5, y + 0.5, static_cast<double>(total_w),
                                     static_cast<double>(box_h));
      if (gw > 1) {
        inside = inside && rounded_contains(g, col + gw - 0.5, y + 0.5, static_cast<double>(total_w),
                                            static_cast<double>(box_h));
      }
      if (inside) {
        PageRun nr = r;
        nr.text = r.text.substr(s0, i - s0);
        add_run_pl(out, nr);
      } else {
        // Fractional rounded corners keep sub-cell background coverage as a
        // block glyph in the foreground colour (the cell background stays
        // default so text/graphics behind keep showing through).
        const char32_t sub = (gw == 1 && cp == U' ' && r.style.bg.v >= 0 && r.style.fg.v < 0)
                                 ? rounded_subcell_glyph(g, col, y, total_w, box_h)
                                 : U' ';
        PageRun blank;
        if (sub != U' ' && sub != U'\x2588') {
          blank = r;
          blank.style.bg = term::Color{-1};
          blank.style.fg = r.style.bg;
          blank.text.clear();
          term::append_utf8(blank.text, sub);
        } else {
          blank.text.assign(static_cast<size_t>(gw), ' ');
        }
        add_run_pl(out, blank);
      }
      col += gw;
    }
  }
  line = std::move(out);
}

// Flattened SVG path contours in CSS pixels. Used by clip-path: path().
using ClipContour = std::vector<std::pair<double, double>>;
constexpr double kPathPi = 3.14159265358979323846;

static double svg_vec_angle(double ux, double uy, double vx, double vy) {
  const double dot = ux * vx + uy * vy;
  const double len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
  if (len <= 1e-12) return 0.0;
  double a = std::acos(std::clamp(dot / len, -1.0, 1.0));
  if (ux * vy - uy * vx < 0.0) a = -a;
  return a;
}

struct SvgPathReader {
  std::string_view s;
  size_t i = 0;

  void skip() {
    while (i < s.size() && (is_space(s[i]) || s[i] == ',')) ++i;
  }
  bool eof() {
    skip();
    return i >= s.size();
  }
  bool has_number() {
    skip();
    if (i >= s.size()) return false;
    const char c = s[i];
    return (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
  }
  bool read_number(double& out) {
    skip();
    if (i >= s.size()) return false;
    const size_t start = i;
    if (s[i] == '+' || s[i] == '-') ++i;
    bool digits = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      digits = true;
      ++i;
    }
    if (i < s.size() && s[i] == '.') {
      ++i;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        digits = true;
        ++i;
      }
    }
    if (!digits) {
      i = start;
      return false;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      size_t save = i++;
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) ++i;
      bool edigits = false;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
        edigits = true;
        ++i;
      }
      if (!edigits) i = save;
    }
    char buf[64];
    const size_t n = i - start;
    if (n >= sizeof(buf)) return false;
    std::memcpy(buf, s.data() + start, n);
    buf[n] = '\0';
    char* end = nullptr;
    out = std::strtod(buf, &end);
    if (end == buf || !std::isfinite(out)) {
      i = start;
      return false;
    }
    return true;
  }
};

static void svg_flatten_cubic(ClipContour& out, double x0, double y0, double x1, double y1,
                              double x2, double y2, double x3, double y3) {
  const double d = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1) +
                   std::hypot(x3 - x2, y3 - y2);
  const int n = std::clamp(static_cast<int>(std::ceil(d / 3.0)), 4, 96);
  for (int k = 1; k <= n; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(n);
    const double u = 1.0 - t;
    const double x = u * u * u * x0 + 3.0 * u * u * t * x1 + 3.0 * u * t * t * x2 + t * t * t * x3;
    const double y = u * u * u * y0 + 3.0 * u * u * t * y1 + 3.0 * u * t * t * y2 + t * t * t * y3;
    out.emplace_back(x, y);
  }
}

static void svg_flatten_quad(ClipContour& out, double x0, double y0, double x1, double y1, double x2, double y2) {
  const double d = std::hypot(x1 - x0, y1 - y0) + std::hypot(x2 - x1, y2 - y1);
  const int n = std::clamp(static_cast<int>(std::ceil(d / 3.0)), 4, 96);
  for (int k = 1; k <= n; ++k) {
    const double t = static_cast<double>(k) / static_cast<double>(n);
    const double u = 1.0 - t;
    out.emplace_back(u * u * x0 + 2.0 * u * t * x1 + t * t * x2,
                     u * u * y0 + 2.0 * u * t * y1 + t * t * y2);
  }
}

static void svg_flatten_arc(ClipContour& out, double x1, double y1, double rx, double ry,
                            double phi_deg, bool large_arc, bool sweep, double x2, double y2) {
  rx = std::fabs(rx);
  ry = std::fabs(ry);
  if (rx <= 1e-9 || ry <= 1e-9 || (std::fabs(x1 - x2) <= 1e-12 && std::fabs(y1 - y2) <= 1e-12)) {
    out.emplace_back(x2, y2);
    return;
  }
  const double phi = phi_deg * kPathPi / 180.0;
  const double cp = std::cos(phi);
  const double sp = std::sin(phi);
  const double dx = (x1 - x2) * 0.5;
  const double dy = (y1 - y2) * 0.5;
  const double xp = cp * dx + sp * dy;
  const double yp = -sp * dx + cp * dy;
  const double lambda = (xp * xp) / (rx * rx) + (yp * yp) / (ry * ry);
  if (lambda > 1.0) {
    const double s = std::sqrt(lambda);
    rx *= s;
    ry *= s;
  }
  const double rx2 = rx * rx, ry2 = ry * ry;
  const double num = rx2 * ry2 - rx2 * yp * yp - ry2 * xp * xp;
  const double den = rx2 * yp * yp + ry2 * xp * xp;
  const double coef = (den > 1e-12 ? std::sqrt(std::max(0.0, num / den)) : 0.0) *
                      ((large_arc != sweep) ? 1.0 : -1.0);
  const double cxp = coef * (rx * yp / ry);
  const double cyp = coef * (-ry * xp / rx);
  const double cx = cp * cxp - sp * cyp + (x1 + x2) * 0.5;
  const double cy = sp * cxp + cp * cyp + (y1 + y2) * 0.5;
  const double ux = (xp - cxp) / rx;
  const double uy = (yp - cyp) / ry;
  const double vx = (-xp - cxp) / rx;
  const double vy = (-yp - cyp) / ry;
  const double theta1 = svg_vec_angle(1.0, 0.0, ux, uy);
  double delta = svg_vec_angle(ux, uy, vx, vy);
  if (!sweep && delta > 0.0) delta -= 2.0 * kPathPi;
  if (sweep && delta < 0.0) delta += 2.0 * kPathPi;
  const int n = std::clamp(static_cast<int>(std::ceil(std::fabs(delta) * std::max(rx, ry) / 2.0)), 4, 96);
  for (int k = 1; k <= n; ++k) {
    const double a = theta1 + delta * static_cast<double>(k) / static_cast<double>(n);
    const double ex = rx * std::cos(a);
    const double ey = ry * std::sin(a);
    out.emplace_back(cp * ex - sp * ey + cx, sp * ex + cp * ey + cy);
  }
}

// Parses SVG path data into closed-fill contours. Open subpaths are implicitly
// closed by the fill rule when tested. Returns false on malformed data.
static bool parse_svg_path_contours(std::string_view data, std::vector<ClipContour>& contours) {
  contours.clear();
  constexpr size_t kMaxClipContours = 64;
  constexpr size_t kMaxClipPoints = 1024;
  size_t total_points = 0;
  SvgPathReader r{data, 0};
  ClipContour cur;
  double cx = 0.0, cy = 0.0, sx = 0.0, sy = 0.0;
  double last_c2x = 0.0, last_c2y = 0.0;
  double last_qx = 0.0, last_qy = 0.0;
  char prev = 0;
  char cmd = 0;
  int commands = 0;
  auto flush_contour = [&]() -> bool {
    if (cur.size() >= 2) {
      if (contours.size() >= kMaxClipContours) return false;
      contours.push_back(std::move(cur));
    }
    cur.clear();
    return true;
  };
  auto add_point = [&](double x, double y) -> bool {
    if (++total_points > kMaxClipPoints) return false;
    cur.emplace_back(x, y);
    return true;
  };
  auto ensure_contour = [&]() -> bool {
    if (cur.empty()) return add_point(cx, cy);
    return true;
  };
  auto repeated = [&]() { return r.has_number(); };
  while (!r.eof()) {
    if (++commands > 10000 || contours.size() >= kMaxClipContours) return false;
    r.skip();
    if (r.eof()) break;
    const char ch = r.s[r.i];
    if ((ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z')) {
      cmd = ch;
      ++r.i;
    } else if (cmd == 0) {
      return false;
    }
    const bool rel = cmd >= 'a' && cmd <= 'z';
    const char up = rel ? static_cast<char>(cmd - 'a' + 'A') : cmd;
    if (up == 'Z') {
      if (!flush_contour()) return false;
      cx = sx;
      cy = sy;
      prev = 'Z';
      continue;
    }
    if (up == 'M') {
      double x = 0.0, y = 0.0;
      if (!r.read_number(x) || !r.read_number(y)) return false;
      if (!flush_contour()) return false;
      cx = rel ? cx + x : x;
      cy = rel ? cy + y : y;
      sx = cx;
      sy = cy;
      if (!add_point(cx, cy)) return false;
      prev = up;
      cmd = rel ? 'l' : 'L';
      while (repeated()) {
        double lx = 0.0, ly = 0.0;
        if (!r.read_number(lx) || !r.read_number(ly)) return false;
        cx = rel ? cx + lx : lx;
        cy = rel ? cy + ly : ly;
        if (!add_point(cx, cy)) return false;
        prev = 'L';
      }
      continue;
    }
    if (up == 'L' || up == 'H' || up == 'V' || up == 'C' || up == 'S' || up == 'Q' || up == 'T' || up == 'A') {
      int groups = 0;
      do {
        if (!ensure_contour()) return false;
        if (up == 'L') {
          double x = 0.0, y = 0.0;
          if (!r.read_number(x) || !r.read_number(y)) return false;
          cx = rel ? cx + x : x;
          cy = rel ? cy + y : y;
          if (!add_point(cx, cy)) return false;
        } else if (up == 'H') {
          double x = 0.0;
          if (!r.read_number(x)) return false;
          cx = rel ? cx + x : x;
          if (!add_point(cx, cy)) return false;
        } else if (up == 'V') {
          double y = 0.0;
          if (!r.read_number(y)) return false;
          cy = rel ? cy + y : y;
          if (!add_point(cx, cy)) return false;
        } else if (up == 'C' || up == 'S') {
          double c1x = 0.0, c1y = 0.0, c2x = 0.0, c2y = 0.0, x = 0.0, y = 0.0;
          if (up == 'C') {
            if (!r.read_number(c1x) || !r.read_number(c1y)) return false;
            c1x = rel ? cx + c1x : c1x;
            c1y = rel ? cy + c1y : c1y;
          } else {
            if (prev == 'C' || prev == 'S') {
              c1x = 2.0 * cx - last_c2x;
              c1y = 2.0 * cy - last_c2y;
            } else {
              c1x = cx;
              c1y = cy;
            }
          }
          if (!r.read_number(c2x) || !r.read_number(c2y) || !r.read_number(x) || !r.read_number(y)) return false;
          c2x = rel ? cx + c2x : c2x;
          c2y = rel ? cy + c2y : c2y;
          x = rel ? cx + x : x;
          y = rel ? cy + y : y;
          const size_t before = cur.size();
          svg_flatten_cubic(cur, cx, cy, c1x, c1y, c2x, c2y, x, y);
          total_points += cur.size() - before;
          if (total_points > kMaxClipPoints) return false;
          last_c2x = c2x;
          last_c2y = c2y;
          cx = x;
          cy = y;
        } else if (up == 'Q' || up == 'T') {
          double qx = 0.0, qy = 0.0, x = 0.0, y = 0.0;
          if (up == 'Q') {
            if (!r.read_number(qx) || !r.read_number(qy)) return false;
            qx = rel ? cx + qx : qx;
            qy = rel ? cy + qy : qy;
          } else {
            if (prev == 'Q' || prev == 'T') {
              qx = 2.0 * cx - last_qx;
              qy = 2.0 * cy - last_qy;
            } else {
              qx = cx;
              qy = cy;
            }
          }
          if (!r.read_number(x) || !r.read_number(y)) return false;
          x = rel ? cx + x : x;
          y = rel ? cy + y : y;
          const size_t before = cur.size();
          svg_flatten_quad(cur, cx, cy, qx, qy, x, y);
          total_points += cur.size() - before;
          if (total_points > kMaxClipPoints) return false;
          last_qx = qx;
          last_qy = qy;
          cx = x;
          cy = y;
        } else if (up == 'A') {
          double rx = 0.0, ry = 0.0, rot = 0.0, large = 0.0, sweep = 0.0, x = 0.0, y = 0.0;
          if (!r.read_number(rx) || !r.read_number(ry) || !r.read_number(rot) ||
              !r.read_number(large) || !r.read_number(sweep) ||
              !r.read_number(x) || !r.read_number(y)) return false;
          x = rel ? cx + x : x;
          y = rel ? cy + y : y;
          const size_t before = cur.size();
          svg_flatten_arc(cur, cx, cy, rx, ry, rot, large != 0.0, sweep != 0.0, x, y);
          total_points += cur.size() - before;
          if (total_points > kMaxClipPoints) return false;
          cx = x;
          cy = y;
        }
        prev = up;
        ++groups;
      } while (repeated());
      if (groups == 0) return false;
      continue;
    }
    return false;
  }
  if (!flush_contour()) return false;
  return !contours.empty();
}

static void clip_accumulate_contour(const ClipContour& pts, double px, double py, int& winding, bool& even) {
  const size_t n = pts.size();
  if (n < 3) return;
  for (size_t i = 0; i < n; ++i) {
    const auto& a = pts[i];
    const auto& c = pts[(i + 1) % n];
    const double cross = (c.first - a.first) * (py - a.second) - (px - a.first) * (c.second - a.second);
    if (a.second <= py) {
      if (c.second > py && cross > 0.0) ++winding;
    } else {
      if (c.second <= py && cross < 0.0) --winding;
    }
    if ((a.second > py) != (c.second > py)) {
      const double xint = a.first + (py - a.second) * (c.first - a.first) / (c.second - a.second);
      if (px < xint) even = !even;
    }
  }
}

struct ClipTester {
  bool enabled = false;
  ClipPathKind kind = ClipPathKind::None;
  double bx = 0.0, by = 0.0, bw = 0.0, bh = 0.0;
  double l = 0.0, t = 0.0, r = 0.0, b = 0.0;
  double cx = 0.0, cy = 0.0, rx = 0.0, ry = 0.0;
  ClipFillRule rule = ClipFillRule::NonZero;
  bool round = false;
  double rrx = 0.0, rry = 0.0;
  std::vector<std::pair<double, double>> pts;
  std::vector<ClipContour> contours;
  bool has_bounds = false;
  double min_x = 0.0, min_y = 0.0, max_x = 0.0, max_y = 0.0;

  void include_bounds(double x, double y) {
    if (!has_bounds) {
      has_bounds = true;
      min_x = max_x = x;
      min_y = max_y = y;
      return;
    }
    min_x = std::min(min_x, x);
    max_x = std::max(max_x, x);
    min_y = std::min(min_y, y);
    max_y = std::max(max_y, y);
  }

  bool contains(double px, double py) const {
    if (!enabled) return true;
    switch (kind) {
      case ClipPathKind::Inset:
      case ClipPathKind::Rect:
      case ClipPathKind::Xywh:
      case ClipPathKind::Box:
        if (!(px >= l && px < r && py >= t && py < b)) return false;
        if (round && rrx > 0.0 && rry > 0.0) {
          const double qx = px < l + rrx ? (l + rrx - px) / rrx : (px > r - rrx ? (px - (r - rrx)) / rrx : 0.0);
          const double qy = py < t + rry ? (t + rry - py) / rry : (py > b - rry ? (py - (b - rry)) / rry : 0.0);
          if (qx > 0.0 && qy > 0.0 && qx * qx + qy * qy > 1.0) return false;
        }
        return true;
      case ClipPathKind::Circle:
      case ClipPathKind::Ellipse: {
        if (!(rx > 0.0) || !(ry > 0.0)) return false;
        const double dx = (px - cx) / rx;
        const double dy = (py - cy) / ry;
        return dx * dx + dy * dy <= 1.0;
      }
      case ClipPathKind::Polygon:
      case ClipPathKind::Path:
      case ClipPathKind::Shape: {
        if (has_bounds && (px < min_x || px > max_x || py < min_y || py > max_y)) return false;
        int winding = 0;
        bool even = false;
        if (kind == ClipPathKind::Polygon) {
          if (pts.size() < 3) return false;
          clip_accumulate_contour(pts, px, py, winding, even);
        } else {
          for (const ClipContour& c : contours) clip_accumulate_contour(c, px, py, winding, even);
        }
        return rule == ClipFillRule::EvenOdd ? even : winding != 0;
      }
      case ClipPathKind::None:
      default:
        return true;
    }
  }
};

double clip_len_x(const ClipLength& l, double ref_w) {
  return l.percent ? l.value * 0.01 * ref_w : l.value / 8.0;
}

double clip_len_y(const ClipLength& l, double ref_h) {
  return l.percent ? l.value * 0.01 * ref_h : l.value / 16.0;
}

double clip_axis_pos(const ClipPositionAxis& ax, double ref_extent, bool vertical) {
  double off = 0.0;
  if (ax.has_offset) {
    off = vertical ? clip_len_y(ax.offset, ref_extent) : clip_len_x(ax.offset, ref_extent);
    if (ax.subtract) off = -off;
  }
  return ax.anchor * ref_extent + off;
}

ClipTester make_clip_tester(const ComputedStyle& st, int total_w, int box_h, int content_w, int content_rows) {
  ClipTester ct;
  const ClipShape& sh = st.clip_path;
  if (sh.kind == ClipPathKind::None) return ct;
  const bool bl = st.border_left.visible();
  const bool br = st.border_right.visible();
  const bool bt = st.border_top.visible();
  const bool bb = st.border_bottom.visible();
  double x0 = 0.0, y0 = 0.0;
  double w = static_cast<double>(std::max(1, total_w));
  double h = static_cast<double>(std::max(1, box_h));
  switch (sh.box) {
    case ClipBox::PaddingBox:
      x0 = bl ? 1.0 : 0.0;
      y0 = bt ? 1.0 : 0.0;
      w = static_cast<double>(std::max(1, total_w - (bl ? 1 : 0) - (br ? 1 : 0)));
      h = static_cast<double>(std::max(1, box_h - (bt ? 1 : 0) - (bb ? 1 : 0)));
      break;
    case ClipBox::ContentBox:
    case ClipBox::FillBox:
      x0 = static_cast<double>((bl ? 1 : 0) + std::max(0, st.padding_left));
      y0 = static_cast<double>((bt ? 1 : 0) + std::max(0, st.padding_top));
      w = static_cast<double>(std::max(1, content_w));
      h = static_cast<double>(std::max(1, content_rows));
      break;
    case ClipBox::MarginBox:
      x0 = static_cast<double>(-st.margin_left);
      y0 = static_cast<double>(-st.margin_before);
      w = static_cast<double>(std::max(1, total_w + st.margin_left + std::max(0, st.margin_right)));
      h = static_cast<double>(std::max(1, box_h + st.margin_before + std::max(0, st.margin_after)));
      break;
    case ClipBox::StrokeBox:
    case ClipBox::ViewBox:
    case ClipBox::BorderBox:
    default:
      break;
  }
  ct.enabled = true;
  ct.kind = sh.kind;
  ct.bx = x0;
  ct.by = y0;
  ct.bw = w;
  ct.bh = h;
  ct.rule = sh.has_fill_rule ? sh.fill_rule : st.clip_rule;
  switch (sh.kind) {
    case ClipPathKind::Inset: {
      const double top = clip_len_y(sh.inset[0], h);
      const double right = clip_len_x(sh.inset[1], w);
      const double bottom = clip_len_y(sh.inset[2], h);
      const double left = clip_len_x(sh.inset[3], w);
      ct.l = x0 + left;
      ct.t = y0 + top;
      ct.r = x0 + w - right;
      ct.b = y0 + h - bottom;
      break;
    }
    case ClipPathKind::Rect: {
      auto edge = [&](int idx, bool vertical, bool is_far) -> double {
        const ClipLength& e = sh.rect_edges[static_cast<size_t>(idx)];
        if (e.is_auto) return is_far ? (vertical ? y0 + h : x0 + w) : (vertical ? y0 : x0);
        return vertical ? y0 + clip_len_y(e, h) : x0 + clip_len_x(e, w);
      };
      ct.t = edge(0, true, false);
      ct.r = edge(1, false, true);
      ct.b = edge(2, true, true);
      ct.l = edge(3, false, false);
      break;
    }
    case ClipPathKind::Xywh: {
      const double x = x0 + clip_len_x(sh.x, w);
      const double y = y0 + clip_len_y(sh.y, h);
      ct.l = x;
      ct.t = y;
      ct.r = x + clip_len_x(sh.w, w);
      ct.b = y + clip_len_y(sh.h, h);
      break;
    }
    case ClipPathKind::Box:
      ct.l = x0;
      ct.t = y0;
      ct.r = x0 + w;
      ct.b = y0 + h;
      break;
    case ClipPathKind::Circle:
    case ClipPathKind::Ellipse: {
      ct.cx = x0 + clip_axis_pos(sh.position.x, w, false);
      ct.cy = y0 + clip_axis_pos(sh.position.y, h, true);
      const double side_x_min = std::min(ct.cx - x0, x0 + w - ct.cx);
      const double side_x_max = std::max(ct.cx - x0, x0 + w - ct.cx);
      const double side_y_min = std::min(ct.cy - y0, y0 + h - ct.cy);
      const double side_y_max = std::max(ct.cy - y0, y0 + h - ct.cy);
      auto rad_x = [&](const ClipRadius& rr) -> double {
        if (rr.kind == ClipRadiusKind::ClosestSide) return std::max(0.0, side_x_min);
        if (rr.kind == ClipRadiusKind::FarthestSide) return std::max(0.0, side_x_max);
        if (rr.length.percent) return rr.length.value * 0.01 * w;
        return rr.length.value / 8.0;
      };
      auto rad_y = [&](const ClipRadius& rr) -> double {
        if (rr.kind == ClipRadiusKind::ClosestSide) return std::max(0.0, side_y_min);
        if (rr.kind == ClipRadiusKind::FarthestSide) return std::max(0.0, side_y_max);
        if (rr.length.percent) return rr.length.value * 0.01 * h;
        return rr.length.value / 16.0;
      };
      if (sh.kind == ClipPathKind::Circle) {
        const ClipRadius& rr = sh.radius_x;
        if (rr.kind == ClipRadiusKind::Length && rr.length.percent) {
          const double rad = rr.length.value * 0.01 * std::sqrt(w * w + h * h) / std::sqrt(2.0);
          ct.rx = ct.ry = rad;
        } else if (rr.kind == ClipRadiusKind::ClosestSide) {
          ct.rx = ct.ry = std::max(0.0, std::min(side_x_min, side_y_min));
        } else if (rr.kind == ClipRadiusKind::FarthestSide) {
          ct.rx = ct.ry = std::max(0.0, std::max(side_x_max, side_y_max));
        } else {
          ct.rx = rad_x(rr);
          ct.ry = rad_y(rr);
        }
      } else {
        ct.rx = rad_x(sh.radius_x);
        ct.ry = rad_y(sh.radius_y);
      }
      break;
    }
    case ClipPathKind::Polygon: {
      ct.pts.reserve(sh.points.size());
      for (const ClipPoint& p : sh.points) {
        const double px = x0 + clip_len_x(p.x, w), py = y0 + clip_len_y(p.y, h);
        ct.pts.emplace_back(px, py);
        ct.include_bounds(px, py);
      }
      break;
    }
    case ClipPathKind::Path:
    case ClipPathKind::Shape: {
      std::vector<ClipContour> parsed;
      if (!parse_svg_path_contours(sh.path_data, parsed)) {
        // Malformed path data stays conservative (no clipping), like an
        // unsupported clip-path value.
        ct.enabled = false;
        return ct;
      }
      ct.contours.reserve(parsed.size());
      for (ClipContour& contour : parsed) {
        ClipContour scaled;
        scaled.reserve(contour.size());
        for (const auto& pt : contour) {
          const double px = x0 + pt.first / 8.0, py = y0 + pt.second / 16.0;
          scaled.emplace_back(px, py);
          ct.include_bounds(px, py);
        }
        ct.contours.push_back(std::move(scaled));
      }
      break;
    }
    default:
      break;
  }
  if (sh.has_round && (sh.kind == ClipPathKind::Inset || sh.kind == ClipPathKind::Rect ||
                       sh.kind == ClipPathKind::Xywh)) {
    ct.round = true;
    ct.rrx = clip_len_x(sh.round, w);
    ct.rry = clip_len_y(sh.has_round_ry ? sh.round_ry : sh.round, h);
    ct.rrx = std::min(ct.rrx, std::max(0.0, (ct.r - ct.l) * 0.5));
    ct.rry = std::min(ct.rry, std::max(0.0, (ct.b - ct.t) * 0.5));
  }
  return ct;
}

void apply_clip_to_line(PageLine& line, int y, const ClipTester& ct) {
  if (!ct.enabled) return;
  PageLine out;
  int col = 0;
  for (const PageRun& r : line.runs) {
    if (r.text.empty()) continue;
    size_t i = 0;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int gw = std::max(1, term::char_width(cp));
      if (ct.contains(static_cast<double>(col) + 0.5, static_cast<double>(y) + 0.5)) {
        PageRun nr = r;
        nr.text = r.text.substr(s0, i - s0);
        add_run_pl(out, nr);
      } else {
        PageRun blank;
        blank.text.assign(static_cast<size_t>(gw), ' ');
        add_run_pl(out, blank);
      }
      col += gw;
    }
  }
  line = std::move(out);
}

// Truncates line so visible text plus U+2026 fits within max_cells, always
// appending the ellipsis when called (used by line-clamp when lines overflow).
void clamp_line_ellipsis(PageLine& line, int max_cells, const term::Style& fallback_style) {
  if (max_cells <= 0) return;
  const int keep = std::max(0, max_cells - 1);
  PageLine out;
  int w = 0;
  for (const PageRun& r : line.runs) {
    std::string text;
    size_t i = 0;
    while (i < r.text.size()) {
      const size_t s0 = i;
      const char32_t cp = term::next_cp(r.text, i);
      const int cw = std::max(1, term::char_width(cp));
      if (w + cw > keep) break;
      text.append(r.text.substr(s0, i - s0));
      w += cw;
    }
    if (!text.empty()) {
      PageRun nr = r;
      nr.text = std::move(text);
      add_run_pl(out, nr);
    }
    if (w >= keep) break;
  }
  while (!out.runs.empty()) {
    PageRun& last = out.runs.back();
    if (last.style.bg.v >= 0) break;
    while (!last.text.empty() && last.text.back() == ' ') last.text.pop_back();
    if (last.text.empty()) out.runs.pop_back();
    else break;
  }
  PageRun el;
  el.text = "\xE2\x80\xA6";  // U+2026 horizontal ellipsis
  el.style = !out.runs.empty() ? out.runs.back().style : fallback_style;
  add_run_pl(out, el);
  line = std::move(out);
}

// Truncates or pads s to exactly want display cells.
std::string fit_cells(std::string_view s, int want) {
  std::string out;
  int w = 0;
  size_t i = 0;
  while (i < s.size()) {
    const size_t start = i;
    const char32_t cp = term::next_cp(s, i);
    const int cw = term::char_width(cp);
    if (cw <= 0) continue;
    if (w + cw > want) break;
    out.append(s.substr(start, i - start));
    w += cw;
  }
  if (w < want) out.append(static_cast<size_t>(want - w), ' ');
  return out;
}

struct InlineItem {
  enum class Kind { Text, Atom, Break, Leader };
  Kind kind = Kind::Text;
  std::string text;
  term::Style st;
  int link = -1;
  int control = -1;
  bool widget = false;
  bool field = false;
  bool caret = false;
  const Node* node = nullptr;
  std::vector<TextShadowPaint> text_shadows;
};

struct PendingSpace {
  bool active = false;
  int width = 1;
  term::Style st;
  std::vector<TextShadowPaint> text_shadows;
  int link = -1;
  int control = -1;
  bool widget = false;
  bool field = false;
  const Node* node = nullptr;
};

// The inline formatting context of the block currently being laid out. base is
// the column (within the current line sink) where content starts and avail is
// the width available from that column.
struct Flow {
  int base = 0;
  int avail = 80;
  TextAlign align = TextAlign::Left;
  int first_indent = 0;
  int line_height = 1;
  bool nowrap = false;
  bool pre_space = false;
  bool break_anywhere = false;
  int word_spacing = 0;
  bool rtl = false;
  term::Color bg{-1};
  TextAlignLast align_last = TextAlignLast::Auto;
  TextJustify text_justify = TextJustify::Auto;
  TextWrap text_wrap = TextWrap::Wrap;
};

struct Row {
  std::vector<const Node*> cells;
  std::vector<ComputedStyle> styles;
};

struct FloatRect {
  int top = 0;
  int bottom = 0;
  int left = 0;
  int right = 0;
  bool left_side = true;
};

struct FloatLayer {
  int y = 0;
  int x = 0;
  int z = 0;
  std::vector<PageLine> lines;
};

struct BfcCtx {
  std::vector<FloatRect> floats;
  std::vector<FloatLayer> layers;
};

struct LayoutScope {
  BfcCtx* bfc = nullptr;
  int base_y = 0;
  int x_off = 0;
  int scroll_x = 0;
  int scroll_y = 0;
  bool positioned = false;
  int cb_x = 0;
  int cb_y = 0;
  int cb_w = 0;
  int cb_h = -1;
};

static uint64_t style_fp_mix(uint64_t h, uint64_t v) {
  h ^= v;
  return h * 1099511628211ULL;
}

uint64_t style_fingerprint(const ComputedStyle& s) {
  uint64_t h = 1469598103934665603ULL;
  auto add = [&](uint64_t v) { h = style_fp_mix(h, v); };
  auto add_i = [&](int v) { add(static_cast<uint64_t>(static_cast<int64_t>(v))); };
  add(static_cast<uint64_t>(s.display));
  add(s.visible ? 1u : 0u);
  add(s.dim ? 1u : 0u);
  add(s.bold ? 1u : 0u);
  add(s.italic ? 1u : 0u);
  add(s.underline ? 1u : 0u);
  add(s.strike ? 1u : 0u);
  add(s.overline ? 1u : 0u);
  add_i(s.deco_color.v);
  add(s.deco_color_current ? 1u : 0u);
  add(s.deco_color_transparent ? 1u : 0u);
  add(static_cast<uint64_t>(s.deco_style));
  add(static_cast<uint64_t>(s.deco_thickness_kind));
  add(static_cast<uint64_t>(std::llround(s.deco_thickness_px * 100.0)));
  add(s.underline_offset_auto ? 1u : 0u);
  add(static_cast<uint64_t>(std::llround(s.underline_offset_px * 100.0)));
  add(static_cast<uint64_t>(s.deco_skip_ink));
  add_i(s.fg.v);
  add_i(s.bg.v);
  add(static_cast<uint64_t>(s.align));
  add(static_cast<uint64_t>(s.align_last));
  add(static_cast<uint64_t>(s.text_justify));
  add(static_cast<uint64_t>(s.text_wrap));
  add(s.pre_space ? 1u : 0u);
  add(s.pre_line ? 1u : 0u);
  add(s.pre_wrap ? 1u : 0u);
  add(s.nowrap ? 1u : 0u);
  add(s.break_anywhere ? 1u : 0u);
  add(s.word_break_all ? 1u : 0u);
  add(s.overflow_wrap_anywhere ? 1u : 0u);
  add(static_cast<uint64_t>(s.transform));
  add(s.small_caps ? 1u : 0u);
  add_i(s.font_size_px);
  add_i(s.font_level);
  add_i(s.line_height);
  add(s.line_height_px > 0.0 ? static_cast<uint64_t>(std::llround(s.line_height_px * 100.0)) : 0u);
  add_i(s.font_weight);
  for (const std::string& f : s.font_families) {
    for (char ch : f) add(static_cast<unsigned char>(ch));
    add(0x1fu);
  }
  for (char ch : s.font_style) add(static_cast<unsigned char>(ch));
  for (char ch : s.font_stretch) add(static_cast<unsigned char>(ch));
  add(static_cast<uint64_t>(std::llround(s.font_ch_px * 100.0)));
  add(static_cast<uint64_t>(std::llround(s.font_ex_px * 100.0)));
  add(static_cast<uint64_t>(std::llround(s.font_cap_px * 100.0)));
  add(static_cast<uint64_t>(std::llround(s.font_ic_px * 100.0)));
  add(static_cast<uint64_t>(std::llround(s.font_lh_px * 100.0)));
  for (char ch : s.offset_path) add(static_cast<unsigned char>(ch));
  for (char ch : s.offset_distance) add(static_cast<unsigned char>(ch));
  for (char ch : s.offset_rotate) add(static_cast<unsigned char>(ch));
  for (char ch : s.offset_anchor) add(static_cast<unsigned char>(ch));
  for (char ch : s.offset_position) add(static_cast<unsigned char>(ch));
  for (char ch : s.view_transition_name) add(static_cast<unsigned char>(ch));
  for (char ch : s.scroll_timeline_name) add(static_cast<unsigned char>(ch));
  for (char ch : s.scroll_timeline_axis) add(static_cast<unsigned char>(ch));
  for (char ch : s.view_timeline_name) add(static_cast<unsigned char>(ch));
  for (char ch : s.view_timeline_axis) add(static_cast<unsigned char>(ch));
  for (char ch : s.view_timeline_inset) add(static_cast<unsigned char>(ch));
  add_i(s.letter_spacing);
  add_i(s.word_spacing);
  add_i(s.tab_size);
  add_i(s.indent);
  add_i(s.margin_left);
  add_i(s.margin_right);
  add_i(s.padding_left);
  add_i(s.padding_right);
  add_i(s.text_indent);
  add_i(s.margin_before);
  add_i(s.margin_after);
  add_i(s.padding_top);
  add_i(s.padding_bottom);
  add(s.link ? 1u : 0u);
  add(s.list_none ? 1u : 0u);
  add(static_cast<uint64_t>(s.list_type));
  for (char ch : s.list_style_name) add(static_cast<unsigned char>(ch));
  if (s.list_style_inline) {
    for (char ch : serialize_symbols_counter_style(*s.list_style_inline)) add(static_cast<unsigned char>(ch));
  }
  add(s.list_style_explicit ? 1u : 0u);
  add(s.list_position_inside ? 1u : 0u);
  add(s.has_list_image ? 1u : 0u);
  for (char ch : s.list_image_url) add(static_cast<unsigned char>(ch));
  add_i(s.width);
  add_i(s.height);
  add_i(s.min_width);
  add_i(s.max_width);
  add_i(s.min_height);
  add_i(s.max_height);
  add(static_cast<uint64_t>(s.box_sizing));
  add_i(s.aspect_w);
  add_i(s.aspect_h);
  add(static_cast<uint64_t>(s.object_fit));
  auto add_pos_axis = [&](const ObjectPositionAxis& a) {
    add_i(static_cast<int>(std::lround(a.anchor * 1000000.0)));
    add(a.has_offset ? 1u : 0u);
    add(a.subtract ? 1u : 0u);
    for (char ch : a.offset) add(static_cast<unsigned char>(ch));
  };
  add_pos_axis(s.object_position.x);
  add_pos_axis(s.object_position.y);
  auto add_border = [&](const BorderSide& b) {
    add_i(b.width);
    add_i(static_cast<int>(b.style));
    add_i(b.color.v);
    add(b.current_color ? 1u : 0u);
  };
  add_border(s.border_top);
  add_border(s.border_right);
  add_border(s.border_bottom);
  add_border(s.border_left);
  add_border(s.outline);
  add_i(s.outline_offset);
  for (const CornerRadius& cr : s.border_radius) {
    uint64_t xb = 0, yb = 0;
    std::memcpy(&xb, &cr.x.value, sizeof xb);
    std::memcpy(&yb, &cr.y.value, sizeof yb);
    add(xb);
    add(cr.x.percent ? 1u : 0u);
    add(yb);
    add(cr.y.percent ? 1u : 0u);
  }
  add(static_cast<uint64_t>(s.position));
  add_i(s.top);
  add_i(s.right);
  add_i(s.bottom);
  add_i(s.left);
  add(s.has_top ? 1u : 0u);
  add(s.has_right ? 1u : 0u);
  add(s.has_bottom ? 1u : 0u);
  add(s.has_left ? 1u : 0u);
  add(static_cast<uint64_t>(s.float_mode));
  add(static_cast<uint64_t>(s.clear_mode));
  add(static_cast<uint64_t>(s.overflow_x));
  add(static_cast<uint64_t>(s.overflow_y));
  add(static_cast<uint64_t>(s.scroll_snap_axis));
  add(static_cast<uint64_t>(s.scroll_snap_strictness));
  add(static_cast<uint64_t>(s.scroll_snap_align_x));
  add(static_cast<uint64_t>(s.scroll_snap_align_y));
  add(s.scroll_snap_stop_always ? 1u : 0u);
  add(static_cast<uint64_t>(s.overscroll_x));
  add(static_cast<uint64_t>(s.overscroll_y));
  add(static_cast<uint64_t>(s.scrollbar_width));
  add(s.scrollbar_color_auto ? 1u : 0u);
  add_i(s.scrollbar_thumb.v);
  add_i(s.scrollbar_track.v);
  add(static_cast<uint64_t>(s.scrollbar_gutter));
  add(s.scrollbar_gutter_both ? 1u : 0u);
  add(static_cast<uint64_t>(s.scroll_behavior));
  add_i(s.scroll_pad_top); add_i(s.scroll_pad_right); add_i(s.scroll_pad_bottom); add_i(s.scroll_pad_left);
  add_i(s.scroll_margin_top); add_i(s.scroll_margin_right); add_i(s.scroll_margin_bottom); add_i(s.scroll_margin_left);
  add_i(s.line_clamp);
  add(s.clip_hidden ? 1u : 0u);
  add(static_cast<uint64_t>(s.clip_path.kind));
  add(static_cast<uint64_t>(s.clip_path.box));
  add(static_cast<uint64_t>(s.clip_path.fill_rule));
  add(s.clip_path.has_fill_rule ? 1u : 0u);
  add(s.clip_path.has_round ? 1u : 0u);
  add(static_cast<uint64_t>(s.clip_rule));
  auto add_clip_len = [&](const ClipLength& l) {
    uint64_t bits = 0;
    std::memcpy(&bits, &l.value, sizeof bits);
    add(bits);
    add(l.percent ? 1u : 0u);
    add(l.is_auto ? 1u : 0u);
  };
  auto add_clip_double = [&](double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof bits);
    add(bits);
  };
  for (const ClipLength& l : s.clip_path.inset) add_clip_len(l);
  for (const ClipLength& l : s.clip_path.rect_edges) add_clip_len(l);
  add(static_cast<uint64_t>(s.clip_path.radius_x.kind));
  add_clip_len(s.clip_path.radius_x.length);
  add(static_cast<uint64_t>(s.clip_path.radius_y.kind));
  add_clip_len(s.clip_path.radius_y.length);
  add_clip_double(s.clip_path.position.x.anchor);
  add_clip_len(s.clip_path.position.x.offset);
  add(s.clip_path.position.x.has_offset ? 1u : 0u);
  add(s.clip_path.position.x.subtract ? 1u : 0u);
  add_clip_double(s.clip_path.position.y.anchor);
  add_clip_len(s.clip_path.position.y.offset);
  add(s.clip_path.position.y.has_offset ? 1u : 0u);
  add(s.clip_path.position.y.subtract ? 1u : 0u);
  add(s.clip_path.points.size());
  for (const ClipPoint& p : s.clip_path.points) {
    add_clip_len(p.x);
    add_clip_len(p.y);
  }
  add_clip_len(s.clip_path.x);
  add_clip_len(s.clip_path.y);
  add_clip_len(s.clip_path.w);
  add_clip_len(s.clip_path.h);
  add_clip_len(s.clip_path.round);
  add(s.clip_path.path_data.size());
  for (char ch : s.clip_path.path_data) add(static_cast<unsigned char>(ch));
  add(s.has_mask ? 1u : 0u);
  for (char ch : s.mask_url) add(static_cast<unsigned char>(ch));
  add(s.has_bg_image ? 1u : 0u);
  for (char ch : s.bg_image_url) add(static_cast<unsigned char>(ch));
  for (char ch : s.bg_position) add(static_cast<unsigned char>(ch));
  for (char ch : s.bg_size) add(static_cast<unsigned char>(ch));
  add(s.bg_repeat ? 1u : 0u);
  add(s.fg_transparent ? 1u : 0u);
  add(s.border_collapse ? 1u : 0u);
  add_i(s.border_spacing_x);
  add_i(s.border_spacing_y);
  add(s.rtl ? 1u : 0u);
  add(s.own_bg ? 1u : 0u);
  add(s.has_content ? 1u : 0u);
  for (char c : s.content) add(static_cast<unsigned char>(c));
  for (char c : s.content_alt) add(static_cast<unsigned char>(c));
  add(s.string_set.size());
  for (const auto& entry : s.string_set) {
    for (char c : entry.name) add(static_cast<unsigned char>(c));
    add(static_cast<unsigned char>(entry.items.size()));
    for (const auto& ci : entry.items) {
      add(static_cast<unsigned char>(ci.kind));
      for (char c : ci.value) add(static_cast<unsigned char>(c));
      for (char c : ci.separator) add(static_cast<unsigned char>(c));
      for (char c : ci.style) add(static_cast<unsigned char>(c));
      for (char c : ci.mode) add(static_cast<unsigned char>(c));
    }
  }
  add(s.quotes.size());
  for (const auto& q : s.quotes) {
    add(q.size());
    for (char c : q) add(static_cast<unsigned char>(c));
  }
  add(reinterpret_cast<uintptr_t>(s.custom_props.get()));
  add(static_cast<uint64_t>(s.container_type));
  add(s.container_names.size());
  for (const auto& cn : s.container_names) {
    add(cn.size());
    for (char c : cn) add(static_cast<unsigned char>(c));
  }
  add(reinterpret_cast<uintptr_t>(s.query_containers.get()));
  auto add_d = [&](double d) {
    uint64_t bits = 0;
    std::memcpy(&bits, &d, sizeof bits);
    add(bits);
  };
  auto add_timing = [&](const TimingFunction& tf) {
    add(static_cast<uint64_t>(tf.kind));
    add(static_cast<uint64_t>(tf.step_position));
    add_i(tf.steps);
    add_d(tf.x1);
    add_d(tf.y1);
    add_d(tf.x2);
    add_d(tf.y2);
  };
  add(s.animation_names.size());
  for (const auto& an : s.animation_names)
    for (char c : an) add(static_cast<unsigned char>(c));
  add(s.animation_durations.size());
  for (double d : s.animation_durations) add_d(d);
  add(s.animation_timings.size());
  for (const auto& tf : s.animation_timings) add_timing(tf);
  add(s.animation_delays.size());
  for (double d : s.animation_delays) add_d(d);
  add(s.animation_iteration_counts.size());
  for (double d : s.animation_iteration_counts) add_d(d);
  add(s.animation_directions.size());
  for (auto d : s.animation_directions) add(static_cast<uint64_t>(d));
  add(s.animation_fill_modes.size());
  for (auto f : s.animation_fill_modes) add(static_cast<uint64_t>(f));
  add(s.animation_play_states.size());
  for (auto p : s.animation_play_states) add(static_cast<uint64_t>(p));
  add(s.animation_timelines.size());
  for (const auto& t : s.animation_timelines)
    for (char c : t) add(static_cast<unsigned char>(c));
  add(s.animation_range_starts.size());
  for (const auto& t : s.animation_range_starts)
    for (char c : t) add(static_cast<unsigned char>(c));
  add(s.animation_range_ends.size());
  for (const auto& t : s.animation_range_ends)
    for (char c : t) add(static_cast<unsigned char>(c));
  add(s.transition_properties.size());
  for (const auto& t : s.transition_properties)
    for (char c : t) add(static_cast<unsigned char>(c));
  add(s.transition_durations.size());
  for (double d : s.transition_durations) add_d(d);
  add(s.transition_timings.size());
  for (const auto& tf : s.transition_timings) add_timing(tf);
  add(s.transition_delays.size());
  for (double d : s.transition_delays) add_d(d);
  add(s.transition_behaviors.size());
  for (auto b : s.transition_behaviors) add(static_cast<uint64_t>(b));
  add(s.transform_functions.size());
  for (const TransformFunction& f : s.transform_functions) {
    add(static_cast<uint64_t>(f.kind));
    add(f.args.size());
    for (double d : f.args) add_d(d);
    add(f.percent.size());
    for (uint8_t p : f.percent) add(p);
  }
  auto add_tfn = [&](bool has, const TransformFunction& f) {
    add(has ? 1u : 0u);
    if (!has) return;
    add(static_cast<uint64_t>(f.kind));
    add(f.args.size());
    for (double d : f.args) add_d(d);
    add(f.percent.size());
    for (uint8_t p : f.percent) add(p);
  };
  add_tfn(s.has_translate_prop, s.translate_prop);
  add_tfn(s.has_rotate_prop, s.rotate_prop);
  add_tfn(s.has_scale_prop, s.scale_prop);
  add_d(s.transform_origin.x.value);
  add(s.transform_origin.x.percent ? 1u : 0u);
  add_d(s.transform_origin.y.value);
  add(s.transform_origin.y.percent ? 1u : 0u);
  add_d(s.transform_origin.z.value);
  add_d(s.eff_opacity);
  add(s.eff_filters.size());
  for (const FilterFunction& f : s.eff_filters) {
    add(static_cast<uint64_t>(f.kind));
    add_d(f.value);
  }
  auto add_shadows = [&](const std::vector<Shadow>& shadows) {
    add(shadows.size());
    for (const Shadow& sh : shadows) {
      add(sh.inset ? 1u : 0u);
      add_d(sh.x); add_d(sh.y); add_d(sh.blur); add_d(sh.spread);
      add(sh.current_color ? 1u : 0u);
      add(sh.transparent ? 1u : 0u);
      add_d(sh.alpha);
      add_i(sh.color.v);
    }
  };
  add_shadows(s.box_shadows);
  add_shadows(s.text_shadows);
  add(s.has_bg_gradient ? 1u : 0u);
  add(s.has_mask_gradient ? 1u : 0u);
  for (char ch : detail::serialize_image_layers(s.bg_layers)) add(static_cast<unsigned char>(ch));
  for (char ch : detail::serialize_image_layers(s.mask_layers)) add(static_cast<unsigned char>(ch));
  add_i(s.paint_bg.v);
  add_i(s.paint_backdrop.v);
  add(s.visible ? 1u : 0u);
  return h;
}

constexpr double kGradPi = 3.14159265358979323846;

struct GradRgba {
  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
  double a = 0.0;
};

GradRgba grad_rgba_from_color(term::Color c, double alpha) {
  if (c.v < 0 || c.v >= 256) return GradRgba{0.0, 0.0, 0.0, 0.0};
  const XtermRgb rgb = xterm_palette()[static_cast<size_t>(c.v)];
  return GradRgba{static_cast<double>(rgb.r), static_cast<double>(rgb.g), static_cast<double>(rgb.b), alpha};
}

GradRgba grad_lerp(const GradRgba& a, const GradRgba& b, double u) {
  u = std::clamp(u, 0.0, 1.0);
  return GradRgba{a.r + (b.r - a.r) * u, a.g + (b.g - a.g) * u, a.b + (b.b - a.b) * u,
                  a.a + (b.a - a.a) * u};
}

GradRgba grad_over(const GradRgba& src, const GradRgba& dst) {
  const double out_a = src.a + dst.a * (1.0 - src.a);
  if (out_a <= 1e-9) return GradRgba{src.r, src.g, src.b, 0.0};
  const double inv = 1.0 / out_a;
  return GradRgba{(src.r * src.a + dst.r * dst.a * (1.0 - src.a)) * inv,
                  (src.g * src.a + dst.g * dst.a * (1.0 - src.a)) * inv,
                  (src.b * src.a + dst.b * dst.a * (1.0 - src.a)) * inv, out_a};
}

struct PreparedGradStop {
  GradRgba color;
  double pos = 0.0;
};

struct PreparedGradient {
  GradientKind kind = GradientKind::Linear;
  bool repeating = false;
  GradientColorSpace color_space = GradientColorSpace::SRGB;
  GradientHueMethod hue_method = GradientHueMethod::Shorter;
  double w = 1.0;
  double h = 1.0;
  double dx = 0.0;
  double dy = 1.0;
  double line_len = 1.0;
  double cx = 0.0;
  double cy = 0.0;
  double rx = 1.0;
  double ry = 1.0;
  double from_deg = 0.0;
  std::vector<PreparedGradStop> stops;
  std::vector<double> hint_pos;
};

GradRgba resolve_grad_color(const GradientColor& c, const ComputedStyle& st) {
  if (!c.current_color) {
    return GradRgba{c.r, c.g, c.b, std::clamp(c.a, 0.0, 1.0)};
  }
  if (st.fg_transparent) return GradRgba{0.0, 0.0, 0.0, 0.0};
  if (st.fg.v >= 0 && st.fg.v < 256) return grad_rgba_from_color(st.fg, 1.0);
  return GradRgba{255.0, 255.0, 255.0, 1.0};
}

double resolve_stop_pos(const GradientComponent& c, GradientKind kind, double scale) {
  if (c.percent) return c.value / 100.0;
  if (c.angle) return kind == GradientKind::Conic ? c.value / 360.0 : c.value / 100.0;
  const double denom = scale > 1e-9 ? scale : 1.0;
  return c.value / denom;
}

double resolve_radial_axis(const GradientPositionAxis& ax, double size) {
  double base = ax.anchor * size;
  if (!ax.has_offset) return base;
  const double off = ax.offset.percent ? ax.offset.value / 100.0 * size : ax.offset.value;
  return ax.subtract ? base - off : base + off;
}

PreparedGradient prepare_gradient(const Gradient& g, const ComputedStyle& st, double w, double h) {
  PreparedGradient pg;
  pg.kind = g.kind;
  pg.repeating = g.repeating;
  pg.color_space = g.has_interpolation ? g.color_space : GradientColorSpace::SRGB;
  pg.hue_method = g.has_interpolation ? g.hue_method : GradientHueMethod::Shorter;
  pg.w = w;
  pg.h = h;
  double scale = 1.0;
  if (g.kind == GradientKind::Linear) {
    double ux = 0.0, uy = 1.0;
    switch (g.direction) {
      case GradientDirection::Angle: {
        const double rad = g.angle_deg * kGradPi / 180.0;
        ux = std::sin(rad);
        uy = -std::cos(rad);
        break;
      }
      case GradientDirection::Top: ux = 0.0; uy = -1.0; break;
      case GradientDirection::Right: ux = 1.0; uy = 0.0; break;
      case GradientDirection::Bottom: ux = 0.0; uy = 1.0; break;
      case GradientDirection::Left: ux = -1.0; uy = 0.0; break;
      case GradientDirection::TopRight: ux = h; uy = -w; break;
      case GradientDirection::TopLeft: ux = -h; uy = -w; break;
      case GradientDirection::BottomRight: ux = h; uy = w; break;
      case GradientDirection::BottomLeft: ux = -h; uy = w; break;
    }
    const double len = std::hypot(ux, uy);
    if (len > 1e-9) {
      ux /= len;
      uy /= len;
    } else {
      ux = 0.0;
      uy = 1.0;
    }
    pg.dx = ux;
    pg.dy = uy;
    pg.line_len = std::max(1e-6, std::fabs(ux) * w + std::fabs(uy) * h);
    scale = pg.line_len;
  } else if (g.kind == GradientKind::Radial) {
    pg.cx = resolve_radial_axis(g.position.x, w);
    pg.cy = resolve_radial_axis(g.position.y, h);
    const double dxl = std::fabs(pg.cx);
    const double dxr = std::fabs(w - pg.cx);
    const double dyt = std::fabs(pg.cy);
    const double dyb = std::fabs(h - pg.cy);
    const double near_x = std::min(dxl, dxr);
    const double far_x = std::max(dxl, dxr);
    const double near_y = std::min(dyt, dyb);
    const double far_y = std::max(dyt, dyb);
    const bool circle = g.shape == GradientShape::Circle;
    if (g.radial_size.kind == GradientExtent::Explicit) {
      auto resolve_dim = [](const GradientComponent& comp, double denom) {
        return comp.percent ? comp.value / 100.0 * denom : comp.value;
      };
      if (circle) {
        const double r = resolve_dim(g.radial_size.rx, w);
        pg.rx = r;
        pg.ry = r;
      } else {
        pg.rx = resolve_dim(g.radial_size.rx, w);
        pg.ry = g.radial_size.has_ry ? resolve_dim(g.radial_size.ry, h) : pg.rx;
      }
    } else if (circle) {
      double r = 0.0;
      switch (g.radial_size.kind) {
        case GradientExtent::ClosestSide: r = std::min(near_x, near_y); break;
        case GradientExtent::FarthestSide: r = std::max(far_x, far_y); break;
        case GradientExtent::ClosestCorner: r = std::hypot(near_x, near_y); break;
        case GradientExtent::FarthestCorner: r = std::hypot(far_x, far_y); break;
        case GradientExtent::Explicit: break;
      }
      pg.rx = r;
      pg.ry = r;
    } else {
      switch (g.radial_size.kind) {
        case GradientExtent::ClosestSide:
          pg.rx = near_x;
          pg.ry = near_y;
          break;
        case GradientExtent::FarthestSide:
          pg.rx = far_x;
          pg.ry = far_y;
          break;
        case GradientExtent::ClosestCorner:
        case GradientExtent::FarthestCorner: {
          const bool far = g.radial_size.kind == GradientExtent::FarthestCorner;
          const double dx = far ? far_x : near_x;
          const double dy = far ? far_y : near_y;
          if (w > 1e-9 && h > 1e-9) {
            const double ratio = w / h;
            pg.rx = std::sqrt(dx * dx + dy * dy * ratio * ratio);
            pg.ry = pg.rx / ratio;
          } else {
            pg.rx = dx;
            pg.ry = dy;
          }
          break;
        }
        case GradientExtent::Explicit: break;
      }
    }
    if (!std::isfinite(pg.rx) || pg.rx < 0.0) pg.rx = 0.0;
    if (!std::isfinite(pg.ry) || pg.ry < 0.0) pg.ry = 0.0;
    scale = std::sqrt(std::max(0.0, pg.rx * pg.ry));
    if (scale <= 1e-9) scale = std::max(pg.rx, pg.ry);
  } else {
    pg.cx = resolve_radial_axis(g.position.x, w);
    pg.cy = resolve_radial_axis(g.position.y, h);
    pg.from_deg = g.from_angle_deg;
    scale = std::max(1.0, w + h);
  }

  const size_t n = g.stops.size();
  std::vector<double> pos(n, 0.0);
  std::vector<char> known(n, 0);
  for (size_t i = 0; i < n; ++i) {
    if (g.stops[i].has_pos) {
      pos[i] = resolve_stop_pos(g.stops[i].pos, g.kind, scale);
      known[i] = 1;
    }
  }
  if (n > 0) {
    if (!known[0]) {
      pos[0] = 0.0;
      known[0] = 1;
    }
    if (!known[n - 1]) {
      pos[n - 1] = 1.0;
      known[n - 1] = 1;
    }
  }
  for (size_t i = 0; i < n; ++i) {
    if (known[i]) continue;
    size_t prev = i;
    while (prev > 0 && !known[prev]) --prev;
    size_t next = i + 1;
    while (next < n && !known[next]) ++next;
    if (next >= n) {
      pos[i] = pos[prev];
    } else {
      const double span = static_cast<double>(next - prev);
      const double frac = static_cast<double>(i - prev) / span;
      pos[i] = pos[prev] + (pos[next] - pos[prev]) * frac;
    }
  }
  for (size_t i = 1; i < n; ++i) {
    if (pos[i] < pos[i - 1]) pos[i] = pos[i - 1];
  }
  pg.stops.reserve(n);
  for (size_t i = 0; i < n; ++i) {
    PreparedGradStop ps;
    ps.color = resolve_grad_color(g.stops[i].color, st);
    ps.pos = pos[i];
    pg.stops.push_back(ps);
  }
  pg.hint_pos.assign(n, 0.0);
  for (size_t i = 1; i < n; ++i) pg.hint_pos[i] = (pg.stops[i - 1].pos + pg.stops[i].pos) * 0.5;
  for (const GradientHint& hint : g.hints) {
    if (hint.stop_index == 0 || hint.stop_index >= n) continue;
    double hp = resolve_stop_pos(hint.pos, g.kind, scale);
    const double a = pg.stops[hint.stop_index - 1].pos;
    const double b = pg.stops[hint.stop_index].pos;
    hp = std::clamp(hp, a, b);
    pg.hint_pos[hint.stop_index] = hp;
  }
  return pg;
}

// ---- Colour-space interpolation for gradients -----------------------------
struct GradVec3 { double x = 0.0, y = 0.0, z = 0.0; };
struct GradPolar { double l = 0.0, c = 0.0, h = 0.0; double a = 1.0; };
double clamp01(double x);

double grad_srgb_to_linear(double c) {
  c /= 255.0;
  return c <= 0.04045 ? c / 12.92 : std::pow((c + 0.055) / 1.055, 2.4);
}
double grad_linear_to_srgb(double c) {
  c = std::clamp(c, 0.0, 1.0);
  const double v = c <= 0.0031308 ? c * 12.92 : 1.055 * std::pow(c, 1.0 / 2.4) - 0.055;
  return std::clamp(v, 0.0, 1.0) * 255.0;
}
GradVec3 grad_srgb_to_linear3(const GradRgba& c) {
  return {grad_srgb_to_linear(c.r), grad_srgb_to_linear(c.g), grad_srgb_to_linear(c.b)};
}
GradRgba grad_linear3_to_srgb(const GradVec3& v, double a) {
  return {grad_linear_to_srgb(v.x), grad_linear_to_srgb(v.y), grad_linear_to_srgb(v.z), a};
}
GradVec3 grad_lin_to_xyz_d65(const GradVec3& c) {
  return {0.4124564 * c.x + 0.3575761 * c.y + 0.1804375 * c.z,
          0.2126729 * c.x + 0.7151522 * c.y + 0.0721750 * c.z,
          0.0193339 * c.x + 0.1191920 * c.y + 0.9503041 * c.z};
}
GradVec3 grad_xyz_d65_to_lin(const GradVec3& c) {
  return {3.2404542 * c.x - 1.5371385 * c.y - 0.4985314 * c.z,
          -0.9692660 * c.x + 1.8760108 * c.y + 0.0415560 * c.z,
          0.0556434 * c.x - 0.2040259 * c.y + 1.0572252 * c.z};
}
GradVec3 grad_xyz_d65_to_d50(const GradVec3& c) {
  return {1.0478112 * c.x + 0.0228866 * c.y - 0.0501270 * c.z,
          0.0295424 * c.x + 0.9904844 * c.y - 0.0170491 * c.z,
          -0.0092345 * c.x + 0.0150436 * c.y + 0.7521316 * c.z};
}
GradVec3 grad_xyz_d50_to_d65(const GradVec3& c) {
  return {0.9555766 * c.x - 0.0230393 * c.y + 0.0631636 * c.z,
          -0.0282895 * c.x + 1.0099416 * c.y + 0.0210077 * c.z,
          0.0122982 * c.x - 0.0204830 * c.y + 1.3299098 * c.z};
}
GradVec3 grad_xyz_d50_to_lab(const GradVec3& c) {
  auto f = [](double v) { const double e = 216.0 / 24389.0, k = 24389.0 / 27.0; return v > e ? std::cbrt(v) : (k * v + 16.0) / 116.0; };
  const double fx = f(c.x / 0.96422), fy = f(c.y / 1.0), fz = f(c.z / 0.82521);
  return {116.0 * fy - 16.0, 500.0 * (fx - fy), 200.0 * (fy - fz)};
}
GradVec3 grad_lab_to_xyz_d50(const GradVec3& lab) {
  const double fy = (lab.x + 16.0) / 116.0;
  const double fx = lab.y / 500.0 + fy;
  const double fz = fy - lab.z / 200.0;
  auto finv = [](double v) { const double d = 6.0 / 29.0; return v > d ? v * v * v : 3.0 * d * d * (v - 4.0 / 29.0); };
  return {0.96422 * finv(fx), finv(fy), 0.82521 * finv(fz)};
}
GradVec3 grad_lin_to_oklab(const GradVec3& c) {
  const double l = 0.4122214708 * c.x + 0.5363325363 * c.y + 0.0514459929 * c.z;
  const double m = 0.2119034982 * c.x + 0.6806995451 * c.y + 0.1073969566 * c.z;
  const double s = 0.0883024619 * c.x + 0.2817188376 * c.y + 0.6299787005 * c.z;
  const double l_ = std::cbrt(l), m_ = std::cbrt(m), s_ = std::cbrt(s);
  return {0.2104542553 * l_ + 0.7936177850 * m_ - 0.0040720468 * s_,
          1.9779984951 * l_ - 2.4285922050 * m_ + 0.4505937099 * s_,
          0.0259040371 * l_ + 0.7827717662 * m_ - 0.8086757660 * s_};
}
GradVec3 grad_oklab_to_lin(const GradVec3& c) {
  const double l_ = c.x + 0.3963377774 * c.y + 0.2158037573 * c.z;
  const double m_ = c.x - 0.1055613458 * c.y - 0.0638541728 * c.z;
  const double s_ = c.x - 0.0894841775 * c.y - 1.2914855480 * c.z;
  const double l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
  return {4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s,
          -1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s,
          -0.0041960863 * l - 0.7034186147 * m + 1.7076147010 * s};
}
GradVec3 grad_lin_to_p3(const GradVec3& c) {
  return {0.8224621 * c.x + 0.1775380 * c.y,
          0.0331941 * c.x + 0.9668058 * c.y,
          0.0170827 * c.x + 0.0723974 * c.y + 0.9105199 * c.z};
}
GradVec3 grad_p3_to_lin(const GradVec3& c) {
  return {1.2249401 * c.x - 0.2249404 * c.y,
          -0.0420569 * c.x + 1.0420571 * c.y,
          -0.0196376 * c.x - 0.0786361 * c.y + 1.0982735 * c.z};
}
struct GradHsl { double h = 0.0, s = 0.0, l = 0.0; };
GradHsl grad_rgb_to_hsl(const GradRgba& c) {
  const double r = clamp01(c.r / 255.0), g = clamp01(c.g / 255.0), b = clamp01(c.b / 255.0);
  const double mx = std::max({r, g, b}), mn = std::min({r, g, b});
  const double d = mx - mn;
  double h = 0.0;
  if (d > 1e-12) {
    if (mx == r) h = 60.0 * std::fmod((g - b) / d, 6.0);
    else if (mx == g) h = 60.0 * ((b - r) / d + 2.0);
    else h = 60.0 * ((r - g) / d + 4.0);
  }
  if (h < 0.0) h += 360.0;
  const double l = (mx + mn) * 0.5;
  const double s = d <= 1e-12 ? 0.0 : d / (1.0 - std::fabs(2.0 * l - 1.0));
  return {h, std::clamp(s, 0.0, 1.0), l};
}
GradRgba grad_hsl_to_rgb(const GradHsl& hsl, double a) {
  const double c = (1.0 - std::fabs(2.0 * hsl.l - 1.0)) * hsl.s;
  const double hp = std::fmod(hsl.h, 360.0);
  const double hh = (hp < 0.0 ? hp + 360.0 : hp) / 60.0;
  const double x = c * (1.0 - std::fabs(std::fmod(hh, 2.0) - 1.0));
  double r = 0, g = 0, b = 0;
  if (hh < 1) { r = c; g = x; }
  else if (hh < 2) { r = x; g = c; }
  else if (hh < 3) { g = c; b = x; }
  else if (hh < 4) { g = x; b = c; }
  else if (hh < 5) { r = x; b = c; }
  else { r = c; b = x; }
  const double m = hsl.l - c * 0.5;
  return {(r + m) * 255.0, (g + m) * 255.0, (b + m) * 255.0, a};
}
struct GradHwb { double h = 0.0, w = 0.0, b = 0.0; };
GradHwb grad_rgb_to_hwb(const GradRgba& c) {
  const GradHsl hsl = grad_rgb_to_hsl(c);
  const double r = clamp01(c.r / 255.0), g = clamp01(c.g / 255.0), b = clamp01(c.b / 255.0);
  return {hsl.h, std::min({r, g, b}), 1.0 - std::max({r, g, b})};
}
GradRgba grad_hwb_to_rgb(const GradHwb& hwb, double a) {
  double w = clamp01(hwb.w), bl = clamp01(hwb.b);
  if (w + bl >= 1.0) {
    const double gray = w / (w + bl);
    return {gray * 255.0, gray * 255.0, gray * 255.0, a};
  }
  GradHsl hsl{hwb.h, 1.0, 0.5};
  GradRgba base = grad_hsl_to_rgb(hsl, 1.0);
  const double f = 1.0 - w - bl;
  return {base.r * f + w * 255.0, base.g * f + w * 255.0, base.b * f + w * 255.0, a};
}
double grad_adjust_hue(double h1, double h2, GradientHueMethod method) {
  h1 = std::fmod(h1, 360.0); if (h1 < 0.0) h1 += 360.0;
  h2 = std::fmod(h2, 360.0); if (h2 < 0.0) h2 += 360.0;
  double d = h2 - h1;
  switch (method) {
    case GradientHueMethod::Shorter:
      if (d > 180.0) d -= 360.0; else if (d < -180.0) d += 360.0; break;
    case GradientHueMethod::Longer:
      if (d > 0.0 && d < 180.0) d -= 360.0; else if (d > -180.0 && d <= 0.0) d += 360.0; break;
    case GradientHueMethod::Increasing:
      if (d < 0.0) d += 360.0;
      break;
    case GradientHueMethod::Decreasing:
      if (d > 0.0) d -= 360.0;
      break;
  }
  return h1 + d;
}
double clamp01(double x) { return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x); }
GradRgba grad_interp_color(const GradRgba& a, const GradRgba& b, double u, GradientColorSpace space,
                           GradientHueMethod hue) {
  u = std::clamp(u, 0.0, 1.0);
  if (space == GradientColorSpace::SRGB) return grad_lerp(a, b, u);
  auto mix = [u](double x, double y) { return x + (y - x) * u; };
  const double alpha = mix(a.a, b.a);
  auto xyz_from_srgb = [](const GradRgba& c) {
    return grad_lin_to_xyz_d65(grad_srgb_to_linear3(c));
  };
  auto srgb_from_xyz = [alpha](const GradVec3& x) {
    return grad_linear3_to_srgb(grad_xyz_d65_to_lin(x), alpha);
  };
  auto oklab_from_srgb = [&](const GradRgba& c) { return grad_lin_to_oklab(grad_srgb_to_linear3(c)); };
  switch (space) {
    case GradientColorSpace::SRGBLinear: {
      GradVec3 x = grad_srgb_to_linear3(a), y = grad_srgb_to_linear3(b);
      return grad_linear3_to_srgb({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)}, alpha);
    }
    case GradientColorSpace::DisplayP3: {
      GradVec3 x = grad_lin_to_p3(grad_srgb_to_linear3(a));
      GradVec3 y = grad_lin_to_p3(grad_srgb_to_linear3(b));
      GradVec3 lin = grad_p3_to_lin({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)});
      return grad_linear3_to_srgb(lin, alpha);
    }
    case GradientColorSpace::XYZD65: {
      GradVec3 x = xyz_from_srgb(a), y = xyz_from_srgb(b);
      return srgb_from_xyz({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)});
    }
    case GradientColorSpace::XYZD50: {
      GradVec3 x = grad_xyz_d65_to_d50(xyz_from_srgb(a));
      GradVec3 y = grad_xyz_d65_to_d50(xyz_from_srgb(b));
      return srgb_from_xyz(grad_xyz_d50_to_d65({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)}));
    }
    case GradientColorSpace::Lab: {
      GradVec3 x = grad_xyz_d50_to_lab(grad_xyz_d65_to_d50(xyz_from_srgb(a)));
      GradVec3 y = grad_xyz_d50_to_lab(grad_xyz_d65_to_d50(xyz_from_srgb(b)));
      GradVec3 xyz = grad_lab_to_xyz_d50({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)});
      return srgb_from_xyz(grad_xyz_d50_to_d65(xyz));
    }
    case GradientColorSpace::LCH: {
      GradVec3 xl = grad_xyz_d50_to_lab(grad_xyz_d65_to_d50(xyz_from_srgb(a)));
      GradVec3 yl = grad_xyz_d50_to_lab(grad_xyz_d65_to_d50(xyz_from_srgb(b)));
      GradPolar x{xl.x, std::hypot(xl.y, xl.z), std::atan2(xl.z, xl.y) * 180.0 / kGradPi, alpha};
      GradPolar y{yl.x, std::hypot(yl.y, yl.z), std::atan2(yl.z, yl.y) * 180.0 / kGradPi, alpha};
      const double h = grad_adjust_hue(x.h, y.h, hue);
      const double c = mix(x.c, y.c), hh = (x.h + (h - x.h) * u) * kGradPi / 180.0;
      GradVec3 lab{mix(x.l, y.l), c * std::cos(hh), c * std::sin(hh)};
      return srgb_from_xyz(grad_xyz_d50_to_d65(grad_lab_to_xyz_d50(lab)));
    }
    case GradientColorSpace::Oklab: {
      GradVec3 x = oklab_from_srgb(a), y = oklab_from_srgb(b);
      return grad_linear3_to_srgb(grad_oklab_to_lin({mix(x.x, y.x), mix(x.y, y.y), mix(x.z, y.z)}), alpha);
    }
    case GradientColorSpace::Oklch: {
      GradVec3 xl = oklab_from_srgb(a), yl = oklab_from_srgb(b);
      GradPolar x{xl.x, std::hypot(xl.y, xl.z), std::atan2(xl.z, xl.y) * 180.0 / kGradPi, alpha};
      GradPolar y{yl.x, std::hypot(yl.y, yl.z), std::atan2(yl.z, yl.y) * 180.0 / kGradPi, alpha};
      const double h = grad_adjust_hue(x.h, y.h, hue);
      const double c = mix(x.c, y.c), hh = (x.h + (h - x.h) * u) * kGradPi / 180.0;
      const GradVec3 lab{mix(x.l, y.l), c * std::cos(hh), c * std::sin(hh)};
      return grad_linear3_to_srgb(grad_oklab_to_lin(lab), alpha);
    }
    case GradientColorSpace::HSL: {
      GradHsl x = grad_rgb_to_hsl(a), y = grad_rgb_to_hsl(b);
      const double h = grad_adjust_hue(x.h, y.h, hue);
      return grad_hsl_to_rgb({x.h + (h - x.h) * u, mix(x.s, y.s), mix(x.l, y.l)}, alpha);
    }
    case GradientColorSpace::HWB: {
      GradHwb x = grad_rgb_to_hwb(a), y = grad_rgb_to_hwb(b);
      const double h = grad_adjust_hue(x.h, y.h, hue);
      return grad_hwb_to_rgb({x.h + (h - x.h) * u, mix(x.w, y.w), mix(x.b, y.b)}, alpha);
    }
    case GradientColorSpace::SRGB:
    default:
      break;
  }
  return grad_lerp(a, b, u);
}

GradRgba sample_prepared_gradient(const PreparedGradient& pg, double x, double y) {
  const size_t n = pg.stops.size();
  if (n == 0) return GradRgba{0.0, 0.0, 0.0, 0.0};
  if (n == 1) return pg.stops[0].color;
  double t = 0.0;
  if (pg.kind == GradientKind::Linear) {
    const double px = x - pg.w * 0.5;
    const double py = y - pg.h * 0.5;
    t = (px * pg.dx + py * pg.dy) / pg.line_len + 0.5;
  } else if (pg.kind == GradientKind::Radial) {
    if (pg.rx <= 1e-9 || pg.ry <= 1e-9) return pg.stops.back().color;
    const double ux = (x - pg.cx) / pg.rx;
    const double uy = (y - pg.cy) / pg.ry;
    t = std::sqrt(ux * ux + uy * uy);
  } else {
    const double ang = std::atan2(x - pg.cx, -(y - pg.cy)) * 180.0 / kGradPi - pg.from_deg;
    t = ang / 360.0;
    t -= std::floor(t);
  }
  const double first_pos = pg.stops.front().pos;
  const double last_pos = pg.stops.back().pos;
  if (pg.repeating) {
    const double period = last_pos - first_pos;
    if (period <= 1e-9) return pg.stops.front().color;
    double rel = t - first_pos;
    rel -= std::floor(rel / period) * period;
    if (rel < 0.0) rel += period;
    if (rel >= period) rel = 0.0;
    t = first_pos + rel;
  } else {
    if (t <= first_pos) return pg.stops.front().color;
    if (t >= last_pos) return pg.stops.back().color;
  }
  size_t i = 0;
  while (i + 1 < n && pg.stops[i + 1].pos <= t) ++i;
  if (i + 1 >= n) return pg.stops.back().color;
  const PreparedGradStop& a = pg.stops[i];
  const PreparedGradStop& b = pg.stops[i + 1];
  const double span = b.pos - a.pos;
  if (span <= 1e-12) return b.color;
  if (t <= a.pos) return a.color;
  if (t >= b.pos) return b.color;
  double hint = pg.hint_pos[i + 1];
  if (hint < a.pos) hint = a.pos;
  if (hint > b.pos) hint = b.pos;
  double u = 0.0;
  if (hint <= a.pos + 1e-12) {
    u = 0.5 + 0.5 * (t - a.pos) / span;
  } else if (hint >= b.pos - 1e-12) {
    u = 0.5 * (t - a.pos) / span;
  } else if (t < hint) {
    u = 0.5 * (t - a.pos) / (hint - a.pos);
  } else {
    u = 0.5 + 0.5 * (t - hint) / (b.pos - hint);
  }
  return grad_interp_color(a.color, b.color, u, pg.color_space, pg.hue_method);
}

GradRgba grad_blend_rgb(const GradRgba& src, const GradRgba& dst, BlendMode mode) {
  if (mode == BlendMode::Normal) return src;
  auto ch = [&](double s, double d) {
    s = std::clamp(s, 0.0, 255.0) / 255.0;
    d = std::clamp(d, 0.0, 255.0) / 255.0;
    double r = s;
    switch (mode) {
      case BlendMode::Multiply: r = s * d; break;
      case BlendMode::Screen: r = s + d - s * d; break;
      case BlendMode::Overlay: r = d <= 0.5 ? 2.0 * s * d : 1.0 - 2.0 * (1.0 - s) * (1.0 - d); break;
      case BlendMode::Darken: r = std::min(s, d); break;
      case BlendMode::Lighten: r = std::max(s, d); break;
      case BlendMode::ColorDodge: r = d >= 1.0 ? 1.0 : std::min(1.0, s / (1.0 - d)); break;
      case BlendMode::ColorBurn: r = d <= 0.0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - s) / d); break;
      case BlendMode::Difference: r = std::fabs(s - d); break;
      case BlendMode::Exclusion: r = s + d - 2.0 * s * d; break;
      case BlendMode::HardLight: r = s <= 0.5 ? 2.0 * s * d : 1.0 - 2.0 * (1.0 - s) * (1.0 - d); break;
      case BlendMode::SoftLight:
        r = s <= 0.5 ? d - (1.0 - 2.0 * s) * d * (1.0 - d)
                     : d + (2.0 * s - 1.0) * ((d <= 0.25 ? ((16.0 * d - 12.0) * d + 4.0) * d
                                                           : std::sqrt(std::max(0.0, d))) - d);
        break;
      default: r = s; break;
    }
    return std::clamp(r, 0.0, 1.0) * 255.0;
  };
  return {ch(src.r, dst.r), ch(src.g, dst.g), ch(src.b, dst.b), src.a};
}

struct LayerPlacement {
  double x = 0.0, y = 0.0;
  double w = 0.0, h = 0.0;
  bool repeat_x = false;
  bool repeat_y = false;
  bool valid = false;
};

bool layer_len_px(std::string_view tok, double base, double font_px, int vw_px, int vh_px, double& out) {
  tok = detail::trim_sv(tok);
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    double n = 0.0;
    if (!detail::parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
    out = n * 0.01 * base;
    return true;
  }
  const std::string lo = to_lower(tok);
  if (lo == "auto") return false;
  const auto px = detail::eval_length_px(tok, font_px, base, vw_px, vh_px, 16.0, vw_px, vh_px);
  if (!px) return false;
  out = *px;
  return true;
}

LayerPlacement compute_layer_placement(const ImageLayer& layer, double origin_w_px, double origin_h_px,
                                       const ComputedStyle& st, int vw_px, int vh_px) {
  LayerPlacement pl;
  pl.valid = true;
  const double font_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
  // background-size / mask-size
  double tw = origin_w_px, th = origin_h_px;
  {
    const auto toks = detail::split_top_level_ws(layer.size.empty() ? std::string_view("auto") : std::string_view(layer.size));
    if (!toks.empty()) {
      const std::string t0 = to_lower(detail::trim_sv(toks[0]));
      if (t0 == "cover" || t0 == "contain") {
        tw = origin_w_px;
        th = origin_h_px;
      } else if (t0 != "auto") {
        double v = 0.0;
        if (!layer_len_px(toks[0], origin_w_px, font_px, vw_px, vh_px, v)) return pl;
        tw = std::max(0.0, v);
      }
      if (toks.size() >= 2) {
        const std::string t1 = to_lower(detail::trim_sv(toks[1]));
        if (t1 != "auto") {
          double v = 0.0;
          if (!layer_len_px(toks[1], origin_h_px, font_px, vw_px, vh_px, v)) return pl;
          th = std::max(0.0, v);
        }
      }
    }
  }
  // background-position / mask-position
  double fx = 0.0, fy = 0.0, off_x = 0.0, off_y = 0.0;
  const auto ptoks = detail::split_top_level_ws(layer.position.empty() ? std::string_view("0% 0%") : std::string_view(layer.position));
  auto is_vert = [](std::string_view t) {
    const std::string s = to_lower(detail::trim_sv(t));
    return s == "top" || s == "bottom";
  };
  auto is_horiz = [](std::string_view t) {
    const std::string s = to_lower(detail::trim_sv(t));
    return s == "left" || s == "right";
  };
  auto eval_axis = [&](std::string_view tok, bool vert, double& frac, double& off) -> bool {
    const std::string s = to_lower(detail::trim_sv(tok));
    if (s == "left" || s == "top") { frac = 0.0; off = 0.0; return true; }
    if (s == "right" || s == "bottom") { frac = 1.0; off = 0.0; return true; }
    if (s == "center") { frac = 0.5; off = 0.0; return true; }
    if (!tok.empty() && tok.back() == '%') {
      double n = 0.0;
      if (!detail::parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
      frac = n * 0.01;
      off = 0.0;
      return true;
    }
    const double base = vert ? origin_h_px : origin_w_px;
    double px = 0.0;
    if (!layer_len_px(tok, base, font_px, vw_px, vh_px, px)) return false;
    frac = 0.0;
    off = px;
    return true;
  };
  if (ptoks.size() == 1) {
    if (is_vert(ptoks[0])) {
      if (!eval_axis(ptoks[0], true, fy, off_y)) return pl;
      fx = 0.5;
    } else {
      if (!eval_axis(ptoks[0], false, fx, off_x)) return pl;
      fy = 0.5;
    }
  } else if (ptoks.size() == 2) {
    if (is_vert(ptoks[0]) || is_horiz(ptoks[1])) {
      if (!eval_axis(ptoks[0], true, fy, off_y) || !eval_axis(ptoks[1], false, fx, off_x)) return pl;
    } else {
      if (!eval_axis(ptoks[0], false, fx, off_x) || !eval_axis(ptoks[1], true, fy, off_y)) return pl;
    }
  } else if (ptoks.size() == 3) {
    return pl;
  } else if (ptoks.size() == 4) {
    // left L top T / right R bottom B style: apply edge keywords with offsets.
    for (size_t pi = 0; pi < 4; pi += 2) {
      const std::string kw = to_lower(detail::trim_sv(ptoks[pi]));
      double px = 0.0;
      if (!layer_len_px(ptoks[pi + 1], origin_w_px, font_px, vw_px, vh_px, px)) return pl;
      if (kw == "left") { fx = 0.0; off_x = px; }
      else if (kw == "right") { fx = 1.0; off_x = -px; }
      else if (kw == "top") { fy = 0.0; off_y = px; }
      else if (kw == "bottom") { fy = 1.0; off_y = -px; }
      else return pl;
    }
  } else {
    return pl;
  }
  pl.w = tw;
  pl.h = th;
  pl.x = fx * (origin_w_px - tw) + off_x;
  pl.y = fy * (origin_h_px - th) + off_y;
  pl.repeat_x = layer.repeat_x != BackgroundRepeat::NoRepeat && layer.repeat_x != BackgroundRepeat::RepeatY;
  pl.repeat_y = layer.repeat_y != BackgroundRepeat::NoRepeat && layer.repeat_y != BackgroundRepeat::RepeatX;
  return pl;
}

bool layer_sample_coords(const LayerPlacement& pl, double px, double py, double& lx, double& ly) {
  if (!pl.valid || pl.w <= 1e-9 || pl.h <= 1e-9) return false;
  double x = px - pl.x;
  double y = py - pl.y;
  if (pl.repeat_x) x -= std::floor(x / pl.w) * pl.w;
  else if (x < 0.0 || x >= pl.w) return false;
  if (pl.repeat_y) y -= std::floor(y / pl.h) * pl.h;
  else if (y < 0.0 || y >= pl.h) return false;
  lx = std::clamp(x, 0.0, pl.w - 1e-6);
  ly = std::clamp(y, 0.0, pl.h - 1e-6);
  return true;
}

class Engine {
 public:
  Engine(const Document& doc, PageState& state, const std::string& base_url, int width,
         const std::map<std::string, ImageResource>* images, ImageCellPixels cell_pixels,
         const std::map<std::string, std::string>* stylesheets, int viewport_rows,
         const std::map<const Node*, std::string>* node_stylesheets, int scroll_y,
         const FrameDocumentResolver* frame_resolver, int frame_depth)
      : doc_(doc), state_(state), base_url_(base_url), width_(std::max(8, width)), images_(images),
        cell_px_(cell_pixels), stylesheets_(stylesheets), node_stylesheets_(node_stylesheets),
        viewport_rows_(std::max(1, viewport_rows)), scroll_y_(std::max(0, scroll_y)),
        frame_resolver_(frame_resolver), frame_depth_(frame_depth) {
    if (const auto u = net::parse_url(base_url_)) {
      base_obj_ = *u;
      base_ok_ = true;
    }
  }

  void run_pass() {
    match_cache_.clear();
    style_cache_.clear();
    scroll_dependent_ = false;
    counters_.clear();
    quote_depth_ = 0;
    named_strings_.clear();
    named_first_.clear();
    node_string_start_.clear();
    node_string_assigned_.clear();
    collect_target_counters();
    out_ = &top_;
    page_.boxes.clear();
    hidden_nodes_.clear();
    summary_markers_.clear();
    page_bfc_.floats.clear();
    page_bfc_.layers.clear();
    scroll_layers_.clear();
    scopes_.clear();
    scopes_.push_back(LayoutScope{&page_bfc_, 0, 0});
    out_of_flow_root_ = nullptr;
    const Flow root{0, width_, TextAlign::Left, 0};
    cur_flow_ = root;
    if (doc_.root != nullptr) walk_node(doc_.root.get(), root_style(), 0);
    flush();
    composite_layers(top_, page_bfc_.layers);
    apply_text_shadows(top_);
    page_.lines = std::move(top_);
    page_.scroll_layers = std::move(scroll_layers_);
    for (ScrollLayer& layer : page_.scroll_layers) apply_text_shadows(layer.lines);
    if (state_.values.size() > page_.controls.size()) state_.values.resize(page_.controls.size());
    while (state_.values.size() < page_.controls.size()) state_.values.emplace_back();
    if (state_.focus < -1 || state_.focus >= static_cast<int>(page_.controls.size())) state_.focus = -1;
    if (state_.focus_link < -1 || state_.focus_link >= static_cast<int>(page_.links.size())) state_.focus_link = -1;
    if (page_.lines.size() > kMaxLines) page_.lines.resize(kMaxLines);
    int content_w = width_;
    for (const PageLine& ln : page_.lines) content_w = std::max(content_w, line_cells_used(ln));
    for (const ScrollLayer& layer : page_.scroll_layers) {
      for (const PageLine& ln : layer.lines) content_w = std::max(content_w, layer.x + line_cells_used(ln));
    }
    page_.content_width = content_w;
    page_.scroll_dependent = scroll_dependent_;
  }

  RenderedPage run() {
    media_ = MediaContext{};
    media_.viewport_w_px = width_ * 8;
    media_.viewport_h_px = viewport_rows_ * 16;
    media_.document_url = base_url_;
    apply_base_element(doc_.root.get(), 0);
    const std::string base = base_ok_ ? base_obj_.serialize(false) : base_url_;
    collect_style_sheets(doc_, sheet_, media_, base, stylesheets_, node_stylesheets_);

    match_state_ = MatchState{};
    match_state_.document_url = base_url_;
    match_state_.live_checked = [this](const Node& el) -> int {
      const auto it = node_to_control_.find(&el);
      if (it != node_to_control_.end()) {
        const int ci = it->second;
        if (ci >= 0 && ci < static_cast<int>(page_.controls.size()) && ci < static_cast<int>(state_.values.size())) {
          const ControlInfo::Kind k = page_.controls[static_cast<size_t>(ci)].kind;
          if (k == ControlInfo::Kind::Checkbox || k == ControlInfo::Kind::Radio) {
            return state_.values[static_cast<size_t>(ci)].checked ? 1 : 0;
          }
        }
      }
      const auto oit = option_select_.find(&el);
      if (oit != option_select_.end()) {
        const int ci = oit->second.first;
        if (ci >= 0 && ci < static_cast<int>(state_.values.size())) {
          return state_.values[static_cast<size_t>(ci)].selected == oit->second.second ? 1 : 0;
        }
      }
      return -1;
    };
    match_state_.live_selected = [this](const Node& el) -> int {
      const auto oit = option_select_.find(&el);
      if (oit != option_select_.end()) {
        const int ci = oit->second.first;
        if (ci >= 0 && ci < static_cast<int>(state_.values.size())) {
          return state_.values[static_cast<size_t>(ci)].selected == oit->second.second ? 1 : 0;
        }
      }
      return -1;
    };
    match_state_.live_text_empty = [this](const Node& el) -> int {
      const auto it = node_to_control_.find(&el);
      if (it != node_to_control_.end()) {
        const int ci = it->second;
        if (ci >= 0 && ci < static_cast<int>(state_.values.size())) {
          return state_.values[static_cast<size_t>(ci)].text.empty() ? 1 : 0;
        }
      }
      return -1;
    };
    match_state_.live_focus_within = [this](const Node& el) -> int {
      if (state_.focus < 0) return 0;
      if (state_.focus >= static_cast<int>(control_nodes_.size())) return -1;
      const Node* cn = control_nodes_[static_cast<size_t>(state_.focus)];
      if (cn == nullptr) return -1;
      for (const Node* p = cn; p != nullptr; p = p->parent) {
        if (p == &el) return 1;
      }
      return 0;
    };

    node_to_control_.clear();
    control_nodes_.clear();
    option_select_.clear();
    counters_.clear();
    quote_depth_ = 0;
    page_ = RenderedPage{};
    top_.clear();
    pend_.clear();
    cur_form_ = -1;
    list_depth_ = 0;
    run_pass();
    bool need_second_pass = false;
    if (!page_.controls.empty() && sheet_.has_live_state_classes()) {
      const unsigned live_mask = sheet_.live_state_mask();
      if ((live_mask & 4u) != 0 && state_.focus >= 0) need_second_pass = true;
      const size_t n = page_.controls.size();
      for (size_t i = 0; i < n && !need_second_pass; ++i) {
        const ControlInfo::Kind k = page_.controls[i].kind;
        if ((live_mask & 1u) != 0 &&
            (k == ControlInfo::Kind::Checkbox || k == ControlInfo::Kind::Radio || k == ControlInfo::Kind::Select)) {
          need_second_pass = true;
          break;
        }
        if ((live_mask & 2u) != 0 && i < state_.values.size()) {
          const PageState::Value& v = state_.values[i];
          if (v.text != page_.controls[i].default_text || v.checked != page_.controls[i].default_checked ||
              v.selected != page_.controls[i].default_selected) {
            need_second_pass = true;
            break;
          }
        }
      }
    }
    if (need_second_pass) {
      // Second pass: form-state pseudo-classes now resolve through the
      // node->control map built above.
      page_ = RenderedPage{};
      top_.clear();
      out_ = &top_;
      pend_.clear();
      cur_form_ = -1;
      list_depth_ = 0;
      counters_.clear();
      quote_depth_ = 0;
      run_pass();
    }
    {
      const unsigned live_mask = sheet_.live_state_mask();
      const bool has_text = std::any_of(page_.controls.begin(), page_.controls.end(), [](const ControlInfo& c) {
        return c.kind == ControlInfo::Kind::Text || c.kind == ControlInfo::Kind::Password ||
               c.kind == ControlInfo::Kind::Textarea;
      });
      page_.live_focus_styles = (live_mask & 4u) != 0 && !page_.controls.empty();
      page_.live_text_styles = (live_mask & 2u) != 0 && has_text;
    }
    return std::move(page_);
  }

 private:
  // The first <base href> in tree order sets the document base URL used to
  // resolve relative links and form actions (HTML: document base URL).
  void apply_base_element(const Node* n, int depth) {
    if (n == nullptr || depth > kMaxDepth || !base_pending_) return;
    if (n->type == NodeType::Element && n->ns == Namespace::Html && n->name == "base" && n->has_attr("href")) {
      base_pending_ = false;
      const std::string href = *n->attr("href");
      if (!href.empty()) {
        if (const auto u = net::parse_url(href, base_ok_ ? &base_obj_ : nullptr); u) {
          base_obj_ = *u;
          base_ok_ = true;
        }
      }
      return;
    }
    for (const auto& c : n->children) apply_base_element(c.get(), depth + 1);
  }

  // ---------------------------------------------------------------- styles
  // cb_cols / cb_rows are the containing block dimensions for percentage
  // values. cb_rows == -1 means the containing block height is indefinite
  // (percentage heights then behave as auto). A negative default keeps the
  // viewport fallback for callers without layout context.
  struct StyleKey {
    const Node* node = nullptr;
    int cb_cols = 0;
    int cb_rows = 0;
    uint64_t parent_fp = 0;
    bool operator==(const StyleKey& o) const {
      return node == o.node && cb_cols == o.cb_cols && cb_rows == o.cb_rows && parent_fp == o.parent_fp;
    }
  };
  struct StyleKeyHash {
    size_t operator()(const StyleKey& k) const {
      uint64_t h = reinterpret_cast<uintptr_t>(k.node);
      h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.cb_cols)) * 0x9e3779b97f4a7c15ULL;
      h ^= static_cast<uint64_t>(static_cast<uint32_t>(k.cb_rows)) * 0xbf58476d1ce4e5b9ULL;
      h ^= k.parent_fp * 0x94d049bb133111ebULL;
      return static_cast<size_t>(h ^ (h >> 32));
    }
  };

  ComputedStyle compute_style(const Node& el, const ComputedStyle& parent, int cb_cols = 0,
                              int cb_rows = -2) const {
    const StyleKey key{&el, cb_cols, cb_rows, parent.fingerprint};
    if (const auto it = style_cache_.find(key); it != style_cache_.end()) return it->second;
    ComputedStyle st = ua_style(el, parent);
    apply_presentational_hints(el, st, width_, viewport_rows_);
    CascadeContext ctx;
    ctx.parent = &parent;
    ctx.state = &match_state_;
    ctx.percent_base_cols = std::max(1, cb_cols > 0 ? cb_cols : width_);
    ctx.percent_base_rows = cb_rows == -2 ? std::max(1, viewport_rows_) : cb_rows;
    ctx.viewport_cols = std::max(1, width_);
    ctx.viewport_rows = std::max(1, viewport_rows_);
    ctx.prefers_dark = media_.prefers_dark;
    ctx.query_containers = parent.query_containers;
    const std::string* style_attr = el.attr("style");
    const MatchedRules& matched = matched_rules(el, PseudoElement::None);
    sheet_.apply_cascade(el, st, ctx, style_attr != nullptr ? std::string_view(*style_attr) : std::string_view(),
                         &matched);
    if (st.container_type != ComputedStyle::ContainerType::None || !st.container_names.empty()) {
      auto info = std::make_shared<ComputedStyle::QueryContainerInfo>();
      info->type = st.container_type;
      info->names = st.container_names;
      const int eff_cb_cols = cb_cols > 0 ? cb_cols : width_;
      info->width_px = st.width >= 0 ? st.width * 8 : std::max(1, eff_cb_cols) * 8;
      if (st.container_type == ComputedStyle::ContainerType::Size) {
        const int eff_cb_rows = cb_rows >= 0 ? cb_rows : (cb_rows == -2 ? viewport_rows_ : 0);
        info->height_px = st.height >= 0 ? st.height * 16 : std::max(0, eff_cb_rows) * 16;
      }
      info->custom_props = st.custom_props;
      info->parent = parent.query_containers;
      st.query_containers = std::move(info);
    } else {
      st.query_containers = parent.query_containers;
    }
    detail::finalize_style(st, parent);
    st.fingerprint = style_fingerprint(st);
    style_cache_.emplace(key, st);
    return st;
  }

  term::Style run_style(const ComputedStyle& st) const {
    term::Style s;
    s.bold = st.bold || st.font_level >= 2;
    term::Color raw_fg = st.fg;
    if (st.link && raw_fg.v < 0) raw_fg = term::Color{kLinkColor};
    const term::Color content_backdrop =
        st.own_bg || !st.backdrop_filters.empty() ? st.paint_backdrop : st.paint_bg;
    s.fg = raw_fg.v >= 0 ? apply_color_filters(raw_fg, st.eff_filters, content_backdrop, st.eff_opacity) : raw_fg;
    if (s.fg.v >= 0 && st.mix_blend_mode != BlendMode::Normal && content_backdrop.v >= 0) {
      s.fg = apply_blend_mode(s.fg, content_backdrop, st.mix_blend_mode, 1.0);
    }
    s.dim = st.dim && !(raw_fg.v >= 0 && content_backdrop.v >= 0);
    if (!st.deco_color_transparent && !(st.deco_thickness_kind == TextDecorationThicknessKind::Length &&
                                        st.deco_thickness_px <= 0.0)) {
      s.underline = st.underline;
      s.strike = st.strike;
      s.overline = st.overline;
    }
    if (st.deco_color_current) {
      s.decoration_color = s.fg;
    } else if (st.deco_color.v >= 0) {
      s.decoration_color = paint_color(st, st.deco_color, content_backdrop);
    } else {
      s.decoration_color = st.deco_color;
    }
    switch (st.deco_style) {
      case TextDecorationStyle::Solid: s.decoration_style = term::DecorationStyle::Solid; break;
      case TextDecorationStyle::Double: s.decoration_style = term::DecorationStyle::Double; break;
      case TextDecorationStyle::Dotted: s.decoration_style = term::DecorationStyle::Dotted; break;
      case TextDecorationStyle::Dashed: s.decoration_style = term::DecorationStyle::Dashed; break;
      case TextDecorationStyle::Wavy: s.decoration_style = term::DecorationStyle::Wavy; break;
    }
    if (st.deco_thickness_kind == TextDecorationThicknessKind::Length) {
      const int cells = static_cast<int>(std::lround(st.deco_thickness_px / 8.0));
      s.decoration_thickness = std::clamp(cells < 1 ? 1 : cells, 1, 4);
    } else {
      s.decoration_thickness = 1;
    }
    if (!st.underline_offset_auto) {
      const int cells = static_cast<int>(std::lround(st.underline_offset_px / 8.0));
      s.underline_offset = std::clamp(cells, -8, 8);
    } else {
      s.underline_offset = 0;
    }
    switch (st.deco_skip_ink) {
      case TextDecorationSkipInk::Auto: s.decoration_skip_ink = term::DecorationSkipInk::Auto; break;
      case TextDecorationSkipInk::None: s.decoration_skip_ink = term::DecorationSkipInk::None; break;
      case TextDecorationSkipInk::All: s.decoration_skip_ink = term::DecorationSkipInk::All; break;
    }
    s.bg = (!st.backdrop_filters.empty() && !st.own_bg) ? st.paint_backdrop : st.paint_bg;
    return s;
  }

  static term::Color paint_color(const ComputedStyle& st, term::Color raw, term::Color backdrop) {
    if (raw.v < 0) return raw;
    term::Color painted = apply_color_filters(raw, st.eff_filters, backdrop, st.eff_opacity);
    if (painted.v >= 0 && st.mix_blend_mode != BlendMode::Normal && backdrop.v >= 0) {
      painted = apply_blend_mode(painted, backdrop, st.mix_blend_mode, 1.0);
    }
    return painted;
  }

  // ------------------------------------------------------------- resources
  int add_link(const Node& el) {
    const std::string* href = el.attr("href");
    if (href == nullptr || href->empty()) return -1;
    if (page_.links.size() >= kMaxLinks) return -1;
    LinkInfo li;
    li.node = &el;
    li.href = *href;
    const std::string lo = to_lower(trim_view(*href));
    if (lo.empty() || lo.rfind("javascript:", 0) == 0) {
      li.resolved.clear();
    } else if (const auto parsed = net::parse_url(*href, base_ok_ ? &base_obj_ : nullptr); parsed) {
      li.resolved = parsed->serialize();
    } else {
      li.resolved = *href;
    }
    const int idx = static_cast<int>(page_.links.size());
    page_.links.push_back(std::move(li));
    return idx;
  }

  int add_form(const Node& el) {
    FormInfo fi;
    fi.node = &el;
    const std::string* action = el.attr("action");
    fi.action = action != nullptr ? *action : std::string();
    const std::string target = fi.action.empty() ? base_url_ : fi.action;
    std::string resolved;
    if (const auto u = net::parse_url(target, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
    else resolved = target;
    fi.resolved_action = resolved;
    const std::string* method = el.attr("method");
    fi.method = (method != nullptr && iequals(trim_view(*method), "post")) ? "post" : "get";
    const int idx = static_cast<int>(page_.forms.size());
    page_.forms.push_back(std::move(fi));
    return idx;
  }

  void record_control(const Node* el, int idx) {
    if (idx < 0 || el == nullptr) return;
    node_to_control_[el] = idx;
    if (static_cast<int>(control_nodes_.size()) <= idx) control_nodes_.resize(static_cast<size_t>(idx) + 1, nullptr);
    control_nodes_[static_cast<size_t>(idx)] = el;
    if (static_cast<int>(page_.controls.size()) > idx) page_.controls[static_cast<size_t>(idx)].node = el;
  }

  // Adds a control; def is the initial value used when state has no entry yet.
  int add_control(ControlInfo info, PageState::Value def) {
    if (page_.controls.size() >= kMaxControls) return -1;
    const int idx = static_cast<int>(page_.controls.size());
    page_.controls.push_back(std::move(info));
    while (state_.values.size() <= static_cast<size_t>(idx)) state_.values.push_back(std::move(def));
    return idx;
  }

  // ---------------------------------------------------- inline item helpers
  void push_text(std::string text, const term::Style& st, int link, int control, bool widget, bool field,
                 std::vector<TextShadowPaint> shadows = {}) {
    if (text.empty()) return;
    if (link < 0 && control < 0) link = cur_link_;
    InlineItem it;
    it.kind = InlineItem::Kind::Text;
    it.text = std::move(text);
    it.st = st;
    it.link = link;
    it.control = control;
    it.widget = widget;
    it.field = field;
    it.node = cur_node_;
    it.text_shadows = std::move(shadows);
    pend_.push_back(std::move(it));
  }

  void push_atom(std::string text, const term::Style& st, int link, int control, bool widget, bool field,
                 bool caret = false, std::vector<TextShadowPaint> shadows = {},
                 const Node* node_override = nullptr) {
    if (text.empty()) return;
    if (link < 0 && control < 0) link = cur_link_;
    InlineItem it;
    it.kind = InlineItem::Kind::Atom;
    it.text = std::move(text);
    it.st = st;
    it.link = link;
    it.control = control;
    it.widget = widget;
    it.field = field;
    it.caret = caret;
    it.node = node_override != nullptr ? node_override : cur_node_;
    it.text_shadows = std::move(shadows);
    pend_.push_back(std::move(it));
  }

  void push_break() {
    InlineItem it;
    it.kind = InlineItem::Kind::Break;
    pend_.push_back(std::move(it));
  }

  void push_leader(std::string pattern, const term::Style& st, int link, int control, bool widget, bool field) {
    if (pattern.empty()) return;
    if (link < 0 && control < 0) link = cur_link_;
    InlineItem it;
    it.kind = InlineItem::Kind::Leader;
    it.text = std::move(pattern);
    it.st = st;
    it.link = link;
    it.control = control;
    it.widget = widget;
    it.field = field;
    it.node = cur_node_;
    pend_.push_back(std::move(it));
  }

  std::vector<TextShadowPaint> resolve_text_shadows(const ComputedStyle& st) const {
    std::vector<TextShadowPaint> out;
    if (st.text_shadows.empty()) return out;
    for (const Shadow& sh : st.text_shadows) {
      if (sh.transparent || sh.alpha <= 0.0) continue;
      term::Color raw = sh.current_color ? st.fg : sh.color;
      if (sh.current_color && st.link && raw.v < 0) raw = term::Color{kLinkColor};
      if (raw.v < 0) continue;
      term::Color filtered = apply_color_filters(raw, st.eff_filters, term::Color{-1}, 1.0);
      if (filtered.v < 0) continue;
      double alpha = sh.alpha * st.eff_opacity;
      for (const FilterFunction& f : st.eff_filters) {
        if (f.kind == FilterKind::Opacity) alpha *= std::clamp(f.value, 0.0, 1.0);
      }
      if (alpha <= 0.0) continue;
      TextShadowPaint p;
      p.dx = static_cast<int>(std::lround(sh.x / 8.0));
      p.dy = static_cast<int>(std::lround(sh.y / 16.0));
      p.blur_x = static_cast<int>(std::lround(std::max(0.0, sh.blur) / 8.0));
      p.blur_y = static_cast<int>(std::lround(std::max(0.0, sh.blur) / 16.0));
      p.color = filtered;
      p.alpha = std::clamp(alpha, 0.0, 1.0);
      out.push_back(p);
    }
    return out;
  }

  // ------------------------------------------------------------ text nodes
  void add_text(const std::string& raw, const ComputedStyle& st) {
    if (raw.empty()) return;
    if (st.font_size_px <= 0) return;
    if (!st.visible || st.fg_transparent) {
      // visibility:hidden keeps the text's advance (layout) but paints nothing.
      if (st.pre_space) {
        size_t i = 0;
        while (i < raw.size()) {
          const size_t nl = raw.find('\n', i);
          const size_t end = nl == std::string::npos ? raw.size() : nl;
          const std::string seg = raw.substr(i, end - i);
          if (!seg.empty()) {
            term::Style ws;
            ws.bg = st.paint_bg;
            push_atom(std::string(static_cast<size_t>(cells_of(seg)), ' '), ws, -1, -1, false, false);
          }
          if (nl == std::string::npos) break;
          push_break();
          i = nl + 1;
        }
        return;
      }
      const std::string col = collapse_ws(raw);
      if (col.empty()) return;
      const int w = cells_of(col);
      if (w > 0) {
        term::Style ws;
        ws.bg = st.paint_bg;
        push_atom(std::string(static_cast<size_t>(w), ' '), ws, -1, -1, false, false);
      }
      return;
    }
    const term::Style rs = run_style(st);
    const std::vector<TextShadowPaint> shadows = resolve_text_shadows(st);
    std::string transformed;
    std::string_view src = raw;
    const TextTransform tt = st.transform;
    if (tt != TextTransform::None || st.small_caps) {
      transformed = apply_text_transform(raw, tt, st.small_caps);
      src = transformed;
    }
    auto spacing = [&](const std::string& seg) -> std::string {
      if (st.letter_spacing <= 0) return seg;
      std::string out;
      size_t i = 0;
      bool first = true;
      while (i < seg.size()) {
        const size_t s0 = i;
        const char32_t cp = term::next_cp(seg, i);
        if (cp == U' ') {
          out.push_back(' ');
          continue;
        }
        if (!first) out.append(static_cast<size_t>(st.letter_spacing), ' ');
        first = false;
        out.append(seg.substr(s0, i - s0));
      }
      return out;
    };
    if (st.pre_space) {
      // Preserved whitespace: split on newlines; expand tabs to tab-size stops.
      std::string seg;
      int col = 0;
      const int tabw = std::max(1, st.tab_size);
      auto flush_seg = [&]() {
        if (!seg.empty()) {
          const std::string sp = spacing(seg);
          push_atom(sp, rs, -1, -1, false, false, false, shadows);
        }
        seg.clear();
      };
      for (size_t i = 0; i < src.size(); ++i) {
        const char c = src[i];
        if (c == '\n') {
          flush_seg();
          push_break();
          col = 0;
        } else if (c == '\r') {
          continue;
        } else if (c == '\t') {
          const int spaces = tabw - (col % tabw);
          seg.append(static_cast<size_t>(spaces), ' ');
          col += spaces;
        } else if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) == 0x7F) {
          continue;
        } else {
          if ((static_cast<unsigned char>(c) & 0xC0) != 0x80) col += 1;
          seg.push_back(c);
        }
      }
      flush_seg();
      return;
    }
    // Normal / pre-line: collapse ASCII whitespace to single spaces; pre-line
    // keeps newlines as line breaks.
    std::string out;
    for (size_t i = 0; i < src.size(); ++i) {
      const char c = src[i];
      if (c == '\n' && st.pre_line) {
        if (!out.empty()) {
          push_text(spacing(out), rs, -1, -1, false, false, shadows);
          out.clear();
        }
        push_break();
      } else if (is_space(c)) {
        if (out.empty() || out.back() != ' ') out.push_back(' ');
      } else if (static_cast<unsigned char>(c) >= 0x20 && static_cast<unsigned char>(c) != 0x7F) {
        out.push_back(c);
      }
    }
    if (!out.empty()) push_text(spacing(out), rs, -1, -1, false, false, shadows);
  }

  // --------------------------------------------------------------- wrapping
  struct LineBuild {
    std::vector<PageRun> runs;
    int width = 0;
  };

  static void append_run(LineBuild& lb, const PageRun& run) {
    if (run.text.empty()) return;
    if (!run.leader && !lb.runs.empty() && !lb.runs.back().leader && lb.runs.back().style == run.style &&
        lb.runs.back().link == run.link && lb.runs.back().control == run.control &&
        lb.runs.back().node == run.node &&
        lb.runs.back().widget == run.widget && lb.runs.back().field_text == run.field_text &&
        lb.runs.back().caret == run.caret && lb.runs.back().text_shadows == run.text_shadows) {
      lb.runs.back().text += run.text;
      lb.runs.back().field_text = lb.runs.back().field_text || run.field_text;
    } else {
      lb.runs.push_back(run);
    }
    if (!run.leader) lb.width += cells_of(run.text);
  }

  static std::string leader_fill(std::string_view pattern, int want) {
    if (want <= 0 || pattern.empty()) return {};
    std::string out;
    int w = 0;
    while (w < want) {
      size_t i = 0;
      bool progressed = false;
      while (i < pattern.size()) {
        const size_t s0 = i;
        const char32_t cp = term::next_cp(pattern, i);
        const int cw = term::char_width(cp);
        if (cw <= 0) continue;
        if (w + cw > want) break;
        out.append(pattern.substr(s0, i - s0));
        w += cw;
        progressed = true;
      }
      if (!progressed) break;
    }
    return out;
  }

  static void expand_leaders(LineBuild& lb, int line_avail) {
    size_t count = 0;
    for (const PageRun& r : lb.runs) {
      if (r.leader) ++count;
    }
    if (count == 0) return;
    const int room = std::max(0, line_avail - lb.width);
    const int base = room / static_cast<int>(count);
    const int rem = room % static_cast<int>(count);
    size_t idx = 0;
    for (auto it = lb.runs.begin(); it != lb.runs.end();) {
      if (!it->leader) {
        ++it;
        continue;
      }
      const int want = base + (static_cast<int>(idx) < rem ? 1 : 0);
      ++idx;
      it->text = leader_fill(it->text, want);
      if (it->text.empty()) {
        it = lb.runs.erase(it);
        continue;
      }
      lb.width += cells_of(it->text);
      ++it;
    }
  }

  int scope_base_y() const {
    if (scopes_.empty()) return 0;
    return scopes_.back().base_y;
  }
  int scope_x_off() const {
    if (scopes_.empty()) return 0;
    return scopes_.back().x_off;
  }

  // Shortens the line interval [l, r) (sink-local columns) for floats active
  // at absolute BFC row abs_y.
  void line_room(const Flow& flow, int abs_y, int& l, int& r) const {
    l = flow.base;
    r = flow.base + flow.avail;
    if (scopes_.empty() || scopes_.back().bfc == nullptr) return;
    const LayoutScope& sc = scopes_.back();
    const BfcCtx* bfc = sc.bfc;
    for (const FloatRect& f : bfc->floats) {
      if (abs_y < f.top || abs_y >= f.bottom) continue;
      const int fl = f.left - sc.x_off;
      const int fr = f.right - sc.x_off;
      if (fr <= l || fl >= r) continue;
      if (f.left_side) l = std::max(l, fr);
      else r = std::min(r, fl);
    }
    if (r < l) r = l;
  }

  int clear_target_y(int abs_y, ClearMode cm) const {
    if (cm == ClearMode::None || scopes_.empty() || scopes_.back().bfc == nullptr) return abs_y;
    int target = abs_y;
    for (const FloatRect& f : scopes_.back().bfc->floats) {
      if (cm == ClearMode::Left && !f.left_side) continue;
      if (cm == ClearMode::Right && f.left_side) continue;
      if (f.bottom > target) target = f.bottom;
    }
    return target;
  }

  // Pushes empty lines until the sink reaches absolute BFC row target_y.
  void advance_to_abs_y(int target_y) {
    if (scopes_.empty()) return;
    const int cur = scope_base_y() + static_cast<int>(out_->size());
    for (int y = cur; y < target_y && static_cast<int>(out_->size()) < static_cast<int>(kMaxLines); ++y) out_->push_back(PageLine{});
  }

  void clear_shift(ClearMode cm) {
    if (cm == ClearMode::None || scopes_.empty()) return;
    const int cur = scope_base_y() + static_cast<int>(out_->size());
    advance_to_abs_y(clear_target_y(cur, cm));
  }

  // First BFC row at or below the current position where no float overlaps the
  // whole flow width (used by tables and other BFC roots to avoid floats).
  int avoid_floats_y(const Flow& flow) const {
    int y = scope_base_y() + static_cast<int>(out_->size());
    if (scopes_.empty() || scopes_.back().bfc == nullptr) return y;
    const LayoutScope& sc = scopes_.back();
    const int abs_left = sc.x_off + flow.base;
    const int abs_right = abs_left + std::max(1, flow.avail);
    for (int guard = 0; guard < 1000; ++guard) {
      int next = y;
      for (const FloatRect& f : sc.bfc->floats) {
        if (f.right <= abs_left || f.left >= abs_right) continue;
        if (f.top <= y && y < f.bottom) next = std::max(next, f.bottom);
      }
      if (next == y) break;
      y = next;
    }
    return y;
  }

  // Composites float layers onto a line sink; layers may extend the sink.
  // Positioned layers are painted in ascending z-index order, keeping
  // document order for equal z-index (stable sort).
  void composite_layers(std::vector<PageLine>& target, const std::vector<FloatLayer>& layers) const {
    std::vector<const FloatLayer*> ordered;
    ordered.reserve(layers.size());
    for (const FloatLayer& layer : layers) ordered.push_back(&layer);
    if (ordered.size() > 1) {
      std::stable_sort(ordered.begin(), ordered.end(),
                       [](const FloatLayer* a, const FloatLayer* b) { return a->z < b->z; });
    }
    for (const FloatLayer* lp : ordered) {
      const FloatLayer& layer = *lp;
      if (layer.x < 0) continue;
      const int need = layer.y + static_cast<int>(layer.lines.size());
      if (need > static_cast<int>(target.size())) target.resize(static_cast<size_t>(std::max(0, need)));
      for (size_t i = 0; i < layer.lines.size(); ++i) {
        const int ty = layer.y + static_cast<int>(i);
        if (ty < 0 || ty >= static_cast<int>(kMaxLines) || ty >= static_cast<int>(target.size())) continue;
        int cursor = layer.x;
        for (const PageRun& r : layer.lines[i].runs) {
          place_run_at(target[static_cast<size_t>(ty)], cursor, r);
          cursor += cells_of(r.text);
        }
      }
    }
  }

  // Finishes one line: pads to line_base and aligns within line_avail. Empty
  // lines are stored without padding.
  void emit_line(LineBuild& lb, const Flow& flow, int line_base, int line_avail, bool blank_ok) {
    PageLine line;
    if (!lb.runs.empty() || blank_ok) {
      int offset = 0;
      if (lb.width > 0) {
        const int room = std::max(0, line_avail - lb.width);
        TextAlign align = flow.align;
        if (flow.align_last != TextAlignLast::Auto) {
          switch (flow.align_last) {
            case TextAlignLast::Auto: break;
            case TextAlignLast::Start: align = flow.rtl ? TextAlign::Right : TextAlign::Left; break;
            case TextAlignLast::End: align = flow.rtl ? TextAlign::Left : TextAlign::Right; break;
            case TextAlignLast::Left: align = TextAlign::Left; break;
            case TextAlignLast::Right: align = TextAlign::Right; break;
            case TextAlignLast::Center: align = TextAlign::Center; break;
            case TextAlignLast::Justify: align = TextAlign::Justify; break;
            case TextAlignLast::MatchParent: break;
          }
        }
        if (align == TextAlign::Center) offset = room / 2;
        else if (align == TextAlign::Right) offset = room;
      }
      const int pad = lb.runs.empty() ? 0 : line_base + offset;
      if (pad > 0) {
        PageRun pr;
        pr.text.assign(static_cast<size_t>(pad), ' ');
        pr.style.bg = flow.bg;
        line.runs.push_back(std::move(pr));
      }
      for (auto& r : lb.runs) line.runs.push_back(std::move(r));
    }
    lb.runs.clear();
    lb.width = 0;
    out_->push_back(std::move(line));
  }

  // Wraps the pending inline items into lines and appends them to out_.
  void flush() {
    if (pend_.empty()) return;
    const Flow flow = cur_flow_;
    const int word_gap = 1 + std::max(0, flow.word_spacing);
    const int start_abs_y = scope_base_y() + static_cast<int>(out_->size());

    struct WrappedLine {
      LineBuild lb;
      int line_left = 0;
      int line_avail = 1;
      int skipped_before = 0;
      bool last = false;
    };

    auto count_words = [](const LineBuild& lb) -> int {
      int words = 0;
      bool in_word = false;
      for (const PageRun& r : lb.runs) {
        for (char c : r.text) {
          if (c == ' ' || c == '\t') {
            in_word = false;
          } else if (!in_word) {
            in_word = true;
            ++words;
          }
        }
      }
      return words;
    };

    auto build_wrapped = [&](int target_avail, std::vector<WrappedLine>& result, int& trailing_skipped) {
      result.clear();
      trailing_skipped = 0;
      LineBuild lb;
      PendingSpace space;
      int left_extra = flow.first_indent != 0 ? flow.first_indent : 0;
      bool first_line = true;
      int line_left = flow.base;
      int line_right = flow.base + flow.avail;
      int full_avail = std::max(1, flow.avail);
      int line_avail = full_avail;
      int sim_lines = 0;
      int pending_skipped = 0;

      auto refresh_line = [&]() {
        pending_skipped = 0;
        for (int guard = 0; guard < 20000; ++guard) {
          const int abs_y = start_abs_y + sim_lines + pending_skipped;
          int l = flow.base;
          int r = flow.base + flow.avail;
          line_room(flow, abs_y, l, r);
          if (flow.nowrap || l < r) {
            line_left = l + (first_line ? left_extra : 0);
            line_right = r;
            full_avail = flow.nowrap ? 1000000 : std::max(1, line_right - line_left);
            line_avail = flow.nowrap ? 1000000
                                     : (target_avail > 0 ? std::min(full_avail, target_avail) : full_avail);
            return;
          }
          // The whole row is blocked by floats: skip it.
          ++pending_skipped;
          if (static_cast<int>(out_->size()) + sim_lines + pending_skipped >= static_cast<int>(kMaxLines)) break;
        }
        line_left = flow.base + (first_line ? left_extra : 0);
        line_right = flow.base + flow.avail;
        full_avail = flow.nowrap ? 1000000 : std::max(1, line_right - line_left);
        line_avail = flow.nowrap ? 1000000
                                 : (target_avail > 0 ? std::min(full_avail, target_avail) : full_avail);
      };
      refresh_line();

      auto finish_line = [&](bool last) {
        sim_lines += pending_skipped;
        WrappedLine wl;
        wl.lb = std::move(lb);
        wl.line_left = line_left;
        // white-space: nowrap uses a large wrapping width so text never breaks,
        // but alignment and background fill must stay inside the real line box.
        wl.line_avail = flow.nowrap ? std::max(1, flow.avail - (line_left - flow.base)) : full_avail;
        wl.skipped_before = pending_skipped;
        wl.last = last;
        result.push_back(std::move(wl));
        lb = LineBuild{};
        pending_skipped = 0;
        ++sim_lines;
        if (!last && flow.line_height >= 2) ++sim_lines;
      };
      auto new_line = [&]() {
        finish_line(false);
        left_extra = 0;
        first_line = false;
        refresh_line();
      };

      auto place_chunked = [&](std::string_view text, const InlineItem& it) {
        // Unbreakable text wider than a whole line: split at cell boundaries.
        size_t i = 0;
        std::string chunk;
        int cw = 0;
        while (i < text.size()) {
          const size_t start = i;
          const char32_t cp = term::next_cp(text, i);
          const int cwid = std::max(1, term::char_width(cp));
          if (cw > 0 && cw + cwid > line_avail) {
            PageRun r;
            r.text = chunk;
            r.style = it.st;
            r.link = it.link;
            r.control = it.control;
            r.node = it.node;
            r.widget = it.widget;
            r.field_text = it.field;
            r.caret = it.caret;
            r.text_shadows = it.text_shadows;
            append_run(lb, r);
            chunk.clear();
            cw = 0;
            new_line();
          }
          chunk.append(text.substr(start, i - start));
          cw += cwid;
        }
        if (!chunk.empty()) {
          PageRun r;
          r.text = chunk;
          r.style = it.st;
          r.link = it.link;
          r.control = it.control;
          r.node = it.node;
          r.widget = it.widget;
          r.field_text = it.field;
          r.caret = it.caret;
          r.text_shadows = it.text_shadows;
          append_run(lb, r);
        }
      };

      auto place_word = [&](std::string_view word, const InlineItem& it) {
        const int w = cells_of(word);
        if (w == 0) return;
        const int sp = space.active ? space.width : 0;
        if (flow.break_anywhere && !flow.nowrap && lb.width > 0 && lb.width + sp + w > line_avail) {
          // Break the word greedily at cell boundaries, filling the current line.
          if (space.active) {
            if (lb.width + space.width <= line_avail) {
              PageRun sr;
              sr.text.assign(static_cast<size_t>(space.width), ' ');
              sr.style = space.st;
              sr.link = space.link;
              sr.control = space.control;
              sr.node = space.node;
              sr.widget = space.widget;
              sr.field_text = space.field;
              sr.text_shadows = space.text_shadows;
              append_run(lb, sr);
            }
            space.active = false;
          }
          size_t i = 0;
          std::string chunk;
          int cw = 0;
          while (i < word.size()) {
            const size_t s0 = i;
            const char32_t cp = term::next_cp(word, i);
            const int cwid = std::max(1, term::char_width(cp));
            if (cw > 0 && lb.width + cw + cwid > line_avail) {
              PageRun r;
              r.text = chunk;
              r.style = it.st;
              r.link = it.link;
              r.control = it.control;
              r.node = it.node;
              r.widget = it.widget;
              r.field_text = it.field;
              r.caret = it.caret;
              r.text_shadows = it.text_shadows;
              append_run(lb, r);
              chunk.clear();
              cw = 0;
              new_line();
            }
            chunk.append(word.substr(s0, i - s0));
            cw += cwid;
          }
          if (!chunk.empty()) {
            PageRun r;
            r.text = chunk;
            r.style = it.st;
            r.link = it.link;
            r.control = it.control;
            r.node = it.node;
            r.widget = it.widget;
            r.field_text = it.field;
            r.caret = it.caret;
            r.text_shadows = it.text_shadows;
            append_run(lb, r);
          }
          return;
        }
        if (lb.width > 0 && lb.width + sp + w > line_avail) {
          space.active = false;
          new_line();
        }
        if (space.active && lb.width > 0) {
          PageRun sr;
          sr.text.assign(static_cast<size_t>(space.width), ' ');
          sr.style = space.st;
          sr.link = space.link;
          sr.control = space.control;
          sr.node = space.node;
          sr.widget = space.widget;
          sr.field_text = space.field;
          sr.text_shadows = space.text_shadows;
          append_run(lb, sr);
        }
        space.active = false;
        if (w > line_avail && lb.width == 0) {
          place_chunked(word, it);
          return;
        }
        PageRun r;
        r.text = std::string(word);
        r.style = it.st;
        r.link = it.link;
        r.control = it.control;
        r.node = it.node;
        r.widget = it.widget;
        r.field_text = it.field;
        r.caret = it.caret;
        r.text_shadows = it.text_shadows;
        append_run(lb, r);
      };

      for (const InlineItem& it : pend_) {
        if (it.kind == InlineItem::Kind::Break) {
          space.active = false;
          new_line();
          continue;
        }
        if (it.kind == InlineItem::Kind::Text) {
          size_t i = 0;
          const std::string& t = it.text;
          while (i < t.size()) {
            if (t[i] == ' ') {
              if (lb.width > 0 || !lb.runs.empty()) {
                space.active = true;
                space.width = word_gap;
                space.st = it.st;
                space.link = it.link;
                space.control = it.control;
                space.node = it.node;
                space.widget = it.widget;
                space.field = it.field;
                space.text_shadows = it.text_shadows;
              }
              ++i;
              continue;
            }
            size_t j = i;
            while (j < t.size() && t[j] != ' ') ++j;
            place_word(std::string_view(t).substr(i, j - i), it);
            i = j;
          }
          continue;
        }
        if (it.kind == InlineItem::Kind::Leader) {
          space.active = false;
          PageRun r;
          r.text = it.text;
          r.style = it.st;
          r.link = it.link;
          r.control = it.control;
          r.node = it.node;
          r.widget = it.widget;
          r.field_text = it.field;
          r.caret = it.caret;
          r.text_shadows = it.text_shadows;
          r.leader = true;
          append_run(lb, r);
          continue;
        }
        // Atom: unbreakable, but a pending collapsed space before it is kept
        // when it fits on the current line.
        const int w = cells_of(it.text);
        if (w == 0) {
          space.active = false;
          continue;
        }
        if (space.active && lb.width > 0) {
          if (lb.width + space.width + w > line_avail) {
            new_line();
          } else {
            PageRun sr;
            sr.text.assign(static_cast<size_t>(space.width), ' ');
            sr.style = space.st;
            sr.link = -1;
            sr.control = -1;
            sr.node = space.node;
            sr.text_shadows = space.text_shadows;
            append_run(lb, sr);
          }
        }
        space.active = false;
        if (lb.width > 0 && lb.width + w > line_avail) new_line();
        // Form controls are replaced, single-line boxes: if they do not fit
        // the available width they overflow (and are clipped by an ancestor)
        // instead of being split across rows.
        if (w > line_avail && lb.width == 0 && it.control < 0) {
          place_chunked(it.text, it);
        } else {
          PageRun r;
          r.text = it.text;
          r.style = it.st;
          r.link = it.link;
          r.control = it.control;
          r.node = it.node;
          r.widget = it.widget;
          r.field_text = it.field;
          r.caret = it.caret;
          r.text_shadows = it.text_shadows;
          append_run(lb, r);
        }
      }
      if (!lb.runs.empty()) finish_line(true);
      else trailing_skipped = pending_skipped;
    };

    std::vector<WrappedLine> wrapped;
    int trailing_skipped = 0;
    build_wrapped(0, wrapped, trailing_skipped);

    const bool can_rewrap = !flow.nowrap && !flow.pre_space &&
                            (flow.text_wrap == TextWrap::Balance || flow.text_wrap == TextWrap::Pretty);
    const int normal_count = static_cast<int>(wrapped.size());
    int max_lw = 0;
    for (const WrappedLine& wl : wrapped) max_lw = std::max(max_lw, wl.lb.width);
    const bool pretty_short_last = flow.text_wrap == TextWrap::Pretty && normal_count > 1 &&
        wrapped.back().lb.width * 2 < max_lw;
    const bool want_rewrap = can_rewrap && normal_count > 1 && normal_count <= 200 &&
        pend_.size() <= 4000 &&
        (flow.text_wrap == TextWrap::Balance || count_words(wrapped.back().lb) == 1 || pretty_short_last);
    if (want_rewrap) {
      int min_w = 1;
      int cur_word_w = 0;
      for (const InlineItem& it : pend_) {
        if (it.kind == InlineItem::Kind::Break) {
          cur_word_w = 0;
        } else if (it.kind == InlineItem::Kind::Text) {
          size_t i = 0;
          const std::string& t = it.text;
          while (i < t.size()) {
            if (t[i] == ' ') {
              cur_word_w = 0;
              ++i;
              continue;
            }
            size_t j = i;
            while (j < t.size() && t[j] != ' ') ++j;
            cur_word_w += cells_of(std::string_view(t).substr(i, j - i));
            min_w = std::max(min_w, cur_word_w);
            i = j;
          }
        } else if (it.kind != InlineItem::Kind::Leader) {
          cur_word_w += cells_of(it.text);
          min_w = std::max(min_w, cur_word_w);
        }
      }
      const bool has_floats = !scopes_.empty() && scopes_.back().bfc != nullptr &&
                              !scopes_.back().bfc->floats.empty();
      const int max_w = std::min(std::max(1, flow.avail),
                                 has_floats ? std::max(1, flow.avail) : std::max(min_w, max_lw));
      min_w = std::clamp(min_w, 1, max_w);

      auto score_wrap = [&](const std::vector<WrappedLine>& cand) -> double {
        if (static_cast<int>(cand.size()) != normal_count || cand.empty()) return 1e30;
        double mean = 0.0;
        for (const WrappedLine& wl : cand) mean += static_cast<double>(wl.lb.width);
        mean /= static_cast<double>(cand.size());
        double score = 0.0;
        for (const WrappedLine& wl : cand) {
          const double d = static_cast<double>(wl.lb.width) - mean;
          score += d * d;
        }
        if (flow.text_wrap == TextWrap::Pretty) {
          const int last_words = count_words(cand.back().lb);
          if (last_words < 2) score += 1e7;
          const double shortfall = static_cast<double>(max_lw - cand.back().lb.width);
          if (shortfall > 0.0) score += shortfall * shortfall * 4.0;
          if (cand.size() >= 2 && count_words(cand[cand.size() - 2].lb) == 1) score += 2e4;
        }
        return score;
      };
      std::vector<WrappedLine> cand;
      int cand_skip = 0;
      std::vector<WrappedLine> best;
      int best_skip = 0;
      double best_score = 1e30;
      build_wrapped(max_w, cand, cand_skip);
      if (static_cast<int>(cand.size()) == normal_count) {
        // Greedy line count is monotonic in the usable width, so binary search
        // the narrowest width that keeps the normal line count. That width is
        // the balanced start; then score a bounded window of wider candidates
        // (including pretty last-line penalties) instead of scanning every
        // column up to the block width.
        int lo = min_w, hi = max_w;
        while (lo < hi) {
          const int mid = lo + (hi - lo) / 2;
          build_wrapped(mid, cand, cand_skip);
          if (static_cast<int>(cand.size()) <= normal_count) hi = mid;
          else lo = mid + 1;
        }
        const int start_w = lo;
        int attempts = std::min(48, max_w - start_w + 1);
        if (pend_.size() > 0 && attempts > 300000 / static_cast<int>(pend_.size() + 1)) {
          attempts = std::max(1, 300000 / static_cast<int>(pend_.size() + 1));
        }
        for (int a = 0; a < attempts; ++a) {
          const int w = start_w + a;
          build_wrapped(w, cand, cand_skip);
          const double sc = score_wrap(cand);
          if (sc < best_score) {
            best_score = sc;
            best = cand;
            best_skip = cand_skip;
          }
        }
      }
      if (!best.empty()) {
        wrapped = std::move(best);
        trailing_skipped = best_skip;
      }
    }

    for (WrappedLine& wl : wrapped) {
      for (int k = 0; k < wl.skipped_before; ++k) out_->push_back(PageLine{});
      LineBuild& lb = wl.lb;
      const int line_left = wl.line_left;
      const int line_avail = wl.line_avail;
      const bool last = wl.last;
      const int leader_avail = flow.nowrap ? std::max(1, flow.avail - (line_left - flow.base)) : line_avail;
      expand_leaders(lb, leader_avail);
      if (flow.align == TextAlign::Justify && !last && flow.text_justify != TextJustify::None && lb.width > 0) {
        const int room = line_avail - lb.width;
        if (room > 0) {
          int slots = 0;
          if (flow.text_justify == TextJustify::InterCharacter) {
            int chars = 0;
            for (const PageRun& r : lb.runs) {
              size_t pos = 0;
              while (pos < r.text.size()) { (void)term::next_cp(r.text, pos); ++chars; }
            }
            slots = std::max(0, chars - 1);
          } else {
            for (const PageRun& r : lb.runs) for (char c : r.text) if (c == ' ') ++slots;
          }
          if (slots > 0) {
            const int base = room / slots;
            const int rem = room % slots;
            int si = 0;
            for (PageRun& r : lb.runs) {
              std::string nt;
              nt.reserve(r.text.size() + static_cast<size_t>(room));
              size_t pos = 0;
              while (pos < r.text.size()) {
                const size_t before = pos;
                (void)term::next_cp(r.text, pos);
                nt.append(r.text, before, pos - before);
                const bool slot = flow.text_justify == TextJustify::InterCharacter
                                      ? true
                                      : r.text[before] == ' ';
                if (slot) {
                  const bool final_char = flow.text_justify == TextJustify::InterCharacter &&
                                          &r == &lb.runs.back() && pos == r.text.size();
                  if (!final_char) nt.append(static_cast<size_t>(base + (si < rem ? 1 : 0)), ' ');
                  ++si;
                }
              }
              r.text = std::move(nt);
            }
            lb.width += room;
          }
        }
      }
      bidi_reorder_runs(lb.runs, flow.rtl);
      Flow line_flow = flow;
      if (flow.text_justify == TextJustify::None && line_flow.align == TextAlign::Justify)
        line_flow.align = line_flow.rtl ? TextAlign::Right : TextAlign::Left;
      if (last && flow.align_last == TextAlignLast::MatchParent) {
        line_flow.align_last = flow.align == TextAlign::Center ? TextAlignLast::Center
                               : flow.align == TextAlign::Right ? TextAlignLast::Right
                               : flow.align == TextAlign::Justify ? TextAlignLast::Justify
                                                                 : TextAlignLast::Left;
      }
      emit_line(lb, line_flow, line_left, line_avail, true);
      if (!last && flow.line_height >= 2) out_->push_back(PageLine{});
    }
    for (int k = 0; k < trailing_skipped; ++k) out_->push_back(PageLine{});
    pend_.clear();
  }

  // ---------------------------------------------------------- block helpers
  void push_blank_line() { out_->push_back(PageLine{}); }

  void space_before(int lines) {
    if (lines <= 0 || out_->empty()) return;
    if (!out_->back().runs.empty()) push_blank_line();
  }

  void space_after(int lines) {
    if (lines <= 0 || out_->empty()) return;
    if (!out_->back().runs.empty()) push_blank_line();
  }

  Flow child_flow(const Flow& parent, const ComputedStyle& st) const {
    Flow f;
    f.base = parent.base + st.indent;
    f.avail = std::max(1, parent.avail - st.indent);
    f.align = st.align;
    f.align_last = st.align_last;
    f.text_justify = st.text_justify;
    f.rtl = st.rtl;
    f.first_indent = st.text_indent;
    f.line_height = st.line_height;
    f.nowrap = st.nowrap;
    f.pre_space = st.pre_space;
    f.text_wrap = st.text_wrap;
    f.break_anywhere = st.break_anywhere;
    f.word_spacing = st.word_spacing;
    f.rtl = st.rtl;
    f.bg = st.paint_bg;
    return f;
  }

  // Lays out the children of container into a separate line sink using flow.
  // Assumes pend_ is empty (the caller flushed its inline content first).
  std::vector<PageLine> layout_subtree(const Node* container, const ComputedStyle& st, const Flow& flow, int depth) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    cur_flow_ = flow;
    pend_.clear();
    walk_children(container, st, depth + 1);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  // ----------------------------------------------------- generated content
  using MatchedRules = std::vector<std::pair<uint32_t, uint32_t>>;
  struct NodeMatchBox {
    std::array<MatchedRules, 16> rules;
    std::array<unsigned char, 16> ready{};
  };

  const MatchedRules& matched_rules(const Node& el, PseudoElement pe) const {
    static const MatchedRules kEmpty;
    const unsigned idx = static_cast<unsigned>(pe);
    if (idx >= 16) return kEmpty;
    NodeMatchBox& box = match_cache_[&el];
    if (!box.ready[idx]) {
      sheet_.matching_rules(el, match_state_, pe, box.rules[idx]);
      box.ready[idx] = 1;
    }
    return box.rules[idx];
  }

  ComputedStyle pseudo_style(const Node& el, const ComputedStyle& elst, PseudoElement pe,
                             const MatchedRules* prematched = nullptr) const {
    const MatchedRules& matched = prematched != nullptr ? *prematched : matched_rules(el, pe);
    ComputedStyle gst = elst;
    if (matched.empty()) return gst;
    // counter-reset/increment/set are not inherited properties, but the
    // pseudo-element style starts as a copy of the originating element.
    gst.counter_reset.clear();
    gst.counter_set.clear();
    gst.counter_increment.clear();
    gst.string_set.clear();
    CascadeContext ctx;
    ctx.parent = &elst;
    ctx.state = &match_state_;
    ctx.percent_base_cols = std::max(1, width_);
    ctx.percent_base_rows = std::max(1, viewport_rows_);
    ctx.viewport_cols = std::max(1, width_);
    ctx.viewport_rows = std::max(1, viewport_rows_);
    ctx.prefers_dark = media_.prefers_dark;
    ctx.query_containers = elst.query_containers;
    sheet_.apply_pseudo(el, gst, pe, ctx, &matched);
    return gst;
  }

  struct TargetCounterSnapshot {
    std::map<std::string, int> values;
    std::map<std::string, std::vector<int>> stacks;
  };

  const Node* find_element_by_id(std::string_view id) const {
    if (id.empty() || doc_.root == nullptr) return nullptr;
    std::vector<const Node*> stack;
    stack.push_back(doc_.root.get());
    while (!stack.empty()) {
      const Node* n = stack.back();
      stack.pop_back();
      if (n == nullptr) continue;
      if (n->type == NodeType::Element) {
        if (const std::string* v = n->attr("id"); v != nullptr && *v == id) return n;
      }
      for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
        if (*it) stack.push_back(it->get());
      }
    }
    return nullptr;
  }

  std::string target_fragment(std::string_view raw) const {
    if (raw.empty()) return {};
    if (base_ok_) {
      if (const auto u = net::parse_url(raw, &base_obj_); u && u->has_fragment && !u->fragment.empty()) {
        net::Url a = *u;
        a.has_fragment = false;
        a.fragment.clear();
        net::Url b = base_obj_;
        b.has_fragment = false;
        b.fragment.clear();
        if (a.serialize(false) == b.serialize(false)) return u->fragment;
        return {};
      }
    }
    const size_t hash = raw.find('#');
    if (hash == std::string_view::npos || hash + 1 >= raw.size()) return {};
    const std::string_view prefix = trim_view(raw.substr(0, hash));
    if (!prefix.empty() && base_ok_) return {};
    return std::string(raw.substr(hash + 1));
  }

  const TargetCounterSnapshot* target_counter_snapshot(std::string_view raw_url) const {
    std::string frag = target_fragment(raw_url);
    if (frag.empty()) return nullptr;
    auto find_snapshot = [&](const std::string& key) -> const TargetCounterSnapshot* {
      if (find_element_by_id(key) == nullptr) return nullptr;
      const auto it = target_counters_.find(key);
      return it == target_counters_.end() ? nullptr : &it->second;
    };
    if (const TargetCounterSnapshot* s = find_snapshot(frag)) return s;
    const std::string decoded = net::percent_decode(frag);
    if (decoded != frag) return find_snapshot(decoded);
    return nullptr;
  }

  struct CounterInstance {
    int value = 0;
    int depth = 0;
  };
  using CounterStacks = std::map<std::string, std::vector<CounterInstance>>;

  static void prune_counter_stacks(CounterStacks& cs, int depth) {
    for (auto& kv : cs) {
      auto& stack = kv.second;
      while (!stack.empty() && stack.back().depth > depth) stack.pop_back();
    }
  }

  static void counter_reset_op(CounterStacks& cs, const std::string& name, int value, int depth) {
    auto& stack = cs[name];
    while (!stack.empty() && stack.back().depth >= depth) stack.pop_back();
    stack.push_back(CounterInstance{value, depth});
  }

  static int implicit_counter_depth(int depth) { return depth; }

  static void counter_set_op(CounterStacks& cs, const std::string& name, int value, int depth) {
    auto& stack = cs[name];
    if (stack.empty()) stack.push_back(CounterInstance{0, implicit_counter_depth(depth)});
    stack.back().value = value;
  }

  static void counter_increment_op(CounterStacks& cs, const std::string& name, int delta, int depth) {
    auto& stack = cs[name];
    if (stack.empty()) stack.push_back(CounterInstance{0, implicit_counter_depth(depth)});
    stack.back().value += delta;
  }

  static bool has_counter_op(const std::vector<CounterOp>& ops, std::string_view name) {
    for (const CounterOp& op : ops) {
      if (op.name == name) return true;
    }
    return false;
  }

  static int attr_int(const Node& n, const char* name, int def) {
    const std::string* v = n.attr(name);
    if (v == nullptr) return def;
    std::string_view s = trim_view(*v);
    if (s.empty()) return def;
    bool neg = false;
    size_t i = 0;
    if (s[i] == '-' || s[i] == '+') {
      neg = s[i] == '-';
      ++i;
    }
    if (i >= s.size()) return def;
    long long val = 0;
    bool any = false;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      any = true;
      if (val < 1000000) val = val * 10 + (s[i] - '0');
      ++i;
    }
    if (!any || i != s.size()) return def;
    return static_cast<int>(neg ? -val : val);
  }

  static int count_direct_list_items(const Node& n) {
    int count = 0;
    for (const auto& c : n.children) {
      if (c && c->is_html("li")) ++count;
    }
    return count;
  }

  void collect_target_counters_walk(const Node* n, const ComputedStyle& pst, int depth, CounterStacks& cs,
                                    int list_step) {
    if (n == nullptr || depth > kMaxDepth) return;
    if (n->type == NodeType::Document || n->type == NodeType::Fragment) {
      for (const auto& c : n->children) collect_target_counters_walk(c.get(), pst, depth, cs, list_step);
      return;
    }
    if (n->type != NodeType::Element) return;
    const bool html = n->ns == Namespace::Html;
    const bool root = n->parent != nullptr && n->parent->type == NodeType::Document;
    ComputedStyle st = compute_style(*n, pst, width_, root ? viewport_rows_ : (pst.height >= 0 ? pst.height : -1));
    if (st.display == Display::None) return;
    prune_counter_stacks(cs, depth);
    for (const CounterOp& op : st.counter_reset) counter_reset_op(cs, op.name, op.value, depth);
    for (const CounterOp& op : st.counter_set) counter_set_op(cs, op.name, op.value, depth);
    for (const CounterOp& op : st.counter_increment) counter_increment_op(cs, op.name, op.value, depth);
    int child_list_step = list_step;
    const std::string& tag = n->name;
    const bool list_container = html && (tag == "ol" || tag == "ul" || tag == "menu" || tag == "dir");
    if (list_container) {
      const bool reversed = tag == "ol" && n->has_attr("reversed");
      child_list_step = reversed ? -1 : 1;
      const int start_default = reversed ? count_direct_list_items(*n) : (tag == "ol" ? 1 : 1);
      const int start = tag == "ol" ? attr_int(*n, "start", start_default) : 1;
      if (!has_counter_op(st.counter_reset, "list-item")) {
        counter_reset_op(cs, "list-item", start - child_list_step, depth);
      }
    }
    if (html && tag == "li") {
      if (!has_counter_op(st.counter_set, "list-item")) {
        const int value_attr = attr_int(*n, "value", INT_MIN);
        if (value_attr != INT_MIN) {
          counter_set_op(cs, "list-item", value_attr, depth);
        } else if (!has_counter_op(st.counter_increment, "list-item")) {
          counter_increment_op(cs, "list-item", child_list_step, depth);
        }
      }
    }
    if (const std::string* id = n->attr("id"); id != nullptr && !id->empty()) {
      if (target_counters_.find(*id) == target_counters_.end()) {
        TargetCounterSnapshot snap;
        for (const auto& kv : cs) {
          if (kv.second.empty()) continue;
          snap.values[kv.first] = kv.second.back().value;
          std::vector<int> vals;
          vals.reserve(kv.second.size());
          for (const CounterInstance& ci : kv.second) vals.push_back(ci.value);
          snap.stacks[kv.first] = std::move(vals);
        }
        target_counters_[*id] = std::move(snap);
      }
    }
    for (const auto& c : n->children) {
      collect_target_counters_walk(c.get(), st, depth + 1, cs, child_list_step);
    }
  }

  void collect_target_counters() {
    target_counters_.clear();
    if (doc_.root == nullptr) return;
    CounterStacks cs;
    const ComputedStyle root = root_style();
    collect_target_counters_walk(doc_.root.get(), root, 0, cs, 1);
  }

  std::string lookup_named_string(const Node& el, const std::string& name, const std::string& mode) {
    auto assigned_it = node_string_assigned_.find(&el);
    const bool self_assigned = assigned_it != node_string_assigned_.end() && assigned_it->second.count(name) != 0;
    if (mode == "last") {
      const auto it = named_strings_.find(name);
      return it == named_strings_.end() ? std::string() : it->second;
    }
    if (mode == "start") {
      if (self_assigned) {
        const auto sit = node_string_start_.find(&el);
        if (sit != node_string_start_.end()) {
          const auto vit = sit->second.find(name);
          if (vit != sit->second.end()) return vit->second;
        }
      }
      const auto it = named_strings_.find(name);
      return it == named_strings_.end() ? std::string() : it->second;
    }
    if (mode == "first-except") {
      if (self_assigned) return {};
      const auto it = named_first_.find(name);
      return it == named_first_.end() ? std::string() : it->second;
    }
    const auto it = named_first_.find(name);
    return it == named_first_.end() ? std::string() : it->second;
  }

  void apply_string_set(const Node& el, const ComputedStyle& st) {
    if (st.string_set.empty()) return;
    auto& starts = node_string_start_[&el];
    auto& assigned = node_string_assigned_[&el];
    for (const StringSetEntry& entry : st.string_set) {
      std::string value;
      for (const ContentItem& item : entry.items) {
        if (item.kind == ContentItemKind::ContentText) value += text_content(&el);
        else append_content_item_text(value, el, st, item);
      }
      if (assigned.count(entry.name) == 0) {
        const auto it = named_strings_.find(entry.name);
        starts[entry.name] = it == named_strings_.end() ? std::string() : it->second;
      }
      assigned.insert(entry.name);
      named_strings_[entry.name] = value;
      if (named_first_.find(entry.name) == named_first_.end()) named_first_[entry.name] = value;
    }
  }

  std::string format_counter_argument(std::string_view style_text, int value) {
    const std::string style_name(detail::trim_sv(style_text));
    const std::string lo = detail::lower_str(style_name);
    if (lo.rfind("symbols(", 0) == 0) {
      auto parsed = parse_symbols_counter_style(style_name);
      if (parsed) return format_inline_counter_style(*parsed, value, sheet_.counter_styles());
    }
    return format_counter_name(style_name, value, sheet_.counter_styles());
  }

  std::string quote_mark_for(const ComputedStyle& gst, bool open) const {
    if (gst.quotes.size() == 1 && gst.quotes[0].empty()) return std::string();
    if (gst.quotes.size() < 2) return open ? "\"" : "\"";
    const size_t pairs = gst.quotes.size() / 2;
    size_t idx = open ? static_cast<size_t>(quote_depth_)
                      : (quote_depth_ > 0 ? static_cast<size_t>(quote_depth_ - 1) : 0);
    if (idx >= pairs) idx = pairs - 1;
    return gst.quotes[idx * 2 + (open ? 0 : 1)];
  }

  static bool parse_strict_integer(std::string_view raw_in, std::string& out) {
    const std::string_view raw = detail::trim_sv(raw_in);
    if (raw.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (raw[i] == '+' || raw[i] == '-') {
      neg = raw[i] == '-';
      ++i;
    }
    if (i >= raw.size()) return false;
    long long v = 0;
    for (; i < raw.size(); ++i) {
      if (!detail::is_digit(raw[i])) return false;
      const int d = raw[i] - '0';
      if (v > (LLONG_MAX - d) / 10) v = LLONG_MAX;
      else v = v * 10 + d;
    }
    if (neg) out = std::to_string(v == LLONG_MAX ? LLONG_MIN : -v);
    else out = std::to_string(v);
    return true;
  }

  void append_content_item_text(std::string& out, const Node& el, const ComputedStyle& gst, const ContentItem& item) {
    switch (item.kind) {
      case ContentItemKind::String:
        out += item.value;
        break;
      case ContentItemKind::Url:
        break;
      case ContentItemKind::Attr: {
        detail::ContentAttrRef ref;
        ref.name = item.value;
        ref.kind = item.attr_kind;
        ref.has_fallback = item.has_fallback;
        ref.fallback = item.fallback;
        ContentPart p;
        if (resolve_attr_part(el, ref, p) && !p.image) out += p.text;
        break;
      }
      case ContentItemKind::Counter:
      case ContentItemKind::Counters: {
        const auto it = counters_.find(item.value);
        const std::string style = item.style.empty() ? std::string("decimal") : item.style;
        out += format_counter_argument(style, it != counters_.end() ? it->second : 0);
        break;
      }
      case ContentItemKind::TargetCounter: {
        const TargetCounterSnapshot* snap = target_counter_snapshot(item.value);
        if (snap == nullptr) break;
        const auto it = snap->values.find(item.separator);
        if (it == snap->values.end()) break;
        const std::string style = item.style.empty() ? std::string("decimal") : item.style;
        out += format_counter_argument(style, it->second);
        break;
      }
      case ContentItemKind::TargetCounters: {
        const TargetCounterSnapshot* snap = target_counter_snapshot(item.value);
        if (snap == nullptr) break;
        const auto it = snap->stacks.find(item.mode);
        if (it == snap->stacks.end() || it->second.empty()) break;
        const std::string style = item.style.empty() ? std::string("decimal") : item.style;
        for (size_t i = 0; i < it->second.size(); ++i) {
          if (i > 0) out += item.separator;
          out += format_counter_argument(style, it->second[i]);
        }
        break;
      }
      case ContentItemKind::Leader:
        break;
      case ContentItemKind::StringRef:
        out += lookup_named_string(el, item.value, item.mode);
        break;
      case ContentItemKind::OpenQuote:
        out += quote_mark_for(gst, true);
        ++quote_depth_;
        break;
      case ContentItemKind::CloseQuote:
        out += quote_mark_for(gst, false);
        if (quote_depth_ > 0) --quote_depth_;
        break;
      case ContentItemKind::NoOpenQuote:
        ++quote_depth_;
        break;
      case ContentItemKind::NoCloseQuote:
        if (quote_depth_ > 0) --quote_depth_;
        break;
      case ContentItemKind::ContentText:
        out += text_content(&el);
        break;
    }
  }

  std::string resolve_content(const Node& el, const ComputedStyle& gst) {
    if (!gst.content_items.empty()) {
      std::string out;
      for (const ContentItem& item : gst.content_items) append_content_item_text(out, el, gst, item);
      return out;
    }
    return gst.content;
  }

  static bool format_typed_number(std::string_view raw_in, std::string& out) {
    double d = 0.0;
    if (!detail::parse_css_number(detail::trim_sv(raw_in), d)) return false;
    if (d == 0.0) d = 0.0;
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%.6g", d);
    out = buf;
    return true;
  }

  static bool parse_typed_url_value(std::string_view raw_in, std::string& out_url) {
    std::string_view raw = detail::trim_sv(raw_in);
    if (raw.empty()) return false;
    std::string decoded;
    if (raw.size() >= 5 && detail::ieq(raw.substr(0, 4), "url(") && raw.back() == ')') {
      std::string_view inner = detail::trim_sv(raw.substr(4, raw.size() - 5));
      if (inner.empty()) return false;
      if (inner.front() == '"' || inner.front() == '\'') {
        if (!detail::parse_css_symbol_token(inner, false, decoded)) return false;
        inner = decoded;
      } else {
        for (char ch : inner) {
          if (detail::is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' ||
              static_cast<unsigned char>(ch) < 0x20)
            return false;
        }
      }
      raw = inner;
    } else {
      for (char ch : raw) {
        if (detail::is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' ||
            static_cast<unsigned char>(ch) < 0x20)
          return false;
      }
    }
    if (raw.empty()) return false;
    static const net::Url kDummy = [] {
      auto u = net::parse_url("http://example.invalid/");
      return u ? *u : net::Url{};
    }();
    if (!kDummy.valid()) return false;
    if (!net::parse_url(raw, &kDummy)) return false;
    out_url = std::string(raw);
    return true;
  }

  static const std::string* find_html_attr(const Node& el, std::string_view name) {
    if (const std::string* v = el.attr(name)) return v;
    const std::string lo = detail::lower_str(name);
    if (const std::string* v = el.attr(lo)) return v;
    for (const Attr& a : el.attrs) {
      if (detail::ieq(a.name, name)) return &a.value;
    }
    return nullptr;
  }

  struct ContentPart {
    bool image = false;
    std::string text;
    std::string url;
  };

  static bool resolve_attr_part(const Node& el, const detail::ContentAttrRef& ref, ContentPart& out) {
    const std::string* val = find_html_attr(el, ref.name);
    auto use_fallback = [&]() -> bool {
      if (!ref.has_fallback) return false;
      if (ref.kind == detail::ContentAttrKind::Url) {
        std::string u;
        if (!parse_typed_url_value(ref.fallback, u)) return false;
        out.image = true;
        out.url = std::move(u);
        return true;
      }
      out.image = false;
      out.text = ref.fallback;
      return true;
    };
    if (val == nullptr) return use_fallback();
    switch (ref.kind) {
      case detail::ContentAttrKind::Plain:
      case detail::ContentAttrKind::String:
        out.image = false;
        out.text = *val;
        return true;
      case detail::ContentAttrKind::Url: {
        std::string u;
        if (parse_typed_url_value(*val, u)) {
          out.image = true;
          out.url = std::move(u);
          return true;
        }
        return use_fallback();
      }
      case detail::ContentAttrKind::Integer: {
        std::string s;
        if (parse_strict_integer(*val, s)) {
          out.image = false;
          out.text = std::move(s);
          return true;
        }
        return use_fallback();
      }
      case detail::ContentAttrKind::Number: {
        std::string s;
        if (format_typed_number(*val, s)) {
          out.image = false;
          out.text = std::move(s);
          return true;
        }
        return use_fallback();
      }
    }
    return false;
  }

  std::vector<ContentPart> resolve_content_parts(const Node& el, const ComputedStyle& gst) {
    std::vector<ContentPart> parts;
    std::vector<detail::ContentToken> toks;
    if (!detail::parse_content_tokens(gst.content, toks)) return parts;
    for (const detail::ContentToken& t : toks) {
      if (t.kind == detail::ContentToken::Kind::Text) {
        ContentPart p;
        p.text = t.text;
        parts.push_back(std::move(p));
      } else if (t.kind == detail::ContentToken::Kind::Url) {
        ContentPart p;
        p.image = true;
        p.url = t.text;
        parts.push_back(std::move(p));
      } else if (t.kind == detail::ContentToken::Kind::Attr) {
        ContentPart p;
        if (resolve_attr_part(el, t.attr, p)) parts.push_back(std::move(p));
      } else if (t.kind == detail::ContentToken::Kind::Counter ||
                 t.kind == detail::ContentToken::Kind::Counters) {
        const auto args = detail::split_top_level(t.arg, ',');
        const std::string cname(args.empty() ? std::string() : std::string(detail::trim_sv(args[0])));
        const size_t sty_idx = t.kind == detail::ContentToken::Kind::Counter ? 1 : 2;
        const std::string style_name =
            args.size() > sty_idx ? std::string(detail::trim_sv(args[sty_idx])) : "decimal";
        const auto it = counters_.find(cname);
        ContentPart p;
        p.text = format_counter_argument(style_name, it != counters_.end() ? it->second : 0);
        parts.push_back(std::move(p));
      } else if (t.kind == detail::ContentToken::Kind::Quote) {
        ContentPart p;
        if (t.text == "open-quote") {
          p.text = quote_mark_for(gst, true);
          ++quote_depth_;
        } else if (t.text == "close-quote") {
          p.text = quote_mark_for(gst, false);
          if (quote_depth_ > 0) --quote_depth_;
        } else if (t.text == "no-open-quote") {
          ++quote_depth_;
        } else if (t.text == "no-close-quote") {
          if (quote_depth_ > 0) --quote_depth_;
        }
        if (!p.text.empty()) parts.push_back(std::move(p));
      }
    }
    return parts;
  }

  const image::Image* find_content_image(std::string_view url) const {
    if (images_ == nullptr) return nullptr;
    const std::string_view sv = detail::trim_sv(url);
    if (sv.empty() || (sv.size() >= 5 && detail::ieq(sv.substr(0, 5), "data:"))) return nullptr;
    std::string resolved;
    if (const auto u = net::parse_url(sv, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
    if (resolved.empty()) return nullptr;
    const auto it = images_->find(resolved);
    if (it == images_->end() || it->second.image == nullptr || it->second.image->empty()) return nullptr;
    return it->second.image.get();
  }

  bool render_content_image(const std::string& url, const ComputedStyle& st) {
    const std::string_view sv = detail::trim_sv(url);
    if (sv.empty()) return false;
    if (sv.size() >= 5 && detail::ieq(sv.substr(0, 5), "data:")) {
      if (sv.size() > 8u * 1024u * 1024u) return false;
      image::Image img;
      std::string err;
      if (!image::decode_image_data_uri(sv, img, err) || img.empty()) return false;
      render_image_art(img, st, 0, 0, true);
      return true;
    }
    const image::Image* img = find_content_image(sv);
    if (img == nullptr) return false;
    render_image_art(*img, st, 0, 0, true);
    return true;
  }

  void apply_counters(const ComputedStyle& st) {
    for (const CounterOp& op : st.counter_reset) counters_[op.name] = op.value;
    for (const CounterOp& op : st.counter_set) counters_[op.name] = op.value;
    for (const CounterOp& op : st.counter_increment) counters_[op.name] += op.value;
  }

  bool resolve_generated_style(const Node& el, const ComputedStyle& elst, PseudoElement pe, ComputedStyle& gst) {
    if (!sheet_.has_pseudo_rules(pe)) return false;
    const MatchedRules& matched = matched_rules(el, pe);
    if (matched.empty() && !elst.has_content) return false;
    if (matched.empty()) {
      gst = elst;
    } else {
      gst = pseudo_style(el, elst, pe, &matched);
      apply_counters(gst);
    }
    return gst.has_content && gst.display != Display::None && gst.visible;
  }

  void emit_content(const Node& el, const ComputedStyle& gst) {
    if (!gst.content_items.empty()) {
      std::string acc;
      auto flush_acc = [&]() {
        if (!acc.empty()) {
          add_text(acc, gst);
          acc.clear();
        }
      };
      auto emit_image = [&](const std::string& url) {
        flush_acc();
        if (!render_content_image(url, gst) && !gst.content_alt.empty()) add_text(gst.content_alt, gst);
      };
      for (const ContentItem& item : gst.content_items) {
        if (item.kind == ContentItemKind::Leader) {
          flush_acc();
          push_leader(item.value, run_style(gst), -1, -1, false, false);
        } else if (item.kind == ContentItemKind::Url) {
          emit_image(item.value);
        } else if (item.kind == ContentItemKind::Attr) {
          detail::ContentAttrRef ref;
          ref.name = item.value;
          ref.kind = item.attr_kind;
          ref.has_fallback = item.has_fallback;
          ref.fallback = item.fallback;
          ContentPart p;
          if (resolve_attr_part(el, ref, p)) {
            if (p.image) emit_image(p.url);
            else acc += p.text;
          }
        } else {
          append_content_item_text(acc, el, gst, item);
        }
      }
      flush_acc();
      return;
    }
    const std::string text = resolve_content(el, gst);
    if (!text.empty()) add_text(text, gst);
  }

  bool generated_text(const Node& el, const ComputedStyle& elst, PseudoElement pe, std::string& text,
                      ComputedStyle& gst) {
    if (!resolve_generated_style(el, elst, pe, gst)) return false;
    text = resolve_content(el, gst);
    return !text.empty();
  }

  bool emit_generated(const Node& el, const ComputedStyle& elst, PseudoElement pe) {
    ComputedStyle gst;
    if (!resolve_generated_style(el, elst, pe, gst)) return false;
    emit_content(el, gst);
    return true;
  }


  // Applies only the declarations that differ between the element style and
  // a pseudo-element style to an existing run style, so descendant/inline
  // styling (e.g. link colours) survives ::first-line/::first-letter.
  static term::Style pseudo_overlay(const ComputedStyle& base, const ComputedStyle& ps, const term::Style& cur) {
    term::Style s = cur;
    if (ps.fg.v != base.fg.v) s.fg = ps.fg;
    if (ps.bg.v != base.bg.v) s.bg = ps.bg;
    if (ps.bold != base.bold || ps.font_level != base.font_level) s.bold = ps.bold || ps.font_level >= 2;
    if (ps.dim != base.dim) s.dim = ps.dim;
    if (ps.underline != base.underline) s.underline = ps.underline;
    if (ps.strike != base.strike) s.strike = ps.strike;
    if (ps.overline != base.overline) s.overline = ps.overline;
    if (ps.deco_color_current != base.deco_color_current || ps.deco_color.v != base.deco_color.v) {
      s.decoration_color = ps.deco_color_current ? s.fg : ps.deco_color;
    }
    if (ps.deco_style != base.deco_style) {
      switch (ps.deco_style) {
        case TextDecorationStyle::Solid: s.decoration_style = term::DecorationStyle::Solid; break;
        case TextDecorationStyle::Double: s.decoration_style = term::DecorationStyle::Double; break;
        case TextDecorationStyle::Dotted: s.decoration_style = term::DecorationStyle::Dotted; break;
        case TextDecorationStyle::Dashed: s.decoration_style = term::DecorationStyle::Dashed; break;
        case TextDecorationStyle::Wavy: s.decoration_style = term::DecorationStyle::Wavy; break;
      }
    }
    if (ps.deco_thickness_kind != base.deco_thickness_kind || ps.deco_thickness_px != base.deco_thickness_px) {
      if (ps.deco_thickness_kind == TextDecorationThicknessKind::Length) {
        const int cells = static_cast<int>(std::lround(ps.deco_thickness_px / 8.0));
        s.decoration_thickness = std::clamp(cells < 1 ? 1 : cells, 1, 4);
      } else {
        s.decoration_thickness = 1;
      }
    }
    if (ps.underline_offset_auto != base.underline_offset_auto || ps.underline_offset_px != base.underline_offset_px) {
      s.underline_offset = ps.underline_offset_auto ? 0 : std::clamp(static_cast<int>(std::lround(ps.underline_offset_px / 8.0)), -8, 8);
    }
    if (ps.deco_skip_ink != base.deco_skip_ink) {
      switch (ps.deco_skip_ink) {
        case TextDecorationSkipInk::Auto: s.decoration_skip_ink = term::DecorationSkipInk::Auto; break;
        case TextDecorationSkipInk::None: s.decoration_skip_ink = term::DecorationSkipInk::None; break;
        case TextDecorationSkipInk::All: s.decoration_skip_ink = term::DecorationSkipInk::All; break;
      }
    }
    return s;
  }

  static bool run_has_text(const PageRun& r) {
    for (char c : r.text) {
      if (c != ' ' && c != '\t' && c != '\n' && c != '\r') return true;
    }
    return false;
  }

  // Styles the first formatted line and first letter of a block container.
  void apply_block_pseudos(const Node* n, const ComputedStyle& st, std::vector<PageLine>& lines) {
    if (n == nullptr || lines.empty()) return;
    const MatchedRules& fl = matched_rules(*n, PseudoElement::FirstLine);
    if (!fl.empty()) {
      ComputedStyle ps = pseudo_style(*n, st, PseudoElement::FirstLine, &fl);
      for (PageLine& ln : lines) {
        bool any = false;
        for (const PageRun& r : ln.runs) {
          if (run_has_text(r)) { any = true; break; }
        }
        if (!any) continue;
        for (PageRun& r : ln.runs) r.style = pseudo_overlay(st, ps, r.style);
        break;
      }
    }
    const MatchedRules& flc = matched_rules(*n, PseudoElement::FirstLetter);
    if (!flc.empty()) {
      ComputedStyle ps = pseudo_style(*n, st, PseudoElement::FirstLetter, &flc);
      for (PageLine& ln : lines) {
        bool done = false;
        for (size_t ri = 0; ri < ln.runs.size() && !done; ++ri) {
          const PageRun& probe = ln.runs[ri];
          size_t i = 0;
          size_t ls = std::string::npos;
          size_t le = 0;
          while (i < probe.text.size()) {
            const size_t start = i;
            const char32_t cp = term::next_cp(probe.text, i);
            if (cp != U' ' && cp != U'\t' && cp != U'\n' && cp != U'\r') {
              ls = start;
              le = i;
              break;
            }
          }
          if (ls == std::string::npos) continue;
          // Include combining marks and variation selectors after the letter.
          while (le < probe.text.size()) {
            size_t j = le;
            const char32_t cp = term::next_cp(probe.text, j);
            if (cp == 0xFE0E || cp == 0xFE0F || (cp >= 0x0300 && cp <= 0x036F) || (cp >= 0x1AB0 && cp <= 0x1AFF) ||
                (cp >= 0x1DC0 && cp <= 0x1DFF) || (cp >= 0x20D0 && cp <= 0x20FF) || (cp >= 0xFE20 && cp <= 0xFE2F)) {
              le = j;
            } else {
              break;
            }
          }
          PageRun base_run = probe;
          const term::Style ls_style = pseudo_overlay(st, ps, base_run.style);
          if (ls == 0) {
            PageRun letter = base_run;
            letter.text = base_run.text.substr(0, le);
            letter.style = ls_style;
            const std::string rest_text = base_run.text.substr(le);
            ln.runs[ri] = std::move(letter);
            if (!rest_text.empty()) {
              PageRun rest = base_run;
              rest.text = rest_text;
              ln.runs.insert(ln.runs.begin() + static_cast<std::ptrdiff_t>(ri + 1), std::move(rest));
            }
          } else {
            PageRun prefix = base_run;
            prefix.text = base_run.text.substr(0, ls);
            PageRun letter = base_run;
            letter.text = base_run.text.substr(ls, le - ls);
            letter.style = ls_style;
            PageRun rest = base_run;
            rest.text = base_run.text.substr(le);
            ln.runs[ri] = std::move(prefix);
            size_t at = ri + 1;
            ln.runs.insert(ln.runs.begin() + static_cast<std::ptrdiff_t>(at), std::move(letter));
            if (!rest.text.empty()) {
              ln.runs.insert(ln.runs.begin() + static_cast<std::ptrdiff_t>(at + 1), std::move(rest));
            }
          }
          done = true;
        }
        if (done) break;
      }
    }
  }

  // --------------------------------------------------------------- boxes
  static int align_kind_to_int(ScrollSnapAlignKind k) {
    switch (k) {
      case ScrollSnapAlignKind::Start: return 1;
      case ScrollSnapAlignKind::Center: return 2;
      case ScrollSnapAlignKind::End: return 3;
      default: return 0;
    }
  }

  static bool style_is_scroll_container(const ComputedStyle& st) {
    return st.overflow_x == Overflow::Scroll || st.overflow_x == Overflow::Auto ||
           st.overflow_y == Overflow::Scroll || st.overflow_y == Overflow::Auto;
  }

  void add_box_info(const Node* n, int x, int y_doc, int w, int h, int scroll_left, int scroll_top,
                    int scroll_w, int scroll_h, bool scroll_container, bool fixed,
                    const ComputedStyle* style = nullptr) {
    if (n == nullptr || w <= 0 || h <= 0) return;
    BoxInfo b;
    b.node = n;
    int acc_scroll_x = 0, acc_scroll_y = 0;
    if (!fixed) {
      for (const LayoutScope& sc : scopes_) {
        acc_scroll_x += sc.scroll_x;
        acc_scroll_y += sc.scroll_y;
      }
    }
    b.x = x - acc_scroll_x;
    b.y = y_doc - acc_scroll_y;
    b.width = w;
    b.height = h;
    b.scroll_left = scroll_left;
    b.scroll_top = scroll_top;
    b.scroll_width = scroll_w;
    b.scroll_height = scroll_h;
    b.scroll_container = scroll_container;
    b.fixed = fixed;
    if (style != nullptr) {
      const bool snap_x = style->scroll_snap_axis == ScrollSnapAxis::X ||
                          style->scroll_snap_axis == ScrollSnapAxis::Inline ||
                          style->scroll_snap_axis == ScrollSnapAxis::Both;
      const bool snap_y = style->scroll_snap_axis == ScrollSnapAxis::Y ||
                          style->scroll_snap_axis == ScrollSnapAxis::Block ||
                          style->scroll_snap_axis == ScrollSnapAxis::Both;
      b.snap_x = snap_x;
      b.snap_y = snap_y;
      b.snap_mandatory_x = snap_x && style->scroll_snap_strictness == ScrollSnapStrictness::Mandatory;
      b.snap_mandatory_y = snap_y && style->scroll_snap_strictness == ScrollSnapStrictness::Mandatory;
      b.snap_stop_always = style->scroll_snap_stop_always;
      b.snap_align_x = align_kind_to_int(style->scroll_snap_align_x);
      b.snap_align_y = align_kind_to_int(style->scroll_snap_align_y);
      b.scroll_pad_top = style->scroll_pad_top;
      b.scroll_pad_right = style->scroll_pad_right;
      b.scroll_pad_bottom = style->scroll_pad_bottom;
      b.scroll_pad_left = style->scroll_pad_left;
      b.scroll_margin_top = style->scroll_margin_top;
      b.scroll_margin_right = style->scroll_margin_right;
      b.scroll_margin_bottom = style->scroll_margin_bottom;
      b.scroll_margin_left = style->scroll_margin_left;
      b.overscroll_contain_x = style->overscroll_x == OverscrollBehavior::Contain;
      b.overscroll_contain_y = style->overscroll_y == OverscrollBehavior::Contain;
      b.overscroll_none_x = style->overscroll_x == OverscrollBehavior::None;
      b.overscroll_none_y = style->overscroll_y == OverscrollBehavior::None;
      b.scrollbar_none = style->scrollbar_width == ScrollbarWidth::None;
      b.scrollbar_thin = style->scrollbar_width == ScrollbarWidth::Thin;
      b.scrollbar_custom_color = !style->scrollbar_color_auto;
      b.scrollbar_thumb = style->scrollbar_thumb.v;
      b.scrollbar_track = style->scrollbar_track.v;
      b.scrollbar_gutter = style->scrollbar_gutter == ScrollbarGutter::Stable
                               ? (style->scrollbar_gutter_both ? 2 : 1)
                               : 0;
    }
    page_.boxes.push_back(b);
  }

  void update_scroll_box_position(const Node* n, int x, int y_doc, int w, int h) {
    if (n == nullptr) return;
    for (auto it = page_.boxes.rbegin(); it != page_.boxes.rend(); ++it) {
      if (it->node != n || !it->scroll_container) continue;
      if (it->x == 0 && it->y == 0) {
        int acc_scroll_x = 0, acc_scroll_y = 0;
        for (const LayoutScope& sc : scopes_) {
          acc_scroll_x += sc.scroll_x;
          acc_scroll_y += sc.scroll_y;
        }
        it->x = x - acc_scroll_x;
        it->y = y_doc - acc_scroll_y;
        it->width = w;
        it->height = h;
      }
      break;
    }
  }

  void translate_item_boxes(size_t start, const Node* skip_node, int dx, int dy) {
    if (dx == 0 && dy == 0) return;
    for (size_t i = start; i < page_.boxes.size(); ++i) {
      if (page_.boxes[i].node == skip_node) continue;
      page_.boxes[i].x += dx;
      page_.boxes[i].y += dy;
    }
  }

  // Applies overflow:auto/scroll clipping to a laid-out item/cell content block.
  // Returns the raw content size before clipping in raw_w/raw_h.
  void apply_scroll_offsets_and_record(const Node* n, const ComputedStyle& st, std::vector<PageLine>& lines,
                                       int avail_w, int max_content_h, int& raw_w, int& raw_h) {
    raw_h = static_cast<int>(lines.size());
    raw_w = 0;
    for (const PageLine& ln : lines) raw_w = std::max(raw_w, line_cells_used(ln));
    if (!style_is_scroll_container(st)) return;
    const auto [sl, stp] = scroll_offset_for(n);
    if (stp > 0) {
      const size_t drop = std::min(static_cast<size_t>(stp), lines.size());
      lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(drop));
    }
    if (sl > 0) crop_lines_left(lines, sl);
    if (max_content_h >= 0 && static_cast<int>(lines.size()) > max_content_h) {
      lines.resize(static_cast<size_t>(max_content_h));
    }
    const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    const int scroll_w = std::max(avail_w, raw_w + pad_h);
    const int scroll_h = std::max(max_content_h >= 0 ? max_content_h : raw_h, raw_h);
    const int box_w = std::max(1, avail_w);
    const int box_h = max_content_h >= 0 ? std::max(1, max_content_h) : std::max(1, static_cast<int>(lines.size()));
    add_box_info(n, 0, 0, box_w, box_h, sl, stp, scroll_w, scroll_h, true, false, &st);
  }

  std::pair<int, int> scroll_offset_for(const Node* n) const {
    if (n == nullptr) return {0, 0};
    const auto it = state_.scroll_offsets.find(n);
    if (it == state_.scroll_offsets.end()) return {0, 0};
    return {std::max(0, it->second.first), std::max(0, it->second.second)};
  }

  int explicit_content_height(const ComputedStyle& st, int content_w) const {
    const int pad_t = std::max(0, st.padding_top);
    const int pad_b = std::max(0, st.padding_bottom);
    const int bt = st.border_top.visible() ? 1 : 0;
    const int bb = st.border_bottom.visible() ? 1 : 0;
    const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    int target_h = -1;
    if (st.height >= 0) {
      if (st.box_sizing == BoxSizing::BorderBox) {
        target_h = std::max(0, st.height - pad_t - pad_b - bt - bb);
      } else {
        target_h = st.height;
      }
    } else if (st.aspect_w > 0 && st.aspect_h > 0) {
      const int basis_w = st.box_sizing == BoxSizing::BorderBox ? std::max(1, content_w + pad_h) : content_w;
      target_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(basis_w) * 8.0 *
                                                             static_cast<double>(st.aspect_h) /
                                                             (static_cast<double>(st.aspect_w) * 16.0))));
      if (st.box_sizing == BoxSizing::BorderBox) target_h = std::max(0, target_h - pad_t - pad_b - bt - bb);
    }
    auto content_height = [&](int outer_h) {
      if (st.box_sizing == BoxSizing::BorderBox) return std::max(0, outer_h - pad_t - pad_b - bt - bb);
      return std::max(0, outer_h);
    };
    if (st.min_height > 0) {
      const int min_h = content_height(st.min_height);
      if (target_h >= 0) target_h = std::max(target_h, min_h);
    }
    if (st.max_height >= 0) {
      const int max_h = content_height(st.max_height);
      if (target_h < 0) target_h = max_h;
      else if (target_h > max_h) target_h = max_h;
    }
    return target_h;
  }

  void render_abs_with_geometry(const Node* child, const ComputedStyle& cst, const ComputedStyle& pst,
                                int content_w, int local_h, int depth) {
    std::vector<PageLine> dummy(static_cast<size_t>(std::max(0, local_h)));
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &dummy;
    Flow flow;
    flow.base = 0;
    flow.avail = std::max(1, content_w);
    flow.align = TextAlign::Left;
    flow.line_height = cst.line_height;
    flow.nowrap = cst.nowrap;
    flow.pre_space = cst.pre_space;
    flow.text_wrap = cst.text_wrap;
    flow.bg = cst.paint_bg;
    cur_flow_ = flow;
    render_absolute(child, cst, pst, flow, depth);
    out_ = saved_out;
    cur_flow_ = saved_flow;
  }

  void render_abs_children_of(const Node* n, const ComputedStyle& st, int content_w, int content_h, int depth) {
    for (const auto& ch : n->children) {
      const Node* child = ch.get();
      if (!child || child->type != NodeType::Element) continue;
      if (hidden_nodes_.count(child) != 0) continue;
      if (child->ns != Namespace::Html) continue;
      ComputedStyle cst = compute_style(*child, st, std::max(1, content_w), content_h >= 0 ? content_h : -1);
      if (cst.display == Display::None || cst.clip_hidden) continue;
      if (cst.position != Position::Absolute && cst.position != Position::Fixed) continue;
      const int local_h = (cst.position == Position::Absolute && cst.has_bottom && !cst.has_top)
                              ? content_h + std::max(0, st.padding_bottom)
                              : 0;
      render_abs_with_geometry(child, cst, st, content_w, local_h, depth + 1);
    }
  }

  std::vector<PageLine> layout_block_content(const Node* n, const ComputedStyle& st, int content_w, int depth) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = (st.rtl && st.align == TextAlign::Left) ? TextAlign::Right : st.align;
    cf.align_last = st.align_last;
    cf.text_justify = st.text_justify;
    cf.rtl = st.rtl;
    cf.first_indent = st.text_indent;
    cf.line_height = st.line_height;
    cf.nowrap = st.nowrap;
    cf.pre_space = st.pre_space;
    cf.text_wrap = st.text_wrap;
    cf.break_anywhere = st.break_anywhere;
    cf.word_spacing = st.word_spacing;
    cf.rtl = st.rtl;
    cf.bg = st.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    emit_generated(*n, st, PseudoElement::Before);
    std::vector<std::pair<const Node*, ComputedStyle>> deferred_abs;
    for (const auto& ch : n->children) {
      const Node* child = ch.get();
      if (child != nullptr && child->type == NodeType::Element && child->ns == Namespace::Html &&
          hidden_nodes_.count(child) == 0) {
        ComputedStyle cst = compute_style(*child, st, std::max(1, content_w), -1);
        if (cst.display != Display::None && !cst.clip_hidden &&
            (cst.position == Position::Absolute || cst.position == Position::Fixed) &&
            cst.has_bottom && !cst.has_top) {
          deferred_abs.emplace_back(child, cst);
          continue;
        }
      }
      walk_node(child, st, depth + 1);
    }
    emit_generated(*n, st, PseudoElement::After);
    flush();
    if (!deferred_abs.empty()) {
      const int target_h = explicit_content_height(st, content_w);
      const int final_h = target_h >= 0 ? target_h : static_cast<int>(sink.size());
      LayoutScope* self_scope = st.position != Position::Static && !scopes_.empty() ? &scopes_.back() : nullptr;
      const bool set_cb_h = self_scope != nullptr && self_scope->positioned && self_scope->cb_h < 0;
      const int saved_cb_h = set_cb_h ? self_scope->cb_h : -1;
      if (set_cb_h) {
        self_scope->cb_h = final_h + std::max(0, st.padding_top) + std::max(0, st.padding_bottom);
      }
      for (const auto& da : deferred_abs) {
        const ComputedStyle& cst = da.second;
        const int local_h = cst.position == Position::Absolute
                                ? final_h + std::max(0, st.padding_bottom)
                                : 0;
        render_abs_with_geometry(da.first, cst, st, content_w, local_h, depth + 1);
      }
      if (set_cb_h) self_scope->cb_h = saved_cb_h;
    }
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  std::vector<PageLine> layout_text_content(const Node* text_node, const ComputedStyle& cs, int content_w) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = (cs.rtl && cs.align == TextAlign::Left) ? TextAlign::Right : cs.align;
    cf.align_last = cs.align_last;
    cf.text_justify = cs.text_justify;
    cf.rtl = cs.rtl;
    cf.first_indent = 0;
    cf.line_height = cs.line_height;
    cf.nowrap = cs.nowrap;
    cf.pre_space = cs.pre_space;
    cf.text_wrap = cs.text_wrap;
    cf.break_anywhere = cs.break_anywhere;
    cf.word_spacing = cs.word_spacing;
    cf.rtl = cs.rtl;
    cf.bg = cs.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    if (text_node != nullptr) add_text(text_node->text, cs);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  static term::Style border_style(const BorderSide& side, const ComputedStyle& st) {
    term::Style bs;
    const term::Color raw = side.current_color ? st.fg : side.color;
    bs.fg = paint_color(st, raw, st.paint_backdrop);
    return bs;
  }

  struct BorderGlyphs {
    char32_t tl = U'\u250C';
    char32_t tr = U'\u2510';
    char32_t bl = U'\u2514';
    char32_t br = U'\u2518';
    char32_t h = U'\u2500';
    char32_t v = U'\u2502';
  };

  // Maps CSS border/outline styles to distinct cell-grid glyph sets so dashed,
  // dotted, double and the 3D styles are visually distinguishable in a one-cell
  // outline stroke (the terminal cannot draw true thickness or shading).
  static BorderGlyphs border_glyphs(BorderStyle style) {
    BorderGlyphs g;
    switch (style) {
      case BorderStyle::Dashed:
        g.h = U'\u2504';
        g.v = U'\u2506';
        break;
      case BorderStyle::Dotted:
        g.h = U'\u2508';
        g.v = U'\u250A';
        break;
      case BorderStyle::Double:
        g.tl = U'\u2554'; g.tr = U'\u2557'; g.bl = U'\u255A'; g.br = U'\u255D';
        g.h = U'\u2550'; g.v = U'\u2551';
        break;
      case BorderStyle::Groove:
        g.tl = U'\u2552'; g.tr = U'\u2555'; g.bl = U'\u2558'; g.br = U'\u255B';
        g.h = U'\u2550'; g.v = U'\u2502';
        break;
      case BorderStyle::Ridge:
        g.tl = U'\u2553'; g.tr = U'\u2556'; g.bl = U'\u2559'; g.br = U'\u255C';
        g.h = U'\u2500'; g.v = U'\u2551';
        break;
      case BorderStyle::Inset:
        g.h = U'\u2501';
        g.v = U'\u2503';
        break;
      case BorderStyle::Outset:
        g.tl = U'\u250F'; g.tr = U'\u2513'; g.bl = U'\u2517'; g.br = U'\u251B';
        break;
      case BorderStyle::None:
      case BorderStyle::Hidden:
      case BorderStyle::Solid:
        break;
    }
    return g;
  }

  static term::Style bg_space_style(const ComputedStyle& st) {
    term::Style s;
    if (st.paint_bg.v >= 0) s.bg = st.paint_bg;
    else if (!st.backdrop_filters.empty() && st.paint_backdrop.v >= 0) s.bg = st.paint_backdrop;
    return s;
  }

  static term::Color blend_shadow_color(term::Color color, double alpha, term::Color backdrop) {
    if (color.v < 0 || alpha <= 0.0) return term::Color{-1};
    const term::Color bd = backdrop.v >= 0 ? backdrop : term::Color{0};
    return apply_color_filters(color, {}, bd, std::clamp(alpha, 0.0, 1.0));
  }

  // Resolves one shadow's paint colour and effective alpha for the element,
  // applying the element's filters and opacity just like foreground painting.
  bool resolve_shadow_paint(const Shadow& sh, const ComputedStyle& st, term::Color& color, double& alpha) const {
    if (sh.transparent || sh.alpha <= 0.0) return false;
    term::Color raw = sh.current_color ? st.fg : sh.color;
    if (sh.current_color && st.link && raw.v < 0) raw = term::Color{kLinkColor};
    if (raw.v < 0) return false;
    term::Color filtered = apply_color_filters(raw, st.eff_filters, term::Color{-1}, 1.0);
    if (filtered.v < 0) return false;
    double a = sh.alpha * st.eff_opacity;
    for (const FilterFunction& f : st.eff_filters) {
      if (f.kind == FilterKind::Opacity) a *= std::clamp(f.value, 0.0, 1.0);
    }
    if (a <= 0.0) return false;
    color = filtered;
    alpha = std::clamp(a, 0.0, 1.0);
    return true;
  }

  // Paints text shadows behind laid-out glyphs by tinting cell backgrounds.
  // Shadows are resolved per glyph, painted bottom-to-top (first listed on top),
  // blurred with an alpha falloff, and blended over existing cell backgrounds.
  void apply_text_shadows(std::vector<PageLine>& lines) const {
    struct Source {
      int row = 0;
      int col = 0;
      int width = 1;
      std::vector<TextShadowPaint> shadows;
    };
    std::vector<Source> sources;
    std::map<int, std::map<int, term::Color>> existing;
    for (size_t y = 0; y < lines.size(); ++y) {
      std::vector<CellGlyph> glyphs;
      line_to_glyphs(lines[y], glyphs);
      const int row = static_cast<int>(y);
      for (const CellGlyph& g : glyphs) {
        if (g.style.bg.v >= 0) existing[row][g.col] = g.style.bg;
        if (g.text_shadows.empty()) continue;
        if (g.text.empty() || g.text.find_first_not_of(' ') == std::string::npos) continue;
        Source src;
        src.row = row;
        src.col = g.col;
        src.width = std::max(1, cells_of(g.text));
        src.shadows = g.text_shadows;
        sources.push_back(std::move(src));
      }
    }
    if (sources.empty()) return;
    std::map<int, std::map<int, term::Color>> painted;
    auto backdrop_at = [&](int r, int c) -> term::Color {
      const auto pit = painted.find(r);
      if (pit != painted.end()) {
        const auto cit = pit->second.find(c);
        if (cit != pit->second.end()) return cit->second;
      }
      const auto eit = existing.find(r);
      if (eit != existing.end()) {
        const auto cit = eit->second.find(c);
        if (cit != eit->second.end()) return cit->second;
      }
      return term::Color{-1};
    };
    for (const Source& src : sources) {
      for (auto it = src.shadows.rbegin(); it != src.shadows.rend(); ++it) {
        const TextShadowPaint& sh = *it;
        const int bx = std::clamp(sh.blur_x, 0, 32);
        const int by = std::clamp(sh.blur_y, 0, 32);
        const int ox_lo = -bx;
        const int ox_hi = bx;
        const int oy_lo = -by;
        const int oy_hi = by;
        for (int oy = oy_lo; oy <= oy_hi; ++oy) {
          double fy = 1.0;
          if (by > 0) {
            fy = 1.0 - static_cast<double>(oy < 0 ? -oy : oy) / static_cast<double>(by + 1);
            if (fy <= 0.0) continue;
          } else if (oy != 0) {
            continue;
          }
          for (int ox = ox_lo; ox <= ox_hi; ++ox) {
            double fx = 1.0;
            if (bx > 0) {
              fx = 1.0 - static_cast<double>(ox < 0 ? -ox : ox) / static_cast<double>(bx + 1);
              if (fx <= 0.0) continue;
            } else if (ox != 0) {
              continue;
            }
            const double alpha = sh.alpha * fx * fy;
            if (alpha <= 0.02) continue;
            const int ty = src.row + sh.dy + oy;
            if (ty < 0 || ty >= static_cast<int>(kMaxLines)) continue;
            for (int gw = 0; gw < src.width; ++gw) {
              const int tx = src.col + gw + sh.dx + ox;
              if (tx < 0 || tx >= 20000) continue;
              const term::Color blended = blend_shadow_color(sh.color, alpha, backdrop_at(ty, tx));
              if (blended.v < 0) continue;
              painted[ty][tx] = blended;
            }
          }
        }
      }
    }
    for (const auto& row_kv : painted) {
      const int row = row_kv.first;
      if (row < 0 || row >= static_cast<int>(kMaxLines)) continue;
      if (row >= static_cast<int>(lines.size())) lines.resize(static_cast<size_t>(row) + 1);
      set_line_backgrounds(lines[static_cast<size_t>(row)], row_kv.second);
    }
  }

  // Paints box shadows around and inside a framed box. Outer shadows skip the
  // element's border box so content, background and borders stay untouched;
  // inset shadows tint only the padding box interior, behind its glyphs.
  void paint_box_shadows(const ComputedStyle& st, std::vector<PageLine>& out, int total_w, int box_h, bool bl,
                         bool br, bool bt, bool bb, const RoundedGeom& rg) const {
    if (!st.visible || st.box_shadows.empty() || total_w <= 0 || box_h <= 0) return;
    std::map<int, std::map<int, term::Color>> existing;
    for (size_t y = 0; y < out.size(); ++y) {
      std::vector<CellGlyph> glyphs;
      line_to_glyphs(out[y], glyphs);
      const int row = static_cast<int>(y);
      for (const CellGlyph& g : glyphs) {
        if (g.style.bg.v >= 0) existing[row][g.col] = g.style.bg;
      }
    }
    std::map<int, std::map<int, term::Color>> painted;
    auto backdrop_at = [&](int r, int c) -> term::Color {
      const auto pit = painted.find(r);
      if (pit != painted.end()) {
        const auto cit = pit->second.find(c);
        if (cit != pit->second.end()) return cit->second;
      }
      const auto eit = existing.find(r);
      if (eit != existing.end()) {
        const auto cit = eit->second.find(c);
        if (cit != eit->second.end()) return cit->second;
      }
      return term::Color{-1};
    };
    auto paint_cell = [&](int r, int c, term::Color color, double alpha) {
      if (r < 0 || r >= static_cast<int>(kMaxLines) || c < 0 || c >= 20000) return;
      if (alpha <= 0.02) return;
      const term::Color blended = blend_shadow_color(color, alpha, backdrop_at(r, c));
      if (blended.v < 0) return;
      painted[r][c] = blended;
    };
    const int in_l = bl ? 1 : 0;
    const int in_r = total_w - (br ? 1 : 0);
    const int in_t = bt ? 1 : 0;
    const int in_b = box_h - (bb ? 1 : 0);
    for (auto it = st.box_shadows.rbegin(); it != st.box_shadows.rend(); ++it) {
      const Shadow& sh = *it;
      term::Color color;
      double base_alpha = 1.0;
      if (!resolve_shadow_paint(sh, st, color, base_alpha)) continue;
      const int dx = static_cast<int>(std::lround(sh.x / 8.0));
      const int dy = static_cast<int>(std::lround(sh.y / 16.0));
      const int bx = std::clamp(static_cast<int>(std::lround(std::max(0.0, sh.blur) / 8.0)), 0, 32);
      const int by = std::clamp(static_cast<int>(std::lround(std::max(0.0, sh.blur) / 16.0)), 0, 32);
      const int sx = static_cast<int>(std::lround(sh.spread / 8.0));
      const int sy = static_cast<int>(std::lround(sh.spread / 16.0));
      if (!sh.inset) {
        const int left = dx - sx;
        const int right = total_w + sx + dx;
        const int top = dy - sy;
        const int bottom = box_h + sy + dy;
        if (right <= left || bottom <= top) continue;
        const int c_lo = std::max(0, left - bx);
        const int c_hi = std::min(19999, right + bx);
        const int r_lo = std::max(0, top - by);
        const int r_hi = std::min(static_cast<int>(kMaxLines) - 1, bottom + by);
        for (int r = r_lo; r <= r_hi; ++r) {
          int out_y = 0;
          if (r < top) out_y = top - r;
          else if (r >= bottom) out_y = r - bottom + 1;
          double fy = 1.0;
          if (out_y > 0) {
            if (by <= 0) continue;
            fy = 1.0 - static_cast<double>(out_y) / static_cast<double>(by + 1);
            if (fy <= 0.0) continue;
          }
          for (int c = c_lo; c <= c_hi; ++c) {
            if (r >= 0 && r < box_h && c >= 0 && c < total_w &&
                (!rg.active || rounded_contains(rg, c + 0.5, r + 0.5, static_cast<double>(total_w),
                                               static_cast<double>(box_h))))
              continue;
            int out_x = 0;
            if (c < left) out_x = left - c;
            else if (c >= right) out_x = c - right + 1;
            double fx = 1.0;
            if (out_x > 0) {
              if (bx <= 0) continue;
              fx = 1.0 - static_cast<double>(out_x) / static_cast<double>(bx + 1);
              if (fx <= 0.0) continue;
            }
            paint_cell(r, c, color, base_alpha * fx * fy);
          }
        }
      } else {
        if (in_r <= in_l || in_b <= in_t) continue;
        const int hole_l = in_l + sx + dx;
        const int hole_r = in_r - sx + dx;
        const int hole_t = in_t + sy + dy;
        const int hole_b = in_b - sy + dy;
        const bool has_hole = hole_r > hole_l && hole_b > hole_t;
        const int b = std::max(bx, by);
        for (int r = in_t; r < in_b; ++r) {
          for (int c = in_l; c < in_r; ++c) {
            if (c < 0 || c >= 20000) continue;
            if (rg.active && !rounded_contains(rg, c + 0.5, r + 0.5, static_cast<double>(total_w),
                                              static_cast<double>(box_h))) continue;
            double falloff = 1.0;
            if (has_hole && c >= hole_l && c < hole_r && r >= hole_t && r < hole_b) {
              if (b <= 0) continue;
              const int dx_in = std::min(c - hole_l, hole_r - 1 - c);
              const int dy_in = std::min(r - hole_t, hole_b - 1 - r);
              const int din = std::min(dx_in, dy_in);
              falloff = 1.0 - static_cast<double>(din + 1) / static_cast<double>(b + 1);
              if (falloff <= 0.0) continue;
            }
            paint_cell(r, c, color, base_alpha * falloff);
          }
        }
      }
    }
    if (painted.empty()) return;
    const int need_rows = painted.rbegin()->first + 1;
    if (need_rows > static_cast<int>(out.size())) {
      const size_t capped = static_cast<size_t>(std::min(need_rows, static_cast<int>(kMaxLines)));
      if (capped > out.size()) out.resize(capped);
    }
    for (const auto& row_kv : painted) {
      const int row = row_kv.first;
      if (row < 0 || row >= static_cast<int>(out.size())) continue;
      set_line_backgrounds(out[static_cast<size_t>(row)], row_kv.second);
    }
  }

  // Wraps relative content lines in the element's padding, borders and
  // background, applying height, min/max and overflow clipping.
  std::vector<PageLine> frame_box(const ComputedStyle& st, std::vector<PageLine> content, int content_w,
                                  int forced_outer_h) {
    content_w = std::max(1, content_w);
    if (st.line_clamp > 0 && st.column_count <= 1 && st.column_width <= 0 &&
        static_cast<int>(content.size()) > st.line_clamp) {
      content.resize(static_cast<size_t>(st.line_clamp));
      clamp_line_ellipsis(content.back(), content_w, run_style(st));
    }
    const int pad_l = std::max(0, st.padding_left);
    const int pad_r = std::max(0, st.padding_right);
    const int pad_t = std::max(0, st.padding_top);
    const int pad_b = std::max(0, st.padding_bottom);
    const bool bl = st.border_left.visible();
    const bool br = st.border_right.visible();
    const bool bt = st.border_top.visible();
    const bool bb = st.border_bottom.visible();
    const bool bl_paint = st.visible && st.border_left.painted();
    const bool br_paint = st.visible && st.border_right.painted();
    const bool bt_paint = st.visible && st.border_top.painted();
    const bool bb_paint = st.visible && st.border_bottom.painted();
    const int pad_h = pad_l + pad_r + (bl ? 1 : 0) + (br ? 1 : 0);
    const int total_w = content_w + pad_h;
    const bool own_bg = st.visible && !st.has_mask && st.own_bg && st.bg.v >= 0;
    const term::Style space_style = st.visible ? bg_space_style(st) : term::Style{};

    int target_h = -1;
    if (forced_outer_h >= 0) {
      target_h = std::max(0, forced_outer_h - pad_t - pad_b - (bt ? 1 : 0) - (bb ? 1 : 0));
    } else if (st.height >= 0) {
      if (st.box_sizing == BoxSizing::BorderBox) {
        target_h = std::max(0, st.height - pad_t - pad_b - (bt ? 1 : 0) - (bb ? 1 : 0));
      } else {
        target_h = st.height;
      }
    } else if (st.aspect_w > 0 && st.aspect_h > 0) {
      // Terminal cells are 8x16 px: a width in cells maps to height lines
      // through the ratio in CSS pixels.
      const int basis_w = st.box_sizing == BoxSizing::BorderBox ? std::max(1, content_w + pad_h) : content_w;
      target_h = std::max(1, static_cast<int>(std::lround(static_cast<double>(basis_w) * 8.0 *
                                                             static_cast<double>(st.aspect_h) /
                                                             (static_cast<double>(st.aspect_w) * 16.0))));
      if (st.box_sizing == BoxSizing::BorderBox) target_h = std::max(0, target_h - pad_t - pad_b - (bt ? 1 : 0) - (bb ? 1 : 0));
    }
    auto content_height = [&](int outer_h) {
      if (st.box_sizing == BoxSizing::BorderBox) {
        return std::max(0, outer_h - pad_t - pad_b - (bt ? 1 : 0) - (bb ? 1 : 0));
      }
      return std::max(0, outer_h);
    };
    if (st.min_height > 0) {
      const int min_h = content_height(st.min_height);
      if (target_h >= 0) target_h = std::max(target_h, min_h);
      else if (min_h > static_cast<int>(content.size())) target_h = min_h;
    }
    if (st.max_height >= 0) {
      const int max_h = content_height(st.max_height);
      if (target_h < 0) {
        if (static_cast<int>(content.size()) > max_h) target_h = max_h;
      } else if (target_h > max_h) {
        target_h = max_h;
      }
    }
    const bool clip_y = st.overflow_y != Overflow::Visible || st.overflow_x != Overflow::Visible;
    const bool has_radius = style_has_border_radius(st);
    const bool simple_box = !bl && !br && !bt && !bb && pad_l == 0 && pad_r == 0 && pad_t == 0 && pad_b == 0 &&
                            !own_bg && !st.has_bg_image && !st.has_bg_gradient && !st.has_mask && target_h < 0 &&
                            !clip_y && !has_radius &&
                            !st.outline.painted() && (st.box_shadows.empty() || !st.visible) &&
                            st.clip_path.kind == ClipPathKind::None;
    if (simple_box) return content;
    if (st.overflow_x != Overflow::Visible || st.overflow_y != Overflow::Visible) {
      for (PageLine& ln : content) clip_line_cells(ln, content_w, st.text_ellipsis);
    }
    // Inline-level boxes with borders/padding: a fixed height that leaves no
    // room for the content would push the text outside the border; let the
    // border box grow to hold its content unless clipping is requested.
    const bool inline_level = st.display == Display::InlineBlock || st.display == Display::InlineFlex ||
                              st.display == Display::InlineGrid;
    if (inline_level && target_h >= 0 && !clip_y && target_h < static_cast<int>(content.size())) {
      target_h = static_cast<int>(content.size());
    }
    // A fixed border-box height measured in CSS pixels can map to fewer rows
    // than its 1-cell terminal borders need, leaving no content row. Let the
    // box grow only enough to hold its content inside the border; adding the
    // specified outer height again would multiply the box height.
    if (target_h >= 0 && !clip_y && target_h < 1 && !content.empty() &&
        ((bt || bb || pad_t || pad_b) && st.height >= 0)) {
      target_h = static_cast<int>(content.size());
    }
    if (target_h >= 0 && clip_y && static_cast<int>(content.size()) > target_h) {
      content.resize(static_cast<size_t>(target_h));
    }
    const int content_rows = target_h >= 0 ? target_h : static_cast<int>(content.size());

    const int bg_area_w = pad_l + content_w + pad_r;
    const int bg_area_h = pad_t + content_rows + pad_b;
    std::vector<PageLine> bg_lines;
    bool url_bg_painted = false;
    if (st.visible && st.has_bg_image && !st.has_mask) {
      if (const image::Image* bimg = find_bg_image(st)) {
        bg_lines = background_art_lines(st, *bimg, bg_area_w, bg_area_h, false, cur_link_, -1, false);
        url_bg_painted = !bg_lines.empty();
      }
    }
    const bool gradient_bg_painted = !url_bg_painted && st.visible && st.has_bg_gradient && !st.has_mask;
    if (gradient_bg_painted) {
      bg_lines = gradient_background_lines(st, bg_area_w, bg_area_h, pad_l, pad_t, content_w, content_rows);
    }

    const int box_h = (bt ? 1 : 0) + pad_t + content_rows + pad_b + (bb ? 1 : 0);
    RoundedGeom rg;
    auto make_border_row = [&](const BorderSide& side, bool top, bool paint) -> PageLine {
      PageLine row;
      if (total_w <= 0) return row;
      PageRun r;
      if (paint) {
        r.style = border_style(side, st);
        if (own_bg) r.style.bg = st.paint_bg;
        std::string s;
        int first_inside = 0;
        int last_inside = total_w - 1;
        if (rg.active) {
          first_inside = -1;
          last_inside = -1;
          const double cy = top ? 0.5 : static_cast<double>(box_h) - 0.5;
          for (int x = 0; x < total_w; ++x) {
            if (rounded_contains(rg, x + 0.5, cy, static_cast<double>(total_w), static_cast<double>(box_h))) {
              if (first_inside < 0) first_inside = x;
              last_inside = x;
            }
          }
        }
        for (int x = 0; x < total_w; ++x) {
          char32_t ch = U'\x2500';
          bool placed = false;
          if (top) {
            if (x == first_inside && bl_paint) {
              if (rg.corner_rounded(0) && x + 0.5 < rg.rx[0] && 0.5 < rg.ry[0]) {
                ch = U'\x256D';
                placed = true;
              } else if (first_inside == 0) {
                ch = U'\x250C';
                placed = true;
              }
            }
            if (!placed && x == last_inside && br_paint) {
              if (rg.corner_rounded(1) && x + 0.5 > total_w - rg.rx[1] && 0.5 < rg.ry[1]) {
                ch = U'\x256E';
                placed = true;
              } else if (last_inside == total_w - 1) {
                ch = U'\x2510';
                placed = true;
              }
            }
          } else {
            const double cy = box_h - 0.5;
            if (x == first_inside && bl_paint) {
              if (rg.corner_rounded(3) && x + 0.5 < rg.rx[3] && cy > box_h - rg.ry[3]) {
                ch = U'\x2570';
                placed = true;
              } else if (first_inside == 0) {
                ch = U'\x2514';
                placed = true;
              }
            }
            if (!placed && x == last_inside && br_paint) {
              if (rg.corner_rounded(2) && x + 0.5 > total_w - rg.rx[2] && cy > box_h - rg.ry[2]) {
                ch = U'\x256F';
                placed = true;
              } else if (last_inside == total_w - 1) {
                ch = U'\x2518';
                placed = true;
              }
            }
          }
          term::append_utf8(s, ch);
        }
        r.text = std::move(s);
      } else {
        r.style = space_style;
        r.text.assign(static_cast<size_t>(total_w), ' ');
      }
      row.runs.push_back(std::move(r));
      return row;
    };

    rg = make_rounded_geom(st, total_w, box_h);
    std::vector<PageLine> out;
    if (bt) out.push_back(make_border_row(st.border_top, true, bt_paint));
    const int interior_rows = pad_t + content_rows + pad_b;
    for (int ri = 0; ri < interior_rows; ++ri) {
      PageLine line;
      if (bl) {
        PageRun r;
        r.text = bl_paint ? "\xE2\x94\x82" : " ";
        if (bl_paint) {
          r.style = border_style(st.border_left, st);
          if (own_bg) r.style.bg = st.paint_bg;
        } else {
          r.style = space_style;
        }
        add_run_pl(line, r);
      }
      const int ci = ri - pad_t;
      const bool has_content = ci >= 0 && ci < content_rows && ci < static_cast<int>(content.size());
      if (!bg_lines.empty() && ri >= 0 && ri < static_cast<int>(bg_lines.size())) {
        PageLine body = bg_lines[static_cast<size_t>(ri)];
        if (has_content) {
          PageLine content_line;
          for (PageRun r : content[static_cast<size_t>(ci)].runs) {
            if (own_bg && !gradient_bg_painted && r.style.bg.v < 0) r.style.bg = st.paint_bg;
            content_line.runs.push_back(std::move(r));
          }
          if (gradient_bg_painted) overlay_line_content_keep_bg(body, content_line, pad_l);
          else overlay_line_content(body, content_line, pad_l);
        }
        for (PageRun& r : body.runs) add_run_pl(line, r);
      } else {
        if (pad_l > 0) {
          PageRun r;
          r.text.assign(static_cast<size_t>(pad_l), ' ');
          r.style = space_style;
          add_run_pl(line, r);
        }
        if (has_content) {
          for (PageRun r : content[static_cast<size_t>(ci)].runs) {
            if (own_bg && !gradient_bg_painted && r.style.bg.v < 0) r.style.bg = st.paint_bg;
            add_run_pl(line, r);
          }
        }
      }
      const int used = line_cells_used(line);
      if (own_bg || br) {
        const int target_before_border = (bl ? 1 : 0) + pad_l + content_w + pad_r;
        if (used < target_before_border) {
          PageRun r;
          r.text.assign(static_cast<size_t>(target_before_border - used), ' ');
          r.style = space_style;
          add_run_pl(line, r);
        }
      }
      if (br) {
        PageRun r;
        r.text = br_paint ? "\xE2\x94\x82" : " ";
        if (br_paint) {
          r.style = border_style(st.border_right, st);
          if (own_bg) r.style.bg = st.paint_bg;
        } else {
          r.style = space_style;
        }
        add_run_pl(line, r);
      }
      out.push_back(std::move(line));
    }
    if (bb) out.push_back(make_border_row(st.border_bottom, false, bb_paint));
    // Visible overflow keeps painting content beyond a fixed/max height, but
    // the box border and background still stop at the box height.
    if (!clip_y && target_h >= 0 && static_cast<int>(content.size()) > target_h) {
      const int left_pad = (bl ? 1 : 0) + pad_l;
      for (size_t i = static_cast<size_t>(target_h); i < content.size(); ++i) {
        PageLine over;
        if (!content[i].runs.empty()) {
          if (left_pad > 0) {
            PageRun pad;
            pad.text.assign(static_cast<size_t>(left_pad), ' ');
            pad.style = space_style;
            over.runs.push_back(std::move(pad));
          }
          for (const PageRun& r : content[i].runs) over.runs.push_back(r);
        }
        out.push_back(std::move(over));
      }
    }
    if (rg.active) {
      for (size_t yi = 0; yi < out.size() && static_cast<int>(yi) < box_h; ++yi) {
        apply_rounded_clip_to_line(out[yi], static_cast<int>(yi), rg, total_w, box_h);
      }
    }
    if (st.visible) {
      bool any_drop = false;
      ComputedStyle drop_st = st;
      for (const FilterFunction& f : st.filters) {
        if (f.kind != FilterKind::DropShadow) continue;
        if (!any_drop) {
          any_drop = true;
          drop_st.box_shadows.clear();
        }
        Shadow sh;
        sh.x = f.dx;
        sh.y = f.dy;
        sh.blur = f.value;
        if (f.current_color) {
          sh.current_color = true;
        } else {
          sh.current_color = false;
          sh.color = term::Color{rgb_to_xterm(static_cast<int>(std::lround(std::clamp(f.cr, 0.0, 255.0))),
                                             static_cast<int>(std::lround(std::clamp(f.cg, 0.0, 255.0))),
                                             static_cast<int>(std::lround(std::clamp(f.cb, 0.0, 255.0))))};
        }
        drop_st.box_shadows.push_back(sh);
      }
      if (any_drop) paint_box_shadows(drop_st, out, total_w, box_h, bl, br, bt, bb, rg);
    }
    if (st.visible && !st.box_shadows.empty()) {
      paint_box_shadows(st, out, total_w, box_h, bl, br, bt, bb, rg);
    }
    if (st.clip_path.kind != ClipPathKind::None) {
      const ClipTester ct = make_clip_tester(st, total_w, box_h, content_w, content_rows);
      for (size_t yi = 0; yi < out.size(); ++yi) apply_clip_to_line(out[yi], static_cast<int>(yi), ct);
    }
    if (st.visible && st.outline.painted() && total_w > 0 && !out.empty()) {
      const term::Style os = border_style(st.outline, st);
      const BorderGlyphs og = border_glyphs(st.outline.style);
      const int off = st.outline_offset;
      if (off < 0) {
        // Negative outline-offset moves the outline inside the box. The cell
        // grid supports one-cell steps; the outline paints over box content.
        const int box_rows = std::max(1, box_h);
        int inset = -off;
        inset = std::min(inset, std::max(0, (total_w - 1) / 2));
        inset = std::min(inset, std::max(0, (box_rows - 1) / 2));
        if (inset > 0) {
          if (static_cast<int>(out.size()) < box_rows) out.resize(static_cast<size_t>(box_rows));
          for (PageLine& ln : out) {
            int used = 0;
            for (const PageRun& r : ln.runs) used += cells_of(r.text);
            if (used < total_w) {
              PageRun pad;
              pad.text.assign(static_cast<size_t>(total_w - used), ' ');
              pad.style = space_style;
              ln.runs.push_back(std::move(pad));
            }
          }
          const int left = inset;
          const int right = total_w - 1 - inset;
          const int top = inset;
          const int bottom = box_rows - 1 - inset;
          auto put_text = [&](int y, int x, const std::string& text) {
            if (y < 0 || y >= static_cast<int>(out.size()) || text.empty()) return;
            PageRun rr;
            rr.style = os;
            rr.text = text;
            place_run_at(out[static_cast<size_t>(y)], x, rr);
          };
          std::string top_row, bottom_row;
          for (int x = left; x <= right; ++x) {
            char32_t tc = x == left ? og.tl : x == right ? og.tr : og.h;
            char32_t bc = x == left ? og.bl : x == right ? og.br : og.h;
            term::append_utf8(top_row, tc);
            term::append_utf8(bottom_row, bc);
          }
          put_text(top, left, top_row);
          if (bottom != top) put_text(bottom, left, bottom_row);
          std::string rv;
          term::append_utf8(rv, og.v);
          for (int y = top + 1; y < bottom; ++y) {
            put_text(y, left, rv);
            if (right != left) put_text(y, right, rv);
          }
        }
      } else {
        const int gap_x = off;
        const int gap_y = (off + 1) / 2;
        const int ow = total_w + 2 + 2 * gap_x;
        const int oh = box_h + 2 + 2 * gap_y;
        const RoundedGeom org = rg.active ? make_expanded_rounded_geom(
                                                 rg, 1.0 + static_cast<double>(gap_x),
                                                 1.0 + static_cast<double>(gap_y), ow, oh)
                                           : RoundedGeom{};
        auto outline_row = [&](bool top) {
          PageLine row;
          PageRun r;
          r.style = os;
          std::string s;
          int first_inside = 0;
          int last_inside = ow - 1;
          if (org.active) {
            first_inside = -1;
            last_inside = -1;
            const double cy = top ? 0.5 : static_cast<double>(oh) - 0.5;
            for (int x = 0; x < ow; ++x) {
              if (rounded_contains(org, x + 0.5, cy, static_cast<double>(ow), static_cast<double>(oh))) {
                if (first_inside < 0) first_inside = x;
                last_inside = x;
              }
            }
          }
          for (int x = 0; x < ow; ++x) {
            char32_t ch = og.h;
            if (x == first_inside) {
              if (top) {
                ch = (org.corner_rounded(0) && x + 0.5 < org.rx[0] && 0.5 < org.ry[0]) ? U'\x256D' : og.tl;
              } else {
                const double cy = oh - 0.5;
                ch = (org.corner_rounded(3) && x + 0.5 < org.rx[3] && cy > oh - org.ry[3]) ? U'\x2570' : og.bl;
              }
            } else if (x == last_inside) {
              if (top) {
                ch = (org.corner_rounded(1) && x + 0.5 > ow - org.rx[1] && 0.5 < org.ry[1]) ? U'\x256E' : og.tr;
              } else {
                const double cy = oh - 0.5;
                ch = (org.corner_rounded(2) && x + 0.5 > ow - org.rx[2] && cy > oh - org.ry[2]) ? U'\x256F' : og.br;
              }
            }
            term::append_utf8(s, ch);
          }
          r.text = std::move(s);
          row.runs.push_back(std::move(r));
          return row;
        };
        auto blank_row = [&]() {
          PageLine row;
          PageRun r;
          r.text.assign(static_cast<size_t>(std::max(1, ow)), ' ');
          row.runs.push_back(std::move(r));
          return row;
        };
        std::vector<PageLine> framed;
        framed.reserve(out.size() + static_cast<size_t>(2 + 2 * gap_y));
        framed.push_back(outline_row(true));
        for (int g = 0; g < gap_y; ++g) framed.push_back(blank_row());
        for (PageLine& ln : out) {
          PageLine nl;
          PageRun lb;
          lb.style = os;
          term::append_utf8(lb.text, og.v);
          nl.runs.push_back(std::move(lb));
          if (gap_x > 0) {
            PageRun gap;
            gap.text.assign(static_cast<size_t>(gap_x), ' ');
            nl.runs.push_back(std::move(gap));
          }
          int used = 0;
          for (PageRun& r : ln.runs) {
            used += cells_of(r.text);
            nl.runs.push_back(std::move(r));
          }
          if (used < total_w) {
            PageRun pad;
            pad.text.assign(static_cast<size_t>(total_w - used), ' ');
            pad.style = space_style;
            nl.runs.push_back(std::move(pad));
          }
          if (gap_x > 0) {
            PageRun gap;
            gap.text.assign(static_cast<size_t>(gap_x), ' ');
            nl.runs.push_back(std::move(gap));
          }
          PageRun rb;
          rb.style = os;
          term::append_utf8(rb.text, og.v);
          nl.runs.push_back(std::move(rb));
          framed.push_back(std::move(nl));
        }
        for (int g = 0; g < gap_y; ++g) framed.push_back(blank_row());
        framed.push_back(outline_row(false));
        if (org.active) {
          for (size_t yi = 0; yi < framed.size() && static_cast<int>(yi) < oh; ++yi) {
            apply_rounded_clip_to_line(framed[yi], static_cast<int>(yi), org, ow, oh);
          }
        }
        out = std::move(framed);
      }
    }
    return out;
  }

  struct BoxGeom {
    int content_w = 1;
    int box_left = 0;
    int vertical_shift = 0;
  };

  BoxGeom block_geom(const ComputedStyle& st, const Flow& parent_flow) const {
    BoxGeom g;
    const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    const int ml = st.margin_left;
    const int mr = std::max(0, st.margin_right);
    int content_w = -1;
    if (st.width >= 0) {
      if (st.box_sizing == BoxSizing::BorderBox) content_w = std::max(1, st.width - pad_h);
      else content_w = std::max(1, st.width);
    } else if (st.height >= 0 && st.aspect_w > 0 && st.aspect_h > 0) {
      const double w_cells = static_cast<double>(st.height) * 2.0 * static_cast<double>(st.aspect_w) /
                             static_cast<double>(st.aspect_h);
      int derived = std::max(1, static_cast<int>(std::lround(w_cells)));
      if (st.box_sizing == BoxSizing::BorderBox) derived = std::max(1, derived - pad_h);
      content_w = std::max(1, parent_flow.avail - ml - mr - pad_h);
      content_w = std::min(content_w, derived);
    }
    if (content_w < 0) content_w = std::max(1, parent_flow.avail - ml - mr - pad_h);
    if (st.max_width >= 0) content_w = std::min(content_w, std::max(1, st.max_width));
    if (st.min_width > 0) content_w = std::max(content_w, st.min_width);
    int left_rel = ml;
    {
      const int outer = content_w + pad_h;
      const int extra = std::max(0, parent_flow.avail - ml - mr - outer);
      if (st.margin_left_auto && st.margin_right_auto) left_rel += extra / 2;
      else if (st.margin_left_auto) left_rel += extra;
    }
    if (st.position == Position::Relative) {
      if (st.has_left) left_rel += st.left;
      else if (st.has_right) left_rel -= st.right;
    }
    g.content_w = std::max(1, content_w);
    g.box_left = std::max(0, parent_flow.base + left_rel);
    int vshift = 0;
    if (st.position == Position::Relative) {
      if (st.has_top) vshift += st.top;
      else if (st.has_bottom) vshift -= st.bottom;
    }
    g.vertical_shift = std::max(0, vshift);
    return g;
  }

  // Extra rows to push a sticky box down so it sticks to the viewport top at
  // the supplied scroll offset (approximation: the whole document is laid out
  // and the scroll offset shifts the viewport window).
  int nested_scroll_total() const {
    int nested_scroll = 0;
    for (const LayoutScope& sc : scopes_) nested_scroll += sc.scroll_y;
    return nested_scroll;
  }

  bool sticky_is_layered(const ComputedStyle& st) const {
    return st.position == Position::Sticky && st.has_top && nested_scroll_total() == 0;
  }

  // Emits a page-level sticky box as a composited layer plus blank flow
  // placeholders, so scrolling only moves the layer instead of relaying out.
  void emit_sticky_layer(const Node* n, const ComputedStyle& st, std::vector<PageLine>& lines, int left) {
    scroll_dependent_ = true;
    ScrollLayer layer;
    layer.node = n;
    layer.sticky = true;
    layer.x = scope_x_off() + left;
    layer.y = scope_base_y() + static_cast<int>(out_->size());
    layer.top = std::max(0, st.top);
    layer.z = st.z_index_auto ? 1 : (st.z_index >= 0 ? st.z_index + 1 : st.z_index);
    const size_t count = lines.size();
    layer.lines = std::move(lines);
    scroll_layers_.push_back(std::move(layer));
    for (size_t i = 0; i < count; ++i) push_blank_line();
  }

  int sticky_top_shift(const ComputedStyle& st) const {
    if (st.position != Position::Sticky || !st.has_top) return 0;
    scroll_dependent_ = true;
    const int nested_scroll = nested_scroll_total();
    if (nested_scroll > 0) {
      const int cur_local_y = static_cast<int>(out_->size());
      const int want_local_y = nested_scroll + std::max(0, st.top);
      return std::max(0, want_local_y - cur_local_y);
    }
    return 0;
  }

  // Paints character-cell scrollbar thumbs/tracks for overflow containers.
  // To keep legacy text-only output unchanged, scrollbars paint only when the
  // page asks for them with scrollbar-width: thin or scrollbar-color.
  void paint_scrollbars(const ComputedStyle& st, std::vector<PageLine>& lines, int content_w, int content_h,
                        int scroll_left, int scroll_top, int raw_w, int raw_h, int left_inset, int top_inset) {
    if (st.scrollbar_width == ScrollbarWidth::None) return;
    if (st.scrollbar_width != ScrollbarWidth::Thin && st.scrollbar_color_auto) return;
    if (lines.empty() || content_w <= 0 || content_h <= 0) return;
    const int total_h = static_cast<int>(lines.size());
    const bool vbar = raw_h > content_h;
    const bool hbar = raw_w > content_w;
    auto make_style = [&](bool thumb) {
      term::Style s;
      if (!st.scrollbar_color_auto) {
        s.fg = thumb ? st.scrollbar_thumb : st.scrollbar_track;
      } else {
        s.fg = st.fg;
        s.reverse = thumb;
      }
      return s;
    };
    if (vbar) {
      const int col = left_inset + std::max(0, content_w - 1);
      const int track_h = std::max(1, content_h);
      const int thumb_h = std::clamp((track_h * track_h) / std::max(1, raw_h), 1, track_h);
      const int max_scroll = std::max(1, raw_h - content_h);
      const int thumb_top = std::clamp((scroll_top * (track_h - thumb_h)) / max_scroll, 0, track_h - thumb_h);
      for (int r = 0; r < track_h; ++r) {
        const int line = top_inset + r;
        if (line < 0 || line >= total_h || col < 0) continue;
        PageRun run;
        run.text = (r >= thumb_top && r < thumb_top + thumb_h) ? "\xE2\x96\x88" : "\xE2\x94\x82";
        run.style = make_style(r >= thumb_top && r < thumb_top + thumb_h);
        place_run_at(lines[static_cast<size_t>(line)], col, run);
      }
    }
    if (hbar) {
      const int row = top_inset + std::max(0, content_h - 1);
      if (row >= 0 && row < total_h) {
        const int track_w = std::max(1, content_w - (vbar ? 1 : 0));
        const int thumb_w = std::clamp((track_w * track_w) / std::max(1, raw_w), 1, track_w);
        const int max_scroll = std::max(1, raw_w - content_w);
        const int thumb_left = std::clamp((scroll_left * (track_w - thumb_w)) / max_scroll, 0, track_w - thumb_w);
        for (int c = 0; c < track_w; ++c) {
          const bool thumb = c >= thumb_left && c < thumb_left + thumb_w;
          PageRun run;
          run.text = thumb ? "\xE2\x96\x88" : "\xE2\x94\x80";
          run.style = make_style(thumb);
          place_run_at(lines[static_cast<size_t>(row)], left_inset + c, run);
        }
      }
    }
  }

  void append_shifted_lines(std::vector<PageLine>&& lines, int left, bool blank_ok,
                            term::Color pad_bg = term::Color{-1}) {
    for (PageLine& ln : lines) {
      if (ln.runs.empty()) {
        if (blank_ok) out_->push_back(PageLine{});
        continue;
      }
      if (left > 0) {
        PageLine shifted;
        PageRun pad;
        pad.text.assign(static_cast<size_t>(left), ' ');
        pad.style.bg = pad_bg;
        shifted.runs.push_back(std::move(pad));
        for (PageRun& r : ln.runs) shifted.runs.push_back(std::move(r));
        out_->push_back(std::move(shifted));
      } else {
        out_->push_back(std::move(ln));
      }
    }
  }

  enum class BlockContent { Normal, Flex, Grid };

  std::vector<PageLine> box_content(const Node* n, const ComputedStyle& st, int content_w, int depth, BlockContent kind) {
    if (st.content_visibility_hidden) return {};
    if (kind == BlockContent::Flex) return layout_flex_content(n, st, content_w, depth);
    if (kind == BlockContent::Grid) return layout_grid_content(n, st, content_w, depth);
    return layout_block_content(n, st, content_w, depth);
  }

  // Multi-column layout: content wraps at the column width, then the
  // resulting lines are balanced across the columns and placed side by side.
  LayoutScope make_layout_scope(BfcCtx* bfc, int base_y, int x_off, const ComputedStyle& st,
                               int origin_x, int origin_y, int content_w, int content_h) const {
    LayoutScope sc;
    sc.bfc = bfc;
    sc.base_y = base_y;
    sc.x_off = x_off;
    if (st.position != Position::Static) {
      sc.positioned = true;
      sc.cb_x = origin_x + (st.border_left.visible() ? 1 : 0);
      sc.cb_y = origin_y + (st.border_top.visible() ? 1 : 0);
      sc.cb_w = std::max(1, content_w) + std::max(0, st.padding_left) + std::max(0, st.padding_right);
      sc.cb_h = content_h >= 0 ? content_h + std::max(0, st.padding_top) + std::max(0, st.padding_bottom) : -1;
    }
    return sc;
  }

  std::vector<PageLine> layout_block_children_subset(const Node* n, const ComputedStyle& st, int content_w, int depth,
                                                    const std::vector<const Node*>& kids, bool gen_before,
                                                    bool gen_after) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = (st.rtl && st.align == TextAlign::Left) ? TextAlign::Right : st.align;
    cf.align_last = st.align_last;
    cf.text_justify = st.text_justify;
    cf.rtl = st.rtl;
    cf.first_indent = st.text_indent;
    cf.line_height = st.line_height;
    cf.nowrap = st.nowrap;
    cf.pre_space = st.pre_space;
    cf.text_wrap = st.text_wrap;
    cf.break_anywhere = st.break_anywhere;
    cf.word_spacing = st.word_spacing;
    cf.rtl = st.rtl;
    cf.bg = st.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    if (gen_before) emit_generated(*n, st, PseudoElement::Before);
    std::vector<std::pair<const Node*, ComputedStyle>> deferred_abs;
    for (const Node* child : kids) {
      if (child != nullptr && child->type == NodeType::Element && child->ns == Namespace::Html &&
          hidden_nodes_.count(child) == 0) {
        ComputedStyle cst = compute_style(*child, st, std::max(1, content_w), -1);
        if (cst.display != Display::None && !cst.clip_hidden &&
            (cst.position == Position::Absolute || cst.position == Position::Fixed) &&
            cst.has_bottom && !cst.has_top) {
          deferred_abs.emplace_back(child, cst);
          continue;
        }
      }
      walk_node(child, st, depth + 1);
    }
    if (gen_after) emit_generated(*n, st, PseudoElement::After);
    flush();
    if (!deferred_abs.empty()) {
      const int target_h = explicit_content_height(st, content_w);
      const int final_h = target_h >= 0 ? target_h : static_cast<int>(sink.size());
      for (const auto& da : deferred_abs) {
        const ComputedStyle& cst = da.second;
        const int local_h = cst.position == Position::Absolute ? final_h + std::max(0, st.padding_bottom) : 0;
        render_abs_with_geometry(da.first, cst, st, content_w, local_h, depth + 1);
      }
    }
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  std::vector<PageLine> layout_multicol_span(const Node* child, const ComputedStyle& parent_st, int content_w,
                                             int depth) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    std::vector<InlineItem> saved_pend = std::move(pend_);
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = (parent_st.rtl && parent_st.align == TextAlign::Left) ? TextAlign::Right : parent_st.align;
    cf.first_indent = 0;
    cf.line_height = parent_st.line_height;
    cf.nowrap = parent_st.nowrap;
    cf.pre_space = parent_st.pre_space;
    cf.text_wrap = parent_st.text_wrap;
    cf.break_anywhere = parent_st.break_anywhere;
    cf.word_spacing = parent_st.word_spacing;
    cf.rtl = parent_st.rtl;
    cf.bg = parent_st.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    walk_node(child, parent_st, depth + 1);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    pend_ = std::move(saved_pend);
    return sink;
  }

  std::vector<PageLine> balance_multicol_lines(std::vector<PageLine> raw, int content_w, int ncols, int cw, int gap,
                                               const ComputedStyle& st) {
    trim_blank_edges(raw);
    if (raw.empty()) return {};
    const int total = static_cast<int>(raw.size());
    int col_h = std::max(1, (total + ncols - 1) / ncols);
    if (st.column_fill == ColumnFill::Auto) {
      col_h = st.height > 0 ? std::max(1, st.height) : total;
    }
    std::vector<PageLine> flow_lines(static_cast<size_t>(col_h));
    for (int c = 0; c < ncols; ++c) {
      const int start = c * col_h;
      const int end = std::min(total, start + col_h);
      const int x = c * (cw + gap);
      for (int li = start; li < end; ++li) {
        const int dst_y = li - start;
        if (dst_y < 0 || dst_y >= static_cast<int>(flow_lines.size())) break;
        int cursor = 0;
        for (const PageRun& r : raw[static_cast<size_t>(li)].runs) {
          place_run_at(flow_lines[static_cast<size_t>(dst_y)], x + cursor, r);
          cursor += cells_of(r.text);
        }
      }
    }
    if (st.column_rule.visible()) {
      term::Style rs;
      rs.fg = paint_color(st, st.column_rule.current_color ? st.fg : st.column_rule.color, st.paint_backdrop);
      for (int c = 0; c + 1 < ncols; ++c) {
        const int rx = c * (cw + gap) + cw + gap / 2;
        if (rx >= content_w) continue;
        PageRun rr;
        rr.text = "\xE2\x94\x82";
        rr.style = rs;
        for (PageLine& ln : flow_lines) place_run_at(ln, rx, rr);
      }
    }
    return flow_lines;
  }

  void render_multicol_box(const Node* n, const ComputedStyle& st, const Flow& parent_flow, int depth) {
    flush();
    const BoxGeom g = block_geom(st, parent_flow);
    const int content_w = g.content_w;
    const int gap = st.column_gap_explicit ? std::max(0, st.column_gap) : 1;
    int ncols = 1;
    int cw = content_w;
    if (st.column_count > 1) {
      ncols = std::min(st.column_count, 16);
    } else if (st.column_width > 0) {
      ncols = std::clamp((content_w + gap) / (std::max(1, st.column_width) + gap), 1, 16);
    }
    if (ncols > 1) {
      if (st.column_width > 0 && st.column_count < 0) cw = std::max(1, st.column_width);
      else cw = std::max(1, (content_w - gap * (ncols - 1)) / ncols);
      if (cw * ncols + gap * (ncols - 1) > content_w) ncols = std::max(1, (content_w + gap) / (cw + gap));
    }
    if (ncols <= 1) cw = content_w;
    const int pre = (st.margin_before > 0 && !out_->empty() && !out_->back().runs.empty()) ? 1 : 0;
    const int frame_top = (st.border_top.visible() ? 1 : 0) + std::max(0, st.padding_top);
    const int frame_left = (st.border_left.visible() ? 1 : 0) + std::max(0, st.padding_left);
    const int frame_bottom = (st.border_bottom.visible() ? 1 : 0) + std::max(0, st.padding_bottom);
    const int origin_y = scope_base_y() + static_cast<int>(out_->size()) + pre + g.vertical_shift;
    const int origin_x = scope_x_off() + g.box_left;
    const bool scroll_container = style_is_scroll_container(st);
    const auto [scroll_left, scroll_top] = scroll_offset_for(n);
    scopes_.push_back(make_layout_scope(scopes_.empty() ? nullptr : scopes_.back().bfc,
                                        origin_y + frame_top, origin_x + frame_left, st, origin_x, origin_y,
                                        g.content_w, explicit_content_height(st, g.content_w)));
    if (scroll_container) {
      scopes_.back().scroll_x = scroll_left;
      scopes_.back().scroll_y = scroll_top;
    }
    bool has_span = false;
    if (ncols > 1 && n != nullptr) {
      for (const auto& ch : n->children) {
        const Node* child = ch.get();
        if (child == nullptr || child->type != NodeType::Element || child->ns != Namespace::Html) continue;
        if (hidden_nodes_.count(child) != 0) continue;
        ComputedStyle cst = compute_style(*child, st, std::max(1, cw), -1);
        if (cst.column_span_all && cst.display != Display::None && !cst.clip_hidden &&
            cst.position != Position::Absolute && cst.position != Position::Fixed) {
          has_span = true;
          break;
        }
      }
    }
    std::vector<PageLine> flow_lines;
    if (ncols <= 1 || !has_span) {
      std::vector<PageLine> raw = box_content(n, st, cw, depth, BlockContent::Normal);
      apply_block_pseudos(n, st, raw);
      if (ncols <= 1) flow_lines = std::move(raw);
      else flow_lines = balance_multicol_lines(std::move(raw), content_w, ncols, cw, gap, st);
    } else {
      std::vector<PageLine> combined;
      std::vector<const Node*> group;
      bool first_group = true;
      bool applied_pseudos = false;
      auto flush_group = [&](bool last) {
        const bool gen_before = first_group;
        first_group = false;
        std::vector<PageLine> raw_group =
            layout_block_children_subset(n, st, cw, depth, group, gen_before, last);
        group.clear();
        if (raw_group.empty()) return;
        if (!applied_pseudos) {
          apply_block_pseudos(n, st, raw_group);
          applied_pseudos = true;
        }
        std::vector<PageLine> cols = balance_multicol_lines(std::move(raw_group), content_w, ncols, cw, gap, st);
        for (PageLine& ln : cols) combined.push_back(std::move(ln));
      };
      for (const auto& ch : n->children) {
        const Node* child = ch.get();
        bool is_span = false;
        if (child != nullptr && child->type == NodeType::Element && child->ns == Namespace::Html &&
            hidden_nodes_.count(child) == 0) {
          ComputedStyle cst = compute_style(*child, st, std::max(1, cw), -1);
          is_span = cst.column_span_all && cst.display != Display::None && !cst.clip_hidden &&
                    cst.position != Position::Absolute && cst.position != Position::Fixed;
        }
        if (!is_span) {
          group.push_back(child);
          continue;
        }
        flush_group(false);
        std::vector<PageLine> span_lines = layout_multicol_span(child, st, content_w, depth);
        trim_blank_edges(span_lines);
        for (PageLine& ln : span_lines) combined.push_back(std::move(ln));
      }
      flush_group(true);
      if (!applied_pseudos) {
        std::vector<PageLine> none;
        apply_block_pseudos(n, st, none);
      }
      flow_lines = std::move(combined);
    }
    scopes_.pop_back();
    int raw_h = static_cast<int>(flow_lines.size());
    int raw_w = 0;
    for (const PageLine& ln : flow_lines) raw_w = std::max(raw_w, line_cells_used(ln));
    if (scroll_container) {
      if (scroll_top > 0) {
        const size_t drop = std::min(static_cast<size_t>(scroll_top), flow_lines.size());
        flow_lines.erase(flow_lines.begin(), flow_lines.begin() + static_cast<std::ptrdiff_t>(drop));
      }
      if (scroll_left > 0) crop_lines_left(flow_lines, scroll_left);
    }
    std::vector<PageLine> lines = frame_box(st, std::move(flow_lines), content_w, -1);
    int box_left = g.box_left;
    const int box_w = transform_total_width(st, content_w);
    const int box_h = static_cast<int>(lines.size());
    if (style_has_transform(st)) {
      TransformedBox tb = apply_box_transform(st, std::move(lines), box_w,
                                               state_.runtime_motion_paths);
      lines = std::move(tb.lines);
      box_left += tb.x_offset;
      if (box_left < 0) {
        crop_lines_left(lines, -box_left);
        box_left = 0;
      }
    }
    if (n != nullptr) {
      const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                        (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
      if (scroll_container) {
        paint_scrollbars(st, lines, content_w, std::max(1, box_h - frame_top - frame_bottom),
                         scroll_left, scroll_top, raw_w + pad_h, raw_h, frame_left, frame_top);
      }
      add_box_info(n, origin_x, origin_y, box_w, box_h, scroll_left, scroll_top,
                   std::max(box_w, raw_w + pad_h), std::max(box_h, raw_h + frame_top + frame_bottom),
                   scroll_container, false, &st);
    }
    flush();
    space_before(st.margin_before);
    const bool layered_sticky = sticky_is_layered(st);
    const int sticky = layered_sticky ? 0 : sticky_top_shift(st);
    for (int i = 0; i < g.vertical_shift + sticky; ++i) push_blank_line();
    if (layered_sticky) emit_sticky_layer(n, st, lines, box_left);
    else append_shifted_lines(std::move(lines), box_left, true, parent_flow.bg);
    space_after(st.margin_after);
  }

  void render_block_box(const Node* n, const ComputedStyle& st, const Flow& parent_flow, int depth, BlockContent kind) {
    flush();
    const bool new_bfc = kind != BlockContent::Normal || st.overflow_x != Overflow::Visible ||
                         st.overflow_y != Overflow::Visible;
    if (new_bfc) advance_to_abs_y(avoid_floats_y(parent_flow));
    const BoxGeom g = block_geom(st, parent_flow);
    const int pre = (st.margin_before > 0 && !out_->empty() && !out_->back().runs.empty()) ? 1 : 0;
    const int frame_top = (st.border_top.visible() ? 1 : 0) + std::max(0, st.padding_top);
    const int frame_left = (st.border_left.visible() ? 1 : 0) + std::max(0, st.padding_left);
    const int frame_bottom = (st.border_bottom.visible() ? 1 : 0) + std::max(0, st.padding_bottom);
    const int origin_y = scope_base_y() + static_cast<int>(out_->size()) + pre + g.vertical_shift;
    const int origin_x = scope_x_off() + g.box_left;
    const bool scroll_container = st.overflow_x == Overflow::Scroll || st.overflow_x == Overflow::Auto ||
                                  st.overflow_y == Overflow::Scroll || st.overflow_y == Overflow::Auto;
    const auto [scroll_left, scroll_top] = scroll_offset_for(n);
    scopes_.push_back(make_layout_scope(scopes_.empty() ? nullptr : scopes_.back().bfc,
                                        origin_y + frame_top, origin_x + frame_left, st, origin_x, origin_y,
                                        g.content_w, explicit_content_height(st, g.content_w)));
    if (scroll_container) {
      scopes_.back().scroll_x = scroll_left;
      scopes_.back().scroll_y = scroll_top;
    }
    std::vector<PageLine> raw_content = box_content(n, st, g.content_w, depth, kind);
    scopes_.pop_back();
    if (kind == BlockContent::Normal) apply_block_pseudos(n, st, raw_content);
    int raw_h = static_cast<int>(raw_content.size());
    int raw_w = 0;
    for (const PageLine& ln : raw_content) raw_w = std::max(raw_w, line_cells_used(ln));
    if (scroll_container) {
      if (scroll_top > 0) {
        const size_t drop = std::min(static_cast<size_t>(scroll_top), raw_content.size());
        raw_content.erase(raw_content.begin(), raw_content.begin() + static_cast<std::ptrdiff_t>(drop));
      }
      if (scroll_left > 0) crop_lines_left(raw_content, scroll_left);
    }
    std::vector<PageLine> lines = frame_box(st, std::move(raw_content), g.content_w, -1);
    int box_left = g.box_left;
    const int box_w = transform_total_width(st, g.content_w);
    const int box_h = static_cast<int>(lines.size());
    if (style_has_transform(st)) {
      TransformedBox tb = apply_box_transform(st, std::move(lines), box_w, state_.runtime_motion_paths);
      lines = std::move(tb.lines);
      box_left += tb.x_offset;
      if (box_left < 0) {
        crop_lines_left(lines, -box_left);
        box_left = 0;
      }
    }
    const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    const int scroll_w = std::max(box_w, raw_w + pad_h);
    const int scroll_h = std::max(box_h, raw_h + frame_top + frame_bottom);
    if (scroll_container) {
      paint_scrollbars(st, lines, g.content_w, std::max(1, static_cast<int>(lines.size()) - frame_top - frame_bottom),
                       scroll_left, scroll_top, raw_w + pad_h, raw_h, frame_left, frame_top);
    }
    add_box_info(n, origin_x, origin_y, box_w, box_h, scroll_left, scroll_top, scroll_w, scroll_h,
                 scroll_container, false, &st);
    flush();
    space_before(st.margin_before);
    const bool layered_sticky = sticky_is_layered(st);
    const int sticky = layered_sticky ? 0 : sticky_top_shift(st);
    for (int i = 0; i < g.vertical_shift + sticky; ++i) push_blank_line();
    if (layered_sticky) emit_sticky_layer(n, st, lines, box_left);
    else append_shifted_lines(std::move(lines), box_left, true, parent_flow.bg);
    space_after(st.margin_after);
  }

  // An inline-block box stays in the inline flow when it fits on one line;
  // its runs (borders, padding, background fill and content) become inline
  // atoms. Multi-line boxes fall back to a block placed at the current base.
  void render_inline_block(const Node* n, const ComputedStyle& st, const Flow& flow, int depth, BlockContent kind) {
    const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    int content_w = -1;
    if (st.width >= 0) {
      content_w = st.box_sizing == BoxSizing::BorderBox ? std::max(1, st.width - pad_h) : std::max(1, st.width);
    } else {
      content_w = std::max(1, estimate_width_styled(n, st, depth + 1));
    }
    if (st.min_width > 0) content_w = std::max(content_w, st.min_width);
    if (st.max_width >= 0) content_w = std::min(content_w, std::max(1, st.max_width));
    const int ml = std::max(0, st.margin_left);
    const int mr = std::max(0, st.margin_right);
    const int avail = std::max(1, flow.avail - ml - mr);
    content_w = std::max(1, std::min(content_w, std::max(1, avail - pad_h)));
    std::vector<InlineItem> outer_pend = std::move(pend_);
    pend_.clear();
    BfcCtx item_bfc;
    const bool scroll_container = style_is_scroll_container(st);
    const auto [scroll_left, scroll_top] = scroll_offset_for(n);
    scopes_.push_back(make_layout_scope(&item_bfc, 0, 0, st, 0, 0, content_w,
                                        explicit_content_height(st, content_w)));
    if (scroll_container) {
      scopes_.back().scroll_x = scroll_left;
      scopes_.back().scroll_y = scroll_top;
    }
    std::vector<PageLine> raw = box_content(n, st, content_w, depth, kind);
    scopes_.pop_back();
    const int total_w = content_w + pad_h;
    bool flatten_overlays = raw.size() <= 1 && total_w + ml + mr <= flow.avail && !item_bfc.layers.empty();
    if (flatten_overlays) {
      // A single-line inline-block is one terminal row, so a single-line
      // absolute overlay that fits inside its CSS box paints on that row
      // instead of turning the box into a multi-line block. Overlays below
      // the box or spanning several rows keep the normal layer path.
      int box_h_est = explicit_content_height(st, content_w);
      if (box_h_est < 0) {
        box_h_est = 1;
        if (n != nullptr) {
          for (const auto& ch : n->children) {
            const Node* child = ch.get();
            if (child == nullptr || child->type != NodeType::Element || child->ns != Namespace::Html ||
                hidden_nodes_.count(child) != 0)
              continue;
            ComputedStyle cst = compute_style(*child, st, std::max(1, content_w), -1);
            if (cst.display == Display::None || cst.clip_hidden || cst.position == Position::Absolute ||
                cst.position == Position::Fixed)
              continue;
            int child_h = explicit_content_height(cst, content_w);
            if (child_h >= 0) {
              const int chrome_h = std::max(0, cst.padding_top) + std::max(0, cst.padding_bottom) +
                                   (cst.border_top.visible() ? 1 : 0) + (cst.border_bottom.visible() ? 1 : 0);
              child_h += chrome_h;
            } else if (child->name == "input" || child->name == "select" || child->name == "button" ||
                       child->name == "textarea") {
              child_h = 1;
            }
            if (child_h > box_h_est) box_h_est = child_h;
          }
        }
      }
      for (const FloatLayer& ly : item_bfc.layers) {
        if (ly.lines.empty()) continue;
        const int lw = line_cells_used(ly.lines[0]);
        if (ly.lines.size() != 1 || ly.x < 0 || ly.y < 0 || ly.x + lw > content_w ||
            ly.y + 1 > box_h_est) {
          flatten_overlays = false;
          break;
        }
      }
    }
    if (flatten_overlays) {
      std::vector<FloatLayer> flat;
      flat.reserve(item_bfc.layers.size());
      for (const FloatLayer& ly : item_bfc.layers) {
        if (ly.lines.empty()) continue;
        FloatLayer copy = ly;
        copy.y = 0;
        flat.push_back(std::move(copy));
      }
      composite_layers(raw, flat);
    } else {
      composite_layers(raw, item_bfc.layers);
    }
    pend_ = std::move(outer_pend);
    int raw_h = static_cast<int>(raw.size());
    int raw_w = 0;
    for (const PageLine& ln : raw) raw_w = std::max(raw_w, line_cells_used(ln));
    if (scroll_container) {
      if (scroll_top > 0) {
        const size_t drop = std::min(static_cast<size_t>(scroll_top), raw.size());
        raw.erase(raw.begin(), raw.begin() + static_cast<std::ptrdiff_t>(drop));
      }
      if (scroll_left > 0) crop_lines_left(raw, scroll_left);
    }
    std::vector<PageLine> lines = frame_box(st, std::move(raw), content_w, -1);
    if (scroll_container && n != nullptr) {
      const int box_x = scope_x_off() + flow.base + ml;
      const int box_y = scope_base_y() + static_cast<int>(out_->size());
      const int frame_top = (st.border_top.visible() ? 1 : 0) + std::max(0, st.padding_top);
      const int frame_left = (st.border_left.visible() ? 1 : 0) + std::max(0, st.padding_left);
      const int frame_bottom = (st.border_bottom.visible() ? 1 : 0) + std::max(0, st.padding_bottom);
      paint_scrollbars(st, lines, content_w, std::max(1, static_cast<int>(lines.size()) - frame_top - frame_bottom),
                       scroll_left, scroll_top, raw_w + pad_h, raw_h, frame_left, frame_top);
      add_box_info(n, box_x, box_y, total_w, static_cast<int>(lines.size()), scroll_left, scroll_top,
                   std::max(total_w, raw_w + pad_h), std::max(static_cast<int>(lines.size()), raw_h),
                   true, false, &st);
    }
    if (style_has_transform(st)) {
      TransformedBox tb = apply_box_transform(st, std::move(lines), total_w, state_.runtime_motion_paths);
      lines = std::move(tb.lines);
      int left = std::max(0, flow.base + ml) + tb.x_offset;
      if (left < 0) {
        crop_lines_left(lines, -left);
        left = 0;
      }
      flush();
      if (n != nullptr && total_w > 0 && !lines.empty()) {
        add_box_info(n, scope_x_off() + left, scope_base_y() + static_cast<int>(out_->size()), total_w,
                     static_cast<int>(lines.size()), 0, 0, total_w, static_cast<int>(lines.size()), false,
                     false, &st);
      }
      append_shifted_lines(std::move(lines), left, true, flow.bg);
      return;
    }
    if (lines.size() <= 1 && total_w + ml + mr <= flow.avail) {
      term::Style gap_style;
      gap_style.bg = flow.bg;
      if (ml > 0) push_atom(std::string(static_cast<size_t>(ml), ' '), gap_style, -1, -1, false, false);
      if (!lines.empty() && !lines[0].runs.empty()) {
        for (const PageRun& r : lines[0].runs) {
          push_atom(r.text, r.style, r.link, r.control, r.widget, r.field_text, r.caret, r.text_shadows, r.node);
        }
        const int used = line_cells_used(lines[0]);
        if (used < total_w) {
          push_atom(std::string(static_cast<size_t>(total_w - used), ' '), gap_style, -1, -1, false, false);
        }
      } else {
        push_atom(std::string(static_cast<size_t>(total_w), ' '), gap_style, -1, -1, false, false);
      }
      if (mr > 0) push_atom(std::string(static_cast<size_t>(mr), ' '), gap_style, -1, -1, false, false);
      return;
    }
    if (lines.empty()) {
      term::Style gap_style;
      gap_style.bg = flow.bg;
      if (ml + total_w + mr > 0) {
        push_atom(std::string(static_cast<size_t>(ml + total_w + mr), ' '), gap_style, -1, -1, false, false);
      }
      return;
    }
    flush();
    const int need_w = total_w + ml + mr;
    int abs_y = scope_base_y() + static_cast<int>(out_->size());
    int room_l = flow.base, room_r = flow.base + std::max(1, flow.avail);
    for (int guard = 0; guard < 1000; ++guard) {
      line_room(flow, abs_y, room_l, room_r);
      if (room_r - room_l >= need_w) break;
      if (scopes_.empty() || scopes_.back().bfc == nullptr) break;
      int next_y = abs_y;
      for (const FloatRect& f : scopes_.back().bfc->floats) {
        if (abs_y < f.top || abs_y >= f.bottom) continue;
        if (f.right <= scopes_.back().x_off + flow.base || f.left >= scopes_.back().x_off + flow.base + flow.avail)
          continue;
        if (f.bottom > next_y) next_y = f.bottom;
      }
      if (next_y <= abs_y) break;
      advance_to_abs_y(next_y);
      abs_y = next_y;
    }
    line_room(flow, abs_y, room_l, room_r);
    const int room_w = std::max(0, room_r - room_l);
    int align_off = 0;
    if (flow.align == TextAlign::Center) align_off = std::max(0, (room_w - need_w) / 2);
    else if (flow.align == TextAlign::Right) align_off = std::max(0, room_w - need_w);
    const int block_left = std::max(0, room_l + ml + align_off);
    if (n != nullptr && total_w > 0 && !lines.empty()) {
      add_box_info(n, scope_x_off() + block_left, scope_base_y() + static_cast<int>(out_->size()), total_w,
                   static_cast<int>(lines.size()), 0, 0, std::max(total_w, raw_w), static_cast<int>(lines.size()),
                   false, false, &st);
    }
    append_shifted_lines(std::move(lines), block_left, true, flow.bg);
  }

  // ----------------------------------------------------------- flex & grid
  struct FlexItem {
    const Node* node = nullptr;
    const Node* text_node = nullptr;
    std::string generated;
    ComputedStyle cs;
  };

  // Style for an anonymous flex/grid item generated from a text node: it
  // inherits typography but none of the parent's box geometry or borders.
  static ComputedStyle anonymous_item_style(const ComputedStyle& pst) {
    ComputedStyle s = pst;
    s.display = Display::Inline;
    s.indent = 0;
    s.margin_left = 0;
    s.margin_right = 0;
    s.padding_left = 0;
    s.padding_right = 0;
    s.text_indent = 0;
    s.margin_before = 0;
    s.margin_after = 0;
    s.padding_top = 0;
    s.padding_bottom = 0;
    s.margin_left_auto = false;
    s.margin_right_auto = false;
    s.margin_top_auto = false;
    s.margin_bottom_auto = false;
    s.width = -1;
    s.height = -1;
    s.min_width = 0;
    s.max_width = -1;
    s.min_height = 0;
    s.max_height = -1;
    s.box_sizing = BoxSizing::ContentBox;
    s.aspect_w = 0;
    s.aspect_h = 0;
    s.border_top = BorderSide{};
    s.border_right = BorderSide{};
    s.border_bottom = BorderSide{};
    s.border_left = BorderSide{};
    s.outline = BorderSide{};
    s.outline_offset = 0;
    s.border_radius = {};
    s.position = Position::Static;
    s.top = s.right = s.bottom = s.left = 0;
    s.has_top = s.has_right = s.has_bottom = s.has_left = false;
    s.float_mode = FloatMode::None;
    s.clear_mode = ClearMode::None;
    s.z_index = 0;
    s.z_index_auto = true;
    s.overflow_x = Overflow::Visible;
    s.overflow_y = Overflow::Visible;
    s.scroll_snap_axis = ScrollSnapAxis::None;
    s.scroll_snap_align_x = ScrollSnapAlignKind::None;
    s.scroll_snap_align_y = ScrollSnapAlignKind::None;
    s.scroll_snap_stop_always = false;
    s.overscroll_x = OverscrollBehavior::Auto;
    s.overscroll_y = OverscrollBehavior::Auto;
    s.scrollbar_width = ScrollbarWidth::Auto;
    s.scrollbar_color_auto = true;
    s.scrollbar_gutter = ScrollbarGutter::Auto;
    s.scrollbar_gutter_both = false;
    s.scroll_behavior = ScrollBehavior::Auto;
    s.scroll_pad_top = s.scroll_pad_right = s.scroll_pad_bottom = s.scroll_pad_left = 0;
    s.scroll_margin_top = s.scroll_margin_right = s.scroll_margin_bottom = s.scroll_margin_left = 0;
    s.text_ellipsis = false;
    s.flex_direction = FlexDirection::Row;
    s.flex_wrap = FlexWrap::NoWrap;
    s.justify_content = JustifyContent::FlexStart;
    s.align_items = AlignItems::Stretch;
    s.align_content = AlignContent::Stretch;
    s.align_self = SelfAlign::Auto;
    s.justify_self = SelfAlign::Auto;
    s.justify_items = SelfAlign::Stretch;
    s.flex_grow = 0.0;
    s.flex_shrink = 1.0;
    s.flex_basis_auto = true;
    s.flex_basis = 0;
    s.order = 0;
    s.row_gap = 0;
    s.column_gap = 0;
    s.grid_columns = GridTemplate{};
    s.grid_rows = GridTemplate{};
    s.grid_auto_columns = GridTrack{};
    s.grid_auto_rows = GridTrack{};
    s.grid_auto_flow = GridAutoFlow::Row;
    s.border_collapse = false;
    s.border_spacing_x = 1;
    s.border_spacing_y = 0;
    s.border_spacing_explicit = false;
    s.caption_bottom = false;
    s.table_fixed = false;
    s.empty_cells_hide = false;
    s.own_bg = false;
    s.bg = term::Color{-1};
    s.column_count = -1;
    s.column_width = -1;
    s.column_gap_explicit = false;
    s.column_span_all = false;
    s.transform_functions.clear();
    s.has_translate_prop = false;
    s.translate_prop = TransformFunction{};
    s.has_rotate_prop = false;
    s.rotate_prop = TransformFunction{};
    s.has_scale_prop = false;
    s.scale_prop = TransformFunction{};
    s.transform_origin = TransformOrigin{};
    return s;
  }

  void collect_flex_items(const Node* n, const ComputedStyle& pst, int depth, std::vector<FlexItem>& out,
                          int cb_cols, int cb_rows) const {
    if (n == nullptr || depth > kMaxDepth) return;
    for (const auto& ch : n->children) {
      if (!ch) continue;
      if (hidden_nodes_.count(ch.get()) != 0) continue;
      if (ch->type == NodeType::Text) {
        bool any = false;
        for (char c : ch->text) {
          if (!is_space(c)) { any = true; break; }
        }
        if (!any && !pst.pre_space) continue;
        FlexItem it;
        it.text_node = ch.get();
        it.cs = anonymous_item_style(pst);
        out.push_back(std::move(it));
      } else if (ch->type == NodeType::Element) {
        ComputedStyle cs = compute_style(*ch, pst, cb_cols, cb_rows);
        if (cs.display == Display::None) continue;
        // Out-of-flow children of flex/grid containers are not flex/grid items.
        if (cs.position == Position::Absolute || cs.position == Position::Fixed) continue;
        if (cs.display == Display::Contents) {
          collect_flex_items(ch.get(), cs, depth + 1, out, cb_cols, cb_rows);
          continue;
        }
        FlexItem it;
        it.node = ch.get();
        it.cs = cs;
        out.push_back(std::move(it));
      }
    }
  }

  std::vector<PageLine> layout_generated_content(const std::string& text, const ComputedStyle& cs, int content_w) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = TextAlign::Left;
    cf.line_height = cs.line_height;
    cf.nowrap = cs.nowrap;
    cf.pre_space = cs.pre_space;
    cf.text_wrap = cs.text_wrap;
    cf.break_anywhere = cs.break_anywhere;
    cf.word_spacing = cs.word_spacing;
    cf.rtl = cs.rtl;
    cf.align = (cs.rtl && cs.align == TextAlign::Left) ? TextAlign::Right : cs.align;
    cf.align_last = cs.align_last;
    cf.text_justify = cs.text_justify;
    cf.rtl = cs.rtl;
    cf.bg = cs.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    add_text(text, cs);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  const image::Image* find_mask_image(const ComputedStyle& st) const {
    if (!st.has_mask || st.mask_url.empty() || images_ == nullptr) return nullptr;
    std::string resolved;
    if (const auto u = net::parse_url(trim_view(st.mask_url), base_ok_ ? &base_obj_ : nullptr)) {
      resolved = u->serialize();
    }
    if (resolved.empty()) return nullptr;
    const auto it = images_->find(resolved);
    if (it == images_->end() || it->second.image == nullptr || it->second.image->empty()) return nullptr;
    return it->second.image.get();
  }

  const image::Image* find_bg_image(const ComputedStyle& st) const {
    if (!st.has_bg_image || st.bg_image_url.empty() || images_ == nullptr) return nullptr;
    std::string resolved;
    if (const auto u = net::parse_url(trim_view(st.bg_image_url), base_ok_ ? &base_obj_ : nullptr)) {
      resolved = u->serialize();
    }
    if (resolved.empty()) return nullptr;
    const auto it = images_->find(resolved);
    if (it == images_->end() || it->second.image == nullptr || it->second.image->empty()) return nullptr;
    return it->second.image.get();
  }

  const image::Image* find_image_url(std::string_view raw_url) const {
    if (raw_url.empty() || images_ == nullptr) return nullptr;
    std::string resolved;
    if (const auto u = net::parse_url(trim_view(raw_url), base_ok_ ? &base_obj_ : nullptr)) {
      resolved = u->serialize();
    }
    if (resolved.empty()) return nullptr;
    const auto it = images_->find(resolved);
    if (it == images_->end() || it->second.image == nullptr || it->second.image->empty()) return nullptr;
    return it->second.image.get();
  }

  const image::Image* find_list_image(const ComputedStyle& st) const {
    if (!st.has_list_image) return nullptr;
    return find_image_url(st.list_image_url);
  }

  std::vector<PageRun> image_art_runs(const image::Image* img, const ComputedStyle& st, int max_cols) const {
    std::vector<PageRun> runs;
    if (img == nullptr) return runs;
    image::ArtSpec spec;
    spec.max_cols = std::max(1, max_cols);
    spec.max_rows = 1;
    spec.cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
    spec.cell_h = std::max(1, cell_px_.h > 0 ? cell_px_.h : 18);
    const image::Art art = image::render_ascii(*img, spec);
    if (art.empty()) return runs;
    const term::Style base = run_style(st);
    for (int x = 0; x < art.cols;) {
      const image::ArtCell& c0 = art.at(x, 0);
      int xe = x + 1;
      while (xe < art.cols) {
        const image::ArtCell& c1 = art.at(xe, 0);
        if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
        ++xe;
      }
      PageRun run;
      run.style = base;
      if (c0.fg.v >= 0) run.style.fg = paint_color(st, c0.fg, st.paint_bg);
      if (c0.bg.v >= 0) run.style.bg = paint_color(st, c0.bg, st.paint_bg);
      run.text.reserve(static_cast<size_t>(xe - x) * 3);
      for (int k = x; k < xe; ++k) term::append_utf8(run.text, c0.ch);
      runs.push_back(std::move(run));
      x = xe;
    }
    return runs;
  }

  // Renders a list-style-image as a compact one-row marker followed by a
  // single separating space. Empty when the image is missing/unusable.
  std::vector<PageRun> list_marker_image_runs(const ComputedStyle& st, int max_cols) const {
    std::vector<PageRun> runs = image_art_runs(find_list_image(st), st, max_cols);
    if (runs.empty()) return runs;
    PageRun gap;
    gap.text = " ";
    gap.style = run_style(st);
    runs.push_back(std::move(gap));
    return runs;
  }

  // Renders an image symbol from a counter style, with optional counter
  // prefix/suffix text around the image art.
  std::vector<PageRun> list_marker_symbol_runs(const std::string& url, const ComputedStyle& st, int max_cols,
                                               int repeat, std::string_view prefix,
                                               std::string_view suffix) const {
    const image::Image* img = find_image_url(url);
    if (img == nullptr) return {};
    const int reps = std::clamp(repeat, 1, 256);
    const int per_cols = std::max(1, max_cols / reps);
    std::vector<PageRun> art = image_art_runs(img, st, per_cols);
    if (art.empty()) return {};
    std::vector<PageRun> runs;
    const term::Style base = run_style(st);
    if (!prefix.empty()) {
      PageRun pr;
      pr.text = std::string(prefix);
      pr.style = base;
      runs.push_back(std::move(pr));
    }
    for (int k = 0; k < reps; ++k) {
      for (const PageRun& r : art) runs.push_back(r);
    }
    if (!suffix.empty()) {
      PageRun sr;
      sr.text = std::string(suffix);
      sr.style = base;
      runs.push_back(std::move(sr));
    }
    return runs;
  }

  // Renders a CSS background image as coloured character art placed inside a
  // box of area_w x area_h cells according to background-size/position. When
  // grow_from_art is set (form widgets), a zero dimension follows the art.
  std::vector<PageLine> background_art_lines(const ComputedStyle& st, const image::Image& img, int area_w,
                                             int area_h, bool grow_from_art, int link, int control,
                                             bool widget) const {
    using namespace detail;
    if (img.width <= 0 || img.height <= 0) return {};
    (void)grow_from_art;
    const int cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
    const int cell_h = std::max(1, cell_px_.h > 0 ? cell_px_.h : 18);
    const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
    const int vw_px = width_ * 8;
    const int vh_px = viewport_rows_ * 16;

    // Choose the geometry for the first URL layer when background-position /
    // background-size have comma-separated per-layer values. A single value
    // applies to every layer (as in the sprite sheet rules on wikipedia.org).
    size_t url_layer = 0;
    for (size_t i = 0; i < st.bg_layers.size(); ++i) {
      if (st.bg_layers[i].kind == ImageLayer::Kind::Url) { url_layer = i; break; }
    }
    auto layer_value = [&](const std::string& raw) -> std::string_view {
      const auto parts = split_top_level(raw, ',');
      if (parts.empty()) return {};
      if (parts.size() == 1) return trim_sv(parts[0]);
      return trim_sv(parts[std::min(url_layer, parts.size() - 1)]);
    };
    const std::string_view pos_text = st.bg_position.empty() ? std::string_view("0% 0%") : layer_value(st.bg_position);
    const std::string_view size_text = st.bg_size.empty() ? std::string_view("auto") : layer_value(st.bg_size);

    const double initial_bw = static_cast<double>(std::max(1, area_w)) * static_cast<double>(cell_w);
    const double initial_bh = static_cast<double>(std::max(1, area_h)) * static_cast<double>(cell_h);
    auto eval_dim = [&](std::string_view tok, double box_px) -> double {
      const std::string t = lower_str(trim_sv(tok));
      if (t == "auto") return -1.0;
      if (t == "cover") return -2.0;
      if (t == "contain") return -3.0;
      const auto px = eval_length_px(tok, em_px, box_px, vw_px, vh_px);
      return px ? *px : -1.0;
    };
    double dw = -1.0, dh = -1.0;
    const auto sz = split_top_level_ws(size_text);
    if (!sz.empty()) {
      const double v0 = eval_dim(sz[0], initial_bw);
      if (v0 == -2.0 || v0 == -3.0) {
        const double sx = initial_bw / static_cast<double>(img.width);
        const double sy = initial_bh / static_cast<double>(img.height);
        const double scale = v0 == -2.0 ? std::max(sx, sy) : std::min(sx, sy);
        dw = static_cast<double>(img.width) * scale;
        dh = static_cast<double>(img.height) * scale;
      } else {
        dw = v0;
        if (sz.size() > 1) dh = eval_dim(sz[1], initial_bh);
      }
    }
    if (dw <= 0.0 && dh <= 0.0) {
      dw = static_cast<double>(img.width);
      dh = static_cast<double>(img.height);
    } else if (dw <= 0.0) {
      dw = dh * static_cast<double>(img.width) / static_cast<double>(img.height);
    } else if (dh <= 0.0) {
      dh = dw * static_cast<double>(img.height) / static_cast<double>(img.width);
    }
    if (!(dw > 0.0) || !(dh > 0.0)) return {};

    // When the caller only wants the art's natural size, size the box to the
    // image (for icon-only buttons). Block backgrounds always supply a box.
    if (area_w <= 0) area_w = std::max(1, static_cast<int>(std::ceil(dw / static_cast<double>(cell_w))));
    if (area_h <= 0) area_h = std::max(1, static_cast<int>(std::ceil(dh / static_cast<double>(cell_h))));
    const double box_w = static_cast<double>(area_w) * static_cast<double>(cell_w);
    const double box_h = static_cast<double>(area_h) * static_cast<double>(cell_h);

    auto is_pos_keyword = [](std::string_view tok) {
      const std::string t = lower_str(tok);
      return t == "left" || t == "right" || t == "top" || t == "bottom" || t == "center";
    };
    auto eval_len_px = [&](std::string_view tok, double base_px) -> double {
      const auto px = eval_length_px(tok, em_px, base_px, vw_px, vh_px);
      return px ? *px : 0.0;
    };
    auto eval_percent = [](std::string_view tok, double& out) -> bool {
      const std::string t = lower_str(trim_sv(tok));
      if (t.size() < 2 || t.back() != '%') return false;
      double num = 0.0;
      if (!parse_css_number(std::string_view(t).substr(0, t.size() - 1), num)) return false;
      out = num / 100.0;
      return true;
    };
    double off_x = 0.0, off_y = 0.0;
    const auto ptoks = split_top_level_ws(pos_text);
    auto set_axis = [&](bool vertical, std::string_view tok, bool& done) {
      const std::string t = lower_str(trim_sv(tok));
      double box = vertical ? box_h : box_w;
      double drawn = vertical ? dh : dw;
      if (t == "left" || t == "top") {
        if (vertical) off_y = 0.0; else off_x = 0.0;
        done = true;
      } else if (t == "right" || t == "bottom") {
        if (vertical) off_y = box - drawn; else off_x = box - drawn;
        done = true;
      } else if (t == "center") {
        if (vertical) off_y = (box - drawn) * 0.5; else off_x = (box - drawn) * 0.5;
        done = true;
      } else {
        double pct = 0.0;
        double v = 0.0;
        if (eval_percent(tok, pct)) v = (box - drawn) * pct;
        else v = eval_len_px(tok, box);
        if (vertical) off_y = v; else off_x = v;
        done = true;
      }
    };
    if (ptoks.size() == 1) {
      const std::string t = lower_str(trim_sv(ptoks[0]));
      if (t == "top" || t == "bottom") {
        bool done = false;
        set_axis(true, ptoks[0], done);
        off_x = (box_w - dw) * 0.5;
      } else {
        bool done = false;
        set_axis(false, ptoks[0], done);
        off_y = (box_h - dh) * 0.5;
      }
    } else if (ptoks.size() == 2) {
      const std::string t0 = lower_str(trim_sv(ptoks[0]));
      bool vertical_first = (t0 == "top" || t0 == "bottom");
      bool done = false;
      if (vertical_first) {
        set_axis(true, ptoks[0], done);
        done = false;
        set_axis(false, ptoks[1], done);
      } else {
        set_axis(false, ptoks[0], done);
        done = false;
        set_axis(true, ptoks[1], done);
      }
    } else if (!ptoks.empty()) {
      bool have_x = false, have_y = false;
      for (size_t i = 0; i < ptoks.size(); ++i) {
        const std::string t = lower_str(trim_sv(ptoks[i]));
        if (t == "left" || t == "right") {
          const double base = t == "right" ? box_w - dw : 0.0;
          double extra = 0.0;
          if (i + 1 < ptoks.size() && !is_pos_keyword(ptoks[i + 1])) extra = eval_len_px(ptoks[++i], box_w);
          off_x = base + (t == "left" ? extra : -extra);
          have_x = true;
        } else if (t == "top" || t == "bottom") {
          const double base = t == "bottom" ? box_h - dh : 0.0;
          double extra = 0.0;
          if (i + 1 < ptoks.size() && !is_pos_keyword(ptoks[i + 1])) extra = eval_len_px(ptoks[++i], box_h);
          off_y = base + (t == "top" ? extra : -extra);
          have_y = true;
        } else if (t == "center") {
          if (!have_x) { off_x = (box_w - dw) * 0.5; have_x = true; }
          else if (!have_y) { off_y = (box_h - dh) * 0.5; have_y = true; }
        } else {
          bool vertical = have_x && !have_y;
          bool done = false;
          set_axis(vertical, ptoks[i], done);
          if (vertical) have_y = true; else have_x = true;
        }
      }
    }

    // CSS paints only the part of the background image that intersects the
    // painting box; sprite sheets rely on a negative background-position to
    // select one icon or the wordmark from a tall sheet.
    const double ix0 = std::max(0.0, off_x);
    const double iy0 = std::max(0.0, off_y);
    const double ix1 = std::min(box_w, off_x + dw);
    const double iy1 = std::min(box_h, off_y + dh);
    if (ix1 <= ix0 || iy1 <= iy0) return {};

    const double sx0 = std::clamp((ix0 - off_x) / dw * static_cast<double>(img.width), 0.0,
                                  static_cast<double>(img.width));
    const double sy0 = std::clamp((iy0 - off_y) / dh * static_cast<double>(img.height), 0.0,
                                  static_cast<double>(img.height));
    const double sx1 = std::clamp((ix1 - off_x) / dw * static_cast<double>(img.width), 0.0,
                                  static_cast<double>(img.width));
    const double sy1 = std::clamp((iy1 - off_y) / dh * static_cast<double>(img.height), 0.0,
                                  static_cast<double>(img.height));
    const int src_x0 = std::clamp(static_cast<int>(std::floor(sx0 + 1e-6)), 0, img.width - 1);
    const int src_y0 = std::clamp(static_cast<int>(std::floor(sy0 + 1e-6)), 0, img.height - 1);
    const int src_x1 = std::clamp(static_cast<int>(std::ceil(sx1 - 1e-6)), src_x0 + 1, img.width);
    const int src_y1 = std::clamp(static_cast<int>(std::ceil(sy1 - 1e-6)), src_y0 + 1, img.height);
    image::Image crop;
    crop.width = src_x1 - src_x0;
    crop.height = src_y1 - src_y0;
    crop.rgba.resize(static_cast<size_t>(crop.width) * static_cast<size_t>(crop.height) * 4);
    for (int y = 0; y < crop.height; ++y) {
      const size_t src_row = static_cast<size_t>(src_y0 + y) * static_cast<size_t>(img.width) * 4;
      const size_t dst_row = static_cast<size_t>(y) * static_cast<size_t>(crop.width) * 4;
      std::copy_n(img.rgba.begin() + static_cast<std::ptrdiff_t>(src_row + static_cast<size_t>(src_x0) * 4),
                  static_cast<size_t>(crop.width) * 4, crop.rgba.begin() + static_cast<std::ptrdiff_t>(dst_row));
    }
    const int dst_x = std::clamp(static_cast<int>(std::llround(ix0 / static_cast<double>(cell_w))), 0, std::max(0, area_w - 1));
    const int dst_y = std::clamp(static_cast<int>(std::llround(iy0 / static_cast<double>(cell_h))), 0, std::max(0, area_h - 1));
    const int sub_w = std::max(1, area_w - dst_x);
    const int sub_h = std::max(1, area_h - dst_y);
    image::ArtSpec spec;
    spec.max_cols = sub_w;
    spec.max_rows = sub_h;
    spec.cell_w = cell_w;
    spec.cell_h = cell_h;
    spec.disp_w = std::max(1, static_cast<int>(std::lround(ix1 - ix0)));
    spec.disp_h = std::max(1, static_cast<int>(std::lround(iy1 - iy0)));
    const image::Art art = image::render_ascii(crop, spec);
    if (art.empty()) return {};

    term::Style base;
    base.bg = st.own_bg ? st.paint_bg : term::Color{-1};
    std::vector<PageLine> lines(static_cast<size_t>(area_h));
    for (int ry = 0; ry < area_h; ++ry) {
      PageLine line;
      PageRun pad;
      pad.text.assign(static_cast<size_t>(area_w), ' ');
      pad.style = base;
      pad.link = link;
      pad.control = control;
      pad.widget = widget;
      line.runs.push_back(std::move(pad));
      const int ay = ry - dst_y;
      if (ay >= 0 && ay < art.rows) {
        PageLine artline;
        for (int x = 0; x < art.cols;) {
          const image::ArtCell& c0 = art.at(x, ay);
          int xe = x + 1;
          while (xe < art.cols) {
            const image::ArtCell& c1 = art.at(xe, ay);
            if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
            ++xe;
          }
          PageRun run;
          run.style = base;
          if (c0.fg.v >= 0) run.style.fg = paint_color(st, c0.fg, st.paint_bg);
          if (c0.bg.v >= 0) run.style.bg = paint_color(st, c0.bg, st.paint_bg);
          run.link = link;
          run.control = control;
          run.widget = widget;
          run.text.reserve(static_cast<size_t>(xe - x) * 3);
          for (int k = x; k < xe; ++k) term::append_utf8(run.text, c0.ch);
          artline.runs.push_back(std::move(run));
          x = xe;
        }
        overlay_line_content(line, artline, dst_x);
      }
      lines[static_cast<size_t>(ry)] = std::move(line);
    }
    return lines;
  }

  // Paints all gradient layers of background-image as per-cell background
  // colours sampled at the cell centre (8x16 px cells). First layer is on top.
  std::vector<PageLine> gradient_background_lines(const ComputedStyle& st, int area_w, int area_h, int pad_l,
                                                   int pad_t, int content_w, int content_rows) const {
    std::vector<PageLine> lines;
    if (area_w <= 0 || area_h <= 0) return lines;
    struct PreparedLayer {
      PreparedGradient pg;
      LayerPlacement pl;
      BlendMode blend = BlendMode::Normal;
      LayerBox clip = LayerBox::BorderBox;
    };
    std::vector<PreparedLayer> prepared;
    const int vw_px = width_ * 8;
    const int vh_px = viewport_rows_ * 16;
    auto box_rect_px = [&](LayerBox box, bool content_ok, double& bx, double& by, double& bw, double& bh) {
      if (box == LayerBox::ContentBox || box == LayerBox::Text || (content_ok && box == LayerBox::ContentBox)) {
        bx = static_cast<double>(pad_l) * 8.0;
        by = static_cast<double>(pad_t) * 16.0;
        bw = static_cast<double>(std::max(1, content_w)) * 8.0;
        bh = static_cast<double>(std::max(1, content_rows)) * 16.0;
      } else {
        bx = 0.0;
        by = 0.0;
        bw = static_cast<double>(area_w) * 8.0;
        bh = static_cast<double>(area_h) * 16.0;
      }
    };
    for (const ImageLayer& layer : st.bg_layers) {
      if (layer.kind != ImageLayer::Kind::Gradient) continue;
      double ox = 0, oy = 0, ow = 0, oh = 0;
      box_rect_px(layer.origin, false, ox, oy, ow, oh);
      LayerPlacement pl = compute_layer_placement(layer, ow, oh, st, vw_px, vh_px);
      if (!pl.valid) continue;
      PreparedLayer plr;
      plr.pg = prepare_gradient(layer.gradient, st, pl.w, pl.h);
      plr.pl = pl;
      plr.pl.x += ox;
      plr.pl.y += oy;
      plr.blend = layer.blend_mode;
      plr.clip = layer.clip;
      prepared.push_back(std::move(plr));
    }
    if (prepared.empty()) return lines;
    const bool own_bg = st.own_bg && st.bg.v >= 0;
    const GradRgba own = own_bg ? grad_rgba_from_color(st.bg, 1.0) : GradRgba{0.0, 0.0, 0.0, 0.0};
    const bool has_backdrop = st.paint_backdrop.v >= 0 && st.paint_backdrop.v < 256;
    const GradRgba backdrop =
        has_backdrop ? grad_rgba_from_color(st.paint_backdrop, 1.0) : GradRgba{0.0, 0.0, 0.0, 0.0};
    lines.resize(static_cast<size_t>(area_h));
    for (int row = 0; row < area_h; ++row) {
      PageLine line;
      for (int col = 0; col < area_w; ++col) {
        const double px = (static_cast<double>(col) + 0.5) * 8.0;
        const double py = (static_cast<double>(row) + 0.5) * 16.0;
        GradRgba c = own;
        for (auto it = prepared.rbegin(); it != prepared.rend(); ++it) {
          const double bx = static_cast<double>(col) * 8.0;
          const double by = static_cast<double>(row) * 16.0;
          double cx = 0, cy = 0, cw = 0, ch = 0;
          if (it->clip == LayerBox::ContentBox || it->clip == LayerBox::Text) {
            cx = static_cast<double>(pad_l) * 8.0;
            cy = static_cast<double>(pad_t) * 16.0;
            cw = static_cast<double>(std::max(1, content_w)) * 8.0;
            ch = static_cast<double>(std::max(1, content_rows)) * 16.0;
            if (bx + 4.0 < cx || bx + 4.0 >= cx + cw || by + 8.0 < cy || by + 8.0 >= cy + ch) continue;
          }
          double lx = 0, ly = 0;
          if (!layer_sample_coords(it->pl, px, py, lx, ly)) continue;
          GradRgba src = sample_prepared_gradient(it->pg, lx, ly);
          if (src.a <= 1e-5) continue;
          if (it->blend != BlendMode::Normal) src = grad_blend_rgb(src, c, it->blend);
          c = grad_over(src, c);
        }
        if (c.a < 0.9999 && has_backdrop) c = grad_over(c, backdrop);
        term::Style cell;
        if (c.a > 1e-4) {
          const int rr = static_cast<int>(std::lround(std::clamp(c.r, 0.0, 255.0)));
          const int gg = static_cast<int>(std::lround(std::clamp(c.g, 0.0, 255.0)));
          const int bb = static_cast<int>(std::lround(std::clamp(c.b, 0.0, 255.0)));
          cell.bg = paint_color(st, term::Color{rgb_to_xterm(rr, gg, bb)}, st.paint_backdrop);
        } else if (own_bg) {
          cell.bg = st.paint_bg;
        }
        PageRun run;
        run.text = " ";
        run.style = cell;
        add_run_pl(line, run);
      }
      lines[static_cast<size_t>(row)] = std::move(line);
    }
    return lines;
  }

  // Braille-art grid for a gradient mask: samples gradient alpha at 2x4 dot
  // centres per cell and thresholds it at 0.5 (approximation of CSS masking).
  void gradient_mask_grid(const ComputedStyle& st, int max_cols, int& cols, int& rows,
                          std::vector<std::string>& out_rows) const {
    cols = st.width >= 0 ? std::max(1, st.width) : std::max(1, max_cols);
    rows = st.height >= 0 ? std::max(1, st.height) : 1;
    cols = std::clamp(cols, 1, std::max(1, max_cols));
    rows = std::max(1, rows);
    out_rows.clear();
    const double w_px = static_cast<double>(cols) * 8.0;
    const double h_px = static_cast<double>(rows) * 16.0;
    struct MaskLayer {
      PreparedGradient pg;
      LayerPlacement pl;
      MaskMode mode = MaskMode::MatchSource;
      MaskComposite composite = MaskComposite::Add;
    };
    std::vector<MaskLayer> prepared;
    const int vw_px = width_ * 8;
    const int vh_px = viewport_rows_ * 16;
    for (const ImageLayer& layer : st.mask_layers) {
      if (layer.kind != ImageLayer::Kind::Gradient) continue;
      LayerPlacement pl = compute_layer_placement(layer, w_px, h_px, st, vw_px, vh_px);
      if (!pl.valid) continue;
      MaskLayer ml;
      ml.pg = prepare_gradient(layer.gradient, st, pl.w, pl.h);
      ml.pl = pl;
      ml.mode = layer.mask_mode;
      ml.composite = layer.mask_composite;
      prepared.push_back(std::move(ml));
    }
    if (prepared.empty()) {
      cols = 0;
      rows = 0;
      return;
    }
    out_rows.reserve(static_cast<size_t>(rows));
    static const int kDx[8] = {0, 0, 0, 1, 1, 1, 0, 1};
    static const int kDy[8] = {0, 1, 2, 0, 1, 2, 3, 3};
    for (int ry = 0; ry < rows; ++ry) {
      std::string line;
      for (int rx = 0; rx < cols; ++rx) {
        int bits = 0;
        for (int d = 0; d < 8; ++d) {
          const int px_i = rx * 2 + kDx[d];
          const int py_i = ry * 4 + kDy[d];
          const double u = (static_cast<double>(px_i) + 0.5) / (static_cast<double>(cols) * 2.0);
          const double v = (static_cast<double>(py_i) + 0.5) / (static_cast<double>(rows) * 4.0);
          const double px = u * w_px;
          const double py = v * h_px;
          double acc = 0.0;
          bool first_layer = true;
          for (auto it = prepared.rbegin(); it != prepared.rend(); ++it) {
            double lx = 0, ly = 0;
            double a = 0.0;
            if (layer_sample_coords(it->pl, px, py, lx, ly)) {
              const GradRgba c = sample_prepared_gradient(it->pg, lx, ly);
              if (it->mode == MaskMode::Luminance) {
                a = (0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b) / 255.0 * c.a;
              } else {
                a = c.a;
              }
            }
            if (first_layer) {
              acc = a;
              first_layer = false;
            } else {
              switch (it->composite) {
                case MaskComposite::Add: acc = a + acc * (1.0 - a); break;
                case MaskComposite::Subtract: acc = acc * (1.0 - a); break;
                case MaskComposite::Intersect: acc = acc * a; break;
                case MaskComposite::Exclude: acc = a + acc - 2.0 * a * acc; break;
              }
            }
          }
          if (acc > 0.5) bits |= 1 << d;
        }
        if (bits == 0) line.push_back(' ');
        else term::append_utf8(line, static_cast<char32_t>(0x2800 + bits));
      }
      while (!line.empty() && line.back() == ' ') line.pop_back();
      out_rows.push_back(std::move(line));
    }
  }

  std::vector<PageLine> gradient_mask_lines(const ComputedStyle& st, int avail, int base, TextAlign align) const {
    std::vector<PageLine> lines;
    int cols = 0, rows = 0;
    std::vector<std::string> grid;
    gradient_mask_grid(st, std::max(1, avail), cols, rows, grid);
    if (cols <= 0) return lines;
    const term::Style rs = mask_run_style(st);
    for (size_t y = 0; y < grid.size() && y < static_cast<size_t>(rows); ++y) {
      PageLine line;
      int offset = 0;
      if (align == TextAlign::Center) offset = std::max(0, (avail - cols) / 2);
      else if (align == TextAlign::Right) offset = std::max(0, avail - cols);
      const int pad_cols = base + offset;
      if (pad_cols > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(pad_cols), ' ');
        pad.style.bg = st.paint_bg;
        line.runs.push_back(std::move(pad));
      }
      if (!grid[y].empty()) {
        PageRun run;
        run.style = rs;
        run.text = grid[y];
        line.runs.push_back(std::move(run));
      }
      lines.push_back(std::move(line));
    }
    return lines;
  }

  void render_gradient_mask_art(const ComputedStyle& st, bool block) {
    if (block) {
      flush();
      const std::vector<PageLine> lines = gradient_mask_lines(st, cur_flow_.avail, cur_flow_.base, cur_flow_.align);
      for (const PageLine& line : lines) out_->push_back(line);
      space_after(st.margin_after);
    } else {
      int cols = 0, rows = 0;
      std::vector<std::string> grid;
      gradient_mask_grid(st, std::max(1, cur_flow_.avail), cols, rows, grid);
      const term::Style rs = mask_run_style(st);
      if (rows == 1 && !grid.empty()) push_atom(grid[0], rs, -1, -1, false, false);
      else {
        const std::vector<PageLine> lines = gradient_mask_lines(st, cur_flow_.avail, cur_flow_.base, cur_flow_.align);
        for (const PageLine& line : lines) out_->push_back(line);
      }
    }
  }

  std::vector<PageLine> layout_gradient_mask_content(const ComputedStyle& cs, int content_w) const {
    return gradient_mask_lines(cs, std::max(1, content_w), 0, TextAlign::Left);
  }

  // Braille-art grid for a CSS mask image: one foreground-coloured dot per
  // pixel sample (2x4 dots per cell), transparent background. Fills the
  // element's CSS box in cells (or the image's natural size when auto).
  void mask_grid(const image::Image& img, const ComputedStyle& st, int max_cols, int& cols, int& rows,
                 std::vector<std::string>& out_rows) const {
    if (img.width <= 0 || img.height <= 0 || img.rgba.size() != static_cast<size_t>(img.width) *
                                                           static_cast<size_t>(img.height) * 4) {
      cols = rows = 0;
      return;
    }
    const double cw = cell_px_.w > 0 ? cell_px_.w : 8;
    const double ch = cell_px_.h > 0 ? cell_px_.h : 18;
    if (st.width >= 0) cols = std::max(1, st.width);
    if (st.height >= 0) rows = std::max(1, st.height);
    if (cols <= 0 && rows <= 0) {
      cols = std::max(1, static_cast<int>(std::ceil(img.width / cw)));
      rows = std::max(1, static_cast<int>(std::ceil(img.height / ch)));
    } else if (cols > 0 && rows <= 0) {
      rows = std::max(1, static_cast<int>(std::lround(cols * cw * img.height / (img.width * ch))));
    } else if (rows > 0 && cols <= 0) {
      cols = std::max(1, static_cast<int>(std::lround(rows * ch * img.width / (img.height * cw))));
    }
    cols = std::clamp(cols, 1, std::max(1, max_cols));
    rows = std::max(1, rows);
    out_rows.clear();
    out_rows.reserve(static_cast<size_t>(rows));
    static const int kDx[8] = {0, 1, 2, 3, 0, 1, 2, 3};
    static const int kDy[8] = {0, 0, 0, 0, 1, 1, 1, 1};
    const int dots_w = cols * 2;
    const int dots_h = rows * 4;
    for (int ry = 0; ry < rows; ++ry) {
      std::string line;
      for (int rx = 0; rx < cols; ++rx) {
        int bits = 0;
        for (int d = 0; d < 8; ++d) {
          const int px = rx * 2 + kDx[d];
          const int py = ry * 4 + kDy[d];
          const int x0 = px * img.width / dots_w;
          const int x1 = std::max(x0 + 1, (px + 1) * img.width / dots_w);
          const int y0 = py * img.height / dots_h;
          const int y1 = std::max(y0 + 1, (py + 1) * img.height / dots_h);
          long sum = 0;
          long n = 0;
          for (int yy = y0; yy < y1 && yy < img.height; ++yy) {
            for (int xx = x0; xx < x1 && xx < img.width; ++xx) {
              sum += img.rgba[(static_cast<size_t>(yy) * static_cast<size_t>(img.width) + static_cast<size_t>(xx)) * 4 + 3];
              ++n;
            }
          }
          if (n > 0 && sum > n * 60) bits |= 1 << d;
        }
        if (bits == 0) line.push_back(' ');
        else term::append_utf8(line, static_cast<char32_t>(0x2800 + bits));
      }
      while (!line.empty() && line.back() == ' ') line.pop_back();
      out_rows.push_back(std::move(line));
    }
  }

  term::Style mask_run_style(const ComputedStyle& st) const {
    term::Style rs = run_style(st);
    rs.bg = term::Color{-1};
    return rs;
  }

  std::vector<PageLine> mask_lines(const image::Image& img, const ComputedStyle& st, int avail, int base,
                                   TextAlign align) const {
    std::vector<PageLine> lines;
    int cols = 0, rows = 0;
    std::vector<std::string> grid;
    mask_grid(img, st, std::max(1, avail), cols, rows, grid);
    if (cols <= 0) return lines;
    const term::Style rs = mask_run_style(st);
    for (size_t y = 0; y < grid.size() && y < static_cast<size_t>(rows); ++y) {
      PageLine line;
      int offset = 0;
      if (align == TextAlign::Center) offset = std::max(0, (avail - cols) / 2);
      else if (align == TextAlign::Right) offset = std::max(0, avail - cols);
      const int pad_cols = base + offset;
      if (pad_cols > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(pad_cols), ' ');
        pad.style.bg = st.paint_bg;
        line.runs.push_back(std::move(pad));
      }
      if (!grid[y].empty()) {
        PageRun run;
        run.style = rs;
        run.text = grid[y];
        line.runs.push_back(std::move(run));
      }
      lines.push_back(std::move(line));
    }
    return lines;
  }

  void render_mask_art(const image::Image& img, const ComputedStyle& st, bool block) {
    if (block) {
      flush();
      const std::vector<PageLine> lines = mask_lines(img, st, cur_flow_.avail, cur_flow_.base, cur_flow_.align);
      for (const PageLine& line : lines) out_->push_back(line);
      space_after(st.margin_after);
    } else {
      int cols = 0, rows = 0;
      std::vector<std::string> grid;
      mask_grid(img, st, std::max(1, cur_flow_.avail), cols, rows, grid);
      const term::Style rs = mask_run_style(st);
      if (rows == 1 && !grid.empty()) push_atom(grid[0], rs, -1, -1, false, false);
      else {
        const std::vector<PageLine> lines = mask_lines(img, st, cur_flow_.avail, cur_flow_.base, cur_flow_.align);
        for (const PageLine& line : lines) out_->push_back(line);
      }
    }
  }

  std::vector<PageLine> layout_mask_content(const ComputedStyle& cs, int content_w, const image::Image& img) {
    return mask_lines(img, cs, std::max(1, content_w), 0, TextAlign::Left);
  }

  std::vector<PageLine> layout_widget_content(const Node* el, const ComputedStyle& cs, int content_w) {
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, content_w);
    cf.align = (cs.rtl && cs.align == TextAlign::Left) ? TextAlign::Right : cs.align;
    cf.align_last = cs.align_last;
    cf.text_justify = cs.text_justify;
    cf.rtl = cs.rtl;
    cf.line_height = cs.line_height;
    cf.nowrap = cs.nowrap;
    cf.pre_space = cs.pre_space;
    cf.text_wrap = cs.text_wrap;
    cf.break_anywhere = cs.break_anywhere;
    cf.word_spacing = cs.word_spacing;
    cf.rtl = cs.rtl;
    cf.bg = cs.paint_bg;
    cur_flow_ = cf;
    pend_.clear();
    const std::string& tag = el->name;
    if (tag == "button") render_button(el, cs);
    else if (tag == "input") render_input(el, cs);
    else if (tag == "select") render_select(el, cs);
    else if (tag == "textarea") render_textarea(el, cs, cf);
    else if (tag == "img") render_image(el, cs);
    else if (tag == "video") render_video(el, cs);
    flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  std::vector<PageLine> layout_item_content(const FlexItem& it, int content_w, int depth) {
    if (it.text_node != nullptr) return layout_text_content(it.text_node, it.cs, content_w);
    if (!it.generated.empty()) return layout_generated_content(it.generated, it.cs, content_w);
    const Node* node = it.node;
    const bool html = node != nullptr && node->ns == Namespace::Html;
    if (it.cs.has_mask) {
      for (const ImageLayer& layer : it.cs.mask_layers) {
        if (layer.kind == ImageLayer::Kind::Gradient) return layout_gradient_mask_content(it.cs, content_w);
        if (layer.kind == ImageLayer::Kind::Url) {
          if (const image::Image* img = find_image_url(layer.url)) {
            return layout_mask_content(it.cs, content_w, *img);
          }
        }
      }
      if (it.cs.mask_layers.empty() && it.cs.has_mask_gradient) {
        return layout_gradient_mask_content(it.cs, content_w);
      }
      if (const image::Image* img = find_mask_image(it.cs)) {
        return layout_mask_content(it.cs, content_w, *img);
      }
    }
    if (html) {
      const std::string& tag = node->name;
      if (tag == "button" || tag == "input" || tag == "select" || tag == "textarea" || tag == "img" ||
          tag == "video") {
        return layout_widget_content(node, it.cs, content_w);
      }
      if (tag == "details") setup_details(node);
    }
    auto layout_inner = [&]() -> std::vector<PageLine> {
      if (it.cs.display == Display::Flex || it.cs.display == Display::InlineFlex)
        return layout_flex_content(node, it.cs, content_w, depth + 1);
      if (it.cs.display == Display::Grid || it.cs.display == Display::InlineGrid)
        return layout_grid_content(node, it.cs, content_w, depth + 1);
      return layout_block_content(node, it.cs, content_w, depth + 1);
    };
    if (html && node->name == "form") {
      const int saved_form = cur_form_;
      cur_form_ = add_form(*node);
      std::vector<PageLine> lines = layout_inner();
      cur_form_ = saved_form;
      return lines;
    }
    if (html && node->name == "a") {
      const int link = add_link(*node);
      if (link >= 0) {
        const int saved_link = cur_link_;
        cur_link_ = link;
        std::vector<PageLine> lines = layout_inner();
        cur_link_ = saved_link;
        return lines;
      }
    }
    return layout_inner();
  }

  std::vector<PageLine> layout_item_bfc(const FlexItem& it, int content_w, int depth) {
    BfcCtx item_bfc;
    const auto [sl, stp] = it.node != nullptr ? scroll_offset_for(it.node) : std::pair<int, int>{0, 0};
    scopes_.push_back(make_layout_scope(&item_bfc, 0, 0, it.cs, 0, 0, content_w,
                                        explicit_content_height(it.cs, content_w)));
    if (it.node != nullptr && style_is_scroll_container(it.cs)) {
      scopes_.back().scroll_x = sl;
      scopes_.back().scroll_y = stp;
    }
    std::vector<PageLine> lines = layout_item_content(it, content_w, depth);
    scopes_.pop_back();
    composite_layers(lines, item_bfc.layers);
    if (it.node != nullptr && style_is_scroll_container(it.cs)) {
      int raw_w = 0, raw_h = 0;
      const int max_h = explicit_content_height(it.cs, content_w);
      apply_scroll_offsets_and_record(it.node, it.cs, lines, content_w, max_h, raw_w, raw_h);
      const int pad_h = std::max(0, it.cs.padding_left) + std::max(0, it.cs.padding_right) +
                        (it.cs.border_left.visible() ? 1 : 0) + (it.cs.border_right.visible() ? 1 : 0);
      paint_scrollbars(it.cs, lines, content_w, max_h >= 0 ? max_h : std::max(1, static_cast<int>(lines.size())),
                       sl, stp, raw_w + pad_h, raw_h, 0, 0);
    }
    return lines;
  }

  // Intrinsic cell width of a form control (or a wrapper holding only one),
  // so flex items reserve enough room for the rendered "[ Label ]" atom.
  int widget_intrinsic_width(const Node* n, int depth) const {
    if (n == nullptr || depth > 8 || n->type != NodeType::Element || n->ns != Namespace::Html) return 0;
    if (n->name == "button") return cells_of("[ " + button_label(n) + " ]");
    if (n->name == "input" || n->name == "select" || n->name == "textarea") return 0;
    int child_count = 0;
    int child_w = 0;
    for (const auto& ch : n->children) {
      if (!ch) continue;
      if (ch->type == NodeType::Text) {
        for (char c : ch->text) {
          if (!is_space(c)) return 0;
        }
        continue;
      }
      if (ch->type != NodeType::Element) continue;
      const int w = widget_intrinsic_width(ch.get(), depth + 1);
      if (w <= 0) return 0;
      ++child_count;
      child_w = w;
    }
    return child_count == 1 ? child_w : 0;
  }

  int item_natural_width(const FlexItem& it, int depth) const {
    if (it.text_node != nullptr) return std::max(1, cells_of(it.text_node->text));
    int w = std::max(1, estimate_width_styled(it.node, it.cs, depth + 1));
    const int wi = widget_intrinsic_width(it.node, depth + 1);
    if (wi > w) w = wi;
    return w;
  }

  static int item_pad_h(const ComputedStyle& cs) {
    return std::max(0, cs.padding_left) + std::max(0, cs.padding_right) +
           (cs.border_left.visible() ? 1 : 0) + (cs.border_right.visible() ? 1 : 0);
  }

  int preferred_outer_width(const FlexItem& it, int depth, int /*content_w*/) const {
    const ComputedStyle& cs = it.cs;
    const int pad_h = item_pad_h(cs);
    int cw = -1;
    if (cs.width >= 0) {
      cw = cs.box_sizing == BoxSizing::BorderBox ? std::max(1, cs.width - pad_h) : std::max(1, cs.width);
    } else if (!cs.flex_basis_auto) {
      cw = std::max(1, cs.flex_basis);
    } else {
      cw = item_natural_width(it, depth);
    }
    if (cs.min_width > 0) cw = std::max(cw, cs.min_width);
    if (cs.max_width >= 0) cw = std::min(cw, std::max(1, cs.max_width));
    if (it.node != nullptr && it.node->ns == Namespace::Html && it.node->name == "button") {
      const int atom_w = cells_of("[ " + button_label(it.node) + " ]");
      if (cw < atom_w) cw = atom_w;
    }
    return std::max(1, cw) + pad_h;
  }

  static void place_lines_at(std::vector<PageLine>& dst, const std::vector<PageLine>& src, int x, int y, int max_w) {
    if (x < 0) x = 0;
    for (size_t sy = 0; sy < src.size(); ++sy) {
      const size_t ty = static_cast<size_t>(y) + sy;
      if (ty >= dst.size()) dst.resize(ty + 1);
      const PageLine& sl = src[sy];
      if (sl.runs.empty()) continue;
      PageLine& dl = dst[ty];
      int dst_w = 0;
      for (const PageRun& r : dl.runs) dst_w += cells_of(r.text);
      // The common placement case appends to (or starts) the destination
      // line. Avoid rebuilding the line once per run, which is quadratic for
      // image art lines with many short coloured runs.
      if (dl.runs.empty() || x >= dst_w) {
        if (x > dst_w) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(x - dst_w), ' ');
          add_run_pl(dl, pad);
        }
        for (const PageRun& r : sl.runs) {
          if (r.text.empty()) continue;
          add_run_pl(dl, r);
        }
        continue;
      }
      int cursor = x;
      for (const PageRun& r : sl.runs) {
        place_run_at(dl, cursor, r);
        cursor += cells_of(r.text);
      }
      (void)max_w;
    }
  }

  static int align_offset(SelfAlign a, int container, int size) {
    if (a == SelfAlign::Center) return std::max(0, (container - size) / 2);
    if (a == SelfAlign::FlexEnd) return std::max(0, container - size);
    return 0;
  }

  static SelfAlign effective_self(const ComputedStyle& cs, AlignItems ai) {
    if (cs.align_self != SelfAlign::Auto) return cs.align_self;
    switch (ai) {
      case AlignItems::Stretch: return SelfAlign::Stretch;
      case AlignItems::FlexStart: return SelfAlign::FlexStart;
      case AlignItems::FlexEnd: return SelfAlign::FlexEnd;
      case AlignItems::Center: return SelfAlign::Center;
      case AlignItems::Baseline: return SelfAlign::Baseline;
    }
    return SelfAlign::Stretch;
  }

  std::vector<PageLine> layout_flex_content(const Node* n, const ComputedStyle& st, int content_w, int depth) {
    std::vector<PageLine> result;
    if (depth > kMaxDepth) return result;
    content_w = std::max(1, content_w);
    std::vector<FlexItem> items;
    std::string gtext;
    ComputedStyle gst;
    if (generated_text(*n, st, PseudoElement::Before, gtext, gst)) {
      FlexItem it;
      it.generated = gtext;
      it.cs = gst;
      it.cs.display = Display::Inline;
      items.push_back(std::move(it));
    }
    collect_flex_items(n, st, depth + 1, items, content_w, st.height >= 0 ? st.height : -1);
    if (generated_text(*n, st, PseudoElement::After, gtext, gst)) {
      FlexItem it;
      it.generated = gtext;
      it.cs = gst;
      it.cs.display = Display::Inline;
      items.push_back(std::move(it));
    }
    if (items.empty()) {
      render_abs_children_of(n, st, content_w, static_cast<int>(result.size()), depth);
      return result;
    }
    const bool column = st.flex_direction == FlexDirection::Column || st.flex_direction == FlexDirection::ColumnReverse;
    const bool reverse = st.flex_direction == FlexDirection::RowReverse || st.flex_direction == FlexDirection::ColumnReverse;
    const bool row_reverse = reverse ^ st.rtl;
    std::stable_sort(items.begin(), items.end(), [](const FlexItem& a, const FlexItem& b) { return a.cs.order < b.cs.order; });

    if (!column) {
      const bool can_wrap = st.flex_wrap != FlexWrap::NoWrap;
      const int gap = std::max(0, st.column_gap);
      std::vector<int> item_outer(items.size(), 1);
      for (size_t i = 0; i < items.size(); ++i) item_outer[i] = preferred_outer_width(items[i], depth, content_w);
      std::vector<std::vector<size_t>> rows;
      std::vector<size_t> cur_row;
      int used = 0;
      for (size_t i = 0; i < items.size(); ++i) {
        if (can_wrap && !cur_row.empty() && used + gap + item_outer[i] > content_w) {
          rows.push_back(cur_row);
          cur_row.clear();
          used = 0;
        }
        if (!cur_row.empty()) used += gap;
        used += item_outer[i];
        cur_row.push_back(i);
      }
      if (!cur_row.empty()) rows.push_back(cur_row);

      for (size_t ri = 0; ri < rows.size(); ++ri) {
        const std::vector<size_t>& row = rows[ri];
        const size_t cnt = row.size();
        std::vector<int> widths(cnt);
        long long base_sum = 0;
        double grow_sum = 0;
        double shrink_sum = 0;
        for (size_t k = 0; k < cnt; ++k) {
          widths[k] = item_outer[row[k]];
          base_sum += widths[k];
          grow_sum += std::max(0.0, items[row[k]].cs.flex_grow);
          shrink_sum += std::max(0.0, items[row[k]].cs.flex_shrink) * widths[k];
        }
        const long long gaps_total = gap * static_cast<long long>(cnt > 0 ? cnt - 1 : 0);
        long long free = static_cast<long long>(content_w) - base_sum - gaps_total;
        if (free > 0 && grow_sum > 0) {
          long long rem = free;
          for (size_t k = 0; k < cnt; ++k) {
            const double g = std::max(0.0, items[row[k]].cs.flex_grow);
            if (g <= 0) continue;
            const long long add = static_cast<long long>(static_cast<double>(free) * g / grow_sum);
            widths[k] += static_cast<int>(add);
            rem -= add;
          }
          for (size_t k = 0; rem > 0 && k < cnt; ++k) {
            if (items[row[k]].cs.flex_grow > 0) {
              ++widths[k];
              --rem;
            }
          }
        } else if (free < 0 && shrink_sum > 0) {
          const long long deficit = -free;
          for (size_t k = 0; k < cnt; ++k) {
            const double sh = std::max(0.0, items[row[k]].cs.flex_shrink);
            if (sh <= 0) continue;
            const long long cut = static_cast<long long>(static_cast<double>(deficit) * sh *
                                                          static_cast<double>(item_outer[row[k]]) / shrink_sum);
            const int min_outer = item_pad_h(items[row[k]].cs) + 1;
            widths[k] = std::max(min_outer, widths[k] - static_cast<int>(cut));
          }
          long long now_sum = 0;
          for (int w : widths) now_sum += w;
          long long still = now_sum + gaps_total - content_w;
          while (still > 0) {
            size_t best = cnt;
            for (size_t k = 0; k < cnt; ++k) {
              const int min_outer = item_pad_h(items[row[k]].cs) + 1;
              if (items[row[k]].cs.flex_shrink > 0 && widths[k] > min_outer &&
                  (best == cnt || widths[k] > widths[best])) {
                best = k;
              }
            }
            if (best == cnt) break;
            --widths[best];
            --still;
          }
        }
        long long sum_w = 0;
        for (int w : widths) sum_w += w;
        long long leftover = static_cast<long long>(content_w) - sum_w - gaps_total;
        int start = 0;
        std::vector<int> gaps(cnt > 0 ? cnt - 1 : 0, gap);
        if (leftover > 0 && grow_sum <= 0.0) {
          switch (st.justify_content) {
            case JustifyContent::FlexStart: break;
            case JustifyContent::FlexEnd: start = static_cast<int>(leftover); break;
            case JustifyContent::Center: start = static_cast<int>(leftover / 2); break;
            case JustifyContent::SpaceBetween:
              if (cnt > 1) {
                const long long add = leftover / static_cast<long long>(cnt - 1);
                const long long rem = leftover % static_cast<long long>(cnt - 1);
                for (size_t k = 0; k < gaps.size(); ++k) gaps[k] += static_cast<int>(add + (static_cast<long long>(k) < rem ? 1 : 0));
              }
              break;
            case JustifyContent::SpaceAround:
              if (cnt > 0) {
                const long long unit = leftover / static_cast<long long>(2 * cnt);
                start = static_cast<int>(unit);
                long long rem = leftover - unit * static_cast<long long>(2 * cnt);
                for (size_t k = 0; k < gaps.size(); ++k) gaps[k] += static_cast<int>(unit * 2);
                if (rem > 0 && !gaps.empty()) gaps[0] += static_cast<int>(rem);
              }
              break;
            case JustifyContent::SpaceEvenly:
              if (cnt > 0) {
                const long long unit = leftover / static_cast<long long>(cnt + 1);
                start = static_cast<int>(unit);
                long long rem = leftover - unit * static_cast<long long>(cnt + 1);
                for (size_t k = 0; k < gaps.size(); ++k) gaps[k] += static_cast<int>(unit);
                for (size_t k = 0; k < gaps.size() && rem > 0; ++k) {
                  ++gaps[k];
                  --rem;
                }
              }
              break;
          }
        }
        std::vector<int> xs(cnt, 0);
        int x = start;
        for (size_t k = 0; k < cnt; ++k) {
          xs[k] = x;
          x += widths[k] + (k + 1 < cnt ? gaps[k] : 0);
        }
        if (row_reverse) {
          for (size_t k = 0; k < cnt; ++k) xs[k] = content_w - (xs[k] + widths[k]);
        }

        std::vector<std::vector<PageLine>> raw(cnt);
        std::vector<std::vector<PageLine>> natural(cnt);
        std::vector<int> cws(cnt, 1);
        std::vector<size_t> item_box_start(cnt, 0);
        int row_h = 0;
        for (size_t k = 0; k < cnt; ++k) {
          const ComputedStyle& cs = items[row[k]].cs;
          cws[k] = std::max(1, widths[k] - item_pad_h(cs));
          item_box_start[k] = page_.boxes.size();
          raw[k] = layout_item_bfc(items[row[k]], cws[k], depth);
          natural[k] = frame_box(cs, raw[k], cws[k], -1);
          row_h = std::max(row_h, static_cast<int>(natural[k].size()));
        }
        // Flex baseline alignment: align the first text row of baseline items
        // to the deepest baseline in the line, then grow the line so every
        // item still fits after its offset.
        auto first_baseline_row = [](const std::vector<PageLine>& lines) -> int {
          for (size_t li = 0; li < lines.size(); ++li) {
            for (const PageRun& r : lines[li].runs) {
              size_t i = 0;
              while (i < r.text.size()) {
                const char32_t cp = term::next_cp(r.text, i);
                // Skip spaces and box-drawing border rows.
                if (cp != U' ' && cp != U'\t' && cp != U'\n' && cp != U'\r' &&
                    !(cp >= 0x2500 && cp <= 0x257F))
                  return static_cast<int>(li);
              }
            }
          }
          return 0;
        };
        auto contains_control = [](const Node* node, auto&& self) -> bool {
          if (node == nullptr || node->type != NodeType::Element || node->ns != Namespace::Html) return false;
          if (node->name == "input" || node->name == "select" || node->name == "textarea") return true;
          for (const auto& ch : node->children) {
            if (self(ch.get(), self)) return true;
          }
          return false;
        };
        std::vector<SelfAlign> row_sa(cnt, SelfAlign::Auto);
        std::vector<int> baselines(cnt, 0);
        int max_baseline = 0;
        int max_baseline_all = 0;
        for (size_t k = 0; k < cnt; ++k) {
          row_sa[k] = effective_self(items[row[k]].cs, st.align_items);
          baselines[k] = first_baseline_row(natural[k]);
          max_baseline_all = std::max(max_baseline_all, baselines[k]);
          if (row_sa[k] == SelfAlign::Baseline) max_baseline = std::max(max_baseline, baselines[k]);
        }
        if (max_baseline > 0) {
          for (size_t k = 0; k < cnt; ++k) {
            if (row_sa[k] != SelfAlign::Baseline) continue;
            const int off = max_baseline - baselines[k];
            row_h = std::max(row_h, off + static_cast<int>(natural[k].size()));
          }
        }
        std::vector<PageLine> row_lines(static_cast<size_t>(row_h));
        for (size_t k = 0; k < cnt; ++k) {
          const ComputedStyle& cs = items[row[k]].cs;
          const SelfAlign sa = row_sa[k];
          std::vector<PageLine> ln;
          if (sa == SelfAlign::Stretch && cs.height < 0 && row_h > static_cast<int>(natural[k].size())) {
            ln = frame_box(cs, raw[k], cws[k], row_h);
          } else {
            ln = natural[k];
          }
          int off = 0;
          if (sa == SelfAlign::Baseline) off = max_baseline - baselines[k];
          else if (sa == SelfAlign::Stretch && items[row[k]].node != nullptr &&
                   contains_control(items[row[k]].node, contains_control) && baselines[k] < max_baseline_all) {
            // A stretched wrapper around a single-line control (for example
            // Wikipedia's search field beside a bordered button) keeps its
            // text aligned with the other control's content row instead of
            // sticking to the top border of the flex line.
            off = max_baseline_all - baselines[k];
          }
          else if (sa == SelfAlign::Center) off = (row_h - static_cast<int>(ln.size())) / 2;
          else if (sa == SelfAlign::FlexEnd) off = row_h - static_cast<int>(ln.size());
          off = std::max(0, off);
          place_lines_at(row_lines, ln, xs[k], off, content_w);
          if (items[row[k]].node != nullptr && style_is_scroll_container(cs)) {
            const int row_base_y = scope_base_y() + static_cast<int>(result.size()) + (ri > 0 ? st.row_gap : 0);
            const int item_x = scope_x_off() + xs[k];
            const int item_y = row_base_y + off;
            update_scroll_box_position(items[row[k]].node, item_x, item_y,
                                       widths[k], static_cast<int>(ln.size()));
            const int frame_l = (cs.border_left.visible() ? 1 : 0) + std::max(0, cs.padding_left);
            const int frame_t = (cs.border_top.visible() ? 1 : 0) + std::max(0, cs.padding_top);
            translate_item_boxes(item_box_start[k], items[row[k]].node, item_x + frame_l, item_y + frame_t);
          }
        }
        if (ri > 0) {
          for (int g = 0; g < st.row_gap; ++g) result.emplace_back();
        }
        for (PageLine& ln : row_lines) result.push_back(std::move(ln));
      }
      return result;
    }

    // Column flex.
    const int gap = std::max(0, st.row_gap);
    const size_t cnt = items.size();
    std::vector<int> outer_w(cnt, 1);
    std::vector<int> xs(cnt, 0);
    for (size_t i = 0; i < cnt; ++i) {
      const ComputedStyle& cs = items[i].cs;
      const int pref = preferred_outer_width(items[i], depth, content_w);
      const SelfAlign sa = effective_self(cs, st.align_items);
      int w = pref;
      if (pref >= content_w) w = content_w;
      else if (sa == SelfAlign::Stretch && cs.width < 0 && cs.max_width < 0) w = content_w;
      outer_w[i] = std::max(1, std::min(w, content_w));
      int off = 0;
      if (cs.margin_left_auto && cs.margin_right_auto) off = (content_w - outer_w[i]) / 2;
      else if (cs.margin_left_auto) off = content_w - outer_w[i];
      else if (sa == SelfAlign::Center) off = (content_w - outer_w[i]) / 2;
      else if (sa == SelfAlign::FlexEnd) off = content_w - outer_w[i];
      xs[i] = std::max(0, off);
    }
    std::vector<std::vector<PageLine>> contents(cnt);
    std::vector<int> cws(cnt, 1);
    std::vector<int> natural_h(cnt, 0);
    std::vector<size_t> col_box_start(cnt, 0);
    long long total_h = gap * static_cast<long long>(cnt > 1 ? cnt - 1 : 0);
    for (size_t i = 0; i < cnt; ++i) {
      const ComputedStyle& cs = items[i].cs;
      cws[i] = std::max(1, outer_w[i] - item_pad_h(cs));
      col_box_start[i] = page_.boxes.size();
      contents[i] = layout_item_bfc(items[i], cws[i], depth);
      natural_h[i] = static_cast<int>(frame_box(cs, contents[i], cws[i], -1).size());
      total_h += natural_h[i];
    }
    int target_h = -1;
    if (st.height >= 0) {
      const int b = (st.border_top.visible() ? 1 : 0) + (st.border_bottom.visible() ? 1 : 0);
      if (st.box_sizing == BoxSizing::BorderBox) {
        target_h = std::max(0, st.height - st.padding_top - st.padding_bottom - b);
      } else {
        target_h = st.height;
      }
    }
    std::vector<int> extra_h(cnt, 0);
    std::vector<int> extra_gaps(cnt > 1 ? cnt - 1 : 0, gap);
    int start_off = 0;
    if (target_h > total_h) {
      const long long free = static_cast<long long>(target_h) - total_h;
      double grow_sum = 0;
      for (const FlexItem& it : items) grow_sum += std::max(0.0, it.cs.flex_grow);
      if (grow_sum > 0) {
        long long rem = free;
        for (size_t i = 0; i < cnt; ++i) {
          const double g = std::max(0.0, items[i].cs.flex_grow);
          if (g <= 0) continue;
          const int add = static_cast<int>(static_cast<double>(free) * g / grow_sum);
          extra_h[i] = add;
          rem -= add;
        }
        for (size_t i = 0; rem > 0 && i < cnt; ++i) {
          if (items[i].cs.flex_grow > 0) {
            ++extra_h[i];
            --rem;
          }
        }
      } else {
        switch (st.justify_content) {
          case JustifyContent::FlexEnd: start_off = static_cast<int>(free); break;
          case JustifyContent::Center: start_off = static_cast<int>(free / 2); break;
          case JustifyContent::SpaceBetween:
            if (cnt > 1) {
              const long long add = free / static_cast<long long>(cnt - 1);
              const long long rem = free % static_cast<long long>(cnt - 1);
              for (size_t k = 0; k < extra_gaps.size(); ++k) extra_gaps[k] += static_cast<int>(add + (static_cast<long long>(k) < rem ? 1 : 0));
            }
            break;
          case JustifyContent::SpaceAround:
            if (cnt > 0) {
              const long long unit = free / static_cast<long long>(2 * cnt);
              start_off = static_cast<int>(unit);
              long long rem = free - unit * static_cast<long long>(2 * cnt);
              for (size_t k = 0; k < extra_gaps.size(); ++k) extra_gaps[k] += static_cast<int>(unit * 2);
              if (rem > 0 && !extra_gaps.empty()) extra_gaps[0] += static_cast<int>(rem);
            }
            break;
          case JustifyContent::SpaceEvenly:
            if (cnt > 0) {
              const long long unit = free / static_cast<long long>(cnt + 1);
              start_off = static_cast<int>(unit);
              long long rem = free - unit * static_cast<long long>(cnt + 1);
              for (size_t k = 0; k < extra_gaps.size(); ++k) extra_gaps[k] += static_cast<int>(unit);
              for (size_t k = 0; k < extra_gaps.size() && rem > 0; ++k) {
                ++extra_gaps[k];
                --rem;
              }
            }
            break;
          default: break;
        }
      }
    }
    for (int i = 0; i < start_off; ++i) result.emplace_back();
    for (size_t i = 0; i < cnt; ++i) {
      if (i > 0) {
        for (int g = 0; g < extra_gaps[i - 1]; ++g) result.emplace_back();
      }
      const ComputedStyle& cs = items[i].cs;
      const int item_base_y = scope_base_y() + static_cast<int>(result.size());
      std::vector<PageLine> ln;
      const int wanted_h = natural_h[i] + extra_h[i];
      if (extra_h[i] > 0) ln = frame_box(cs, contents[i], cws[i], wanted_h);
      else ln = frame_box(cs, contents[i], cws[i], -1);
      if (items[i].node != nullptr && style_is_scroll_container(cs)) {
        const int item_x = scope_x_off() + xs[i];
        update_scroll_box_position(items[i].node, item_x, item_base_y,
                                   outer_w[i], static_cast<int>(ln.size()));
        const int frame_l = (cs.border_left.visible() ? 1 : 0) + std::max(0, cs.padding_left);
        const int frame_t = (cs.border_top.visible() ? 1 : 0) + std::max(0, cs.padding_top);
        translate_item_boxes(col_box_start[i], items[i].node, item_x + frame_l, item_base_y + frame_t);
      }
      if (xs[i] > 0) {
        std::vector<PageLine> placed(ln.size());
        place_lines_at(placed, ln, xs[i], 0, content_w);
        for (PageLine& pl : placed) result.push_back(std::move(pl));
      } else {
        for (PageLine& pl : ln) result.push_back(std::move(pl));
      }
    }
    if (reverse) std::reverse(result.begin(), result.end());
    render_abs_children_of(n, st, content_w, static_cast<int>(result.size()), depth);
    return result;
  }

  // Grid layout: tracks, repeat()/fr/minmax sizing, placement, areas and gaps.
  struct GridPlace {
    bool col_known = false;
    int col = 0;
    int col_span = 1;
    bool row_known = false;
    int row = 0;
    int row_span = 1;
  };

  std::vector<PageLine> layout_grid_content(const Node* n, const ComputedStyle& st, int content_w, int depth) {
    std::vector<PageLine> result;
    if (depth > kMaxDepth) return result;
    content_w = std::max(1, content_w);
    std::vector<FlexItem> items;
    collect_flex_items(n, st, depth + 1, items, content_w, st.height >= 0 ? st.height : -1);
    if (items.empty()) {
      render_abs_children_of(n, st, content_w, static_cast<int>(result.size()), depth);
      return result;
    }
    std::stable_sort(items.begin(), items.end(), [](const FlexItem& a, const FlexItem& b) { return a.cs.order < b.cs.order; });
    const int col_gap = std::max(0, st.column_gap);
    const int row_gap = std::max(0, st.row_gap);

    std::vector<GridTrack> col_tracks = st.grid_columns.tracks;
    if (st.grid_columns.auto_fill || st.grid_columns.auto_fit) {
      if (!col_tracks.empty()) {
        int pat_w = 0;
        for (const GridTrack& tr : col_tracks) {
          if (tr.kind == GridTrack::Kind::Fixed) pat_w += static_cast<int>(tr.value);
          else if (tr.kind == GridTrack::Kind::Percent) pat_w += static_cast<int>(tr.value * content_w / 100.0);
        }
        pat_w += col_gap * static_cast<int>(col_tracks.size() > 0 ? col_tracks.size() - 1 : 0);
        const int reps = std::clamp(content_w / std::max(1, pat_w + col_gap), 1, 64);
        std::vector<GridTrack> expanded;
        const std::vector<GridTrack> pat = col_tracks;
        for (int r = 0; r < reps; ++r) {
          for (const GridTrack& tr : pat) expanded.push_back(tr);
        }
        col_tracks = std::move(expanded);
      }
      if (col_tracks.size() > 128) col_tracks.resize(128);
    }
    std::vector<GridTrack> row_tracks = st.grid_rows.tracks;

    // Resolve a named line to a 1-based CSS grid line number. Explicit line
    // names come from [name] tokens on the template, plus the implicit
    // <area>-start/<area>-end names generated by grid-template-areas.
    auto find_named_line = [&](const GridTemplate& tmpl, bool horizontal, const std::string& name,
                               int occurrence) -> int {
      std::vector<int> positions;
      for (size_t li = 0; li < tmpl.line_names.size(); ++li) {
        for (const std::string& nm : tmpl.line_names[li]) {
          if (nm == name) {
            positions.push_back(static_cast<int>(li) + 1);
            break;
          }
        }
      }
      for (const auto& kv : st.grid_areas) {
        const std::string start_name = kv.first + "-start";
        const std::string end_name = kv.first + "-end";
        if (name == start_name || name == end_name) {
          const int pos = horizontal ? (name == start_name ? kv.second.col_start : kv.second.col_end)
                                     : (name == start_name ? kv.second.row_start : kv.second.row_end);
          if (pos > 0) positions.push_back(pos);
        }
      }
      std::sort(positions.begin(), positions.end());
      positions.erase(std::unique(positions.begin(), positions.end()), positions.end());
      if (positions.empty()) return -1;
      if (occurrence < 0) {
        const int idx = static_cast<int>(positions.size()) + occurrence;
        return idx >= 0 && idx < static_cast<int>(positions.size()) ? positions[static_cast<size_t>(idx)] : -1;
      }
      const int idx = std::max(1, occurrence) - 1;
      return idx < static_cast<int>(positions.size()) ? positions[static_cast<size_t>(idx)] : -1;
    };
    auto axis_resolve = [&](const GridLine& a, const GridLine& b, const GridTemplate& tmpl,
                            bool horizontal, int explicit_tracks, bool& known, int& start, int& span) {
      known = false;
      start = 0;
      span = 1;
      bool has_start = false;
      int s = 0;
      if (a.kind == GridLine::Kind::Line) {
        if (!a.name.empty()) {
          const int named = find_named_line(tmpl, horizontal, a.name, a.occurrence);
          if (named > 0) {
            has_start = true;
            s = named;
          }
        } else {
          has_start = true;
          s = a.value > 0 ? a.value : explicit_tracks + 2 + a.value;
          if (s < 1) s = 1;
        }
      } else if (a.kind == GridLine::Kind::Span) {
        span = std::max(1, a.value);
      }
      int e = 0;
      bool has_end = false;
      if (b.kind == GridLine::Kind::Line) {
        if (!b.name.empty()) {
          const int named = find_named_line(tmpl, horizontal, b.name, b.occurrence);
          if (named > 0) {
            has_end = true;
            e = named;
          }
        } else {
          has_end = true;
          e = b.value > 0 ? b.value : explicit_tracks + 2 + b.value;
        }
      } else if (b.kind == GridLine::Kind::Span) {
        span = std::max(span, b.value);
      }
      if (has_start && has_end && e > s) span = e - s;
      if (!has_start && has_end) {
        s = std::max(1, e - span);
        has_start = true;
      }
      if (has_start) {
        known = true;
        start = s - 1;
      }
    };

    int ncols = std::max(1, static_cast<int>(col_tracks.size()));
    for (const auto& kv : st.grid_areas) ncols = std::max(ncols, kv.second.col_end - 1);
    for (const FlexItem& it : items) {
      if (it.cs.grid_column_start.kind == GridLine::Kind::Line && it.cs.grid_column_start.value > 0) {
        ncols = std::max(ncols, it.cs.grid_column_start.value);
      }
      if (it.cs.grid_column_end.kind == GridLine::Kind::Line && it.cs.grid_column_end.value > 0) {
        ncols = std::max(ncols, it.cs.grid_column_end.value - 1);
      }
    }
    ncols = std::clamp(ncols, 1, 200);
    int nrows_explicit = std::max(1, static_cast<int>(row_tracks.size()));
    for (const auto& kv : st.grid_areas) nrows_explicit = std::max(nrows_explicit, kv.second.row_end - 1);

    std::vector<GridPlace> places(items.size());
    for (size_t i = 0; i < items.size(); ++i) {
      const ComputedStyle& cs = items[i].cs;
      if (!cs.grid_area_name.empty()) {
        const auto ait = st.grid_areas.find(cs.grid_area_name);
        if (ait != st.grid_areas.end()) {
          places[i].col_known = true;
          places[i].col = ait->second.col_start - 1;
          places[i].col_span = std::max(1, ait->second.col_end - ait->second.col_start);
          places[i].row_known = true;
          places[i].row = ait->second.row_start - 1;
          places[i].row_span = std::max(1, ait->second.row_end - ait->second.row_start);
        }
      }
      if (!places[i].col_known) {
        axis_resolve(cs.grid_column_start, cs.grid_column_end, st.grid_columns, true, ncols,
                     places[i].col_known, places[i].col, places[i].col_span);
      }
      if (!places[i].row_known) {
        axis_resolve(cs.grid_row_start, cs.grid_row_end, st.grid_rows, false, nrows_explicit,
                     places[i].row_known, places[i].row, places[i].row_span);
      }
      if (places[i].col_known) ncols = std::max(ncols, places[i].col + places[i].col_span);
      if (places[i].row_known) nrows_explicit = std::max(nrows_explicit, places[i].row + places[i].row_span);
      places[i].col_span = std::clamp(places[i].col_span, 1, 200);
      places[i].row_span = std::clamp(places[i].row_span, 1, 100);
    }
    ncols = std::clamp(ncols, 1, 200);
    int max_cspan = 1;
    for (const GridPlace& pl : places) {
      ncols = std::max(ncols, pl.col_span);
      max_cspan = std::max(max_cspan, pl.col_span);
    }
    ncols = std::clamp(ncols, 1, 200);
    const bool col_flow = st.grid_auto_flow == GridAutoFlow::Column || st.grid_auto_flow == GridAutoFlow::ColumnDense;
    const int ncols_cap = col_flow ? std::clamp(ncols + static_cast<int>(items.size()) * max_cspan, 1, 200) : ncols;
    int flow_rows = std::max(1, nrows_explicit);
    if (col_flow) {
      for (const GridPlace& pl : places) {
        flow_rows = std::max(flow_rows, pl.row_span);
        if (pl.row_known) flow_rows = std::max(flow_rows, pl.row + pl.row_span);
      }
      flow_rows = std::clamp(flow_rows, 1, 400);
    }

    // Auto-placement.
    std::vector<std::vector<bool>> occupied;
    auto ensure_rows = [&](int need) {
      while (static_cast<int>(occupied.size()) < need) occupied.emplace_back(static_cast<size_t>(ncols_cap), false);
    };
    auto rect_free = [&](int r, int c, int rs, int cs) {
      if (c < 0 || c + cs > ncols_cap || r < 0) return false;
      ensure_rows(r + rs);
      for (int rr = r; rr < r + rs; ++rr) {
        for (int cc = c; cc < c + cs; ++cc) {
          if (occupied[static_cast<size_t>(rr)][static_cast<size_t>(cc)]) return false;
        }
      }
      return true;
    };
    auto mark_rect = [&](int r, int c, int rs, int cs) {
      if (r < 0) return;
      ensure_rows(r + rs);
      for (int rr = r; rr < r + rs; ++rr) {
        for (int cc = c; cc < c + cs; ++cc) {
          if (cc >= 0 && cc < ncols_cap) occupied[static_cast<size_t>(rr)][static_cast<size_t>(cc)] = true;
        }
      }
    };
    const bool dense = st.grid_auto_flow == GridAutoFlow::RowDense || st.grid_auto_flow == GridAutoFlow::ColumnDense;
    int cursor_r = 0;
    int cursor_c = 0;
    ensure_rows(1);
    for (size_t i = 0; i < items.size(); ++i) {
      GridPlace& pl = places[i];
      if (pl.col + pl.col_span > ncols_cap) pl.col = std::max(0, ncols_cap - pl.col_span);
      if (pl.col_known && pl.row_known) {
        mark_rect(pl.row, pl.col, pl.row_span, pl.col_span);
        continue;
      }
      if (pl.col_known && !pl.row_known) {
        int r = 0;
        while (r < 10000 && !rect_free(r, pl.col, pl.row_span, pl.col_span)) ++r;
        if (r >= 10000) r = 0;
        pl.row = r;
        pl.row_known = true;
        mark_rect(pl.row, pl.col, pl.row_span, pl.col_span);
        continue;
      }
      if (pl.row_known && !pl.col_known) {
        int c = 0;
        const int cmax = ncols_cap;
        while (c + pl.col_span <= cmax && !rect_free(pl.row, c, pl.row_span, pl.col_span)) ++c;
        if (c + pl.col_span > cmax) c = 0;
        pl.col = c;
        pl.col_known = true;
        mark_rect(pl.row, pl.col, pl.row_span, pl.col_span);
        continue;
      }
      if (dense) {
        cursor_r = 0;
        cursor_c = 0;
      }
      if (col_flow) {
        int r = cursor_r;
        int c = cursor_c;
        if (r + pl.row_span > flow_rows) {
          r = 0;
          ++c;
        }
        int guard = 0;
        const int guard_max = flow_rows * ncols_cap + 1;
        while (r + pl.row_span <= flow_rows && c + pl.col_span <= ncols_cap &&
               !rect_free(r, c, pl.row_span, pl.col_span) && guard < guard_max) {
          ++guard;
          ++r;
          if (r + pl.row_span > flow_rows) {
            r = 0;
            ++c;
          }
        }
        if (r + pl.row_span > flow_rows || c + pl.col_span > ncols_cap) {
          r = 0;
          c = 0;
        }
        pl.row = r;
        pl.col = c;
        pl.row_known = true;
        pl.col_known = true;
        mark_rect(r, c, pl.row_span, pl.col_span);
        cursor_r = r + pl.row_span;
        cursor_c = c;
        if (cursor_r >= flow_rows) {
          cursor_r = 0;
          ++cursor_c;
        }
        continue;
      }
      int r = cursor_r;
      int c = cursor_c;
      for (;;) {
        if (c + pl.col_span > ncols) {
          c = 0;
          ++r;
          continue;
        }
        if (rect_free(r, c, pl.row_span, pl.col_span)) break;
        ++c;
        if (c + pl.col_span > ncols) {
          c = 0;
          ++r;
        }
      }
      pl.row = r;
      pl.col = c;
      pl.row_known = true;
      pl.col_known = true;
      mark_rect(r, c, pl.row_span, pl.col_span);
      cursor_r = r;
      cursor_c = c + pl.col_span;
      if (cursor_c + 1 > ncols) {
        cursor_c = 0;
        ++cursor_r;
      }
    }

    for (const GridPlace& pl : places) ncols = std::max(ncols, pl.col + pl.col_span);
    ncols = std::clamp(ncols, 1, 200);
    int nrows = nrows_explicit;
    for (const GridPlace& pl : places) nrows = std::max(nrows, pl.row + pl.row_span);
    nrows = std::clamp(nrows, 1, 400);

    // Column widths.
    std::vector<int> col_w(static_cast<size_t>(ncols), 1);
    std::vector<int> col_min(static_cast<size_t>(ncols), 1);
    std::vector<int> col_max(static_cast<size_t>(ncols), -1);  // -1 = unbounded
    std::vector<double> col_fr(static_cast<size_t>(ncols), 0.0);
    std::vector<bool> col_auto(static_cast<size_t>(ncols), false);
    std::vector<bool> col_content(static_cast<size_t>(ncols), false);
    double fr_sum = 0;
    auto resolve_track_cells = [&](GridTrack::Kind kind, double value) -> double {
      if (kind == GridTrack::Kind::Fixed) return value;
      if (kind == GridTrack::Kind::Percent) return value * content_w / 100.0;
      return 0.0;
    };
    for (int c = 0; c < ncols; ++c) {
      GridTrack tr;
      if (c < static_cast<int>(col_tracks.size())) tr = col_tracks[static_cast<size_t>(c)];
      else tr = st.grid_auto_columns;
      const size_t ci = static_cast<size_t>(c);
      if (tr.kind == GridTrack::Kind::Fixed) {
        col_w[ci] = std::max(1, static_cast<int>(std::lround(tr.value)));
      } else if (tr.kind == GridTrack::Kind::Percent) {
        col_w[ci] = std::max(1, static_cast<int>(std::lround(tr.value * content_w / 100.0)));
      } else if (tr.kind == GridTrack::Kind::Fraction) {
        col_fr[ci] = std::max(0.0, tr.value);
        fr_sum += col_fr[ci];
        col_w[ci] = 0;
      } else if (tr.kind == GridTrack::Kind::MinContent || tr.kind == GridTrack::Kind::MaxContent) {
        col_content[ci] = true;
        col_w[ci] = 1;
      } else if (tr.kind == GridTrack::Kind::FitContent) {
        col_content[ci] = true;
        col_w[ci] = 1;
        col_max[ci] = std::max(1, static_cast<int>(std::lround(tr.value)));
      } else if (tr.kind == GridTrack::Kind::Auto) {
        col_auto[ci] = true;
      } else if (tr.kind == GridTrack::Kind::MinMax && tr.max_kind == GridTrack::Kind::Fraction) {
        const double min_px = resolve_track_cells(tr.min_kind, tr.min_value);
        col_min[ci] = std::max(1, static_cast<int>(std::lround(min_px)));
        col_w[ci] = 0;
        col_fr[ci] = std::max(0.0, tr.max_value);
        fr_sum += col_fr[ci];
      } else if (tr.kind == GridTrack::Kind::MinMax) {
        const double min_px = resolve_track_cells(tr.min_kind, tr.min_value);
        const int min_cells = std::max(0, static_cast<int>(std::lround(min_px)));
        if (tr.max_kind == GridTrack::Kind::Fixed || tr.max_kind == GridTrack::Kind::Percent) {
          const double max_px = resolve_track_cells(tr.max_kind, tr.max_value);
          const int max_cells = std::max(min_cells, static_cast<int>(std::lround(max_px)));
          col_w[ci] = min_cells;
          col_min[ci] = std::max(1, min_cells);
          col_max[ci] = max_cells;
        } else if (tr.max_kind == GridTrack::Kind::MinContent) {
          col_content[ci] = true;
          col_w[ci] = std::max(1, min_cells);
          col_min[ci] = std::max(1, min_cells);
        } else {
          col_auto[ci] = true;
          col_w[ci] = std::max(1, min_cells);
          col_min[ci] = std::max(1, min_cells);
        }
      }
    }
    for (size_t i = 0; i < items.size(); ++i) {
      const GridPlace& pl = places[i];
      int content_tracks = 0;
      for (int c = pl.col; c < pl.col + pl.col_span && c < ncols; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (col_auto[ci] || col_content[ci]) ++content_tracks;
      }
      if (content_tracks == 0) continue;
      const int need = preferred_outer_width(items[i], depth, content_w);
      int fixed_in_span = 0;
      for (int c = pl.col; c < pl.col + pl.col_span && c < ncols; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (!col_auto[ci] && !col_content[ci]) fixed_in_span += col_w[ci];
      }
      const int want = std::max(1, (need - fixed_in_span - col_gap * (pl.col_span - 1)) / content_tracks);
      for (int c = pl.col; c < pl.col + pl.col_span && c < ncols; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (col_auto[ci] || col_content[ci]) col_w[ci] = std::max(col_w[ci], want);
      }
    }
    for (int c = 0; c < ncols; ++c) {
      const size_t ci = static_cast<size_t>(c);
      if (col_max[ci] >= 0 && col_w[ci] > col_max[ci]) col_w[ci] = col_max[ci];
    }
    int sum_non_auto = 0;
    for (int c = 0; c < ncols; ++c) sum_non_auto += col_w[static_cast<size_t>(c)];
    const int gaps_w = col_gap * (ncols - 1);
    // Implicit `auto` grid tracks were widened to their items' max-content
    // widths above.  When that overflows the grid (for example a display:grid
    // card with gap but no grid-template-columns inside a narrow column), cap
    // the auto tracks to the available width so their text wraps instead of
    // spilling into neighbouring columns.
    {
      int auto_sum = 0, auto_count = 0, non_auto_sum = 0;
      for (int c = 0; c < ncols; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (col_auto[ci]) {
          auto_sum += col_w[ci];
          ++auto_count;
        } else {
          non_auto_sum += col_w[ci];
        }
      }
      if (auto_count > 0 && auto_sum > 0 && non_auto_sum + auto_sum + gaps_w > content_w) {
        const int budget = std::max(auto_count, content_w - non_auto_sum - gaps_w);
        if (budget < auto_sum) {
          int assigned = 0;
          for (int c = 0; c < ncols; ++c) {
            const size_t ci = static_cast<size_t>(c);
            if (!col_auto[ci]) continue;
            const int w = std::max(1, static_cast<int>(static_cast<long long>(col_w[ci]) * budget / auto_sum));
            col_w[ci] = std::min(w, budget);
            assigned += col_w[ci];
          }
          for (int c = 0; assigned < budget; ++c) {
            const size_t ci = static_cast<size_t>(c % ncols);
            if (!col_auto[ci]) continue;
            ++col_w[ci];
            ++assigned;
          }
          while (assigned > budget) {
            int pick = -1;
            for (int c = 0; c < ncols; ++c) {
              const size_t ci = static_cast<size_t>(c);
              if (!col_auto[ci] || col_w[ci] <= 1) continue;
              if (pick < 0 || col_w[ci] > col_w[static_cast<size_t>(pick)]) pick = c;
            }
            if (pick < 0) break;
            --col_w[static_cast<size_t>(pick)];
            --assigned;
          }
          sum_non_auto = 0;
          for (int c = 0; c < ncols; ++c) sum_non_auto += col_w[static_cast<size_t>(c)];
        }
      }
    }
    // Grow max-bounded minmax() tracks up to their limits before flexible
    // tracks or auto stretching consume the remaining space.
    int bounded_free = content_w - sum_non_auto - gaps_w;
    while (bounded_free > 0) {
      int active = 0;
      for (int c = 0; c < ncols; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (col_max[ci] >= 0 && col_w[ci] < col_max[ci]) ++active;
      }
      if (active == 0) break;
      const int share = std::max(1, bounded_free / active);
      bool grew = false;
      for (int c = 0; c < ncols && bounded_free > 0; ++c) {
        const size_t ci = static_cast<size_t>(c);
        if (col_max[ci] < 0 || col_w[ci] >= col_max[ci]) continue;
        const int add = std::min({share, bounded_free, col_max[ci] - col_w[ci]});
        if (add <= 0) continue;
        col_w[ci] += add;
        sum_non_auto += add;
        bounded_free -= add;
        grew = true;
      }
      if (!grew) break;
    }
    if (fr_sum > 0) {
      const int avail_for_fr = std::max(0, content_w - sum_non_auto - gaps_w);
      std::vector<int> active;
      for (int c = 0; c < ncols; ++c) {
        if (col_fr[static_cast<size_t>(c)] > 0) active.push_back(c);
      }
      int frozen_sum = 0;
      while (!active.empty()) {
        double active_fr = 0;
        for (int c : active) active_fr += col_fr[static_cast<size_t>(c)];
        if (active_fr <= 0) break;
        const int remaining = std::max(0, avail_for_fr - frozen_sum);
        const double unit = static_cast<double>(remaining) / active_fr;
        bool froze = false;
        std::vector<int> still;
        for (int c : active) {
          const int floor_min = std::max(1, col_min[static_cast<size_t>(c)]);
          if (static_cast<double>(floor_min) > unit * col_fr[static_cast<size_t>(c)] + 1e-9) {
            col_w[static_cast<size_t>(c)] = floor_min;
            frozen_sum += floor_min;
            froze = true;
          } else {
            still.push_back(c);
          }
        }
        if (froze) {
          active.swap(still);
          continue;
        }
        int assigned = 0;
        std::vector<std::pair<double, int>> fracs;
        for (int c : active) {
          const double exact = unit * col_fr[static_cast<size_t>(c)];
          int w = std::max(std::max(1, col_min[static_cast<size_t>(c)]),
                           static_cast<int>(std::floor(exact)));
          col_w[static_cast<size_t>(c)] = w;
          assigned += w;
          fracs.push_back({exact - std::floor(exact), c});
        }
        std::sort(fracs.begin(), fracs.end(), [](const auto& a, const auto& b) {
          if (a.first != b.first) return a.first > b.first;
          return a.second < b.second;
        });
        int leftover = remaining - assigned;
        size_t k = 0;
        while (leftover > 0 && !fracs.empty() && k < fracs.size() * 4) {
          col_w[static_cast<size_t>(fracs[k % fracs.size()].second)] += 1;
          --leftover;
          ++k;
        }
        break;
      }
      for (int c = 0; c < ncols; ++c) {
        if (col_fr[static_cast<size_t>(c)] > 0 && col_w[static_cast<size_t>(c)] == 0) {
          col_w[static_cast<size_t>(c)] = std::max(1, col_min[static_cast<size_t>(c)]);
        }
      }
    } else {
      int auto_cols = 0;
      for (int c = 0; c < ncols; ++c) {
        if (col_auto[static_cast<size_t>(c)]) ++auto_cols;
      }
      const int extra = content_w - sum_non_auto - gaps_w;
      if (auto_cols > 0 && extra > 0) {
        const int each = extra / auto_cols;
        int rem = extra % auto_cols;
        for (int c = 0; c < ncols; ++c) {
          if (col_auto[static_cast<size_t>(c)]) {
            col_w[static_cast<size_t>(c)] += each + (rem-- > 0 ? 1 : 0);
          }
        }
      }
    }
    for (int c = 0; c < ncols; ++c) col_w[static_cast<size_t>(c)] = std::max(1, col_w[static_cast<size_t>(c)]);

    auto col_x = [&](int c) {
      int x = 0;
      for (int k = 0; k < c && k < ncols; ++k) x += col_w[static_cast<size_t>(k)] + col_gap;
      return x;
    };
    auto span_width = [&](int c, int span) {
      int w = 0;
      for (int k = c; k < c + span && k < ncols; ++k) w += col_w[static_cast<size_t>(k)];
      return w + col_gap * (std::min(span, ncols - c) > 0 ? std::min(span, ncols - c) - 1 : 0);
    };

    // First pass: layout each item at its column span width.
    struct GridItemBox {
      std::vector<PageLine> raw;
      int cw = 1;
      int outer_w = 1;
      int x_off = 0;
      int natural_h = 0;
    };
    std::vector<GridItemBox> boxes(items.size());
    std::vector<size_t> grid_box_start(items.size(), 0);
    for (size_t i = 0; i < items.size(); ++i) {
      const ComputedStyle& cs = items[i].cs;
      const GridPlace& pl = places[i];
      grid_box_start[i] = page_.boxes.size();
      const int area_w = std::max(1, span_width(pl.col, pl.col_span));
      const int pad_h = item_pad_h(cs);
      const SelfAlign js = cs.justify_self != SelfAlign::Auto ? cs.justify_self : st.justify_items;
      int outer_w = area_w;
      if (cs.width >= 0 || cs.max_width >= 0 || (js != SelfAlign::Stretch && js != SelfAlign::Auto)) {
        outer_w = std::min(area_w, preferred_outer_width(items[i], depth, content_w));
      }
      outer_w = std::max(1, outer_w);
      int x_off = 0;
      if (js == SelfAlign::Center) x_off = std::max(0, (area_w - outer_w) / 2);
      else if (js == SelfAlign::FlexEnd) x_off = std::max(0, area_w - outer_w);
      boxes[i].outer_w = outer_w;
      boxes[i].x_off = x_off;
      boxes[i].cw = std::max(1, outer_w - pad_h);
      // Practical subgrid subset: a nested grid that declares `subgrid` on an
      // axis reuses the parent's resolved tracks for the span it occupies.
      // Column widths are already resolved here, so column subgrids share the
      // parent's widths and gaps exactly; row subgrids reuse the parent's
      // explicit track kinds (auto rows are still sized from the subgrid's
      // intrinsic height). Named lines from the parent span are copied for
      // placement inside the subgrid.
      ComputedStyle item_cs = cs;
      const bool col_sub = cs.display == Display::Grid && cs.grid_columns.subgrid;
      const bool row_sub = cs.display == Display::Grid && cs.grid_rows.subgrid;
      if (col_sub || row_sub) {
        if (col_sub) {
          GridTemplate& tgt = item_cs.grid_columns;
          tgt = GridTemplate{};
          tgt.none = false;
          for (int k = pl.col; k < pl.col + pl.col_span && k < ncols; ++k) {
            GridTrack tr;
            tr.kind = GridTrack::Kind::Fixed;
            tr.value = static_cast<double>(col_w[static_cast<size_t>(k)]);
            tgt.tracks.push_back(tr);
          }
          if (st.grid_columns.line_names.size() > static_cast<size_t>(pl.col)) {
            const size_t end_line = std::min(st.grid_columns.line_names.size(),
                                             static_cast<size_t>(pl.col + pl.col_span + 1));
            for (size_t li = static_cast<size_t>(pl.col); li < end_line; ++li) {
              tgt.line_names.push_back(st.grid_columns.line_names[li]);
            }
          }
          if (tgt.line_names.size() < tgt.tracks.size() + 1) tgt.line_names.resize(tgt.tracks.size() + 1);
        }
        if (row_sub) {
          GridTemplate& tgt = item_cs.grid_rows;
          tgt = GridTemplate{};
          tgt.none = false;
          for (int k = pl.row; k < pl.row + pl.row_span && k < nrows; ++k) {
            GridTrack tr;
            if (k < static_cast<int>(row_tracks.size())) tr = row_tracks[static_cast<size_t>(k)];
            else tr = st.grid_auto_rows;
            if (tr.kind == GridTrack::Kind::Percent || tr.kind == GridTrack::Kind::Fixed) {
              tr.kind = GridTrack::Kind::Fixed;
            } else if (tr.kind == GridTrack::Kind::Fraction || tr.kind == GridTrack::Kind::FitContent ||
                       tr.kind == GridTrack::Kind::MinContent || tr.kind == GridTrack::Kind::MaxContent) {
              tr = GridTrack{};
            }
            tgt.tracks.push_back(tr);
          }
          if (st.grid_rows.line_names.size() > static_cast<size_t>(pl.row)) {
            const size_t end_line = std::min(st.grid_rows.line_names.size(),
                                             static_cast<size_t>(pl.row + pl.row_span + 1));
            for (size_t li = static_cast<size_t>(pl.row); li < end_line; ++li) {
              tgt.line_names.push_back(st.grid_rows.line_names[li]);
            }
          }
          if (tgt.line_names.size() < tgt.tracks.size() + 1) tgt.line_names.resize(tgt.tracks.size() + 1);
        }
        item_cs.column_gap = st.column_gap;
        item_cs.row_gap = st.row_gap;
      }
      FlexItem item_for_layout = items[i];
      if (col_sub || row_sub) item_for_layout.cs = item_cs;
      boxes[i].raw = layout_item_bfc(item_for_layout, boxes[i].cw, depth);
      boxes[i].natural_h = static_cast<int>(frame_box(cs, boxes[i].raw, boxes[i].cw, -1).size());
    }

    // Row heights.
    int grid_hint_h = -1;
    if (st.height >= 0) {
      const int b = (st.border_top.visible() ? 1 : 0) + (st.border_bottom.visible() ? 1 : 0);
      if (st.box_sizing == BoxSizing::BorderBox) grid_hint_h = std::max(0, st.height - st.padding_top - st.padding_bottom - b);
      else grid_hint_h = st.height;
    }
    std::vector<int> row_h(static_cast<size_t>(nrows), 0);
    std::vector<double> row_fr(static_cast<size_t>(nrows), 0.0);
    std::vector<bool> row_fixed(static_cast<size_t>(nrows), false);
    for (int r = 0; r < nrows; ++r) {
      GridTrack tr;
      if (r < static_cast<int>(row_tracks.size())) tr = row_tracks[static_cast<size_t>(r)];
      else tr = st.grid_auto_rows;
      if (tr.kind == GridTrack::Kind::Fixed) {
        row_h[static_cast<size_t>(r)] = std::max(0, static_cast<int>(std::lround(tr.value)));
        row_fixed[static_cast<size_t>(r)] = true;
      } else if (tr.kind == GridTrack::Kind::Percent && grid_hint_h >= 0) {
        row_h[static_cast<size_t>(r)] = std::max(0, static_cast<int>(std::lround(tr.value * grid_hint_h / 100.0)));
        row_fixed[static_cast<size_t>(r)] = true;
      } else if (tr.kind == GridTrack::Kind::Fraction) {
        row_fr[static_cast<size_t>(r)] = std::max(0.0, tr.value);
      }
    }
    for (size_t i = 0; i < items.size(); ++i) {
      const GridPlace& pl = places[i];
      if (pl.row_span == 1 && pl.row < nrows && !row_fixed[static_cast<size_t>(pl.row)]) {
        row_h[static_cast<size_t>(pl.row)] = std::max(row_h[static_cast<size_t>(pl.row)], boxes[i].natural_h);
      }
    }
    for (int r = 0; r < nrows; ++r) {
      if (r < static_cast<int>(row_tracks.size()) && row_tracks[static_cast<size_t>(r)].kind == GridTrack::Kind::FitContent) {
        const int cap = std::max(1, static_cast<int>(std::lround(row_tracks[static_cast<size_t>(r)].value)));
        row_h[static_cast<size_t>(r)] = std::min(row_h[static_cast<size_t>(r)], cap);
      }
    }
    for (size_t i = 0; i < items.size(); ++i) {
      const GridPlace& pl = places[i];
      if (pl.row_span <= 1) continue;
      int have = row_gap * (pl.row_span - 1);
      for (int r = pl.row; r < pl.row + pl.row_span && r < nrows; ++r) have += row_h[static_cast<size_t>(r)];
      if (boxes[i].natural_h > have) {
        int target = std::min(nrows - 1, pl.row + pl.row_span - 1);
        row_h[static_cast<size_t>(target)] += boxes[i].natural_h - have;
      }
    }
    double row_fr_sum = 0;
    for (double f : row_fr) row_fr_sum += f;
    if (row_fr_sum > 0 && grid_hint_h >= 0) {
      int non_fr = row_gap * (nrows - 1);
      for (int r = 0; r < nrows; ++r) {
        if (row_fr[static_cast<size_t>(r)] <= 0) non_fr += row_h[static_cast<size_t>(r)];
      }
      const int avail = grid_hint_h - non_fr;
      if (avail > 0) {
        for (int r = 0; r < nrows; ++r) {
          if (row_fr[static_cast<size_t>(r)] > 0) {
            row_h[static_cast<size_t>(r)] = std::max(row_h[static_cast<size_t>(r)], static_cast<int>(std::floor(avail * row_fr[static_cast<size_t>(r)] / row_fr_sum)));
          }
        }
      }
    }
    auto row_y = [&](int r) {
      int y = 0;
      for (int k = 0; k < r && k < nrows; ++k) y += row_h[static_cast<size_t>(k)] + row_gap;
      return y;
    };
    auto span_height = [&](int r, int span) {
      int h = 0;
      for (int k = r; k < r + span && k < nrows; ++k) h += row_h[static_cast<size_t>(k)];
      return h + row_gap * (std::min(span, nrows - r) > 0 ? std::min(span, nrows - r) - 1 : 0);
    };
    const int total_h = span_height(0, nrows);
    if (total_h <= 0) {
      render_abs_children_of(n, st, content_w, 0, depth);
      return result;
    }
    std::vector<PageLine> grid_lines(static_cast<size_t>(total_h));
    for (size_t i = 0; i < items.size(); ++i) {
      const ComputedStyle& cs = items[i].cs;
      const GridPlace& pl = places[i];
      const int area_h = span_height(pl.row, pl.row_span);
      SelfAlign vs = SelfAlign::Stretch;
      if (cs.align_self != SelfAlign::Auto) vs = cs.align_self;
      else {
        switch (st.align_items) {
          case AlignItems::Stretch: vs = SelfAlign::Stretch; break;
          case AlignItems::FlexStart: vs = SelfAlign::FlexStart; break;
          case AlignItems::FlexEnd: vs = SelfAlign::FlexEnd; break;
          case AlignItems::Center: vs = SelfAlign::Center; break;
          case AlignItems::Baseline: vs = SelfAlign::Baseline; break;
        }
      }
      std::vector<PageLine> ln;
      if (vs == SelfAlign::Stretch && cs.height < 0) {
        ln = frame_box(cs, boxes[i].raw, boxes[i].cw, area_h);
      } else {
        ln = frame_box(cs, boxes[i].raw, boxes[i].cw, -1);
      }
      int y_off = 0;
      if (vs == SelfAlign::Center) y_off = std::max(0, (area_h - static_cast<int>(ln.size())) / 2);
      else if (vs == SelfAlign::FlexEnd) y_off = std::max(0, area_h - static_cast<int>(ln.size()));
      const int x = col_x(pl.col) + boxes[i].x_off;
      const int y = row_y(pl.row) + y_off;
      place_lines_at(grid_lines, ln, x, y, content_w);
      if (items[i].node != nullptr && style_is_scroll_container(cs)) {
        const int item_x = scope_x_off() + x;
        const int item_y = scope_base_y() + y;
        update_scroll_box_position(items[i].node, item_x, item_y,
                                   boxes[i].outer_w, static_cast<int>(ln.size()));
        const int frame_l = (cs.border_left.visible() ? 1 : 0) + std::max(0, cs.padding_left);
        const int frame_t = (cs.border_top.visible() ? 1 : 0) + std::max(0, cs.padding_top);
        translate_item_boxes(grid_box_start[i], items[i].node, item_x + frame_l, item_y + frame_t);
      }
    }
    render_abs_children_of(n, st, content_w, total_h, depth);
    return grid_lines;
  }

  // ----------------------------------------------------------- svg & media
  static double svg_attr_px(const std::string* raw) {
    if (raw == nullptr) return 0.0;
    std::string s = to_lower(trim_view(*raw));
    double scale = 1.0;
    if (s.size() > 2 && s.compare(s.size() - 2, 2, "px") == 0) {
      s.erase(s.size() - 2);
    } else if (s.size() > 2 && s.compare(s.size() - 2, 2, "pt") == 0) {
      s.erase(s.size() - 2);
      scale = 96.0 / 72.0;
    } else if (s.size() > 2 && s.compare(s.size() - 2, 2, "em") == 0) {
      s.erase(s.size() - 2);
      scale = 16.0;
    } else if (!s.empty() && s.back() == '%') {
      return 0.0;
    }
    double v = 0.0;
    if (s.empty() || !detail::parse_css_number(s, v)) return 0.0;
    return v > 0.0 ? v * scale : 0.0;
  }

  static bool svg_viewbox_ratio(const Node* el, double& ratio_w, double& ratio_h) {
    const std::string* vb = el != nullptr ? el->attr("viewBox") : nullptr;
    if (vb == nullptr && el != nullptr) vb = el->attr("viewbox");
    if (vb == nullptr) return false;
    SvgPathReader rd{*vb, 0};
    double x = 0.0, y = 0.0, w = 0.0, h = 0.0;
    if (!rd.read_number(x) || !rd.read_number(y) || !rd.read_number(w) || !rd.read_number(h)) return false;
    if (!(w > 0.0) || !(h > 0.0)) return false;
    ratio_w = w;
    ratio_h = h;
    return true;
  }

  static void parse_svg_art_grid(const std::string& art, std::vector<std::vector<std::string>>& grid, int& grid_w) {
    grid.clear();
    grid_w = 0;
    size_t i = 0;
    while (i < art.size()) {
      size_t e = i;
      while (e < art.size() && art[e] != '\n') ++e;
      std::vector<std::string> row;
      size_t p = i;
      while (p < e) {
        const size_t s0 = p;
        const char32_t cp = term::next_cp(art, p);
        if (p > e) p = e;
        if (term::char_width(cp) == 0 && !row.empty()) {
          row.back().append(art.substr(s0, p - s0));
        } else {
          row.push_back(art.substr(s0, p - s0));
        }
      }
      grid_w = std::max(grid_w, static_cast<int>(row.size()));
      grid.push_back(std::move(row));
      if (e >= art.size()) break;
      i = e + 1;
    }
    for (auto& row : grid) {
      while (static_cast<int>(row.size()) < grid_w) row.emplace_back(" ");
    }
  }

  // Renders an inline <svg> as text-symbol art. Without an explicit CSS or
  // attribute box it keeps the legacy max-width rendering; with a box it uses
  // object-fit/object-position and aspect-ratio like other replaced elements.
  void render_svg(const Node* el, const ComputedStyle& st, const Flow& flow) {
    flush();
    const int cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
    const int cell_h = std::max(1, cell_px_.h > 0 ? cell_px_.h : 18);
    double vb_ar_w = 0.0, vb_ar_h = 0.0;
    const bool have_vb = svg_viewbox_ratio(el, vb_ar_w, vb_ar_h);
    const double vb_ar = have_vb ? vb_ar_w / vb_ar_h : 2.0;
    const double attr_w = svg_attr_px(el != nullptr ? el->attr("width") : nullptr);
    const double attr_h = svg_attr_px(el != nullptr ? el->attr("height") : nullptr);
    double ar = vb_ar;
    if (attr_w > 0.0 && attr_h > 0.0) ar = attr_w / attr_h;
    else if (!have_vb && attr_w <= 0.0 && attr_h <= 0.0) ar = 2.0;
    double nat_w = 0.0, nat_h = 0.0;
    if (attr_w > 0.0) nat_w = attr_w;
    if (attr_h > 0.0) nat_h = attr_h;
    if (nat_w <= 0.0 && nat_h <= 0.0) {
      if (have_vb) {
        nat_w = 300.0;
        nat_h = 300.0 / ar;
      } else {
        nat_w = 300.0;
        nat_h = 150.0;
      }
    } else if (nat_w <= 0.0) {
      nat_w = nat_h * ar;
    } else if (nat_h <= 0.0) {
      nat_h = nat_w / ar;
    }
    if (!(ar > 0.0) || !std::isfinite(ar)) ar = 2.0;

    int box_cols = 0, box_rows = 0;
    if (st.width >= 0) box_cols = std::max(1, st.width);
    if (st.height >= 0) box_rows = std::max(1, st.height);
    if (box_cols <= 0 && attr_w > 0.0) box_cols = std::max(1, static_cast<int>(std::ceil(attr_w / cell_w)));
    if (box_rows <= 0 && attr_h > 0.0) box_rows = std::max(1, static_cast<int>(std::ceil(attr_h / cell_h)));
    const bool boxed = box_cols > 0 || box_rows > 0;
    if (!boxed) {
      const int cols = std::clamp(std::min(60, flow.avail), 8, 60);
      const std::string art = svg::render_html(*el, cols);
      if (art.empty()) return;
      size_t i = 0;
      while (i < art.size()) {
        size_t e = i;
        while (e < art.size() && art[e] != '\n') ++e;
        PageLine line;
        if (e > i) {
          PageRun r;
          r.text = art.substr(i, e - i);
          line.runs.push_back(std::move(r));
        }
        out_->push_back(std::move(line));
        if (e >= art.size()) break;
        i = e + 1;
      }
      return;
    }
    const double box_ar = st.aspect_w > 0 && st.aspect_h > 0
                              ? static_cast<double>(st.aspect_w) / static_cast<double>(st.aspect_h)
                              : ar;
    if (box_cols > 0 && box_rows <= 0) {
      box_rows = std::max(1, static_cast<int>(std::lround(static_cast<double>(box_cols) * cell_w / (box_ar * cell_h))));
    } else if (box_rows > 0 && box_cols <= 0) {
      box_cols = std::max(1, static_cast<int>(std::lround(static_cast<double>(box_rows) * cell_h * box_ar / cell_w)));
    }
    const int avail = std::max(1, flow.avail);
    if (box_cols > avail) {
      const double s = static_cast<double>(avail) / static_cast<double>(box_cols);
      box_cols = avail;
      box_rows = std::max(1, static_cast<int>(std::lround(static_cast<double>(box_rows) * s)));
    }
    box_cols = std::max(1, box_cols);
    box_rows = std::max(1, box_rows);
    const double nat_cols = std::max(1.0, std::ceil(nat_w / cell_w));
    const double nat_rows = std::max(1.0, std::ceil(nat_h / cell_h));
    double content_cols_f = box_cols;
    double content_rows_f = box_rows;
    switch (st.object_fit) {
      case ObjectFit::Fill:
        break;
      case ObjectFit::Contain: {
        const double s = std::min(static_cast<double>(box_cols) / nat_cols,
                                  static_cast<double>(box_rows) / nat_rows);
        content_cols_f = nat_cols * s;
        content_rows_f = nat_rows * s;
        break;
      }
      case ObjectFit::Cover: {
        const double s = std::max(static_cast<double>(box_cols) / nat_cols,
                                  static_cast<double>(box_rows) / nat_rows);
        content_cols_f = nat_cols * s;
        content_rows_f = nat_rows * s;
        break;
      }
      case ObjectFit::None:
        content_cols_f = nat_cols;
        content_rows_f = nat_rows;
        break;
      case ObjectFit::ScaleDown: {
        const double s = std::min(1.0, std::min(static_cast<double>(box_cols) / nat_cols,
                                                static_cast<double>(box_rows) / nat_rows));
        content_cols_f = nat_cols * s;
        content_rows_f = nat_rows * s;
        break;
      }
    }
    const int content_cols = std::clamp(static_cast<int>(std::lround(content_cols_f)), 1, 2000);
    const int content_rows = std::clamp(static_cast<int>(std::lround(content_rows_f)), 1, 2000);
    const int render_cols = std::clamp(std::max(content_cols, box_cols), 8, 120);
    const std::string art = svg::render_html(*el, render_cols);
    if (art.empty()) return;
    std::vector<std::vector<std::string>> src;
    int src_w = 0;
    parse_svg_art_grid(art, src, src_w);
    const int src_h = static_cast<int>(src.size());
    if (src_w <= 0 || src_h <= 0) return;
    auto sample = [&](int tx, int ty) -> const std::string& {
      static const std::string blank = " ";
      const int sx = std::clamp(tx * src_w / content_cols, 0, src_w - 1);
      const int sy = std::clamp(ty * src_h / content_rows, 0, src_h - 1);
      if (sy < 0 || sy >= static_cast<int>(src.size())) return blank;
      if (sx < 0 || sx >= static_cast<int>(src[static_cast<size_t>(sy)].size())) return blank;
      return src[static_cast<size_t>(sy)][static_cast<size_t>(sx)];
    };
    const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
    const int vw_px = width_ * 8;
    const int vh_px = viewport_rows_ * 16;
    auto axis_offset_px = [&](const ObjectPositionAxis& ax, double box_px) {
      double v = 0.0;
      if (ax.has_offset && !ax.offset.empty()) {
        if (const auto px = detail::eval_length_px(ax.offset, em_px, box_px, vw_px, vh_px)) v = *px;
      }
      if (ax.subtract) v = -v;
      return v;
    };
    const double box_px_w = static_cast<double>(box_cols) * cell_w;
    const double box_px_h = static_cast<double>(box_rows) * cell_h;
    const double off_x_cells =
        st.object_position.x.anchor * static_cast<double>(box_cols - content_cols) +
        axis_offset_px(st.object_position.x, box_px_w) / static_cast<double>(cell_w);
    const double off_y_cells =
        st.object_position.y.anchor * static_cast<double>(box_rows - content_rows) +
        axis_offset_px(st.object_position.y, box_px_h) / static_cast<double>(cell_h);
    const int off_x = static_cast<int>(std::clamp(std::llround(off_x_cells), -1000000LL, 1000000LL));
    const int off_y = static_cast<int>(std::clamp(std::llround(off_y_cells), -1000000LL, 1000000LL));
    std::vector<std::string> box(static_cast<size_t>(box_rows) * static_cast<size_t>(box_cols), " ");
    for (int ty = 0; ty < content_rows; ++ty) {
      const int by = off_y + ty;
      if (by < 0 || by >= box_rows) continue;
      for (int tx = 0; tx < content_cols; ++tx) {
        const int bx = off_x + tx;
        if (bx < 0 || bx >= box_cols) continue;
        box[static_cast<size_t>(by) * static_cast<size_t>(box_cols) + static_cast<size_t>(bx)] = sample(tx, ty);
      }
    }
    int align_off = 0;
    if (flow.align == TextAlign::Center) align_off = std::max(0, (flow.avail - box_cols) / 2);
    else if (flow.align == TextAlign::Right) align_off = std::max(0, flow.avail - box_cols);
    const int pad_cols = flow.base + align_off;
    for (int y = 0; y < box_rows; ++y) {
      PageLine line;
      if (pad_cols > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(pad_cols), ' ');
        pad.style.bg = flow.bg;
        line.runs.push_back(std::move(pad));
      }
      std::string text;
      for (int x = 0; x < box_cols; ++x) text += box[static_cast<size_t>(y) * static_cast<size_t>(box_cols) + static_cast<size_t>(x)];
      PageRun r;
      r.text = std::move(text);
      line.runs.push_back(std::move(r));
      out_->push_back(std::move(line));
    }
  }

  // Draws character art for an image as a block at the current flow position,
  // honouring the flow's text alignment (e.g. inside <center>).
  void render_image_art(const image::Image& img, const ComputedStyle& st, int disp_w = 0, int disp_h = 0,
                        bool allow_inline = false) {
    const Flow f = cur_flow_;
    if (img.width <= 0 || img.height <= 0) return;
    const int cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
    const int cell_h = std::max(1, cell_px_.h > 0 ? cell_px_.h : 18);
    const double iw = static_cast<double>(img.width);
    const double ih = static_cast<double>(img.height);
    const double box_w = disp_w > 0 ? static_cast<double>(disp_w) : iw;
    const double box_h = disp_h > 0 ? static_cast<double>(disp_h) : ih;
    double content_w = box_w;
    double content_h = box_h;
    switch (st.object_fit) {
      case ObjectFit::Fill:
        break;
      case ObjectFit::Contain: {
        const double s = std::min(box_w / iw, box_h / ih);
        content_w = iw * s;
        content_h = ih * s;
        break;
      }
      case ObjectFit::Cover: {
        const double s = std::max(box_w / iw, box_h / ih);
        content_w = iw * s;
        content_h = ih * s;
        break;
      }
      case ObjectFit::None:
        content_w = iw;
        content_h = ih;
        break;
      case ObjectFit::ScaleDown: {
        const double s = std::min(1.0, std::min(box_w / iw, box_h / ih));
        content_w = iw * s;
        content_h = ih * s;
        break;
      }
    }
    if (!(content_w > 0.0) || !(content_h > 0.0)) return;
    // object-position: align the content box inside the object box, then add
    // any length/percentage offset (percentages resolve against the box size).
    const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
    const int vw_px = width_ * 8;
    const int vh_px = viewport_rows_ * 16;
    auto axis_offset = [&](const ObjectPositionAxis& ax, double box_px) {
      double v = 0.0;
      if (ax.has_offset && !ax.offset.empty()) {
        if (const auto px = detail::eval_length_px(ax.offset, em_px, box_px, vw_px, vh_px)) v = *px;
      }
      if (ax.subtract) v = -v;
      return v;
    };
    const double off_x_px =
        st.object_position.x.anchor * (box_w - content_w) + axis_offset(st.object_position.x, box_w);
    const double off_y_px =
        st.object_position.y.anchor * (box_h - content_h) + axis_offset(st.object_position.y, box_h);
    auto cell_count = [](double px, int cell) {
      return std::max(1, static_cast<int>(std::ceil(px / static_cast<double>(cell))));
    };
    const int raw_box_cols = cell_count(box_w, cell_w);
    const int raw_box_rows = cell_count(box_h, cell_h);
    const int avail = std::max(1, f.avail);
    const double fit_scale = std::min(1.0, static_cast<double>(avail) / static_cast<double>(raw_box_cols));
    int box_cols = std::max(1, static_cast<int>(std::lround(static_cast<double>(raw_box_cols) * fit_scale)));
    if (box_cols > avail) box_cols = avail;
    const int box_rows = std::max(1, static_cast<int>(std::lround(static_cast<double>(raw_box_rows) * fit_scale)));
    const int raw_content_cols = cell_count(content_w, cell_w);
    const int raw_content_rows = cell_count(content_h, cell_h);
    const int content_cols =
        std::max(1, static_cast<int>(std::lround(static_cast<double>(raw_content_cols) * fit_scale)));
    const int content_rows =
        std::max(1, static_cast<int>(std::lround(static_cast<double>(raw_content_rows) * fit_scale)));
    auto cell_offset = [](double cells) {
      if (!std::isfinite(cells)) return 0;
      return static_cast<int>(std::clamp(std::llround(cells), -1000000LL, 1000000LL));
    };
    const int off_x = cell_offset(off_x_px * fit_scale / static_cast<double>(cell_w));
    const int off_y = cell_offset(off_y_px * fit_scale / static_cast<double>(cell_h));
    image::ArtSpec spec;
    spec.max_cols = content_cols;
    spec.cell_w = cell_w;
    spec.cell_h = cell_h;
    spec.disp_w = content_cols * cell_w;
    spec.disp_h = content_rows * cell_h;
    const image::Art content = image::render_ascii(img, spec);
    if (content.empty()) return;
    image::Art art;
    art.cols = box_cols;
    art.rows = box_rows;
    art.cells.assign(static_cast<size_t>(box_cols) * static_cast<size_t>(box_rows), image::ArtCell{});
    for (int y = 0; y < content.rows; ++y) {
      const int ty = off_y + y;
      if (ty < 0 || ty >= box_rows) continue;
      for (int x = 0; x < content.cols; ++x) {
        const int tx = off_x + x;
        if (tx < 0 || tx >= box_cols) continue;
        art.cells[static_cast<size_t>(ty) * static_cast<size_t>(box_cols) + static_cast<size_t>(tx)] =
            content.at(x, y);
      }
    }
    if (st.clip_path.kind != ClipPathKind::None) {
      const ClipTester ct = make_clip_tester(st, art.cols, art.rows, art.cols, art.rows);
      for (int y = 0; y < art.rows; ++y) {
        for (int x = 0; x < art.cols; ++x) {
          if (!ct.contains(static_cast<double>(x) + 0.5, static_cast<double>(y) + 0.5)) {
            art.cells[static_cast<size_t>(y) * static_cast<size_t>(art.cols) + static_cast<size_t>(x)] =
                image::ArtCell{};
          }
        }
      }
    }
    const term::Style base = run_style(st);
    if (allow_inline && art.rows == 1) {
      // A one-line image (small icons, badges) stays in the inline flow so
      // surrounding text continues on the same line.
      for (int x = 0; x < art.cols;) {
        const image::ArtCell& c0 = art.at(x, 0);
        int xe = x + 1;
        while (xe < art.cols) {
          const image::ArtCell& c1 = art.at(xe, 0);
          if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
          ++xe;
        }
        term::Style rs = base;
        if (c0.fg.v >= 0) rs.fg = paint_color(st, c0.fg, st.paint_bg);
        if (c0.bg.v >= 0) rs.bg = paint_color(st, c0.bg, st.paint_bg);
        std::string text;
        text.reserve(static_cast<size_t>(xe - x) * 3);
        for (int k = x; k < xe; ++k) term::append_utf8(text, c0.ch);
        push_atom(std::move(text), rs, -1, -1, false, false);
        x = xe;
      }
      return;
    }
    flush();
    int offset = 0;
    if (f.align == TextAlign::Center) offset = std::max(0, (f.avail - art.cols) / 2);
    else if (f.align == TextAlign::Right) offset = std::max(0, f.avail - art.cols);
    const int pad_cols = f.base + offset;
    for (int y = 0; y < art.rows; ++y) {
      PageLine line;
      if (pad_cols > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(pad_cols), ' ');
        pad.style.bg = f.bg;
        line.runs.push_back(std::move(pad));
      }
      for (int x = 0; x < art.cols;) {
        const image::ArtCell& c0 = art.at(x, y);
        int xe = x + 1;
        while (xe < art.cols) {
          const image::ArtCell& c1 = art.at(xe, y);
          if (c1.ch != c0.ch || c1.fg.v != c0.fg.v || c1.bg.v != c0.bg.v) break;
          ++xe;
        }
        PageRun run;
        run.style = base;
        if (c0.fg.v >= 0) run.style.fg = paint_color(st, c0.fg, st.paint_bg);
        if (c0.bg.v >= 0) run.style.bg = paint_color(st, c0.bg, st.paint_bg);
        run.text.reserve(static_cast<size_t>(xe - x) * 3);
        for (int k = x; k < xe; ++k) term::append_utf8(run.text, c0.ch);
        line.runs.push_back(std::move(run));
        x = xe;
      }
      out_->push_back(std::move(line));
    }
    space_after(st.margin_after);
  }

  // HTML "rules for parsing non-negative integers" for an <img> width/height
  // attribute, in CSS pixels: leading whitespace, digits, trailing junk ignored.
  // Missing, negative or non-numeric values give 0; values are capped.
  static int px_dim_attr(const Node* el, const char* name) {
    const std::string* v = el->attr(name);
    if (v == nullptr) return 0;
    size_t i = 0;
    while (i < v->size() && is_space((*v)[i])) ++i;
    int n = 0;
    bool any = false;
    while (i < v->size() && (*v)[i] >= '0' && (*v)[i] <= '9') {
      any = true;
      if (n < 100000) n = n * 10 + ((*v)[i] - '0');
      ++i;
    }
    return any ? std::min(n, 100000) : 0;
  }

  static bool block_display(Display d) {
    return d == Display::Block || d == Display::ListItem || d == Display::Table ||
           d == Display::TableCaption || d == Display::Flex || d == Display::Grid || d == Display::FlowRoot;
  }

  void render_image(const Node* el, const ComputedStyle& st) {
    const bool block = block_display(st.display);
    if (block) flush();
    struct BlockEnd {
      Engine* e;
      bool active;
      ~BlockEnd() {
        if (active) e->flush();
      }
    } block_end{this, block};
    // HTML: the width/height attributes give the display size in CSS pixels;
    // with only one of them the other follows the image's aspect ratio.
    const auto display_size = [&](const image::Image& img, int& dw, int& dh) {
      dw = px_dim_attr(el, "width");
      dh = px_dim_attr(el, "height");
      if (st.width >= 0) dw = st.width * (cell_px_.w > 0 ? cell_px_.w : 8);
      if (st.height >= 0) dh = st.height * (cell_px_.h > 0 ? cell_px_.h : 18);
      // Replaced elements use the CSS aspect-ratio when one dimension is auto;
      // otherwise preserve the image's intrinsic pixel ratio.
      const double ratio_w = st.aspect_w > 0 ? static_cast<double>(st.aspect_w) : static_cast<double>(img.width);
      const double ratio_h = st.aspect_h > 0 ? static_cast<double>(st.aspect_h) : static_cast<double>(img.height);
      if (!(ratio_w > 0.0) || !(ratio_h > 0.0)) return;
      if (dw > 0 && dh == 0) {
        dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(dw) * ratio_h / ratio_w)));
      } else if (dh > 0 && dw == 0) {
        dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(dh) * ratio_w / ratio_h)));
      }
    };
    const std::string* alt = el->attr("alt");
    // A very short image (for example a wordmark SVG shown at 1-2 terminal
    // rows) turns into an unreadable strip of luminance characters.  When the
    // author supplied alt text, show that instead of the garbled art.
    const auto alt_is_more_readable = [&](const image::Image& img, int dw, int dh) {
      if (alt == nullptr || alt->empty() || !st.visible) return false;
      const int cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
      const int cell_h = std::max(1, cell_px_.h > 0 ? cell_px_.h : 18);
      const double box_w = dw > 0 ? static_cast<double>(dw) : static_cast<double>(img.width);
      const double box_h = dh > 0 ? static_cast<double>(dh) : static_cast<double>(img.height);
      if (!(box_w > 0.0) || !(box_h > 0.0)) return false;
      int cols = std::max(1, static_cast<int>(std::ceil(box_w / static_cast<double>(cell_w))));
      int rows = std::max(1, static_cast<int>(std::ceil(box_h / static_cast<double>(cell_h))));
      const int avail = std::max(1, cur_flow_.avail);
      if (cols > avail) {
        rows = std::max(1, static_cast<int>(std::lround(static_cast<double>(rows) * avail / cols)));
        cols = avail;
      }
      return rows <= 2 && cols >= 4 && box_w / box_h >= 4.0;
    };
    if (st.visible) {
      if (const std::string* src = el->attr("src"); src != nullptr && !src->empty()) {
        const std::string_view sv = trim_view(*src);
        if (sv.size() >= 5 && iequals(sv.substr(0, 5), "data:")) {
          // A data:image/png or data:image/gif URI is decoded and drawn inline.
          if (sv.size() <= 8u * 1024u * 1024u) {
            image::Image img;
            std::string err;
            if (image::decode_image_data_uri(sv, img, err)) {
              int dw = 0, dh = 0;
              display_size(img, dw, dh);
              if (!alt_is_more_readable(img, dw, dh)) {
                render_image_art(img, st, dw, dh, !block);
                return;
              }
            }
          }
        } else if (images_ != nullptr) {
          // A remote image fetched for the document, keyed by absolute URL and
          // resolved against the document base URL (including <base href>).
          std::string resolved;
          if (const auto u = net::parse_url(sv, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
          if (!resolved.empty()) {
            const auto it = images_->find(resolved);
            if (it != images_->end() && it->second.image != nullptr && !it->second.image->empty()) {
              int dw = 0, dh = 0;
              display_size(*it->second.image, dw, dh);
              if (!alt_is_more_readable(*it->second.image, dw, dh)) {
                render_image_art(*it->second.image, st, dw, dh, !block);
                return;
              }
            }
          }
        }
      }
    }
    if (alt == nullptr || alt->empty() || !st.visible) return;
    push_atom("[" + collapse_ws(*alt) + "]", run_style(st), -1, -1, false, false);
  }

  // A video (or other media placeholder): draws the poster image when it
  // could be fetched and decoded, otherwise a compact label.
  void render_video(const Node* el, const ComputedStyle& st) {
    const bool block = block_display(st.display);
    if (block) flush();
    struct BlockEnd {
      Engine* e;
      bool active;
      ~BlockEnd() {
        if (active) e->flush();
      }
    } block_end{this, block};
    if (st.visible) {
      if (const std::string* poster = el->attr("poster"); poster != nullptr && !poster->empty()) {
        const std::string_view sv = trim_view(*poster);
        std::string resolved;
        if (sv.size() >= 5 && iequals(sv.substr(0, 5), "data:")) {
          resolved = std::string(sv);
        } else if (base_ok_) {
          if (const auto u = net::parse_url(sv, &base_obj_); u && u->is_http()) resolved = u->serialize();
        }
        if (!resolved.empty()) {
          image::Image local;
          const image::Image* img = nullptr;
          if (resolved.rfind("data:", 0) == 0) {
            std::string err;
            if (resolved.size() <= 8u * 1024u * 1024u && image::decode_image_data_uri(resolved, local, err)) img = &local;
          } else if (images_ != nullptr) {
            const auto it = images_->find(resolved);
            if (it != images_->end() && it->second.image != nullptr && !it->second.image->empty()) img = it->second.image.get();
          }
          if (img != nullptr) {
            int dw = px_dim_attr(el, "width");
            int dh = px_dim_attr(el, "height");
            if (st.width >= 0) dw = st.width * (cell_px_.w > 0 ? cell_px_.w : 8);
            if (st.height >= 0) dh = st.height * (cell_px_.h > 0 ? cell_px_.h : 18);
            const double ratio_w = st.aspect_w > 0 ? static_cast<double>(st.aspect_w) : static_cast<double>(img->width);
            const double ratio_h = st.aspect_h > 0 ? static_cast<double>(st.aspect_h) : static_cast<double>(img->height);
            if (ratio_w > 0.0 && ratio_h > 0.0) {
              if (dw > 0 && dh == 0) dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(dw) * ratio_h / ratio_w)));
              else if (dh > 0 && dw == 0) dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(dh) * ratio_w / ratio_h)));
            }
            render_image_art(*img, st, dw, dh);
            return;
          }
        }
      }
    }
    push_atom("[video]", run_style(st), -1, -1, false, false);
  }

  void render_iframe(const Node* n, const ComputedStyle& st, const Flow& flow) {
    const int cell_w = cell_px_.w > 0 ? cell_px_.w : 8;
    const int cell_h = cell_px_.h > 0 ? cell_px_.h : 18;
    const int pad_l = std::max(0, st.padding_left);
    const int pad_r = std::max(0, st.padding_right);
    const int pad_t = std::max(0, st.padding_top);
    const int pad_b = std::max(0, st.padding_bottom);
    const int bl = st.border_left.visible() ? 1 : 0;
    const int br = st.border_right.visible() ? 1 : 0;
    const int bt = st.border_top.visible() ? 1 : 0;
    const int bb = st.border_bottom.visible() ? 1 : 0;
    const int frame_h = pad_l + pad_r + bl + br;
    const int frame_v = pad_t + pad_b + bt + bb;
    int attr_w = px_dim_attr(n, "width");
    int attr_h = px_dim_attr(n, "height");
    if (attr_w <= 0) attr_w = 300;
    if (attr_h <= 0) attr_h = 150;
    int total_w = st.width >= 0 ? (st.box_sizing == BoxSizing::BorderBox ? std::max(1, st.width)
                                                                        : std::max(1, st.width + frame_h))
                                : std::max(1, (attr_w + cell_w - 1) / cell_w);
    int total_h = st.height >= 0 ? (st.box_sizing == BoxSizing::BorderBox ? std::max(1, st.height)
                                                                         : std::max(1, st.height + frame_v))
                                 : std::max(1, (attr_h + cell_h - 1) / cell_h);
    if (st.min_width > 0) total_w = std::max(total_w, st.min_width + frame_h);
    if (st.max_width >= 0) total_w = std::min(total_w, std::max(1, st.max_width + frame_h));
    if (st.min_height > 0) total_h = std::max(total_h, st.min_height + frame_v);
    if (st.max_height >= 0) total_h = std::min(total_h, std::max(1, st.max_height + frame_v));
    const int content_w = std::max(1, total_w - frame_h);
    const int content_h = std::max(1, total_h - frame_v);

    ComputedStyle place_st = st;
    place_st.width = content_w;
    place_st.height = total_h;
    place_st.box_sizing = BoxSizing::ContentBox;
    const BoxGeom g = block_geom(place_st, flow);
    const int ml = std::max(0, st.margin_left);
    const int mr = std::max(0, st.margin_right);
    int align_off = 0;
    const int need_w = total_w + ml + mr;
    if (flow.align == TextAlign::Center) align_off = std::max(0, (flow.avail - need_w) / 2);
    else if (flow.align == TextAlign::Right) align_off = std::max(0, flow.avail - need_w);
    const int left = std::max(0, g.box_left + align_off);
    // A one-row inline-level iframe stays in the surrounding line instead of
    // flushing the line and occupying block rows of its own (other inline
    // boxes behave the same in this cell-grid layout).
    const bool inline_level = (st.display == Display::Inline || st.display == Display::InlineBlock) && total_h == 1;
    int pending_cells = 0;
    if (inline_level) {
      for (const InlineItem& it : pend_) {
        if (it.kind != InlineItem::Kind::Break) pending_cells += cells_of(it.text);
      }
    } else {
      flush();
      space_before(st.margin_before);
      for (int i = 0; i < g.vertical_shift; ++i) push_blank_line();
    }
    const int origin_x = scope_x_off() + (inline_level ? flow.base + ml + pending_cells : left);
    const int origin_y = scope_base_y() + static_cast<int>(out_->size());
    const int content_x0 = origin_x + bl + pad_l;
    const int content_y0 = origin_y + bt + pad_t;

    std::string src_raw;
    if (const std::string* s = n->attr("src")) src_raw = trim_view(*s);
    if (src_raw.empty()) src_raw = "about:blank";
    std::string resolved = src_raw;
    if (const auto u = net::parse_url(trim_view(src_raw), base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();

    FrameDocumentView fv;
    bool loaded = false;
    if (st.visible && frame_resolver_ != nullptr && *frame_resolver_ && frame_depth_ < 6) {
      loaded = (*frame_resolver_)(n, resolved, content_w, content_h, fv);
    }
    RenderedPage child;
    const int child_scroll_x = loaded ? std::max(0, fv.scroll_x) : 0;
    const int child_scroll_y = loaded ? std::max(0, fv.scroll_y) : 0;
    if (loaded && fv.doc != nullptr && fv.state != nullptr) {
      const std::string child_url = fv.url.empty() ? resolved : fv.url;
      RenderedPage base = layout_document_base(*fv.doc, *fv.state, child_url, content_w, fv.images, cell_px_,
                                               fv.stylesheets, content_h, fv.node_stylesheets, frame_resolver_,
                                               frame_depth_ + 1);
      child = compose_scroll(base, child_scroll_y);
    }

    std::vector<PageLine> content(static_cast<size_t>(content_h));
    if (st.visible && loaded && !child.lines.empty()) {
      for (int r = 0; r < content_h; ++r) {
        const int idx = child_scroll_y + r;
        if (idx >= 0 && idx < static_cast<int>(child.lines.size())) content[static_cast<size_t>(r)] = child.lines[static_cast<size_t>(idx)];
      }
      if (child_scroll_x > 0) crop_lines_left(content, child_scroll_x);
      for (PageLine& ln : content) clip_line_cells(ln, content_w, false);

      std::vector<int> link_map(child.links.size(), -1);
      for (size_t i = 0; i < child.links.size(); ++i) {
        link_map[i] = static_cast<int>(page_.links.size());
        page_.links.push_back(child.links[i]);
      }
      std::vector<int> form_map(child.forms.size(), -1);
      for (size_t i = 0; i < child.forms.size(); ++i) {
        FormInfo cf = child.forms[i];
        if (cf.frame_owner == nullptr) {
          cf.frame_owner = n;
          cf.frame_form = static_cast<int>(i);
        }
        form_map[i] = static_cast<int>(page_.forms.size());
        page_.forms.push_back(std::move(cf));
      }
      std::vector<int> control_map(child.controls.size(), -1);
      for (size_t i = 0; i < child.controls.size(); ++i) {
        ControlInfo c = child.controls[i];
        if (c.frame_owner == nullptr) {
          c.frame_owner = n;
          c.frame_ctl = static_cast<int>(i);
        }
        if (c.form >= 0 && c.form < static_cast<int>(form_map.size())) c.form = form_map[static_cast<size_t>(c.form)];
        control_map[i] = static_cast<int>(page_.controls.size());
        page_.controls.push_back(std::move(c));
      }
      for (PageLine& ln : content) {
        for (PageRun& r : ln.runs) {
          if (r.link >= 0 && r.link < static_cast<int>(link_map.size())) r.link = link_map[static_cast<size_t>(r.link)];
          else if (r.link >= 0) r.link = -1;
          if (r.control >= 0 && r.control < static_cast<int>(control_map.size())) {
            r.control = control_map[static_cast<size_t>(r.control)];
          } else if (r.control >= 0) {
            r.control = -1;
          }
        }
      }
      const bool child_composed = !child.scroll_layers.empty();
      for (const BoxInfo& cb : child.boxes) {
        BoxInfo nb = cb;
        nb.x = content_x0 + cb.x - child_scroll_x;
        nb.y = content_y0 + cb.y - (child_composed ? 0 : child_scroll_y);
        const int l = std::max(nb.x, content_x0);
        const int t = std::max(nb.y, content_y0);
        const int r = std::min(nb.x + nb.width, content_x0 + content_w);
        const int b = std::min(nb.y + nb.height, content_y0 + content_h);
        if (r <= l || b <= t) continue;
        nb.x = l;
        nb.y = t;
        nb.width = r - l;
        nb.height = b - t;
        page_.boxes.push_back(nb);
      }
      for (const FrameInfo& cf : child.frames) {
        FrameInfo nf = cf;
        nf.x = content_x0 + cf.x - child_scroll_x;
        nf.y = content_y0 + cf.y - (child_composed ? 0 : child_scroll_y);
        const int l = std::max(nf.x, content_x0);
        const int t = std::max(nf.y, content_y0);
        const int r = std::min(nf.x + nf.width, content_x0 + content_w);
        const int b = std::min(nf.y + nf.height, content_y0 + content_h);
        if (r <= l || b <= t) continue;
        nf.x = l;
        nf.y = t;
        nf.width = r - l;
        nf.height = b - t;
        page_.frames.push_back(nf);
      }
      FrameInfo f;
      f.owner = n;
      f.src = resolved;
      f.x = content_x0;
      f.y = content_y0;
      f.width = content_w;
      f.height = content_h;
      f.scroll_x = child_scroll_x;
      f.scroll_y = child_scroll_y;
      f.content_width = std::max(content_w, child.content_width);
      f.content_height = std::max(content_h, static_cast<int>(child.lines.size()));
      f.loaded = true;
      page_.frames.push_back(f);
    } else if (st.visible && loaded) {
      FrameInfo f;
      f.owner = n;
      f.src = resolved;
      f.x = content_x0;
      f.y = content_y0;
      f.width = content_w;
      f.height = content_h;
      f.scroll_x = child_scroll_x;
      f.scroll_y = child_scroll_y;
      f.content_width = content_w;
      f.content_height = content_h;
      f.loaded = false;
      page_.frames.push_back(f);
    }

    std::vector<PageLine> boxed = frame_box(st, std::move(content), content_w, total_h);
    if (static_cast<int>(boxed.size()) < total_h) boxed.resize(static_cast<size_t>(total_h));
    else if (static_cast<int>(boxed.size()) > total_h) boxed.resize(static_cast<size_t>(total_h));
    const int box_w = transform_total_width(st, content_w);
    const int box_h = static_cast<int>(boxed.size());
    if (n != nullptr) {
      add_box_info(n, origin_x, origin_y, box_w, box_h, 0, 0, box_w, box_h, false, false, &st);
    }
    if (inline_level && box_h <= 1) {
      term::Style gap_style;
      gap_style.bg = flow.bg;
      if (ml > 0) push_atom(std::string(static_cast<size_t>(ml), ' '), gap_style, -1, -1, false, false);
      if (box_h == 1 && !boxed[0].runs.empty()) {
        for (const PageRun& r : boxed[0].runs) {
          push_atom(r.text, r.style, r.link, r.control, r.widget, r.field_text, r.caret, r.text_shadows, r.node);
        }
        const int used = line_cells_used(boxed[0]);
        if (used < total_w) push_atom(std::string(static_cast<size_t>(total_w - used), ' '), gap_style, -1, -1, false, false);
      } else {
        push_atom(std::string(static_cast<size_t>(total_w), ' '), gap_style, -1, -1, false, false);
      }
      if (mr > 0) push_atom(std::string(static_cast<size_t>(mr), ' '), gap_style, -1, -1, false, false);
      return;
    }
    append_shifted_lines(std::move(boxed), left, true, flow.bg);
    space_after(st.margin_after);
  }

  void render_hr(const ComputedStyle& st, const Flow& flow) {
    int n = std::max(4, std::min(flow.avail, 200));
    if (st.width >= 0) n = std::clamp(st.width, 1, std::max(1, flow.avail));
    int off = 0;
    if (st.align == TextAlign::Center) off = std::max(0, (flow.avail - n) / 2);
    else if (st.align == TextAlign::Right) off = std::max(0, flow.avail - n);
    PageRun r;
    r.style = run_style(st);
    for (int i = 0; i < n; ++i) r.text += "\xE2\x94\x80";  // U+2500
    PageLine line;
    const int pad_n = flow.base + off;
    if (pad_n > 0) {
      PageRun pad;
      pad.text.assign(static_cast<size_t>(pad_n), ' ');
      pad.style.bg = flow.bg;
      line.runs.push_back(std::move(pad));
    }
    line.runs.push_back(std::move(r));
    out_->push_back(std::move(line));
  }

  // --------------------------------------------------------- form controls
  // Splits fitted (exact cell width) at cell offsets [from, to).
  static std::string cell_slice(std::string_view fitted, int from, int to) {
    std::string out;
    int w = 0;
    size_t i = 0;
    while (i < fitted.size()) {
      const size_t start = i;
      const char32_t cp = term::next_cp(fitted, i);
      const int cw = std::max(1, term::char_width(cp));
      if (w >= from && w + cw <= to) out.append(fitted.substr(start, i - start));
      w += cw;
      if (w >= to) break;
    }
    while (cells_of(out) < to - from) out.push_back(' ');
    return out;
  }

  // Number of display cells in the first n bytes of utf8.
  static int prefix_cells(std::string_view utf8, size_t n) {
    n = std::min(n, utf8.size());
    int w = 0;
    size_t i = 0;
    while (i < n) {
      const char32_t cp = term::next_cp(utf8, i);
      const int cw = term::char_width(cp);
      if (cw > 0) w += cw;
    }
    return w;
  }

  // Emits the editable part of a text control as atoms, splitting at the
  // caret when focused so the caret cell becomes its own reversed run.
  void emit_field_run(int control, std::string_view shown, size_t caret_cells, bool focused, const term::Style& rs,
                      int min_cells) {
    const int want = std::max(min_cells, cells_of(shown));
    const std::string fitted = fit_cells(shown, want);
    if (!focused) {
      push_atom(fitted, rs, -1, control, true, true);
      return;
    }
    const int cc = std::clamp(static_cast<int>(caret_cells), 0, want);
    const std::string pre = cc > 0 ? cell_slice(fitted, 0, cc) : std::string();
    const std::string mid = cell_slice(fitted, cc, cc + 1);
    const std::string post = cc + 1 < want ? cell_slice(fitted, cc + 1, want) : std::string();
    if (!pre.empty()) push_atom(pre, rs, -1, control, true, true);
    push_atom(mid, rs, -1, control, true, true, true);
    if (!post.empty()) push_atom(post, rs, -1, control, true, true);
  }

  // What a password field shows: one bullet per code point.
  static std::string password_bullets(std::string_view text) {
    std::string bullets;
    size_t i = 0;
    while (i < text.size()) {
      (void)term::next_cp(text, i);
      bullets += "\xE2\x80\xA2";  // U+2022 bullet
    }
    return bullets;
  }

  void render_select(const Node* el, const ComputedStyle& st) {
    ControlInfo c;
    c.kind = ControlInfo::Kind::Select;
    if (const std::string* n = el->attr("name")) c.name = *n;
    c.disabled = el->has_attr("disabled");
    c.form = cur_form_;
    int selected = 0;
    int opt_index = 0;
    std::vector<const Node*> option_nodes;
    auto add_option = [&](const Node* opt) {
      if (!opt->is_html("option")) return;
      option_nodes.push_back(opt);
      std::string label;
      if (const std::string* l = opt->attr("label"); l != nullptr && !l->empty()) label = collapse_ws(*l);
      else label = collapse_ws(text_content(opt));
      std::string value = label;
      if (const std::string* v = opt->attr("value")) value = *v;
      c.options.push_back(std::move(label));
      c.option_values.push_back(std::move(value));
      if (opt->has_attr("selected")) selected = opt_index;
      ++opt_index;
    };
    for (const auto& child : el->children) {
      if (!child->is_element() || child->ns != Namespace::Html) continue;
      if (child->name == "option") add_option(child.get());
      else if (child->name == "optgroup") {
        for (const auto& oc : child->children) {
          if (oc->is_element() && oc->ns == Namespace::Html) add_option(oc.get());
        }
      }
    }
    c.default_selected = selected;
    PageState::Value def;
    def.selected = selected;
    const int idx = add_control(std::move(c), def);
    record_control(el, idx);
    if (idx >= 0) {
      for (size_t oi = 0; oi < option_nodes.size(); ++oi) {
        option_select_[option_nodes[oi]] = {idx, static_cast<int>(oi)};
      }
    }
    if (idx < 0 || !st.visible) return;
    const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
    const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
    std::string label = cc.options.empty()
                            ? std::string(8, ' ')
                            : cc.options[static_cast<size_t>(std::clamp(v.selected, 0, static_cast<int>(cc.options.size()) - 1))];
    push_atom("[ " + label + " \xE2\x96\xBE ]", run_style(st), -1, idx, true, false);
  }

  static std::string button_label(const Node* el) {
    std::string label = collapse_ws(text_content(el));
    if (label.empty()) {
      if (const std::string* a = el->attr("aria-label")) label = collapse_ws(*a);
    }
    if (label.empty()) {
      if (const std::string* v = el->attr("value")) label = collapse_ws(*v);
    }
    if (label.empty()) {
      const std::string* type = el->attr("type");
      const std::string ty = type != nullptr ? to_lower(trim_view(*type)) : std::string("submit");
      label = ty == "reset" ? "Reset" : "Submit";
    }
    return label;
  }

  void render_button(const Node* el, const ComputedStyle& st) {
    ControlInfo c;
    const std::string* type = el->attr("type");
    const std::string ty = type != nullptr ? to_lower(trim_view(*type)) : std::string("submit");
    if (ty == "reset") c.kind = ControlInfo::Kind::Reset;
    else if (ty == "button") c.kind = ControlInfo::Kind::Button;
    else c.kind = ControlInfo::Kind::Submit;
    if (const std::string* n = el->attr("name")) c.name = *n;
    const std::string label = button_label(el);
    c.value = label;
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    const int idx = add_control(std::move(c), PageState::Value{});
    record_control(el, idx);
    if (idx < 0 || !st.visible) return;
    push_atom("[ " + label + " ]", run_style(st), -1, idx, true, false);
  }

  void render_textarea(const Node* el, const ComputedStyle& st, const Flow& parent_flow) {
    ControlInfo c;
    c.kind = ControlInfo::Kind::Textarea;
    if (const std::string* n = el->attr("name")) c.name = *n;
    if (const std::string* p = el->attr("placeholder")) c.placeholder = collapse_ws(*p);
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    std::string text;
    for (const auto& child : el->children) {
      if (child->type == NodeType::Text) text += child->text;
    }
    // HTML ignores a single leading newline in a textarea's content.
    if (!text.empty() && text[0] == '\n') text.erase(0, 1);
    c.default_text = text;
    PageState::Value def;
    def.text = text;
    def.caret = text.size();
    const int idx = add_control(std::move(c), def);
    record_control(el, idx);
    if (idx < 0) return;
    flush();
    space_before(st.margin_before);
    const Flow cf = child_flow(parent_flow, st);
    if (st.visible) {
      const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
      const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
      const term::Style rs = run_style(st);
      const bool focused = state_.focus == idx;
      const bool showing_placeholder = v.text.empty() && !focused && !cc.placeholder.empty();
      const std::string shown = showing_placeholder ? cc.placeholder : v.text;
      const term::Style field_rs = showing_placeholder ? run_style(pseudo_style(*el, st, PseudoElement::Placeholder)) : rs;
      const size_t caret = std::min(v.caret, v.text.size());
      // HTML: cols/rows set the visible character box (defaults 20 x 2).
      const int cols = dim_attr(el, "cols", kFieldDefaultCells, 1, 200);
      const int rows = dim_attr(el, "rows", 2, 1, 200);
      const int inner = std::max(1, std::min(cols, cf.avail - 4));
      page_.controls[static_cast<size_t>(idx)].field_cols = inner;
      page_.controls[static_cast<size_t>(idx)].field_rows = rows;
      int emitted = 0;
      size_t start = 0;
      for (;;) {
        const size_t nl = shown.find('\n', start);
        const std::string seg = shown.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        PageLine line;
        if (cf.base > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(cf.base), ' ');
          pad.style.bg = cf.bg;
          line.runs.push_back(std::move(pad));
        }
        PageRun a;
        a.text = "[ ";
        a.style = rs;
        a.control = idx;
        a.widget = true;
        line.runs.push_back(a);
        std::string ftext = seg;
        while (cells_of(ftext) < inner) ftext.push_back(' ');
        const bool caret_here = focused && caret >= start && caret <= start + seg.size();
        if (caret_here) {
          const int rel_cells = prefix_cells(seg, caret - start);
          const int total = cells_of(ftext);
          if (rel_cells > 0) {
            PageRun f;
            f.text = cell_slice(ftext, 0, rel_cells);
            f.style = rs;
            f.control = idx;
            f.widget = true;
            f.field_text = true;
            line.runs.push_back(f);
          }
          PageRun cur_run;
          cur_run.text = cell_slice(ftext, rel_cells, rel_cells + 1);
          cur_run.style = rs;
          cur_run.control = idx;
          cur_run.widget = true;
          cur_run.field_text = true;
          cur_run.caret = true;
          line.runs.push_back(cur_run);
          if (rel_cells + 1 < total) {
            PageRun f;
            f.text = cell_slice(ftext, rel_cells + 1, total);
            f.style = rs;
            f.control = idx;
            f.widget = true;
            f.field_text = true;
            line.runs.push_back(f);
          }
        } else {
          PageRun f;
          f.text = ftext.empty() ? std::string(static_cast<size_t>(inner), ' ') : ftext;
          f.style = field_rs;
          f.control = idx;
          f.widget = true;
          f.field_text = true;
          line.runs.push_back(f);
        }
        PageRun b;
        b.text = " ]";
        b.style = rs;
        b.control = idx;
        b.widget = true;
        line.runs.push_back(b);
        out_->push_back(std::move(line));
        ++emitted;
        if (nl == std::string::npos) break;
        start = nl + 1;
      }
      // Pad up to the rows attribute so the box has its declared height.
      for (; emitted < rows; ++emitted) {
        PageLine line;
        if (cf.base > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(cf.base), ' ');
          pad.style.bg = cf.bg;
          line.runs.push_back(std::move(pad));
        }
        PageRun a;
        a.text = "[ ";
        a.style = rs;
        a.control = idx;
        a.widget = true;
        line.runs.push_back(a);
        PageRun f;
        f.text = std::string(static_cast<size_t>(inner), ' ');
        f.style = rs;
        f.control = idx;
        f.widget = true;
        f.field_text = true;
        line.runs.push_back(f);
        PageRun b;
        b.text = " ]";
        b.style = rs;
        b.control = idx;
        b.widget = true;
        line.runs.push_back(b);
        out_->push_back(std::move(line));
      }
    }
    space_after(st.margin_after);
  }

  // HTML 1.0/2.0 <isindex>: a prompt and a single-line search field whose text
  // is submitted as the query string of the document's own URL.
  void render_isindex(const Node* el, const ComputedStyle& st, const Flow& parent_flow) {
    flush();
    space_before(st.margin_before);
    FormInfo fi;
    fi.resolved_action = base_url_;
    fi.method = "get";
    fi.raw_query = true;
    const int fidx = static_cast<int>(page_.forms.size());
    page_.forms.push_back(std::move(fi));
    ControlInfo c;
    c.kind = ControlInfo::Kind::Text;
    c.form = fidx;
    c.field_size = kFieldDefaultCells;
    PageState::Value def;
    const int idx = add_control(std::move(c), def);
    record_control(el, idx);
    const Flow cf = child_flow(parent_flow, st);
    const Flow saved = cur_flow_;
    cur_flow_ = cf;
    if (idx >= 0 && st.visible) {
      const term::Style rs = run_style(st);
      const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
      const bool focused = state_.focus == idx;
      if (const std::string* p = el->attr("prompt"); p != nullptr) {
        const std::string prompt = collapse_ws(*p);
        if (!prompt.empty()) push_text(prompt + " ", rs, -1, -1, false, false);
      }
      const size_t caret = std::min(v.caret, v.text.size());
      push_atom("[", rs, -1, idx, true, false);
      emit_field_run(idx, v.text, static_cast<size_t>(prefix_cells(v.text, caret)), focused, rs, kFieldDefaultCells);
      push_atom("]", rs, -1, idx, true, false);
    }
    flush();
    cur_flow_ = saved;
    space_after(st.margin_after);
  }

  void render_input(const Node* el, const ComputedStyle& st) {
    const std::string* type_attr = el->attr("type");
    const std::string type = type_attr != nullptr ? to_lower(trim_view(*type_attr)) : std::string("text");
    if (type == "hidden") {
      // Not drawn, but registered so form submission sends its name/value.
      ControlInfo c;
      c.kind = ControlInfo::Kind::Hidden;
      if (const std::string* n = el->attr("name")) c.name = *n;
      if (const std::string* v = el->attr("value")) {
        c.value = *v;
        c.default_text = *v;
      }
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      PageState::Value def;
      def.text = c.default_text;
      record_control(el, add_control(std::move(c), def));
      return;
    }
    if (type == "file") {
      ControlInfo c;
      c.kind = ControlInfo::Kind::Text;
      if (const std::string* n = el->attr("name")) c.name = *n;
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      c.field_size = dim_attr(el, "size", kFieldDefaultCells, 1, 200);
      const int idx = add_control(std::move(c), PageState::Value{});
      record_control(el, idx);
      if (idx < 0 || !st.visible) return;
      ComputedStyle button = pseudo_style(*el, st, PseudoElement::FileSelectorButton);
      const term::Style bs = run_style(button);
      push_atom("[ Choose File ]", bs, -1, idx, true, false);
      push_atom(" No file selected", run_style(st), -1, idx, false, false);
      return;
    }
    if (type == "checkbox" || type == "radio") {
      ControlInfo c;
      c.kind = type == "checkbox" ? ControlInfo::Kind::Checkbox : ControlInfo::Kind::Radio;
      if (const std::string* n = el->attr("name")) c.name = *n;
      if (const std::string* v = el->attr("value")) c.value = *v;
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      auto dit = state_.checked_defaults.find(el);
      if (dit == state_.checked_defaults.end()) {
        dit = state_.checked_defaults.emplace(el, el->has_attr("checked")).first;
      }
      c.default_checked = dit->second;
      PageState::Value def;
      def.checked = c.default_checked;
      const int idx = add_control(std::move(c), def);
      record_control(el, idx);
      if (idx < 0 || !st.visible) return;
      const bool checked = state_.values[static_cast<size_t>(idx)].checked;
      const std::string box = type == "checkbox" ? (checked ? "[x]" : "[ ]") : (checked ? "(\xE2\x80\xA2)" : "( )");
      push_atom(box, run_style(st), -1, idx, true, false);
      return;
    }
    if (type == "submit" || type == "reset" || type == "button" || type == "image") {
      ControlInfo c;
      c.kind = type == "reset" ? ControlInfo::Kind::Reset
               : type == "button" ? ControlInfo::Kind::Button
                                  : ControlInfo::Kind::Submit;
      if (const std::string* n = el->attr("name")) c.name = *n;
      const std::string* v = el->attr("value");
      std::string label;
      if (v != nullptr) label = collapse_ws(*v);
      else if (c.kind == ControlInfo::Kind::Reset) label = "Reset";
      else if (c.kind == ControlInfo::Kind::Submit) label = "Submit";
      c.value = label;
      c.form = cur_form_;
      c.disabled = el->has_attr("disabled");
      const int idx = add_control(std::move(c), PageState::Value{});
      record_control(el, idx);
      if (idx < 0 || !st.visible) return;
      if (label.empty() && st.has_bg_image && !st.has_mask) {
        if (const image::Image* bimg = find_bg_image(st)) {
          const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                            (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
          const int pad_v = std::max(0, st.padding_top) + std::max(0, st.padding_bottom) +
                            (st.border_top.visible() ? 1 : 0) + (st.border_bottom.visible() ? 1 : 0);
          int area_w = 0;
          if (st.width >= 0) area_w = st.width + (st.box_sizing == BoxSizing::BorderBox ? 0 : pad_h);
          if (st.min_width > 0) area_w = std::max(area_w, st.min_width);
          int area_h = 0;
          if (st.height >= 0) area_h = st.height + (st.box_sizing == BoxSizing::BorderBox ? 0 : pad_v);
          if (st.min_height > 0) area_h = std::max(area_h, st.min_height);
          std::vector<PageLine> art_lines =
              background_art_lines(st, *bimg, area_w, area_h, true, cur_link_, idx, true);
          if (!art_lines.empty()) {
            flush();
            for (PageLine& ln : art_lines) out_->push_back(std::move(ln));
            return;
          }
        }
      }
      push_atom("[ " + label + " ]", run_style(st), -1, idx, true, false);
      return;
    }
    // Everything else is a text-entry field.
    ControlInfo c;
    c.kind = type == "password" ? ControlInfo::Kind::Password : ControlInfo::Kind::Text;
    if (const std::string* n = el->attr("name")) c.name = *n;
    if (const std::string* v = el->attr("value")) c.value = *v;
    if (const std::string* p = el->attr("placeholder")) c.placeholder = *p;
    c.form = cur_form_;
    c.disabled = el->has_attr("disabled");
    c.default_text = c.value;
    c.field_size = dim_attr(el, "size", kFieldDefaultCells, 1, 200);
    PageState::Value def;
    def.text = c.value;
    def.caret = def.text.size();
    const int idx = add_control(std::move(c), def);
    record_control(el, idx);
    if (idx < 0 || !st.visible) return;
    const ControlInfo& cc = page_.controls[static_cast<size_t>(idx)];
    const PageState::Value& v = state_.values[static_cast<size_t>(idx)];
    const bool focused = state_.focus == idx;
    const term::Style rs = run_style(st);
    const size_t caret = std::min(v.caret, v.text.size());
    std::string shown;
    size_t caret_cells = 0;
    term::Style field_rs = rs;
    if (cc.kind == ControlInfo::Kind::Password) {
      shown = password_bullets(v.text);
      caret_cells = static_cast<size_t>(cells_of(password_bullets(std::string_view(v.text).substr(0, caret))));
    } else {
      if (v.text.empty() && !focused && !cc.placeholder.empty()) {
        shown = cc.placeholder;
        field_rs = run_style(pseudo_style(*el, st, PseudoElement::Placeholder));
      } else {
        shown = v.text;
      }
      caret_cells = static_cast<size_t>(prefix_cells(v.text, caret));
    }
    // The field is at least as wide as its size attribute says (default 20
    // cells), and follows an explicit CSS width when the stylesheet sets one.
    int min_cells = cc.field_size;
    if (st.width >= 0) {
      const int width_cells = st.box_sizing == BoxSizing::BorderBox ? std::max(1, st.width - 2) : st.width;
      min_cells = std::max(min_cells, width_cells);
    }
    push_atom("[", rs, -1, idx, true, false);
    emit_field_run(idx, shown, caret_cells, focused, field_rs, min_cells);
    push_atom("]", rs, -1, idx, true, false);
  }

  // ------------------------------------------------------------ list items
  static bool line_blank(const PageLine& l) {
    for (const PageRun& r : l.runs) {
      for (char c : r.text) {
        if (c != ' ') return false;
      }
    }
    return true;
  }

  static void trim_blank_edges(std::vector<PageLine>& lines) {
    while (!lines.empty() && line_blank(lines.back())) lines.pop_back();
    size_t a = 0;
    while (a < lines.size() && line_blank(lines[a])) ++a;
    if (a > 0) lines.erase(lines.begin(), lines.begin() + static_cast<std::ptrdiff_t>(a));
  }

  // Renders one list item as a hanging-indented block: the marker sits at
  // marker_col and continuation lines align past the marker.
  void render_list_item_block(const Node* li, const ComputedStyle& st, const Flow& parent_flow, int marker_col,
                              const std::string& marker, const ComputedStyle& marker_st, int depth,
                              const std::vector<PageRun>& image_runs, int image_w) {
    flush();
    const bool show_image = marker_st.visible && image_w > 0 && !image_runs.empty();
    const int mw = show_image ? image_w : cells_of(marker);
    const bool show_marker = marker_st.visible && (show_image || !marker.empty());
    const bool inside = st.list_position_inside;
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, parent_flow.avail - (marker_col - parent_flow.base) - mw);
    cf.align = (st.rtl && st.align == TextAlign::Left) ? TextAlign::Right : st.align;
    cf.align_last = st.align_last;
    cf.text_justify = st.text_justify;
    cf.rtl = st.rtl;
    cf.first_indent = st.text_indent;
    cf.nowrap = st.nowrap;
    cf.pre_space = st.pre_space;
    cf.text_wrap = st.text_wrap;
    cf.rtl = st.rtl;
    cf.bg = st.paint_bg;
    BfcCtx* bfc = scopes_.empty() ? nullptr : scopes_.back().bfc;
    scopes_.push_back(LayoutScope{bfc, scope_base_y() + static_cast<int>(out_->size()), scope_x_off() + marker_col + mw});
    std::vector<PageLine> sub = layout_subtree(li, st, cf, depth);
    scopes_.pop_back();
    apply_block_pseudos(li, st, sub);
    trim_blank_edges(sub);
    const term::Style ms = run_style(marker_st);
    auto append_marker = [&](PageLine& line) {
      if (!show_marker) return;
      if (show_image) {
        for (const PageRun& ir : image_runs) line.runs.push_back(ir);
      } else {
        PageRun mr;
        mr.text = marker;
        mr.style = ms;
        line.runs.push_back(std::move(mr));
      }
    };
    if (sub.empty()) {
      PageLine line;
      if (marker_col > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(marker_col), ' ');
        pad.style.bg = cf.bg;
        line.runs.push_back(std::move(pad));
      }
      append_marker(line);
      out_->push_back(std::move(line));
      return;
    }
    for (size_t i = 0; i < sub.size(); ++i) {
      if (line_blank(sub[i])) {
        out_->push_back(std::move(sub[i]));
        continue;
      }
      PageLine line;
      const int left = (inside || i == 0) ? marker_col : marker_col + mw;
      if (left > 0) {
        PageRun pad;
        pad.text.assign(static_cast<size_t>(left), ' ');
        pad.style.bg = cf.bg;
        line.runs.push_back(std::move(pad));
      }
      if (i == 0) append_marker(line);
      for (auto& r : sub[i].runs) line.runs.push_back(std::move(r));
      out_->push_back(std::move(line));
    }
  }

  void render_list(const Node* el, const ComputedStyle& st, const Flow& parent_flow, int depth, bool ordered) {
    flush();
    space_before(st.margin_before);
    const bool reversed = ordered && el->has_attr("reversed");
    const int step = reversed ? -1 : 1;
    int index = 1;
    if (reversed) {
      int count = 0;
      for (const auto& c : el->children) {
        if (c && c->is_html("li")) ++count;
      }
      index = count;
    }
    ListStyleType attr_type = ordered ? ListStyleType::Decimal : ListStyleType::Disc;
    bool has_attr_type = false;
    if (const std::string* ty = el->attr("type"); ty != nullptr) {
      const std::string raw(detail::trim_sv(*ty));
      const std::string low = to_lower(trim_view(*ty));
      if (raw == "A") { attr_type = ListStyleType::UpperAlpha; has_attr_type = true; }
      else if (raw == "I") { attr_type = ListStyleType::UpperRoman; has_attr_type = true; }
      else if (raw == "a") { attr_type = ListStyleType::LowerAlpha; has_attr_type = true; }
      else if (raw == "i") { attr_type = ListStyleType::LowerRoman; has_attr_type = true; }
      else if (low == "1") { attr_type = ListStyleType::Decimal; has_attr_type = true; }
      else if (low == "disc" || low == "circle" || low == "square") {
        attr_type = list_type_from_name(low);
        has_attr_type = true;
      }
    }
    if (ordered) {
      if (const std::string* start = el->attr("start")) {
        bool ok = !start->empty();
        int v = 0;
        for (char c : *start) {
          if (c < '0' || c > '9') {
            ok = false;
            break;
          }
          v = v * 10 + (c - '0');
        }
        if (ok) index = v;
      }
    }
    const int rel_indent = st.indent + 1;  // lists sit slightly in from their container
    const int marker_col = parent_flow.base + rel_indent;
    const int item_avail = std::max(1, parent_flow.avail - rel_indent);
    const std::string bullet = bullet_marker(list_depth_);
    struct DepthGuard {
      int& d;
      ~DepthGuard() { --d; }
    } depth_guard{list_depth_};
    ++list_depth_;
    for (const auto& c : el->children) {
      const Node* child = c.get();
      if (hidden_nodes_.count(child) != 0) continue;
      if (child->type == NodeType::Text) {
        const std::string trimmed = collapse_ws(child->text);
        if (trimmed.empty() || !st.visible) continue;
        ComputedStyle li_st = st;
        li_st.display = Display::ListItem;
        Flow pf = parent_flow;
        pf.base += rel_indent;
        pf.avail = item_avail;
        std::string marker;
        if (ordered) {
          marker = std::to_string(index) + ". ";
          index += step;
        } else {
          marker = bullet;
        }
        const int mw = cells_of(marker);
        flush();
        const Flow saved = cur_flow_;
        cur_flow_ = Flow{marker_col + mw, std::max(1, item_avail - mw), st.rtl && st.align == TextAlign::Left ? TextAlign::Right : st.align, 0};
        cur_flow_.rtl = st.rtl;
        cur_flow_.nowrap = li_st.nowrap;
        cur_flow_.pre_space = li_st.pre_space;
        cur_flow_.text_wrap = li_st.text_wrap;
        cur_flow_.bg = st.paint_bg;
        push_text(trimmed, run_style(li_st), -1, -1, false, false);
        flush();
        cur_flow_ = saved;
        if (!out_->empty() && !out_->back().runs.empty()) {
          // Replace the base padding with marker padding + marker.
          PageLine& line = out_->back();
          if (!line.runs.empty() && line.runs.front().link == -1 && line.runs.front().control == -1 &&
              !line.runs.front().widget && !line.runs.front().field_text) {
            std::string& t = line.runs.front().text;
            const int remove = std::min<int>(cells_of(t), marker_col);
            // Simplest correct approach: strip all leading spaces of the pad.
            size_t keep = 0;
            int w = 0;
            while (keep < t.size()) {
              const size_t s0 = keep;
              const char32_t cp = term::next_cp(t, keep);
              const int cw = std::max(1, term::char_width(cp));
              if (w + cw > marker_col - remove) break;
              w += cw;
              if (s0 == keep) break;
            }
            t = std::string(static_cast<size_t>(marker_col), ' ');
            line.runs.front().text = t;
            PageRun mr;
            mr.text = marker;
            mr.style = run_style(li_st);
            line.runs.insert(line.runs.begin() + 1, std::move(mr));
          }
        }
        continue;
      }
      if (child->type != NodeType::Element) continue;
      ComputedStyle cs = compute_style(*child, st);
      if (cs.display == Display::None) continue;
      if (child->ns == Namespace::Html && child->name == "li" && cs.display == Display::Inline) {
        // Inline list items (hlist navbars) flow together on one line and
        // have no list marker; their ::before/::after separators still apply.
        apply_string_set(*child, cs);
        emit_generated(*child, cs, PseudoElement::Before);
        walk_children(child, cs, depth + 1);
        emit_generated(*child, cs, PseudoElement::After);
        continue;
      }
      if (child->ns == Namespace::Html && (cs.display == Display::ListItem || child->name == "li")) {
        apply_string_set(*child, cs);
        if (const std::string* lv = child->attr("value"); lv != nullptr) {
          bool ok = !lv->empty();
          int v = 0;
          for (char chv : *lv) {
            if (chv < '0' || chv > '9') { ok = false; break; }
            v = v * 10 + (chv - '0');
          }
          if (ok) index = v;
        }
        ListStyleType mt = has_attr_type ? attr_type
                           : cs.list_style_explicit ? cs.list_type
                                                    : (ordered ? ListStyleType::Decimal
                                                               : (list_depth_ <= 1 ? ListStyleType::Disc
                                                                                   : list_depth_ == 2 ? ListStyleType::Circle
                                                                                                      : ListStyleType::Square));
        std::string mcustom = (!has_attr_type && cs.list_style_explicit) ? cs.list_style_name : std::string();
        const CounterStyle* minline =
            (!has_attr_type && cs.list_style_explicit) ? cs.list_style_inline.get() : nullptr;
        if (const std::string* lt = child->attr("type"); lt != nullptr) {
          const std::string raw(detail::trim_sv(*lt));
          const std::string low = to_lower(trim_view(*lt));
          if (raw == "A") { mt = ListStyleType::UpperAlpha; mcustom.clear(); }
          else if (raw == "I") { mt = ListStyleType::UpperRoman; mcustom.clear(); }
          else if (raw == "a") { mt = ListStyleType::LowerAlpha; mcustom.clear(); }
          else if (raw == "i") { mt = ListStyleType::LowerRoman; mcustom.clear(); }
          else if (low == "1") { mt = ListStyleType::Decimal; mcustom.clear(); }
          else if (low == "disc" || low == "circle" || low == "square") { mt = list_type_from_name(low); mcustom.clear(); }
        }
        const int ordinal = index;
        const bool no_marker = cs.list_none || mt == ListStyleType::None;
        const std::function<bool(std::string_view)> image_available = [this](std::string_view url) {
          return find_image_url(url) != nullptr;
        };
        CounterFormatResult mres;
        if (!no_marker) {
          mres = format_list_marker_info(mt, mcustom, ordinal, sheet_.counter_styles(), minline,
                                         &image_available);
        }
        std::string marker = no_marker ? std::string() : (mres.has_image ? std::string() : mres.text);
        // Every list item increments the list-item counter, including ul items.
        index += step;
        ComputedStyle mst = pseudo_style(*child, cs, PseudoElement::Marker);
        if (mst.has_content) {
          marker = mst.display == Display::None ? std::string() : resolve_content(*child, mst);
          mres = CounterFormatResult{};
        } else if (mst.list_none || mst.list_type == ListStyleType::None) {
          marker.clear();
          mres = CounterFormatResult{};
        } else if (mst.list_style_explicit) {
          mres = format_list_marker_info(mst.list_type, mst.list_style_name, ordinal, sheet_.counter_styles(),
                                         mst.list_style_inline.get(), &image_available);
          marker = mres.has_image ? std::string() : mres.text;
        }
        std::vector<PageRun> image_runs;
        int image_w = 0;
        if (!mst.has_content && mst.visible) {
          const int max_cols = std::max(1, std::min(marker_col, item_avail));
          if (mst.has_list_image) image_runs = list_marker_image_runs(mst, max_cols);
          if (image_runs.empty() && mres.has_image) {
            image_runs = list_marker_symbol_runs(mres.image_url, mst, max_cols, mres.image_repeat,
                                                 mres.image_prefix, mres.image_suffix);
          }
          for (const PageRun& ir : image_runs) image_w += cells_of(ir.text);
          if (image_w <= 0) {
            image_runs.clear();
            if (mres.has_image) marker = mres.text;
          }
        }
        if (cs.float_mode != FloatMode::None && cs.position != Position::Absolute &&
            cs.position != Position::Fixed) {
          render_float_list_item(child, cs, st, parent_flow, depth, 0, marker, mst, image_runs, image_w);
          continue;
        }
        Flow pf = parent_flow;
        pf.base = parent_flow.base;  // render_list_item_block computes columns from marker_col
        pf.avail = parent_flow.avail;
        render_list_item_block(child, cs, pf, marker_col, marker, mst, depth, image_runs, image_w);
        continue;
      }
      // Non-li content directly inside a list: a block at the list's indent.
      flush();
      const Flow saved = cur_flow_;
      Flow pf = parent_flow;
      pf.base = marker_col;
      pf.avail = item_avail;
      cur_flow_ = pf;
      walk_node(child, st, depth + 1);
      flush();
      cur_flow_ = saved;
    }
    flush();
    space_after(st.margin_after);
  }

  // ---------------------------------------------------------------- tables
  // Approximate width of generated ::before/::after content, used when
  // shrinking inline-block boxes (e.g. nowrap navbars with li separators).
  int estimate_pseudo_width(const Node* n, const ComputedStyle& st, PseudoElement pe, int depth) const {
    (void)depth;
    if (n == nullptr || !sheet_.has_pseudo_rules(pe)) return 0;
    const MatchedRules& matched = matched_rules(*n, pe);
    if (matched.empty() && !st.has_content) return 0;
    ComputedStyle gst = pseudo_style(*n, st, pe, &matched);
    if (!gst.has_content || gst.display == Display::None || !gst.visible) return 0;
    std::vector<detail::ContentToken> toks;
    if (!detail::parse_content_tokens(gst.content, toks)) return 0;
    std::string text;
    const int cell_w = std::max(1, cell_px_.w > 0 ? cell_px_.w : 8);
    for (const detail::ContentToken& t : toks) {
      if (t.kind == detail::ContentToken::Kind::Text) {
        text += t.text;
      } else if (t.kind == detail::ContentToken::Kind::Url) {
        if (const image::Image* im = find_content_image(t.text)) {
          const int cols = std::max(1, (im->width + cell_w - 1) / cell_w);
          text.append(static_cast<size_t>(cols), 'x');
        } else if (!gst.content_alt.empty()) {
          text += gst.content_alt;
        }
      } else if (t.kind == detail::ContentToken::Kind::Attr) {
        ContentPart p;
        if (resolve_attr_part(*n, t.attr, p)) {
          if (p.image) {
            const image::Image* im = find_content_image(p.url);
            if (im) {
              const int cols = std::max(1, (im->width + cell_w - 1) / cell_w);
              text.append(static_cast<size_t>(cols), 'x');
            } else if (!gst.content_alt.empty()) {
              text += gst.content_alt;
            }
          } else {
            text += p.text;
          }
        }
      } else if (t.kind == detail::ContentToken::Kind::Counter ||
                 t.kind == detail::ContentToken::Kind::Counters) {
        text += "0";
      }
    }
    const bool trail = !text.empty() && is_space(text.back());
    return cells_of(collapse_ws(text)) + (trail ? 1 : 0);
  }

  // Rough natural width of a node's content in cells (no side effects).
  // estimate_width computes the node's style from its parent style;
  // estimate_width_styled takes an already computed style for the node.
  int estimate_width_styled(const Node* n, const ComputedStyle& st, int depth) const {
    if (n == nullptr || depth > kMaxDepth || n->type != NodeType::Element) return 0;
    if (st.display == Display::None || n->ns != Namespace::Html) return 0;
    if (n->name == "br") return 0;
    if (n->name == "img") {
      if (st.width >= 0) return std::max(1, st.width);
      int dw = px_dim_attr(n, "width");
      int dh = px_dim_attr(n, "height");
      int iw = 0;
      int ih = 0;
      if (const std::string* src = n->attr("src"); src != nullptr && !src->empty()) {
        const std::string_view sv = trim_view(*src);
        if (sv.size() >= 5 && iequals(sv.substr(0, 5), "data:")) {
          if (sv.size() <= 8u * 1024u * 1024u) {
            image::Image img;
            std::string err;
            if (image::decode_image_data_uri(sv, img, err)) {
              iw = img.width;
              ih = img.height;
            }
          }
        } else if (images_ != nullptr) {
          std::string resolved;
          if (const auto u = net::parse_url(sv, base_ok_ ? &base_obj_ : nullptr)) resolved = u->serialize();
          if (!resolved.empty()) {
            const auto it = images_->find(resolved);
            if (it != images_->end() && it->second.image != nullptr && !it->second.image->empty()) {
              iw = it->second.image->width;
              ih = it->second.image->height;
            }
          }
        }
      }
      if (iw > 0 && ih > 0) {
        if (dw > 0 && dh == 0) {
          dh = std::max(1, static_cast<int>(std::lround(static_cast<double>(dw) * ih / iw)));
        } else if (dh > 0 && dw == 0) {
          dw = std::max(1, static_cast<int>(std::lround(static_cast<double>(dh) * iw / ih)));
        }
        if (dw <= 0) dw = iw;
        const int cell_w = cell_px_.w > 0 ? cell_px_.w : 8;
        int cols = std::max(1, (dw + cell_w - 1) / cell_w);
        if (st.max_width >= 0) cols = std::min(cols, std::max(1, st.max_width));
        return cols;
      }
      const std::string* alt = n->attr("alt");
      return alt != nullptr ? cells_of(*alt) + 2 : 0;
    }
    if (n->name == "input") {
      const std::string* t = n->attr("type");
      const std::string ty = t != nullptr ? to_lower(*t) : std::string("text");
      if (ty == "hidden") return 0;
      const std::string* v = n->attr("value");
      const int vw = v != nullptr ? cells_of(*v) : 0;
      return std::max(dim_attr(n, "size", kFieldDefaultCells, 1, 200), vw) + 2;
    }
    if (n->name == "select") {
      int w = 4;
      for (const auto& c : n->children) {
        if (c->is_html("option")) w = std::max(w, cells_of(text_content(c.get())));
      }
      return w + 6;
    }
    if (n->name == "button") return cells_of(text_content(n)) + 4;
    if (n->name == "textarea") return dim_attr(n, "cols", kFieldDefaultCells, 1, 200) + 4;
    if (n->name == "video" || n->name == "canvas" || n->name == "object" || n->name == "iframe") {
      if (st.width >= 0) return std::max(1, st.width);
      const int dw = px_dim_attr(n, "width");
      if (dw > 0) {
        const int cell_w = cell_px_.w > 0 ? cell_px_.w : 8;
        return std::max(1, (dw + cell_w - 1) / cell_w);
      }
      return 32;
    }
    const bool blocky = st.display == Display::Block || st.display == Display::ListItem ||
                        st.display == Display::Table || st.display == Display::TableRowGroup ||
                        st.display == Display::TableRow || st.display == Display::TableCell ||
                        st.display == Display::TableCaption;
    if (!blocky && st.width >= 0) {
      const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                        (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
      return std::max(1, st.box_sizing == BoxSizing::BorderBox ? st.width - pad_h : st.width);
    }
    auto blocky_display = [](Display d) {
      return d == Display::Block || d == Display::ListItem || d == Display::Table ||
             d == Display::TableRowGroup || d == Display::TableRow || d == Display::TableCell ||
             d == Display::TableCaption || d == Display::Flex || d == Display::Grid ||
             d == Display::FlowRoot;
    };
    auto child_outer_extra = [&](const ComputedStyle& cst) {
      const int extra = std::max(0, cst.padding_right) + std::max(0, cst.margin_right) +
                        (cst.border_right.visible() ? 1 : 0);
      if (!blocky_display(cst.display)) {
        return extra + std::max(0, cst.padding_left) + std::max(0, cst.margin_left) +
               (cst.border_left.visible() ? 1 : 0);
      }
      return extra;
    };
    if (blocky) {
      int w = 0;
      int float_sum = 0;
      const bool table_box = st.display == Display::Table;
      for (const auto& c : n->children) {
        if (table_box && c && c->type == NodeType::Element && c->ns == Namespace::Html &&
            (c->name == "caption" || c->name == "figcaption")) {
          continue;
        }
        if (c != nullptr && c->type == NodeType::Element && c->ns == Namespace::Html) {
          const ComputedStyle cst = compute_style(*c, st);
          if (cst.display == Display::None) continue;
          const int cw = estimate_width_styled(c.get(), cst, depth + 1) + child_outer_extra(cst);
          const bool floats = cst.float_mode != FloatMode::None && cst.position != Position::Absolute &&
                              cst.position != Position::Fixed;
          if (floats) {
            float_sum += cw;
            w = std::max(w, float_sum);
          } else {
            w = std::max(w, cw);
          }
          continue;
        }
        w = std::max(w, estimate_width(c.get(), st, depth + 1));
      }
      return w + st.indent;
    }
    int w = estimate_pseudo_width(n, st, PseudoElement::Before, depth);
    bool prev_space = false;
    for (const auto& c : n->children) {
      if (c->type == NodeType::Text) {
        if (!st.visible) continue;
        bool pending = false;
        size_t ti = 0;
        while (ti < c->text.size()) {
          const char32_t cp = term::next_cp(c->text, ti);
          if (cp <= 0x7f && is_space(static_cast<char>(cp))) {
            pending = true;
          } else {
            if ((pending || prev_space) && w > 0) ++w;
            pending = false;
            prev_space = false;
            const int cw = term::char_width(cp);
            if (cw > 0) w += cw;
          }
        }
        prev_space = pending;
      } else if (c->type == NodeType::Element) {
        const ComputedStyle cst = compute_style(*c, st);
        if (cst.display == Display::None) continue;
        int cw = estimate_width_styled(c.get(), cst, depth + 1) + child_outer_extra(cst);
        if (cw > 0 && prev_space && w > 0) ++w;
        if (cw > 0) prev_space = false;
        w += cw;
      }
    }
    w += estimate_pseudo_width(n, st, PseudoElement::After, depth);
    return w;
  }

  // Minimum content width (longest unbreakable word / widest atomic box).
  // Table columns never shrink below this while wrapping text can still
  // absorb the remaining squeeze.
  int estimate_min_width_styled(const Node* n, const ComputedStyle& st, int depth) const {
    if (n == nullptr || depth > kMaxDepth || n->type != NodeType::Element) return 0;
    if (st.display == Display::None || n->ns != Namespace::Html) return 0;
    if (st.nowrap) return std::max(1, estimate_width_styled(n, st, depth));
    if (n->name == "img" || n->name == "input" || n->name == "select" || n->name == "button" ||
        n->name == "textarea" || n->name == "video" || n->name == "canvas" || n->name == "object" ||
        n->name == "iframe" || n->name == "svg") {
      return std::max(1, estimate_width_styled(n, st, depth));
    }
    const bool blocky = st.display == Display::Block || st.display == Display::ListItem ||
                        st.display == Display::Table || st.display == Display::TableRowGroup ||
                        st.display == Display::TableRow || st.display == Display::TableCell ||
                        st.display == Display::TableCaption || st.display == Display::Flex ||
                        st.display == Display::Grid || st.display == Display::FlowRoot;
    if (blocky) {
      int w = 0;
      const bool table_box = st.display == Display::Table;
      for (const auto& c : n->children) {
        if (table_box && c && c->type == NodeType::Element && c->ns == Namespace::Html &&
            (c->name == "caption" || c->name == "figcaption")) {
          continue;
        }
        w = std::max(w, estimate_min_width(c.get(), st, depth + 1));
      }
      return std::max(1, w + st.indent);
    }
    if ((st.display == Display::InlineBlock || st.display == Display::InlineFlex ||
         st.display == Display::InlineGrid) && st.width >= 0) {
      return std::max(1, st.width);
    }
    if (st.break_anywhere) return 1;
    int best = 0;
    int cur = 0;
    auto end_word = [&]() {
      if (cur > best) best = cur;
      cur = 0;
    };
    for (const auto& c : n->children) {
      if (c == nullptr) continue;
      if (c->type == NodeType::Text) {
        if (!st.visible) continue;
        size_t ti = 0;
        while (ti < c->text.size()) {
          const char32_t cp = term::next_cp(c->text, ti);
          if (cp <= 0x7f && is_space(static_cast<char>(cp))) {
            end_word();
          } else {
            const int cw = term::char_width(cp);
            if (cw > 0) cur += cw;
          }
        }
      } else if (c->type == NodeType::Element) {
        ComputedStyle cst = compute_style(*c, st);
        if (cst.display == Display::None) continue;
        const int cw = estimate_min_width_styled(c.get(), cst, depth + 1);
        if (cw > best) best = cw;
        cur += cw;
        if (cst.display == Display::Block || cst.display == Display::ListItem ||
            cst.display == Display::Table || cst.display == Display::Flex ||
            cst.display == Display::Grid || cst.display == Display::FlowRoot) {
          end_word();
        }
      }
    }
    end_word();
    return std::max(1, best + st.indent);
  }

  int estimate_min_width(const Node* n, const ComputedStyle& pst, int depth) const {
    if (n == nullptr || depth > kMaxDepth) return 0;
    if (n->type == NodeType::Text) {
      if (!pst.visible) return 0;
      int best = 0;
      int cur = 0;
      size_t ti = 0;
      while (ti < n->text.size()) {
        const char32_t cp = term::next_cp(n->text, ti);
        if (cp <= 0x7f && is_space(static_cast<char>(cp))) {
          if (cur > best) best = cur;
          cur = 0;
        } else {
          const int cw = term::char_width(cp);
          if (cw > 0) cur += cw;
        }
      }
      return std::max(best, cur);
    }
    if (n->type != NodeType::Element) return 0;
    ComputedStyle st = compute_style(*n, pst);
    return estimate_min_width_styled(n, st, depth);
  }

  int estimate_width(const Node* n, const ComputedStyle& pst, int depth) const {
    if (n == nullptr || depth > kMaxDepth) return 0;
    if (n->type == NodeType::Text) {
      if (!pst.visible) return 0;
      int w = 0;
      bool pending_word = false;
      size_t ti = 0;
      while (ti < n->text.size()) {
        const char32_t cp = term::next_cp(n->text, ti);
        if (cp <= 0x7f && is_space(static_cast<char>(cp))) {
          pending_word = true;
        } else {
          if (pending_word && w > 0) ++w;
          pending_word = false;
          const int cw = term::char_width(cp);
          if (cw > 0) w += cw;
        }
      }
      return w;
    }
    if (n->type != NodeType::Element) return 0;
    ComputedStyle st = compute_style(*n, pst);
    return estimate_width_styled(n, st, depth);
  }

  // Lays out one table cell at col_width; content is padded cellpad cells
  // from the cell's left edge plus any CSS padding/border/margin indent.
  std::vector<PageLine> layout_cell(const Node* cell, const ComputedStyle& cst, int col_width, int depth,
                                    int cellpad) {
    Flow cf;
    const int pad_l = std::max(0, cellpad) + std::max(0, cst.indent);
    const int pad_r = std::max(0, cst.padding_right) + std::max(0, cst.margin_right) +
                      (cst.border_right.visible() ? 1 : 0);
    cf.base = pad_l;
    cf.avail = std::max(1, col_width - pad_l - pad_r);
    cf.align = cst.rtl && cst.align == TextAlign::Left ? TextAlign::Right : cst.align;
    cf.first_indent = cst.text_indent;
    cf.nowrap = cst.nowrap;
    cf.pre_space = cst.pre_space;
    cf.text_wrap = cst.text_wrap;
    cf.rtl = cst.rtl;
    cf.bg = cst.paint_bg;
    BfcCtx cell_bfc;
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    cur_flow_ = cf;
    pend_.clear();
    scopes_.push_back(make_layout_scope(&cell_bfc, 0, 0, cst, 0, 0, col_width,
                                        explicit_content_height(cst, col_width)));
    walk_children(cell, cst, depth + 1);
    flush();
    scopes_.pop_back();
    composite_layers(sink, cell_bfc.layers);
    if (cell != nullptr && style_is_scroll_container(cst)) {
      int raw_w = 0, raw_h = 0;
      const int max_h = explicit_content_height(cst, col_width);
      apply_scroll_offsets_and_record(cell, cst, sink, cf.avail, max_h, raw_w, raw_h);
      for (PageLine& ln : sink) clip_line_cells(ln, cf.avail, cst.text_ellipsis);
    }
    out_ = saved_out;
    cur_flow_ = saved_flow;
    return sink;
  }

  // True when a table cell has no in-flow content (for empty-cells: hide).
  static bool cell_node_empty(const Node* cell) {
    if (cell == nullptr) return true;
    for (const auto& c : cell->children) {
      if (!c) continue;
      if (c->type == NodeType::Text) {
        for (char ch : c->text) {
          if (!is_space(ch)) return false;
        }
      } else if (c->type == NodeType::Element) {
        if (c->ns == Namespace::Html &&
            (c->name == "script" || c->name == "style" || c->name == "template")) {
          continue;
        }
        return false;
      }
    }
    return true;
  }

  static int cell_valign_offset(VerticalAlign va, int row_h, int content_h) {
    switch (va) {
      case VerticalAlign::Middle: return std::max(0, (row_h - content_h) / 2);
      case VerticalAlign::Bottom:
      case VerticalAlign::TextBottom:
      case VerticalAlign::Sub: return std::max(0, row_h - content_h);
      default: return 0;
    }
  }

  static void fill_table_rect_bg(std::vector<PageLine>& lines, int x, int y, int w, int h, term::Color bg) {
    if (w <= 0 || bg.v < 0) return;
    y = std::max(0, y);
    for (int yy = y; yy < y + h && yy < static_cast<int>(lines.size()); ++yy) {
      PageRun r;
      r.text.assign(static_cast<size_t>(w), ' ');
      r.style.bg = bg;
      place_run_at(lines[static_cast<size_t>(yy)], x, r);
    }
  }

  static void overlay_cell_lines(std::vector<PageLine>& dst, const std::vector<PageLine>& src, int x, int y, int limit_y,
                                 bool has_bg, term::Color bg) {
    for (size_t sy = 0; sy < src.size(); ++sy) {
      const int ty = y + static_cast<int>(sy);
      if (ty < 0 || ty >= limit_y || ty >= static_cast<int>(dst.size())) continue;
      int cursor = x;
      for (const PageRun& r : src[sy].runs) {
        PageRun nr = r;
        if (has_bg && nr.style.bg.v < 0) nr.style.bg = bg;
        place_run_at(dst[static_cast<size_t>(ty)], cursor, nr);
        cursor += cells_of(nr.text);
      }
    }
  }

  static void trim_table_line_spaces(PageLine& line) {
    while (!line.runs.empty()) {
      PageRun& last = line.runs.back();
      if (last.style.bg.v >= 0) break;  // keep painted background cells
      while (!last.text.empty() && last.text.back() == ' ') last.text.pop_back();
      if (last.text.empty()) line.runs.pop_back();
      else break;
    }
  }

  void render_table(const Node* table, const ComputedStyle& st, const Flow& parent_flow, int depth) {
    flush();
    advance_to_abs_y(avoid_floats_y(parent_flow));
    const BoxGeom g = block_geom(st, parent_flow);
    std::vector<PageLine> sink;
    std::vector<PageLine> top_caps;
    std::vector<PageLine> bottom_caps;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    Flow pf;
    pf.base = 0;
    pf.avail = g.content_w;
    pf.align = st.rtl && st.align == TextAlign::Left ? TextAlign::Right : st.align;
    pf.nowrap = st.nowrap;
    pf.pre_space = st.pre_space;
    pf.text_wrap = st.text_wrap;
    pf.break_anywhere = st.break_anywhere;
    pf.word_spacing = st.word_spacing;
    pf.rtl = st.rtl;
    pf.bg = st.paint_bg;
    cur_flow_ = pf;
    int used_w = 0;
    render_table_inner(table, st, pf, depth, used_w, top_caps, bottom_caps);
    if (!pend_.empty()) flush();
    out_ = saved_out;
    cur_flow_ = saved_flow;
    const int frame_w = st.width >= 0 ? g.content_w : std::max(1, used_w);
    const int pre = (st.margin_before > 0 && !out_->empty() && !out_->back().runs.empty()) ? 1 : 0;
    const int frame_top = (st.border_top.visible() ? 1 : 0) + std::max(0, st.padding_top);
    const int frame_left = (st.border_left.visible() ? 1 : 0) + std::max(0, st.padding_left);
    const int frame_bottom = (st.border_bottom.visible() ? 1 : 0) + std::max(0, st.padding_bottom);
    const int origin_y = scope_base_y() + static_cast<int>(out_->size()) + pre + g.vertical_shift;
    const int origin_x = scope_x_off() + g.box_left;
    const bool scroll_container = style_is_scroll_container(st);
    const auto [scroll_left, scroll_top] = scroll_offset_for(table);
    int raw_h = static_cast<int>(sink.size());
    int raw_w = 0;
    for (const PageLine& ln : sink) raw_w = std::max(raw_w, line_cells_used(ln));
    if (scroll_container) {
      if (scroll_top > 0) {
        const size_t drop = std::min(static_cast<size_t>(scroll_top), sink.size());
        sink.erase(sink.begin(), sink.begin() + static_cast<std::ptrdiff_t>(drop));
      }
      if (scroll_left > 0) crop_lines_left(sink, scroll_left);
    }
    std::vector<PageLine> lines = frame_box(st, std::move(sink), frame_w, -1);
    int box_left = g.box_left;
    const int box_w = transform_total_width(st, frame_w);
    const int box_h = static_cast<int>(lines.size());
    if (style_has_transform(st)) {
      TransformedBox tb = apply_box_transform(st, std::move(lines), box_w,
                                               state_.runtime_motion_paths);
      lines = std::move(tb.lines);
      box_left += tb.x_offset;
      if (box_left < 0) {
        crop_lines_left(lines, -box_left);
        box_left = 0;
      }
    }
    if (table != nullptr) {
      const int pad_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                        (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
      if (scroll_container) {
        paint_scrollbars(st, lines, frame_w, std::max(1, box_h - frame_top - frame_bottom),
                         scroll_left, scroll_top, raw_w + pad_h, raw_h, frame_left, frame_top);
      }
      add_box_info(table, origin_x, origin_y, box_w, box_h, scroll_left, scroll_top,
                   std::max(box_w, raw_w + pad_h), std::max(box_h, raw_h + frame_top + frame_bottom),
                   scroll_container, false, &st);
    }
    space_before(st.margin_before);
    for (PageLine& ln : top_caps) out_->push_back(std::move(ln));
    const bool layered_sticky = sticky_is_layered(st);
    const int sticky = layered_sticky ? 0 : sticky_top_shift(st);
    for (int i = 0; i < g.vertical_shift + sticky; ++i) push_blank_line();
    if (layered_sticky) emit_sticky_layer(table, st, lines, box_left);
    else append_shifted_lines(std::move(lines), box_left, true, parent_flow.bg);
    for (PageLine& ln : bottom_caps) out_->push_back(std::move(ln));
    space_after(st.margin_after);
  }

  struct TablePlace {
    const Node* node = nullptr;
    ComputedStyle style;
    int row = 0;
    int col = 0;
    int row_span = 1;
    int col_span = 1;
    bool empty = false;
    std::vector<PageLine> lines;
  };

  static int table_int_attr(const Node* el, const char* name, int def, int lo, int hi) {
    const std::string* v = el->attr(name);
    if (v == nullptr) return def;
    std::string_view s = trim_view(*v);
    if (s.empty()) return def;
    long long n = 0;
    bool any = false;
    for (char c : s) {
      if (c < '0' || c > '9') break;
      any = true;
      if (n < 1000000) n = n * 10 + (c - '0');
    }
    if (!any) return def;
    if (n < lo) return lo;
    if (n > hi) return hi;
    return static_cast<int>(n);
  }

  void render_table_inner(const Node* table, const ComputedStyle& st, const Flow& parent_flow, int depth, int& used_w,
                          std::vector<PageLine>& top_caps, std::vector<PageLine>& bottom_caps) {
    flush();

    std::vector<Row> rows;
    std::vector<const Node*> captions;
    std::vector<int> col_spec;
    auto add_col_spec = [&](const Node* col, const ComputedStyle& cst) {
      if (cst.display == Display::None) return;
      if (cst.display != Display::TableColumn && !(col->ns == Namespace::Html && col->name == "col")) return;
      int span = table_int_attr(col, "span", 1, 1, 100);
      int w = cst.width >= 0 ? cst.width : -1;
      if (w < 0) return;
      if (static_cast<int>(col_spec.size()) < 200) col_spec.resize(200, 0);
      size_t start = col_spec.size();
      for (size_t ci = 0; ci < col_spec.size(); ++ci) {
        if (col_spec[ci] == 0) { start = ci; break; }
      }
      if (start >= col_spec.size()) return;
      for (int k = 0; k < span && start + static_cast<size_t>(k) < col_spec.size(); ++k) {
        col_spec[start + static_cast<size_t>(k)] = std::max(col_spec[start + static_cast<size_t>(k)], w);
      }
    };
    auto collect_row = [&](const Node* tr, const ComputedStyle& rst) {
      if (rst.display == Display::None) return;
      Row row;
      for (const auto& c : tr->children) {
        const Node* cell = c.get();
        if (hidden_nodes_.count(cell) != 0) continue;
        if (cell->type != NodeType::Element || cell->ns != Namespace::Html) continue;
        ComputedStyle cst = compute_style(*cell, rst);
        if (cst.display == Display::None) continue;
        if (!(cst.display == Display::TableCell || cell->name == "td" || cell->name == "th")) continue;
        row.cells.push_back(cell);
        row.styles.push_back(cst);
      }
      if (!row.cells.empty()) rows.push_back(std::move(row));
    };
    for (const auto& c : table->children) {
      const Node* k = c.get();
      if (k->type != NodeType::Element || k->ns != Namespace::Html) continue;
      if (hidden_nodes_.count(k) != 0) continue;
      ComputedStyle kst = compute_style(*k, st);
      if (kst.display == Display::None) continue;
      if (kst.display == Display::TableRow || k->name == "tr") {
        collect_row(k, kst);
      } else if (kst.display == Display::TableRowGroup || k->name == "thead" || k->name == "tbody" || k->name == "tfoot") {
        for (const auto& r : k->children) {
          const Node* rn = r.get();
          if (hidden_nodes_.count(rn) != 0) continue;
          if (rn->type != NodeType::Element || rn->ns != Namespace::Html) continue;
          ComputedStyle rst = compute_style(*rn, kst);
          if (rst.display == Display::None) continue;
          if (rst.display == Display::TableRow || rn->name == "tr") collect_row(rn, rst);
        }
      } else if (kst.display == Display::TableCaption || k->name == "caption") {
        captions.push_back(k);
      } else if (kst.display == Display::TableColumn || k->name == "col") {
        add_col_spec(k, kst);
      } else if (kst.display == Display::TableColumnGroup || k->name == "colgroup") {
        if (kst.width >= 0) {
          int span = table_int_attr(k, "span", 1, 1, 100);
          if (static_cast<int>(col_spec.size()) < 200) col_spec.resize(200, 0);
          size_t start = col_spec.size();
          for (size_t ci = 0; ci < col_spec.size(); ++ci) {
            if (col_spec[ci] == 0) { start = ci; break; }
          }
          if (start < col_spec.size()) {
            for (int si = 0; si < span && start + static_cast<size_t>(si) < col_spec.size(); ++si) {
              col_spec[start + static_cast<size_t>(si)] = kst.width;
            }
          }
        }
        for (const auto& cc : k->children) {
          const Node* cn = cc.get();
          if (cn == nullptr || cn->type != NodeType::Element || cn->ns != Namespace::Html) continue;
          if (cn->name != "col") continue;
          ComputedStyle cst = compute_style(*cn, kst);
          add_col_spec(cn, cst);
        }
      }
    }

    const Flow saved_flow = cur_flow_;
    const int tbase = parent_flow.base;
    const int tavail = std::max(4, parent_flow.avail);

    if (rows.empty()) {
      // Not a real table (for example a floated figure with display:table and
      // a table-caption child): shrink to the widest non-caption content so a
      // thumbnail stays as wide as its image and the caption wraps inside it.
      cur_flow_ = parent_flow;
      int est = 0;
      for (const auto& c : table->children) {
        if (!c || hidden_nodes_.count(c.get()) != 0) continue;
        if (c->type == NodeType::Text) {
          est = std::max(est, estimate_width(c.get(), st, depth + 1));
          continue;
        }
        if (c->type != NodeType::Element) continue;
        ComputedStyle cst = compute_style(*c, st);
        if (cst.display == Display::None || cst.display == Display::TableCaption || c->name == "caption" ||
            cst.display == Display::TableColumn || cst.display == Display::TableColumnGroup || c->name == "col" ||
            c->name == "colgroup")
          continue;
        const int ce = estimate_width_styled(c.get(), cst, depth + 1);
        est = std::max(est, ce);
      }
      // A display:table box with a definite width (for example width:100%)
      // still fills that width when its children are wrapped in anonymous
      // table rows/cells (Wikipedia's .hauptseite-box uses block children).
      const bool definite_w = st.width >= 0;
      if (definite_w) {
        cur_flow_.avail = tavail;
        used_w = tavail;
      } else {
        if (est > 0) cur_flow_.avail = std::clamp(est, 1, tavail);
        used_w = est > 0 ? std::clamp(est, 1, tavail) : tavail;
      }
      walk_children(table, st, depth + 1);
      flush();
      cur_flow_ = saved_flow;
      return;
    }

    const int nrows = static_cast<int>(rows.size());
    // Build the occupancy grid, honouring colspan/rowspan.
    std::vector<TablePlace> places;
    std::vector<std::vector<bool>> occupied(static_cast<size_t>(nrows));
    auto ensure_occ = [&](int r, int c) {
      if (r < 0 || r >= nrows) return;
      auto& rowv = occupied[static_cast<size_t>(r)];
      if (static_cast<int>(rowv.size()) <= c) rowv.resize(static_cast<size_t>(c) + 1, false);
    };
    auto is_occ = [&](int r, int c) -> bool {
      if (r < 0 || r >= nrows) return true;
      const auto& rowv = occupied[static_cast<size_t>(r)];
      return c >= 0 && c < static_cast<int>(rowv.size()) && rowv[static_cast<size_t>(c)];
    };
    int ncols = 0;
    const size_t kMaxTableCells = 20000;
    for (int r = 0; r < nrows; ++r) {
      int c = 0;
      const Row& row = rows[static_cast<size_t>(r)];
      for (size_t k = 0; k < row.cells.size() && places.size() < kMaxTableCells; ++k) {
        while (is_occ(r, c)) ++c;
        int cs = table_int_attr(row.cells[k], "colspan", 1, 1, 200);
        int rs = table_int_attr(row.cells[k], "rowspan", 1, 0, 100);
        if (rs == 0) rs = nrows - r;  // rowspan="0" spans to the end of the table
        rs = std::min(rs, nrows - r);
        if (c + cs > 256) cs = std::max(1, 256 - c);
        TablePlace p;
        p.node = row.cells[k];
        p.style = row.styles[k];
        p.row = r;
        p.col = c;
        p.row_span = std::max(1, rs);
        p.col_span = cs;
        p.empty = cell_node_empty(p.node);
        for (int rr = r; rr < r + p.row_span; ++rr) {
          for (int cc = c; cc < c + cs; ++cc) {
            ensure_occ(rr, cc);
            occupied[static_cast<size_t>(rr)][static_cast<size_t>(cc)] = true;
          }
        }
        places.push_back(std::move(p));
        c += cs;
        if (c > ncols) ncols = c;
      }
    }
    if (ncols == 0 || places.empty()) {
      cur_flow_ = parent_flow;
      walk_children(table, st, depth + 1);
      flush();
      cur_flow_ = saved_flow;
      used_w = tavail;
      return;
    }
    ncols = std::min(ncols, 256);

    // Default cell padding: 1 cell, or the HTML cellpadding attribute.
    const int cellpad = table_int_attr(table, "cellpadding", 1, 0, 20);
    int gap = 2;
    if (st.border_collapse) gap = 0;
    else if (st.border_spacing_explicit) gap = std::clamp(st.border_spacing_x, 0, 20);
    else if (table->has_attr("cellspacing")) gap = table_int_attr(table, "cellspacing", 2, 0, 20);
    const int row_gap = st.border_collapse ? 0 : (st.border_spacing_explicit ? std::clamp(st.border_spacing_y, 0, 10) : 0);
    const int gaps_w = gap * (ncols - 1);

    auto cell_fixed_extras = [&](const ComputedStyle& cs) {
      return cellpad + std::max(0, cs.indent) + std::max(0, cs.padding_right) + std::max(0, cs.margin_right) +
             (cs.border_right.visible() ? 1 : 0);
    };
    auto cell_desired_w = [&](const TablePlace& p) {
      const ComputedStyle& cs = p.style;
      int desired = estimate_width_styled(p.node, cs, 0) + cellpad + std::max(0, cs.padding_right) +
                    std::max(0, cs.margin_right) + (cs.border_right.visible() ? 1 : 0) + 1;
      if (cs.width >= 0) {
        int wspec = cs.box_sizing == BoxSizing::BorderBox ? cs.width : cs.width + cell_fixed_extras(cs);
        desired = std::max(desired, wspec);
      }
      if (cs.min_width > 0) desired = std::max(desired, cs.min_width + (cs.box_sizing == BoxSizing::BorderBox ? 0 : cell_fixed_extras(cs)));
      return std::clamp(desired, 1, 400);
    };
    auto cell_min_w = [&](const TablePlace& p) {
      const ComputedStyle& cs = p.style;
      int minimum = estimate_min_width_styled(p.node, cs, 0) + cellpad + std::max(0, cs.padding_right) +
                    std::max(0, cs.margin_right) + (cs.border_right.visible() ? 1 : 0) + 1;
      if (cs.min_width > 0) minimum = std::max(minimum, cs.min_width + (cs.box_sizing == BoxSizing::BorderBox ? 0 : cell_fixed_extras(cs)));
      return std::clamp(minimum, kMinTabCols, 400);
    };

    std::vector<int> natural(static_cast<size_t>(ncols), kMinTabCols);
    std::vector<int> min_w(static_cast<size_t>(ncols), kMinTabCols);
    for (const TablePlace& p : places) {
      if (p.col_span != 1) continue;
      const int w = cell_desired_w(p);
      if (w > natural[static_cast<size_t>(p.col)]) natural[static_cast<size_t>(p.col)] = w;
      const int m = cell_min_w(p);
      if (m > min_w[static_cast<size_t>(p.col)]) min_w[static_cast<size_t>(p.col)] = m;
    }
    for (const TablePlace& p : places) {
      if (p.col_span <= 1) continue;
      const int m = cell_min_w(p);
      int have = gap * (p.col_span - 1);
      for (int c = p.col; c < p.col + p.col_span && c < ncols; ++c) have += min_w[static_cast<size_t>(c)];
      if (have < m) {
        int deficit = m - have;
        int cols = std::min(p.col_span, ncols - p.col);
        const int each = deficit / std::max(1, cols);
        const int rem = deficit % std::max(1, cols);
        for (int i = 0; i < cols; ++i) {
          int& mw = min_w[static_cast<size_t>(p.col + i)];
          mw = std::min(400, mw + each + (i < rem ? 1 : 0));
        }
      }
    }
    for (const TablePlace& p : places) {
      if (p.col_span <= 1) continue;
      const int w = cell_desired_w(p);
      int have = gap * (p.col_span - 1);
      for (int c = p.col; c < p.col + p.col_span && c < ncols; ++c) have += natural[static_cast<size_t>(c)];
      if (have < w) {
        int deficit = w - have;
        int cols = std::min(p.col_span, ncols - p.col);
        const int each = deficit / std::max(1, cols);
        const int rem = deficit % std::max(1, cols);
        for (int i = 0; i < cols; ++i) {
          natural[static_cast<size_t>(p.col + i)] += each + (i < rem ? 1 : 0);
        }
      }
    }
    for (int c = 0; c < ncols; ++c) {
      min_w[static_cast<size_t>(c)] = std::min(min_w[static_cast<size_t>(c)], 400);
      natural[static_cast<size_t>(c)] = std::clamp(natural[static_cast<size_t>(c)], min_w[static_cast<size_t>(c)], 400);
      if (c < static_cast<int>(col_spec.size()) && col_spec[static_cast<size_t>(c)] > 0) {
        const int spec = std::clamp(col_spec[static_cast<size_t>(c)], kMinTabCols, 400);
        natural[static_cast<size_t>(c)] = std::max(natural[static_cast<size_t>(c)], spec);
        min_w[static_cast<size_t>(c)] = std::max(min_w[static_cast<size_t>(c)], spec);
      }
    }

    const bool definite_w = st.width >= 0;
    std::vector<int> widths(static_cast<size_t>(ncols), kMinTabCols);
    for (int c = 0; c < ncols; ++c) widths[static_cast<size_t>(c)] = natural[static_cast<size_t>(c)];
    if (definite_w && st.table_fixed && tavail > gaps_w) {
      // Fixed layout: cell widths in the first row size the columns; the
      // remaining width is shared equally by the auto columns.
      std::vector<int> fixed_w(static_cast<size_t>(ncols), 0);
      for (const TablePlace& p : places) {
        if (p.row != 0 || p.style.width < 0) continue;
        const ComputedStyle& cs = p.style;
        int wspec = cs.box_sizing == BoxSizing::BorderBox ? cs.width : cs.width + cell_fixed_extras(cs);
        wspec = std::clamp(wspec, 1, 400);
        const int cols = std::min(p.col_span, ncols - p.col);
        const int each = wspec / std::max(1, cols);
        const int rem = wspec % std::max(1, cols);
        for (int i = 0; i < cols; ++i) {
          if (fixed_w[static_cast<size_t>(p.col + i)] == 0) fixed_w[static_cast<size_t>(p.col + i)] = each + (i < rem ? 1 : 0);
        }
      }
      int fixed_sum = 0;
      int auto_cols = 0;
      for (int c = 0; c < ncols; ++c) {
        if (fixed_w[static_cast<size_t>(c)] > 0) fixed_sum += fixed_w[static_cast<size_t>(c)];
        else ++auto_cols;
      }
      const int remaining = std::max(0, tavail - gaps_w - fixed_sum);
      const int each = auto_cols > 0 ? remaining / auto_cols : 0;
      int rem = auto_cols > 0 ? remaining % auto_cols : 0;
      for (int c = 0; c < ncols; ++c) {
        if (fixed_w[static_cast<size_t>(c)] > 0) {
          widths[static_cast<size_t>(c)] = fixed_w[static_cast<size_t>(c)];
        } else {
          widths[static_cast<size_t>(c)] = std::max(1, each + (rem > 0 ? 1 : 0));
          if (rem > 0) --rem;
        }
      }
    }
    int sum = 0;
    for (int w : widths) sum += w;
    if (definite_w && !st.table_fixed) {
      const int extra = tavail - gaps_w - sum;
      if (extra > 0) {
        // Spread a definite table width over the columns in proportion to
        // their natural widths.
        const int safe_sum = std::max(1, sum);
        int added = 0;
        for (int c = 0; c < ncols; ++c) {
          const int add = static_cast<int>(static_cast<long long>(extra) * widths[static_cast<size_t>(c)] / safe_sum);
          widths[static_cast<size_t>(c)] += add;
          added += add;
        }
        int rem = extra - added;
        for (int c = 0; rem > 0 && c < ncols; ++c, --rem) ++widths[static_cast<size_t>(c)];
        sum += extra;
      }
    }
    if (sum + gaps_w > tavail) {
      // Shrink flexible width above each column's minimum-content width;
      // columns holding long labels keep their words intact while wide list
      // columns absorb the squeeze and wrap.
      int min_sum = 0;
      for (int c = 0; c < ncols; ++c) min_sum += min_w[static_cast<size_t>(c)];
      const int budget = std::max(ncols * kMinTabCols, tavail - gaps_w);
      if (min_sum > budget) {
        // The table cannot fit even at minimum content widths; fall back to
        // proportional shrink so the grid still respects its available width.
        const double scale = static_cast<double>(budget) / static_cast<double>(std::max(1, sum));
        sum = 0;
        for (int c = 0; c < ncols; ++c) {
          widths[static_cast<size_t>(c)] =
              std::max(kMinTabCols, static_cast<int>(std::floor(static_cast<double>(widths[static_cast<size_t>(c)]) * scale)));
          sum += widths[static_cast<size_t>(c)];
        }
        while (sum > budget) {
          int widest = 0;
          for (int c = 1; c < ncols; ++c) {
            if (widths[static_cast<size_t>(c)] > widths[static_cast<size_t>(widest)]) widest = c;
          }
          if (widths[static_cast<size_t>(widest)] <= 1) break;
          --widths[static_cast<size_t>(widest)];
          --sum;
        }
      }
      const int target = std::max(budget, min_sum);
      int excess = sum - target;
      int slack = sum - min_sum;
      if (excess > 0 && slack > 0) {
        if (excess >= slack) {
          for (int c = 0; c < ncols; ++c) widths[static_cast<size_t>(c)] = min_w[static_cast<size_t>(c)];
          sum = min_sum;
        } else {
          int removed = 0;
          for (int c = 0; c < ncols; ++c) {
            const int room = widths[static_cast<size_t>(c)] - min_w[static_cast<size_t>(c)];
            const int cut = static_cast<int>(static_cast<long long>(excess) * room / std::max(1, slack));
            widths[static_cast<size_t>(c)] -= cut;
            removed += cut;
          }
          while (removed < excess) {
            int pick = -1;
            int best_room = 0;
            for (int c = 0; c < ncols; ++c) {
              const int room = widths[static_cast<size_t>(c)] - min_w[static_cast<size_t>(c)];
              if (room > best_room) {
                best_room = room;
                pick = c;
              }
            }
            if (pick < 0) break;
            --widths[static_cast<size_t>(pick)];
            ++removed;
          }
          sum -= removed;
        }
      }
    }
    auto col_x = [&](int c) {
      int x = 0;
      for (int k = 0; k < c && k < ncols; ++k) x += widths[static_cast<size_t>(k)] + gap;
      return x;
    };
    auto span_width = [&](int c, int span) {
      int w = 0;
      const int cnt = std::min(span, ncols - c);
      for (int k = 0; k < cnt; ++k) w += widths[static_cast<size_t>(c + k)];
      return w + gap * std::max(0, cnt - 1);
    };
    int grid_w = gaps_w;
    for (int w : widths) grid_w += w;

    // Lay out cell content.
    for (TablePlace& p : places) {
      const int w = span_width(p.col, p.col_span);
      p.lines = layout_cell(p.node, p.style, w, depth, cellpad);
    }
    // Row heights, honouring spanned cells and explicit cell heights.
    std::vector<int> row_h(static_cast<size_t>(nrows), 0);
    auto cell_min_h = [&](const TablePlace& p) {
      int need = static_cast<int>(p.lines.size());
      if (p.style.height >= 0) {
        const int b = (p.style.border_top.visible() ? 1 : 0) + (p.style.border_bottom.visible() ? 1 : 0);
        int h = p.style.height;
        if (p.style.box_sizing == BoxSizing::ContentBox) h += p.style.padding_top + p.style.padding_bottom + b;
        need = std::max(need, h);
      }
      if (p.style.min_height > 0) need = std::max(need, p.style.min_height);
      return std::max(0, need);
    };
    for (const TablePlace& p : places) {
      if (p.row_span != 1) continue;
      row_h[static_cast<size_t>(p.row)] = std::max(row_h[static_cast<size_t>(p.row)], cell_min_h(p));
    }
    for (const TablePlace& p : places) {
      if (p.row_span <= 1) continue;
      const int need = cell_min_h(p);
      int have = row_gap * (p.row_span - 1);
      for (int r = p.row; r < p.row + p.row_span && r < nrows; ++r) have += row_h[static_cast<size_t>(r)];
      if (need > have) {
        const int target = std::min(nrows - 1, p.row + p.row_span - 1);
        row_h[static_cast<size_t>(target)] += need - have;
      }
    }
    // Cells with a background need at least one row to paint it.
    for (const TablePlace& p : places) {
      if (!(p.style.own_bg && p.style.bg.v >= 0)) continue;
      if (p.style.empty_cells_hide && p.empty) continue;
      for (int r = p.row; r < p.row + p.row_span && r < nrows; ++r) {
        if (row_h[static_cast<size_t>(r)] == 0) row_h[static_cast<size_t>(r)] = 1;
      }
    }
    // Reserve a border row at every table row boundary that carries a
    // visible horizontal cell border, then compute row positions.
    std::vector<bool> boundary(static_cast<size_t>(nrows) + 1, false);
    bool any_border = false;
    for (const TablePlace& p : places) {
      if (p.style.border_top.visible()) { boundary[static_cast<size_t>(p.row)] = true; any_border = true; }
      if (p.style.border_bottom.visible()) { boundary[static_cast<size_t>(p.row + p.row_span)] = true; any_border = true; }
      if (p.style.border_left.visible() || p.style.border_right.visible()) any_border = true;
    }
    std::vector<int> row_top(static_cast<size_t>(nrows), 0);
    std::vector<int> boundary_y(static_cast<size_t>(nrows) + 1, -1);
    int yy = 0;
    for (int r = 0; r < nrows; ++r) {
      if (boundary[static_cast<size_t>(r)]) {
        boundary_y[static_cast<size_t>(r)] = yy;
        ++yy;
      }
      row_top[static_cast<size_t>(r)] = yy;
      yy += row_h[static_cast<size_t>(r)];
      if (r + 1 < nrows && row_gap > 0) yy += row_gap;
    }
    if (boundary[static_cast<size_t>(nrows)]) {
      boundary_y[static_cast<size_t>(nrows)] = yy;
      ++yy;
    }
    const int grid_h = std::max(0, yy);
    std::vector<PageLine> grid_lines(static_cast<size_t>(grid_h));

    auto cell_bottom = [&](int r, int span) {
      const int last = std::min(nrows - 1, r + span - 1);
      return row_top[static_cast<size_t>(last)] + row_h[static_cast<size_t>(last)];
    };
    auto cell_outer_y = [&](int r) {
      return row_top[static_cast<size_t>(r)] - (boundary[static_cast<size_t>(r)] ? 1 : 0);
    };
    auto cell_outer_bottom = [&](int r, int span) {
      const int b = std::min(nrows, r + span);
      return cell_bottom(r, span) + (boundary[static_cast<size_t>(b)] ? 1 : 0);
    };
    auto cell_x = [&](const TablePlace& p, int w) {
      int x = col_x(p.col);
      if (st.rtl) x = std::max(0, grid_w - (x + w));
      return x;
    };

    // Paint cell backgrounds first, then borders, then overlay the text.
    for (const TablePlace& p : places) {
      if (!(p.style.own_bg && p.style.bg.v >= 0)) continue;
      if (p.style.empty_cells_hide && p.empty) continue;
      const int w = span_width(p.col, p.col_span);
      const int x = cell_x(p, w);
      const int y = cell_outer_y(p.row);
      const int h = cell_outer_bottom(p.row, p.row_span) - y;
      fill_table_rect_bg(grid_lines, x, y, w, h, p.style.paint_bg);
    }

    for (const TablePlace& p : places) {
      const int w = span_width(p.col, p.col_span);
      const int x = cell_x(p, w);
      const bool has_bg = p.style.own_bg && p.style.bg.v >= 0 && !(p.style.empty_cells_hide && p.empty);
      const int y0 = row_top[static_cast<size_t>(p.row)];
      const int span_h = cell_bottom(p.row, p.row_span) - y0;
      const int content_h = static_cast<int>(p.lines.size());
      const int y = y0 + cell_valign_offset(p.style.vertical_align, span_h, content_h);
      overlay_cell_lines(grid_lines, p.lines, x, y, cell_bottom(p.row, p.row_span), has_bg, p.style.paint_bg);
      if (p.node != nullptr && style_is_scroll_container(p.style)) {
        update_scroll_box_position(p.node, scope_x_off() + x, scope_base_y() + y, w, span_h);
      }
    }

    if (any_border && grid_w > 0) {
      // Rasterise the border strokes into horizontal/vertical masks, then
      // derive per-cell edge bits so shared collapsed borders merge into
      // single lines and junctions.
      const size_t gw = static_cast<size_t>(grid_w);
      const size_t total = static_cast<size_t>(grid_h) * gw;
      std::vector<unsigned char> hmask(total, 0);
      std::vector<unsigned char> vmask(total, 0);
      std::vector<term::Style> mstyle(total);
      if (st.border_collapse) {
        // CSS 2.1 collapsed-border conflict resolution: hidden suppresses the
        // edge, then wider wins, then stronger style wins; earlier cells
        // (left/top) win a complete tie.
        struct EdgeCandidate {
          bool valid = false;
          bool hidden = false;
          int width = 0;
          int rank = 0;
          term::Style style;
        };
        auto style_rank = [](BorderStyle s) -> int {
          switch (s) {
            case BorderStyle::Hidden: return 10;
            case BorderStyle::Double: return 8;
            case BorderStyle::Solid: return 7;
            case BorderStyle::Dashed: return 6;
            case BorderStyle::Dotted: return 5;
            case BorderStyle::Ridge: return 4;
            case BorderStyle::Outset: return 3;
            case BorderStyle::Groove: return 2;
            case BorderStyle::Inset: return 1;
            case BorderStyle::None: return 0;
          }
          return 0;
        };
        auto better = [](const EdgeCandidate& cand, const EdgeCandidate& cur) -> bool {
          if (!cur.valid) return true;
          if (cand.hidden != cur.hidden) return cand.hidden;
          if (cur.hidden) return false;
          if (cand.width != cur.width) return cand.width > cur.width;
          if (cand.rank != cur.rank) return cand.rank > cur.rank;
          return false;
        };
        std::vector<EdgeCandidate> hcand(total), vcand(total);
        auto make_cand = [&](const BorderSide& side, const ComputedStyle& cs) -> EdgeCandidate {
          EdgeCandidate c;
          c.hidden = side.style == BorderStyle::Hidden;
          c.valid = c.hidden || side.visible();
          if (!c.valid) return c;
          c.width = std::max(0, side.width);
          c.rank = style_rank(side.style);
          c.style = border_style(side, cs);
          c.style.bg = cs.paint_bg;
          return c;
        };
        auto merge_h = [&](int y, int x0, int x1, const EdgeCandidate& c) {
          if (!c.valid || y < 0 || y >= grid_h) return;
          const int lo = std::max(0, x0);
          const int hi = std::min(grid_w - 1, x1);
          for (int col = lo; col <= hi; ++col) {
            EdgeCandidate& cur = hcand[static_cast<size_t>(y) * gw + static_cast<size_t>(col)];
            if (better(c, cur)) cur = c;
          }
        };
        auto merge_v = [&](int col, int y0, int y1, const EdgeCandidate& c) {
          if (!c.valid || col < 0 || col >= grid_w) return;
          const int lo = std::max(0, y0);
          const int hi = std::min(grid_h - 1, y1);
          for (int y = lo; y <= hi; ++y) {
            EdgeCandidate& cur = vcand[static_cast<size_t>(y) * gw + static_cast<size_t>(col)];
            if (better(c, cur)) cur = c;
          }
        };
        for (const TablePlace& p : places) {
          const int w = span_width(p.col, p.col_span);
          const int x = cell_x(p, w);
          const int lx = (gap == 0 && p.col > 0) ? std::max(0, x - 1) : x;
          const int rx = x + w - 1;
          const int oy = cell_outer_y(p.row);
          const int ob = cell_outer_bottom(p.row, p.row_span) - 1;
          const int btop = boundary[static_cast<size_t>(p.row)] ? boundary_y[static_cast<size_t>(p.row)] : -1;
          const int bbot = boundary[static_cast<size_t>(std::min(nrows, p.row + p.row_span))]
                               ? boundary_y[static_cast<size_t>(std::min(nrows, p.row + p.row_span))]
                               : -1;
          if (btop >= 0) merge_h(btop, x, x + w - 1, make_cand(p.style.border_top, p.style));
          if (bbot >= 0) merge_h(bbot, x, x + w - 1, make_cand(p.style.border_bottom, p.style));
          merge_v(lx, oy, ob, make_cand(p.style.border_left, p.style));
          merge_v(rx, oy, ob, make_cand(p.style.border_right, p.style));
        }
        for (size_t i = 0; i < total; ++i) {
          if (hcand[i].valid && !hcand[i].hidden) {
            hmask[i] = 1;
            mstyle[i] = hcand[i].style;
          }
          if (vcand[i].valid && !vcand[i].hidden) {
            vmask[i] = 1;
            if (!hmask[i]) mstyle[i] = vcand[i].style;
          }
        }
      } else {
        auto mark_h = [&](int col, int y, const term::Style& bs) {
          if (col < 0 || col >= grid_w || y < 0 || y >= grid_h) return;
          const size_t idx = static_cast<size_t>(y) * gw + static_cast<size_t>(col);
          hmask[idx] = 1;
          mstyle[idx] = bs;
        };
        auto mark_v = [&](int col, int y, const term::Style& bs) {
          if (col < 0 || col >= grid_w || y < 0 || y >= grid_h) return;
          const size_t idx = static_cast<size_t>(y) * gw + static_cast<size_t>(col);
          vmask[idx] = 1;
          mstyle[idx] = bs;
        };
        for (const TablePlace& p : places) {
          const int w = span_width(p.col, p.col_span);
          const int x = cell_x(p, w);
          const bool bl = p.style.border_left.visible();
          const bool br = p.style.border_right.visible();
          const bool bt = p.style.border_top.visible();
          const bool bb = p.style.border_bottom.visible();
          if (!bl && !br && !bt && !bb) continue;
          const int lx = x;
          const int rx = x + w - 1;
          const int oy = cell_outer_y(p.row);
          const int ob = cell_outer_bottom(p.row, p.row_span) - 1;
          const int btop = boundary[static_cast<size_t>(p.row)] ? boundary_y[static_cast<size_t>(p.row)] : -1;
          const int bbot = boundary[static_cast<size_t>(std::min(nrows, p.row + p.row_span))]
                               ? boundary_y[static_cast<size_t>(std::min(nrows, p.row + p.row_span))]
                               : -1;
          if (bt && btop >= 0) {
            term::Style bs = border_style(p.style.border_top, p.style);
            bs.bg = p.style.paint_bg;
            const int hx0 = std::max(0, x);
            const int hx1 = std::min(grid_w - 1, x + w - 1);
            for (int col = hx0; col <= hx1; ++col) mark_h(col, btop, bs);
          }
          if (bb && bbot >= 0) {
            term::Style bs = border_style(p.style.border_bottom, p.style);
            bs.bg = p.style.paint_bg;
            const int hx0 = std::max(0, x);
            const int hx1 = std::min(grid_w - 1, x + w - 1);
            for (int col = hx0; col <= hx1; ++col) mark_h(col, bbot, bs);
          }
          auto vline = [&](int col, const BorderSide& side) {
            if (col < 0 || col >= grid_w) return;
            term::Style bs = border_style(side, p.style);
            bs.bg = p.style.paint_bg;
            for (int y = std::max(0, oy); y <= std::min(grid_h - 1, ob); ++y) mark_v(col, y, bs);
          };
          if (bl) vline(lx, p.style.border_left);
          if (br) vline(rx, p.style.border_right);
        }
      }
      auto glyph_for = [](unsigned char m) -> char32_t {
        const bool up = (m & 1) != 0, down = (m & 2) != 0, left = (m & 4) != 0, right = (m & 8) != 0;
        if (up && down && left && right) return U'\u253C';
        if (up && down && left) return U'\u2524';
        if (up && down && right) return U'\u251C';
        if (up && left && right) return U'\u2534';
        if (down && left && right) return U'\u252C';
        if (up && left) return U'\u2518';
        if (up && right) return U'\u2514';
        if (down && left) return U'\u2510';
        if (down && right) return U'\u250C';
        if (up && down) return U'\u2502';
        if (left && right) return U'\u2500';
        if (up || down) return U'\u2502';
        return U'\u2500';
      };
      for (int y = 0; y < grid_h; ++y) {
        int col = 0;
        while (col < grid_w) {
          const size_t idx = static_cast<size_t>(y) * gw + static_cast<size_t>(col);
          const bool has_h = hmask[idx] != 0;
          const bool has_v = vmask[idx] != 0;
          if (!has_h && !has_v) { ++col; continue; }
          auto bits_at = [&](int cx, int cy) -> unsigned char {
            const size_t ci = static_cast<size_t>(cy) * gw + static_cast<size_t>(cx);
            unsigned char m = 0;
            if (hmask[ci] != 0) {
              if (cx > 0 && hmask[ci - 1] != 0) m |= 4;
              if (cx + 1 < grid_w && hmask[ci + 1] != 0) m |= 8;
            }
            if (vmask[ci] != 0) {
              if (cy > 0 && vmask[ci - gw] != 0) m |= 1;
              if (cy + 1 < grid_h && vmask[ci + gw] != 0) m |= 2;
            }
            return m;
          };
          const char32_t ch = glyph_for(bits_at(col, y));
          const term::Style stl = mstyle[idx];
          std::string text;
          int endc = col;
          while (endc < grid_w) {
            const size_t ei = static_cast<size_t>(y) * gw + static_cast<size_t>(endc);
            if (hmask[ei] == 0 && vmask[ei] == 0) break;
            if (glyph_for(bits_at(endc, y)) != ch || mstyle[ei].fg.v != stl.fg.v || mstyle[ei].bg.v != stl.bg.v) break;
            term::append_utf8(text, ch);
            ++endc;
          }
          PageRun run;
          run.text = std::move(text);
          run.style = stl;
          place_run_at(grid_lines[static_cast<size_t>(y)], col, run);
          col = endc;
        }
      }
    }

    // Captions are laid out into their own sinks so the table frame and
    // background wrap only the grid.
    cur_flow_ = saved_flow;
    auto render_caption = [&](const Node* cap, std::vector<PageLine>& dst) {
      ComputedStyle cst = compute_style(*cap, st);
      Flow cf;
      cf.base = tbase;
      cf.avail = tavail;
      cf.align = cst.align == TextAlign::Left ? TextAlign::Center : cst.align;
      cf.nowrap = cst.nowrap;
      cf.pre_space = cst.pre_space;
      cf.text_wrap = cst.text_wrap;
      cf.rtl = cst.rtl;
      cf.bg = cst.paint_bg;
      cur_flow_ = cf;
      std::vector<PageLine>* cap_saved_out = out_;
      out_ = &dst;
      pend_.clear();
      walk_children(cap, cst, depth + 1);
      flush();
      out_ = cap_saved_out;
      cur_flow_ = saved_flow;
      pend_.clear();
    };
    for (const Node* cap : captions) {
      ComputedStyle cst = compute_style(*cap, st);
      if (!cst.caption_bottom) render_caption(cap, top_caps);
      else render_caption(cap, bottom_caps);
    }
    for (size_t i = 0; i < grid_lines.size(); ++i) {
      trim_table_line_spaces(grid_lines[i]);
      if (tbase > 0) {
        PageLine shifted;
        PageRun pad;
        pad.text.assign(static_cast<size_t>(tbase), ' ');
        pad.style.bg = parent_flow.bg;
        shifted.runs.push_back(std::move(pad));
        for (auto& r : grid_lines[i].runs) shifted.runs.push_back(std::move(r));
        out_->push_back(std::move(shifted));
      } else {
        out_->push_back(std::move(grid_lines[i]));
      }
    }
    cur_flow_ = saved_flow;
    used_w = std::max(1, grid_w + tbase);
  }

  static bool float_replaced_like(const Node* n, const ComputedStyle& st) {
    if (n == nullptr) return false;
    if (n->ns == Namespace::Svg) return true;
    if (n->ns != Namespace::Html) return false;
    const std::string& t = n->name;
    if (t == "img" || t == "input" || t == "select" || t == "button" || t == "textarea" || t == "svg" ||
        t == "object" || t == "iframe" || t == "canvas" || t == "video" || t == "audio") return true;
    return st.display == Display::Table;
  }

  // Renders an out-of-flow element (float, absolute, fixed) in an isolated
  // BFC sink and returns its trimmed lines.
  std::vector<PageLine> render_out_of_flow_box(const Node* n, const ComputedStyle& st, const ComputedStyle& pst,
                                               int cf_avail, int depth) {
    BfcCtx fbfc;
    std::vector<PageLine> sink;
    std::vector<PageLine>* saved_out = out_;
    const Flow saved_flow = cur_flow_;
    out_ = &sink;
    pend_.clear();
    Flow cf;
    cf.base = 0;
    cf.avail = std::max(1, cf_avail);
    cf.align = (st.rtl && st.align == TextAlign::Left) ? TextAlign::Right : st.align;
    cf.align_last = st.align_last;
    cf.text_justify = st.text_justify;
    cf.rtl = st.rtl;
    cf.first_indent = st.text_indent;
    cf.line_height = st.line_height;
    cf.nowrap = st.nowrap;
    cf.pre_space = st.pre_space;
    cf.text_wrap = st.text_wrap;
    cf.break_anywhere = st.break_anywhere;
    cf.word_spacing = st.word_spacing;
    cf.rtl = st.rtl;
    cf.bg = st.paint_bg;
    cur_flow_ = cf;
    scopes_.push_back(LayoutScope{&fbfc, 0, 0});
    const Node* saved_root = out_of_flow_root_;
    const ComputedStyle* saved_root_style = out_of_flow_root_style_;
    out_of_flow_root_ = n;
    out_of_flow_root_style_ = &st;
    walk_node(n, pst, depth);
    out_of_flow_root_style_ = saved_root_style;
    out_of_flow_root_ = saved_root;
    flush();
    scopes_.pop_back();
    composite_layers(sink, fbfc.layers);
    out_ = saved_out;
    cur_flow_ = saved_flow;
    pend_.clear();
    if (!style_has_transform(st)) {
      size_t first = 0;
      while (first < sink.size() && line_blank(sink[first])) ++first;
      size_t last = sink.size();
      while (last > first && line_blank(sink[last - 1])) --last;
      if (first > 0 || last < sink.size()) {
        sink = std::vector<PageLine>(std::make_move_iterator(sink.begin() + static_cast<std::ptrdiff_t>(first)),
                                     std::make_move_iterator(sink.begin() + static_cast<std::ptrdiff_t>(last)));
      }
    }
    return sink;
  }

  // Renders an absolutely or fixed positioned element out of flow and queues
  // it as an overlay layer. Absolute boxes use the nearest positioned scope.
  void render_absolute(const Node* n, const ComputedStyle& st, const ComputedStyle& pst, const Flow& flow, int depth) {
    // A hidden out-of-flow box (visibility:hidden) paints nothing and must not
    // expand the page's line bounds through an overlay layer.
    if (!st.visible) return;
    flush();
    const bool fixed = st.position == Position::Fixed;
    if (fixed) scroll_dependent_ = true;
    const int ml = std::max(0, st.margin_left);
    const int mr = std::max(0, st.margin_right);
    const int box_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    LayoutScope positioned_copy;
    const LayoutScope* positioned = nullptr;
    if (!fixed) {
      for (auto it = scopes_.rbegin(); it != scopes_.rend(); ++it) {
        if (it->positioned) {
          positioned_copy = *it;
          positioned = &positioned_copy;
          break;
        }
      }
    }
    const int cb_w = fixed ? width_ : positioned != nullptr ? std::max(1, positioned->cb_w) : width_;
    int avail = std::max(1, cb_w - ml - mr);
    if (!fixed && st.has_left && st.has_right) {
      avail = std::max(1, cb_w - ml - mr - std::max(0, st.left) - std::max(0, st.right));
    }
    int content_avail = avail;
    if (st.width >= 0) {
      const int wspec = st.box_sizing == BoxSizing::BorderBox ? st.width + ml + mr : st.width + box_h + ml + mr;
      content_avail = std::clamp(wspec, 1, cb_w);
    } else if (!(st.has_left && st.has_right) && !float_replaced_like(n, st)) {
      const int est = estimate_width_styled(n, st, depth + 1) + std::max(0, st.padding_right) + mr +
                      (st.border_right.visible() ? 1 : 0);
      content_avail = std::clamp(est, 1, avail);
    }
    std::vector<PageLine> sink = render_out_of_flow_box(n, st, pst, content_avail, depth);
    if (sink.empty()) return;
    int w = 0;
    for (const PageLine& ln : sink) w = std::max(w, line_cells_used(ln));
    if (st.width >= 0) {
      w = std::max(w, st.box_sizing == BoxSizing::BorderBox ? st.width : st.width + box_h);
    }
    w = std::clamp(w, 1, cb_w);
    int h = static_cast<int>(sink.size());
    // Content positioned entirely above the page (for example a skip link
    // parked at top:-9999px) is offscreen and must not be clamped onto row 0;
    // partially visible boxes lose only their clipped top rows.
    const auto crop_above_top = [&](int y) -> bool {
      if (y >= 0) return true;
      const int drop = -y;
      if (drop >= static_cast<int>(sink.size())) return false;
      sink.erase(sink.begin(), sink.begin() + static_cast<std::ptrdiff_t>(drop));
      h = static_cast<int>(sink.size());
      return true;
    };
    if (fixed) {
      int y = 0;
      if (st.has_top) y = st.top;
      else if (st.has_bottom) y = std::max(0, viewport_rows_ - st.bottom - h);
      if (!crop_above_top(y)) return;
      if (y < 0) y = 0;
      int x = 0;
      if (st.has_left) x = st.left;
      else if (st.has_right) x = std::max(0, width_ - st.right - w);
      x = std::clamp(x, 0, std::max(0, width_ - 1));
      add_box_info(n, x, y, w, h, 0, 0, w, h, false, true);
      ScrollLayer layer;
      layer.node = n;
      layer.sticky = false;
      layer.y = y;
      layer.x = x;
      layer.z = st.z_index_auto ? 1 : (st.z_index >= 0 ? st.z_index + 1 : st.z_index);
      layer.lines = std::move(sink);
      scroll_layers_.push_back(std::move(layer));
      return;
    }
    if (scopes_.empty() || scopes_.back().bfc == nullptr) return;
    const LayoutScope& owner = scopes_.back();
    const int cb_x = positioned != nullptr ? positioned->cb_x : 0;
    const int cb_y = positioned != nullptr ? positioned->cb_y : 0;
    const int cb_h = positioned != nullptr && positioned->cb_h >= 0 ? positioned->cb_h : viewport_rows_;
    const int static_x = owner.x_off + flow.base;
    const int static_y = owner.base_y + static_cast<int>(out_->size());
    int y = static_y;
    if (st.has_top) y = cb_y + st.top;
    else if (st.has_bottom) y = cb_y + cb_h - st.bottom - h;
    if (!crop_above_top(y)) return;
    if (y < 0) y = 0;
    int x = static_x;
    if (st.has_left) x = cb_x + st.left;
    else if (st.has_right) x = cb_x + cb_w - st.right - w;
    x = std::max(0, x);
    add_box_info(n, x, y, w, h, 0, 0, w, h, false, false);
    FloatLayer layer;
    layer.y = y;
    layer.x = x;
    layer.z = st.z_index_auto ? 1 : (st.z_index >= 0 ? st.z_index + 1 : st.z_index);
    layer.lines = std::move(sink);
    BfcCtx* target = owner.bfc;
    if (fixed) target = &page_bfc_;
    else if (positioned != nullptr) target = positioned->bfc;
    else target = &page_bfc_;
    if (target != nullptr) target->layers.push_back(std::move(layer));
  }

  // Positions an already-rendered floated box among the containing block's
  // existing floats and queues it as a layer on the enclosing BFC.
  void place_float_lines(const ComputedStyle& st, const Flow& flow, std::vector<PageLine>&& sink) {
    if (sink.empty()) return;
    const bool on_left = st.float_mode != FloatMode::Right;
    const int ml = std::max(0, st.margin_left);
    const int mr = std::max(0, st.margin_right);
    const int box_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    int float_w = 0;
    for (const PageLine& ln : sink) float_w = std::max(float_w, line_cells_used(ln));
    if (st.width >= 0) {
      const int spec_inner = st.box_sizing == BoxSizing::BorderBox ? st.width : st.width + box_h;
      float_w = std::max(float_w, spec_inner);
    }
    // Sink lines already include the left margin (and padding/border); only
    // the right margin lies outside them.
    (void)ml;
    const int outer_w = float_w + mr;
    const int float_h = static_cast<int>(sink.size());
    if (scopes_.empty() || scopes_.back().bfc == nullptr) return;
    const LayoutScope& sc = scopes_.back();
    const int cur_y = sc.base_y + static_cast<int>(out_->size());
    int y = cur_y;
    if (st.clear_mode != ClearMode::None) y = clear_target_y(y, st.clear_mode);
    const int cb_left = sc.x_off + flow.base;
    const int cb_right = cb_left + std::max(1, flow.avail);
    const int w = std::min(std::max(1, outer_w), std::max(1, cb_right - cb_left));
    auto overlaps_v = [&](const FloatRect& f, int y0, int h) { return y0 < f.bottom && y0 + h > f.top; };
    int x = cb_left;
    for (int guard = 0; guard < 20000; ++guard) {
      int cx = on_left ? cb_left : cb_right - w;
      for (int pass = 0; pass < 64; ++pass) {
        bool moved = false;
        for (const FloatRect& f : sc.bfc->floats) {
          if (!overlaps_v(f, y, float_h)) continue;
          if (cx < f.right && cx + w > f.left) {
            cx = on_left ? f.right : f.left - w;
            moved = true;
          }
        }
        if (!moved) break;
      }
      if (cx >= cb_left && cx + w <= cb_right) {
        x = cx;
        break;
      }
      int next_y = -1;
      for (const FloatRect& f : sc.bfc->floats) {
        if (!overlaps_v(f, y, float_h)) continue;
        if (next_y < 0 || f.bottom < next_y) next_y = f.bottom;
      }
      if (next_y <= y) {
        x = std::max(cb_left, std::min(cx, cb_right - w));
        break;
      }
      y = next_y;
      if (guard == 19999) x = std::max(cb_left, std::min(cx, cb_right - w));
    }
    x = std::max(cb_left, x);
    FloatRect fr;
    fr.top = y;
    fr.bottom = y + float_h;
    fr.left = x;
    fr.right = x + w;
    fr.left_side = on_left;
    sc.bfc->floats.push_back(fr);
    FloatLayer layer;
    layer.y = y;
    layer.x = x;
    layer.lines = std::move(sink);
    sc.bfc->layers.push_back(std::move(layer));
  }

  // Renders a floated element into an isolated BFC, measures it, finds its
  // position among the containing block's existing floats, and queues it as a
  // layer on the enclosing BFC.
  void render_float(const Node* n, const ComputedStyle& st, const ComputedStyle& pst, const Flow& flow, int depth) {
    flush();
    const int ml = std::max(0, st.margin_left);
    const int mr = std::max(0, st.margin_right);
    const int box_h = std::max(0, st.padding_left) + std::max(0, st.padding_right) +
                      (st.border_left.visible() ? 1 : 0) + (st.border_right.visible() ? 1 : 0);
    const int avail = std::max(1, flow.avail - ml - mr);
    int content_avail = avail;
    if (st.width >= 0) {
      const int wspec = st.box_sizing == BoxSizing::BorderBox ? st.width + ml + mr
                                                              : st.width + box_h + ml + mr;
      content_avail = std::clamp(wspec, 1, std::max(1, flow.avail));
    } else if (!float_replaced_like(n, st)) {
      const int est = estimate_width(n, st, depth + 1) + std::max(0, st.padding_right) + mr +
                      (st.border_right.visible() ? 1 : 0);
      content_avail = std::clamp(est, 1, avail);
    }
    std::vector<PageLine> sink = render_out_of_flow_box(n, st, pst, content_avail, depth);
    place_float_lines(st, flow, std::move(sink));
  }

  // Floated list items (navbars/footer icon rows) leave the list flow and sit
  // beside each other. Render the item's block box into an isolated BFC and
  // prepend its list marker like a normal item.
  void render_float_list_item(const Node* li, const ComputedStyle& cs, const ComputedStyle& list_st,
                              const Flow& flow, int depth, int marker_col, const std::string& marker,
                              const ComputedStyle& marker_st, const std::vector<PageRun>& image_runs,
                              int image_w) {
    flush();
    const int ml = std::max(0, cs.margin_left);
    const int mr = std::max(0, cs.margin_right);
    const int box_h = std::max(0, cs.padding_left) + std::max(0, cs.padding_right) +
                      (cs.border_left.visible() ? 1 : 0) + (cs.border_right.visible() ? 1 : 0);
    const int avail = std::max(1, flow.avail - ml - mr);
    const bool show_image = marker_st.visible && image_w > 0 && !image_runs.empty();
    const int mw = show_image ? image_w : cells_of(marker);
    const bool show_marker = marker_st.visible && (show_image || !marker.empty());
    auto append_marker = [&](PageLine& line) {
      if (!show_marker) return;
      if (show_image) {
        for (const PageRun& ir : image_runs) line.runs.push_back(ir);
      } else {
        PageRun mrk;
        mrk.text = marker;
        mrk.style = run_style(marker_st);
        line.runs.push_back(std::move(mrk));
      }
    };
    int content_avail = avail;
    if (cs.width >= 0) {
      const int wspec = cs.box_sizing == BoxSizing::BorderBox ? cs.width + ml + mr
                                                              : cs.width + box_h + ml + mr;
      content_avail = std::clamp(wspec, 1, std::max(1, flow.avail));
    } else {
      const int est = estimate_width_styled(li, cs, depth + 1) + std::max(0, cs.padding_right) + mr +
                      (cs.border_right.visible() ? 1 : 0) + marker_col + mw;
      content_avail = std::clamp(est, 1, avail);
    }
    std::vector<PageLine> sub = render_out_of_flow_box(li, cs, list_st, content_avail, depth);
    std::vector<PageLine> sink;
    if (sub.empty()) {
      if (marker_col > 0 || show_marker) {
        PageLine line;
        if (marker_col > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(marker_col), ' ');
          pad.style.bg = flow.bg;
          line.runs.push_back(std::move(pad));
        }
        append_marker(line);
        sink.push_back(std::move(line));
      }
    } else {
      for (size_t i = 0; i < sub.size(); ++i) {
        PageLine line;
        const int left = (i == 0 && show_marker) ? marker_col : marker_col + mw;
        if (left > 0) {
          PageRun pad;
          pad.text.assign(static_cast<size_t>(left), ' ');
          pad.style.bg = flow.bg;
          line.runs.push_back(std::move(pad));
        }
        if (i == 0) append_marker(line);
        for (auto& r : sub[i].runs) line.runs.push_back(std::move(r));
        sink.push_back(std::move(line));
      }
    }
    place_float_lines(cs, flow, std::move(sink));
  }

  // --------------------------------------------------------------- walking
  void walk_children(const Node* n, const ComputedStyle& st, int depth) {
    for (const auto& c : n->children) walk_node(c.get(), st, depth);
  }

  void walk_node(const Node* n, const ComputedStyle& pst, int depth) {
    if (n == nullptr || depth > kMaxDepth || out_->size() > kMaxLines) return;
    if (hidden_nodes_.count(n) != 0) return;
    if (n->type == NodeType::Text) {
      add_text(n->text, pst);
      return;
    }
    if (n->type == NodeType::Document || n->type == NodeType::Fragment) {
      walk_children(n, pst, depth);
      return;
    }
    if (n->type != NodeType::Element) return;
    struct NodeRestore {
      Engine* e;
      const Node* saved;
      ~NodeRestore() { e->cur_node_ = saved; }
    } node_restore{this, cur_node_};
    struct WalkLinkRestore {
      Engine* e;
      int saved;
      ~WalkLinkRestore() { e->cur_link_ = saved; }
    } walk_link_restore{this, cur_link_};
    cur_node_ = n;

    // SVG: a nested <svg> renders as an art block; other SVG-namespace nodes at
    // this level have no text.
    if (n->ns == Namespace::Svg) {
      if (n->name == "svg") {
        const ComputedStyle st = compute_style(*n, pst);
        if (st.display != Display::None) {
          if (n != out_of_flow_root_ && st.float_mode != FloatMode::None && st.position != Position::Absolute &&
              st.position != Position::Fixed) {
            render_float(n, st, pst, cur_flow_, depth);
          } else {
            render_svg(n, st, cur_flow_);
          }
        }
      }
      return;
    }
    if (n->ns != Namespace::Html) {
      const ComputedStyle st = compute_style(*n, pst);
      if (st.display != Display::None) walk_children(n, st, depth + 1);
      return;
    }

    const int walk_cb_cols = std::max(1, cur_flow_.avail);
    const bool is_root_element = n->parent != nullptr && n->parent->type == NodeType::Document;
    const int walk_cb_rows = is_root_element ? viewport_rows_ : (pst.height >= 0 ? pst.height : -1);
    ComputedStyle st = (n == out_of_flow_root_ && out_of_flow_root_style_ != nullptr)
                           ? *out_of_flow_root_style_
                           : compute_style(*n, pst, walk_cb_cols, walk_cb_rows);
    if (st.display == Display::None || st.clip_hidden) return;
    if (n != out_of_flow_root_ && st.display != Display::Contents &&
        (st.position == Position::Absolute || st.position == Position::Fixed)) {
      render_absolute(n, st, pst, cur_flow_, depth);
      return;
    }
    if (n != out_of_flow_root_ && st.float_mode != FloatMode::None && st.display != Display::Contents &&
        st.position != Position::Absolute && st.position != Position::Fixed) {
      render_float(n, st, pst, cur_flow_, depth);
      return;
    }
    apply_counters(st);
    apply_string_set(*n, st);

    const std::string& tag = n->name;

    // Forms: descendants carry this form's index for submission.
    const int saved_form = cur_form_;
    const bool is_form = tag == "form";
    if (is_form) cur_form_ = add_form(*n);
    struct FormRestore {
      Engine* e;
      int saved;
      bool active;
      ~FormRestore() {
        if (active) e->cur_form_ = saved;
      }
    } restore{this, saved_form, is_form};

    if (st.display == Display::Contents) {
      if (tag == "details") setup_details(n);
      walk_children(n, st, depth + 1);
      return;
    }

    if (tag == "details") setup_details(n);
    if (tag == "summary" && summary_markers_.count(n) != 0) {
      emit_generated(*n, st, PseudoElement::Before);
      std::string marker = summary_markers_[n];
      ComputedStyle mst = pseudo_style(*n, st, PseudoElement::Marker);
      if (mst.has_content) marker = mst.display == Display::None ? std::string() : resolve_content(*n, mst);
      if (!marker.empty() && mst.visible && st.visible) push_atom(marker, run_style(mst), -1, -1, false, false);
      walk_children(n, st, depth + 1);
      emit_generated(*n, st, PseudoElement::After);
      return;
    }

    if (tag == "br") {
      ClearMode cm = ClearMode::None;
      if (const std::string* cv = n->attr("clear")) {
        const std::string v = to_lower(trim_view(*cv));
        if (v == "left") cm = ClearMode::Left;
        else if (v == "right") cm = ClearMode::Right;
        else if (v == "all" || v == "both") cm = ClearMode::Both;
      }
      if (cm != ClearMode::None) {
        flush();
        push_break();
        flush();
        clear_shift(cm);
        return;
      }
      push_break();
      return;
    }
    if (tag == "ruby") {
      render_ruby(n, st, depth);
      return;
    }
    if (tag == "q") {
      render_q(n, st, depth);
      return;
    }
    if (tag == "img") {
      render_image(n, st);
      return;
    }
    if (tag == "iframe") {
      render_iframe(n, st, cur_flow_);
      return;
    }
    if (tag == "video") {
      render_video(n, st);
      return;
    }
    if (tag == "input") {
      render_input(n, st);
      return;
    }
    if (tag == "select") {
      render_select(n, st);
      return;
    }
    if (tag == "button") {
      render_button(n, st);
      return;
    }
    if (tag == "textarea") {
      render_textarea(n, st, cur_flow_);
      return;
    }
    if (tag == "isindex") {
      // <isindex> is an ordinary container in the tree; render the search
      // field and then its contents (which follow it for unclosed markup).
      render_isindex(n, st, cur_flow_);
      walk_children(n, st, depth + 1);
      return;
    }
    if (tag == "a") {
      const int link = add_link(*n);
      if (link >= 0) {
        if (st.display == Display::Inline || st.display == Display::Contents) {
          const size_t mark = pend_.size();
          emit_generated(*n, st, PseudoElement::Before);
          walk_children(n, st, depth + 1);
          emit_generated(*n, st, PseudoElement::After);
          for (size_t i = mark; i < pend_.size(); ++i) {
            if (pend_[i].link < 0 && pend_[i].control < 0) pend_[i].link = link;
          }
          return;
        }
        // A block-level or inline-block anchor keeps its link on all content
        // laid out below (e.g. a card link wrapping inline children).
        cur_link_ = link;
        // Fall through to the block/inline-block layout below.
      }
      // <a> without href: ordinary inline element.
    }

    if (st.has_mask && st.visible) {
      bool any_layer = false;
      for (const ImageLayer& layer : st.mask_layers) {
        if (layer.kind == ImageLayer::Kind::None) continue;
        any_layer = true;
        if (layer.kind == ImageLayer::Kind::Gradient) {
          render_gradient_mask_art(st, block_display(st.display));
          return;
        }
        if (layer.kind == ImageLayer::Kind::Url) {
          if (const image::Image* img = find_image_url(layer.url)) {
            render_mask_art(*img, st, block_display(st.display));
            return;
          }
        }
      }
      if (!any_layer && st.has_mask_gradient) {
        render_gradient_mask_art(st, block_display(st.display));
        return;
      }
      if (const image::Image* img = find_mask_image(st)) {
        render_mask_art(*img, st, block_display(st.display));
        return;
      }
    }
    if (st.display == Display::InlineBlock || st.display == Display::InlineFlex || st.display == Display::InlineGrid) {
      BlockContent ikind = BlockContent::Normal;
      if (st.display == Display::InlineFlex) ikind = BlockContent::Flex;
      else if (st.display == Display::InlineGrid) ikind = BlockContent::Grid;
      render_inline_block(n, st, cur_flow_, depth, ikind);
      return;
    }
    const bool blocklike = st.display != Display::Inline;
    if (!blocklike) {
      const int left_x = std::max(0, st.margin_left) + std::max(0, st.padding_left) +
                         (st.border_left.visible() ? 1 : 0);
      const int right_x = std::max(0, st.margin_right) + std::max(0, st.padding_right) +
                          (st.border_right.visible() ? 1 : 0);
      term::Style box_space;
      box_space.bg = st.paint_bg;
      if (st.visible && left_x > 0) {
        push_atom(std::string(static_cast<size_t>(left_x), ' '), box_space, -1, -1, false, false);
      }
      emit_generated(*n, st, PseudoElement::Before);
      walk_children(n, st, depth + 1);
      emit_generated(*n, st, PseudoElement::After);
      if (st.visible && right_x > 0) {
        push_atom(std::string(static_cast<size_t>(right_x), ' '), box_space, -1, -1, false, false);
      }
      return;
    }

    // ---- Block-level elements ----
    if (st.clear_mode != ClearMode::None) {
      flush();
      clear_shift(st.clear_mode);
    }
    if (tag == "hr") {
      if (!st.visible) return;
      flush();
      space_before(st.margin_before);
      render_hr(st, cur_flow_);
      space_after(st.margin_after);
      return;
    }
    if ((tag == "ul" || tag == "ol" || tag == "menu" || tag == "dir") && st.display != Display::Flex &&
        st.display != Display::InlineFlex && st.display != Display::Grid && st.display != Display::InlineGrid &&
        st.display != Display::Table) {
      // HTML 1.0/2.0: MENU and DIR are compact unordered lists like UL.
      render_list(n, st, cur_flow_, depth, tag == "ol");
      return;
    }
    if (st.display == Display::Table) {
      render_table(n, st, cur_flow_, depth);
      return;
    }
    BlockContent kind = BlockContent::Normal;
    if (st.display == Display::Flex || st.display == Display::InlineFlex) kind = BlockContent::Flex;
    else if (st.display == Display::Grid || st.display == Display::InlineGrid) kind = BlockContent::Grid;
    if (kind == BlockContent::Normal && (st.column_count > 1 || (st.column_width > 0 && st.column_count != 1))) {
      render_multicol_box(n, st, cur_flow_, depth);
      return;
    }
    render_block_box(n, st, cur_flow_, depth, kind);
  }

  // <details>: the first <summary> child is shown always with a disclosure
  // marker; other children are hidden while the element is closed.
  void setup_details(const Node* n) {
    const bool open = n->has_attr("open");
    const Node* summary = nullptr;
    for (const auto& c : n->children) {
      if (c && c->is_html("summary")) {
        summary = c.get();
        break;
      }
    }
    if (summary != nullptr) summary_markers_[summary] = open ? "\xE2\x96\xBE " : "\xE2\x96\xB8 ";
    if (open) return;
    for (const auto& c : n->children) {
      if (c && c.get() != summary) hidden_nodes_.insert(c.get());
    }
  }

  // <ruby>base<rt>annotation</rt></ruby>: annotations follow their base in
  // parentheses; <rp> fallback parentheses are hidden.
  void render_ruby(const Node* n, const ComputedStyle& st, int depth) {
    emit_generated(*n, st, PseudoElement::Before);
    for (const auto& c : n->children) {
      if (!c || hidden_nodes_.count(c.get()) != 0) continue;
      if (c->is_html("rt") || c->is_html("rtc")) {
        ComputedStyle cst = compute_style(*c, st);
        if (cst.display == Display::None || !cst.visible) continue;
        const std::string t = collapse_ws(text_content(c.get()));
        if (t.empty()) continue;
        const term::Style rs = run_style(cst);
        push_atom("(", rs, -1, -1, false, false);
        push_text(t, rs, -1, -1, false, false);
        push_atom(")", rs, -1, -1, false, false);
        continue;
      }
      if (c->is_html("rp")) continue;
      walk_node(c.get(), st, depth + 1);
    }
    emit_generated(*n, st, PseudoElement::After);
  }

  // <q>: inline quotation marks from the CSS quotes property (default
  // “ ” / ‘ ’), nested quotes advance through the pair list; quotes: none
  // renders none. Author ::before/::after content replaces the default marks.
  void render_q(const Node* n, const ComputedStyle& st, int depth) {
    const bool none = st.quotes.size() == 1 && st.quotes[0].empty();
    auto pick = [&](bool open, int level) -> std::string {
      if (none) return std::string();
      if (st.quotes.size() >= 2) {
        const size_t pairs = st.quotes.size() / 2;
        const size_t idx = std::min(static_cast<size_t>(std::max(0, level)), pairs - 1);
        return st.quotes[idx * 2 + (open ? 0 : 1)];
      }
      static const char* const kOpen[2] = {"\xE2\x80\x9C", "\xE2\x80\x98"};
      static const char* const kClose[2] = {"\xE2\x80\x9D", "\xE2\x80\x99"};
      return open ? kOpen[level & 1] : kClose[level & 1];
    };
    const term::Style rs = run_style(st);
    const bool has_before = emit_generated(*n, st, PseudoElement::Before);
    if (!has_before) {
      const std::string open = pick(true, quote_depth_);
      if (!open.empty()) push_atom(open, rs, -1, -1, false, false);
      ++quote_depth_;
    }
    walk_children(n, st, depth + 1);
    if (!has_before) --quote_depth_;
    if (!emit_generated(*n, st, PseudoElement::After)) {
      const std::string close = pick(false, quote_depth_);
      if (!close.empty()) push_atom(close, rs, -1, -1, false, false);
    }
  }

  // ---------------------------------------------------------------- state
  const Document& doc_;
  PageState& state_;
  std::string base_url_;
  int width_ = 80;
  StyleSheet sheet_;
  RenderedPage page_;
  std::vector<PageLine> top_;
  std::vector<PageLine>* out_ = nullptr;
  std::vector<InlineItem> pend_;
  Flow cur_flow_;
  int cur_form_ = -1;
  int cur_link_ = -1;
  const Node* cur_node_ = nullptr;
  bool base_ok_ = false;
  bool base_pending_ = true;
  int list_depth_ = 0;
  net::Url base_obj_;
  const std::map<std::string, ImageResource>* images_ = nullptr;
  ImageCellPixels cell_px_{};
  const std::map<std::string, std::string>* stylesheets_ = nullptr;
  const std::map<const Node*, std::string>* node_stylesheets_ = nullptr;
  int viewport_rows_ = 24;
  int scroll_y_ = 0;
  const FrameDocumentResolver* frame_resolver_ = nullptr;
  int frame_depth_ = 0;
  std::vector<ScrollLayer> scroll_layers_;
  mutable bool scroll_dependent_ = false;
  MediaContext media_;
  MatchState match_state_;
  std::map<const Node*, int> node_to_control_;
  std::vector<const Node*> control_nodes_;
  std::map<const Node*, std::pair<int, int>> option_select_;
  std::map<std::string, int> counters_;
  int quote_depth_ = 0;
  std::map<std::string, TargetCounterSnapshot> target_counters_;
  std::map<std::string, std::string> named_strings_;
  std::map<std::string, std::string> named_first_;
  std::map<const Node*, std::map<std::string, std::string>> node_string_start_;
  std::map<const Node*, std::set<std::string>> node_string_assigned_;
  std::set<const Node*> hidden_nodes_;
  std::map<const Node*, std::string> summary_markers_;
  BfcCtx page_bfc_;
  std::vector<LayoutScope> scopes_;
  const Node* out_of_flow_root_ = nullptr;
  const ComputedStyle* out_of_flow_root_style_ = nullptr;
  mutable std::unordered_map<const Node*, NodeMatchBox> match_cache_;
  mutable std::unordered_map<StyleKey, ComputedStyle, StyleKeyHash> style_cache_;
};

}  // namespace

  RenderedPage layout_document_base(const Document& doc, PageState& state, const std::string& base_url, int width,
                                  const std::map<std::string, ImageResource>* images, ImageCellPixels cell_pixels,
                                  const std::map<std::string, std::string>* stylesheets, int viewport_rows,
                                  const std::map<const Node*, std::string>* node_stylesheets,
                                  const FrameDocumentResolver* frame_resolver, int frame_depth) {
  Engine e(doc, state, base_url, width, images, cell_pixels, stylesheets, viewport_rows, node_stylesheets, 0,
           frame_resolver, frame_depth);
  return e.run();
}

RenderedPage compose_scroll(const RenderedPage& base, int scroll_y) {
  scroll_y = std::max(0, scroll_y);
  RenderedPage out = base;
  if (base.scroll_layers.empty()) return out;
  std::vector<const ScrollLayer*> ordered;
  ordered.reserve(base.scroll_layers.size());
  for (const ScrollLayer& layer : base.scroll_layers) ordered.push_back(&layer);
  if (ordered.size() > 1) {
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const ScrollLayer* a, const ScrollLayer* b) { return a->z < b->z; });
  }
  for (const ScrollLayer* lp : ordered) {
    const ScrollLayer& layer = *lp;
    if (layer.x < 0) continue;
    const int y = layer.sticky ? std::max(layer.y, scroll_y + layer.top) : scroll_y + layer.y;
    const int need = y + static_cast<int>(layer.lines.size());
    if (need > static_cast<int>(out.lines.size()) && need <= static_cast<int>(kMaxLines)) {
      out.lines.resize(static_cast<size_t>(std::max(0, need)));
    }
    for (size_t i = 0; i < layer.lines.size(); ++i) {
      const int ty = y + static_cast<int>(i);
      if (ty < 0 || ty >= static_cast<int>(out.lines.size())) continue;
      int cursor = layer.x;
      for (const PageRun& r : layer.lines[i].runs) {
        place_run_at(out.lines[static_cast<size_t>(ty)], cursor, r);
        cursor += cells_of(r.text);
      }
    }
  }
  const auto in_layer = [&](const Node* node, const Node* owner) {
    if (node == nullptr || owner == nullptr) return false;
    for (const Node* p = node; p != nullptr; p = p->parent) {
      if (p == owner) return true;
    }
    return false;
  };
  for (BoxInfo& b : out.boxes) {
    if (b.fixed) continue;
    b.y -= scroll_y;
    int pin = 0;
    for (const ScrollLayer& layer : base.scroll_layers) {
      if (!layer.sticky) continue;
      if (!in_layer(b.node, layer.node)) continue;
      pin = std::max(pin, std::max(0, scroll_y + layer.top - layer.y));
    }
    b.y += pin;
  }
  for (FrameInfo& f : out.frames) {
    f.y -= scroll_y;
    int pin = 0;
    for (const ScrollLayer& layer : base.scroll_layers) {
      if (!layer.sticky) continue;
      if (!in_layer(f.owner, layer.node)) continue;
      pin = std::max(pin, std::max(0, scroll_y + layer.top - layer.y));
    }
    f.y += pin;
  }
  int content_w = out.content_width;
  for (const PageLine& ln : out.lines) content_w = std::max(content_w, line_cells_used(ln));
  out.content_width = content_w;
  return out;
}

RenderedPage layout_document(const Document& doc, PageState& state, const std::string& base_url, int width,
                             const std::map<std::string, ImageResource>* images, ImageCellPixels cell_pixels,
                             const std::map<std::string, std::string>* stylesheets, int viewport_rows,
                             const std::map<const Node*, std::string>* node_stylesheets, int scroll_y,
                             const FrameDocumentResolver* frame_resolver) {
  RenderedPage base = layout_document_base(doc, state, base_url, width, images, cell_pixels, stylesheets,
                                           viewport_rows, node_stylesheets, frame_resolver);
  if (scroll_y == 0 && base.scroll_layers.empty()) return base;
  return compose_scroll(base, scroll_y);
}

std::string line_text(const PageLine& line) {
  std::string out;
  for (const PageRun& r : line.runs) out += r.text;
  return out;
}

int line_width(const PageLine& line) {
  int w = 0;
  for (const PageRun& r : line.runs) w += cells_of(r.text);
  return w;
}

}  // namespace btui::html
