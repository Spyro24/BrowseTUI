#include "html/style.hpp"

#include <algorithm>
#include <array>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <initializer_list>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/style_internal.hpp"

#include "html/font_metrics.hpp"
#include "html/font_face.hpp"

namespace btui::html {

using namespace detail;

// ------------------------------------------------------------------- colours

const std::array<XtermRgb, 256>& xterm_palette() {
  static const std::array<XtermRgb, 256> table = [] {
    std::array<XtermRgb, 256> t{};
    const int base[16][3] = {
        {0, 0, 0},       {128, 0, 0},     {0, 128, 0},     {128, 128, 0},   {0, 0, 128},     {128, 0, 128},
        {0, 128, 128},   {192, 192, 192}, {128, 128, 128}, {255, 0, 0},     {0, 255, 0},     {255, 255, 0},
        {0, 0, 255},     {255, 0, 255},   {0, 255, 255},   {255, 255, 255},
    };
    for (int i = 0; i < 16; ++i) t[static_cast<size_t>(i)] = {base[i][0], base[i][1], base[i][2]};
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
  return table;
}

int rgb_to_xterm(int r, int g, int b) {
  const auto& table = xterm_palette();
  int best = 0;
  long long best_d = LLONG_MAX;
  for (int i = 0; i < 256; ++i) {
    const long long d = xterm_color_error(r, g, b, table[static_cast<size_t>(i)]);
    if (d < best_d) {
      best_d = d;
      best = i;
    }
  }
  return best;
}

const std::string* ComputedStyle::CustomProps::get(std::string_view name) const {
  for (const CustomProps* cur = this; cur != nullptr; cur = cur->parent.get()) {
    const auto it = cur->changes.find(name);
    if (it != cur->changes.end()) {
      return it->second ? &*it->second : nullptr;
    }
  }
  return nullptr;
}

std::map<std::string, std::string, std::less<>> ComputedStyle::CustomProps::flatten() const {
  std::vector<const CustomProps*> chain;
  for (const CustomProps* cur = this; cur != nullptr; cur = cur->parent.get()) chain.push_back(cur);
  std::map<std::string, std::string, std::less<>> out;
  for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
    for (const auto& kv : (*it)->changes) {
      if (kv.second) out[kv.first] = *kv.second;
      else out.erase(kv.first);
    }
  }
  return out;
}

namespace {

struct FilterRgba {
  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
  double a = 1.0;
};

FilterRgba filter_rgba(term::Color c) {
  if (c.v < 0 || c.v >= 256) return FilterRgba{};
  const XtermRgb rgb = xterm_palette()[static_cast<size_t>(c.v)];
  return FilterRgba{static_cast<double>(rgb.r), static_cast<double>(rgb.g), static_cast<double>(rgb.b), 1.0};
}

double clamp_unit(double v) { return v < 0.0 ? 0.0 : (v > 1.0 ? 1.0 : v); }
double clamp_channel(double v) { return v < 0.0 ? 0.0 : (v > 255.0 ? 255.0 : v); }

void apply_filter_matrix(FilterRgba& c, double m[3][3]) {
  const double r = c.r, g = c.g, b = c.b;
  c.r = clamp_channel(m[0][0] * r + m[0][1] * g + m[0][2] * b);
  c.g = clamp_channel(m[1][0] * r + m[1][1] * g + m[1][2] * b);
  c.b = clamp_channel(m[2][0] * r + m[2][1] * g + m[2][2] * b);
}

}  // namespace

term::Color apply_color_filters(term::Color color, const std::vector<FilterFunction>& filters,
                                term::Color backdrop, double opacity) {
  if (color.v < 0) return color;
  if (filters.empty() && opacity >= 1.0) return color;
  FilterRgba c = filter_rgba(color);
  for (const FilterFunction& f : filters) {
    switch (f.kind) {
      case FilterKind::Grayscale: {
        const double a = clamp_unit(f.value);
        const double l = 0.2126 * c.r + 0.7152 * c.g + 0.0722 * c.b;
        c.r = c.r + (l - c.r) * a;
        c.g = c.g + (l - c.g) * a;
        c.b = c.b + (l - c.b) * a;
        break;
      }
      case FilterKind::Sepia: {
        const double a = clamp_unit(f.value);
        double m[3][3] = {{0.393 * a + (1.0 - a), 0.769 * a, 0.189 * a},
                          {0.349 * a, 0.686 * a + (1.0 - a), 0.168 * a},
                          {0.272 * a, 0.534 * a, 0.131 * a + (1.0 - a)}};
        apply_filter_matrix(c, m);
        break;
      }
      case FilterKind::Saturate: {
        const double s = std::max(0.0, f.value);
        double m[3][3] = {{0.213 + 0.787 * s, 0.715 - 0.715 * s, 0.072 - 0.072 * s},
                          {0.213 - 0.213 * s, 0.715 + 0.285 * s, 0.072 - 0.072 * s},
                          {0.213 - 0.213 * s, 0.715 - 0.715 * s, 0.072 + 0.928 * s}};
        apply_filter_matrix(c, m);
        break;
      }
      case FilterKind::HueRotate: {
        const double rad = f.value * 3.14159265358979323846 / 180.0;
        const double cs = std::cos(rad), sn = std::sin(rad);
        double m[3][3] = {{0.213 + cs * 0.787 - sn * 0.213, 0.715 - cs * 0.715 - sn * 0.715,
                           0.072 - cs * 0.072 + sn * 0.928},
                          {0.213 - cs * 0.213 + sn * 0.143, 0.715 + cs * 0.285 + sn * 0.140,
                           0.072 - cs * 0.072 - sn * 0.283},
                          {0.213 - cs * 0.213 - sn * 0.787, 0.715 - cs * 0.715 + sn * 0.715,
                           0.072 + cs * 0.928 + sn * 0.072}};
        apply_filter_matrix(c, m);
        break;
      }
      case FilterKind::Invert: {
        const double a = clamp_unit(f.value);
        c.r = c.r + (255.0 - 2.0 * c.r) * a;
        c.g = c.g + (255.0 - 2.0 * c.g) * a;
        c.b = c.b + (255.0 - 2.0 * c.b) * a;
        break;
      }
      case FilterKind::Opacity:
        c.a *= clamp_unit(f.value);
        break;
      case FilterKind::Brightness: {
        const double b = std::max(0.0, f.value);
        c.r = clamp_channel(c.r * b);
        c.g = clamp_channel(c.g * b);
        c.b = clamp_channel(c.b * b);
        break;
      }
      case FilterKind::Contrast: {
        const double k = std::max(0.0, f.value);
        c.r = clamp_channel((c.r - 127.5) * k + 127.5);
        c.g = clamp_channel((c.g - 127.5) * k + 127.5);
        c.b = clamp_channel((c.b - 127.5) * k + 127.5);
        break;
      }
      case FilterKind::Blur: {
        // Cell-grid blur: soften the colour toward the known backdrop.
        if (backdrop.v >= 0 && f.value > 0.0) {
          const double t = clamp_unit(std::max(0.0, f.value) / 32.0) * 0.5;
          const FilterRgba bg = filter_rgba(backdrop);
          c.r = c.r * (1.0 - t) + bg.r * t;
          c.g = c.g * (1.0 - t) + bg.g * t;
          c.b = c.b * (1.0 - t) + bg.b * t;
        }
        break;
      }
      case FilterKind::DropShadow:
      case FilterKind::Url:
        break;
    }
  }
  c.a *= clamp_unit(opacity);
  if (c.a <= 0.0) return term::Color{-1};
  if (c.a < 1.0 && backdrop.v >= 0) {
    const FilterRgba bg = filter_rgba(backdrop);
    c.r = c.r * c.a + bg.r * (1.0 - c.a);
    c.g = c.g * c.a + bg.g * (1.0 - c.a);
    c.b = c.b * c.a + bg.b * (1.0 - c.a);
  }
  return term::Color{rgb_to_xterm(static_cast<int>(std::lround(clamp_channel(c.r))),
                                  static_cast<int>(std::lround(clamp_channel(c.g))),
                                  static_cast<int>(std::lround(clamp_channel(c.b))))};
}

std::string filter_functions_string(const std::vector<FilterFunction>& filters) {
  if (filters.empty()) return "none";
  std::string out;
  for (const FilterFunction& f : filters) {
    if (!out.empty()) out.push_back(' ');
    const char* name = "grayscale";
    switch (f.kind) {
      case FilterKind::Grayscale: name = "grayscale"; break;
      case FilterKind::Sepia: name = "sepia"; break;
      case FilterKind::Saturate: name = "saturate"; break;
      case FilterKind::HueRotate: name = "hue-rotate"; break;
      case FilterKind::Invert: name = "invert"; break;
      case FilterKind::Opacity: name = "opacity"; break;
      case FilterKind::Brightness: name = "brightness"; break;
      case FilterKind::Contrast: name = "contrast"; break;
      case FilterKind::Blur: name = "blur"; break;
      case FilterKind::DropShadow: name = "drop-shadow"; break;
      case FilterKind::Url: name = "url"; break;
    }
    char buf[200];
    if (f.kind == FilterKind::HueRotate) {
      std::snprintf(buf, sizeof(buf), "%s(%.6gdeg)", name, f.value);
    } else if (f.kind == FilterKind::Blur) {
      std::snprintf(buf, sizeof(buf), "blur(%.6gpx)", f.value);
    } else if (f.kind == FilterKind::DropShadow) {
      std::snprintf(buf, sizeof(buf), "drop-shadow(%.6gpx %.6gpx %.6gpx)", f.dx, f.dy, f.value);
    } else if (f.kind == FilterKind::Url) {
      std::string s = "url(\"" + f.url + "\")";
      out += s;
      continue;
    } else {
      std::snprintf(buf, sizeof(buf), "%s(%.6g)", name, f.value);
    }
    out += buf;
  }
  return out;
}

term::Color apply_blend_mode(term::Color source, term::Color backdrop, BlendMode mode, double alpha) {
  if (source.v < 0) return source;
  if (backdrop.v < 0 || mode == BlendMode::Normal) {
    return apply_color_filters(source, {}, backdrop, alpha);
  }
  FilterRgba s = filter_rgba(source);
  const FilterRgba d = filter_rgba(backdrop);
  double br = d.r, bg = d.g, bb = d.b;
  auto lum = [](double r, double g, double b) { return 0.3 * r + 0.59 * g + 0.11 * b; };
  auto set_lum = [&](double& r, double& g, double& b, double L) {
    const double cur = lum(r, g, b);
    const double dl = L - cur;
    r += dl; g += dl; b += dl;
    const double mn = std::min({r, g, b});
    const double mx = std::max({r, g, b});
    if (mn < 0.0) {
      const double denom = L - mn;
      if (denom > 1e-12) { r = L + (r - L) * L / denom; g = L + (g - L) * L / denom; b = L + (b - L) * L / denom; }
    }
    if (mx > 1.0) {
      const double denom = mx - L;
      if (denom > 1e-12) { r = L + (r - L) * (1.0 - L) / denom; g = L + (g - L) * (1.0 - L) / denom; b = L + (b - L) * (1.0 - L) / denom; }
    }
  };
  auto sat = [](double r, double g, double b) { return std::max({r, g, b}) - std::min({r, g, b}); };
  auto set_sat = [&](double& r, double& g, double& b, double S) {
    double* c[3] = {&r, &g, &b};
    if (c[0][0] > c[1][0]) std::swap(c[0], c[1]);
    if (c[1][0] > c[2][0]) std::swap(c[1], c[2]);
    if (c[0][0] > c[1][0]) std::swap(c[0], c[1]);
    if (c[2][0] - c[0][0] <= 1e-12) { *c[0] = *c[1] = *c[2] = 0.0; return; }
    *c[1] = (*c[1] - *c[0]) * S / (*c[2] - *c[0]);
    *c[2] = S;
    *c[0] = 0.0;
  };
  const bool nonsep = mode == BlendMode::Hue || mode == BlendMode::Saturation ||
                      mode == BlendMode::Color || mode == BlendMode::Luminosity;
  if (nonsep) {
    double sr = s.r / 255.0, sg = s.g / 255.0, sb = s.b / 255.0;
    double dr = d.r / 255.0, dg = d.g / 255.0, db = d.b / 255.0;
    if (mode == BlendMode::Hue) {
      const double S = sat(sr, sg, sb), L = lum(dr, dg, db);
      set_sat(sr, sg, sb, S); set_lum(sr, sg, sb, L);
      br = sr * 255.0; bg = sg * 255.0; bb = sb * 255.0;
    } else if (mode == BlendMode::Saturation) {
      const double S = sat(sr, sg, sb), L = lum(dr, dg, db);
      set_sat(dr, dg, db, S); set_lum(dr, dg, db, L);
      br = dr * 255.0; bg = dg * 255.0; bb = db * 255.0;
    } else if (mode == BlendMode::Color) {
      set_lum(sr, sg, sb, lum(dr, dg, db));
      br = sr * 255.0; bg = sg * 255.0; bb = sb * 255.0;
    } else {
      set_lum(dr, dg, db, lum(sr, sg, sb));
      br = dr * 255.0; bg = dg * 255.0; bb = db * 255.0;
    }
  } else {
    auto per = [](double sc, double dc, double& out, BlendMode m) {
      sc /= 255.0;
      dc /= 255.0;
      double r = sc;
      switch (m) {
        case BlendMode::Multiply: r = sc * dc; break;
        case BlendMode::Screen: r = sc + dc - sc * dc; break;
        case BlendMode::Overlay: r = dc <= 0.5 ? 2 * sc * dc : 1 - 2 * (1 - sc) * (1 - dc); break;
        case BlendMode::Darken: r = std::min(sc, dc); break;
        case BlendMode::Lighten: r = std::max(sc, dc); break;
        case BlendMode::ColorDodge: r = dc >= 1.0 ? 1.0 : std::min(1.0, sc / (1.0 - dc)); break;
        case BlendMode::ColorBurn: r = dc <= 0.0 ? 0.0 : 1.0 - std::min(1.0, (1.0 - sc) / dc); break;
        case BlendMode::HardLight: r = sc <= 0.5 ? 2 * sc * dc : 1 - 2 * (1 - sc) * (1 - dc); break;
        case BlendMode::SoftLight: {
          if (sc <= 0.5) {
            r = dc - (1.0 - 2.0 * sc) * dc * (1.0 - dc);
          } else {
            const double D = dc <= 0.25 ? ((16.0 * dc - 12.0) * dc + 4.0) * dc : std::sqrt(std::max(0.0, dc));
            r = dc + (2.0 * sc - 1.0) * (D - dc);
          }
          break;
        }
        case BlendMode::Difference: r = std::fabs(sc - dc); break;
        case BlendMode::Exclusion: r = sc + dc - 2 * sc * dc; break;
        default: r = sc; break;
      }
      out = std::clamp(r, 0.0, 1.0) * 255.0;
    };
    per(s.r, d.r, br, mode);
    per(s.g, d.g, bg, mode);
    per(s.b, d.b, bb, mode);
  }
  const double a = clamp_unit(alpha);
  if (a < 1.0) {
    br = br * a + d.r * (1.0 - a);
    bg = bg * a + d.g * (1.0 - a);
    bb = bb * a + d.b * (1.0 - a);
  }
  return term::Color{rgb_to_xterm(static_cast<int>(std::lround(std::clamp(br, 0.0, 255.0))),
                                  static_cast<int>(std::lround(std::clamp(bg, 0.0, 255.0))),
                                  static_cast<int>(std::lround(std::clamp(bb, 0.0, 255.0))))};
}

std::string shadow_list_string(const std::vector<Shadow>& shadows, bool text_shadow,
                               term::Color current_color) {
  if (shadows.empty()) return "none";
  const auto& pal = xterm_palette();
  std::string out;
  for (const Shadow& s : shadows) {
    if (!out.empty()) out += ", ";
    if (!text_shadow && s.inset) out += "inset ";
    char buf[160];
    if (s.blur > 0.0 || (!text_shadow && s.spread != 0.0)) {
      if (!text_shadow && s.spread != 0.0) {
        std::snprintf(buf, sizeof(buf), "%gpx %gpx %gpx %gpx", s.x, s.y, s.blur, s.spread);
      } else {
        std::snprintf(buf, sizeof(buf), "%gpx %gpx %gpx", s.x, s.y, s.blur);
      }
    } else {
      std::snprintf(buf, sizeof(buf), "%gpx %gpx", s.x, s.y);
    }
    out += buf;
    term::Color c = s.color;
    if (s.current_color && current_color.v >= 0) c = current_color;
    if (s.transparent) {
      out += " transparent";
    } else if (c.v >= 0 && c.v < 256) {
      const XtermRgb rgb = pal[static_cast<size_t>(c.v)];
      if (s.alpha < 1.0) {
        std::snprintf(buf, sizeof(buf), " rgba(%d,%d,%d,%g)", rgb.r, rgb.g, rgb.b, s.alpha);
      } else {
        std::snprintf(buf, sizeof(buf), " rgb(%d,%d,%d)", rgb.r, rgb.g, rgb.b);
      }
      out += buf;
    } else if (s.current_color) {
      out += " currentcolor";
    }
  }
  return out;
}


namespace {

int grapheme_count(std::string_view s) {
  size_t i = 0;
  int count = 0;
  while (i < s.size()) {
    term::next_cp(s, i);
    ++count;
  }
  return count;
}

std::string u8cp(std::initializer_list<char32_t> cps) {
  std::string out;
  for (char32_t cp : cps) append_utf8_cp(out, cp);
  return out;
}

bool style_uses_negative_sign(const CounterStyle& style) {
  switch (style.system) {
    case CounterSystem::Symbolic:
    case CounterSystem::Alphabetic:
    case CounterSystem::Numeric:
    case CounterSystem::Additive:
    case CounterSystem::Complex:
      return true;
    default:
      return false;
  }
}

bool range_contains(const CounterStyle& style, int value) {
  if (style.range_set && !style.range_auto) {
    for (const auto& r : style.ranges) {
      if (value >= r.first && value <= r.second) return true;
    }
    return false;
  }
  switch (style.system) {
    case CounterSystem::Alphabetic:
    case CounterSystem::Symbolic:
      return value >= 1;
    case CounterSystem::Additive:
      return value >= 0;
    default:
      return true;
  }
}

bool all_string_symbols(const CounterStyle& style) {
  for (const CounterSymbol& sym : style.symbols) {
    if (sym.is_image()) return false;
  }
  return true;
}

bool style_defines_representation(const CounterStyle& style) {
  switch (style.system) {
    case CounterSystem::Cyclic:
    case CounterSystem::Symbolic:
    case CounterSystem::Fixed:
      return !style.symbols.empty();
    case CounterSystem::Numeric:
    case CounterSystem::Alphabetic:
      return style.symbols.size() >= 2 && all_string_symbols(style);
    case CounterSystem::Additive:
      return !style.additive_symbols.empty() && all_string_symbols(style);
    case CounterSystem::Complex:
      return true;
    case CounterSystem::Extends:
      return false;
  }
  return false;
}

bool collect_repeated(std::string& out, const std::string& symbol, long long reps) {
  if (reps < 0 || reps > 256) return false;
  if (symbol.size() * static_cast<size_t>(reps) > 4096) return false;
  for (long long i = 0; i < reps; ++i) out += symbol;
  return true;
}

bool generate_chinese_longhand(const CounterStyle& style, long long v, std::string& out) {
  static constexpr char32_t kSimpDigits[10] = {0x96F6, 0x4E00, 0x4E8C, 0x4E09, 0x56DB,
                                               0x4E94, 0x516D, 0x4E03, 0x516B, 0x4E5D};
  static constexpr char32_t kSimpFormalDigits[10] = {0x96F6, 0x58F9, 0x8D30, 0x53C1, 0x8086,
                                                     0x4F0D, 0x9646, 0x67D2, 0x634C, 0x7396};
  static constexpr char32_t kTradFormalDigits[10] = {0x96F6, 0x58F9, 0x8CB3, 0x53C3, 0x8086,
                                                     0x4F0D, 0x9678, 0x67D2, 0x634C, 0x7396};
  const char32_t* digit_cp = nullptr;
  char32_t markers[4] = {0, 0, 0, 0};
  bool informal = false;
  switch (style.algorithm) {
    case CounterAlgorithm::ChineseSimplifiedInformal:
      digit_cp = kSimpDigits;
      markers[1] = 0x5341;
      markers[2] = 0x767E;
      markers[3] = 0x5343;
      informal = true;
      break;
    case CounterAlgorithm::ChineseSimplifiedFormal:
      digit_cp = kSimpFormalDigits;
      markers[1] = 0x62FE;
      markers[2] = 0x4F70;
      markers[3] = 0x4EDF;
      break;
    case CounterAlgorithm::ChineseTraditionalInformal:
      digit_cp = kSimpDigits;
      markers[1] = 0x5341;
      markers[2] = 0x767E;
      markers[3] = 0x5343;
      informal = true;
      break;
    case CounterAlgorithm::ChineseTraditionalFormal:
      digit_cp = kTradFormalDigits;
      markers[1] = 0x62FE;
      markers[2] = 0x4F70;
      markers[3] = 0x4EDF;
      break;
    default:
      return false;
  }
  out.clear();
  if (v == 0) {
    append_utf8_cp(out, digit_cp[0]);
    return true;
  }
  if (v < 0 || v > 9999) return false;
  const std::string dec = std::to_string(v);
  const int n = static_cast<int>(dec.size());
  struct Token {
    int digit;
    char32_t marker;
  };
  std::vector<Token> toks;
  toks.reserve(static_cast<size_t>(n));
  for (int i = 0; i < n; ++i) {
    const int d = dec[static_cast<size_t>(i)] - '0';
    const int exp = n - 1 - i;
    char32_t mk = 0;
    if (d != 0 && exp > 0) mk = markers[exp];
    toks.push_back(Token{d, mk});
  }
  if (informal && v >= 10 && v <= 19) toks[0].digit = -1;
  while (!toks.empty() && toks.back().digit == 0) toks.pop_back();
  std::vector<Token> collapsed;
  collapsed.reserve(toks.size());
  for (const Token& t : toks) {
    if (t.digit == 0 && !collapsed.empty() && collapsed.back().digit == 0) continue;
    collapsed.push_back(t);
  }
  for (const Token& t : collapsed) {
    if (t.digit > 0) append_utf8_cp(out, digit_cp[t.digit]);
    else if (t.digit == 0) append_utf8_cp(out, digit_cp[0]);
    if (t.marker != 0) append_utf8_cp(out, t.marker);
  }
  return !out.empty();
}

bool generate_ethiopic_numeric(long long v, std::string& out) {
  out.clear();
  if (v <= 0) return false;
  if (v == 1) {
    append_utf8_cp(out, 0x1369);
    return true;
  }
  std::vector<int> groups;
  long long n = v;
  while (n > 0) {
    groups.push_back(static_cast<int>(n % 100));
    n /= 100;
  }
  const int most = static_cast<int>(groups.size()) - 1;
  for (int i = most; i >= 0; --i) {
    const int g = groups[static_cast<size_t>(i)];
    const bool originally_zero = g == 0;
    const bool remove = g == 0 || (i == most && g == 1) || ((i % 2 == 1) && g == 1);
    if (!remove) {
      const int tens = g / 10;
      const int units = g % 10;
      if (tens > 0) append_utf8_cp(out, static_cast<char32_t>(0x1371 + tens));
      if (units > 0) append_utf8_cp(out, static_cast<char32_t>(0x1368 + units));
    }
    if (i % 2 == 1) {
      if (!originally_zero) append_utf8_cp(out, 0x137B);
    } else if (i != 0) {
      append_utf8_cp(out, 0x137C);
    }
  }
  return !out.empty();
}

bool generate_nko_ordinal(const CounterStyle& style, long long v, std::string& out) {
  out.clear();
  if (style.symbols.empty()) return false;
  for (const CounterSymbol& sym : style.symbols) {
    if (sym.is_image()) return false;
  }
  if (v == 0) {
    out = style.symbols[0].value;
  } else {
    const long long n = static_cast<long long>(style.symbols.size());
    long long x = v;
    while (x > 0) {
      out.insert(0, style.symbols[static_cast<size_t>(x % n)].value);
      if (grapheme_count(out) > 512) return false;
      x /= n;
    }
  }
  append_utf8_cp(out, (v % 10 == 1) ? char32_t{0x0307} : char32_t{0x0323});
  return true;
}

using ImageAvailableFn = std::function<bool(std::string_view)>;

bool counter_symbol_available(const CounterSymbol& sym, const ImageAvailableFn* avail) {
  if (!sym.is_image()) return true;
  return avail == nullptr || !*avail || (*avail)(sym.value);
}

const CounterSymbol* pick_available_symbol(const CounterStyle& style, size_t start,
                                           const ImageAvailableFn* avail) {
  const size_t n = style.symbols.size();
  if (n == 0) return nullptr;
  for (size_t k = 0; k < n; ++k) {
    const CounterSymbol& sym = style.symbols[(start + k) % n];
    if (counter_symbol_available(sym, avail)) return &sym;
  }
  return nullptr;
}

bool set_symbol_representation(const CounterSymbol& sym, long long repeat, CounterFormatResult& out) {
  if (sym.is_image()) {
    out.has_image = true;
    out.image_url = sym.value;
    out.image_repeat = repeat > 0 && repeat <= 256 ? static_cast<int>(repeat) : 1;
    return true;
  }
  return collect_repeated(out.text, sym.value, repeat);
}

bool generate_counter_representation(const CounterStyle& style, int value, CounterFormatResult& out,
                                     const ImageAvailableFn* avail) {
  out = CounterFormatResult{};
  const bool signed_system = style_uses_negative_sign(style);
  long long v = signed_system && value < 0 ? -static_cast<long long>(value) : static_cast<long long>(value);
  switch (style.system) {
    case CounterSystem::Cyclic: {
      if (style.symbols.empty()) return false;
      const long long n = static_cast<long long>(style.symbols.size());
      const long long idx = ((v - 1) % n + n) % n;
      const CounterSymbol* sym = pick_available_symbol(style, static_cast<size_t>(idx), avail);
      if (sym == nullptr) return false;
      return set_symbol_representation(*sym, 1, out);
    }
    case CounterSystem::Fixed: {
      const long long idx = v - style.fixed_first;
      if (idx < 0 || idx >= static_cast<long long>(style.symbols.size())) return false;
      const CounterSymbol* sym = pick_available_symbol(style, static_cast<size_t>(idx), avail);
      if (sym == nullptr) return false;
      return set_symbol_representation(*sym, 1, out);
    }
    case CounterSystem::Symbolic: {
      if (v <= 0 || style.symbols.empty()) return false;
      const long long n = static_cast<long long>(style.symbols.size());
      const long long idx = (v - 1) % n;
      const long long reps = (v - 1) / n + 1;
      const CounterSymbol* sym = pick_available_symbol(style, static_cast<size_t>(idx), avail);
      if (sym == nullptr) return false;
      return set_symbol_representation(*sym, reps, out);
    }
    case CounterSystem::Alphabetic: {
      if (v <= 0 || !all_string_symbols(style)) return false;
      const long long n = static_cast<long long>(style.symbols.size());
      while (v > 0) {
        --v;
        const std::string& sym = style.symbols[static_cast<size_t>(v % n)].value;
        out.text.insert(0, sym);
        if (grapheme_count(out.text) > 256) return false;
        v /= n;
      }
      return true;
    }
    case CounterSystem::Numeric: {
      if (!all_string_symbols(style) || style.symbols.empty()) return false;
      if (v == 0) {
        out.text = style.symbols[0].value;
        return true;
      }
      const long long n = static_cast<long long>(style.symbols.size());
      while (v > 0) {
        const std::string& sym = style.symbols[static_cast<size_t>(v % n)].value;
        out.text.insert(0, sym);
        if (grapheme_count(out.text) > 256) return false;
        v /= n;
      }
      return true;
    }
    case CounterSystem::Additive: {
      if (v == 0) {
        for (const auto& tuple : style.additive_symbols) {
          if (tuple.first == 0) {
            out.text = tuple.second;
            return true;
          }
        }
        return false;
      }
      long long remaining = v;
      for (const auto& tuple : style.additive_symbols) {
        const long long weight = tuple.first;
        if (weight <= 0 || weight > remaining) continue;
        const long long reps = remaining / weight;
        if (!collect_repeated(out.text, tuple.second, reps)) return false;
        remaining -= weight * reps;
        if (remaining == 0) return true;
      }
      return false;
    }
    case CounterSystem::Complex: {
      switch (style.algorithm) {
        case CounterAlgorithm::ChineseSimplifiedInformal:
        case CounterAlgorithm::ChineseSimplifiedFormal:
        case CounterAlgorithm::ChineseTraditionalInformal:
        case CounterAlgorithm::ChineseTraditionalFormal:
          return generate_chinese_longhand(style, v, out.text);
        case CounterAlgorithm::EthiopicNumeric:
          return generate_ethiopic_numeric(v, out.text);
        case CounterAlgorithm::NkoOrdinal:
          return generate_nko_ordinal(style, v, out.text);
        case CounterAlgorithm::None:
          return false;
      }
      return false;
    }
    case CounterSystem::Extends:
      return false;
  }
  return false;
}

bool lookup_raw_counter_style(std::string_view name, const std::map<std::string, CounterStyle>& custom,
                              CounterStyle& out) {
  const auto it = custom.find(std::string(name));
  if (it != custom.end()) {
    out = it->second;
    return true;
  }
  if (std::optional<CounterStyle> builtin = builtin_counter_style(name)) {
    out = std::move(*builtin);
    return true;
  }
  return false;
}

bool resolve_counter_style_depth(std::string_view name, const std::map<std::string, CounterStyle>& custom,
                                 CounterStyle& out, int depth) {
  if (depth > 16) return false;
  CounterStyle raw;
  if (!lookup_raw_counter_style(name, custom, raw)) return false;
  if (raw.system != CounterSystem::Extends) {
    if (!style_defines_representation(raw)) return false;
    out = std::move(raw);
    return true;
  }
  CounterStyle base;
  if (raw.extends_name.empty() || raw.extends_name == name) return false;
  if (!resolve_counter_style_depth(raw.extends_name, custom, base, depth + 1)) return false;
  const std::string keep_name = raw.name;
  if (raw.symbols_set) {
    base.symbols = raw.symbols;
    base.symbols_set = true;
  }
  if (raw.additive_set) {
    base.additive_symbols = raw.additive_symbols;
    base.additive_set = true;
  }
  if (raw.negative_set) {
    base.negative_prefix = raw.negative_prefix;
    base.negative_suffix = raw.negative_suffix;
    base.negative_set = true;
  }
  if (raw.prefix_set) {
    base.prefix = raw.prefix;
    base.prefix_set = true;
  }
  if (raw.suffix_set) {
    base.suffix = raw.suffix;
    base.suffix_set = true;
  }
  if (raw.pad_set) {
    base.pad_length = raw.pad_length;
    base.pad_symbol = raw.pad_symbol;
    base.pad_set = true;
  }
  if (raw.range_set) {
    base.range_auto = raw.range_auto;
    base.ranges = raw.ranges;
    base.range_set = true;
  }
  if (raw.fallback_set) {
    base.fallback = raw.fallback;
    base.fallback_set = true;
  }
  base.name = keep_name;
  if (!style_defines_representation(base)) return false;
  out = std::move(base);
  return true;
}

std::string decimal_representation(int value) {
  std::optional<CounterStyle> dec = builtin_counter_style("decimal");
  CounterFormatResult out;
  if (dec && generate_counter_representation(*dec, value, out, nullptr)) return out.text;
  return std::to_string(value);
}

CounterFormatResult text_format_result(std::string text) {
  CounterFormatResult r;
  r.text = std::move(text);
  return r;
}

CounterFormatResult format_counter_name_depth(std::string_view name,
                                              const std::map<std::string, CounterStyle>& custom, int value,
                                              int depth, std::vector<std::string>& seen,
                                              const ImageAvailableFn* avail);

CounterFormatResult format_resolved_counter_style(const CounterStyle& style, const std::string& key, int value,
                                                  const std::map<std::string, CounterStyle>& custom, int depth,
                                                  std::vector<std::string>& seen,
                                                  const ImageAvailableFn* avail) {
  if (depth > 16) return text_format_result(decimal_representation(value));
  for (const std::string& s : seen) {
    if (s == key) return text_format_result(decimal_representation(value));
  }
  auto fallback = [&]() {
    seen.push_back(key);
    const std::string fb = style.fallback.empty() ? "decimal" : style.fallback;
    return format_counter_name_depth(fb, custom, value, depth + 1, seen, avail);
  };
  if (!range_contains(style, value)) return fallback();
  CounterFormatResult repr;
  if (!generate_counter_representation(style, value, repr, avail)) return fallback();
  if (repr.has_image) {
    const bool negative = value < 0 && style_uses_negative_sign(style);
    if (negative) {
      repr.image_prefix = style.negative_prefix + repr.image_prefix;
      if (!style.negative_suffix.empty()) repr.image_suffix += style.negative_suffix;
    }
    return repr;
  }
  std::string initial = repr.text;
  const bool negative = value < 0 && style_uses_negative_sign(style);
  if (style.pad_set && style.pad_length > 0) {
    int difference = style.pad_length - grapheme_count(initial);
    if (negative) difference -= grapheme_count(style.negative_prefix) + grapheme_count(style.negative_suffix);
    if (difference > 0) {
      std::string padded;
      if (!collect_repeated(padded, style.pad_symbol, difference))
        return text_format_result(decimal_representation(value));
      initial = padded + initial;
    }
  }
  if (negative) {
    if (style.negative_suffix.empty()) {
      initial = style.negative_prefix + initial;
    } else {
      initial = style.negative_prefix + initial + style.negative_suffix;
    }
  }
  return text_format_result(std::move(initial));
}

CounterFormatResult format_counter_name_depth(std::string_view name,
                                              const std::map<std::string, CounterStyle>& custom, int value,
                                              int depth, std::vector<std::string>& seen,
                                              const ImageAvailableFn* avail) {
  if (depth > 16) return text_format_result(decimal_representation(value));
  CounterStyle style;
  if (!resolve_counter_style_depth(name, custom, style, 0))
    return text_format_result(decimal_representation(value));
  return format_resolved_counter_style(style, std::string(name), value, custom, depth, seen, avail);
}

std::string format_result_string(const CounterFormatResult& r) {
  if (!r.has_image) return r.text;
  return r.image_prefix + r.image_url + r.image_suffix;
}

}  // namespace

std::optional<CounterStyle> builtin_counter_style(std::string_view name) {
  const std::string lo = lower_str(trim_sv(name));
  CounterStyle s;
  s.name = lo;
  auto digits = [](const char* first) {
    std::vector<CounterSymbol> out;
    for (int i = 0; i < 10; ++i) {
      std::string sym;
      sym.push_back(static_cast<char>(first[0] + i));
      out.push_back(std::move(sym));
    }
    return out;
  };
  auto letters = [](char first, bool upper) {
    std::vector<CounterSymbol> out;
    for (int i = 0; i < 26; ++i) {
      char c = static_cast<char>(first + i);
      if (upper) c = static_cast<char>(c - 'a' + 'A');
      out.emplace_back(std::string(1, c));
    }
    return out;
  };
  if (lo == "disc") {
    s.system = CounterSystem::Cyclic;
    s.symbols = {"\xE2\x80\xA2"};
    s.suffix = " ";
    return s;
  }
  if (lo == "circle") {
    s.system = CounterSystem::Cyclic;
    s.symbols = {"\xE2\x97\xA6"};
    s.suffix = " ";
    return s;
  }
  if (lo == "square") {
    s.system = CounterSystem::Cyclic;
    s.symbols = {"\xE2\x96\xAA"};
    s.suffix = " ";
    return s;
  }
  if (lo == "decimal") {
    s.system = CounterSystem::Numeric;
    s.symbols = digits("0");
    return s;
  }
  if (lo == "decimal-leading-zero") {
    s.system = CounterSystem::Numeric;
    s.symbols = digits("0");
    s.pad_length = 2;
    s.pad_symbol = "0";
    s.pad_set = true;
    return s;
  }
  if (lo == "lower-alpha" || lo == "lower-latin") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = letters('a', false);
    return s;
  }
  if (lo == "upper-alpha" || lo == "upper-latin") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = letters('a', true);
    return s;
  }
  if (lo == "lower-roman" || lo == "upper-roman") {
    const bool upper = lo == "upper-roman";
    auto sym = [&](const char* t) { return std::string(t); };
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{1000, sym(upper ? "M" : "m")}, {900, sym(upper ? "CM" : "cm")},
                          {500, sym(upper ? "D" : "d")},  {400, sym(upper ? "CD" : "cd")},
                          {100, sym(upper ? "C" : "c")},  {90, sym(upper ? "XC" : "xc")},
                          {50, sym(upper ? "L" : "l")},   {40, sym(upper ? "XL" : "xl")},
                          {10, sym(upper ? "X" : "x")},   {9, sym(upper ? "IX" : "ix")},
                          {5, sym(upper ? "V" : "v")},    {4, sym(upper ? "IV" : "iv")},
                          {1, sym(upper ? "I" : "i")}};
    s.range_auto = false;
    s.ranges = {{1, 3999}};
    s.range_set = true;
    return s;
  }
  if (lo == "lower-greek") {
    static const char* const kLetters[24] = {
        "\xCE\xB1", "\xCE\xB2", "\xCE\xB3", "\xCE\xB4", "\xCE\xB5", "\xCE\xB6",
        "\xCE\xB7", "\xCE\xB8", "\xCE\xB9", "\xCE\xBA", "\xCE\xBB", "\xCE\xBC",
        "\xCE\xBD", "\xCE\xBE", "\xCE\xBF", "\xCF\x80", "\xCF\x81", "\xCF\x83",
        "\xCF\x84", "\xCF\x85", "\xCF\x86", "\xCF\x87", "\xCF\x88", "\xCF\x89"};
    s.system = CounterSystem::Alphabetic;
    for (const char* l : kLetters) s.symbols.emplace_back(l);
    return s;
  }
  if (lo == "arabic-indic") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x660}), u8cp({0x661}), u8cp({0x662}), u8cp({0x663}), u8cp({0x664}), u8cp({0x665}), u8cp({0x666}), u8cp({0x667}), u8cp({0x668}), u8cp({0x669})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "armenian") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x554})}, {8000, u8cp({0x553})}, {7000, u8cp({0x552})}, {6000, u8cp({0x551})}, {5000, u8cp({0x550})}, {4000, u8cp({0x54F})}, {3000, u8cp({0x54E})}, {2000, u8cp({0x54D})}, {1000, u8cp({0x54C})}, {900, u8cp({0x54B})}, {800, u8cp({0x54A})}, {700, u8cp({0x549})}, {600, u8cp({0x548})}, {500, u8cp({0x547})}, {400, u8cp({0x546})}, {300, u8cp({0x545})}, {200, u8cp({0x544})}, {100, u8cp({0x543})}, {90, u8cp({0x542})}, {80, u8cp({0x541})}, {70, u8cp({0x540})}, {60, u8cp({0x53F})}, {50, u8cp({0x53E})}, {40, u8cp({0x53D})}, {30, u8cp({0x53C})}, {20, u8cp({0x53B})}, {10, u8cp({0x53A})}, {9, u8cp({0x539})}, {8, u8cp({0x538})}, {7, u8cp({0x537})}, {6, u8cp({0x536})}, {5, u8cp({0x535})}, {4, u8cp({0x534})}, {3, u8cp({0x533})}, {2, u8cp({0x532})}, {1, u8cp({0x531})}};
    s.additive_set = true;
    s.range_auto = false;
    s.ranges = {{1, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "upper-armenian") {
    auto base = builtin_counter_style("armenian");
    if (base) { s = std::move(*base); s.name = lo; return s; }
    return s;
  }
  if (lo == "lower-armenian") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x584})}, {8000, u8cp({0x583})}, {7000, u8cp({0x582})}, {6000, u8cp({0x581})}, {5000, u8cp({0x580})}, {4000, u8cp({0x57F})}, {3000, u8cp({0x57E})}, {2000, u8cp({0x57D})}, {1000, u8cp({0x57C})}, {900, u8cp({0x57B})}, {800, u8cp({0x57A})}, {700, u8cp({0x579})}, {600, u8cp({0x578})}, {500, u8cp({0x577})}, {400, u8cp({0x576})}, {300, u8cp({0x575})}, {200, u8cp({0x574})}, {100, u8cp({0x573})}, {90, u8cp({0x572})}, {80, u8cp({0x571})}, {70, u8cp({0x570})}, {60, u8cp({0x56F})}, {50, u8cp({0x56E})}, {40, u8cp({0x56D})}, {30, u8cp({0x56C})}, {20, u8cp({0x56B})}, {10, u8cp({0x56A})}, {9, u8cp({0x569})}, {8, u8cp({0x568})}, {7, u8cp({0x567})}, {6, u8cp({0x566})}, {5, u8cp({0x565})}, {4, u8cp({0x564})}, {3, u8cp({0x563})}, {2, u8cp({0x562})}, {1, u8cp({0x561})}};
    s.additive_set = true;
    s.range_auto = false;
    s.ranges = {{1, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "bengali") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x9E6}), u8cp({0x9E7}), u8cp({0x9E8}), u8cp({0x9E9}), u8cp({0x9EA}), u8cp({0x9EB}), u8cp({0x9EC}), u8cp({0x9ED}), u8cp({0x9EE}), u8cp({0x9EF})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "cambodian") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x17E0}), u8cp({0x17E1}), u8cp({0x17E2}), u8cp({0x17E3}), u8cp({0x17E4}), u8cp({0x17E5}), u8cp({0x17E6}), u8cp({0x17E7}), u8cp({0x17E8}), u8cp({0x17E9})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "khmer") {
    auto base = builtin_counter_style("cambodian");
    if (base) { s = std::move(*base); s.name = lo; return s; }
    return s;
  }
  if (lo == "cjk-decimal") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x3007}), u8cp({0x4E00}), u8cp({0x4E8C}), u8cp({0x4E09}), u8cp({0x56DB}), u8cp({0x4E94}), u8cp({0x516D}), u8cp({0x4E03}), u8cp({0x516B}), u8cp({0x4E5D})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.range_auto = false;
    s.ranges = {{0, INT_MAX}};
    s.range_set = true;
    return s;
  }
  if (lo == "devanagari") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x966}), u8cp({0x967}), u8cp({0x968}), u8cp({0x969}), u8cp({0x96A}), u8cp({0x96B}), u8cp({0x96C}), u8cp({0x96D}), u8cp({0x96E}), u8cp({0x96F})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "georgian") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{10000, u8cp({0x10F5})}, {9000, u8cp({0x10F0})}, {8000, u8cp({0x10EF})}, {7000, u8cp({0x10F4})}, {6000, u8cp({0x10EE})}, {5000, u8cp({0x10ED})}, {4000, u8cp({0x10EC})}, {3000, u8cp({0x10EB})}, {2000, u8cp({0x10EA})}, {1000, u8cp({0x10E9})}, {900, u8cp({0x10E8})}, {800, u8cp({0x10E7})}, {700, u8cp({0x10E6})}, {600, u8cp({0x10E5})}, {500, u8cp({0x10E4})}, {400, u8cp({0x10F3})}, {300, u8cp({0x10E2})}, {200, u8cp({0x10E1})}, {100, u8cp({0x10E0})}, {90, u8cp({0x10DF})}, {80, u8cp({0x10DE})}, {70, u8cp({0x10DD})}, {60, u8cp({0x10F2})}, {50, u8cp({0x10DC})}, {40, u8cp({0x10DB})}, {30, u8cp({0x10DA})}, {20, u8cp({0x10D9})}, {10, u8cp({0x10D8})}, {9, u8cp({0x10D7})}, {8, u8cp({0x10F1})}, {7, u8cp({0x10D6})}, {6, u8cp({0x10D5})}, {5, u8cp({0x10D4})}, {4, u8cp({0x10D3})}, {3, u8cp({0x10D2})}, {2, u8cp({0x10D1})}, {1, u8cp({0x10D0})}};
    s.additive_set = true;
    s.range_auto = false;
    s.ranges = {{1, 19999}};
    s.range_set = true;
    return s;
  }
  if (lo == "gujarati") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xAE6}), u8cp({0xAE7}), u8cp({0xAE8}), u8cp({0xAE9}), u8cp({0xAEA}), u8cp({0xAEB}), u8cp({0xAEC}), u8cp({0xAED}), u8cp({0xAEE}), u8cp({0xAEF})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "gurmukhi") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xA66}), u8cp({0xA67}), u8cp({0xA68}), u8cp({0xA69}), u8cp({0xA6A}), u8cp({0xA6B}), u8cp({0xA6C}), u8cp({0xA6D}), u8cp({0xA6E}), u8cp({0xA6F})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "hebrew") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{10000, u8cp({0x5D9, 0x5F3})}, {9000, u8cp({0x5D8, 0x5F3})}, {8000, u8cp({0x5D7, 0x5F3})}, {7000, u8cp({0x5D6, 0x5F3})}, {6000, u8cp({0x5D5, 0x5F3})}, {5000, u8cp({0x5D4, 0x5F3})}, {4000, u8cp({0x5D3, 0x5F3})}, {3000, u8cp({0x5D2, 0x5F3})}, {2000, u8cp({0x5D1, 0x5F3})}, {1000, u8cp({0x5D0, 0x5F3})}, {400, u8cp({0x5EA})}, {300, u8cp({0x5E9})}, {200, u8cp({0x5E8})}, {100, u8cp({0x5E7})}, {90, u8cp({0x5E6})}, {80, u8cp({0x5E4})}, {70, u8cp({0x5E2})}, {60, u8cp({0x5E1})}, {50, u8cp({0x5E0})}, {40, u8cp({0x5DE})}, {30, u8cp({0x5DC})}, {20, u8cp({0x5DB})}, {19, u8cp({0x5D9, 0x5D8})}, {18, u8cp({0x5D9, 0x5D7})}, {17, u8cp({0x5D9, 0x5D6})}, {16, u8cp({0x5D8, 0x5D6})}, {15, u8cp({0x5D8, 0x5D5})}, {10, u8cp({0x5D9})}, {9, u8cp({0x5D8})}, {8, u8cp({0x5D7})}, {7, u8cp({0x5D6})}, {6, u8cp({0x5D5})}, {5, u8cp({0x5D4})}, {4, u8cp({0x5D3})}, {3, u8cp({0x5D2})}, {2, u8cp({0x5D1})}, {1, u8cp({0x5D0})}};
    s.additive_set = true;
    s.range_auto = false;
    s.ranges = {{1, 10999}};
    s.range_set = true;
    return s;
  }
  if (lo == "kannada") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xCE6}), u8cp({0xCE7}), u8cp({0xCE8}), u8cp({0xCE9}), u8cp({0xCEA}), u8cp({0xCEB}), u8cp({0xCEC}), u8cp({0xCED}), u8cp({0xCEE}), u8cp({0xCEF})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "lao") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xED0}), u8cp({0xED1}), u8cp({0xED2}), u8cp({0xED3}), u8cp({0xED4}), u8cp({0xED5}), u8cp({0xED6}), u8cp({0xED7}), u8cp({0xED8}), u8cp({0xED9})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "malayalam") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xD66}), u8cp({0xD67}), u8cp({0xD68}), u8cp({0xD69}), u8cp({0xD6A}), u8cp({0xD6B}), u8cp({0xD6C}), u8cp({0xD6D}), u8cp({0xD6E}), u8cp({0xD6F})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "mongolian") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x1810}), u8cp({0x1811}), u8cp({0x1812}), u8cp({0x1813}), u8cp({0x1814}), u8cp({0x1815}), u8cp({0x1816}), u8cp({0x1817}), u8cp({0x1818}), u8cp({0x1819})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "myanmar") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x1040}), u8cp({0x1041}), u8cp({0x1042}), u8cp({0x1043}), u8cp({0x1044}), u8cp({0x1045}), u8cp({0x1046}), u8cp({0x1047}), u8cp({0x1048}), u8cp({0x1049})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "oriya") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xB66}), u8cp({0xB67}), u8cp({0xB68}), u8cp({0xB69}), u8cp({0xB6A}), u8cp({0xB6B}), u8cp({0xB6C}), u8cp({0xB6D}), u8cp({0xB6E}), u8cp({0xB6F})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "persian") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0x6F0}), u8cp({0x6F1}), u8cp({0x6F2}), u8cp({0x6F3}), u8cp({0x6F4}), u8cp({0x6F5}), u8cp({0x6F6}), u8cp({0x6F7}), u8cp({0x6F8}), u8cp({0x6F9})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "tamil") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xBE6}), u8cp({0xBE7}), u8cp({0xBE8}), u8cp({0xBE9}), u8cp({0xBEA}), u8cp({0xBEB}), u8cp({0xBEC}), u8cp({0xBED}), u8cp({0xBEE}), u8cp({0xBEF})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "telugu") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xC66}), u8cp({0xC67}), u8cp({0xC68}), u8cp({0xC69}), u8cp({0xC6A}), u8cp({0xC6B}), u8cp({0xC6C}), u8cp({0xC6D}), u8cp({0xC6E}), u8cp({0xC6F})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "thai") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xE50}), u8cp({0xE51}), u8cp({0xE52}), u8cp({0xE53}), u8cp({0xE54}), u8cp({0xE55}), u8cp({0xE56}), u8cp({0xE57}), u8cp({0xE58}), u8cp({0xE59})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "tibetan") {
    s.system = CounterSystem::Numeric;
    s.symbols = {u8cp({0xF20}), u8cp({0xF21}), u8cp({0xF22}), u8cp({0xF23}), u8cp({0xF24}), u8cp({0xF25}), u8cp({0xF26}), u8cp({0xF27}), u8cp({0xF28}), u8cp({0xF29})};
    s.symbols_set = true;
    return s;
  }
  if (lo == "hiragana") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = {u8cp({0x3042}), u8cp({0x3044}), u8cp({0x3046}), u8cp({0x3048}), u8cp({0x304A}), u8cp({0x304B}), u8cp({0x304D}), u8cp({0x304F}), u8cp({0x3051}), u8cp({0x3053}), u8cp({0x3055}), u8cp({0x3057}), u8cp({0x3059}), u8cp({0x305B}), u8cp({0x305D}), u8cp({0x305F}), u8cp({0x3061}), u8cp({0x3064}), u8cp({0x3066}), u8cp({0x3068}), u8cp({0x306A}), u8cp({0x306B}), u8cp({0x306C}), u8cp({0x306D}), u8cp({0x306E}), u8cp({0x306F}), u8cp({0x3072}), u8cp({0x3075}), u8cp({0x3078}), u8cp({0x307B}), u8cp({0x307E}), u8cp({0x307F}), u8cp({0x3080}), u8cp({0x3081}), u8cp({0x3082}), u8cp({0x3084}), u8cp({0x3086}), u8cp({0x3088}), u8cp({0x3089}), u8cp({0x308A}), u8cp({0x308B}), u8cp({0x308C}), u8cp({0x308D}), u8cp({0x308F}), u8cp({0x3090}), u8cp({0x3091}), u8cp({0x3092}), u8cp({0x3093})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    return s;
  }
  if (lo == "hiragana-iroha") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = {u8cp({0x3044}), u8cp({0x308D}), u8cp({0x306F}), u8cp({0x306B}), u8cp({0x307B}), u8cp({0x3078}), u8cp({0x3068}), u8cp({0x3061}), u8cp({0x308A}), u8cp({0x306C}), u8cp({0x308B}), u8cp({0x3092}), u8cp({0x308F}), u8cp({0x304B}), u8cp({0x3088}), u8cp({0x305F}), u8cp({0x308C}), u8cp({0x305D}), u8cp({0x3064}), u8cp({0x306D}), u8cp({0x306A}), u8cp({0x3089}), u8cp({0x3080}), u8cp({0x3046}), u8cp({0x3090}), u8cp({0x306E}), u8cp({0x304A}), u8cp({0x304F}), u8cp({0x3084}), u8cp({0x307E}), u8cp({0x3051}), u8cp({0x3075}), u8cp({0x3053}), u8cp({0x3048}), u8cp({0x3066}), u8cp({0x3042}), u8cp({0x3055}), u8cp({0x304D}), u8cp({0x3086}), u8cp({0x3081}), u8cp({0x307F}), u8cp({0x3057}), u8cp({0x3091}), u8cp({0x3072}), u8cp({0x3082}), u8cp({0x305B}), u8cp({0x3059})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    return s;
  }
  if (lo == "katakana") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = {u8cp({0x30A2}), u8cp({0x30A4}), u8cp({0x30A6}), u8cp({0x30A8}), u8cp({0x30AA}), u8cp({0x30AB}), u8cp({0x30AD}), u8cp({0x30AF}), u8cp({0x30B1}), u8cp({0x30B3}), u8cp({0x30B5}), u8cp({0x30B7}), u8cp({0x30B9}), u8cp({0x30BB}), u8cp({0x30BD}), u8cp({0x30BF}), u8cp({0x30C1}), u8cp({0x30C4}), u8cp({0x30C6}), u8cp({0x30C8}), u8cp({0x30CA}), u8cp({0x30CB}), u8cp({0x30CC}), u8cp({0x30CD}), u8cp({0x30CE}), u8cp({0x30CF}), u8cp({0x30D2}), u8cp({0x30D5}), u8cp({0x30D8}), u8cp({0x30DB}), u8cp({0x30DE}), u8cp({0x30DF}), u8cp({0x30E0}), u8cp({0x30E1}), u8cp({0x30E2}), u8cp({0x30E4}), u8cp({0x30E6}), u8cp({0x30E8}), u8cp({0x30E9}), u8cp({0x30EA}), u8cp({0x30EB}), u8cp({0x30EC}), u8cp({0x30ED}), u8cp({0x30EF}), u8cp({0x30F0}), u8cp({0x30F1}), u8cp({0x30F2}), u8cp({0x30F3})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    return s;
  }
  if (lo == "katakana-iroha") {
    s.system = CounterSystem::Alphabetic;
    s.symbols = {u8cp({0x30A4}), u8cp({0x30ED}), u8cp({0x30CF}), u8cp({0x30CB}), u8cp({0x30DB}), u8cp({0x30D8}), u8cp({0x30C8}), u8cp({0x30C1}), u8cp({0x30EA}), u8cp({0x30CC}), u8cp({0x30EB}), u8cp({0x30F2}), u8cp({0x30EF}), u8cp({0x30AB}), u8cp({0x30E8}), u8cp({0x30BF}), u8cp({0x30EC}), u8cp({0x30BD}), u8cp({0x30C4}), u8cp({0x30CD}), u8cp({0x30CA}), u8cp({0x30E9}), u8cp({0x30E0}), u8cp({0x30A6}), u8cp({0x30F0}), u8cp({0x30CE}), u8cp({0x30AA}), u8cp({0x30AF}), u8cp({0x30E4}), u8cp({0x30DE}), u8cp({0x30B1}), u8cp({0x30D5}), u8cp({0x30B3}), u8cp({0x30A8}), u8cp({0x30C6}), u8cp({0x30A2}), u8cp({0x30B5}), u8cp({0x30AD}), u8cp({0x30E6}), u8cp({0x30E1}), u8cp({0x30DF}), u8cp({0x30B7}), u8cp({0x30F1}), u8cp({0x30D2}), u8cp({0x30E2}), u8cp({0x30BB}), u8cp({0x30B9})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    return s;
  }
  if (lo == "disclosure-open") {
    s.system = CounterSystem::Cyclic;
    s.symbols = {u8cp({0x25BE})};
    s.symbols_set = true;
    s.suffix = " ";
    s.suffix_set = true;
    return s;
  }
  if (lo == "disclosure-closed") {
    s.system = CounterSystem::Cyclic;
    s.symbols = {u8cp({0x25B8})};
    s.symbols_set = true;
    s.suffix = " ";
    s.suffix_set = true;
    return s;
  }
  if (lo == "cjk-earthly-branch") {
    s.system = CounterSystem::Fixed;
    s.symbols = {u8cp({0x5B50}), u8cp({0x4E11}), u8cp({0x5BC5}), u8cp({0x536F}), u8cp({0x8FB0}), u8cp({0x5DF3}), u8cp({0x5348}), u8cp({0x672A}), u8cp({0x7533}), u8cp({0x9149}), u8cp({0x620C}), u8cp({0x4EA5})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    return s;
  }
  if (lo == "cjk-heavenly-stem") {
    s.system = CounterSystem::Fixed;
    s.symbols = {u8cp({0x7532}), u8cp({0x4E59}), u8cp({0x4E19}), u8cp({0x4E01}), u8cp({0x620A}), u8cp({0x5DF1}), u8cp({0x5E9A}), u8cp({0x8F9B}), u8cp({0x58EC}), u8cp({0x7678})};
    s.symbols_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    return s;
  }
  if (lo == "japanese") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x4E5D, 0x5343})}, {8000, u8cp({0x516B, 0x5343})}, {7000, u8cp({0x4E03, 0x5343})}, {6000, u8cp({0x516D, 0x5343})}, {5000, u8cp({0x4E94, 0x5343})}, {4000, u8cp({0x56DB, 0x5343})}, {3000, u8cp({0x4E09, 0x5343})}, {2000, u8cp({0x4E8C, 0x5343})}, {1000, u8cp({0x5343})}, {900, u8cp({0x4E5D, 0x767E})}, {800, u8cp({0x516B, 0x767E})}, {700, u8cp({0x4E03, 0x767E})}, {600, u8cp({0x516D, 0x767E})}, {500, u8cp({0x4E94, 0x767E})}, {400, u8cp({0x56DB, 0x767E})}, {300, u8cp({0x4E09, 0x767E})}, {200, u8cp({0x4E8C, 0x767E})}, {100, u8cp({0x767E})}, {90, u8cp({0x4E5D, 0x5341})}, {80, u8cp({0x516B, 0x5341})}, {70, u8cp({0x4E03, 0x5341})}, {60, u8cp({0x516D, 0x5341})}, {50, u8cp({0x4E94, 0x5341})}, {40, u8cp({0x56DB, 0x5341})}, {30, u8cp({0x4E09, 0x5341})}, {20, u8cp({0x4E8C, 0x5341})}, {10, u8cp({0x5341})}, {9, u8cp({0x4E5D})}, {8, u8cp({0x516B})}, {7, u8cp({0x4E03})}, {6, u8cp({0x516D})}, {5, u8cp({0x4E94})}, {4, u8cp({0x56DB})}, {3, u8cp({0x4E09})}, {2, u8cp({0x4E8C})}, {1, u8cp({0x4E00})}, {0, u8cp({0x3007})}};
    s.additive_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.negative_prefix = u8cp({0x30DE, 0x30A4, 0x30CA, 0x30B9});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "japanese-formal") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x4E5D, 0x9621})}, {8000, u8cp({0x516B, 0x9621})}, {7000, u8cp({0x4E03, 0x9621})}, {6000, u8cp({0x516D, 0x9621})}, {5000, u8cp({0x4F0D, 0x9621})}, {4000, u8cp({0x56DB, 0x9621})}, {3000, u8cp({0x53C2, 0x9621})}, {2000, u8cp({0x5F10, 0x9621})}, {1000, u8cp({0x58F1, 0x9621})}, {900, u8cp({0x4E5D, 0x767E})}, {800, u8cp({0x516B, 0x767E})}, {700, u8cp({0x4E03, 0x767E})}, {600, u8cp({0x516D, 0x767E})}, {500, u8cp({0x4F0D, 0x767E})}, {400, u8cp({0x56DB, 0x767E})}, {300, u8cp({0x53C2, 0x767E})}, {200, u8cp({0x5F10, 0x767E})}, {100, u8cp({0x58F1, 0x767E})}, {90, u8cp({0x4E5D, 0x62FE})}, {80, u8cp({0x516B, 0x62FE})}, {70, u8cp({0x4E03, 0x62FE})}, {60, u8cp({0x516D, 0x62FE})}, {50, u8cp({0x4F0D, 0x62FE})}, {40, u8cp({0x56DB, 0x62FE})}, {30, u8cp({0x53C2, 0x62FE})}, {20, u8cp({0x5F10, 0x62FE})}, {10, u8cp({0x58F1, 0x62FE})}, {9, u8cp({0x4E5D})}, {8, u8cp({0x516B})}, {7, u8cp({0x4E03})}, {6, u8cp({0x516D})}, {5, u8cp({0x4F0D})}, {4, u8cp({0x56DB})}, {3, u8cp({0x53C2})}, {2, u8cp({0x5F10})}, {1, u8cp({0x58F1})}, {0, u8cp({0x96F6})}};
    s.additive_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.negative_prefix = u8cp({0x30DE, 0x30A4, 0x30CA, 0x30B9});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "korean-hangul") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0xAD6C, 0xCC9C})}, {8000, u8cp({0xD314, 0xCC9C})}, {7000, u8cp({0xCE60, 0xCC9C})}, {6000, u8cp({0xC721, 0xCC9C})}, {5000, u8cp({0xC624, 0xCC9C})}, {4000, u8cp({0xC0AC, 0xCC9C})}, {3000, u8cp({0xC0BC, 0xCC9C})}, {2000, u8cp({0xC774, 0xCC9C})}, {1000, u8cp({0xC77C, 0xCC9C})}, {900, u8cp({0xAD6C, 0xBC31})}, {800, u8cp({0xD314, 0xBC31})}, {700, u8cp({0xCE60, 0xBC31})}, {600, u8cp({0xC721, 0xBC31})}, {500, u8cp({0xC624, 0xBC31})}, {400, u8cp({0xC0AC, 0xBC31})}, {300, u8cp({0xC0BC, 0xBC31})}, {200, u8cp({0xC774, 0xBC31})}, {100, u8cp({0xC77C, 0xBC31})}, {90, u8cp({0xAD6C, 0xC2ED})}, {80, u8cp({0xD314, 0xC2ED})}, {70, u8cp({0xCE60, 0xC2ED})}, {60, u8cp({0xC721, 0xC2ED})}, {50, u8cp({0xC624, 0xC2ED})}, {40, u8cp({0xC0AC, 0xC2ED})}, {30, u8cp({0xC0BC, 0xC2ED})}, {20, u8cp({0xC774, 0xC2ED})}, {10, u8cp({0xC77C, 0xC2ED})}, {9, u8cp({0xAD6C})}, {8, u8cp({0xD314})}, {7, u8cp({0xCE60})}, {6, u8cp({0xC721})}, {5, u8cp({0xC624})}, {4, u8cp({0xC0AC})}, {3, u8cp({0xC0BC})}, {2, u8cp({0xC774})}, {1, u8cp({0xC77C})}, {0, u8cp({0xC601})}};
    s.additive_set = true;
    s.suffix = u8cp({0x2C, 0x20});
    s.suffix_set = true;
    s.negative_prefix = u8cp({0xB9C8, 0xC774, 0xB108, 0xC2A4, 0x20});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "korean-hanja") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x4E5D, 0x5343})}, {8000, u8cp({0x516B, 0x5343})}, {7000, u8cp({0x4E03, 0x5343})}, {6000, u8cp({0x516D, 0x5343})}, {5000, u8cp({0x4E94, 0x5343})}, {4000, u8cp({0x56DB, 0x5343})}, {3000, u8cp({0x4E09, 0x5343})}, {2000, u8cp({0x4E8C, 0x5343})}, {1000, u8cp({0x5343})}, {900, u8cp({0x4E5D, 0x767E})}, {800, u8cp({0x516B, 0x767E})}, {700, u8cp({0x4E03, 0x767E})}, {600, u8cp({0x516D, 0x767E})}, {500, u8cp({0x4E94, 0x767E})}, {400, u8cp({0x56DB, 0x767E})}, {300, u8cp({0x4E09, 0x767E})}, {200, u8cp({0x4E8C, 0x767E})}, {100, u8cp({0x767E})}, {90, u8cp({0x4E5D, 0x5341})}, {80, u8cp({0x516B, 0x5341})}, {70, u8cp({0x4E03, 0x5341})}, {60, u8cp({0x516D, 0x5341})}, {50, u8cp({0x4E94, 0x5341})}, {40, u8cp({0x56DB, 0x5341})}, {30, u8cp({0x4E09, 0x5341})}, {20, u8cp({0x4E8C, 0x5341})}, {10, u8cp({0x5341})}, {9, u8cp({0x4E5D})}, {8, u8cp({0x516B})}, {7, u8cp({0x4E03})}, {6, u8cp({0x516D})}, {5, u8cp({0x4E94})}, {4, u8cp({0x56DB})}, {3, u8cp({0x4E09})}, {2, u8cp({0x4E8C})}, {1, u8cp({0x4E00})}, {0, u8cp({0x96F6})}};
    s.additive_set = true;
    s.suffix = u8cp({0x2C, 0x20});
    s.suffix_set = true;
    s.negative_prefix = u8cp({0xB9C8, 0xC774, 0xB108, 0xC2A4, 0x20});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "korean-hanja-formal") {
    s.system = CounterSystem::Additive;
    s.additive_symbols = {{9000, u8cp({0x4E5D, 0x4EDF})}, {8000, u8cp({0x516B, 0x4EDF})}, {7000, u8cp({0x4E03, 0x4EDF})}, {6000, u8cp({0x516D, 0x4EDF})}, {5000, u8cp({0x4E94, 0x4EDF})}, {4000, u8cp({0x56DB, 0x4EDF})}, {3000, u8cp({0x53C3, 0x4EDF})}, {2000, u8cp({0x8CB3, 0x4EDF})}, {1000, u8cp({0x58F9, 0x4EDF})}, {900, u8cp({0x4E5D, 0x767E})}, {800, u8cp({0x516B, 0x767E})}, {700, u8cp({0x4E03, 0x767E})}, {600, u8cp({0x516D, 0x767E})}, {500, u8cp({0x4E94, 0x767E})}, {400, u8cp({0x56DB, 0x767E})}, {300, u8cp({0x53C3, 0x767E})}, {200, u8cp({0x8CB3, 0x767E})}, {100, u8cp({0x58F9, 0x767E})}, {90, u8cp({0x4E5D, 0x62FE})}, {80, u8cp({0x516B, 0x62FE})}, {70, u8cp({0x4E03, 0x62FE})}, {60, u8cp({0x516D, 0x62FE})}, {50, u8cp({0x4E94, 0x62FE})}, {40, u8cp({0x56DB, 0x62FE})}, {30, u8cp({0x53C3, 0x62FE})}, {20, u8cp({0x8CB3, 0x62FE})}, {10, u8cp({0x58F9, 0x62FE})}, {9, u8cp({0x4E5D})}, {8, u8cp({0x516B})}, {7, u8cp({0x4E03})}, {6, u8cp({0x516D})}, {5, u8cp({0x4E94})}, {4, u8cp({0x56DB})}, {3, u8cp({0x53C3})}, {2, u8cp({0x8CB3})}, {1, u8cp({0x58F9})}, {0, u8cp({0x96F6})}};
    s.additive_set = true;
    s.suffix = u8cp({0x2C, 0x20});
    s.suffix_set = true;
    s.negative_prefix = u8cp({0xB9C8, 0xC774, 0xB108, 0xC2A4, 0x20});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "simp-chinese") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::ChineseSimplifiedInformal;
    s.negative_prefix = u8cp({0x8D1F});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "simp-chinese-formal") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::ChineseSimplifiedFormal;
    s.negative_prefix = u8cp({0x8D1F});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "trad-chinese") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::ChineseTraditionalInformal;
    s.negative_prefix = u8cp({0x8CA0});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "trad-chinese-formal") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::ChineseTraditionalFormal;
    s.negative_prefix = u8cp({0x8CA0});
    s.negative_suffix.clear();
    s.negative_set = true;
    s.suffix = u8cp({0x3001});
    s.suffix_set = true;
    s.fallback = "cjk-decimal";
    s.fallback_set = true;
    s.range_auto = false;
    s.ranges = {{-9999, 9999}};
    s.range_set = true;
    return s;
  }
  if (lo == "ethiopic-numeric") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::EthiopicNumeric;
    s.suffix = "/ ";
    s.suffix_set = true;
    s.range_auto = false;
    s.ranges = {{1, INT_MAX}};
    s.range_set = true;
    return s;
  }
  if (lo == "nko-ordinal") {
    s.system = CounterSystem::Complex;
    s.algorithm = CounterAlgorithm::NkoOrdinal;
    s.symbols = {u8cp({0x7C0}), u8cp({0x7C1}), u8cp({0x7C2}), u8cp({0x7C3}), u8cp({0x7C4}),
                 u8cp({0x7C5}), u8cp({0x7C6}), u8cp({0x7C7}), u8cp({0x7C8}), u8cp({0x7C9})};
    s.symbols_set = true;
    s.suffix = " - ";
    s.suffix_set = true;
    return s;
  }
  if (lo == "japanese-informal" || lo == "korean-hangul-formal" || lo == "korean-hanja-informal" ||
      lo == "simp-chinese-informal" || lo == "trad-chinese-informal" || lo == "cjk-ideographic") {
    const char* base = nullptr;
    if (lo == "japanese-informal") base = "japanese";
    else if (lo == "korean-hangul-formal") base = "korean-hangul";
    else if (lo == "korean-hanja-informal") base = "korean-hanja";
    else if (lo == "simp-chinese-informal") base = "simp-chinese";
    else if (lo == "trad-chinese-informal" || lo == "cjk-ideographic") base = "trad-chinese";
    auto alias = builtin_counter_style(base);
    if (alias) {
      s = std::move(*alias);
      s.name = lo;
      return s;
    }
    return s;
  }
  return std::nullopt;
}

bool resolve_counter_style(std::string_view name, const std::map<std::string, CounterStyle>& custom,
                           CounterStyle& out) {
  return resolve_counter_style_depth(name, custom, out, 0);
}

std::optional<CounterStyle> parse_symbols_counter_style(std::string_view text) {
  const std::string_view t = trim_sv(text);
  constexpr std::string_view kPrefix = "symbols(";
  if (t.size() <= kPrefix.size() || !ieq(t.substr(0, kPrefix.size()), kPrefix)) return std::nullopt;
  size_t i = kPrefix.size();
  int depth = 1;
  char q = 0;
  while (i < t.size() && depth > 0) {
    const char c = t[i++];
    if (q != 0) {
      if (c == '\\') {
        if (i >= t.size()) return std::nullopt;
        ++i;
      } else if (c == q) {
        q = 0;
      }
    } else if (c == '"' || c == '\'') {
      q = c;
    } else if (c == '(') {
      ++depth;
    } else if (c == ')') {
      --depth;
    }
  }
  if (depth != 0 || q != 0) return std::nullopt;
  const size_t close = i - 1;
  if (!trim_sv(t.substr(i)).empty()) return std::nullopt;
  const std::string_view inner = trim_sv(t.substr(kPrefix.size(), close - kPrefix.size()));
  const auto toks = split_top_level_ws(inner);
  if (toks.empty()) return std::nullopt;
  CounterStyle cs;
  cs.system = CounterSystem::Symbolic;
  cs.fixed_first = 1;
  cs.prefix.clear();
  cs.suffix = " ";
  size_t idx = 0;
  const std::string kw = lower_str(toks[0]);
  if (kw == "cyclic" || kw == "numeric" || kw == "alphabetic" || kw == "symbolic" || kw == "fixed") {
    if (kw == "cyclic") cs.system = CounterSystem::Cyclic;
    else if (kw == "numeric") cs.system = CounterSystem::Numeric;
    else if (kw == "alphabetic") cs.system = CounterSystem::Alphabetic;
    else if (kw == "symbolic") cs.system = CounterSystem::Symbolic;
    else cs.system = CounterSystem::Fixed;
    idx = 1;
  }
  cs.system_set = true;
  std::vector<CounterSymbol> syms;
  for (; idx < toks.size(); ++idx) {
    CounterSymbol sym;
    if (!parse_css_counter_symbol(toks[idx], false, sym)) return std::nullopt;
    syms.push_back(std::move(sym));
  }
  if (syms.empty()) return std::nullopt;
  if ((cs.system == CounterSystem::Numeric || cs.system == CounterSystem::Alphabetic) && syms.size() < 2) {
    return std::nullopt;
  }
  if (cs.system == CounterSystem::Numeric || cs.system == CounterSystem::Alphabetic) {
    for (const CounterSymbol& sym : syms) {
      if (sym.is_image()) return std::nullopt;
    }
  }
  cs.symbols = std::move(syms);
  cs.symbols_set = true;
  return cs;
}

std::string serialize_symbols_counter_style(const CounterStyle& style) {
  const char* sys = "symbolic";
  switch (style.system) {
    case CounterSystem::Cyclic: sys = "cyclic"; break;
    case CounterSystem::Symbolic: sys = "symbolic"; break;
    case CounterSystem::Numeric: sys = "numeric"; break;
    case CounterSystem::Alphabetic: sys = "alphabetic"; break;
    case CounterSystem::Fixed: sys = "fixed"; break;
    case CounterSystem::Additive: sys = "additive"; break;
    case CounterSystem::Extends: sys = "extend"; break;
    case CounterSystem::Complex: sys = "complex"; break;
  }
  std::string out = "symbols(";
  out += sys;
  for (const CounterSymbol& sym : style.symbols) {
    out.push_back(' ');
    if (sym.is_image()) {
      out += "url(\"";
      for (const char raw : sym.value) {
        const unsigned char ch = static_cast<unsigned char>(raw);
        if (ch == '"' || ch == '\\') {
          out.push_back('\\');
          out.push_back(static_cast<char>(ch));
        } else if (ch == '\n' || ch == '\r' || ch == '\f') {
          out += "\\a ";
        } else if (ch < 0x20 || ch == 0x7F) {
          char buf[8];
          std::snprintf(buf, sizeof(buf), "\\%x ", static_cast<unsigned>(ch));
          out += buf;
        } else {
          out.push_back(static_cast<char>(ch));
        }
      }
      out += "\")";
      continue;
    }
    out.push_back('"');
    for (const char raw : sym.value) {
      const unsigned char ch = static_cast<unsigned char>(raw);
      if (ch == '"' || ch == '\\') {
        out.push_back('\\');
        out.push_back(static_cast<char>(ch));
      } else if (ch == '\n' || ch == '\r' || ch == '\f') {
        out += "\\a ";
      } else if (ch < 0x20 || ch == 0x7F) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\%x ", static_cast<unsigned>(ch));
        out += buf;
      } else {
        out.push_back(static_cast<char>(ch));
      }
    }
    out.push_back('"');
  }
  out.push_back(')');
  return out;
}

CounterFormatResult format_counter_name_info(std::string_view name, int value,
                                             const std::map<std::string, CounterStyle>& custom,
                                             const std::function<bool(std::string_view)>* image_available) {
  std::vector<std::string> seen;
  return format_counter_name_depth(name, custom, value, 0, seen, image_available);
}

std::string format_counter_name(std::string_view name, int value,
                                const std::map<std::string, CounterStyle>& custom) {
  return format_result_string(format_counter_name_info(name, value, custom, nullptr));
}

CounterFormatResult format_inline_counter_style_info(
    const CounterStyle& style, int value, const std::map<std::string, CounterStyle>& custom,
    const std::function<bool(std::string_view)>* image_available) {
  std::vector<std::string> seen;
  return format_resolved_counter_style(style, std::string("\x01symbols"), value, custom, 0, seen,
                                       image_available);
}

std::string format_inline_counter_style(const CounterStyle& style, int value,
                                        const std::map<std::string, CounterStyle>& custom) {
  return format_result_string(format_inline_counter_style_info(style, value, custom, nullptr));
}

CounterFormatResult format_list_marker_info(
    ListStyleType type, std::string_view custom_name, int value,
    const std::map<std::string, CounterStyle>& custom, const CounterStyle* inline_style,
    const std::function<bool(std::string_view)>* image_available) {
  CounterFormatResult out;
  if (type == ListStyleType::None) return out;
  if (inline_style != nullptr) {
    out = format_inline_counter_style_info(*inline_style, value, custom, image_available);
    if (out.has_image) {
      out.image_prefix = inline_style->prefix + out.image_prefix;
      out.image_suffix += inline_style->suffix;
    } else {
      out.text = inline_style->prefix + out.text + inline_style->suffix;
    }
    return out;
  }
  std::string name;
  switch (type) {
    case ListStyleType::None: return out;
    case ListStyleType::Custom: name = std::string(custom_name); break;
    case ListStyleType::Disc: name = "disc"; break;
    case ListStyleType::Circle: name = "circle"; break;
    case ListStyleType::Square: name = "square"; break;
    case ListStyleType::Decimal: name = "decimal"; break;
    case ListStyleType::DecimalLeadingZero: name = "decimal-leading-zero"; break;
    case ListStyleType::LowerAlpha: name = "lower-alpha"; break;
    case ListStyleType::UpperAlpha: name = "upper-alpha"; break;
    case ListStyleType::LowerRoman: name = "lower-roman"; break;
    case ListStyleType::UpperRoman: name = "upper-roman"; break;
    case ListStyleType::LowerGreek: name = "lower-greek"; break;
  }
  CounterStyle style;
  if (!resolve_counter_style(name, custom, style)) {
    std::optional<CounterStyle> dec = builtin_counter_style("decimal");
    if (dec) style = std::move(*dec);
  }
  std::vector<std::string> seen;
  out = format_resolved_counter_style(style, name, value, custom, 0, seen, image_available);
  if (out.has_image) {
    out.image_prefix = style.prefix + out.image_prefix;
    out.image_suffix += style.suffix;
  } else {
    out.text = style.prefix + out.text + style.suffix;
  }
  return out;
}

std::string format_list_marker(ListStyleType type, std::string_view custom_name, int value,
                               const std::map<std::string, CounterStyle>& custom,
                               const CounterStyle* inline_style) {
  return format_result_string(format_list_marker_info(type, custom_name, value, custom, inline_style, nullptr));
}

bool parse_css_color(std::string_view text, term::Color& out) {
  const std::string_view t = trim_sv(text);
  if (t.empty()) return false;
  const std::string lo = lower_str(t);
  if (lo == "transparent") {
    out = term::Color{-1};
    return true;
  }
  // Named colours: keep the terminal palette preference for the ANSI names.
  struct Named {
    const char* name;
    int xterm;  // >= 0 preferred palette entry
    int rgb;
  };
  static const Named kPalette[] = {
      {"black", 0, 0x000000},       {"silver", 7, 0xc0c0c0},      {"gray", 8, 0x808080},
      {"grey", 8, 0x808080},        {"white", 15, 0xffffff},      {"maroon", 1, 0x800000},
      {"red", 9, 0xff0000},         {"purple", 5, 0x800080},      {"fuchsia", 13, 0xff00ff},
      {"magenta", 13, 0xff00ff},    {"green", 2, 0x008000},       {"lime", 10, 0x00ff00},
      {"olive", 3, 0x808000},       {"yellow", 11, 0xffff00},     {"navy", 4, 0x000080},
      {"blue", 12, 0x0000ff},       {"teal", 6, 0x008080},        {"aqua", 14, 0x00ffff},
      {"cyan", 14, 0x00ffff},       {"darkgray", 8, 0xa9a9a9},    {"darkgrey", 8, 0xa9a9a9},
      {"lightgray", 7, 0xd3d3d3},   {"lightgrey", 7, 0xd3d3d3},   {"dimgray", 8, 0x696969},
      {"dimgrey", 8, 0x696969},     {"whitesmoke", 15, 0xf5f5f5}, {"snow", 15, 0xfffafa},
  };
  for (const Named& n : kPalette) {
    if (lo == n.name) {
      if (n.xterm >= 0) {
        out = term::Color{n.xterm};
      } else {
        out = term::Color{rgb_to_xterm((n.rgb >> 16) & 0xFF, (n.rgb >> 8) & 0xFF, n.rgb & 0xFF)};
      }
      return true;
    }
  }
  double r = 0, g = 0, b = 0, a = 1;
  if (!parse_color_rgb(t, r, g, b, a)) return false;
  if (a <= 0.0 || r < 0.0) {
    out = term::Color{-1};
    return true;
  }
  out = term::Color{rgb_to_xterm(static_cast<int>(std::lround(r)), static_cast<int>(std::lround(g)),
                                 static_cast<int>(std::lround(b)))};
  return true;
}

// ------------------------------------------------------- legacy StylePatch API

namespace {

bool legacy_length_cells(std::string_view v, int& out, bool vertical) {
  v = trim_sv(v);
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
  const std::string_view unit = trim_sv(v.substr(i));
  double cells = 0.0;
  if (unit.empty()) {
    if (num != 0.0) return false;
  } else if (ieq(unit, "px")) {
    cells = vertical ? num / 16.0 : num / 8.0;
  } else if (ieq(unit, "em") || ieq(unit, "rem")) {
    cells = vertical ? num : num * 2.0;
  } else if (ieq(unit, "ch")) {
    cells = vertical ? num * 0.5 : num;
  } else if (ieq(unit, "pt")) {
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

void legacy_display(std::string_view v, StylePatch& p) {
  const std::string lo = lower_str(trim_sv(v));
  if (lo == "none") p.display = Display::None;
  else if (lo == "block" || lo == "flex" || lo == "grid" || lo == "flow-root" || lo == "list-item") {
    p.display = lo == "list-item" ? Display::ListItem : Display::Block;
  } else if (lo == "inline") {
    p.display = Display::Inline;
  } else if (lo == "inline-block" || lo == "inline-flex" || lo == "inline-grid") {
    p.display = Display::InlineBlock;
  } else if (lo == "table" || lo == "inline-table") {
    p.display = Display::Table;
  } else if (lo == "table-row-group" || lo == "table-header-group" || lo == "table-footer-group") {
    p.display = Display::TableRowGroup;
  } else if (lo == "table-row") {
    p.display = Display::TableRow;
  } else if (lo == "table-cell") {
    p.display = Display::TableCell;
  } else if (lo == "table-caption") {
    p.display = Display::TableCaption;
  }
}

void legacy_white_space(std::string_view v, StylePatch& p) {
  const std::string lo = lower_str(trim_sv(v));
  if (lo == "normal") p.white_space = 0;
  else if (lo == "pre") p.white_space = 1;
  else if (lo == "pre-wrap" || lo == "break-spaces") p.white_space = 2;
  else if (lo == "pre-line") p.white_space = 3;
  else if (lo == "nowrap") p.white_space = 4;
}

void legacy_background(std::string_view v, StylePatch& p) {
  const auto toks = split_top_level_ws(v);
  for (const std::string_view tok : toks) {
    term::Color c;
    if (parse_css_color(tok, c)) {
      p.bg = c;
      return;
    }
  }
  if (ieq(trim_sv(v), "none")) p.bg = term::Color{-1};
  if (v.find("url(") != std::string_view::npos) return;
}

void legacy_shorthand_indent(std::string_view v, bool padding, StylePatch& p) {
  const auto toks = split_top_level_ws(v);
  if (toks.empty()) return;
  size_t left_idx = 0;
  if (toks.size() == 2 || toks.size() == 3) left_idx = 1;
  else if (toks.size() >= 4) left_idx = 3;
  int cells = 0;
  if (legacy_length_cells(toks[left_idx], cells, false)) {
    if (padding) p.padding_left = cells;
    else p.margin_left = cells;
  }
  if (padding) return;
  int top = 0;
  if (legacy_length_cells(toks[0], top, true)) {
    p.margin_before = top > 0 ? 1 : 0;
    if (toks.size() < 3) p.margin_after = p.margin_before;
  }
  if (toks.size() >= 3) {
    int bottom = 0;
    if (legacy_length_cells(toks[2], bottom, true)) p.margin_after = bottom > 0 ? 1 : 0;
  }
}

}  // namespace

void parse_declarations(std::string_view text, StylePatch& p) {
  const std::string clean = strip_css_comments(text);
  for (const std::string_view raw_seg : split_top_level(clean, ';')) {
    const std::string_view decl = trim_sv(raw_seg);
    if (decl.empty()) continue;
    Declaration d;
    if (!parse_declaration(decl, d)) continue;
    const std::string& name = d.name;
    if (name.size() >= 2 && name[0] == '-' && name[1] == '-') continue;  // custom props ignored by legacy API
    const std::string_view val = trim_sv(d.value);
    if (val.empty()) continue;
    if (name == "display") {
      legacy_display(val, p);
    } else if (name == "visibility") {
      const std::string lo = lower_str(val);
      if (lo == "hidden" || lo == "collapse") p.visible = false;
      else if (lo == "visible") p.visible = true;
    } else if (name == "color") {
      term::Color c;
      if (parse_css_color(val, c)) p.fg = c;
    } else if (name == "background-color") {
      term::Color c;
      if (parse_css_color(val, c)) p.bg = c;
    } else if (name == "background") {
      legacy_background(val, p);
    } else if (name == "font-weight") {
      const std::string lo = lower_str(val);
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
      const std::string lo = lower_str(val);
      if (lo == "italic" || lo == "oblique") p.italic = true;
      else if (lo == "normal") p.italic = false;
    } else if (name == "text-decoration" || name == "text-decoration-line") {
      const std::string lo = lower_str(val);
      if (lo.find("underline") != std::string::npos) p.underline = true;
      else if (lo == "none") p.underline = false;
    } else if (name == "text-align") {
      const std::string lo = lower_str(val);
      if (lo == "left" || lo == "start" || lo == "justify") p.align = TextAlign::Left;
      else if (lo == "center") p.align = TextAlign::Center;
      else if (lo == "right" || lo == "end") p.align = TextAlign::Right;
    } else if (name == "white-space") {
      legacy_white_space(val, p);
    } else if (name == "margin-left") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.margin_left = cells;
    } else if (name == "margin-right") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.margin_right = cells;
    } else if (name == "padding-left") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.padding_left = cells;
    } else if (name == "padding-right") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.padding_right = cells;
    } else if (name == "text-indent") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.text_indent = cells;
    } else if (name == "width") {
      int cells = 0;
      if (legacy_length_cells(val, cells, false)) p.width = cells;
    } else if (name == "height") {
      int cells = 0;
      if (legacy_length_cells(val, cells, true)) p.height = cells;
    } else if (name == "list-style" || name == "list-style-type") {
      const std::string lo = lower_str(val);
      if (lo == "none" || lo.rfind("none ", 0) == 0) p.list_none = true;
      else if (lo == "disc" || lo == "circle" || lo == "square" || lo == "decimal" || lo.rfind("decimal ", 0) == 0) {
        p.list_none = false;
      }
    } else if (name == "list-style-image") {
      bool is_none = false;
      std::string url;
      if (parse_css_url_or_none(val, is_none, url)) p.list_image_url = is_none ? std::string() : std::move(url);
    } else if (name == "margin-top") {
      int lines = 0;
      if (legacy_length_cells(val, lines, true)) p.margin_before = lines > 0 ? 1 : 0;
    } else if (name == "margin-bottom") {
      int lines = 0;
      if (legacy_length_cells(val, lines, true)) p.margin_after = lines > 0 ? 1 : 0;
    } else if (name == "margin") {
      legacy_shorthand_indent(val, false, p);
    } else if (name == "padding") {
      legacy_shorthand_indent(val, true, p);
    }
  }
}

bool patch_empty(const StylePatch& p) {
  return !p.display && !p.visible && !p.bold && !p.italic && !p.underline && !p.fg && !p.bg && !p.align &&
         !p.white_space && !p.margin_left && !p.padding_left && !p.text_indent && !p.margin_before &&
         !p.margin_after && !p.list_none && !p.list_image_url && !p.margin_right && !p.padding_right &&
         !p.width && !p.height && !p.margin_top_cells;
}

void StylePatch::apply_to(ComputedStyle& st) const {
  if (display) st.display = *display;
  if (visible) st.visible = *visible;
  if (bold) st.bold = *bold;
  if (italic) st.italic = *italic;
  if (underline) st.underline = *underline;
  if (fg) {
    st.fg = *fg;
    if (fg->v >= 0) st.link = false;
  }
  if (bg) {
    st.bg = *bg;
    st.own_bg = true;
  }
  if (align) st.align = *align;
  if (white_space) {
    st.pre_space = *white_space == 1 || *white_space == 2;
    st.pre_wrap = *white_space == 2;
    st.pre_line = *white_space == 3;
    st.nowrap = *white_space == 4;
  }
  if (margin_left) {
    st.indent += *margin_left;
    st.margin_left += *margin_left;
  }
  if (padding_left) {
    st.indent += *padding_left;
    st.padding_left += *padding_left;
  }
  if (margin_right) st.margin_right = *margin_right;
  if (padding_right) st.padding_right = *padding_right;
  if (text_indent) st.text_indent = *text_indent;
  if (margin_before) st.margin_before = *margin_before;
  if (margin_after) st.margin_after = *margin_after;
  if (margin_top_cells) st.margin_before = *margin_top_cells > 0 ? 1 : 0;
  if (width) st.width = *width;
  if (height) st.height = *height;
  if (list_none) {
    st.list_none = *list_none;
    st.list_type = *list_none ? ListStyleType::None : ListStyleType::Disc;
    st.list_style_name.clear();
    st.list_style_inline.reset();
  }
  if (list_image_url) {
    st.has_list_image = !list_image_url->empty();
    st.list_image_url = *list_image_url;
  }
  if (any_set && st.indent != st.margin_left + st.padding_left + (st.border_left.visible() ? 1 : 0)) {
    // legacy patches adjust indent incrementally; leave it as computed
  }
}

// -------------------------------------------------------------- style sheets

namespace {

struct Candidate {
  bool important = false;
  bool inline_style = false;
  int layer = -1;
  long long layer_rank = 0;
  uint32_t spec = 0;
  uint32_t scope_proximity = UINT32_MAX;  // UINT32_MAX = unscoped
  uint32_t order = 0;
  uint32_t seq = 0;
  const Declaration* decl = nullptr;
};

constexpr long long kLayerBig = 1000000;

long long layer_rank_of(int layer, bool important, bool inline_style, const std::map<int, int>& layer_orders) {
  if (!important) {
    if (inline_style) return kLayerBig + 1;
    if (layer < 0) return kLayerBig;
    const auto it = layer_orders.find(layer);
    const long long ord = it == layer_orders.end() ? 0 : std::clamp<long long>(it->second, 0, kLayerBig - 1);
    return ord;
  }
  if (inline_style) return kLayerBig + 1;
  if (layer < 0) return 0;
  const auto it = layer_orders.find(layer);
  const long long ord = it == layer_orders.end() ? 0 : std::clamp<long long>(it->second, 0, kLayerBig - 1);
  return kLayerBig - ord;
}

bool candidate_less(const Candidate& a, const Candidate& b) {
  if (a.important != b.important) return !a.important;
  if (a.layer_rank != b.layer_rank) return a.layer_rank < b.layer_rank;
  if (a.spec != b.spec) return a.spec < b.spec;
  if (a.scope_proximity != b.scope_proximity) return a.scope_proximity > b.scope_proximity;
  if (a.order != b.order) return a.order < b.order;
  return a.seq < b.seq;
}

std::string_view candidate_name(const Candidate& c) {
  return c.decl != nullptr ? std::string_view(c.decl->name) : std::string_view();
}
std::string_view candidate_value(const Candidate& c) {
  return c.decl != nullptr ? std::string_view(c.decl->value) : std::string_view();
}

long long normal_layer_order(const Candidate& c, const std::map<int, int>& layer_orders) {
  if (c.inline_style) return LLONG_MAX;
  if (c.layer < 0) return LLONG_MAX - 1;  // implicit final layer
  const auto it = layer_orders.find(c.layer);
  return it == layer_orders.end() ? 0 : static_cast<long long>(it->second);
}

void copy_declared_props(ComputedStyle& dst, const ComputedStyle& src, std::string_view raw_name, const PropEnv& env,
                         const ComputedStyle& expand_style) {
  std::string nbuf;
  const std::string_view nm = normalize_property_sv(raw_name, nbuf);
  if (nm == "all") {
    apply_all(dst, 4, src, nullptr);
    return;
  }
  std::vector<std::pair<std::string, std::string>> parts;
  if (expand_shorthand(nm, "revert-layer", env, expand_style, parts) && !parts.empty()) {
    for (const auto& part : parts) copy_property(dst, src, part.first);
  } else {
    copy_property(dst, src, nm);
  }
}

// Builds the style produced by declarations in layers below current's layer
// (normal layer order, regardless of importance), as revert-layer requires.
ComputedStyle revert_layer_style(const std::vector<Candidate>& cands, const Candidate& current,
                                 const std::map<int, int>& layer_orders, const PropEnv& env,
                                 const ComputedStyle& base, const ComputedStyle* parent_style,
                                 const ComputedStyle::CustomProps* custom_props, int depth) {
  ComputedStyle rb = base;
  if (depth > 32) return rb;
  const long long limit = normal_layer_order(current, layer_orders);
  for (const Candidate& c : cands) {
    if (normal_layer_order(c, layer_orders) >= limit) continue;
    const std::string_view nm = candidate_name(c);
    if (nm.size() >= 2 && nm[0] == '-' && nm[1] == '-') continue;
    const std::string_view val = candidate_value(c);
    if (wide_keyword(val) == 5) {
      const ComputedStyle earlier =
          revert_layer_style(cands, c, layer_orders, env, base, parent_style, custom_props, depth + 1);
      copy_declared_props(rb, earlier, nm, env, rb);
    } else {
      apply_declaration(rb, nm, val, env, base, parent_style, custom_props);
    }
  }
  return rb;
}

uint32_t scope_proximity_of(const StyleRule& rule, const Node& element, const MatchState& state) {
  if (!rule.scope_start || rule.scope_start->selectors.empty()) return UINT32_MAX;
  uint32_t hops = 0;
  for (const Node* n = &element; n != nullptr; n = n->parent) {
    if (n->is_element()) {
      for (const ComplexSelector& ss : rule.scope_start->selectors) {
        if (matches_complex(ss, *n, state, n)) return hops;
      }
    }
    if (n->parent == nullptr || !n->parent->is_element()) break;
    ++hops;
  }
  return UINT32_MAX;
}

void collect_rule_candidates(const std::vector<StyleRule>& rules,
                             const std::vector<std::pair<uint32_t, uint32_t>>& matched, PseudoElement target,
                             const std::map<int, int>& layer_orders, const Node& element, const MatchState& state,
                             std::vector<Candidate>& out, uint32_t& seq) {
  size_t reserve_n = 0;
  for (const auto& hit : matched) {
    if (hit.first >= rules.size()) continue;
    const StyleRule& rule = rules[hit.first];
    if (rule.pseudo != target || rule.starting_style) continue;
    reserve_n += rule.declarations.size();
  }
  out.reserve(out.size() + reserve_n);
  for (const auto& hit : matched) {
    if (hit.first >= rules.size()) continue;
    const StyleRule& rule = rules[hit.first];
    if (rule.pseudo != target || rule.starting_style) continue;
    const uint32_t best_spec = hit.second;
    const uint32_t proximity = scope_proximity_of(rule, element, state);
    const long long normal_rank = layer_rank_of(rule.layer, false, false, layer_orders);
    const long long important_rank = layer_rank_of(rule.layer, true, false, layer_orders);
    for (const Declaration& d : rule.declarations) {
      if (d.important) continue;
      Candidate c;
      c.important = false;
      c.inline_style = false;
      c.layer = rule.layer;
      c.layer_rank = normal_rank;
      c.spec = best_spec;
      c.scope_proximity = proximity;
      c.order = rule.order;
      c.seq = seq++;
      c.decl = &d;
      out.push_back(c);
    }
    for (const Declaration& d : rule.declarations) {
      if (!d.important) continue;
      Candidate c;
      c.important = true;
      c.inline_style = false;
      c.layer = rule.layer;
      c.layer_rank = important_rank;
      c.spec = best_spec;
      c.scope_proximity = proximity;
      c.order = rule.order;
      c.seq = seq++;
      c.decl = &d;
      out.push_back(c);
    }
  }
}

void collect_inline_candidates(const std::vector<Declaration>& decls, const std::map<int, int>& layer_orders,
                               std::vector<Candidate>& out, uint32_t& seq) {
  for (const Declaration& d : decls) {
    Candidate c;
    c.important = d.important;
    c.inline_style = true;
    c.layer = -1;
    c.layer_rank = layer_rank_of(-1, d.important, true, layer_orders);
    c.spec = 0;
    c.order = UINT32_MAX;
    c.seq = seq++;
    c.decl = &d;
    out.push_back(c);
  }
}

std::shared_ptr<const ComputedStyle::CustomProps> resolve_custom_props(
    const std::vector<Candidate>& sorted,
    const std::shared_ptr<const ComputedStyle::CustomProps>& inherited_ptr,
    const std::map<std::string, PropertyRegistration, std::less<>>& registrations,
    const PropEnv* prop_env = nullptr) {
  const ComputedStyle::CustomProps* inherited = inherited_ptr.get();
  bool any_custom = false;
  for (const Candidate& c : sorted) {
    const std::string_view nm = candidate_name(c);
    if (nm.size() >= 2 && nm[0] == '-' && nm[1] == '-') {
      any_custom = true;
      break;
    }
  }
  if (!any_custom && registrations.empty()) return inherited_ptr;

  // Fast path: plain custom-property declarations whose final values match
  // what the element already inherits. Utility resets on every element take
  // this path and avoid building custom-property maps at all.
  {
    struct FastEntry {
      std::string_view name;
      std::string_view value;
      bool suppressed = false;
      bool reset = false;
    };
    thread_local std::vector<FastEntry> entries;
    thread_local std::vector<int32_t> slots;
    entries.clear();
    if (slots.size() < 256) slots.assign(256, -1);
    std::fill(slots.begin(), slots.end(), -1);
    auto hash_name = [](std::string_view s) {
      uint64_t h = 1469598103934665603ull;
      for (char c : s) {
        h ^= static_cast<unsigned char>(c);
        h *= 1099511628211ull;
      }
      return static_cast<size_t>(h);
    };
    auto contains_fn = [](std::string_view v) {
      for (size_t i = 0; i < v.size(); ++i) {
        char c0 = v[i];
        if (c0 >= 'A' && c0 <= 'Z') c0 = static_cast<char>(c0 - 'A' + 'a');
        if (c0 == 'v' && i + 3 < v.size()) {
          char c1 = v[i + 1], c2 = v[i + 2];
          if (c1 >= 'A' && c1 <= 'Z') c1 = static_cast<char>(c1 - 'A' + 'a');
          if (c2 >= 'A' && c2 <= 'Z') c2 = static_cast<char>(c2 - 'A' + 'a');
          if (c1 == 'a' && c2 == 'r' && v[i + 3] == '(') return true;
        } else if (c0 == 'a' && i + 4 < v.size()) {
          char c1 = v[i + 1], c2 = v[i + 2], c3 = v[i + 3];
          if (c1 >= 'A' && c1 <= 'Z') c1 = static_cast<char>(c1 - 'A' + 'a');
          if (c2 >= 'A' && c2 <= 'Z') c2 = static_cast<char>(c2 - 'A' + 'a');
          if (c3 >= 'A' && c3 <= 'Z') c3 = static_cast<char>(c3 - 'A' + 'a');
          if (c1 == 't' && c2 == 't' && c3 == 'r' && v[i + 4] == '(') return true;
        } else if (c0 == 'e' && i + 3 < v.size()) {
          char c1 = v[i + 1], c2 = v[i + 2];
          if (c1 >= 'A' && c1 <= 'Z') c1 = static_cast<char>(c1 - 'A' + 'a');
          if (c2 >= 'A' && c2 <= 'Z') c2 = static_cast<char>(c2 - 'A' + 'a');
          if (c1 == 'n' && c2 == 'v' && v[i + 3] == '(') return true;
        }
      }
      return false;
    };
    auto ensure_slots = [&](size_t need) {
      if (need <= slots.size()) return;
      size_t ns = slots.size();
      while (ns < need) ns *= 2;
      slots.assign(ns, -1);
      for (size_t i = 0; i < entries.size(); ++i) {
        size_t h = hash_name(entries[i].name) & (ns - 1);
        while (slots[h] != -1) h = (h + 1) & (ns - 1);
        slots[h] = static_cast<int32_t>(i);
      }
    };
    bool fast_ok = true;
    for (const Candidate& c : sorted) {
      const std::string_view nm = candidate_name(c);
      if (nm.size() < 2 || nm[0] != '-' || nm[1] != '-') continue;
      const std::string_view raw = candidate_value(c);
      const std::string_view vv = trim_sv(raw);
      const int kw = wide_keyword(vv);
      if (kw == 5 || contains_fn(vv)) {
        fast_ok = false;
        break;
      }
      ensure_slots((entries.size() + 1) * 2);
      size_t h = hash_name(nm) & (slots.size() - 1);
      size_t idx = entries.size();
      while (slots[h] != -1) {
        const int32_t eidx = slots[h];
        if (entries[static_cast<size_t>(eidx)].name == nm) {
          idx = static_cast<size_t>(eidx);
          break;
        }
        h = (h + 1) & (slots.size() - 1);
      }
      if (idx == entries.size()) {
        entries.push_back(FastEntry{nm, {}, false, false});
        slots[h] = static_cast<int32_t>(idx);
      }
      FastEntry& e = entries[idx];
      if (kw == 1 || kw == 3 || kw == 4) {  // inherit / unset / revert
        e.value = {};
        e.suppressed = false;
        e.reset = true;
      } else if (kw == 2) {  // initial: guaranteed-invalid, no inheritance
        e.value = {};
        e.suppressed = true;
        e.reset = false;
      } else if (kw == 0) {
        e.value = raw;
        e.suppressed = false;
        e.reset = false;
      }
    }
    if (fast_ok) {
      bool unchanged = true;
      for (const FastEntry& e : entries) {
        const auto rit = registrations.find(e.name);
        const PropertyRegistration* reg = rit == registrations.end() ? nullptr : &rit->second;
        const std::string* inh = inherited != nullptr ? inherited->get(e.name) : nullptr;
        if (e.reset) {
          if (reg == nullptr) continue;  // back to inherited value
          if (!reg->inherits) {
            if (reg->initial_value) {
              if (inh == nullptr || *inh != *reg->initial_value) { unchanged = false; break; }
            } else if (inh != nullptr) { unchanged = false; break; }
          } else if (inh == nullptr && reg->initial_value) {
            unchanged = false; break;
          }
          continue;
        }
        if (e.suppressed) {
          if (reg == nullptr) {
            if (inh != nullptr) { unchanged = false; break; }
          } else if (reg->initial_value) {
            if (inh == nullptr || *inh != *reg->initial_value) { unchanged = false; break; }
          } else if (inh != nullptr) {
            unchanged = false; break;
          }
          continue;
        }
        if (reg != nullptr) {
          if (!reg->initial_value || *reg->initial_value != e.value) { fast_ok = false; break; }
        }
        if (inh == nullptr || std::string_view(*inh) != e.value) { unchanged = false; break; }
      }
      if (fast_ok && unchanged) {
        for (const auto& kv : registrations) {
          const PropertyRegistration& reg = kv.second;
          const std::string* inh = inherited != nullptr ? inherited->get(reg.name) : nullptr;
          if (!reg.inherits) {
            if (reg.initial_value) {
              if (inh == nullptr || *inh != *reg.initial_value) { unchanged = false; break; }
            } else if (inh != nullptr) { unchanged = false; break; }
          } else if (inh == nullptr && reg.initial_value) {
            unchanged = false; break;
          }
        }
      }
      if (fast_ok && unchanged) return inherited_ptr;
    }
  }

  struct Entry {
    long long rank = 0;
    bool important = false;
    std::string_view value;
  };
  std::map<std::string, std::vector<Entry>> stacks;
  std::set<std::string, std::less<>> invalid;
  for (const Candidate& c : sorted) {
    const std::string_view nm = candidate_name(c);
    if (nm.size() < 2 || nm[0] != '-' || nm[1] != '-') continue;
    std::string key(nm);
    const std::string_view vv = trim_sv(candidate_value(c));
    const int kw = wide_keyword(vv);
    if (kw == 2) {  // initial: guaranteed-invalid, suppresses inheritance
      stacks[key].clear();
      invalid.insert(key);
      continue;
    }
    if (kw == 1 || kw == 3 || kw == 4) {  // inherit / unset / revert
      stacks[key].clear();
      invalid.erase(key);
      continue;
    }
    if (kw == 5) {  // revert-layer
      auto& stack = stacks[key];
      while (!stack.empty() && stack.back().important == c.important && stack.back().rank >= c.layer_rank) {
        stack.pop_back();
      }
      if (stack.empty()) invalid.erase(key);
      continue;
    }
    if (kw != 0) continue;
    invalid.erase(key);
    stacks[key].push_back(Entry{c.layer_rank, c.important, candidate_value(c)});
  }
  std::map<std::string, std::string_view, std::less<>> own;
  for (const auto& kv : stacks) {
    if (!kv.second.empty()) own.emplace(kv.first, kv.second.back().value);
  }
  auto base_lookup = [&](std::string_view name, std::string& out) -> bool {
    const bool suppressed = invalid.find(name) != invalid.end();
    const auto reg = registrations.find(name);
    if (reg != registrations.end()) {
      if (!reg->second.inherits) {
        if (reg->second.initial_value) {
          out = *reg->second.initial_value;
          return true;
        }
        return false;
      }
      const bool missing = suppressed || inherited == nullptr || inherited->get(name) == nullptr;
      if (reg->second.initial_value && missing) {
        out = *reg->second.initial_value;
        return true;
      }
    }
    if (!suppressed && inherited != nullptr) {
      if (const std::string* v = inherited->get(name)) {
        out = *v;
        return true;
      }
    }
    return false;
  };
  std::map<std::string, std::string, std::less<>> own_res;
  std::vector<std::string_view> visiting;
  std::function<bool(std::string_view, std::string&)> resolve_one = [&](std::string_view name,
                                                                        std::string& out) -> bool {
    const auto cit = own_res.find(name);
    if (cit != own_res.end()) {
      out = cit->second;
      return true;
    }
    const auto it = own.find(name);
    if (it == own.end()) return base_lookup(name, out);
    for (const std::string_view v : visiting) {
      if (v == name) return false;
    }
    visiting.push_back(name);
    std::string tmp;
    auto resolver = [&](std::string_view ref, std::string& repl) -> bool {
      return resolve_one(ref, repl);
    };
    bool ok = substitute_vars(it->second, resolver, tmp);
    if (ok && prop_env != nullptr && prop_env->element != nullptr) {
      std::string substituted;
      if (!substitute_attr_env(tmp, *prop_env, substituted, true)) ok = false;
      else tmp = std::move(substituted);
    }
    visiting.pop_back();
    if (!ok) return false;
    own_res.emplace(std::string(name), tmp);
    out = tmp;
    return true;
  };
  bool changed = false;
  for (const auto& reg : registrations) {
    std::string expected, actual;
    const bool has_expected = base_lookup(reg.first, expected);
    const std::string* inh = inherited != nullptr ? inherited->get(reg.first) : nullptr;
    if (!has_expected) {
      if (inh != nullptr) changed = true;
    } else if (inh == nullptr || *inh != expected) {
      changed = true;
    }
  }
  std::vector<std::pair<std::string, std::string>> applied;
  std::vector<std::string> erased_own;
  applied.reserve(own.size());
  for (const auto& kv : own) {
    std::string value;
    bool ok = resolve_one(kv.first, value);
    if (ok) {
      const auto reg = registrations.find(kv.first);
      if (reg != registrations.end() && !property_value_accepts_syntax(reg->second.syntax, value)) {
        if (reg->second.initial_value) value = *reg->second.initial_value;
        else ok = false;
      }
    }
    std::string base_value;
    const bool has_base = base_lookup(kv.first, base_value);
    if (ok) {
      if (!has_base || base_value != value) changed = true;
      applied.emplace_back(kv.first, std::move(value));
    } else {
      if (has_base) changed = true;
      erased_own.push_back(kv.first);
    }
  }
  for (const auto& key : invalid) {
    std::string expected;
    const bool has_expected = base_lookup(key, expected);
    const std::string* inh = inherited != nullptr ? inherited->get(key) : nullptr;
    if (has_expected != (inh != nullptr) || (has_expected && expected != *inh)) changed = true;
  }
  if (!changed) return inherited_ptr;
  auto out = std::make_shared<ComputedStyle::CustomProps>();
  out->parent = inherited_ptr;
  auto effective = [&](std::string_view name) -> const std::string* {
    const auto pit = out->changes.find(name);
    if (pit != out->changes.end()) return pit->second ? &*pit->second : nullptr;
    return inherited != nullptr ? inherited->get(name) : nullptr;
  };
  auto set_change = [&](std::string_view name, std::optional<std::string> val) {
    const std::string* cur = effective(name);
    if ((cur == nullptr && !val) || (cur != nullptr && val && *cur == *val)) return;
    out->changes[std::string(name)] = std::move(val);
  };
  for (const std::string& key : invalid) set_change(key, std::nullopt);
  for (const auto& reg : registrations) {
    if (!reg.second.inherits) {
      set_change(reg.first, reg.second.initial_value ? std::optional<std::string>(*reg.second.initial_value) : std::nullopt);
    } else if (reg.second.initial_value && effective(reg.first) == nullptr) {
      set_change(reg.first, *reg.second.initial_value);
    }
  }
  for (const std::string& key : erased_own) set_change(key, std::nullopt);
  for (const auto& kv : applied) set_change(kv.first, kv.second);
  return out;
}

}  // namespace

int StyleSheet::intern_layer(const std::string& name) {
  const auto it = layer_ids_.find(name);
  if (it != layer_ids_.end()) return it->second;
  const int id = static_cast<int>(layer_names_.size());
  layer_names_.push_back(name);
  layer_ids_[name] = id;
  return id;
}

bool StyleSheet::register_property(PropertyRegistration registration) {
  if (registration.name.size() < 3 || registration.name[0] != '-' || registration.name[1] != '-') return false;
  if (registration.syntax.empty()) return false;
  registration.name = detail::lower_str(registration.name);
  property_registrations_[registration.name] = std::move(registration);
  return true;
}

int StyleSheet::anonymous_layer() {
  const std::string name = "\x01anon" + std::to_string(anonymous_layers_++);
  return intern_layer(name);
}

namespace {

struct IndexKey {
  SimpleSelector::Kind kind = SimpleSelector::Kind::Universal;
  std::string_view name;
};

// Finds key(s) that an element must match for this compound to match.
// Returns false when no safe key can be derived (the caller falls back to the
// universal bucket). For :is()/:where() every alternative must yield a key so
// the rule can be indexed under all alternatives.
bool compound_index_keys(const CompoundSelector& comp, std::vector<IndexKey>& out, int depth) {
  if (depth > 8) return false;
  bool direct = false;
  for (const SimpleSelector& part : comp.parts) {
    if (part.kind == SimpleSelector::Kind::Id || part.kind == SimpleSelector::Kind::Class ||
        part.kind == SimpleSelector::Kind::Tag) {
      out.push_back(IndexKey{part.kind, part.name});
      direct = true;
    } else if (part.kind == SimpleSelector::Kind::Attr) {
      out.push_back(IndexKey{SimpleSelector::Kind::Attr, part.name});
      direct = true;
    }
  }
  if (direct) return true;
  bool expanded = false;
  for (const SimpleSelector& part : comp.parts) {
    if (part.kind != SimpleSelector::Kind::PseudoClass) continue;
    if (part.pseudo != PseudoClassKind::Is && part.pseudo != PseudoClassKind::Where) continue;
    if (part.list_arg == nullptr || part.list_arg->selectors.empty()) return false;
    expanded = true;
    for (const ComplexSelector& branch : part.list_arg->selectors) {
      if (branch.compounds.empty()) return false;
      if (!compound_index_keys(branch.compounds.back(), out, depth + 1)) return false;
    }
  }
  return expanded;
}

}  // namespace

void StyleSheet::rebuild_rule_index() const {
  id_index_.clear();
  class_index_.clear();
  tag_index_.clear();
  attr_index_.clear();
  other_index_.clear();
  pseudo_mask_ = 0;
  live_state_pseudo_ = 0;
  has_container_queries_ = false;
  auto live_bit = [](PseudoClassKind k) -> unsigned {
    if (k == PseudoClassKind::Checked || k == PseudoClassKind::Indeterminate) return 1u;
    if (k == PseudoClassKind::PlaceholderShown || k == PseudoClassKind::Valid || k == PseudoClassKind::Invalid ||
        k == PseudoClassKind::InRange || k == PseudoClassKind::OutOfRange)
      return 2u;
    if (k == PseudoClassKind::FocusWithin) return 4u;
    return 0u;
  };
  std::function<void(const SelectorList&)> scan_list;
  scan_list = [&](const SelectorList& list) {
    for (const ComplexSelector& sel : list.selectors) {
      for (const CompoundSelector& comp : sel.compounds) {
        for (const SimpleSelector& part : comp.parts) {
          if (part.kind == SimpleSelector::Kind::PseudoClass) live_state_pseudo_ |= live_bit(part.pseudo);
          if (part.list_arg != nullptr) scan_list(*part.list_arg);
        }
      }
    }
  };

  // Helper: gather id/class tokens of compounds that must be ancestors (or
  // the element itself) for the selector to match.
  auto eligible = [](const ComplexSelector& sel, std::vector<const SimpleSelector*>& ids,
                     std::vector<const SimpleSelector*>& classes, const SimpleSelector*& tag) {
    ids.clear();
    classes.clear();
    tag = nullptr;
    if (sel.compounds.empty()) return;
    ptrdiff_t ci = static_cast<ptrdiff_t>(sel.compounds.size()) - 1;
    for (;;) {
      for (const SimpleSelector& part : sel.compounds[static_cast<size_t>(ci)].parts) {
        if (part.kind == SimpleSelector::Kind::Id) ids.push_back(&part);
        else if (part.kind == SimpleSelector::Kind::Class) classes.push_back(&part);
      }
      if (ci <= 0) break;
      const char comb = static_cast<size_t>(ci - 1) < sel.combinators.size()
                            ? sel.combinators[static_cast<size_t>(ci - 1)]
                            : ' ';
      if (comb != ' ' && comb != '>') break;
      --ci;
    }
    for (const SimpleSelector& part : sel.compounds.back().parts) {
      if (part.kind == SimpleSelector::Kind::Tag) {
        tag = &part;
        break;
      }
    }
  };

  // First pass: count how many selectors would share each candidate bucket.
  std::unordered_map<std::string_view, uint32_t, RuleIndexHash, RuleIndexEq> id_freq;
  std::unordered_map<std::string_view, uint32_t, RuleIndexHash, RuleIndexEq> class_freq;
  std::vector<const SimpleSelector*> ids;
  std::vector<const SimpleSelector*> classes;
  const SimpleSelector* tag = nullptr;
  for (size_t ri = 0; ri < rules_.size(); ++ri) {
    const StyleRule& rule = rules_[ri];
    if (rule.starting_style) continue;
    if (!rule.container_queries.empty()) has_container_queries_ = true;
    const unsigned pe = static_cast<unsigned>(rule.pseudo);
    if (pe < 32) pseudo_mask_ |= (1u << pe);
    for (const ComplexSelector& sel : rule.selectors) {
      for (const CompoundSelector& comp : sel.compounds) {
        for (const SimpleSelector& part : comp.parts) {
          if (part.kind == SimpleSelector::Kind::PseudoClass) live_state_pseudo_ |= live_bit(part.pseudo);
          if (part.list_arg != nullptr) scan_list(*part.list_arg);
        }
      }
      eligible(sel, ids, classes, tag);
      for (const SimpleSelector* p : ids) ++id_freq[p->name];
      for (size_t a = 0; a < classes.size(); ++a) {
        bool dup = false;
        for (size_t b = 0; b < a; ++b) {
          if (classes[b]->name == classes[a]->name) {
            dup = true;
            break;
          }
        }
        if (!dup) ++class_freq[classes[a]->name];
      }
    }
  }

  // Second pass: put every selector into its smallest matching bucket.
  for (size_t ri = 0; ri < rules_.size(); ++ri) {
    const StyleRule& rule = rules_[ri];
    if (rule.starting_style) continue;
    for (size_t si = 0; si < rule.selectors.size(); ++si) {
      const ComplexSelector& sel = rule.selectors[si];
      RuleIndexEntry entry{static_cast<uint32_t>(ri), static_cast<uint32_t>(si)};
      eligible(sel, ids, classes, tag);
      const SimpleSelector* best = nullptr;
      uint32_t best_freq = UINT32_MAX;
      for (const SimpleSelector* p : ids) {
        const auto it = id_freq.find(p->name);
        const uint32_t f = it == id_freq.end() ? UINT32_MAX : it->second;
        if (f < best_freq) {
          best_freq = f;
          best = p;
        }
      }
      for (const SimpleSelector* p : classes) {
        const auto it = class_freq.find(p->name);
        const uint32_t f = it == class_freq.end() ? UINT32_MAX : it->second;
        if (f < best_freq) {
          best_freq = f;
          best = p;
        }
      }
      auto add_key = [&](IndexKey key) {
        if (key.kind == SimpleSelector::Kind::Id) id_index_[std::string(key.name)].push_back(entry);
        else if (key.kind == SimpleSelector::Kind::Class) class_index_[std::string(key.name)].push_back(entry);
        else if (key.kind == SimpleSelector::Kind::Tag) tag_index_[std::string(key.name)].push_back(entry);
        else if (key.kind == SimpleSelector::Kind::Attr) attr_index_[std::string(key.name)].push_back(entry);
      };
      if (best != nullptr && best->kind == SimpleSelector::Kind::Id) {
        id_index_[best->name].push_back(entry);
      } else if (best != nullptr) {
        class_index_[best->name].push_back(entry);
      } else if (tag != nullptr) {
        tag_index_[tag->name].push_back(entry);
      } else {
        std::vector<IndexKey> keys;
        const CompoundSelector& rightmost = sel.compounds.back();
        if (compound_index_keys(rightmost, keys, 0)) {
          for (size_t k = 0; k < keys.size(); ++k) {
            bool dup = false;
            for (size_t q = 0; q < k; ++q) {
              if (keys[q].kind == keys[k].kind && keys[q].name == keys[k].name) {
                dup = true;
                break;
              }
            }
            if (!dup) add_key(keys[k]);
          }
        } else {
          bool have_attr = false;
          for (const SimpleSelector& part : rightmost.parts) {
            if (part.kind == SimpleSelector::Kind::Attr) {
              add_key(IndexKey{SimpleSelector::Kind::Attr, part.name});
              have_attr = true;
              break;
            }
          }
          if (!have_attr) other_index_.push_back(entry);
        }
      }
    }
  }
  indexed_rules_ = rules_.size();
}

bool StyleSheet::has_pseudo_rules(PseudoElement target) const {
  ensure_rule_index();
  const unsigned pe = static_cast<unsigned>(target);
  return pe < 32 && (pseudo_mask_ & (1u << pe)) != 0;
}

void StyleSheet::matching_rules(const Node& element, const MatchState& state, PseudoElement target,
                                std::vector<std::pair<uint32_t, uint32_t>>& out, const CascadeContext* ctx) const {
  out.clear();
  ensure_rule_index();
  auto consider = [&](const std::vector<RuleIndexEntry>& entries) {
    for (const RuleIndexEntry& entry : entries) {
      if (entry.rule >= rules_.size()) continue;
      const StyleRule& rule = rules_[entry.rule];
      if (rule.starting_style || rule.pseudo != target || entry.sel >= rule.selectors.size()) continue;
      if (!rule.container_queries.empty() && ctx != nullptr) {
        bool cq_ok = true;
        for (const std::string& q : rule.container_queries) {
          if (!detail::container_query_matches(q, *ctx)) {
            cq_ok = false;
            break;
          }
        }
        if (!cq_ok) continue;
      }
      const Node* scope_root = nullptr;
      if (rule.scope_start) {
        for (const Node* n = &element; n != nullptr; n = n->parent) {
          bool root_match = false;
          for (const ComplexSelector& ss : rule.scope_start->selectors) if (matches_complex(ss, *n, state, n)) { root_match = true; break; }
          if (root_match) { scope_root = n; break; }
        }
        if (scope_root == nullptr) continue;
        if (rule.scope_end) {
          bool cut = false;
          for (const Node* n = &element; n != nullptr; n = n->parent) {
            if (n != scope_root) for (const ComplexSelector& ss : rule.scope_end->selectors) if (matches_complex(ss, *n, state, scope_root)) { cut = true; break; }
            if (cut || n == scope_root) break;
          }
          if (cut) continue;
        }
        if (rule.outer_scope_start) {
          const Node* outer_root = nullptr;
          for (const Node* n = scope_root; n != nullptr; n = n->parent) {
            bool root_match = false;
            for (const ComplexSelector& ss : rule.outer_scope_start->selectors) {
              if (matches_complex(ss, *n, state, n)) { root_match = true; break; }
            }
            if (root_match) { outer_root = n; break; }
          }
          if (outer_root == nullptr) continue;
          if (rule.outer_scope_end) {
            bool cut = false;
            for (const Node* n = &element; n != nullptr; n = n->parent) {
              if (n != outer_root) for (const ComplexSelector& ss : rule.outer_scope_end->selectors) {
                if (matches_complex(ss, *n, state, outer_root)) { cut = true; break; }
              }
              if (cut || n == outer_root) break;
            }
            if (cut) continue;
          }
        }
      }
      if (!matches_complex(rule.selectors[entry.sel], element, state, scope_root)) continue;
      const uint32_t sp = entry.sel < rule.specificity.size() ? rule.specificity[entry.sel] : 0;
      bool seen = false;
      for (auto& hit : out) {
        if (hit.first == entry.rule) {
          if (sp > hit.second) hit.second = sp;
          seen = true;
          break;
        }
      }
      if (!seen) out.emplace_back(entry.rule, sp);
    }
  };
  consider(other_index_);
  if (!id_index_.empty() || !class_index_.empty()) {
    std::array<std::string_view, 64> seen_ids;
    std::array<std::string_view, 64> seen_classes;
    size_t n_ids = 0;
    size_t n_classes = 0;
    auto use_id = [&](std::string_view id) {
      if (id.empty()) return;
      for (size_t s = 0; s < n_ids; ++s) {
        if (seen_ids[s] == id) return;
      }
      if (n_ids < seen_ids.size()) seen_ids[n_ids++] = id;
      const auto it = id_index_.find(id);
      if (it != id_index_.end()) consider(it->second);
    };
    auto use_classes = [&](std::string_view cls) {
      size_t i = 0;
      while (i < cls.size()) {
        while (i < cls.size() && is_ws(cls[i])) ++i;
        const size_t start = i;
        while (i < cls.size() && !is_ws(cls[i])) ++i;
        if (i == start) continue;
        const std::string_view tok = cls.substr(start, i - start);
        bool seen = false;
        for (size_t s = 0; s < n_classes; ++s) {
          if (seen_classes[s] == tok) {
            seen = true;
            break;
          }
        }
        if (seen) continue;
        if (n_classes < seen_classes.size()) seen_classes[n_classes++] = tok;
        const auto it = class_index_.find(tok);
        if (it != class_index_.end()) consider(it->second);
      }
    };
    for (const Node* p = &element; p != nullptr; p = p->parent) {
      if (!p->is_element()) continue;
      if (const std::string* id = p->attr("id")) use_id(*id);
      if (const std::string* cls = p->attr("class")) use_classes(*cls);
    }
  }
  if (!tag_index_.empty()) {
    const auto it = tag_index_.find(std::string_view(element.name));
    if (it != tag_index_.end()) consider(it->second);
  }
  if (!attr_index_.empty()) {
    for (const Attr& a : element.attrs) {
      const auto it = attr_index_.find(a.name);
      if (it != attr_index_.end()) consider(it->second);
    }
  }
  if (out.size() > 1) {
    std::stable_sort(out.begin(), out.end(), [&](const std::pair<uint32_t, uint32_t>& a,
                                                 const std::pair<uint32_t, uint32_t>& b) {
      const uint32_t oa = rules_[a.first].order;
      const uint32_t ob = rules_[b.first].order;
      if (oa != ob) return oa < ob;
      return a.first < b.first;
    });
  }
}

void StyleSheet::apply(const Node& element, ComputedStyle& st) const {
  CascadeContext ctx;
  ctx.parent = nullptr;
  ctx.state = nullptr;
  ctx.percent_base_cols = 80;
  ctx.percent_base_rows = 24;
  ctx.viewport_cols = 80;
  ctx.viewport_rows = 24;
  apply_cascade(element, st, ctx, std::string_view());
}

void StyleSheet::apply_cascade(const Node& element, ComputedStyle& st, const CascadeContext& ctx,
                               std::string_view inline_style,
                               const std::vector<std::pair<uint32_t, uint32_t>>* prematched) const {
  if (rules_.empty() && inline_style.empty()) return;
  const MatchState empty_state;
  const MatchState& state = ctx.state != nullptr ? *ctx.state : empty_state;

  std::vector<Candidate> cands;
  uint32_t seq = 0;
  if (!rules_.empty()) {
    std::vector<std::pair<uint32_t, uint32_t>> local_matched;
    const std::vector<std::pair<uint32_t, uint32_t>>* matched = prematched;
    if (matched == nullptr || has_container_queries()) {
      matching_rules(element, state, PseudoElement::None, local_matched, &ctx);
      matched = &local_matched;
    }
    collect_rule_candidates(rules_, *matched, PseudoElement::None, layer_order_, element, state, cands, seq);
  }
  std::vector<Declaration> inline_decls;
  if (!inline_style.empty()) {
    inline_decls = parse_declaration_list(inline_style);
    collect_inline_candidates(inline_decls, layer_order_, cands, seq);
  }
  if (cands.empty()) return;
  std::sort(cands.begin(), cands.end(), candidate_less);

  const ComputedStyle* parent_style = ctx.parent != nullptr ? ctx.parent : &st;
  PropEnv env;
  env.element = &element;
  env.parent = parent_style;
  env.percent_cols = ctx.percent_base_cols;
  env.percent_rows = ctx.percent_base_rows;
  env.prefers_dark = ctx.prefers_dark;
  env.viewport_w_px = std::max(1, ctx.viewport_cols) * 8;
  env.viewport_h_px = std::max(1, ctx.viewport_rows) * 16;
  detail::resolve_container_units(ctx, env.viewport_w_px, env.viewport_h_px,
                                  env.container_w_px, env.container_h_px);
  int root_px = parent_style->root_font_size_px > 0 ? parent_style->root_font_size_px : ctx.root_font_size_px;
  if (ctx.root_font_size_px != 16) root_px = ctx.root_font_size_px;
  env.root_font_px = std::max(1, root_px);

  auto resolved_custom = resolve_custom_props(cands, parent_style->custom_props, property_registrations_, &env);

  // Most declarations never read the pre-cascade style. Only `revert`,
  // `revert-layer`, and inherit/unset without a parent do. Copying the style
  // for every element was expensive, so detect those cases, including
  // keywords produced by var() or attr() substitution.
  const auto may_revert = [&](const Candidate& c) {
    const std::string_view raw = candidate_value(c);
    const int kw = wide_keyword(raw);
    if (kw == 4 || kw == 5) return true;
    const bool has_var = raw.find("var(") != std::string_view::npos || raw.find("VAR(") != std::string_view::npos;
    const bool has_attr = raw.find("attr(") != std::string_view::npos || raw.find("ATTR(") != std::string_view::npos;
    if (has_attr) return true;
    if (!has_var) return false;
    static const ComputedStyle::CustomProps kEmptyCustom;
    std::string expanded;
    const auto* custom = resolved_custom.get();
    if (!expand_vars(raw, custom != nullptr ? *custom : kEmptyCustom, expanded)) return false;
    const std::string_view ev = trim_sv(expanded);
    const int ekw = wide_keyword(ev);
    if (ekw == 4 || ekw == 5) return true;
    return ev.find("attr(") != std::string_view::npos || ev.find("ATTR(") != std::string_view::npos;
  };
  bool needs_base = ctx.parent == nullptr;
  if (!needs_base) {
    for (const Candidate& c : cands) {
      const std::string_view nm = candidate_name(c);
      if (nm.size() >= 2 && nm[0] == '-' && nm[1] == '-') continue;
      if (may_revert(c)) {
        needs_base = true;
        break;
      }
    }
  }
  std::optional<ComputedStyle> base_storage;
  const ComputedStyle* base_ptr = &st;
  if (needs_base) {
    base_storage = st;
    base_ptr = &*base_storage;
    if (ctx.parent == nullptr) {
      parent_style = base_ptr;
      env.parent = parent_style;
    }
  }
  const ComputedStyle& base = *base_ptr;
  st.custom_props = std::move(resolved_custom);
  const ComputedStyle::CustomProps* custom_props = st.custom_props.get();
  env.custom_props = custom_props;
  for (const Candidate& c : cands) {
    const std::string_view nm = candidate_name(c);
    if (nm.size() >= 2 && nm[0] == '-' && nm[1] == '-') continue;
    const std::string_view val = candidate_value(c);
    if (wide_keyword(val) == 5) {
      const ComputedStyle rb =
          revert_layer_style(cands, c, layer_order_, env, base, parent_style, custom_props, 0);
      copy_declared_props(st, rb, nm, env, st);
    } else {
      apply_declaration(st, nm, val, env, base, parent_style, custom_props);
    }
  }
  if (element.parent != nullptr && element.parent->type == NodeType::Document) st.root_font_size_px = std::max(1, st.font_size_px);
  else st.root_font_size_px = std::max(1, root_px);
  recompute_font_metrics(st);
  recompute_indent(st);
}

void StyleSheet::apply_pseudo(const Node& element, ComputedStyle& st, PseudoElement pe,
                              const CascadeContext& ctx,
                              const std::vector<std::pair<uint32_t, uint32_t>>* prematched) const {
  if (rules_.empty()) return;
  const MatchState empty_state;
  const MatchState& state = ctx.state != nullptr ? *ctx.state : empty_state;
  std::vector<std::pair<uint32_t, uint32_t>> local_matched;
  const std::vector<std::pair<uint32_t, uint32_t>>* matched = prematched;
  if (matched == nullptr || has_container_queries()) {
    matching_rules(element, state, pe, local_matched, &ctx);
    matched = &local_matched;
  }
  if (matched->empty()) return;
  const ComputedStyle base = st;

  PropEnv env;
  env.element = &element;
  env.parent = &base;
  env.percent_cols = ctx.percent_base_cols;
  env.percent_rows = ctx.percent_base_rows;
  env.prefers_dark = ctx.prefers_dark;
  env.viewport_w_px = std::max(1, ctx.viewport_cols) * 8;
  env.viewport_h_px = std::max(1, ctx.viewport_rows) * 16;
  detail::resolve_container_units(ctx, env.viewport_w_px, env.viewport_h_px,
                                  env.container_w_px, env.container_h_px);
  int root_px = base.root_font_size_px > 0 ? base.root_font_size_px : ctx.root_font_size_px;
  if (ctx.root_font_size_px != 16) root_px = ctx.root_font_size_px;
  env.root_font_px = std::max(1, root_px);

  std::vector<Candidate> cands;
  uint32_t seq = 0;
  collect_rule_candidates(rules_, *matched, pe, layer_order_, element, state, cands, seq);
  std::sort(cands.begin(), cands.end(), candidate_less);
  bool pseudo_custom = false;
  for (const Candidate& c : cands) {
    const std::string_view cn = candidate_name(c);
    if (cn.size() >= 2 && cn[0] == '-' && cn[1] == '-') {
      pseudo_custom = true;
      break;
    }
  }
  if (pseudo_custom) {
    st.custom_props = resolve_custom_props(cands, base.custom_props, property_registrations_, &env);
  }
  const ComputedStyle::CustomProps* custom_props = st.custom_props.get();
  env.custom_props = custom_props;
  for (const Candidate& c : cands) {
    const std::string_view nm = candidate_name(c);
    if (nm.size() >= 2 && nm[0] == '-' && nm[1] == '-') continue;
    const std::string_view val = candidate_value(c);
    if (wide_keyword(val) == 5) {
      const ComputedStyle rb =
          revert_layer_style(cands, c, layer_order_, env, base, &base, custom_props, 0);
      copy_declared_props(st, rb, nm, env, st);
    } else {
      apply_declaration(st, nm, val, env, base, &base, custom_props);
    }
  }
  st.root_font_size_px = std::max(1, root_px);
  recompute_font_metrics(st);
  recompute_indent(st);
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
  recompute_font_metrics(st);
  return st;
}

namespace detail {

bool parse_css_symbol_token(std::string_view tok, bool allow_ident, std::string& out) {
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
  if (!allow_ident) return false;
  size_t i = 0;
  if (!read_css_ident(tok, i, out)) return false;
  return i == tok.size();
}

bool parse_css_counter_symbol(std::string_view tok, bool allow_ident, CounterSymbol& out) {
  tok = trim_sv(tok);
  out = CounterSymbol{};
  if (tok.empty()) return false;
  if (tok.size() >= 5 && ieq(tok.substr(0, 4), "url(")) {
    bool is_none = false;
    std::string url;
    if (!parse_css_url_or_none(tok, is_none, url) || is_none) return false;
    out = CounterSymbol::image(std::move(url));
    return true;
  }
  std::string text;
  if (!parse_css_symbol_token(tok, allow_ident, text)) return false;
  out = CounterSymbol(std::move(text));
  return true;
}


namespace {

bool content_skip_ws(std::string_view v, size_t& i) {
  while (i < v.size() && is_ws(v[i])) ++i;
  return i < v.size();
}

bool content_parse_string_at(std::string_view v, size_t& i, std::string& out) {
  if (i >= v.size() || (v[i] != '"' && v[i] != '\'')) return false;
  const char q = v[i];
  size_t j = i + 1;
  bool closed = false;
  while (j < v.size()) {
    const char c = v[j];
    if (c == '\\') {
      if (j + 1 >= v.size()) return false;
      j += 2;
      continue;
    }
    if (c == q) {
      ++j;
      closed = true;
      break;
    }
    if (c == '\n' || c == '\r' || c == '\f') return false;
    ++j;
  }
  if (!closed) return false;
  if (!parse_css_symbol_token(v.substr(i, j - i), false, out)) return false;
  i = j;
  return true;
}

bool content_read_paren(std::string_view v, size_t& i, std::string& arg) {
  if (i >= v.size() || v[i] != '(') return false;
  size_t j = i + 1;
  int depth = 1;
  char q = 0;
  while (j < v.size()) {
    const char c = v[j];
    if (q != 0) {
      if (c == '\\') {
        if (j + 1 >= v.size()) return false;
        j += 2;
        continue;
      }
      if (c == q) q = 0;
      ++j;
      continue;
    }
    if (c == '"' || c == '\'') q = c;
    else if (c == '(') ++depth;
    else if (c == ')') {
      --depth;
      if (depth == 0) {
        arg.assign(v.substr(i + 1, j - i - 1));
        i = j + 1;
        return true;
      }
    }
    ++j;
  }
  return false;
}

bool content_valid_ident(std::string_view raw, std::string& out) {
  raw = trim_sv(raw);
  if (raw.empty()) return false;
  size_t i = 0;
  if (!read_css_ident(raw, i, out) || i != raw.size()) return false;
  return wide_keyword(raw) == 0;
}

bool content_valid_counter_style(std::string_view raw, std::string& out) {
  raw = trim_sv(raw);
  if (raw.empty()) return false;
  const std::string lo = lower_str(raw);
  if (lo.rfind("symbols(", 0) == 0) {
    if (!parse_symbols_counter_style(raw)) return false;
    out = std::string(raw);
    return true;
  }
  return content_valid_ident(raw, out);
}

bool content_parse_string_arg(std::string_view raw, std::string& out) {
  raw = trim_sv(raw);
  if (raw.empty()) return false;
  return parse_css_symbol_token(raw, false, out);
}

bool content_parse_url_arg(std::string_view raw, std::string& out) {
  raw = trim_sv(raw);
  if (raw.empty()) return false;
  const std::string lo = lower_str(raw);
  if (lo.rfind("url(", 0) == 0 && raw.back() == ')') {
    const std::string inner(trim_sv(raw.substr(4, raw.size() - 5)));
    if (inner.empty()) return false;
    if (inner.front() == '"' || inner.front() == '\'') {
      std::string decoded;
      if (!parse_css_symbol_token(inner, false, decoded) || decoded.empty()) return false;
      out = std::move(decoded);
      return true;
    }
    for (char c : inner) {
      if (is_ws(c) || c == '(' || c == ')' || c == '"' || c == '\'') return false;
    }
    out = inner;
    return !out.empty();
  }
  if (raw.front() == '"' || raw.front() == '\'') {
    if (!content_parse_string_arg(raw, out) || out.empty()) return false;
    return true;
  }
  if (raw.front() == '#') {
    for (char c : raw) {
      if (is_ws(c)) return false;
    }
    out = std::string(raw);
    return true;
  }
  return false;
}

bool parse_content_items_impl(std::string_view v, std::vector<ContentItem>& out, bool allow_content_fn) {
  out.clear();
  size_t i = 0;
  while (true) {
    content_skip_ws(v, i);
    if (i >= v.size()) break;
    const char c = v[i];
    if (c == '"' || c == '\'') {
      ContentItem it;
      it.kind = ContentItemKind::String;
      if (!content_parse_string_at(v, i, it.value)) return false;
      out.push_back(std::move(it));
      continue;
    }
    if (c == '/') return false;
    std::string ident;
    if (!read_css_ident(v, i, ident)) return false;
    const std::string lo = lower_str(ident);
    if (i < v.size() && v[i] == '(') {
      std::string arg;
      if (!content_read_paren(v, i, arg)) return false;
      const auto parts = split_top_level(arg, ',');
      ContentItem it;
      if (lo == "url") {
        const std::string_view raw = trim_sv(arg);
        if (raw.empty()) return false;
        std::string url;
        if (raw.front() == '"' || raw.front() == '\'') {
          if (!parse_css_symbol_token(raw, false, url) || url.empty()) return false;
        } else {
          for (char ch : raw) {
            if (is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' ||
                static_cast<unsigned char>(ch) < 0x20)
              return false;
          }
          url = std::string(raw);
        }
        it.kind = ContentItemKind::Url;
        it.value = std::move(url);
      } else if (lo == "attr") {
        ContentAttrRef ref;
        if (!parse_attr_ref(arg, ref)) return false;
        it.kind = ContentItemKind::Attr;
        it.value = std::move(ref.name);
        it.attr_kind = ref.kind;
        it.has_fallback = ref.has_fallback;
        it.fallback = std::move(ref.fallback);
      } else if (lo == "counter") {
        if (parts.size() < 1 || parts.size() > 2) return false;
        std::string cname;
        if (!content_valid_ident(parts[0], cname)) return false;
        std::string style;
        if (parts.size() == 2 && !content_valid_counter_style(parts[1], style)) return false;
        it.kind = ContentItemKind::Counter;
        it.value = std::move(cname);
        it.style = std::move(style);
      } else if (lo == "counters") {
        if (parts.size() < 2 || parts.size() > 3) return false;
        std::string cname, sep;
        if (!content_valid_ident(parts[0], cname)) return false;
        if (!content_parse_string_arg(parts[1], sep)) return false;
        std::string style;
        if (parts.size() == 3 && !content_valid_counter_style(parts[2], style)) return false;
        it.kind = ContentItemKind::Counters;
        it.value = std::move(cname);
        it.separator = std::move(sep);
        it.style = std::move(style);
      } else if (lo == "target-counter") {
        if (parts.size() < 2 || parts.size() > 3) return false;
        std::string url, cname, style;
        if (!content_parse_url_arg(parts[0], url)) return false;
        if (!content_valid_ident(parts[1], cname)) return false;
        if (parts.size() == 3 && !content_valid_counter_style(parts[2], style)) return false;
        it.kind = ContentItemKind::TargetCounter;
        it.value = std::move(url);
        it.separator = std::move(cname);
        it.style = std::move(style);
      } else if (lo == "target-counters") {
        if (parts.size() < 3 || parts.size() > 4) return false;
        std::string url, cname, sep, style;
        if (!content_parse_url_arg(parts[0], url)) return false;
        if (!content_valid_ident(parts[1], cname)) return false;
        if (!content_parse_string_arg(parts[2], sep)) return false;
        if (parts.size() == 4 && !content_valid_counter_style(parts[3], style)) return false;
        it.kind = ContentItemKind::TargetCounters;
        it.value = std::move(url);
        it.separator = std::move(sep);
        it.style = std::move(style);
        it.mode = std::move(cname);
      } else if (lo == "leader") {
        if (parts.size() != 1) return false;
        const std::string_view a = trim_sv(parts[0]);
        if (a.empty()) return false;
        const std::string alo = lower_str(a);
        std::string pattern;
        if (alo == "dotted") pattern = ". ";
        else if (alo == "solid") pattern = "_";
        else if (alo == "space") pattern = " ";
        else if (!content_parse_string_arg(a, pattern) || pattern.empty()) return false;
        it.kind = ContentItemKind::Leader;
        it.value = std::move(pattern);
      } else if (lo == "string") {
        if (parts.size() < 1 || parts.size() > 2) return false;
        std::string name;
        if (!content_valid_ident(parts[0], name)) return false;
        std::string mode = "first";
        if (parts.size() == 2) {
          mode = lower_str(trim_sv(parts[1]));
          if (mode != "first" && mode != "start" && mode != "last" && mode != "first-except") return false;
        }
        it.kind = ContentItemKind::StringRef;
        it.value = std::move(name);
        it.mode = std::move(mode);
      } else if (lo == "content") {
        if (!allow_content_fn || !trim_sv(arg).empty()) return false;
        it.kind = ContentItemKind::ContentText;
      } else {
        return false;
      }
      out.push_back(std::move(it));
      continue;
    }
    ContentItem it;
    if (lo == "open-quote") it.kind = ContentItemKind::OpenQuote;
    else if (lo == "close-quote") it.kind = ContentItemKind::CloseQuote;
    else if (lo == "no-open-quote") it.kind = ContentItemKind::NoOpenQuote;
    else if (lo == "no-close-quote") it.kind = ContentItemKind::NoCloseQuote;
    else return false;
    out.push_back(std::move(it));
  }
  return !out.empty();
}

}  // namespace

bool parse_content_list(std::string_view value, std::vector<ContentItem>& out) {
  return parse_content_items_impl(trim_sv(value), out, false);
}

bool parse_content_value(std::string_view value, std::vector<ContentItem>& out, std::string& main_out,
                         std::string& alt, bool& has_alt) {
  out.clear();
  main_out.clear();
  alt.clear();
  has_alt = false;
  value = trim_sv(value);
  if (value.empty()) return false;
  size_t slash = std::string_view::npos;
  int depth = 0;
  char q = 0;
  for (size_t i = 0; i < value.size(); ++i) {
    const char c = value[i];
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
  std::string_view main = value;
  if (slash != std::string_view::npos) {
    main = trim_sv(value.substr(0, slash));
    const std::string_view alt_raw = trim_sv(value.substr(slash + 1));
    if (alt_raw.empty()) return false;
    std::string decoded;
    if (!content_parse_string_arg(alt_raw, decoded) || decoded.empty()) return false;
    alt = std::move(decoded);
    has_alt = true;
  }
  main_out = std::string(main);
  if (main.empty()) return has_alt;
  std::vector<ContentItem> items;
  if (!parse_content_items_impl(main, items, false)) return false;
  out = std::move(items);
  return !out.empty();
}

bool parse_string_set_value(std::string_view value, std::vector<StringSetEntry>& out) {
  out.clear();
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  for (const std::string_view raw_seg : split_top_level(v, ',')) {
    const std::string_view seg = trim_sv(raw_seg);
    if (seg.empty()) return false;
    size_t i = 0;
    std::string name;
    if (!read_css_ident(seg, i, name)) return false;
    if (wide_keyword(name) != 0 || ieq(name, "none")) return false;
    if (i >= seg.size() || !is_ws(seg[i])) return false;
    std::vector<ContentItem> items;
    if (!parse_content_items_impl(seg.substr(i), items, true)) return false;
    out.push_back(StringSetEntry{std::move(name), std::move(items)});
  }
  return !out.empty();
}

void recompute_font_metrics(ComputedStyle& st) {
  const int fs = st.font_size_px > 0 ? st.font_size_px : 16;
  FontMetrics m;
  double stretch = 100.0;
  const std::string stretch_lo = lower_str(st.font_stretch);
  if (stretch_lo == "ultra-condensed") stretch = 50.0;
  else if (stretch_lo == "extra-condensed") stretch = 62.5;
  else if (stretch_lo == "condensed") stretch = 75.0;
  else if (stretch_lo == "semi-condensed") stretch = 87.5;
  else if (stretch_lo == "semi-expanded") stretch = 112.5;
  else if (stretch_lo == "expanded") stretch = 125.0;
  else if (stretch_lo == "extra-expanded") stretch = 150.0;
  else if (stretch_lo == "ultra-expanded") stretch = 200.0;
  else if (stretch_lo.size() > 1 && stretch_lo.back() == '%') {
    try { stretch = std::stod(stretch_lo.substr(0, stretch_lo.size() - 1)); } catch (...) { stretch = 100.0; }
  }
  bool matched = web_font_registry().match(st.font_families, st.font_weight, st.font_style, stretch, m);
  if (!matched) {
    std::vector<std::string> fallback = st.font_families;
    for (const std::string& f : st.font_families) {
      const std::string lo = lower_str(f);
      if (lo == "serif" || lo == "sans-serif" || lo == "monospace" || lo == "cursive" || lo == "fantasy" ||
          lo == "system-ui" || lo == "ui-serif" || lo == "ui-sans-serif" || lo == "ui-monospace" || lo == "ui-rounded") {
        fallback.clear();
        fallback.push_back(f);
        break;
      }
    }
    m = font_metrics_for_style(fallback, st.font_weight,
                               web_font_detail::parse_style_kind(st.font_style) !=
                                   web_font_detail::WebFontStyleKind::Normal);
  }
  st.font_ch_px = m.ch_px(fs);
  st.font_ex_px = m.ex_px(fs);
  st.font_cap_px = m.cap_px(fs);
  st.font_ic_px = m.ic_px(fs);
  if (st.line_height_factor_set && st.line_height_factor > 0.0) {
    st.line_height_px = st.line_height_factor * static_cast<double>(fs);
    st.line_height = st.line_height_factor >= 1.75 ? 2 : 1;
  }
  st.font_lh_px = st.line_height_px > 0.0 ? st.line_height_px : m.lh_px(fs);
  if (st.line_height_px <= 0.0) st.line_height = m.ratio_lh() >= 1.75 ? 2 : 1;
}

void finalize_style(ComputedStyle& st, const ComputedStyle& parent) {
  recompute_font_metrics(st);
  st.eff_opacity = clamp_unit(parent.eff_opacity * clamp_unit(st.opacity));
  st.eff_filters.clear();
  st.eff_filters.reserve(st.filters.size() + parent.eff_filters.size());
  st.eff_filters.insert(st.eff_filters.end(), st.filters.begin(), st.filters.end());
  st.eff_filters.insert(st.eff_filters.end(), parent.eff_filters.begin(), parent.eff_filters.end());
  st.paint_backdrop = parent.paint_bg;
  if (!st.backdrop_filters.empty()) {
    st.paint_backdrop = apply_color_filters(parent.paint_bg, st.backdrop_filters, parent.paint_bg, 1.0);
  }
  st.paint_bg = parent.paint_bg;
  if (st.own_bg && st.bg.v >= 0) {
    term::Color painted = apply_color_filters(st.bg, st.eff_filters, st.paint_backdrop, st.eff_opacity);
    if (st.mix_blend_mode != BlendMode::Normal && st.paint_backdrop.v >= 0) {
      painted = apply_blend_mode(painted, st.paint_backdrop, st.mix_blend_mode, st.eff_opacity);
    }
    st.paint_bg = painted;
  }
  // A hidden or fully transparent box paints no background; its descendants
  // must see the grandparent backdrop, not this box's unpainted colour.
  if (!st.visible || st.eff_opacity <= 0.0) st.paint_bg = parent.paint_bg;
  st.creates_stacking_context = st.isolation_isolate || st.contain_layout || st.contain_paint ||
                                st.content_visibility_hidden || (!st.z_index_auto && st.position != Position::Static) ||
                                st.position == Position::Fixed || st.position == Position::Sticky;
  double alpha = st.eff_opacity;
  for (const FilterFunction& f : st.eff_filters) {
    if (f.kind == FilterKind::Opacity) alpha *= clamp_unit(f.value);
  }
  st.dim = alpha < 0.5;
  if (st.eff_opacity <= 0.0 || alpha <= 0.0) st.visible = false;
}

}  // namespace detail

ComputedStyle ua_style(const Node& el, const ComputedStyle& parent) {
  ComputedStyle st;
  // Inherited properties.
  st.fg = parent.fg;
  st.fg_transparent = parent.fg_transparent;
  st.bg = parent.bg;
  st.bold = parent.bold;
  st.italic = parent.italic;
  st.underline = parent.underline;
  st.strike = parent.strike;
  st.overline = parent.overline;
  if (parent.underline || parent.strike || parent.overline) {
    // Decoration propagates to in-flow descendants; the decoration colour is
    // resolved at its originating element (currentColor uses that element's
    // text colour, not the descendant's).
    st.deco_color_current = false;
    st.deco_color = parent.deco_color_current ? parent.fg : parent.deco_color;
    st.deco_color_transparent = parent.deco_color_transparent;
    st.deco_style = parent.deco_style;
    st.deco_thickness_kind = parent.deco_thickness_kind;
    st.deco_thickness_px = parent.deco_thickness_px;
    st.underline_offset_auto = parent.underline_offset_auto;
    st.underline_offset_px = parent.underline_offset_px;
    st.deco_skip_ink = parent.deco_skip_ink;
  }
  st.visible = parent.visible;
  st.dim = parent.dim;
  st.align = parent.align;
  st.pre_space = parent.pre_space;
  st.pre_line = parent.pre_line;
  st.pre_wrap = parent.pre_wrap;
  st.nowrap = parent.nowrap;
  st.break_anywhere = parent.break_anywhere;
  st.word_break_all = parent.word_break_all;
  st.overflow_wrap_anywhere = parent.overflow_wrap_anywhere;
  st.transform = parent.transform;
  st.small_caps = parent.small_caps;
  st.font_size_px = parent.font_size_px;
  st.root_font_size_px = parent.root_font_size_px;
  st.font_level = parent.font_level;
  st.line_height = parent.line_height;
  st.font_families = parent.font_families;
  st.font_weight = parent.font_weight;
  st.font_style = parent.font_style;
  st.font_stretch = parent.font_stretch;
  st.font_ch_px = parent.font_ch_px;
  st.font_ex_px = parent.font_ex_px;
  st.font_cap_px = parent.font_cap_px;
  st.font_ic_px = parent.font_ic_px;
  st.font_lh_px = parent.font_lh_px;
  st.line_height_px = parent.line_height_px;
  st.line_height_factor_set = parent.line_height_factor_set;
  st.line_height_factor = parent.line_height_factor;
  st.letter_spacing = parent.letter_spacing;
  st.word_spacing = parent.word_spacing;
  st.tab_size = parent.tab_size;
  st.link = parent.link;
  st.list_none = parent.list_none;
  st.list_type = parent.list_type;
  st.list_style_name = parent.list_style_name;
  st.list_style_inline = parent.list_style_inline;
  st.list_style_explicit = parent.list_style_explicit;
  st.list_position_inside = parent.list_position_inside;
  st.has_list_image = parent.has_list_image;
  st.list_image_url = parent.list_image_url;
  st.quotes = parent.quotes;
  st.border_collapse = parent.border_collapse;
  st.border_spacing_x = parent.border_spacing_x;
  st.border_spacing_y = parent.border_spacing_y;
  st.border_spacing_explicit = parent.border_spacing_explicit;
  st.caption_bottom = parent.caption_bottom;
  st.empty_cells_hide = parent.empty_cells_hide;
  st.clip_rule = parent.clip_rule;
  st.rtl = parent.rtl;
  st.custom_props = parent.custom_props;
  st.display = Display::Inline;

  if (el.type != NodeType::Element) return st;
  const std::string& tag = el.name;
  const bool html = el.ns == Namespace::Html;
  if (!html) {
    if (el.ns == Namespace::Svg || el.ns == Namespace::MathMl) st.display = Display::InlineBlock;
    return st;
  }
  if (in_tags(tag, {"head", "title", "meta", "link", "style", "script", "template", "noembed", "noframes",
                    "canvas", "audio", "source", "track", "datalist", "map", "param", "base", "area", "embed"})) {
    st.display = Display::None;
    return st;
  }
  if (el.has_attr("hidden")) {
    st.display = Display::None;
    return st;
  }
  if (in_tags(tag, {"html", "body", "div", "address", "article", "aside", "blockquote", "center", "details", "dialog",
                    "dir", "fieldset", "figcaption", "figure", "footer", "form", "header", "hgroup", "main", "menu",
                    "nav", "noscript", "p", "search", "section", "h1", "h2", "h3", "h4", "h5", "h6", "pre", "listing",
                    "xmp", "plaintext", "hr", "ul", "ol", "dl", "dt", "dd", "caption", "legend", "summary", "frameset",
                    "isindex"})) {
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
  if (in_tags(tag, {"input", "select", "button", "img", "svg", "math", "object", "progress", "meter", "video", "iframe"}))
    st.display = Display::InlineBlock;
  if (tag == "dialog" && !el.has_attr("open")) st.display = Display::None;

  if (in_tags(tag, {"b", "strong", "th"})) { st.bold = true; st.font_weight = 700; }
  if (in_tags(tag, {"i", "em", "cite", "var", "dfn", "address"})) st.italic = true;
  if (in_tags(tag, {"u", "ins"})) st.underline = true;
  if (in_tags(tag, {"s", "strike", "del"})) st.strike = true;
  if (in_tags(tag, {"h1", "h2", "h3", "h4", "h5", "h6"})) { st.bold = true; st.font_weight = 700; }
  if (tag == "small") st.font_level = std::max(st.font_level, 1);
  if (tag == "big") st.font_level = std::max(st.font_level, 2);
  if (tag == "sub") st.vertical_align = VerticalAlign::Sub;
  if (tag == "sup") st.vertical_align = VerticalAlign::Super;
  if (tag == "th") st.align = TextAlign::Center;
  if (tag == "center") st.align = TextAlign::Center;
  if (st.display == Display::Table) st.align = TextAlign::Left;
  if (const std::string* al = el.attr("align"); al != nullptr) {
    const std::string lo = lower_str(trim_sv(*al));
    if (lo == "center") st.align = TextAlign::Center;
    else if (lo == "right") st.align = TextAlign::Right;
    else if (lo == "left" || lo == "justify") st.align = TextAlign::Left;
  }
  if (tag == "mark") {
    st.bg = term::Color{11};
    st.fg = term::Color{0};
    st.own_bg = true;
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
  if (tag == "blockquote" || tag == "dd") {
    st.margin_left = 2;
    recompute_indent(st);
  }
  return st;
}

namespace {

bool attr_integer(const std::string* v, int& out) {
  if (v == nullptr) return false;
  std::string_view s = trim_sv(*v);
  if (s.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (s[i] == '+' || s[i] == '-') {
    neg = s[i] == '-';
    ++i;
  }
  long long n = 0;
  bool any = false;
  while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
    any = true;
    if (n < 1000000) n = n * 10 + (s[i] - '0');
    ++i;
  }
  if (!any) return false;
  out = static_cast<int>(neg ? -n : n);
  return true;
}

// HTML legacy dimension attribute: "100" is CSS pixels, "50%" is a
// percentage, anything else is handed to the CSS length parser unchanged.
std::string html_dim_value(const std::string& raw) {
  const std::string s = std::string(trim_sv(raw));
  if (s.empty()) return s;
  bool digits = true;
  for (char c : s) {
    if (c < '0' || c > '9') {
      digits = false;
      break;
    }
  }
  return digits ? s + "px" : s;
}

bool strong_char_rtl(char32_t cp) {
  if (cp >= 0x0660 && cp <= 0x0669) return false;  // Arabic-Indic digits
  if (cp >= 0x06F0 && cp <= 0x06F9) return false;  // Extended Arabic-Indic digits
  if (cp >= 0x0590 && cp <= 0x08FF) return true;
  if (cp >= 0xFB1D && cp <= 0xFDFF) return true;
  if (cp >= 0xFE70 && cp <= 0xFEFF) return true;
  if (cp >= 0x10800 && cp <= 0x10FFF) return true;
  if (cp >= 0x1E800 && cp <= 0x1EFFF) return true;
  return false;
}

bool strong_char_ltr(char32_t cp) {
  if ((cp >= 0x0660 && cp <= 0x0669) || (cp >= 0x06F0 && cp <= 0x06F9) || (cp >= 0x0966 && cp <= 0x096F) ||
      (cp >= 0xFF10 && cp <= 0xFF19)) {
    return false;
  }
  if (cp >= U'A' && cp <= U'Z') return true;
  if (cp >= U'a' && cp <= U'z') return true;
  if (cp >= 0x00C0 && cp <= 0x02AF) return true;
  if (cp >= 0x0370 && cp <= 0x058F) return true;
  if (cp >= 0x0900 && cp <= 0x1FFF) return true;
  if (cp >= 0x2C00 && cp <= 0xD7FF) return true;
  return false;
}

// First strong character in tree order for dir="auto": 1 = rtl, 0 = ltr,
// -1 = no strong character found.
int auto_dir_rtl(const Node& n, int depth) {
  if (depth > 64) return -1;
  if (n.type == NodeType::Text) {
    size_t i = 0;
    while (i < n.text.size()) {
      const unsigned char c = static_cast<unsigned char>(n.text[i]);
      char32_t cp = c;
      if (c >= 0xC0) cp = term::next_cp(n.text, i);
      else ++i;
      if (strong_char_rtl(cp)) return 1;
      if (strong_char_ltr(cp)) return 0;
    }
    return -1;
  }
  for (const auto& c : n.children) {
    if (!c) continue;
    if (c->type == NodeType::Element) {
      const std::string* d = c->attr("dir");
      if (d != nullptr && !trim_sv(*d).empty()) continue;  // nested dir overrides
    }
    const int r = auto_dir_rtl(*c, depth + 1);
    if (r >= 0) return r;
  }
  return -1;
}

const std::string* inherited_table_attr(const Node& el, const char* name) {
  if (const std::string* a = el.attr(name)) return a;
  const Node* p = el.parent;
  while (p != nullptr && p->is_element()) {
    const bool rowish = p->name == "tr" || p->name == "thead" || p->name == "tbody" || p->name == "tfoot";
    if (rowish) {
      if (const std::string* pa = p->attr(name)) return pa;
      p = p->parent;
      continue;
    }
    if (p->name == "table" && std::string_view(name) == "bgcolor") {
      if (const std::string* pa = p->attr(name)) return pa;
    }
    break;
  }
  return nullptr;
}

}  // namespace

void apply_presentational_hints(const Node& el, ComputedStyle& st, int viewport_cols, int viewport_rows) {
  if (!el.is_element() || el.ns != Namespace::Html) return;
  PropEnv env;
  env.parent = nullptr;
  env.percent_cols = std::max(1, viewport_cols);
  env.percent_rows = std::max(1, viewport_rows);
  env.viewport_w_px = env.percent_cols * 8;
  env.viewport_h_px = env.percent_rows * 16;
  const std::string& tag = el.name;
  auto hint = [&](const char* name, std::string_view value) {
    if (!value.empty()) apply_longhand(st, name, value, env);
  };
  // dir attribute maps to direction at the lowest author priority.
  if (const std::string* d = el.attr("dir"); d != nullptr) {
    const std::string lo = lower_str(trim_sv(*d));
    if (lo == "rtl") st.rtl = true;
    else if (lo == "ltr") st.rtl = false;
    else if (lo == "auto") {
      const int r = auto_dir_rtl(el, 0);
      if (r >= 0) st.rtl = r == 1;
    }
  }
  if (tag == "html" || tag == "body") {
    if (const std::string* bg = el.attr("bgcolor"); bg != nullptr) hint("background-color", trim_sv(*bg));
    if (const std::string* text = el.attr("text"); text != nullptr) hint("color", trim_sv(*text));
  }
  if (tag == "font") {
    if (const std::string* col = el.attr("color"); col != nullptr) hint("color", trim_sv(*col));
    if (const std::string* fs = el.attr("size"); fs != nullptr) {
      int sz = 0;
      std::string_view s = trim_sv(*fs);
      if (attr_integer(fs, sz)) {
        if (!s.empty() && (s[0] == '+' || s[0] == '-')) {
          const int base_idx = std::clamp(static_cast<int>(std::lround(st.font_size_px / 4.0)), 1, 7);
          sz = std::clamp(base_idx + sz, 1, 7);
        }
        static const int kFontPx[8] = {0, 10, 13, 16, 18, 24, 32, 48};
        const int clamped = std::clamp(sz, 1, 7);
        hint("font-size", std::to_string(kFontPx[clamped]) + "px");
      }
    }
  }
  if (tag == "table") {
    if (const std::string* w = el.attr("width"); w != nullptr) hint("width", html_dim_value(*w));
    if (const std::string* h = el.attr("height"); h != nullptr) hint("height", html_dim_value(*h));
    if (const std::string* bg = el.attr("bgcolor"); bg != nullptr) hint("background-color", trim_sv(*bg));
    if (const std::string* b = el.attr("border"); b != nullptr) {
      int width = 0;
      if (attr_integer(b, width) && width > 0) {
        for (const char* side : {"top", "right", "bottom", "left"}) {
          hint((std::string("border-") + side + "-width").c_str(), "1px");
          hint((std::string("border-") + side + "-style").c_str(), "solid");
        }
      }
    }
  }
  if (tag == "td" || tag == "th") {
    if (const std::string* w = el.attr("width"); w != nullptr) hint("width", html_dim_value(*w));
    if (const std::string* h = el.attr("height"); h != nullptr) hint("height", html_dim_value(*h));
    if (const std::string* bg = inherited_table_attr(el, "bgcolor"); bg != nullptr) hint("background-color", trim_sv(*bg));
    if (const std::string* va = inherited_table_attr(el, "valign"); va != nullptr) hint("vertical-align", trim_sv(*va));
    if (el.has_attr("nowrap")) hint("white-space", "nowrap");
  }
  if (tag == "tr" || tag == "thead" || tag == "tbody" || tag == "tfoot") {
    if (const std::string* bg = el.attr("bgcolor"); bg != nullptr) hint("background-color", trim_sv(*bg));
    if (const std::string* va = el.attr("valign"); va != nullptr) hint("vertical-align", trim_sv(*va));
  }
  if (tag == "hr") {
    if (const std::string* w = el.attr("width"); w != nullptr) hint("width", html_dim_value(*w));
    if (const std::string* col = el.attr("color"); col != nullptr) hint("color", trim_sv(*col));
    if (const std::string* al = el.attr("align"); al != nullptr) {
      const std::string lo = lower_str(trim_sv(*al));
      if (lo == "center") hint("text-align", "center");
      else if (lo == "left") hint("text-align", "left");
      else if (lo == "right") hint("text-align", "right");
    }
  }
  if (tag == "img") {
    if (const std::string* al = el.attr("align"); al != nullptr) {
      const std::string lo = lower_str(trim_sv(*al));
      if (lo == "left") hint("float", "left");
      else if (lo == "right") hint("float", "right");
    }
  }
  if (tag == "br") {
    // clear on <br> is honoured in layout (br_clear).
  }
  recompute_indent(st);
}

}  // namespace btui::html
