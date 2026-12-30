#include "html/style_internal.hpp"

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <regex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "net/url.hpp"

namespace btui::html {

using namespace detail;

namespace {

std::string resolve_ref(std::string_view base, std::string_view rel) {
  const std::string_view r = trim_sv(rel);
  if (r.empty()) return std::string(base);
  btui::net::Url b;
  const btui::net::Url* bp = nullptr;
  if (!base.empty()) {
    auto parsed = btui::net::parse_url(base);
    if (parsed) {
      b = *parsed;
      bp = &b;
    }
  }
  auto res = btui::net::parse_url(r, bp);
  if (!res) return std::string(r);
  return res->serialize(true);
}

// Rewrites every url(...) reference in a declaration value to an absolute URL
// resolved against the stylesheet's own base URL, so later layout lookups match
// the URLs collected for fetching.
std::string resolve_css_url_refs(std::string_view text, std::string_view base) {
  if (base.empty()) return std::string(text);
  std::string out;
  out.reserve(text.size());
  size_t i = 0;
  while (i < text.size()) {
    const size_t u = text.find("url(", i);
    if (u == std::string_view::npos) {
      out.append(text.substr(i));
      break;
    }
    if (!ieq(text.substr(u, 4), "url(") || (u > 0 && (is_ident_char(text[u - 1]) || text[u - 1] == '-'))) {
      out.append(text.substr(i, u + 4 - i));
      i = u + 4;
      continue;
    }
    out.append(text.substr(i, u - i));
    size_t b = u + 4;
    while (b < text.size() && is_ws(text[b])) ++b;
    size_t val_begin = b;
    size_t val_end = b;
    if (b < text.size() && (text[b] == '"' || text[b] == '\'')) {
      const char quote = text[b++];
      val_begin = b;
      while (b < text.size() && text[b] != quote) ++b;
      val_end = b;
      if (b < text.size() && text[b] == quote) ++b;
      while (b < text.size() && is_ws(text[b])) ++b;
    } else {
      while (b < text.size() && text[b] != ')') ++b;
      val_end = b;
      while (val_end > val_begin && is_ws(text[val_end - 1])) --val_end;
    }
    const std::string_view raw = trim_sv(text.substr(val_begin, val_end - val_begin));
    if (raw.empty()) {
      const size_t close = b < text.size() && text[b] == ')' ? b + 1 : b;
      out.append(text.substr(u, close - u));
      i = close;
    } else {
      out += "url(\"";
      out += resolve_ref(base, raw);
      out += "\")";
      if (b < text.size() && text[b] == ')') ++b;
      i = b;
    }
  }
  return out;
}

// Finds the closing '}' of a block whose '{' is at `open`. Returns s.size() when unterminated.
size_t find_block_end(std::string_view s, size_t open) {
  int depth = 0;
  char quote = 0;
  for (size_t i = open; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '{') ++depth;
    else if (c == '}') {
      --depth;
      if (depth == 0) return i;
    }
  }
  return s.size();
}

// Finds the next top-level '{' or ';' (outside quotes/parens/brackets).
size_t find_next_delim(std::string_view s, size_t pos, char& kind) {
  int paren = 0;
  int bracket = 0;
  char quote = 0;
  for (size_t i = pos; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '[') ++bracket;
    else if (c == ']' && bracket > 0) --bracket;
    else if (paren == 0 && bracket == 0 && (c == '{' || c == ';')) {
      kind = c;
      return i;
    }
  }
  kind = 0;
  return s.size();
}

size_t matching_paren(std::string_view s, size_t open) {
  int depth = 0;
  char quote = 0;
  for (size_t i = open; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++depth;
    else if (c == ')') {
      --depth;
      if (depth == 0) return i;
    }
  }
  return std::string_view::npos;
}

bool parse_double_val(std::string_view t, double& out) {
  t = trim_sv(t);
  if (t.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (t[i] == '+' || t[i] == '-') {
    neg = t[i] == '-';
    ++i;
  }
  bool digits = false;
  double v = 0;
  while (i < t.size() && is_digit(t[i])) {
    v = v * 10 + static_cast<double>(t[i] - '0');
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
  if (!digits || i != t.size()) return false;
  out = neg ? -v : v;
  return true;
}

bool parse_ratio_val(std::string_view t, double& out) {
  const auto parts = split_top_level(t, '/');
  double a = 0, b = 1;
  if (parts.empty() || parts.size() > 2) return false;
  if (!parse_double_val(parts[0], a) || a < 0) return false;
  if (parts.size() == 2 && (!parse_double_val(parts[1], b) || b <= 0)) return false;
  out = a / b;
  return true;
}

bool parse_resolution_dpi(std::string_view t, double& out) {
  t = trim_sv(t);
  if (t.empty()) return false;
  size_t i = 0;
  while (i < t.size() && (is_digit(t[i]) || t[i] == '.' || t[i] == '+' || t[i] == '-')) ++i;
  double n = 0;
  if (!parse_double_val(t.substr(0, i), n) || n < 0) return false;
  const std::string unit = lower_str(trim_sv(t.substr(i)));
  if (unit == "dpi") out = n;
  else if (unit == "dpcm") out = n * 2.54;
  else if (unit == "dppx" || unit == "x") out = n * 96.0;
  else if (unit.empty()) out = n * 96.0;
  else return false;
  return true;
}

bool media_type_matches(std::string_view type) {
  const std::string lo = lower_str(type);
  return lo == "all" || lo == "screen";
}

bool is_known_media_type(std::string_view type) {
  const std::string lo = lower_str(type);
  return lo == "all" || lo == "screen" || lo == "print" || lo == "speech" || lo == "aural" || lo == "braille" ||
         lo == "embossed" || lo == "handheld" || lo == "projection" || lo == "tty" || lo == "tv";
}

bool eval_range_feature(std::string_view t, const MediaContext& m) {
  // Determine the metric used by the feature name inside the range expression.
  bool has_width = t.find("width") != std::string_view::npos;
  bool has_height = t.find("height") != std::string_view::npos;
  bool has_ratio = t.find("aspect-ratio") != std::string_view::npos;
  bool has_res = t.find("resolution") != std::string_view::npos;
  bool has_color = t.find("color") != std::string_view::npos;
  bool has_mono = t.find("monochrome") != std::string_view::npos;
  double metric = 0;
  enum Kind { W, H, Ratio, Res, Color, Mono } kind;
  if (has_width) { kind = W; metric = m.viewport_w_px; }
  else if (has_height) { kind = H; metric = m.viewport_h_px; }
  else if (has_ratio) { kind = Ratio; metric = m.viewport_h_px > 0 ? static_cast<double>(m.viewport_w_px) / m.viewport_h_px : 1.0; }
  else if (has_res) { kind = Res; metric = 96.0; }
  else if (has_color) { kind = Color; metric = m.color_bits; }
  else if (has_mono) { kind = Mono; metric = m.monochrome ? 1 : 0; }
  else return false;
  std::vector<double> vals;
  std::vector<std::string> ops;
  size_t start = 0;
  auto parse_operand = [&](std::string_view op) {
    op = trim_sv(op);
    double v = 0;
    if (op.find("width") != std::string_view::npos || op.find("height") != std::string_view::npos ||
        op.find("aspect-ratio") != std::string_view::npos || op.find("resolution") != std::string_view::npos ||
        op.find("color") != std::string_view::npos || op.find("monochrome") != std::string_view::npos) {
      v = metric;
      return true;
    }
    if (kind == Ratio) return parse_ratio_val(op, v);
    if (kind == Res) return parse_resolution_dpi(op, v);
    if (kind == Color || kind == Mono) {
      if (op.empty() || op.back() == '%') return false;
      if (parse_double_val(op, v)) return true;
      return false;
    }
    const auto px = eval_length_px(op, 16.0, 16.0, m.viewport_w_px, m.viewport_h_px);
    if (!px) return false;
    v = *px;
    return true;
  };
  for (size_t i = 0; i < t.size(); ++i) {
    const char c = t[i];
    if (c == '<' || c == '>' || c == '=') {
      if (!parse_operand(t.substr(start, i - start))) return false;
      vals.push_back(0);  // placeholder overwritten below
      // Re-parse operand properly into vals.back().
      double v = 0;
      const std::string_view opnd = trim_sv(t.substr(start, i - start));
      bool is_feature = opnd.find("width") != std::string_view::npos || opnd.find("height") != std::string_view::npos ||
                        opnd.find("aspect-ratio") != std::string_view::npos ||
                        opnd.find("resolution") != std::string_view::npos ||
                        opnd.find("color") != std::string_view::npos || opnd.find("monochrome") != std::string_view::npos;
      if (is_feature) {
        v = metric;
      } else if (kind == Ratio) {
        parse_ratio_val(opnd, v);
      } else if (kind == Res) {
        parse_resolution_dpi(opnd, v);
      } else if (kind == Color || kind == Mono) {
        parse_double_val(opnd, v);
      } else {
        const auto px = eval_length_px(opnd, 16.0, 16.0, m.viewport_w_px, m.viewport_h_px);
        v = px.value_or(0.0);
      }
      vals.back() = v;
      std::string op;
      op.push_back(c);
      if (c != '=' && i + 1 < t.size() && t[i + 1] == '=') {
        op.push_back('=');
        ++i;
      }
      ops.push_back(op);
      start = i + 1;
    }
  }
  if (!parse_operand(t.substr(start))) return false;
  {
    const std::string_view opnd = trim_sv(t.substr(start));
    double v = 0;
    bool is_feature = opnd.find("width") != std::string_view::npos || opnd.find("height") != std::string_view::npos ||
                      opnd.find("aspect-ratio") != std::string_view::npos ||
                      opnd.find("resolution") != std::string_view::npos ||
                      opnd.find("color") != std::string_view::npos || opnd.find("monochrome") != std::string_view::npos;
    if (is_feature) v = metric;
    else if (kind == Ratio) parse_ratio_val(opnd, v);
    else if (kind == Res) parse_resolution_dpi(opnd, v);
    else if (kind == Color || kind == Mono) parse_double_val(opnd, v);
    else v = eval_length_px(opnd, 16.0, 16.0, m.viewport_w_px, m.viewport_h_px).value_or(0.0);
    vals.push_back(v);
  }
  if (ops.empty() || vals.size() != ops.size() + 1) return false;
  for (size_t k = 0; k < ops.size(); ++k) {
    const double a = vals[k];
    const double b = vals[k + 1];
    const std::string& op = ops[k];
    bool ok = false;
    if (op == "<") ok = a < b - 1e-9;
    else if (op == "<=") ok = a <= b + 1e-9;
    else if (op == ">") ok = a > b + 1e-9;
    else if (op == ">=") ok = a >= b - 1e-9;
    else if (op == "=" || op == "==") ok = std::fabs(a - b) < 1e-9;
    if (!ok) return false;
  }
  return true;
}

bool eval_media_feature(std::string_view inner, const MediaContext& m) {
  const std::string t = lower_str(trim_sv(inner));
  if (t.empty()) return false;
  if (t.find('<') != std::string::npos || t.find('>') != std::string::npos || t.find('=') != std::string::npos) {
    return eval_range_feature(t, m);
  }
  const size_t colon = t.find(':');
  if (colon == std::string::npos) {
    const std::string name = t;
    if (name == "color") return m.color_bits > 0;
    if (name == "monochrome") return m.monochrome;
    if (name == "grid") return m.grid;
    if (name == "hover") return m.hover_hover || m.hover_none;
    if (name == "any-hover") return m.any_hover_hover || m.any_hover_none;
    if (name == "pointer") return m.pointer_fine || m.pointer_coarse || m.pointer_none;
    if (name == "any-pointer") return m.any_pointer_fine || m.any_pointer_coarse || m.any_pointer_none;
    if (name == "prefers-reduced-motion") return m.prefers_reduced_motion;
    if (name == "prefers-contrast") return m.prefers_contrast_more;
    if (name == "prefers-color-scheme") return true;
    if (name == "prefers-reduced-transparency") return m.prefers_reduced_transparency;
    if (name == "prefers-reduced-data") return m.prefers_reduced_data;
    if (name == "forced-colors") return m.forced_colors;
    if (name == "inverted-colors") return m.inverted_colors;
    if (name == "scripting") return m.scripting_enabled;
    if (name == "update") return m.update != "none";
    if (name == "overflow-block") return m.overflow_block != "none";
    if (name == "overflow-inline") return m.overflow_inline != "none";
    if (name == "dynamic-range" || name == "video-dynamic-range") return true;
    if (name == "color-gamut" || name == "video-color-gamut") return true;
    if (name == "scan") return m.scan == "progressive" || m.scan == "interlace";
    if (name == "light-level") return m.light_level == "dim" || m.light_level == "normal" || m.light_level == "washed";
    if (name == "display-mode") return !m.display_mode.empty();
    if (name == "environment-blending") return true;
    if (name == "nav-controls") return true;
    if (name == "device-posture") return true;
    return false;
  }
  const std::string_view tv(t);
  const std::string_view name = trim_sv(tv.substr(0, colon));
  std::string_view val = trim_sv(tv.substr(colon + 1));
  if (val.size() >= 2 && (val.front() == '"' || val.front() == '\'') && val.back() == val.front())
    val = val.substr(1, val.size() - 2);
  auto px_of = [&](std::string_view v) -> std::optional<double> {
    return eval_length_px(v, 16.0, 16.0, m.viewport_w_px, m.viewport_h_px);
  };
  const double w = m.viewport_w_px;
  const double h = m.viewport_h_px;
  {
    std::string base_name = std::string(name);
    int mode = 0;  // 0 exact, 1 min, 2 max
    if (base_name.rfind("min-", 0) == 0) {
      mode = 1;
      base_name = base_name.substr(4);
    } else if (base_name.rfind("max-", 0) == 0) {
      mode = 2;
      base_name = base_name.substr(4);
    }
    if (base_name == "width" || base_name == "device-width" || base_name == "height" ||
        base_name == "device-height") {
      const auto px = px_of(val);
      if (!px) return false;
      const double cur = (base_name == "width" || base_name == "device-width") ? w : h;
      if (mode == 1) return cur >= *px - 1e-9;
      if (mode == 2) return cur <= *px + 1e-9;
      return std::fabs(cur - *px) < 1e-9;
    }
  }
  if (name == "orientation") {
    if (val == "portrait") return h >= w;
    if (val == "landscape") return w > h;
    return false;
  }
  if (name == "aspect-ratio" || name == "device-aspect-ratio" || name == "min-aspect-ratio" ||
      name == "max-aspect-ratio") {
    double r = 0;
    if (!parse_ratio_val(val, r)) return false;
    const double cur = h > 0 ? w / h : 1.0;
    if (name.rfind("min-", 0) == 0) return cur >= r - 1e-9;
    if (name.rfind("max-", 0) == 0) return cur <= r + 1e-9;
    return std::fabs(cur - r) < 1e-9;
  }
  if (name == "resolution" || name == "min-resolution" || name == "max-resolution") {
    double dpi = 0;
    if (!parse_resolution_dpi(val, dpi)) return false;
    if (name.rfind("min-", 0) == 0) return 96.0 >= dpi - 1e-9;
    if (name.rfind("max-", 0) == 0) return 96.0 <= dpi + 1e-9;
    return std::fabs(96.0 - dpi) < 1e-9;
  }
  if (name == "color" || name == "min-color" || name == "max-color") {
    double bits = 0;
    if (!parse_double_val(val, bits)) return false;
    if (name.rfind("min-", 0) == 0) return m.color_bits >= bits;
    if (name.rfind("max-", 0) == 0) return m.color_bits <= bits;
    return m.color_bits == static_cast<int>(bits);
  }
  if (name == "color-index" || name == "min-color-index" || name == "max-color-index") {
    double ci = 0;
    if (!parse_double_val(val, ci)) return false;
    if (name.rfind("min-", 0) == 0) return ci <= 0;
    if (name.rfind("max-", 0) == 0) return ci >= 0;
    return ci == 0;
  }
  if (name == "monochrome" || name == "min-monochrome" || name == "max-monochrome") {
    double mo = 0;
    if (!parse_double_val(val, mo)) return false;
    const double cur = m.monochrome ? 1.0 : 0.0;
    if (name.rfind("min-", 0) == 0) return cur >= mo;
    if (name.rfind("max-", 0) == 0) return cur <= mo;
    return cur == mo;
  }
  if (name == "grid") {
    if (val == "0") return !m.grid;
    if (val == "1") return m.grid;
    return false;
  }
  auto gamut_rank = [](std::string_view s) -> int {
    if (s == "srgb") return 1;
    if (s == "p3") return 2;
    if (s == "rec2020") return 3;
    return 0;
  };
  if (name == "color-gamut" || name == "video-color-gamut") {
    const std::string& supported = name == "color-gamut" ? m.color_gamut : m.video_color_gamut;
    const int have = gamut_rank(lower_str(trim_sv(supported)));
    const int want = gamut_rank(val);
    return want > 0 && have >= want;
  }
  if (name == "hover") {
    if (val == "hover") return m.hover_hover;
    if (val == "none") return m.hover_none;
    return false;
  }
  if (name == "any-hover") {
    if (val == "hover") return m.any_hover_hover;
    if (val == "none") return m.any_hover_none;
    return false;
  }
  if (name == "pointer") {
    if (val == "fine") return m.pointer_fine;
    if (val == "coarse") return m.pointer_coarse;
    if (val == "none") return m.pointer_none;
    return false;
  }
  if (name == "any-pointer") {
    if (val == "fine") return m.any_pointer_fine;
    if (val == "coarse") return m.any_pointer_coarse;
    if (val == "none") return m.any_pointer_none;
    return false;
  }
  if (name == "prefers-color-scheme") {
    if (val == "dark") return m.prefers_dark;
    if (val == "light") return !m.prefers_dark;
    return false;
  }
  if (name == "prefers-reduced-motion") {
    if (val == "reduce") return m.prefers_reduced_motion;
    if (val == "no-preference") return !m.prefers_reduced_motion;
    return false;
  }
  if (name == "prefers-contrast") {
    if (val == "more") return m.prefers_contrast_more;
    if (val == "less" || val == "custom") return false;
    if (val == "no-preference") return !m.prefers_contrast_more;
    return false;
  }
  if (name == "prefers-reduced-transparency") {
    if (val == "reduce") return m.prefers_reduced_transparency;
    if (val == "no-preference") return !m.prefers_reduced_transparency;
    return false;
  }
  if (name == "prefers-reduced-data") {
    if (val == "reduce") return m.prefers_reduced_data;
    if (val == "no-preference") return !m.prefers_reduced_data;
    return false;
  }
  if (name == "forced-colors") {
    if (val == "active") return m.forced_colors;
    if (val == "none") return !m.forced_colors;
    return false;
  }
  if (name == "inverted-colors") {
    if (val == "inverted") return m.inverted_colors;
    if (val == "none") return !m.inverted_colors;
    return false;
  }
  if (name == "scripting") {
    if (val == "enabled") return m.scripting_enabled;
    if (val == "none") return !m.scripting_enabled;
    return false;
  }
  if (name == "update") return val == lower_str(trim_sv(m.update));
  if (name == "display-mode") return val == lower_str(trim_sv(m.display_mode));
  if (name == "overflow-block") return val == lower_str(trim_sv(m.overflow_block));
  if (name == "overflow-inline") return val == lower_str(trim_sv(m.overflow_inline));
  if (name == "dynamic-range" || name == "video-dynamic-range") {
    const std::string& dr = name == "dynamic-range" ? m.dynamic_range : m.video_dynamic_range;
    if (val == "high") return lower_str(trim_sv(dr)) == "high";
    if (val == "standard") return true;
    return false;
  }
  if (name == "scan") return val == lower_str(trim_sv(m.scan));
  if (name == "light-level") return val == lower_str(trim_sv(m.light_level));
  if (name == "environment-blending") return val == lower_str(trim_sv(m.environment_blending));
  if (name == "nav-controls") return val == lower_str(trim_sv(m.nav_controls));
  if (name == "device-posture") return val == lower_str(trim_sv(m.device_posture));
  return false;
}

struct MediaCondParser {
  std::string_view s;
  const MediaContext& m;
  size_t i = 0;

  void ws() {
    while (i < s.size() && is_ws(s[i])) ++i;
  }
  bool peek_word(std::string_view w) {
    ws();
    if (i + w.size() > s.size()) return false;
    if (!ieq(s.substr(i, w.size()), w)) return false;
    if (i + w.size() < s.size()) {
      const char c = s[i + w.size()];
      if (!(is_ws(c) || c == '(')) return false;
    }
    return true;
  }
  bool consume_word(std::string_view w) {
    if (!peek_word(w)) return false;
    i += w.size();
    return true;
  }
  bool parse_or() {
    bool left = parse_and();
    for (;;) {
      if (!consume_word("or")) break;
      const bool right = parse_and();
      left = left || right;
    }
    return left;
  }
  bool parse_and() {
    bool left = parse_not();
    for (;;) {
      if (!consume_word("and")) break;
      const bool right = parse_not();
      left = left && right;
    }
    return left;
  }
  bool parse_not() {
    if (consume_word("not")) {
      const bool v = parse_not();
      return !v;
    }
    return parse_unit();
  }
  bool parse_unit() {
    ws();
    if (i >= s.size()) return false;
    if (s[i] == '(') {
      const size_t close = matching_paren(s, i);
      if (close == std::string_view::npos) return false;
      const std::string_view inner = trim_sv(s.substr(i + 1, close - i - 1));
      i = close + 1;
      const std::string lo = lower_str(inner);
      bool nested = false;
      if (!lo.empty() && lo.front() == '(') nested = true;
      int depth = 0;
      for (size_t k = 0; k < lo.size(); ++k) {
        const char c = lo[k];
        if (c == '(') ++depth;
        else if (c == ')' && depth > 0) --depth;
        else if (depth == 0 && k + 4 <= lo.size() && lo.compare(k, 4, " and") == 0) nested = true;
        else if (depth == 0 && k + 3 <= lo.size() && lo.compare(k, 3, " or") == 0) nested = true;
      }
      if (lo.rfind("not ", 0) == 0 || lo.rfind("not(", 0) == 0) nested = true;
      if (nested) {
        MediaCondParser sub{inner, m, 0};
        return sub.parse_or();
      }
      return eval_media_feature(inner, m);
    }
    // Bare word inside a condition: only media types are accepted by callers; here treat as type.
    size_t start = i;
    while (i < s.size() && (is_ident_char(s[i]))) ++i;
    if (i == start) return false;
    const std::string_view word = s.substr(start, i - start);
    return is_known_media_type(word) && media_type_matches(word);
  }
};

bool eval_condition_str(std::string_view s, const MediaContext& m) {
  MediaCondParser p{s, m, 0};
  const bool r = p.parse_or();
  p.ws();
  return r && p.i == s.size();
}

bool eval_single_media_query(std::string_view q, const MediaContext& m) {
  std::string_view t = trim_sv(q);
  if (t.empty()) return false;
  bool negate = false;
  for (;;) {
    if (t.size() > 4 && ieq(t.substr(0, 4), "only") && is_ws(t[4])) {
      t = trim_sv(t.substr(4));
      continue;
    }
    if (t.size() > 3 && ieq(t.substr(0, 3), "not") && is_ws(t[3])) {
      // "not (..." is a negated media condition; "not print" negates the type.
      std::string_view rest = trim_sv(t.substr(3));
      if (!rest.empty() && rest.front() != '(') {
        negate = !negate;
        t = rest;
        continue;
      }
      return eval_condition_str(t, m);
    }
    break;
  }
  if (t.empty()) return false;
  if (t.front() == '(') {
    MediaCondParser p{t, m, 0};
    const bool r = p.parse_or();
    p.ws();
    return r && p.i == t.size();
  }
  // Media type, optionally followed by "and <condition>".
  size_t j = 0;
  while (j < t.size() && is_ident_char(t[j])) ++j;
  const std::string_view type = t.substr(0, j);
  if (type.empty()) return false;
  const bool type_ok = is_known_media_type(type) && media_type_matches(type);
  const std::string_view rest = trim_sv(t.substr(j));
  bool result = type_ok;
  if (!rest.empty()) {
    if (rest.size() > 3 && ieq(rest.substr(0, 3), "and") && (rest.size() == 3 || is_ws(rest[3]))) {
      const std::string_view cond = trim_sv(rest.substr(3));
      result = type_ok && eval_condition_str(cond, m);
    } else if (rest.size() > 2 && ieq(rest.substr(0, 2), "or") && (rest.size() == 2 || is_ws(rest[2]))) {
      const std::string_view cond = trim_sv(rest.substr(2));
      result = type_ok || eval_condition_str(cond, m);
    } else {
      result = false;
    }
  }
  return negate ? !result : result;
}

// Parses the argument of font-tech()/font-format() in @supports. BTUI loads
// font metrics for CSS, but glyph rasterization/shaping is out of scope for the
// terminal grid, so rendering capability queries still report unsupported.
bool valid_font_tech(std::string_view raw) {
  const std::string t = lower_str(trim_sv(raw));
  static const char* const kTech[] = {
      "features-opentype", "features-aat", "features-graphite",
      "color-colrv0", "color-colrv1", "color-svg", "color-sbix", "color-cbdt",
      "variations", "incremental", "palettes", "features-trak"};
  for (const char* k : kTech) if (t == k) return true;
  return false;
}

bool valid_font_format(std::string_view raw) {
  const std::string t = lower_str(trim_sv(raw));
  static const char* const kFormats[] = {
      "collection", "embedded-opentype", "opentype", "svg", "truetype", "woff", "woff2"};
  for (const char* k : kFormats) if (t == k) return true;
  return false;
}

bool eval_font_supports_fn(std::string_view lo, std::string_view t, bool& ok) {
  if (lo.rfind("font-tech(", 0) == 0 && t.back() == ')') {
    const std::string_view arg = trim_sv(t.substr(10, t.size() - 11));
    ok = valid_font_tech(arg) && false;
    return true;
  }
  if (lo.rfind("font-format(", 0) == 0 && t.back() == ')') {
    const std::string_view arg = trim_sv(t.substr(12, t.size() - 13));
    ok = valid_font_format(arg) && false;
    return true;
  }
  return false;
}

struct SupportsParser {
  std::string_view s;
  const MediaContext& media;
  size_t i = 0;

  void ws() {
    while (i < s.size() && is_ws(s[i])) ++i;
  }
  bool peek_word(std::string_view w) {
    ws();
    if (i + w.size() > s.size()) return false;
    if (!ieq(s.substr(i, w.size()), w)) return false;
    if (i + w.size() < s.size()) {
      const char c = s[i + w.size()];
      if (!(is_ws(c) || c == '(')) return false;
    }
    return true;
  }
  bool consume_word(std::string_view w) {
    if (!peek_word(w)) return false;
    i += w.size();
    return true;
  }
  bool parse_or() {
    bool left = parse_and();
    for (;;) {
      if (!consume_word("or")) break;
      const bool right = parse_and();
      left = left || right;
    }
    return left;
  }
  bool parse_and() {
    bool left = parse_not();
    for (;;) {
      if (!consume_word("and")) break;
      const bool right = parse_not();
      left = left && right;
    }
    return left;
  }
  bool parse_not() {
    if (consume_word("not")) return !parse_not();
    return parse_unit();
  }
  // Evaluates a function-form supports feature such as selector(...) or
  // font-tech(...); returns true when the name is a supports function (with
  // the answer in ok) and false when it is some other function.
  bool eval_supports_fn(std::string_view fn, bool& ok) {
    const std::string_view t = trim_sv(fn);
    const std::string lo = lower_str(t);
    if (lo.rfind("selector(", 0) == 0 && !lo.empty() && lo.back() == ')') {
      SelectorList list;
      ok = parse_selector_list(trim_sv(t.substr(9, t.size() - 10)), false, false, list) &&
           !list.selectors.empty();
      return true;
    }
    if (eval_font_supports_fn(lo, t, ok)) return true;
    return false;
  }

  bool parse_unit() {
    ws();
    if (i >= s.size()) return false;
    if (s[i] != '(') {
      // Supports features may appear bare: selector(...), font-tech(...).
      size_t k = i;
      while (k < s.size() && is_ident_char(s[k])) ++k;
      if (k < s.size() && s[k] == '(') {
        const size_t close = matching_paren(s, k);
        if (close == std::string_view::npos) return false;
        bool ok = false;
        if (eval_supports_fn(s.substr(i, close + 1 - i), ok)) {
          i = close + 1;
          return ok;
        }
      }
      return false;
    }
    const size_t close = matching_paren(s, i);
    if (close == std::string_view::npos) return false;
    const std::string_view inner = trim_sv(s.substr(i + 1, close - i - 1));
    i = close + 1;
    const std::string lo = lower_str(inner);
    if (!lo.empty() && (lo.front() == '(' || lo.rfind("not ", 0) == 0 || lo.rfind("not(", 0) == 0)) {
      SupportsParser sub{inner, media, 0};
      const bool r = sub.parse_or();
      sub.ws();
      return r && sub.i == inner.size();
    }
    int depth = 0;
    char quote = 0;
    for (size_t k = 0; k < inner.size(); ++k) {
      const char c = inner[k];
      if (quote != 0) {
        if (c == '\\') ++k;
        else if (c == quote) quote = 0;
        continue;
      }
      if (c == '\\') { ++k; continue; }
      if (c == '"' || c == '\'') quote = c;
      else if (c == '(') ++depth;
      else if (c == ')' && depth > 0) --depth;
      else if (depth == 0 && k + 4 <= inner.size() && ieq(inner.substr(k, 4), " and")) {
        SupportsParser sub{inner, media, 0};
        const bool r = sub.parse_or();
        sub.ws();
        return r && sub.i == inner.size();
      } else if (depth == 0 && k + 3 <= inner.size() && ieq(inner.substr(k, 3), " or")) {
        SupportsParser sub{inner, media, 0};
        const bool r = sub.parse_or();
        sub.ws();
        return r && sub.i == inner.size();
      }
    }
    if (lo.rfind("selector(", 0) == 0 && lo.back() == ')') {
      SelectorList list;
      if (!parse_selector_list(inner.substr(9, inner.size() - 10), false, false, list)) return false;
      return !list.selectors.empty();
    }
    if (lo.rfind("font-tech(", 0) == 0 || lo.rfind("font-format(", 0) == 0) {
      bool ok = false;
      if (eval_font_supports_fn(lo, lo, ok)) return ok;
      return false;
    }
    // Declaration test.
    int paren = 0;
    char qc = 0;
    size_t colon = std::string_view::npos;
    for (size_t k = 0; k < inner.size(); ++k) {
      const char c = inner[k];
      if (qc != 0) {
        if (c == '\\') ++k;
        else if (c == qc) qc = 0;
        continue;
      }
      if (c == '"' || c == '\'') qc = c;
      else if (c == '(') ++paren;
      else if (c == ')' && paren > 0) --paren;
      else if (c == ':' && paren == 0) {
        colon = k;
        break;
      }
    }
    if (colon == std::string_view::npos) return false;
    const std::string_view prop_sv = trim_sv(inner.substr(0, colon));
    const std::string_view val_sv = trim_sv(inner.substr(colon + 1));
    if (prop_sv.size() >= 2 && prop_sv[0] == '-' && prop_sv[1] == '-') return true;
    const std::string pname = lower_str(prop_sv);
    if (val_sv.empty() || !known_property(pname)) return false;
    ComputedStyle st;
    PropEnv env;
    env.viewport_w_px = media.viewport_w_px;
    env.viewport_h_px = media.viewport_h_px;
    env.prefers_dark = media.prefers_dark;
    const ComputedStyle base = st;
    return apply_declaration(st, pname, val_sv, env, base, nullptr, nullptr);
  }
};

std::string extract_import_url(std::string_view rest, size_t& consumed) {
  rest = trim_sv(rest);
  consumed = 0;
  std::string url;
  if (rest.empty()) return url;
  if (rest[0] == '"' || rest[0] == '\'') {
    const char q = rest[0];
    size_t i = 1;
    while (i < rest.size() && rest[i] != q) {
      if (rest[i] == '\\' && i + 1 < rest.size()) {
        url.push_back(rest[i + 1]);
        i += 2;
        continue;
      }
      url.push_back(rest[i++]);
    }
    if (i >= rest.size()) return std::string();
    consumed = i + 1;
    return url;
  }
  if (rest.size() >= 4 && ieq(rest.substr(0, 4), "url(")) {
    const size_t close = matching_paren(rest, 3);
    if (close == std::string_view::npos) return std::string();
    std::string_view inner = trim_sv(rest.substr(4, close - 4));
    if (inner.size() >= 2 && (inner.front() == '"' || inner.front() == '\'') && inner.back() == inner.front())
      inner = inner.substr(1, inner.size() - 2);
    url = std::string(inner);
    consumed = close + 1;
    return url;
  }
  return url;
}

std::string css_text_of(const Node* n) {
  std::string out;
  if (n == nullptr) return out;
  for (const auto& ch : n->children) {
    if (!ch) continue;
    if (ch->type == NodeType::Text) out += ch->text;
    else if (ch->type == NodeType::Element || ch->type == NodeType::Fragment) out += css_text_of(ch.get());
  }
  return out;
}

void walk_elements(const Node* n, const std::function<void(const Node&)>& fn) {
  if (n == nullptr) return;
  for (const auto& ch : n->children) {
    if (!ch) continue;
    if (ch->type == NodeType::Element) fn(*ch);
    walk_elements(ch.get(), fn);
  }
}

bool rel_has_stylesheet(const Node& el) {
  const std::string* rel = el.attr("rel");
  if (rel == nullptr) return false;
  for (const std::string_view tok : split_top_level_ws(*rel)) {
    if (ieq(tok, "stylesheet")) return true;
  }
  return false;
}

}  // namespace

// ------------------------------------------------------------- media/supports

bool media_query_matches(std::string_view query, const MediaContext& media) {
  const std::string_view q = trim_sv(query);
  if (q.empty()) return true;
  for (const std::string_view part : split_top_level(q, ',')) {
    if (eval_single_media_query(part, media)) return true;
  }
  return false;
}

namespace detail {
bool supports_condition_matches(std::string_view cond, const MediaContext& media) {
  const std::string_view c = trim_sv(cond);
  if (c.empty()) return false;
  SupportsParser p{c, media, 0};
  const bool r = p.parse_or();
  p.ws();
  return r && p.i == c.size();
}

namespace {

enum class CqTri : uint8_t { False, True, Unknown };

CqTri cq_not(CqTri a) {
  if (a == CqTri::True) return CqTri::False;
  if (a == CqTri::False) return CqTri::True;
  return CqTri::Unknown;
}

CqTri cq_and(CqTri a, CqTri b) {
  if (a == CqTri::False || b == CqTri::False) return CqTri::False;
  if (a == CqTri::True && b == CqTri::True) return CqTri::True;
  return CqTri::Unknown;
}

CqTri cq_or(CqTri a, CqTri b) {
  if (a == CqTri::True || b == CqTri::True) return CqTri::True;
  if (a == CqTri::False && b == CqTri::False) return CqTri::False;
  return CqTri::Unknown;
}

bool cq_name_matches(const ComputedStyle::QueryContainerInfo& info, std::string_view name) {
  if (name.empty()) return true;
  for (const std::string& nm : info.names) {
    if (nm == name) return true;
  }
  return false;
}

const ComputedStyle::QueryContainerInfo* find_size_container(const CascadeContext& ctx, std::string_view name,
                                                             bool need_block) {
  for (const auto* cur = ctx.query_containers.get(); cur != nullptr; cur = cur->parent.get()) {
    if (!cq_name_matches(*cur, name)) continue;
    if (need_block) {
      if (cur->type == ComputedStyle::ContainerType::Size) return cur;
    } else {
      if (cur->type == ComputedStyle::ContainerType::InlineSize ||
          cur->type == ComputedStyle::ContainerType::Size) {
        return cur;
      }
    }
  }
  return nullptr;
}

bool find_style_container(const CascadeContext& ctx, std::string_view name,
                          const ComputedStyle::CustomProps*& out_props) {
  if (name.empty()) {
    out_props = ctx.parent != nullptr ? ctx.parent->custom_props.get() : nullptr;
    return true;
  }
  for (const auto* cur = ctx.query_containers.get(); cur != nullptr; cur = cur->parent.get()) {
    if (cq_name_matches(*cur, name)) {
      out_props = cur->custom_props.get();
      return true;
    }
  }
  out_props = nullptr;
  return false;
}

bool cq_is_size_feature_name(std::string_view name, bool& need_block) {
  if (name == "width" || name == "inline-size") return true;
  if (name == "height" || name == "block-size" || name == "aspect-ratio") {
    need_block = true;
    return true;
  }
  return false;
}

bool cq_compare(double a, std::string_view op, double b) {
  if (op == "<") return a < b - 1e-9;
  if (op == "<=") return a <= b + 1e-9;
  if (op == ">") return a > b + 1e-9;
  if (op == ">=") return a >= b - 1e-9;
  if (op == "=") return std::fabs(a - b) < 1e-9;
  return false;
}

CqTri eval_cq_range_feature(std::string_view t, const CascadeContext& ctx, std::string_view name,
                            int vw_px, int vh_px, int unit_cw_px, int unit_ch_px) {
  std::vector<std::string_view> operands;
  std::vector<std::string_view> ops;
  size_t start = 0;
  for (size_t i = 0; i < t.size(); ++i) {
    const char c = t[i];
    if (c == '<' || c == '>' || c == '=') {
      operands.push_back(trim_sv(t.substr(start, i - start)));
      size_t op_end = i + 1;
      std::string_view op_sv;
      if (c == '=') {
        if (i + 1 < t.size() && t[i + 1] == '=') return CqTri::Unknown;
        op_sv = "=";
      } else if (i + 1 < t.size() && t[i + 1] == '=') {
        op_end = i + 2;
        ++i;
        op_sv = (c == '<') ? std::string_view("<=") : std::string_view(">=");
      } else {
        op_sv = (c == '<') ? std::string_view("<") : std::string_view(">");
      }
      ops.push_back(op_sv);
      start = op_end;
    }
  }
  operands.push_back(trim_sv(t.substr(start)));
  if (ops.empty() || ops.size() > 2 || operands.size() != ops.size() + 1) return CqTri::Unknown;
  for (std::string_view o : operands) {
    if (o.empty()) return CqTri::Unknown;
  }
  if (ops.size() == 2) {
    const bool both_lt = (ops[0] == "<" || ops[0] == "<=") && (ops[1] == "<" || ops[1] == "<=");
    const bool both_gt = (ops[0] == ">" || ops[0] == ">=") && (ops[1] == ">" || ops[1] == ">=");
    if (!both_lt && !both_gt) return CqTri::Unknown;
  }

  int feat_idx = -1;
  bool need_block = false;
  for (size_t k = 0; k < operands.size(); ++k) {
    if (cq_is_size_feature_name(operands[k], need_block)) {
      if (feat_idx >= 0) return CqTri::Unknown;
      feat_idx = static_cast<int>(k);
    }
  }
  if (feat_idx < 0) return CqTri::Unknown;
  if (ops.size() == 2 && feat_idx != 1) return CqTri::Unknown;

  const ComputedStyle::QueryContainerInfo* c = find_size_container(ctx, name, need_block);
  if (c == nullptr) return CqTri::Unknown;

  const std::string_view fname = operands[static_cast<size_t>(feat_idx)];
  const double w = static_cast<double>(c->width_px);
  const double h = static_cast<double>(c->height_px);
  double metric = 0.0;
  bool is_ratio = false;
  if (fname == "width" || fname == "inline-size") {
    metric = w;
  } else if (fname == "height" || fname == "block-size") {
    metric = h;
  } else if (fname == "aspect-ratio") {
    if (h <= 0.0) return CqTri::Unknown;
    metric = w / h;
    is_ratio = true;
  } else {
    return CqTri::Unknown;
  }

  const double em_px = ctx.parent != nullptr ? static_cast<double>(std::max(1, ctx.parent->font_size_px)) : 16.0;
  const double root_px = static_cast<double>(std::max(1, ctx.root_font_size_px));
  std::vector<double> vals(operands.size(), 0.0);
  for (size_t k = 0; k < operands.size(); ++k) {
    if (static_cast<int>(k) == feat_idx) {
      vals[k] = metric;
    } else if (is_ratio) {
      if (!parse_ratio_val(operands[k], vals[k])) return CqTri::Unknown;
    } else {
      const auto px = eval_length_px(operands[k], em_px, 0.0, vw_px, vh_px, root_px, unit_cw_px, unit_ch_px);
      if (!px) return CqTri::Unknown;
      vals[k] = *px;
    }
  }
  for (size_t k = 0; k < ops.size(); ++k) {
    if (!cq_compare(vals[k], ops[k], vals[k + 1])) return CqTri::False;
  }
  return CqTri::True;
}

CqTri eval_cq_size_feature(std::string_view inner, const CascadeContext& ctx, std::string_view name,
                           int vw_px, int vh_px, int unit_cw_px, int unit_ch_px) {
  const std::string t = lower_str(trim_sv(inner));
  if (t.empty()) return CqTri::Unknown;
  if (t.find('<') != std::string::npos || t.find('>') != std::string::npos || t.find('=') != std::string::npos) {
    return eval_cq_range_feature(t, ctx, name, vw_px, vh_px, unit_cw_px, unit_ch_px);
  }
  const size_t colon = t.find(':');
  if (colon == std::string::npos) {
    bool need_block = false;
    if (!cq_is_size_feature_name(t, need_block)) return CqTri::Unknown;
    const ComputedStyle::QueryContainerInfo* c = find_size_container(ctx, name, need_block);
    if (c == nullptr) return CqTri::Unknown;
    if (t == "width" || t == "inline-size") return c->width_px > 0 ? CqTri::True : CqTri::False;
    if (t == "height" || t == "block-size") return c->height_px > 0 ? CqTri::True : CqTri::False;
    if (t == "aspect-ratio") return (c->width_px > 0 && c->height_px > 0) ? CqTri::True : CqTri::False;
    return CqTri::Unknown;
  }

  const std::string_view tv(t);
  const std::string_view raw_name = trim_sv(tv.substr(0, colon));
  const std::string_view val = trim_sv(tv.substr(colon + 1));
  if (raw_name.empty() || val.empty()) return CqTri::Unknown;

  std::string base_name(raw_name);
  int mode = 0;  // 0 exact, 1 min, 2 max
  if (base_name.rfind("min-", 0) == 0) {
    mode = 1;
    base_name = base_name.substr(4);
  } else if (base_name.rfind("max-", 0) == 0) {
    mode = 2;
    base_name = base_name.substr(4);
  }

  const double em_px = ctx.parent != nullptr ? static_cast<double>(std::max(1, ctx.parent->font_size_px)) : 16.0;
  const double root_px = static_cast<double>(std::max(1, ctx.root_font_size_px));

  if (base_name == "width" || base_name == "inline-size" || base_name == "height" || base_name == "block-size") {
    const bool need_block = (base_name == "height" || base_name == "block-size");
    const ComputedStyle::QueryContainerInfo* c = find_size_container(ctx, name, need_block);
    if (c == nullptr) return CqTri::Unknown;
    const auto px = eval_length_px(val, em_px, 0.0, vw_px, vh_px, root_px, unit_cw_px, unit_ch_px);
    if (!px) return CqTri::Unknown;
    const double cur = need_block ? static_cast<double>(c->height_px) : static_cast<double>(c->width_px);
    if (mode == 1) return cur >= *px - 1e-9 ? CqTri::True : CqTri::False;
    if (mode == 2) return cur <= *px + 1e-9 ? CqTri::True : CqTri::False;
    return std::fabs(cur - *px) < 1e-9 ? CqTri::True : CqTri::False;
  }

  if (raw_name == "orientation") {
    const ComputedStyle::QueryContainerInfo* c = find_size_container(ctx, name, true);
    if (c == nullptr) return CqTri::Unknown;
    if (val == "portrait") return c->height_px >= c->width_px ? CqTri::True : CqTri::False;
    if (val == "landscape") return c->width_px > c->height_px ? CqTri::True : CqTri::False;
    return CqTri::Unknown;
  }

  if (base_name == "aspect-ratio") {
    const ComputedStyle::QueryContainerInfo* c = find_size_container(ctx, name, true);
    if (c == nullptr || c->height_px <= 0) return CqTri::Unknown;
    double target = 0.0;
    if (!parse_ratio_val(val, target)) return CqTri::Unknown;
    const double cur = static_cast<double>(c->width_px) / static_cast<double>(c->height_px);
    if (mode == 1) return cur >= target - 1e-9 ? CqTri::True : CqTri::False;
    if (mode == 2) return cur <= target + 1e-9 ? CqTri::True : CqTri::False;
    return std::fabs(cur - target) < 1e-9 ? CqTri::True : CqTri::False;
  }

  return CqTri::Unknown;
}

bool cq_has_top_level_logic(std::string_view inner) {
  const std::string_view t = trim_sv(inner);
  if (t.empty()) return false;
  if (t.front() == '(') return true;
  if (t.size() >= 6 && ieq(t.substr(0, 6), "style(")) return true;
  if (t.size() >= 4 && ieq(t.substr(0, 3), "not") && (is_ws(t[3]) || t[3] == '(')) return true;
  int depth = 0;
  char quote = 0;
  for (size_t k = 0; k < t.size(); ++k) {
    const char ch = t[k];
    if (quote != 0) {
      if (ch == '\\') { ++k; continue; }
      if (ch == quote) quote = 0;
      continue;
    }
    if (ch == '"' || ch == '\'') { quote = ch; continue; }
    if (ch == '(') { ++depth; continue; }
    if (ch == ')' && depth > 0) { --depth; continue; }
    if (depth == 0 && k > 0 && (is_ws(t[k - 1]) || t[k - 1] == ')')) {
      if (k + 3 < t.size() && ieq(t.substr(k, 3), "and") && (is_ws(t[k + 3]) || t[k + 3] == '(')) return true;
      if (k + 2 < t.size() && ieq(t.substr(k, 2), "or") && (is_ws(t[k + 2]) || t[k + 2] == '(')) return true;
    }
  }
  return false;
}

struct StyleQueryParser {
  std::string_view s;
  bool have_container = false;
  const ComputedStyle::CustomProps* props = nullptr;
  size_t i = 0;

  void ws() {
    while (i < s.size() && is_ws(s[i])) ++i;
  }
  bool consume_word(std::string_view w) {
    ws();
    if (i + w.size() > s.size()) return false;
    if (!ieq(s.substr(i, w.size()), w)) return false;
    if (i + w.size() < s.size()) {
      const char c = s[i + w.size()];
      if (!(is_ws(c) || c == '(')) return false;
    }
    i += w.size();
    return true;
  }
  CqTri eval_decl(std::string_view decl) const {
    if (!have_container) return CqTri::Unknown;
    const std::string_view d = trim_sv(decl);
    if (d.empty()) return CqTri::Unknown;
    const size_t colon = d.find(':');
    if (colon == std::string_view::npos) {
      if (d.size() < 2 || d[0] != '-' || d[1] != '-') return CqTri::Unknown;
      if (props == nullptr) return CqTri::False;
      return props->find(std::string(d)) != props->end() ? CqTri::True : CqTri::False;
    }
    const std::string_view prop = trim_sv(d.substr(0, colon));
    const std::string_view expected = trim_sv(d.substr(colon + 1));
    if (prop.size() < 2 || prop[0] != '-' || prop[1] != '-') return CqTri::Unknown;
    const bool is_initial = ieq(expected, "initial");
    if (props == nullptr) return is_initial ? CqTri::True : CqTri::False;
    const auto it = props->find(std::string(prop));
    if (it == props->end()) return is_initial ? CqTri::True : CqTri::False;
    if (is_initial) return CqTri::False;
    return trim_sv(it->second) == expected ? CqTri::True : CqTri::False;
  }
  CqTri parse_or() {
    CqTri left = parse_and();
    while (consume_word("or")) {
      left = cq_or(left, parse_and());
    }
    return left;
  }
  CqTri parse_and() {
    CqTri left = parse_not();
    while (consume_word("and")) {
      left = cq_and(left, parse_not());
    }
    return left;
  }
  CqTri parse_not() {
    if (consume_word("not")) return cq_not(parse_not());
    return parse_unit();
  }
  CqTri parse_unit() {
    ws();
    if (i >= s.size()) return CqTri::Unknown;
    if (s[i] == '(') {
      const size_t close = matching_paren(s, i);
      if (close == std::string_view::npos) { i = s.size(); return CqTri::Unknown; }
      const std::string_view inner = trim_sv(s.substr(i + 1, close - i - 1));
      i = close + 1;
      if (cq_has_top_level_logic(inner)) {
        StyleQueryParser sub{inner, have_container, props, 0};
        const CqTri r = sub.parse_or();
        sub.ws();
        return sub.i == inner.size() ? r : CqTri::Unknown;
      }
      return eval_decl(inner);
    }
    // Bare declaration inside style(--prop: val) or style(--prop).
    const std::string_view rest = trim_sv(s.substr(i));
    i = s.size();
    return eval_decl(rest);
  }
};

struct ContainerCondParser {
  std::string_view s;
  const CascadeContext& ctx;
  std::string_view name;
  int vw_px;
  int vh_px;
  int unit_cw_px;
  int unit_ch_px;
  size_t i = 0;

  void ws() {
    while (i < s.size() && is_ws(s[i])) ++i;
  }
  bool consume_word(std::string_view w) {
    ws();
    if (i + w.size() > s.size()) return false;
    if (!ieq(s.substr(i, w.size()), w)) return false;
    if (i + w.size() < s.size()) {
      const char c = s[i + w.size()];
      if (!(is_ws(c) || c == '(')) return false;
    }
    i += w.size();
    return true;
  }
  CqTri parse_or() {
    CqTri left = parse_and();
    while (consume_word("or")) {
      left = cq_or(left, parse_and());
    }
    return left;
  }
  CqTri parse_and() {
    CqTri left = parse_not();
    while (consume_word("and")) {
      left = cq_and(left, parse_not());
    }
    return left;
  }
  CqTri parse_not() {
    if (consume_word("not")) return cq_not(parse_not());
    return parse_unit();
  }
  CqTri parse_unit() {
    ws();
    if (i >= s.size()) return CqTri::Unknown;
    if (s[i] == '(') {
      const size_t close = matching_paren(s, i);
      if (close == std::string_view::npos) { i = s.size(); return CqTri::Unknown; }
      const std::string_view inner = trim_sv(s.substr(i + 1, close - i - 1));
      i = close + 1;
      if (cq_has_top_level_logic(inner)) {
        ContainerCondParser sub{inner, ctx, name, vw_px, vh_px, unit_cw_px, unit_ch_px, 0};
        const CqTri r = sub.parse_or();
        sub.ws();
        return sub.i == inner.size() ? r : CqTri::Unknown;
      }
      return eval_cq_size_feature(inner, ctx, name, vw_px, vh_px, unit_cw_px, unit_ch_px);
    }
    // Function token such as style(...).
    size_t fn_start = i;
    while (i < s.size() && is_ident_char(s[i])) ++i;
    if (i == fn_start || i >= s.size() || s[i] != '(') {
      i = s.size();
      return CqTri::Unknown;
    }
    const std::string_view fn_name = s.substr(fn_start, i - fn_start);
    const size_t close = matching_paren(s, i);
    if (close == std::string_view::npos) { i = s.size(); return CqTri::Unknown; }
    const std::string_view arg = trim_sv(s.substr(i + 1, close - i - 1));
    i = close + 1;
    if (ieq(fn_name, "style")) {
      const ComputedStyle::CustomProps* props = nullptr;
      const bool have = find_style_container(ctx, name, props);
      StyleQueryParser sp{arg, have, props, 0};
      const CqTri r = sp.parse_or();
      sp.ws();
      return sp.i == arg.size() ? r : CqTri::Unknown;
    }
    return CqTri::Unknown;
  }
};

bool eval_single_container_query(std::string_view raw, const CascadeContext& ctx) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  std::string_view name;
  std::string_view cond = t;
  if (t.front() != '(') {
    size_t k = 0;
    while (k < t.size() && is_ident_char(t[k])) ++k;
    if (k > 0) {
      const std::string_view tok = t.substr(0, k);
      const std::string tok_lo = lower_str(tok);
      const bool is_kw = (tok_lo == "not" || tok_lo == "and" || tok_lo == "or");
      const bool is_fn = (k < t.size() && t[k] == '(');
      if (!is_kw && !is_fn) {
        if (tok_lo == "none") return false;
        name = tok;
        cond = trim_sv(t.substr(k));
      }
    }
  }
  if (cond.empty()) return false;
  const int vw_px = std::max(1, ctx.viewport_cols) * 8;
  const int vh_px = std::max(1, ctx.viewport_rows) * 16;
  int cw_px = vw_px;
  int ch_px = vh_px;
  resolve_container_units(ctx, vw_px, vh_px, cw_px, ch_px);
  ContainerCondParser p{cond, ctx, name, vw_px, vh_px, cw_px, ch_px, 0};
  const CqTri r = p.parse_or();
  p.ws();
  return r == CqTri::True && p.i == cond.size();
}

}  // namespace

void resolve_container_units(const CascadeContext& ctx, int vw_px, int vh_px,
                             int& out_cw_px, int& out_ch_px) {
  bool found_w = false;
  bool found_h = false;
  for (const auto* cur = ctx.query_containers.get(); cur != nullptr; cur = cur->parent.get()) {
    if (!found_w && (cur->type == ComputedStyle::ContainerType::InlineSize ||
                     cur->type == ComputedStyle::ContainerType::Size)) {
      out_cw_px = cur->width_px;
      found_w = true;
    }
    if (!found_h && cur->type == ComputedStyle::ContainerType::Size) {
      out_ch_px = cur->height_px;
      found_h = true;
    }
    if (found_w && found_h) break;
  }
  if (!found_w) out_cw_px = ctx.container_width_px > 0 ? ctx.container_width_px : vw_px;
  if (!found_h) out_ch_px = ctx.container_height_px > 0 ? ctx.container_height_px : vh_px;
}

bool container_query_matches(std::string_view prelude, const CascadeContext& ctx) {
  const std::string_view q = trim_sv(prelude);
  if (q.empty()) return false;
  for (const std::string_view part : split_top_level(q, ',')) {
    if (eval_single_container_query(part, ctx)) return true;
  }
  return false;
}
}  // namespace detail

// --------------------------------------------------------------- CssParser

struct CssParser {
  StyleSheet& sheet;
  MediaContext media;
  std::string base_url;
  const std::map<std::string, std::string>* external;
  int parse_depth;
  std::set<std::string>* seen;
  int initial_layer = -2;  // -2 = none; otherwise layer id for @import layer(...)
  int initial_layer_order = 0;
  std::shared_ptr<SelectorList> current_scope_start;
  std::shared_ptr<SelectorList> current_scope_end;
  std::shared_ptr<SelectorList> current_outer_scope_start;
  std::shared_ptr<SelectorList> current_outer_scope_end;
  bool current_starting_style = false;
  std::vector<std::string> current_container_queries;
  NamespaceMap namespaces_;
  bool namespace_phase_ = true;  // @namespace allowed until another rule/at-rule

  struct LayerCtx {
    int id = -1;  // -1 unlayered, >= 0 layer id
    int primary_order = 0;
    std::string prefix;
    struct Entry {
      int id;
      int order;
    };
    std::vector<Entry> layers;
  };

  CssParser(StyleSheet& s, const MediaContext& m, std::string base,
            const std::map<std::string, std::string>* ext, int d, std::set<std::string>* seen_set)
      : sheet(s), media(m), base_url(std::move(base)), external(ext), parse_depth(d), seen(seen_set) {}

  void parse_stylesheet(std::string_view css) {
    std::string clean_storage;
    std::string_view clean = css;
    if (css.find("/*") != std::string_view::npos) {
      clean_storage = strip_css_comments(css);
      clean = clean_storage;
    }
    LayerCtx ctx;
    ctx.id = initial_layer == -2 ? -1 : initial_layer;
    ctx.primary_order = initial_layer_order;
    int order_counter = 0;
    parse_block(clean, ctx, {}, PseudoElement::None, order_counter, 0);
  }

  void parse_block(std::string_view css, LayerCtx& ctx, const std::vector<ComplexSelector>& parent_selectors,
                   PseudoElement parent_pseudo, int& order_counter, int depth) {
    if (depth > 64) return;
    if (!parent_selectors.empty()) {
      parse_style_body(css, parent_selectors, parent_pseudo, ctx, sheet.next_order_++, depth);
      return;
    }
    size_t pos = 0;
    while (pos < css.size()) {
      while (pos < css.size() && (is_ws(css[pos]) || css[pos] == ';')) ++pos;
      if (pos >= css.size()) break;
      char kind = 0;
      const size_t delim = find_next_delim(css, pos, kind);
      if (kind == 0) {
        const std::string_view prelude = trim_sv(css.substr(pos));
        if (!prelude.empty()) handle_statement(prelude, ctx, order_counter, depth == 0);
        break;
      }
      if (kind == ';') {
        const std::string_view prelude = trim_sv(css.substr(pos, delim - pos));
        if (!prelude.empty()) handle_statement(prelude, ctx, order_counter, depth == 0);
        pos = delim + 1;
        continue;
      }
      const std::string_view prelude = trim_sv(css.substr(pos, delim - pos));
      const size_t close = find_block_end(css, delim);
      const std::string_view block = css.substr(delim + 1, close > delim + 1 ? close - delim - 1 : 0);
      pos = close < css.size() ? close + 1 : css.size();
      if (prelude.empty()) continue;
      handle_rule(prelude, block, ctx, parent_selectors, parent_pseudo, order_counter, depth);
    }
  }

  bool parse_namespace_value(std::string_view& rest, std::string& uri) {
    rest = trim_sv(rest);
    if (rest.empty()) return false;
    if (rest[0] == '"' || rest[0] == '\'') {
      const char q = rest[0];
      size_t i = 1;
      while (i < rest.size() && rest[i] != q) {
        if (rest[i] == '\\') i += 2;
        else ++i;
      }
      if (i >= rest.size()) return false;
      if (!parse_css_symbol_token(rest.substr(0, i + 1), false, uri)) return false;
      rest = trim_sv(rest.substr(i + 1));
      return true;
    }
    if (rest.size() >= 4 && ieq(rest.substr(0, 4), "url(")) {
      const size_t close = matching_paren(rest, 3);
      if (close == std::string_view::npos) return false;
      const std::string_view inner = trim_sv(rest.substr(4, close - 4));
      uri.clear();
      if (!inner.empty()) {
        if (inner.front() == '"' || inner.front() == '\'') {
          if (!parse_css_symbol_token(inner, false, uri)) return false;
        } else {
          for (size_t k = 0; k < inner.size(); ++k) {
            if (inner[k] == '\\' && k + 1 < inner.size()) uri.push_back(inner[++k]);
            else if (!is_ws(inner[k])) uri.push_back(inner[k]);
          }
        }
      }
      rest = trim_sv(rest.substr(close + 1));
      return true;
    }
    return false;
  }

  void parse_namespace_rule(std::string_view rest) {
    rest = trim_sv(rest);
    if (rest.empty()) return;
    std::string prefix;
    bool has_prefix = false;
    const bool starts_url = rest.size() >= 4 && ieq(rest.substr(0, 4), "url(");
    if (rest[0] != '"' && rest[0] != '\'' && !starts_url) {
      size_t i = 0;
      if (!read_css_ident(rest, i, prefix)) return;
      has_prefix = true;
      rest = trim_sv(rest.substr(i));
      if (rest.empty()) return;
    }
    std::string uri;
    if (!parse_namespace_value(rest, uri)) return;
    if (!rest.empty()) return;
    namespaces_[has_prefix ? prefix : std::string()] = std::move(uri);
  }

  std::vector<AtRuleDescriptor> parse_descriptors(std::string_view block) {
    std::vector<AtRuleDescriptor> out;
    for (Declaration d : parse_declaration_list(block)) {
      std::string name = lower_str(trim_sv(d.name));
      std::string value = std::string(trim_sv(d.value));
      if (name.empty() || value.empty()) continue;
      if (value.find("url(") != std::string::npos) value = resolve_css_url_refs(value, base_url);
      bool found = false;
      for (AtRuleDescriptor& e : out) {
        if (e.name == name) {
          e.value = std::move(value);
          e.important = d.important;
          found = true;
          break;
        }
      }
      if (!found) out.push_back(AtRuleDescriptor{std::move(name), std::move(value), d.important});
    }
    return out;
  }

  static bool valid_dashed_ident(std::string_view s) {
    if (s.size() < 3 || s[0] != '-' || s[1] != '-') return false;
    for (char c : s) {
      if (!is_ident_char(c)) return false;
    }
    return true;
  }

  static bool valid_page_selector(std::string_view raw, std::string& normalized) {
    std::string t;
    for (char c : trim_sv(raw)) {
      if (is_ws(c)) continue;
      t.push_back(c);
    }
    normalized.clear();
    if (t.empty()) return true;
    size_t colon = t.find(':');
    std::string name = colon == std::string::npos ? t : t.substr(0, colon);
    std::string pseudo = colon == std::string::npos ? std::string() : t.substr(colon + 1);
    if (!name.empty()) {
      size_t i = 0;
      std::string ident;
      if (!read_css_ident(name, i, ident) || i != name.size()) return false;
      if (ident == "auto") return false;
    }
    if (colon != std::string::npos) {
      if (pseudo.empty()) return false;
      const std::string plo = lower_str(pseudo);
      if (plo != "first" && plo != "left" && plo != "right" && plo != "blank") return false;
      pseudo = plo;
    }
    normalized = name;
    if (colon != std::string::npos) normalized += ":" + pseudo;
    return true;
  }

  void handle_page_rule(std::string_view rest, std::string_view block) {
    const std::vector<AtRuleDescriptor> desc = parse_descriptors(block);
    std::vector<std::string_view> sels;
    if (trim_sv(rest).empty()) sels.push_back(std::string_view());
    else sels = split_top_level(rest, ',');
    for (const std::string_view raw : sels) {
      std::string sel;
      if (!valid_page_selector(raw, sel)) continue;
      PageRule rule;
      rule.selector = std::move(sel);
      rule.descriptors = desc;
      rule.order = sheet.next_order_++;
      sheet.register_page_rule(std::move(rule));
    }
  }

  void handle_font_feature_values_rule(std::string_view rest, std::string_view block) {
    rest = trim_sv(rest);
    if (rest.empty()) return;
    std::map<std::string, std::vector<AtRuleDescriptor>> blocks;
    size_t pos = 0;
    while (pos < block.size()) {
      while (pos < block.size() && (is_ws(block[pos]) || block[pos] == ';')) ++pos;
      if (pos >= block.size()) break;
      char delim = 0;
      const size_t at = find_next_delim(block, pos, delim);
      if (delim != '{') {
        pos = delim == 0 ? block.size() : at + 1;
        continue;
      }
      const std::string_view prelude = trim_sv(block.substr(pos, at - pos));
      const size_t close = find_block_end(block, at);
      const std::string_view body = block.substr(at + 1, close > at + 1 ? close - at - 1 : 0);
      pos = close < block.size() ? close + 1 : block.size();
      if (prelude.size() < 2 || prelude[0] != '@') continue;
      size_t i = 1;
      std::string fname;
      if (!read_css_ident(prelude, i, fname)) continue;
      const std::string flo = lower_str(fname);
      if (flo != "styleset" && flo != "stylistic" && flo != "character-variant" &&
          flo != "swash" && flo != "ornaments" && flo != "annotation") continue;
      // Descriptor names in feature value blocks are custom identifiers
      // (e.g. nice: 1); keep their original spelling but trim whitespace.
      std::vector<AtRuleDescriptor> desc;
      for (Declaration d : parse_declaration_list(body)) {
        std::string name = std::string(trim_sv(d.name));
        std::string value = std::string(trim_sv(d.value));
        if (name.empty() || value.empty()) continue;
        bool found = false;
        for (AtRuleDescriptor& e : desc) {
          if (e.name == name) { e.value = std::move(value); e.important = d.important; found = true; break; }
        }
        if (!found) desc.push_back(AtRuleDescriptor{std::move(name), std::move(value), d.important});
      }
      if (!desc.empty()) blocks[flo] = std::move(desc);
    }
    if (blocks.empty()) return;
    for (const std::string_view raw_family : split_top_level(rest, ',')) {
      std::string family = std::string(trim_sv(raw_family));
      if (family.empty()) continue;
      FontFeatureValuesRule rule;
      rule.family = family;
      rule.blocks = blocks;
      rule.order = sheet.next_order_++;
      sheet.register_font_feature_values_rule(std::move(rule));
    }
  }

  void handle_position_try_rule(std::string_view rest, std::string_view block) {
    const std::string name = std::string(trim_sv(rest));
    if (!valid_dashed_ident(name)) return;
    PositionTryRule rule;
    rule.name = name;
    rule.descriptors = parse_descriptors(block);
    rule.order = sheet.next_order_++;
    sheet.register_position_try_rule(std::move(rule));
  }

  void handle_font_palette_values_rule(std::string_view rest, std::string_view block) {
    const std::string name = std::string(trim_sv(rest));
    if (!valid_dashed_ident(name)) return;
    FontPaletteValuesRule rule;
    rule.name = name;
    rule.descriptors = parse_descriptors(block);
    rule.order = sheet.next_order_++;
    sheet.register_font_palette_values_rule(std::move(rule));
  }

  void handle_statement(std::string_view prelude, LayerCtx& ctx, int& order_counter, bool top_level) {
    if (prelude.empty() || prelude[0] != '@') return;
    size_t i = 1;
    std::string name;
    if (!read_css_ident(prelude, i, name)) return;
    const std::string lo = lower_str(name);
    const std::string_view rest = trim_sv(prelude.substr(i));
    if (lo == "charset") return;
    if (lo == "import") {
      handle_import(rest, ctx, order_counter);
      return;
    }
    if (lo == "namespace") {
      if (top_level && namespace_phase_) parse_namespace_rule(rest);
      return;
    }
    if (top_level) namespace_phase_ = false;
    if (lo == "layer") {
      // Layer order statement: @layer a, b;
      for (const std::string_view part : split_top_level(rest, ',')) {
        const std::string nm = std::string(trim_sv(part));
        if (nm.empty()) continue;
        const std::string full = ctx.prefix.empty() ? nm : ctx.prefix + "." + nm;
        const int lid = sheet.intern_layer(full);
        ++order_counter;
        bool exists = false;
        for (const auto& e : ctx.layers) {
          if (e.id == lid) exists = true;
        }
        if (!exists) {
          ctx.layers.push_back({lid, ctx.primary_order + order_counter});
          sheet.note_layer_order(lid, ctx.primary_order + order_counter);
        }
      }
      return;
    }
  }

  void handle_import(std::string_view rest, LayerCtx& ctx, int& order_counter) {
    if (parse_depth >= 8) return;
    size_t consumed = 0;
    const std::string raw = extract_import_url(rest, consumed);
    if (raw.empty()) return;
    const std::string url = resolve_ref(base_url, raw);
    std::string_view tail = trim_sv(rest.substr(consumed));
    LayerCtx inner = ctx;
    // Optional layer(...) / layer keyword.
    bool is_layered = false;
    std::string layer_name;
    if (tail.size() >= 5 && ieq(tail.substr(0, 5), "layer")) {
      if (tail.size() == 5 || is_ws(tail[5]) || tail[5] == '(') {
        if (tail.size() > 5 && tail[5] == '(') {
          const size_t close = matching_paren(tail, 5);
          if (close != std::string_view::npos) {
            layer_name = std::string(trim_sv(tail.substr(6, close - 6)));
            tail = trim_sv(tail.substr(close + 1));
            is_layered = true;
          }
        } else {
          tail = trim_sv(tail.substr(5));
          is_layered = true;
        }
      }
    }
    bool supports_ok = true;
    if (tail.size() >= 8 && ieq(tail.substr(0, 8), "supports") && (tail.size() > 8 && tail[8] == '(')) {
      const size_t close = matching_paren(tail, 8);
      if (close != std::string_view::npos) {
        supports_ok = supports_condition_matches(tail.substr(9, close - 9), media);
        tail = trim_sv(tail.substr(close + 1));
      }
    }
    if (!supports_ok) return;
    if (!tail.empty() && !media_query_matches(tail, media)) return;
    if (external == nullptr) return;
    const auto it = external->find(url);
    if (it == external->end()) return;
    LayerCtx* use_ctx = &inner;
    LayerCtx layered_ctx;
    if (is_layered) {
      const std::string nm = layer_name.empty() ? std::string("anon") : layer_name;
      const std::string full = ctx.prefix.empty() ? nm : ctx.prefix + "." + nm;
      int lid = 0;
      if (layer_name.empty()) {
        lid = sheet.anonymous_layer();
        ++order_counter;
        layered_ctx.id = lid;
        layered_ctx.primary_order = ctx.primary_order + order_counter;
        layered_ctx.prefix = ctx.prefix;
        ctx.layers.push_back({lid, layered_ctx.primary_order});
        sheet.note_layer_order(lid, layered_ctx.primary_order);
      } else {
        lid = sheet.intern_layer(full);
        ++order_counter;
        layered_ctx.id = lid;
        layered_ctx.primary_order = ctx.primary_order + order_counter;
        layered_ctx.prefix = full;
        bool exists = false;
        for (const auto& e : ctx.layers) {
          if (e.id == lid) exists = true;
        }
        if (!exists) {
          ctx.layers.push_back({lid, layered_ctx.primary_order});
          sheet.note_layer_order(lid, layered_ctx.primary_order);
        }
      }
      use_ctx = &layered_ctx;
    }
    std::set<std::string> local_seen;
    std::set<std::string>& seen_set = seen != nullptr ? *seen : local_seen;
    if (!seen_set.insert(url).second) return;
    CssParser sub(sheet, media, url, external, parse_depth + 1, &seen_set);
    sub.initial_layer = use_ctx->id;
    sub.initial_layer_order = use_ctx->primary_order;
    sub.parse_stylesheet(it->second);
  }

  bool parse_counter_integer(std::string_view tok, int& out) {
    tok = trim_sv(tok);
    if (tok.empty()) return false;
    size_t i = 0;
    bool neg = false;
    if (tok[i] == '+' || tok[i] == '-') {
      neg = tok[i] == '-';
      ++i;
    }
    if (i >= tok.size()) return false;
    long long v = 0;
    for (; i < tok.size(); ++i) {
      if (!is_digit(tok[i])) return false;
      v = v * 10 + (tok[i] - '0');
      if (v > 2147483647LL) return false;
    }
    out = static_cast<int>(neg ? -v : v);
    return true;
  }

  bool parse_counter_string_token(std::string_view tok, std::string& out) {
    tok = trim_sv(tok);
    out.clear();
    if (tok.empty()) return false;
    if (tok.front() == '"' || tok.front() == '\'') {
      const char q = tok.front();
      size_t i = 1;
      bool closed = false;
      while (i < tok.size()) {
        const char c = tok[i++];
        if (c == q) {
          closed = true;
          break;
        }
        if (c == '\\') {
          if (i >= tok.size()) return false;
          const char e = tok[i];
          if (e == '\n' || e == '\f' || e == '\r') {
            if (e == '\r' && i + 1 < tok.size() && tok[i + 1] == '\n') ++i;
            ++i;
            continue;
          }
          auto hexval = [](char h) -> int {
            if (h >= '0' && h <= '9') return h - '0';
            if (h >= 'a' && h <= 'f') return h - 'a' + 10;
            if (h >= 'A' && h <= 'F') return h - 'A' + 10;
            return -1;
          };
          if (hexval(e) >= 0) {
            char32_t cp = 0;
            int digits = 0;
            while (i < tok.size() && digits < 6 && hexval(tok[i]) >= 0) {
              cp = cp * 16 + static_cast<char32_t>(hexval(tok[i]));
              ++i;
              ++digits;
            }
            if (i < tok.size() && is_ws(tok[i])) {
              const char ws = tok[i++];
              if (ws == '\r' && i < tok.size() && tok[i] == '\n') ++i;
            }
            if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
            append_utf8_cp(out, cp);
          } else {
            append_utf8_cp(out, static_cast<unsigned char>(e));
            ++i;
          }
          continue;
        }
        out.push_back(c);
      }
      if (!closed) return false;
      while (i < tok.size() && is_ws(tok[i])) ++i;
      return i == tok.size();
    }
    size_t i = 0;
    if (!read_css_ident(tok, i, out)) return false;
    return i == tok.size();
  }

  bool parse_counter_symbols_value(std::string_view value, std::vector<CounterSymbol>& out) {
    out.clear();
    const auto toks = split_top_level_ws(value);
    if (toks.empty()) return false;
    for (const std::string_view tok : toks) {
      CounterSymbol sym;
      if (!parse_css_counter_symbol(tok, true, sym)) return false;
      out.push_back(std::move(sym));
    }
    return true;
  }

  bool parse_counter_string_list(std::string_view value, std::vector<std::string>& out) {
    out.clear();
    const auto toks = split_top_level_ws(value);
    if (toks.empty()) return false;
    for (const std::string_view tok : toks) {
      std::string sym;
      if (!parse_counter_string_token(tok, sym)) return false;
      out.push_back(std::move(sym));
    }
    return true;
  }

  bool parse_counter_additive(std::string_view value, std::vector<std::pair<int, std::string>>& out) {
    out.clear();
    int previous_weight = 0;
    bool first = true;
    for (const std::string_view part : split_top_level(value, ',')) {
      const auto toks = split_top_level_ws(part);
      if (toks.size() != 2) return false;
      int weight = 0;
      std::string sym;
      if (parse_counter_integer(toks[0], weight)) {
        if (!parse_counter_string_token(toks[1], sym)) return false;
      } else if (parse_counter_integer(toks[1], weight)) {
        if (!parse_counter_string_token(toks[0], sym)) return false;
      } else {
        return false;
      }
      if (weight < 0) return false;
      if (!first && weight >= previous_weight) return false;
      first = false;
      previous_weight = weight;
      out.emplace_back(weight, std::move(sym));
    }
    return !out.empty();
  }

  bool parse_counter_bound(std::string_view tok, bool lower, int& out) {
    tok = trim_sv(tok);
    if (ieq(tok, "infinite")) {
      out = lower ? INT_MIN : INT_MAX;
      return true;
    }
    return parse_counter_integer(tok, out);
  }

  bool parse_counter_range(std::string_view value, bool& auto_range, std::vector<std::pair<int, int>>& ranges) {
    const std::string_view t = trim_sv(value);
    if (ieq(t, "auto")) {
      auto_range = true;
      ranges.clear();
      return true;
    }
    std::vector<std::pair<int, int>> parsed;
    for (const std::string_view part : split_top_level(t, ',')) {
      const auto toks = split_top_level_ws(part);
      if (toks.size() != 2) return false;
      int lo = 0, hi = 0;
      if (!parse_counter_bound(toks[0], true, lo) || !parse_counter_bound(toks[1], false, hi)) return false;
      if (lo > hi) return false;
      parsed.emplace_back(lo, hi);
    }
    if (parsed.empty()) return false;
    auto_range = false;
    ranges = std::move(parsed);
    return true;
  }

  bool parse_counter_system(std::string_view value, CounterSystem& system, int& fixed_first,
                            std::string& extends_name) {
    const auto toks = split_top_level_ws(value);
    if (toks.empty()) return false;
    const std::string kw = lower_str(toks[0]);
    if ((kw == "cyclic" || kw == "numeric" || kw == "alphabetic" || kw == "symbolic" ||
         kw == "additive") && toks.size() == 1) {
      if (kw == "cyclic") system = CounterSystem::Cyclic;
      else if (kw == "numeric") system = CounterSystem::Numeric;
      else if (kw == "alphabetic") system = CounterSystem::Alphabetic;
      else if (kw == "symbolic") system = CounterSystem::Symbolic;
      else system = CounterSystem::Additive;
      fixed_first = 1;
      return true;
    }
    if (kw == "fixed" && (toks.size() == 1 || toks.size() == 2)) {
      int first = 1;
      if (toks.size() == 2 && !parse_counter_integer(toks[1], first)) return false;
      system = CounterSystem::Fixed;
      fixed_first = first;
      return true;
    }
    if (kw == "extends" && toks.size() == 2) {
      size_t i = 0;
      if (!read_css_ident(toks[1], i, extends_name) || i != toks[1].size()) return false;
      system = CounterSystem::Extends;
      return true;
    }
    return false;
  }

  bool valid_counter_style_name(std::string_view raw, std::string& out) {
    raw = trim_sv(raw);
    size_t i = 0;
    if (!read_css_ident(raw, i, out) || i != raw.size()) return false;
    const std::string lo = lower_str(out);
    if (lo == "none" || lo == "decimal" || lo == "default" || lo == "disc" || lo == "circle" ||
        lo == "square" || lo == "disclosure-open" || lo == "disclosure-closed" ||
        lo == "initial" || lo == "inherit" || lo == "unset" || lo == "revert" || lo == "revert-layer") {
      return false;
    }
    return true;
  }

  void parse_counter_style_rule(std::string_view prelude, std::string_view block) {
    CounterStyle cs;
    if (!valid_counter_style_name(prelude, cs.name)) return;
    for (const Declaration& d : parse_declaration_list(block)) {
      const std::string prop = lower_str(d.name);
      const std::string_view value = trim_sv(d.value);
      if (prop == "system") {
        CounterSystem sys = cs.system;
        int first = 1;
        std::string ext;
        if (parse_counter_system(value, sys, first, ext)) {
          cs.system = sys;
          cs.fixed_first = first;
          cs.extends_name = std::move(ext);
          cs.system_set = true;
        }
      } else if (prop == "symbols") {
        std::vector<CounterSymbol> syms;
        if (parse_counter_symbols_value(value, syms)) {
          if (!base_url.empty()) {
            for (CounterSymbol& sym : syms) {
              if (sym.is_image()) sym.value = resolve_ref(base_url, sym.value);
            }
          }
          cs.symbols = std::move(syms);
          cs.symbols_set = true;
        }
      } else if (prop == "additive-symbols") {
        std::vector<std::pair<int, std::string>> tuples;
        if (parse_counter_additive(value, tuples)) {
          cs.additive_symbols = std::move(tuples);
          cs.additive_set = true;
        }
      } else if (prop == "negative") {
        std::vector<std::string> syms;
        if ((value.empty() || parse_counter_string_list(value, syms)) && syms.size() >= 1 &&
            syms.size() <= 2) {
          cs.negative_prefix = syms[0];
          cs.negative_suffix = syms.size() == 2 ? syms[1] : std::string();
          cs.negative_set = true;
        }
      } else if (prop == "prefix" || prop == "suffix") {
        std::string sym;
        if (parse_counter_string_token(value, sym)) {
          if (prop == "prefix") {
            cs.prefix = std::move(sym);
            cs.prefix_set = true;
          } else {
            cs.suffix = std::move(sym);
            cs.suffix_set = true;
          }
        }
      } else if (prop == "pad") {
        const auto toks = split_top_level_ws(value);
        int len = 0;
        std::string sym;
        if (toks.size() == 2) {
          if (parse_counter_integer(toks[0], len) && len >= 0 &&
              parse_counter_string_token(toks[1], sym)) {
            cs.pad_length = len;
            cs.pad_symbol = std::move(sym);
            cs.pad_set = true;
          } else if (parse_counter_integer(toks[1], len) && len >= 0 &&
                     parse_counter_string_token(toks[0], sym)) {
            cs.pad_length = len;
            cs.pad_symbol = std::move(sym);
            cs.pad_set = true;
          }
        }
      } else if (prop == "range") {
        bool auto_range = true;
        std::vector<std::pair<int, int>> ranges;
        if (parse_counter_range(value, auto_range, ranges)) {
          cs.range_auto = auto_range;
          cs.ranges = std::move(ranges);
          cs.range_set = true;
        }
      } else if (prop == "fallback") {
        const auto toks = split_top_level_ws(value);
        if (toks.size() == 1) {
          std::string name;
          size_t i = 0;
          if (read_css_ident(toks[0], i, name) && i == toks[0].size()) {
            cs.fallback = std::move(name);
            cs.fallback_set = true;
          }
        }
      }
      // speak-as and unknown descriptors are accepted and ignored.
    }
    if (cs.system == CounterSystem::Extends) {
      if (cs.extends_name.empty()) return;
    } else {
      bool defines = false;
      switch (cs.system) {
        case CounterSystem::Cyclic:
        case CounterSystem::Symbolic:
        case CounterSystem::Fixed:
          defines = !cs.symbols.empty();
          break;
        case CounterSystem::Numeric:
        case CounterSystem::Alphabetic:
          defines = cs.symbols.size() >= 2;
          break;
        case CounterSystem::Additive:
          defines = !cs.additive_symbols.empty();
          break;
        case CounterSystem::Complex:
        case CounterSystem::Extends:
          defines = true;
          break;
      }
      if (!defines) return;
      if (cs.system == CounterSystem::Numeric || cs.system == CounterSystem::Alphabetic ||
          cs.system == CounterSystem::Additive) {
        for (const CounterSymbol& sym : cs.symbols) {
          if (sym.is_image()) return;
        }
      }
    }
    sheet.register_counter_style(std::move(cs));
  }

  std::string_view document_url() const {
    return !media.document_url.empty() ? std::string_view(media.document_url) : std::string_view(base_url);
  }

  bool document_predicate_matches(std::string_view pred) {
    pred = trim_sv(pred);
    if (pred.empty() || pred.back() != ')') return false;
    const size_t lp = pred.find('(');
    if (lp == std::string_view::npos) return false;
    const std::string fn = lower_str(trim_sv(pred.substr(0, lp)));
    const std::string_view arg = trim_sv(pred.substr(lp + 1, pred.size() - lp - 2));
    const std::string doc(document_url());
    if (fn == "url") {
      std::string want;
      if (!arg.empty() && (arg.front() == '"' || arg.front() == '\'')) {
        if (!parse_css_symbol_token(arg, false, want)) return false;
      } else {
        want = std::string(arg);
        if (want.empty()) return false;
      }
      return !doc.empty() && doc == want;
    }
    if (fn == "media-document") {
      std::string s;
      if (!arg.empty() && (arg.front() == '"' || arg.front() == '\'')) {
        if (!parse_css_symbol_token(arg, false, s)) return false;
      } else {
        s = std::string(arg);
      }
      const std::string lo = lower_str(s);
      if (lo == "all") return true;
      if (lo == "video" || lo == "audio" || lo == "image") return false;
      return media_query_matches(s, media);
    }
    std::string s;
    if (!parse_css_symbol_token(arg, false, s)) return false;
    if (fn == "url-prefix") return !doc.empty() && doc.rfind(s, 0) == 0;
    if (fn == "domain") {
      const std::string dom = lower_str(s);
      if (dom.empty() || dom.front() == '.') return false;
      auto u = btui::net::parse_url(doc);
      if (!u) return false;
      const std::string host = lower_str(u->host);
      if (host == dom) return true;
      return host.size() > dom.size() && host.compare(host.size() - dom.size(), dom.size(), dom) == 0 &&
             host[host.size() - dom.size() - 1] == '.';
    }
    if (fn == "regexp") {
      if (doc.empty()) return false;
      try {
        const std::regex re(s, std::regex::ECMAScript);
        return std::regex_search(doc, re);
      } catch (const std::regex_error&) {
        return false;
      }
    }
    return false;
  }

  bool document_rule_matches(std::string_view rest) {
    for (const std::string_view part : split_top_level(rest, ',')) {
      const std::string_view pred = trim_sv(part);
      if (!pred.empty() && document_predicate_matches(pred)) return true;
    }
    return false;
  }

  void handle_rule(std::string_view prelude, std::string_view block, LayerCtx& ctx,
                   const std::vector<ComplexSelector>& parent_selectors, PseudoElement parent_pseudo,
                   int& order_counter, int depth) {
    if (depth > 64) return;
    if (depth == 0) namespace_phase_ = false;
    if (!prelude.empty() && prelude[0] == '@') {
      size_t i = 1;
      std::string name;
      if (!read_css_ident(prelude, i, name)) return;
      const std::string lo = lower_str(name);
      const std::string_view rest = trim_sv(prelude.substr(i));
      if (lo == "page") {
        handle_page_rule(rest, block);
        return;
      }
      if (lo == "font-face") {
        if (!rest.empty()) return;
        FontFaceRule rule;
        rule.descriptors = parse_descriptors(block);
        if (rule.descriptors.empty()) return;
        rule.order = sheet.next_order_++;
        sheet.register_font_face_rule(std::move(rule));
        return;
      }
      if (lo == "font-feature-values") {
        handle_font_feature_values_rule(rest, block);
        return;
      }
      if (lo == "font-palette-values") {
        handle_font_palette_values_rule(rest, block);
        return;
      }
      if (lo == "position-try") {
        handle_position_try_rule(rest, block);
        return;
      }
      if (lo == "view-transition") {
        if (!rest.empty()) return;
        ViewTransitionRule rule;
        rule.descriptors = parse_descriptors(block);
        rule.order = sheet.next_order_++;
        sheet.register_view_transition_rule(std::move(rule));
        return;
      }
      if (lo == "counter-style") {
        parse_counter_style_rule(rest, block);
        return;
      }
      if (lo == "property") {
        PropertyRegistration reg;
        const std::string pname = lower_str(trim_sv(rest));
        if (pname.size() < 3 || pname[0] != '-' || pname[1] != '-') return;
        for (size_t pi = 2; pi < pname.size(); ++pi) {
          if (!is_ident_char(pname[pi])) return;
        }
        reg.name = pname;
        const auto decls = parse_declaration_list(block);
        bool have_syntax = false, have_inherits = false;
        bool syntax_ok = false, inherits_ok = false;
        for (const Declaration& d : decls) {
          const std::string prop = lower_str(trim_sv(d.name));
          const std::string_view value = trim_sv(d.value);
          if (prop == "syntax" && value.size() >= 2 && (value.front() == '\'' || value.front() == '"') && value.back() == value.front()) {
            const std::string syn = std::string(value.substr(1, value.size() - 2));
            have_syntax = true;
            if (property_syntax_valid(syn)) { reg.syntax = syn; syntax_ok = true; }
          } else if (prop == "inherits") {
            have_inherits = true;
            inherits_ok = ieq(value, "true") || ieq(value, "false");
            if (inherits_ok) reg.inherits = ieq(value, "true");
          } else if (prop == "initial-value") {
            reg.initial_value = std::string(value);
          }
        }
        if (!have_syntax || !syntax_ok || !have_inherits || !inherits_ok) return;
        if (reg.syntax == "*") {
          if (reg.initial_value.has_value() && reg.initial_value->empty()) return;
        } else {
          if (!reg.initial_value.has_value() || reg.initial_value->empty()) return;
          if (!property_value_accepts_syntax(reg.syntax, *reg.initial_value)) return;
        }
        sheet.register_property(std::move(reg));
        return;
      }
      if (lo == "media") {
        if (media_query_matches(rest, media))
          parse_block(block, ctx, parent_selectors, parent_pseudo, order_counter, depth + 1);
        return;
      }
      if (lo == "supports") {
        if (supports_condition_matches(rest, media))
          parse_block(block, ctx, parent_selectors, parent_pseudo, order_counter, depth + 1);
        return;
      }
      if (lo == "scope") {
        std::string_view start_text = rest, end_text;
        if (!rest.empty() && rest.front() == '(') {
          int d = 0; size_t close = 0;
          for (; close < rest.size(); ++close) { if (rest[close]=='(') ++d; else if (rest[close]==')') { --d; if (d==0) break; } }
          if (close < rest.size()) {
            start_text = trim_sv(rest.substr(1, close-1));
            std::string_view tail = trim_sv(rest.substr(close+1));
            if (tail.substr(0,2) == "to") { tail = trim_sv(tail.substr(2)); if (tail.size()>=2 && tail.front()=='(' && tail.back()==')') end_text=tail.substr(1,tail.size()-2); }
          }
        }
        auto prior_start=current_scope_start; auto prior_end=current_scope_end;
        auto prior_outer_start=current_outer_scope_start; auto prior_outer_end=current_outer_scope_end;
        if (!start_text.empty()) {
          SelectorList sl;
          if (parse_selector_list(start_text,false,false,sl,&namespaces_)) {
            if (prior_start) {
              current_outer_scope_start = prior_start;
              current_outer_scope_end = prior_end;
            }
            current_scope_start=std::make_shared<SelectorList>(std::move(sl));
          }
        }
        if (!end_text.empty()) { SelectorList sl; if (parse_selector_list(end_text,false,false,sl,&namespaces_)) current_scope_end=std::make_shared<SelectorList>(std::move(sl)); else current_scope_end.reset(); }
        parse_block(block,ctx,parent_selectors,parent_pseudo,order_counter,depth+1);
        current_scope_start=std::move(prior_start); current_scope_end=std::move(prior_end);
        current_outer_scope_start=std::move(prior_outer_start); current_outer_scope_end=std::move(prior_outer_end);
        return;
      }
      if (lo == "container") {
        if (!rest.empty()) {
          current_container_queries.emplace_back(rest);
          parse_block(block, ctx, parent_selectors, parent_pseudo, order_counter, depth + 1);
          current_container_queries.pop_back();
        }
        return;
      }
      if (lo == "layer") {
        if (rest.empty()) {
          const int lid = sheet.anonymous_layer();
          ++order_counter;
          LayerCtx inner;
          inner.id = lid;
          inner.primary_order = ctx.primary_order + order_counter;
          inner.prefix = ctx.prefix;
          ctx.layers.push_back({lid, inner.primary_order});
          sheet.note_layer_order(lid, inner.primary_order);
          int sub_counter = 0;
          parse_block(block, inner, parent_selectors, parent_pseudo, sub_counter, depth + 1);
        } else {
          for (const std::string_view part : split_top_level(rest, ',')) {
            const std::string nm = std::string(trim_sv(part));
            if (nm.empty()) continue;
            const std::string full = ctx.prefix.empty() ? nm : ctx.prefix + "." + nm;
            const int lid = sheet.intern_layer(full);
            ++order_counter;
            LayerCtx inner;
            inner.id = lid;
            inner.primary_order = ctx.primary_order + order_counter;
            inner.prefix = full;
            bool exists = false;
            for (const auto& e : ctx.layers) {
              if (e.id == lid) exists = true;
            }
            if (!exists) {
              ctx.layers.push_back({lid, inner.primary_order});
              sheet.note_layer_order(lid, inner.primary_order);
            }
            int sub_counter = 0;
            parse_block(block, inner, parent_selectors, parent_pseudo, sub_counter, depth + 1);
          }
        }
        return;
      }
      if (lo == "keyframes" || lo == "-webkit-keyframes" || lo == "-moz-keyframes" || lo == "-o-keyframes") {
        KeyframeRuleSet ruleset;
        if (!is_valid_keyframe_name(rest, ruleset.name)) return;
        if (parse_depth > 8) return;
        size_t kpos = 0;
        while (kpos < block.size()) {
          while (kpos < block.size() && (is_ws(block[kpos]) || block[kpos] == ';')) ++kpos;
          if (kpos >= block.size()) break;
          char kk = 0;
          const size_t kdelim = find_next_delim(block, kpos, kk);
          if (kk != '{') {
            kpos = kk == 0 ? block.size() : kdelim + 1;
            continue;
          }
          const std::string_view sel = trim_sv(block.substr(kpos, kdelim - kpos));
          const size_t kclose = find_block_end(block, kdelim);
          const std::string_view kbody = block.substr(kdelim + 1, kclose > kdelim + 1 ? kclose - kdelim - 1 : 0);
          kpos = kclose < block.size() ? kclose + 1 : block.size();
          if (sel.empty()) continue;
          KeyframeBlock kblock;
          bool kvalid = true;
          for (const std::string_view part : split_top_level(sel, ',')) {
            const std::string_view st = trim_sv(part);
            if (st.empty()) { kvalid = false; break; }
            const std::string slo = lower_str(st);
            if (slo == "from") {
              kblock.offsets.push_back(0.0);
              kblock.selectors.emplace_back("0%");
            } else if (slo == "to") {
              kblock.offsets.push_back(1.0);
              kblock.selectors.emplace_back("100%");
            } else if (st.back() == '%') {
              double pct = 0.0;
              if (!parse_css_number(st.substr(0, st.size() - 1), pct) || pct < 0.0 || pct > 100.0) {
                kvalid = false;
                break;
              }
              kblock.offsets.push_back(pct / 100.0);
              if (pct == std::floor(pct)) {
                kblock.selectors.push_back(std::to_string(static_cast<int>(pct)) + "%");
              } else {
                char buf[48];
                std::snprintf(buf, sizeof buf, "%g%%", pct);
                kblock.selectors.emplace_back(buf);
              }
            } else {
              kvalid = false;
              break;
            }
          }
          if (!kvalid || kblock.offsets.empty()) continue;
          for (Declaration d : parse_declaration_list(kbody)) {
            if (d.important) continue;  // !important is ignored in keyframes
            if (d.value.find("url(") != std::string::npos) d.value = resolve_css_url_refs(d.value, base_url);
            kblock.declarations.push_back(std::move(d));
          }
          if (kblock.declarations.empty()) continue;
          ruleset.blocks.push_back(std::move(kblock));
        }
        sheet.register_keyframes(std::move(ruleset));
        return;
      }
      if (lo == "starting-style") {
        const bool prior = current_starting_style;
        current_starting_style = true;
        parse_block(block, ctx, parent_selectors, parent_pseudo, order_counter, depth + 1);
        current_starting_style = prior;
        return;
      }
      if (lo == "document" || lo == "-moz-document") {
        if (document_rule_matches(rest))
          parse_block(block, ctx, parent_selectors, parent_pseudo, order_counter, depth + 1);
        return;
      }
      // @font-face, @page, @property, @counter-style, @font-feature-values, ... ignored.
      return;
    }
    // Style rule.
    if (parse_depth > 8) return;
    SelectorList list;
    if (!parse_selector_list(prelude, false, false, list, &namespaces_)) return;
    std::vector<ComplexSelector> combined;
    if (parent_selectors.empty()) {
      for (ComplexSelector& c : list.selectors) {
        if (c.pseudo == PseudoElement::None && parent_pseudo != PseudoElement::None) c.pseudo = parent_pseudo;
        combined.push_back(std::move(c));
      }
    } else {
      for (const ComplexSelector& parent : parent_selectors) {
        for (const ComplexSelector& child : list.selectors) combined.push_back(combine_nested(parent, child));
      }
    }
    if (combined.empty()) return;
    parse_style_body(block, combined, PseudoElement::None, ctx, sheet.next_order_++, depth + 1);
  }

  static bool compound_has_parent_ref(const CompoundSelector& c) {
    for (const SimpleSelector& ss : c.parts) {
      if (ss.kind == SimpleSelector::Kind::ParentRef) return true;
    }
    return false;
  }

  static ComplexSelector combine_nested(const ComplexSelector& parent, const ComplexSelector& child) {
    ComplexSelector out;
    if (!child.compounds.empty() && compound_has_parent_ref(child.compounds[0])) {
      out.compounds = parent.compounds;
      CompoundSelector merged = out.compounds.back();
      for (const SimpleSelector& ss : child.compounds[0].parts) {
        if (ss.kind != SimpleSelector::Kind::ParentRef) merged.parts.push_back(ss);
      }
      out.compounds.back() = merged;
      out.combinators = parent.combinators;
      for (size_t k = 1; k < child.compounds.size(); ++k) {
        if (k - 1 < child.combinators.size()) out.combinators.push_back(child.combinators[k - 1]);
        out.compounds.push_back(child.compounds[k]);
      }
    } else {
      out.compounds = parent.compounds;
      out.combinators = parent.combinators;
      out.combinators.push_back(child.leading != 0 ? child.leading : ' ');
      for (const CompoundSelector& c : child.compounds) out.compounds.push_back(c);
    }
    out.pseudo = child.pseudo != PseudoElement::None ? child.pseudo : parent.pseudo;
    out.pseudo_name = child.pseudo != PseudoElement::None ? child.pseudo_name : parent.pseudo_name;
    return out;
  }

  void parse_style_body(std::string_view block, const std::vector<ComplexSelector>& selectors_in,
                        PseudoElement inherited_pseudo, LayerCtx& ctx, uint32_t rule_order, int depth) {
    if (depth > 10) return;
    std::vector<ComplexSelector> selectors = selectors_in;
    for (ComplexSelector& c : selectors) {
      if (c.pseudo == PseudoElement::None) c.pseudo = inherited_pseudo;
    }
    std::vector<Declaration> decls;
    size_t pos = 0;
    while (pos < block.size()) {
      while (pos < block.size() && (is_ws(block[pos]) || block[pos] == ';')) ++pos;
      if (pos >= block.size()) break;
      char kind = 0;
      const size_t delim = find_next_delim(block, pos, kind);
      if (kind == '{') {
        const std::string_view prelude = trim_sv(block.substr(pos, delim - pos));
        const size_t close = find_block_end(block, delim);
        const std::string_view inner = block.substr(delim + 1, close > delim + 1 ? close - delim - 1 : 0);
        pos = close < block.size() ? close + 1 : block.size();
        if (prelude.empty()) continue;
        if (prelude[0] == '@') {
          int local_counter = 0;
          handle_rule(prelude, inner, ctx, selectors, PseudoElement::None, local_counter, depth + 1);
        } else {
          SelectorList child_list;
          if (!parse_selector_list(prelude, true, false, child_list, &namespaces_)) continue;
          std::vector<ComplexSelector> combined;
          for (const ComplexSelector& parent : selectors) {
            for (const ComplexSelector& child : child_list.selectors) {
              combined.push_back(combine_nested(parent, child));
            }
          }
          if (combined.empty()) continue;
          parse_style_body(inner, combined, PseudoElement::None, ctx, sheet.next_order_++, depth + 1);
        }
        continue;
      }
      const std::string_view segment =
          trim_sv(kind == ';' ? block.substr(pos, delim < block.size() ? delim - pos : std::string_view::npos)
                              : block.substr(pos));
      pos = kind == ';' && delim < block.size() ? delim + 1 : block.size();
      if (segment.empty()) continue;
      if (segment[0] == '@') {
        int local_counter = 0;
        handle_statement(segment, ctx, local_counter, false);
        continue;
      }
      Declaration d;
      if (parse_declaration(segment, d)) {
        if (d.value.find("url(") != std::string::npos) d.value = resolve_css_url_refs(d.value, base_url);
        decls.push_back(std::move(d));
      }
    }
    if (decls.empty()) return;
    // Group selectors by pseudo-element so each rule targets one kind.
    std::map<int, std::vector<ComplexSelector>> groups;
    for (ComplexSelector& c : selectors) {
      groups[static_cast<int>(c.pseudo)].push_back(std::move(c));
    }
    for (auto& g : groups) {
      StyleRule rule;
      rule.pseudo = static_cast<PseudoElement>(g.first);
      rule.starting_style = current_starting_style;
      rule.scope_start = current_scope_start;
      rule.scope_end = current_scope_end;
      rule.outer_scope_start = current_outer_scope_start;
      rule.outer_scope_end = current_outer_scope_end;
      rule.container_queries = current_container_queries;
      rule.declarations = decls;
      rule.order = rule_order;
      rule.layer = ctx.id >= 0 ? ctx.id : -1;
      for (const ComplexSelector& c : g.second) {
        rule.specificity.push_back(specificity_of(c));
        rule.selectors.push_back(c);
      }
      sheet.rules_.push_back(std::move(rule));
    }
  }
};

void StyleSheet::register_page_rule(PageRule rule) { page_rules_.push_back(std::move(rule)); }
void StyleSheet::register_font_face_rule(FontFaceRule rule) { font_face_rules_.push_back(std::move(rule)); }
void StyleSheet::register_font_feature_values_rule(FontFeatureValuesRule rule) {
  for (FontFeatureValuesRule& existing : font_feature_values_rules_) {
    if (existing.family == rule.family) {
      for (auto& kv : rule.blocks) existing.blocks[kv.first] = std::move(kv.second);
      existing.order = rule.order;
      return;
    }
  }
  font_feature_values_rules_.push_back(std::move(rule));
}
void StyleSheet::register_font_palette_values_rule(FontPaletteValuesRule rule) {
  for (FontPaletteValuesRule& existing : font_palette_values_rules_) {
    if (existing.name == rule.name) {
      existing = std::move(rule);
      return;
    }
  }
  font_palette_values_rules_.push_back(std::move(rule));
}
void StyleSheet::register_view_transition_rule(ViewTransitionRule rule) {
  view_transition_rules_.clear();
  view_transition_rules_.push_back(std::move(rule));
}
void StyleSheet::register_position_try_rule(PositionTryRule rule) {
  for (PositionTryRule& existing : position_try_rules_) {
    if (existing.name == rule.name) {
      existing = std::move(rule);
      return;
    }
  }
  position_try_rules_.push_back(std::move(rule));
}

void StyleSheet::add_css(std::string_view css) {
  MediaContext media;
  add_css(css, media, std::string(), nullptr);
}

void StyleSheet::add_css(std::string_view css, const MediaContext& media, const std::string& base_url,
                         const std::map<std::string, std::string>* external) {
  CssParser parser(*this, media, base_url, external, 0, nullptr);
  parser.parse_stylesheet(css);
}

std::vector<std::string> StyleSheet::used_background_urls(const Document& doc) const {
  std::vector<std::string> out;
  if (doc.root == nullptr) return out;
  auto scan_value = [&](std::string_view value) {
    size_t p = 0;
    while (p < value.size()) {
      const size_t u = value.find("url(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(value[u - 1]) || value[u - 1] == '-')) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < value.size() && is_ws(value[a])) ++a;
      size_t b = a;
      if (b < value.size() && (value[b] == '"' || value[b] == '\'')) {
        const char q = value[b++];
        a = b;
        while (b < value.size() && value[b] != q) ++b;
      } else {
        while (b < value.size() && value[b] != ')') ++b;
      }
      const std::string_view raw = trim_sv(value.substr(a, b - a));
      if (!raw.empty()) {
        const std::string url(raw);
        if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
          if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
        }
      }
      p = b < value.size() ? b + 1 : value.size();
    }
  };
  std::map<std::string, std::vector<std::string_view>> custom_values;
  for (const StyleRule& rule : rules_) {
    for (const Declaration& d : rule.declarations) {
      const std::string_view nm = trim_sv(d.name);
      if (nm.size() > 2 && nm[0] == '-' && nm[1] == '-') custom_values[std::string(nm)].push_back(d.value);
    }
  }
  auto scan_with_vars = [&](auto&& self, std::string_view value, int depth,
                            std::vector<std::string>& active) -> void {
    scan_value(value);
    if (depth >= 8) return;
    size_t p = 0;
    while (p < value.size()) {
      const size_t u = value.find("var(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(value[u - 1]) || value[u - 1] == '-')) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < value.size() && is_ws(value[a])) ++a;
      size_t b = a;
      while (b < value.size() && (is_ident_char(value[b]) || value[b] == '-')) ++b;
      const std::string_view name = value.substr(a, b - a);
      if (name.size() > 2 && name[0] == '-' && name[1] == '-') {
        const std::string key(name);
        if (std::find(active.begin(), active.end(), key) == active.end()) {
          active.push_back(key);
          const auto it = custom_values.find(key);
          if (it != custom_values.end()) {
            for (const std::string_view cv : it->second) self(self, cv, depth + 1, active);
          }
          active.pop_back();
        }
      }
      p = b > u ? b : u + 4;
    }
  };
  const MatchState state;
  std::vector<std::pair<uint32_t, uint32_t>> matched;
  walk_elements(doc.root.get(), [&](const Node& el) {
    for (unsigned pe = 0; pe <= static_cast<unsigned>(PseudoElement::FileSelectorButton); ++pe) {
      const PseudoElement target = static_cast<PseudoElement>(pe);
      if (target != PseudoElement::None && !has_pseudo_rules(target)) continue;
      matched.clear();
      matching_rules(el, state, target, matched);
      for (const auto& m : matched) {
        if (m.first >= rules_.size()) continue;
        for (const Declaration& d : rules_[m.first].declarations) {
          const std::string_view nm = trim_sv(d.name);
          if (!ieq(nm, "background") && !ieq(nm, "background-image") &&
              !ieq(nm, "-webkit-background-image"))
            continue;
          if (d.value.find("url(") != std::string::npos || d.value.find("var(") != std::string::npos) {
            std::vector<std::string> active;
            scan_with_vars(scan_with_vars, d.value, 0, active);
          }
        }
      }
    }
  });
  return out;
}

std::vector<std::string> StyleSheet::used_list_image_urls(const Document& doc) const {
  std::vector<std::string> out;
  if (doc.root == nullptr) return out;
  auto scan_value = [&](std::string_view value) {
    size_t p = 0;
    while (p < value.size()) {
      const size_t u = value.find("url(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(value[u - 1]) || value[u - 1] == '-')) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < value.size() && is_ws(value[a])) ++a;
      size_t b = a;
      if (b < value.size() && (value[b] == '"' || value[b] == '\'')) {
        const char q = value[b++];
        a = b;
        while (b < value.size() && value[b] != q) ++b;
      } else {
        while (b < value.size() && value[b] != ')') ++b;
      }
      const std::string_view raw = trim_sv(value.substr(a, b - a));
      if (!raw.empty()) {
        const std::string url(raw);
        if (url.rfind("http://", 0) == 0 || url.rfind("https://", 0) == 0) {
          if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
        }
      }
      p = b < value.size() ? b + 1 : value.size();
    }
  };
  const MatchState state;
  std::vector<std::pair<uint32_t, uint32_t>> matched;
  auto scan_rule = [&](uint32_t rule_idx) {
    if (rule_idx >= rules_.size()) return;
    for (const Declaration& d : rules_[rule_idx].declarations) {
      const std::string_view nm = trim_sv(d.name);
      if (!ieq(nm, "list-style-image") && !ieq(nm, "list-style") && !ieq(nm, "list-style-type")) continue;
      if (d.value.find("url(") != std::string::npos) scan_value(d.value);
    }
  };
  walk_elements(doc.root.get(), [&](const Node& el) {
    for (unsigned pe = 0; pe <= static_cast<unsigned>(PseudoElement::FileSelectorButton); ++pe) {
      const PseudoElement target = static_cast<PseudoElement>(pe);
      if (target != PseudoElement::None && !has_pseudo_rules(target)) continue;
      matched.clear();
      matching_rules(el, state, target, matched);
      for (const auto& m : matched) scan_rule(m.first);
    }
  });
  return out;
}

std::vector<std::string> StyleSheet::used_counter_style_image_urls(const Document& doc) const {
  std::vector<std::string> out;
  if (doc.root == nullptr) return out;
  auto add_url = [&](std::string_view url) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) return;
    if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(std::string(url));
  };
  auto scan_inline_symbols = [&](std::string_view value) {
    size_t p = 0;
    while (p < value.size()) {
      const size_t u = value.find("url(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(value[u - 1]) || value[u - 1] == '-')) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < value.size() && is_ws(value[a])) ++a;
      size_t b = a;
      if (b < value.size() && (value[b] == '"' || value[b] == '\'')) {
        const char q = value[b++];
        a = b;
        while (b < value.size() && value[b] != q) ++b;
      } else {
        while (b < value.size() && value[b] != ')') ++b;
      }
      const std::string_view raw = trim_sv(value.substr(a, b - a));
      if (!raw.empty()) add_url(raw);
      p = b < value.size() ? b + 1 : value.size();
    }
  };
  std::set<std::string> referenced;
  const MatchState state;
  std::vector<std::pair<uint32_t, uint32_t>> matched;
  auto scan_rule = [&](uint32_t rule_idx) {
    if (rule_idx >= rules_.size()) return;
    for (const Declaration& d : rules_[rule_idx].declarations) {
      const std::string_view nm = trim_sv(d.name);
      const bool list_prop = ieq(nm, "list-style") || ieq(nm, "list-style-type");
      const bool content_prop = ieq(nm, "content");
      if (!list_prop && !content_prop) continue;
      if (list_prop && d.value.find("url(") != std::string::npos) scan_inline_symbols(d.value);
      if (list_prop) {
        for (const std::string_view tok : split_top_level_ws(d.value)) {
          size_t i = 0;
          std::string ident;
          if (!read_css_ident(tok, i, ident) || i != tok.size()) continue;
          if (counter_styles_.find(ident) != counter_styles_.end()) referenced.insert(ident);
        }
        continue;
      }
      // content counter()/counters() (and target-counter()) reference a
      // counter style by custom-ident; ignore quoted string literals.
      size_t i = 0;
      while (i < d.value.size()) {
        const char c = d.value[i];
        if (c == '"' || c == '\'') {
          const char q = c;
          ++i;
          while (i < d.value.size() && d.value[i] != q) {
            if (d.value[i] == '\\' && i + 1 < d.value.size()) ++i;
            ++i;
          }
          if (i < d.value.size()) ++i;
          continue;
        }
        if (is_ident_char(c) || c == '-') {
          size_t j = i;
          std::string ident;
          if (read_css_ident(d.value, j, ident)) {
            if (counter_styles_.find(ident) != counter_styles_.end()) referenced.insert(ident);
            i = j;
            continue;
          }
        }
        ++i;
      }
    }
  };
  walk_elements(doc.root.get(), [&](const Node& el) {
    const PseudoElement pseudos[] = {PseudoElement::None, PseudoElement::Before,
                                     PseudoElement::After, PseudoElement::Marker};
    for (PseudoElement pe : pseudos) {
      if (pe != PseudoElement::None && !has_pseudo_rules(pe)) continue;
      matched.clear();
      matching_rules(el, state, pe, matched);
      for (const auto& m : matched) scan_rule(m.first);
    }
  });
  for (const std::string& name : referenced) {
    CounterStyle style;
    if (!resolve_counter_style(name, counter_styles_, style)) continue;
    for (const CounterSymbol& sym : style.symbols) {
      if (sym.is_image()) add_url(sym.value);
    }
  }
  return out;
}

std::vector<std::string> StyleSheet::used_content_urls(const Document& doc) const {
  std::vector<std::string> out;
  if (doc.root == nullptr) return out;
  auto scan_value = [&](std::string_view value) {
    std::vector<ContentItem> items;
    std::string main_out, alt;
    bool has_alt = false;
    if (!parse_content_value(value, items, main_out, alt, has_alt)) return;
    for (const ContentItem& t : items) {
      if (t.kind != ContentItemKind::Url) continue;
      if (t.value.rfind("http://", 0) != 0 && t.value.rfind("https://", 0) != 0) continue;
      if (std::find(out.begin(), out.end(), t.value) == out.end()) out.push_back(t.value);
    }
    if (value.find("symbols(") != std::string_view::npos) {
      size_t p = 0;
      while (p < value.size()) {
        const size_t u = value.find("url(", p);
        if (u == std::string_view::npos) break;
        if (u > 0 && (is_ident_char(value[u - 1]) || value[u - 1] == '-')) { p = u + 4; continue; }
        size_t a = u + 4;
        while (a < value.size() && is_ws(value[a])) ++a;
        size_t b = a;
        if (b < value.size() && (value[b] == '"' || value[b] == '\'')) {
          const char q = value[b++];
          a = b;
          while (b < value.size() && value[b] != q) ++b;
        } else {
          while (b < value.size() && value[b] != ')') ++b;
        }
        const std::string_view raw = trim_sv(value.substr(a, b - a));
        if (!raw.empty() && (raw.rfind("http://", 0) == 0 || raw.rfind("https://", 0) == 0)) {
          if (std::find(out.begin(), out.end(), raw) == out.end()) out.push_back(std::string(raw));
        }
        p = b < value.size() ? b + 1 : value.size();
      }
    }
  };
  const MatchState state;
  std::vector<std::pair<uint32_t, uint32_t>> matched;
  const PseudoElement pseudos[] = {PseudoElement::None, PseudoElement::Before, PseudoElement::After,
                                   PseudoElement::Marker};
  walk_elements(doc.root.get(), [&](const Node& el) {
    for (PseudoElement pe : pseudos) {
      matched.clear();
      matching_rules(el, state, pe, matched);
      for (const auto& m : matched) {
        if (m.first >= rules_.size()) continue;
        for (const Declaration& d : rules_[m.first].declarations) {
          if (!ieq(trim_sv(d.name), "content")) continue;
          scan_value(d.value);
        }
      }
    }
  });
  return out;
}

// --------------------------------------------------------------- collection

std::string document_base_url(const Document& doc, std::string_view document_url) {
  std::string base(document_url);
  bool found = false;
  walk_elements(doc.root.get(), [&](const Node& el) {
    if (found) return;
    if (ieq(el.name, "base") && el.ns == Namespace::Html) {
      const std::string* href = el.attr("href");
      if (href != nullptr && !href->empty()) {
        base = resolve_ref(document_url, *href);
        found = true;
      }
    }
  });
  return base;
}

void collect_style_sheets(const Document& doc, StyleSheet& sheet) {
  const MediaContext media;
  collect_style_sheets(doc, sheet, media, std::string(), nullptr);
}

namespace {

struct SheetCacheKey {
  uint64_t a = 0;
  uint64_t b = 0;
  size_t bytes = 0;
  bool operator==(const SheetCacheKey&) const = default;
};

struct CachedSheet {
  SheetCacheKey key;
  std::shared_ptr<const StyleSheet> sheet;
};

void hash_word(uint64_t& a, uint64_t& b, uint64_t v) {
  a ^= v + 0x9e3779b97f4a7c15ULL + (a << 6) + (a >> 2);
  a *= 0x100000001b3ULL;
  b ^= v + 0x517cc1b727220a95ULL + (b << 5) + (b >> 3);
  b *= 0x9e3779b185ebca87ULL;
}

void hash_text(uint64_t& a, uint64_t& b, std::string_view text) {
  hash_word(a, b, text.size());
  for (const char c : text) {
    const uint64_t u = static_cast<unsigned char>(c);
    a = (a ^ u) * 1099511628211ULL;
    b = (b + u) * 0x9e3779b185ebca87ULL;
    b ^= b >> 29;
  }
}

void hash_media(uint64_t& a, uint64_t& b, const MediaContext& m) {
  hash_word(a, b, static_cast<uint64_t>(static_cast<uint32_t>(m.viewport_w_px)));
  hash_word(a, b, static_cast<uint64_t>(static_cast<uint32_t>(m.viewport_h_px)));
  const bool flags[] = {m.prefers_dark, m.prefers_reduced_motion, m.prefers_contrast_more,
                        m.prefers_reduced_transparency, m.prefers_reduced_data, m.forced_colors,
                        m.inverted_colors, m.monochrome, m.grid, m.scripting_enabled,
                        m.pointer_fine, m.pointer_coarse, m.pointer_none, m.any_pointer_fine,
                        m.any_pointer_coarse, m.any_pointer_none, m.hover_hover, m.hover_none,
                        m.any_hover_hover, m.any_hover_none};
  uint64_t bits = 0;
  for (size_t i = 0; i < sizeof(flags) / sizeof(flags[0]); ++i) {
    if (flags[i]) bits |= 1ULL << i;
  }
  hash_word(a, b, bits);
  hash_word(a, b, static_cast<uint64_t>(static_cast<uint32_t>(m.color_bits)));
  hash_text(a, b, m.color_gamut);
  hash_text(a, b, m.video_color_gamut);
  hash_text(a, b, m.dynamic_range);
  hash_text(a, b, m.video_dynamic_range);
  hash_text(a, b, m.scan);
  hash_text(a, b, m.light_level);
  hash_text(a, b, m.update);
  hash_text(a, b, m.display_mode);
  hash_text(a, b, m.overflow_block);
  hash_text(a, b, m.overflow_inline);
  hash_text(a, b, m.environment_blending);
  hash_text(a, b, m.nav_controls);
  hash_text(a, b, m.device_posture);
  hash_text(a, b, m.document_url);
}

}  // namespace

void collect_style_sheets(const Document& doc, StyleSheet& sheet, const MediaContext& media,
                          const std::string& base_url, const std::map<std::string, std::string>* external,
                          const std::map<const Node*, std::string>* node_external) {
  const std::string base = document_base_url(doc, base_url);
  MediaContext effective = media;
  if (effective.document_url.empty()) effective.document_url = base_url;

  auto visit_sheets = [&](auto&& fn) {
    walk_elements(doc.root.get(), [&](const Node& el) {
      if (el.ns != Namespace::Html) return;
      if (ieq(el.name, "link") && rel_has_stylesheet(el) && !el.has_attr("disabled")) {
        const std::string* href = el.attr("href");
        if (href == nullptr || trim_sv(*href).empty()) return;
        const std::string* m = el.attr("media");
        if (m != nullptr && !trim_sv(*m).empty() && !media_query_matches(*m, effective)) return;
        if (external == nullptr) return;
        const std::string url = resolve_ref(base, *href);
        // Apply every matching <link> in document order, even when two links
        // share an href, so later rules win the cascade as in a browser.
        if (node_external != nullptr) {
          const auto nit = node_external->find(&el);
          if (nit != node_external->end()) {
            fn(std::string_view(nit->second), url);
            return;
          }
        }
        const auto it = external->find(url);
        if (it == external->end()) return;
        fn(std::string_view(it->second), url);
        return;
      }
      if (ieq(el.name, "style") && !el.has_attr("disabled")) {
        const std::string* m = el.attr("media");
        if (m != nullptr && !trim_sv(*m).empty() && !media_query_matches(*m, effective)) return;
        const std::string css = css_text_of(&el);
        if (trim_sv(css).empty()) return;
        fn(std::string_view(css), base);
      }
    });
  };

  constexpr size_t kMaxCachedSheets = 3;
  constexpr size_t kMinCachedCssBytes = 4096;
  thread_local std::vector<CachedSheet> cache;
  const bool cacheable = sheet.empty();
  SheetCacheKey key;
  if (cacheable) {
    hash_word(key.a, key.b, 0x4254554943535331ULL);
    hash_text(key.a, key.b, base);
    hash_media(key.a, key.b, effective);
    if (external != nullptr) {
      hash_word(key.a, key.b, external->size());
      for (const auto& kv : *external) {
        hash_text(key.a, key.b, kv.first);
        hash_text(key.a, key.b, kv.second);
      }
    } else {
      hash_word(key.a, key.b, 0);
    }
    visit_sheets([&](std::string_view css, const std::string& url) {
      hash_word(key.a, key.b, 1);
      hash_text(key.a, key.b, url);
      hash_text(key.a, key.b, css);
      key.bytes += css.size();
    });
    for (size_t i = 0; i < cache.size(); ++i) {
      if (cache[i].key == key) {
        sheet = *cache[i].sheet;
        if (i + 1 < cache.size()) {
          CachedSheet hit = std::move(cache[i]);
          cache.erase(cache.begin() + static_cast<std::ptrdiff_t>(i));
          cache.push_back(std::move(hit));
        }
        return;
      }
    }
  }

  visit_sheets([&](std::string_view css, const std::string& url) {
    CssParser parser(sheet, effective, url, external, 0, nullptr);
    parser.parse_stylesheet(css);
  });

  if (cacheable && key.bytes >= kMinCachedCssBytes && !sheet.empty()) {
    CachedSheet entry;
    entry.key = key;
    entry.sheet = std::make_shared<const StyleSheet>(sheet);
    if (cache.size() >= kMaxCachedSheets) cache.erase(cache.begin());
    cache.push_back(std::move(entry));
  }
}

std::vector<std::string> collect_stylesheet_links(const Document& doc, std::string_view document_url) {
  std::vector<std::string> out;
  const std::string base = document_base_url(doc, document_url);
  walk_elements(doc.root.get(), [&](const Node& el) {
    if (el.ns != Namespace::Html || !ieq(el.name, "link") || !rel_has_stylesheet(el) || el.has_attr("disabled"))
      return;
    const std::string* href = el.attr("href");
    if (href == nullptr || trim_sv(*href).empty()) return;
    // Fetch media-qualified stylesheets too; the layout engine evaluates each
    // link's media query against the current viewport on every layout pass.
    const std::string url = resolve_ref(base, *href);
    auto parsed = btui::net::parse_url(url);
    if (!parsed || !parsed->is_http()) return;
    if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
  });
  return out;
}

std::vector<std::string> collect_inline_css_texts(const Document& doc) {
  std::vector<std::string> out;
  walk_elements(doc.root.get(), [&](const Node& el) {
    if (el.ns == Namespace::Html && ieq(el.name, "style")) out.push_back(css_text_of(&el));
  });
  return out;
}

std::vector<std::string> collect_import_urls(std::string_view css, std::string_view base_url) {
  std::vector<std::string> out;
  const std::string clean = strip_css_comments(css);
  int depth = 0;
  char quote = 0;
  for (size_t i = 0; i < clean.size(); ++i) {
    const char c = clean[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '\\') { ++i; continue; }
    if (c == '"' || c == '\'') {
      quote = c;
      continue;
    }
    if (c == '{') {
      ++depth;
      continue;
    }
    if (c == '}') {
      if (depth > 0) --depth;
      continue;
    }
    if (depth == 0 && c == '@' && i + 7 <= clean.size() && ieq(std::string_view(clean).substr(i + 1, 6), "import") &&
        (i + 7 == clean.size() || !is_ident_char(clean[i + 7]))) {
      size_t consumed = 0;
      const std::string raw = extract_import_url(std::string_view(clean).substr(i + 7), consumed);
      if (!raw.empty()) {
        const std::string url = resolve_ref(base_url, raw);
        if (std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
      }
      i += 7;
    }
  }
  return out;
}

enum class UrlDeclKind { Mask, Background, ListImage, Content };

static std::vector<std::string> collect_decl_urls(std::string_view css, std::string_view base_url, UrlDeclKind kind) {
  std::vector<std::string> out;
  const std::string clean = strip_css_comments(css);
  struct Entry {
    std::string_view name;
    std::string_view value;
  };
  std::vector<Entry> entries;
  int depth = 0;
  for (size_t i = 0; i < clean.size(); ++i) {
    const char c = clean[i];
    if (c == '\\') { ++i; continue; }
    if (c == '{') { ++depth; continue; }
    if (c == '}') { if (depth > 0) --depth; continue; }
    if (depth <= 0) continue;
    const bool boundary = i == 0 || clean[i - 1] == '{' || clean[i - 1] == ';' || is_ws(clean[i - 1]);
    if (!boundary) continue;
    size_t j = i;
    while (j < clean.size() && (is_ident_char(clean[j]) || clean[j] == '-')) ++j;
    if (j == i) continue;
    const std::string_view name(clean.data() + i, j - i);
    const bool is_mask_prop = ieq(name, "mask") || ieq(name, "mask-image") ||
                              ieq(name, "-webkit-mask") || ieq(name, "-webkit-mask-image");
    const bool is_bg_prop = ieq(name, "background") || ieq(name, "background-image") ||
                            ieq(name, "-webkit-background-image");
    const bool is_list_prop = ieq(name, "list-style-image") || ieq(name, "list-style") ||
                              ieq(name, "list-style-type");
    const bool is_content_prop = ieq(name, "content");
    const bool is_custom = name.size() > 2 && name[0] == '-' && name[1] == '-';
    const bool matched_prop = is_custom || (kind == UrlDeclKind::Mask       ? is_mask_prop
                                            : kind == UrlDeclKind::Background ? is_bg_prop
                                            : kind == UrlDeclKind::ListImage  ? is_list_prop
                                                                              : is_content_prop);
    if (!matched_prop) { i = j - 1; continue; }
    size_t k = j;
    while (k < clean.size() && is_ws(clean[k])) ++k;
    if (k >= clean.size() || clean[k] != ':') { i = j - 1; continue; }
    ++k;
    size_t end = k;
    char q2 = 0;
    int par = 0;
    while (end < clean.size()) {
      const char d = clean[end];
      if (q2 != 0) {
        if (d == '\\') ++end;
        else if (d == q2) q2 = 0;
      } else if (d == '"' || d == '\'') {
        q2 = d;
      } else if (d == '(') {
        ++par;
      } else if (d == ')') {
        if (par > 0) --par;
      } else if (par == 0 && (d == ';' || d == '}')) {
        break;
      }
      ++end;
    }
    entries.push_back(Entry{name, std::string_view(clean.data() + k, end - k)});
    i = end > i ? end - 1 : i;
  }

  std::map<std::string, std::vector<std::string_view>> custom_props;
  for (const Entry& e : entries) {
    if (e.name.size() > 2 && e.name[0] == '-' && e.name[1] == '-') {
      custom_props[std::string(e.name)].push_back(e.value);
    }
  }
  auto add_url = [&](std::string_view raw) {
    const std::string_view t = trim_sv(raw);
    if (t.empty()) return;
    const std::string url = resolve_ref(base_url, t);
    if (!url.empty() && std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
  };
  auto scan_urls = [&](std::string_view text) {
    size_t p = 0;
    while (p < text.size()) {
      const size_t u = text.find("url(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(text[u - 1]) || text[u - 1] == '-')) { p = u + 4; continue; }
      if (!ieq(text.substr(u, 4), "url(")) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < text.size() && is_ws(text[a])) ++a;
      size_t b = a;
      if (b < text.size() && (text[b] == '"' || text[b] == '\'')) {
        const char q3 = text[b++];
        a = b;
        while (b < text.size() && text[b] != q3) ++b;
        add_url(text.substr(a, b - a));
        p = b < text.size() ? b + 1 : text.size();
      } else {
        while (b < text.size() && text[b] != ')') ++b;
        add_url(text.substr(a, b - a));
        p = b < text.size() ? b + 1 : text.size();
      }
    }
  };
  auto scan_with_vars = [&](auto&& self, std::string_view text, int var_depth,
                            std::vector<std::string>& active) -> void {
    scan_urls(text);
    if (var_depth >= 8) return;
    size_t p = 0;
    while (p < text.size()) {
      const size_t u = text.find("var(", p);
      if (u == std::string_view::npos) break;
      if (u > 0 && (is_ident_char(text[u - 1]) || text[u - 1] == '-')) { p = u + 4; continue; }
      size_t a = u + 4;
      while (a < text.size() && is_ws(text[a])) ++a;
      size_t b = a;
      while (b < text.size() && (is_ident_char(text[b]) || text[b] == '-')) ++b;
      const std::string_view name = text.substr(a, b - a);
      if (name.size() > 2 && name[0] == '-' && name[1] == '-') {
        const std::string key(name);
        if (std::find(active.begin(), active.end(), key) == active.end()) {
          active.push_back(key);
          const auto it = custom_props.find(key);
          if (it != custom_props.end()) {
            for (const std::string_view cv : it->second) self(self, cv, var_depth + 1, active);
          }
          active.pop_back();
        }
      }
      p = b > u ? b : u + 4;
    }
  };

  for (const Entry& e : entries) {
    if (e.name.size() > 2 && e.name[0] == '-' && e.name[1] == '-') continue;
    const bool is_mask_prop = ieq(e.name, "mask") || ieq(e.name, "mask-image") ||
                              ieq(e.name, "-webkit-mask") || ieq(e.name, "-webkit-mask-image");
    const bool is_bg_prop = ieq(e.name, "background") || ieq(e.name, "background-image") ||
                            ieq(e.name, "-webkit-background-image");
    const bool is_list_prop = ieq(e.name, "list-style-image") || ieq(e.name, "list-style") ||
                              ieq(e.name, "list-style-type");
    const bool is_content_prop = ieq(e.name, "content");
    const bool matched_prop = kind == UrlDeclKind::Mask       ? is_mask_prop
                              : kind == UrlDeclKind::Background ? is_bg_prop
                              : kind == UrlDeclKind::ListImage  ? is_list_prop
                                                                : is_content_prop;
    if (!matched_prop) continue;
    if (kind == UrlDeclKind::Content) {
      bool important = false;
      const std::string_view val = strip_important(e.value, important);
      std::vector<ContentItem> items;
      std::string main_out, alt;
      bool has_alt = false;
      if (parse_content_value(val, items, main_out, alt, has_alt)) {
        for (const ContentItem& t : items) {
          if (t.kind != ContentItemKind::Url) continue;
          add_url(t.value);
        }
      }
      if (val.find("symbols(") != std::string_view::npos) scan_urls(val);
      continue;
    }
    std::vector<std::string> active;
    scan_with_vars(scan_with_vars, e.value, 0, active);
  }
  return out;
}

std::vector<std::string> collect_mask_urls(std::string_view css, std::string_view base_url) {
  return collect_decl_urls(css, base_url, UrlDeclKind::Mask);
}

std::vector<std::string> collect_background_urls(std::string_view css, std::string_view base_url) {
  return collect_decl_urls(css, base_url, UrlDeclKind::Background);
}

std::vector<std::string> collect_list_image_urls(std::string_view css, std::string_view base_url) {
  return collect_decl_urls(css, base_url, UrlDeclKind::ListImage);
}

std::vector<std::string> collect_content_urls(std::string_view css, std::string_view base_url) {
  return collect_decl_urls(css, base_url, UrlDeclKind::Content);
}

std::vector<std::string> collect_counter_style_urls(std::string_view css, std::string_view base_url) {
  std::vector<std::string> out;
  const std::string clean = strip_css_comments(css);
  size_t pos = 0;
  while (pos < clean.size()) {
    const size_t at = clean.find("@counter-style", pos);
    if (at == std::string::npos) break;
    const char before = at > 0 ? clean[at - 1] : ';';
    if (at > 0 && (is_ident_char(before) || before == '-')) { pos = at + 1; continue; }
    size_t brace = at;
    char q = 0;
    while (brace < clean.size()) {
      const char c = clean[brace];
      if (q != 0) {
        if (c == '\\') { ++brace; }
        else if (c == q) q = 0;
      } else if (c == '"' || c == '\'') {
        q = c;
      } else if (c == '{') {
        break;
      }
      ++brace;
    }
    if (brace >= clean.size()) break;
    const size_t close = find_block_end(clean, brace);
    const std::string_view block(clean.data() + brace + 1,
                                 close > brace + 1 ? close - brace - 1 : 0);
    const size_t symbols_pos = block.find("symbols");
    if (symbols_pos != std::string_view::npos) {
      size_t p = symbols_pos;
      while (p < block.size()) {
        const size_t u = block.find("url(", p);
        if (u == std::string_view::npos) break;
        if (u > 0 && (is_ident_char(block[u - 1]) || block[u - 1] == '-')) { p = u + 4; continue; }
        size_t a = u + 4;
        while (a < block.size() && is_ws(block[a])) ++a;
        size_t b = a;
        if (b < block.size() && (block[b] == '"' || block[b] == '\'')) {
          const char qq = block[b++];
          a = b;
          while (b < block.size() && block[b] != qq) ++b;
        } else {
          while (b < block.size() && block[b] != ')') ++b;
        }
        const std::string_view raw = trim_sv(block.substr(a, b - a));
        if (!raw.empty()) {
          const std::string url = resolve_ref(base_url, raw);
          if (!url.empty() && std::find(out.begin(), out.end(), url) == out.end()) out.push_back(url);
        }
        p = b < block.size() ? b + 1 : block.size();
      }
    }
    pos = close < clean.size() ? close + 1 : clean.size();
  }
  return out;
}

}  // namespace btui::html
