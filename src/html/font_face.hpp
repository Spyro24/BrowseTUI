#pragma once

// Web-font metadata, descriptor parsing, loaded-face metrics and matching.
//
// The TUI renderer always draws glyphs on the monospace terminal grid. This
// registry supplies the CSS font-loading data model and the real SFNT metrics
// used by font-relative units and default line height.

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/font_metrics.hpp"

namespace btui::html {

struct WebFontSource {
  bool local = false;
  std::string value;
};

struct WebFontDescriptor {
  std::string family;
  std::string src;
  std::string weight = "400";
  std::string style = "normal";
  std::string stretch = "100%";
  std::string unicode_range;
  std::string display = "auto";
  std::string size_adjust;
  std::string ascent_override;
  std::string descent_override;
  std::string line_gap_override;
  int weight_min = 400;
  int weight_max = 400;
  double stretch_min = 100.0;
  double stretch_max = 100.0;
  bool italic = false;
  bool oblique = false;
  double oblique_angle = 0.0;
  std::vector<std::pair<uint32_t, uint32_t>> unicode_ranges;
  double size_adjust_ratio = 1.0;
  std::optional<double> ascent_ratio;
  std::optional<double> descent_ratio;
  std::optional<double> line_gap_ratio;
};

namespace web_font_detail {

inline std::string wf_trim(std::string_view s) {
  size_t a = 0, b = s.size();
  while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
  while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
  return std::string(s.substr(a, b - a));
}

inline std::string wf_lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

inline std::string wf_unquote(std::string_view raw) {
  std::string s = wf_trim(raw);
  if (s.size() >= 2 && ((s.front() == '"' && s.back() == '"') || (s.front() == '\'' && s.back() == '\''))) {
    std::string out;
    for (size_t i = 1; i + 1 < s.size(); ++i) {
      if (s[i] == '\\' && i + 2 < s.size()) { out.push_back(s[++i]); continue; }
      out.push_back(s[i]);
    }
    return out;
  }
  return s;
}

inline std::string wf_arg_text(std::string_view s) {
  return wf_unquote(wf_trim(s));
}

inline double parse_number_token(const std::string& tok, bool& ok) {
  ok = false;
  try {
    size_t used = 0;
    const double v = std::stod(tok, &used);
    if (used == tok.size()) ok = true;
    return v;
  } catch (...) {
    return 0.0;
  }
}

inline void parse_weight(const std::string& raw, int& lo, int& hi) {
  std::vector<std::string> toks;
  std::string cur;
  for (char c : raw) {
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!cur.empty()) { toks.push_back(cur); cur.clear(); }
    } else {
      cur.push_back(c);
    }
  }
  if (!cur.empty()) toks.push_back(cur);
  std::vector<int> vals;
  for (const std::string& t : toks) {
    const std::string l = wf_lower(t);
    if (l == "normal") vals.push_back(400);
    else if (l == "bold") vals.push_back(700);
    else {
      bool ok = false;
      const double d = parse_number_token(l, ok);
      if (ok && d >= 1.0 && d <= 1000.0) vals.push_back(static_cast<int>(d + 0.5));
    }
  }
  if (vals.empty()) { lo = 400; hi = 400; return; }
  if (vals.size() == 1) { lo = hi = vals[0]; return; }
  lo = std::min(vals[0], vals[1]);
  hi = std::max(vals[0], vals[1]);
}

inline double stretch_keyword(std::string_view kw) {
  if (kw == "ultra-condensed") return 50.0;
  if (kw == "extra-condensed") return 62.5;
  if (kw == "condensed") return 75.0;
  if (kw == "semi-condensed") return 87.5;
  if (kw == "normal") return 100.0;
  if (kw == "semi-expanded") return 112.5;
  if (kw == "expanded") return 125.0;
  if (kw == "extra-expanded") return 150.0;
  if (kw == "ultra-expanded") return 200.0;
  return 0.0;
}

inline void parse_stretch(const std::string& raw, double& lo, double& hi) {
  std::vector<double> vals;
  std::string cur;
  auto flush = [&]() {
    if (cur.empty()) return;
    const std::string l = wf_lower(cur);
    double v = stretch_keyword(l);
    if (v == 0.0 && l.size() > 1 && l.back() == '%') {
      bool ok = false;
      const double d = parse_number_token(l.substr(0, l.size() - 1), ok);
      if (ok && d > 0.0) v = d;
    }
    if (v > 0.0) vals.push_back(v);
    cur.clear();
  };
  for (char c : raw) {
    if (std::isspace(static_cast<unsigned char>(c))) flush();
    else cur.push_back(c);
  }
  flush();
  if (vals.empty()) { lo = hi = 100.0; return; }
  if (vals.size() == 1) { lo = hi = vals[0]; return; }
  lo = std::min(vals[0], vals[1]);
  hi = std::max(vals[0], vals[1]);
}

inline bool parse_percent_ratio(const std::string& raw, double& out) {
  std::string s = wf_lower(wf_trim(raw));
  if (s.empty() || s == "normal" || s == "auto") return false;
  if (s.back() != '%') return false;
  bool ok = false;
  const double d = parse_number_token(s.substr(0, s.size() - 1), ok);
  if (!ok || d < 0.0) return false;
  out = d / 100.0;
  return true;
}

inline int hex_value(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline void parse_unicode_range(const std::string& raw, std::vector<std::pair<uint32_t, uint32_t>>& out) {
  out.clear();
  size_t i = 0;
  while (i < raw.size()) {
    while (i < raw.size() && (std::isspace(static_cast<unsigned char>(raw[i])) || raw[i] == ',')) ++i;
    if (i >= raw.size()) break;
    size_t start = i;
    while (i < raw.size() && raw[i] != ',') ++i;
    std::string tok = wf_trim(raw.substr(start, i - start));
    const std::string l = wf_lower(tok);
    if (l.size() < 3 || l[0] != 'u' || l[1] != '+') continue;
    std::string body = l.substr(2);
    size_t dash = body.find('-');
    uint32_t lo = 0, hi = 0;
    bool ok = true;
    if (dash != std::string::npos) {
      const std::string b1 = body.substr(0, dash), b2 = body.substr(dash + 1);
      if (b1.empty() || b2.empty() || b1.size() > 6 || b2.size() > 6) continue;
      for (char c : b1) { int h = hex_value(c); if (h < 0) { ok = false; break; } lo = (lo << 4) | static_cast<uint32_t>(h); }
      for (char c : b2) { int h = hex_value(c); if (h < 0) { ok = false; break; } hi = (hi << 4) | static_cast<uint32_t>(h); }
      if (!ok || lo > hi || hi > 0x10ffffu) continue;
    } else {
      if (body.empty() || body.size() > 6) continue;
      size_t q = body.find('?');
      if (q != std::string::npos) {
        for (char c : body) {
          if (c == '?') { lo = (lo << 4); hi = (hi << 4) | 0xfu; }
          else { int h = hex_value(c); if (h < 0) { ok = false; break; } lo = (lo << 4) | static_cast<uint32_t>(h); hi = (hi << 4) | static_cast<uint32_t>(h); }
        }
      } else {
        for (char c : body) { int h = hex_value(c); if (h < 0) { ok = false; break; } lo = (lo << 4) | static_cast<uint32_t>(h); }
        hi = lo;
      }
      if (!ok || hi > 0x10ffffu) continue;
    }
    out.emplace_back(lo, hi);
  }
}

inline std::vector<WebFontSource> parse_sources(const std::string& raw) {
  std::vector<WebFontSource> out;
  size_t i = 0;
  const std::string s = raw;
  while (i < s.size()) {
    while (i < s.size() && (std::isspace(static_cast<unsigned char>(s[i])) || s[i] == ',')) ++i;
    if (i >= s.size()) break;
    size_t start = i;
    int depth = 0;
    char quote = 0;
    while (i < s.size()) {
      const char c = s[i];
      if (quote != 0) {
        if (c == '\\' && i + 1 < s.size()) { i += 2; continue; }
        if (c == quote) quote = 0;
        ++i;
        continue;
      }
      if (c == '"' || c == '\'') { quote = c; ++i; continue; }
      if (c == '(') { ++depth; ++i; continue; }
      if (c == ')') { if (depth > 0) --depth; ++i; continue; }
      if (c == ',' && depth == 0) break;
      ++i;
    }
    std::string seg = wf_trim(s.substr(start, i - start));
    if (i < s.size() && s[i] == ',') ++i;
    if (seg.empty()) continue;
    const std::string lo = wf_lower(seg);
    auto extract_fn_arg = [&](std::string_view fn, bool& matched) -> std::string {
      matched = false;
      if (lo.rfind(std::string(fn), 0) != 0) return {};
      size_t p = fn.size();
      if (p >= seg.size() || seg[p] != '(') return {};
      int d = 0; char q = 0; size_t close = std::string::npos;
      for (size_t k = p; k < seg.size(); ++k) {
        const char c = seg[k];
        if (q != 0) { if (c == '\\' && k + 1 < seg.size()) ++k; else if (c == q) q = 0; continue; }
        if (c == '"' || c == '\'') { q = c; continue; }
        if (c == '(') ++d;
        else if (c == ')' && --d == 0) { close = k; break; }
      }
      if (close == std::string::npos) return {};
      matched = true;
      return wf_arg_text(seg.substr(p + 1, close - p - 1));
    };
    bool matched = false;
    std::string val = extract_fn_arg("url", matched);
    if (matched) { out.push_back(WebFontSource{false, std::move(val)}); continue; }
    val = extract_fn_arg("local", matched);
    if (matched) out.push_back(WebFontSource{true, std::move(val)});
  }
  return out;
}

enum class WebFontStyleKind { Normal, Italic, Oblique };

inline WebFontStyleKind parse_style_kind(std::string_view raw, double* angle = nullptr) {
  const std::string s = wf_lower(wf_trim(raw));
  if (angle != nullptr) *angle = 14.0;
  if (s == "italic") return WebFontStyleKind::Italic;
  if (s == "oblique" || s.rfind("oblique ", 0) == 0) {
    if (angle != nullptr && s.size() > 7) {
      std::string rest = wf_trim(s.substr(7));
      if (rest.size() > 3 && rest.compare(rest.size() - 3, 3, "deg") == 0) {
        rest = wf_trim(rest.substr(0, rest.size() - 3));
      }
      bool ok = false;
      const double parsed = parse_number_token(rest, ok);
      if (ok) *angle = parsed;
    }
    return WebFontStyleKind::Oblique;
  }
  return WebFontStyleKind::Normal;
}

inline void normalize_descriptor(WebFontDescriptor& d) {
  d.family = wf_unquote(d.family);
  parse_weight(d.weight, d.weight_min, d.weight_max);
  parse_stretch(d.stretch, d.stretch_min, d.stretch_max);
  d.italic = false;
  d.oblique = false;
  d.oblique_angle = 0.0;
  double angle = 14.0;
  const WebFontStyleKind kind = parse_style_kind(d.style, &angle);
  if (kind == WebFontStyleKind::Italic) {
    d.italic = true;
  } else if (kind == WebFontStyleKind::Oblique) {
    d.oblique = true;
    d.oblique_angle = angle;
  }
  d.size_adjust_ratio = 1.0;
  double ratio = 1.0;
  if (parse_percent_ratio(d.size_adjust, ratio) && ratio > 0.0) d.size_adjust_ratio = ratio;
  d.ascent_ratio.reset();
  d.descent_ratio.reset();
  d.line_gap_ratio.reset();
  if (parse_percent_ratio(d.ascent_override, ratio)) d.ascent_ratio = ratio;
  if (parse_percent_ratio(d.descent_override, ratio)) d.descent_ratio = ratio;
  if (parse_percent_ratio(d.line_gap_override, ratio)) d.line_gap_ratio = ratio;
  parse_unicode_range(d.unicode_range, d.unicode_ranges);
}

inline void apply_adjustments(const WebFontDescriptor& d, FontMetrics& m) {
  const double scale = d.size_adjust_ratio > 0.0 ? d.size_adjust_ratio : 1.0;
  const double upem = static_cast<double>(m.units_per_em > 0 ? m.units_per_em : 1000);
  auto scaled = [scale](int v) { return static_cast<int>(static_cast<double>(v) * scale + (v < 0 ? -0.5 : 0.5)); };
  m.ascent = scaled(m.ascent);
  m.descent = scaled(m.descent);
  m.line_gap = scaled(m.line_gap);
  m.x_height = scaled(m.x_height);
  m.cap_height = scaled(m.cap_height);
  m.zero_advance = scaled(m.zero_advance);
  m.space_advance = scaled(m.space_advance);
  m.cjk_advance = scaled(m.cjk_advance);
  if (d.ascent_ratio) m.ascent = static_cast<int>(*d.ascent_ratio * upem + 0.5);
  if (d.descent_ratio) m.descent = -static_cast<int>(*d.descent_ratio * upem + 0.5);
  if (d.line_gap_ratio) m.line_gap = static_cast<int>(*d.line_gap_ratio * upem + 0.5);
}

}  // namespace web_font_detail

struct LoadedWebFont {
  WebFontDescriptor desc;
  FontMetrics metrics;
  std::string url;
};

class WebFontRegistry {
 public:
  void clear() {
    faces_.clear();
    url_cache_.clear();
  }
  const FontMetrics* cached_url(const std::string& url) const {
    const auto it = url_cache_.find(url);
    return it == url_cache_.end() ? nullptr : &it->second;
  }
  void cache_url(const std::string& url, const FontMetrics& base) {
    url_cache_[url] = base;
  }
  void add_loaded(WebFontDescriptor desc, const FontMetrics& base, const std::string& url) {
    web_font_detail::normalize_descriptor(desc);
    FontMetrics adjusted = base;
    web_font_detail::apply_adjustments(desc, adjusted);
    LoadedWebFont face;
    face.desc = std::move(desc);
    face.metrics = std::move(adjusted);
    face.url = url;
    const std::string fam = web_font_detail::wf_lower(face.desc.family);
    for (LoadedWebFont& f : faces_) {
      const bool same = web_font_detail::wf_lower(f.desc.family) == fam && f.desc.src == face.desc.src &&
          f.desc.weight_min == face.desc.weight_min && f.desc.weight_max == face.desc.weight_max &&
          f.desc.italic == face.desc.italic && f.desc.oblique == face.desc.oblique &&
          f.desc.stretch_min == face.desc.stretch_min && f.desc.stretch_max == face.desc.stretch_max &&
          f.desc.unicode_ranges == face.desc.unicode_ranges &&
          f.desc.size_adjust_ratio == face.desc.size_adjust_ratio &&
          f.desc.ascent_ratio == face.desc.ascent_ratio &&
          f.desc.descent_ratio == face.desc.descent_ratio &&
          f.desc.line_gap_ratio == face.desc.line_gap_ratio;
      if (same) {
        f = std::move(face);
        return;
      }
    }
    faces_.push_back(std::move(face));
  }
  bool match(const std::vector<std::string>& families, int weight, const std::string& style,
             double stretch_percent, FontMetrics& out) const {
    double req_angle = 14.0;
    const web_font_detail::WebFontStyleKind req_kind = web_font_detail::parse_style_kind(style, &req_angle);
    for (const std::string& raw_family : families) {
      const std::string fam = web_font_detail::wf_lower(web_font_detail::wf_unquote(raw_family));
      if (fam.empty()) continue;
      const LoadedWebFont* best = nullptr;
      int best_style = 1000;
      double best_angle = 1e9;
      int best_weight = 100000;
      double best_stretch = 1e9;
      for (const LoadedWebFont& f : faces_) {
        if (web_font_detail::wf_lower(f.desc.family) != fam) continue;
        const web_font_detail::WebFontStyleKind face_kind =
            f.desc.oblique ? web_font_detail::WebFontStyleKind::Oblique
                           : (f.desc.italic ? web_font_detail::WebFontStyleKind::Italic
                                            : web_font_detail::WebFontStyleKind::Normal);
        int style_mismatch = 0;
        if (face_kind != req_kind) {
          if (req_kind == web_font_detail::WebFontStyleKind::Normal) {
            // CSS Fonts style matching: normal prefers oblique before italic.
            style_mismatch = face_kind == web_font_detail::WebFontStyleKind::Oblique ? 1 : 2;
          } else {
            style_mismatch = face_kind == web_font_detail::WebFontStyleKind::Normal ? 2 : 1;
          }
        }
        const double angle_dist = (req_kind == web_font_detail::WebFontStyleKind::Oblique &&
                                   face_kind == web_font_detail::WebFontStyleKind::Oblique)
                                      ? std::fabs(f.desc.oblique_angle - req_angle)
                                      : 0.0;
        int wdist = 0;
        if (weight < f.desc.weight_min) wdist = f.desc.weight_min - weight;
        else if (weight > f.desc.weight_max) wdist = weight - f.desc.weight_max;
        double sdist = 0.0;
        if (stretch_percent < f.desc.stretch_min) sdist = f.desc.stretch_min - stretch_percent;
        else if (stretch_percent > f.desc.stretch_max) sdist = stretch_percent - f.desc.stretch_max;
        const bool better = best == nullptr || style_mismatch < best_style ||
                            (style_mismatch == best_style && (angle_dist < best_angle ||
                             (angle_dist == best_angle && (wdist < best_weight ||
                              (wdist == best_weight && sdist < best_stretch)))));
        if (better) {
          best = &f;
          best_style = style_mismatch;
          best_angle = angle_dist;
          best_weight = wdist;
          best_stretch = sdist;
        }
      }
      if (best != nullptr) {
        out = best->metrics;
        return true;
      }
    }
    return false;
  }

 private:
  std::vector<LoadedWebFont> faces_;
  std::map<std::string, FontMetrics> url_cache_;
};

inline WebFontRegistry*& active_web_font_registry() {
  static thread_local WebFontRegistry* active = nullptr;
  return active;
}

inline WebFontRegistry& web_font_registry() {
  if (WebFontRegistry* active = active_web_font_registry()) return *active;
  static WebFontRegistry fallback;
  return fallback;
}

// Selects the font registry used by style computation on this thread. Each
// scripting session owns one so loaded faces and URL caches stay per document.
class ScopedWebFontRegistry {
 public:
  explicit ScopedWebFontRegistry(WebFontRegistry* registry)
      : previous_(active_web_font_registry()) {
    active_web_font_registry() = registry;
  }
  ~ScopedWebFontRegistry() { active_web_font_registry() = previous_; }
  ScopedWebFontRegistry(const ScopedWebFontRegistry&) = delete;
  ScopedWebFontRegistry& operator=(const ScopedWebFontRegistry&) = delete;

 private:
  WebFontRegistry* previous_;
};

}  // namespace btui::html
