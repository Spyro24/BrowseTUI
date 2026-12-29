#include "svg/svg.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "html/dom.hpp"
#include "image/png.hpp"
#include "xml/xml.hpp"

namespace btui::svg {

namespace {

constexpr double kPi = 3.14159265358979323846;

struct El {
  std::string name;
  std::vector<std::pair<std::string, std::string>> attrs;
  std::string text;
  std::vector<El> children;

  const std::string* attr(std::string_view n) const {
    for (const auto& a : attrs) {
      if (a.first == n) return &a.second;
    }
    return nullptr;
  }
};

struct Pt {
  double x = 0;
  double y = 0;
};

struct Subpath {
  std::vector<Pt> pts;
  bool closed = false;
};

using Shape = std::vector<Subpath>;

struct Matrix {
  double a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
};

Matrix compose(const Matrix& m1, const Matrix& m2) {
  Matrix r;
  r.a = m1.a * m2.a + m1.c * m2.b;
  r.b = m1.b * m2.a + m1.d * m2.b;
  r.c = m1.a * m2.c + m1.c * m2.d;
  r.d = m1.b * m2.c + m1.d * m2.d;
  r.e = m1.a * m2.e + m1.c * m2.f + m1.e;
  r.f = m1.b * m2.e + m1.d * m2.f + m1.f;
  return r;
}

Pt apply(const Matrix& m, Pt p) {
  return Pt{m.a * p.x + m.c * p.y + m.e, m.b * p.x + m.d * p.y + m.f};
}

double matrix_scale(const Matrix& m) {
  return std::sqrt(std::fabs(m.a * m.d - m.b * m.c));
}

bool is_ws(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f'; }

std::string trim(std::string_view s) {
  while (!s.empty() && is_ws(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ws(s.back())) s.remove_suffix(1);
  return std::string(s);
}

// Locale-independent decimal number parse (std::strtod honours LC_NUMERIC,
// which the terminal UI sets from the user's environment, breaking SVG path
// data such as "12.5" under comma-decimal locales). On success advances p.
bool next_number(const char*& p, const char* end, double& out) {
  while (p < end && is_ws(*p)) ++p;
  if (p >= end) return false;
  const char* q = p;
  if (*q == '+') ++q;
  double v = 0.0;
  const auto res = std::from_chars(q, end, v);
  if (res.ec != std::errc()) return false;
  out = v;
  p = res.ptr;
  return true;
}

std::vector<double> parse_numbers(std::string_view s) {
  std::vector<double> out;
  const char* p = s.data();
  const char* end = p + s.size();
  while (p < end) {
    while (p < end && (is_ws(*p) || *p == ',')) ++p;
    if (p >= end) break;
    double v = 0.0;
    if (!next_number(p, end, v)) {
      ++p;
      continue;
    }
    out.push_back(v);
  }
  return out;
}

double parse_num(std::string_view s, double def) {
  const std::string buf(trim(s));
  if (buf.empty()) return def;
  const char* p = buf.data();
  const char* end = p + buf.size();
  double v = 0.0;
  if (!next_number(p, end, v)) return def;
  return v;
}

std::string lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c);
  return out;
}

// ---- generic tree conversion

El from_xml(const xml::Node& n) {
  El e;
  e.name = n.name;
  for (const auto& a : n.attrs) e.attrs.emplace_back(a.name, a.value);
  for (const auto& ch : n.children) {
    if (ch == nullptr) continue;
    if (ch->type == xml::NodeType::Text) {
      e.text += ch->text;
    } else if (ch->type == xml::NodeType::Element) {
      e.children.push_back(from_xml(*ch));
    }
  }
  return e;
}

El from_html(const html::Node& n) {
  El e;
  e.name = n.name;
  for (const auto& a : n.attrs) e.attrs.emplace_back(a.name, a.value);
  for (const auto& ch : n.children) {
    if (ch == nullptr) continue;
    if (ch->type == html::NodeType::Text) {
      e.text += ch->text;
    } else if (ch->type == html::NodeType::Element) {
      e.children.push_back(from_html(*ch));
    }
  }
  return e;
}

// ---- style

struct Style {
  bool fill = true;
  bool stroke = false;
  double stroke_width = 1.0;
  bool even_odd = false;
  bool visible = true;
  double font_size = 16.0;
  int anchor = 0;  // 0 start, 1 middle, 2 end
  uint32_t fill_rgb = 0x000000;
  uint32_t stroke_rgb = 0x000000;
  double fill_opacity = 1.0;
  double stroke_opacity = 1.0;
};

// Parses the common CSS/SVG colour spellings: #rgb, #rrggbb, rgb()/rgba()
// and a handful of named colours. Returns false when unknown.
bool parse_color(std::string_view raw, uint32_t& rgb) {
  const std::string v = lower(trim(raw));
  if (v.empty()) return false;
  auto hex = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  if (v[0] == '#') {
    if (v.size() == 4 || v.size() == 5) {
      const int r = hex(v[1]), g = hex(v[2]), b = hex(v[3]);
      if (r < 0 || g < 0 || b < 0) return false;
      rgb = (static_cast<uint32_t>(r * 17) << 16) | (static_cast<uint32_t>(g * 17) << 8) |
            static_cast<uint32_t>(b * 17);
      return true;
    }
    if (v.size() == 7 || v.size() == 9) {
      int c[6];
      for (int i = 0; i < 6; ++i) {
        c[i] = hex(v[static_cast<size_t>(i) + 1]);
        if (c[i] < 0) return false;
      }
      rgb = (static_cast<uint32_t>(c[0] * 16 + c[1]) << 16) |
            (static_cast<uint32_t>(c[2] * 16 + c[3]) << 8) |
            static_cast<uint32_t>(c[4] * 16 + c[5]);
      return true;
    }
    return false;
  }
  if (v.rfind("rgb", 0) == 0) {
    const size_t lp = v.find('(');
    const size_t rp = v.find(')');
    if (lp == std::string::npos || rp == std::string::npos || rp <= lp) return false;
    const std::vector<double> n = parse_numbers(v.substr(lp + 1, rp - lp - 1));
    if (n.size() < 3) return false;
    auto ch = [](double x) {
      return x <= 1.0 && x >= 0.0 ? static_cast<uint32_t>(x * 255.0 + 0.5)
                                  : static_cast<uint32_t>(std::clamp(x, 0.0, 255.0));
    };
    rgb = (ch(n[0]) << 16) | (ch(n[1]) << 8) | ch(n[2]);
    return true;
  }
  struct Named { const char* name; uint32_t rgb; };
  static const Named kNames[] = {{"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000},
    {"green", 0x008000}, {"blue", 0x0000ff}, {"gray", 0x808080}, {"grey", 0x808080},
    {"silver", 0xc0c0c0}, {"yellow", 0xffff00}, {"orange", 0xffa500}, {"currentcolor", 0x000000}};
  for (const Named& n : kNames) {
    if (v == n.name) { rgb = n.rgb; return true; }
  }
  return false;
}

void apply_prop(Style& st, std::string_view raw_name, std::string_view raw_value) {
  const std::string name = lower(trim(raw_name));
  const std::string value = lower(trim(raw_value));
  if (value.empty() || value == "inherit") return;
  if (name == "fill") {
    st.fill = !(value == "none" || value == "transparent");
    uint32_t rgb = 0;
    if (st.fill && parse_color(value, rgb)) st.fill_rgb = rgb;
  } else if (name == "stroke") {
    st.stroke = !(value == "none" || value == "transparent");
    uint32_t rgb = 0;
    if (st.stroke && parse_color(value, rgb)) st.stroke_rgb = rgb;
  } else if (name == "fill-rule" || name == "clip-rule") {
    st.even_odd = value == "evenodd";
  } else if (name == "stroke-width") {
    st.stroke_width = parse_num(value, 1.0);
  } else if (name == "visibility") {
    if (value == "hidden" || value == "collapse") st.visible = false;
    else if (value == "visible") st.visible = true;
  } else if (name == "font-size") {
    st.font_size = parse_num(value, st.font_size);
  } else if (name == "text-anchor") {
    if (value == "middle") st.anchor = 1;
    else if (value == "end") st.anchor = 2;
    else st.anchor = 0;
  } else if (name == "fill-opacity") {
    st.fill_opacity = std::clamp(parse_num(value, 1.0), 0.0, 1.0);
    if (st.fill_opacity <= 0.001) st.fill = false;
  } else if (name == "stroke-opacity") {
    st.stroke_opacity = std::clamp(parse_num(value, 1.0), 0.0, 1.0);
    if (st.stroke_opacity <= 0.001) st.stroke = false;
  }
}

struct Resolved {
  Style style;
  bool display_none = false;
  bool opacity_zero = false;
};

Resolved resolve_style(const El& el, const Style& parent) {
  Resolved r;
  r.style = parent;
  if (const std::string* d = el.attr("display")) {
    if (lower(trim(*d)) == "none") r.display_none = true;
  }
  if (const std::string* op = el.attr("opacity")) {
    if (parse_num(*op, 1.0) <= 0.001) r.opacity_zero = true;
  }
  static const char* kProps[] = {"fill", "stroke", "fill-rule", "stroke-width", "visibility",
                                 "font-size", "text-anchor", "fill-opacity", "stroke-opacity"};
  for (const char* p : kProps) {
    if (const std::string* v = el.attr(p)) apply_prop(r.style, p, *v);
  }
  if (const std::string* style = el.attr("style")) {
    size_t pos = 0;
    while (pos < style->size()) {
      size_t semi = style->find(';', pos);
      if (semi == std::string::npos) semi = style->size();
      const std::string_view decl = std::string_view(*style).substr(pos, semi - pos);
      const size_t colon = decl.find(':');
      if (colon != std::string_view::npos) {
        const std::string pn = lower(trim(decl.substr(0, colon)));
        const std::string pv = lower(trim(decl.substr(colon + 1)));
        if (pn == "display") {
          r.display_none = pv == "none";
        } else if (pn == "opacity") {
          r.opacity_zero = parse_num(pv, 1.0) <= 0.001;
        } else {
          apply_prop(r.style, pn, pv);
        }
      }
      pos = semi + 1;
    }
  }
  if (r.style.stroke_width <= 0.0001) r.style.stroke = false;
  return r;
}

// ---- transform parsing

Matrix parse_transform(std::string_view s) {
  Matrix total;
  const std::string buf(s);
  size_t i = 0;
  while (i < buf.size()) {
    while (i < buf.size() && (is_ws(buf[i]) || buf[i] == ',')) ++i;
    const size_t name_start = i;
    while (i < buf.size() && ((buf[i] >= 'a' && buf[i] <= 'z') || (buf[i] >= 'A' && buf[i] <= 'Z'))) ++i;
    if (i == name_start) {
      ++i;
      continue;
    }
    const std::string name = lower(std::string_view(buf).substr(name_start, i - name_start));
    while (i < buf.size() && buf[i] != '(') ++i;
    if (i >= buf.size()) break;
    ++i;
    const size_t close = buf.find(')', i);
    const size_t end = close == std::string::npos ? buf.size() : close;
    const std::vector<double> a = parse_numbers(std::string_view(buf).substr(i, end - i));
    i = close == std::string::npos ? buf.size() : close + 1;
    Matrix m;
    if (name == "matrix" && a.size() >= 6) {
      m.a = a[0]; m.b = a[1]; m.c = a[2]; m.d = a[3]; m.e = a[4]; m.f = a[5];
    } else if (name == "translate" && !a.empty()) {
      m.e = a[0];
      m.f = a.size() > 1 ? a[1] : 0.0;
    } else if (name == "scale" && !a.empty()) {
      m.a = a[0];
      m.d = a.size() > 1 ? a[1] : a[0];
    } else if (name == "rotate" && !a.empty()) {
      const double rad = a[0] * kPi / 180.0;
      const double cs = std::cos(rad);
      const double sn = std::sin(rad);
      Matrix rot;
      rot.a = cs; rot.b = sn; rot.c = -sn; rot.d = cs;
      if (a.size() >= 3) {
        Matrix t1; t1.e = a[1]; t1.f = a[2];
        Matrix t2; t2.e = -a[1]; t2.f = -a[2];
        m = compose(compose(t1, rot), t2);
      } else {
        m = rot;
      }
    } else if (name == "skewx" && !a.empty()) {
      m.c = std::tan(a[0] * kPi / 180.0);
    } else if (name == "skewy" && !a.empty()) {
      m.b = std::tan(a[0] * kPi / 180.0);
    }
    total = compose(total, m);
  }
  return total;
}

// ---- geometry

void flatten_cubic(std::vector<Pt>& out, Pt p0, Pt p1, Pt p2, Pt p3, int n) {
  for (int i = 1; i <= n; ++i) {
    const double t = static_cast<double>(i) / n;
    const double mt = 1.0 - t;
    const double x = mt * mt * mt * p0.x + 3 * mt * mt * t * p1.x + 3 * mt * t * t * p2.x + t * t * t * p3.x;
    const double y = mt * mt * mt * p0.y + 3 * mt * mt * t * p1.y + 3 * mt * t * t * p2.y + t * t * t * p3.y;
    out.push_back(Pt{x, y});
  }
}

void flatten_quad(std::vector<Pt>& out, Pt p0, Pt p1, Pt p2, int n) {
  for (int i = 1; i <= n; ++i) {
    const double t = static_cast<double>(i) / n;
    const double mt = 1.0 - t;
    const double x = mt * mt * p0.x + 2 * mt * t * p1.x + t * t * p2.x;
    const double y = mt * mt * p0.y + 2 * mt * t * p1.y + t * t * p2.y;
    out.push_back(Pt{x, y});
  }
}

void flatten_arc(std::vector<Pt>& out, Pt p0, double rx, double ry, double rot_deg, bool large, bool sweep, Pt p1) {
  if (rx == 0.0 || ry == 0.0 || (std::fabs(p0.x - p1.x) < 1e-12 && std::fabs(p0.y - p1.y) < 1e-12)) {
    out.push_back(p1);
    return;
  }
  rx = std::fabs(rx);
  ry = std::fabs(ry);
  const double phi = rot_deg * kPi / 180.0;
  const double cp = std::cos(phi);
  const double sp = std::sin(phi);
  const double dx = (p0.x - p1.x) / 2.0;
  const double dy = (p0.y - p1.y) / 2.0;
  const double x1p = cp * dx + sp * dy;
  const double y1p = -sp * dx + cp * dy;
  const double lam = (x1p * x1p) / (rx * rx) + (y1p * y1p) / (ry * ry);
  if (lam > 1.0) {
    const double s = std::sqrt(lam);
    rx *= s;
    ry *= s;
  }
  const double rx2 = rx * rx;
  const double ry2 = ry * ry;
  const double x1p2 = x1p * x1p;
  const double y1p2 = y1p * y1p;
  const double num = rx2 * ry2 - rx2 * y1p2 - ry2 * x1p2;
  const double den = rx2 * y1p2 + ry2 * x1p2;
  double coef = den > 0.0 ? std::sqrt(std::max(0.0, num / den)) : 0.0;
  if (large == sweep) coef = -coef;
  const double cxp = coef * (rx * y1p / ry);
  const double cyp = coef * (-ry * x1p / rx);
  const double cx = cp * cxp - sp * cyp + (p0.x + p1.x) / 2.0;
  const double cy = sp * cxp + cp * cyp + (p0.y + p1.y) / 2.0;
  auto vec_angle = [](double ux, double uy, double vx, double vy) {
    const double dot = ux * vx + uy * vy;
    const double len = std::sqrt((ux * ux + uy * uy) * (vx * vx + vy * vy));
    double ang = len > 0.0 ? std::acos(std::max(-1.0, std::min(1.0, dot / len))) : 0.0;
    if (ux * vy - uy * vx < 0.0) ang = -ang;
    return ang;
  };
  const double theta1 = vec_angle(1.0, 0.0, (x1p - cxp) / rx, (y1p - cyp) / ry);
  double dtheta = vec_angle((x1p - cxp) / rx, (y1p - cyp) / ry, (-x1p - cxp) / rx, (-y1p - cyp) / ry);
  if (!sweep && dtheta > 0.0) dtheta -= 2.0 * kPi;
  if (sweep && dtheta < 0.0) dtheta += 2.0 * kPi;
  const int n = std::max(4, static_cast<int>(std::ceil(std::fabs(dtheta) / (kPi / 12.0))));
  for (int i = 1; i <= n; ++i) {
    const double t = theta1 + dtheta * static_cast<double>(i) / n;
    const double ex = rx * std::cos(t);
    const double ey = ry * std::sin(t);
    out.push_back(Pt{cx + ex * cp - ey * sp, cy + ex * sp + ey * cp});
  }
}

Shape parse_path(std::string_view d) {
  Shape shape;
  Subpath cur;
  bool have_cur = false;
  Pt cp{0, 0};
  Pt start{0, 0};
  Pt last_cubic_ctrl{0, 0};
  Pt last_quad_ctrl{0, 0};
  char prev_cmd = 0;
  auto flush = [&]() {
    if (have_cur && cur.pts.size() >= 2) shape.push_back(cur);
    cur = Subpath{};
    have_cur = false;
  };
  auto start_sub = [&](Pt p) {
    flush();
    cur = Subpath{};
    cur.pts.push_back(p);
    have_cur = true;
    start = p;
    cp = p;
  };

  const std::string buf(d);
  const char* p = buf.c_str();
  const char* end = p + buf.size();
  auto skip_sep = [&]() {
    while (p < end && (is_ws(*p) || *p == ',')) ++p;
  };
  auto next_num = [&](double& v) -> bool {
    skip_sep();
    if (p >= end) return false;
    return next_number(p, end, v);
  };
  auto next_flag = [&](bool& v) -> bool {
    skip_sep();
    if (*p != '0' && *p != '1') return false;
    v = *p == '1';
    ++p;
    return true;
  };
  char cmd = 0;
  for (int guard = 0; guard < 100000; ++guard) {
    skip_sep();
    if (*p == 0) break;
    const char c = *p;
    const char lower_c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    if (lower_c == 'm' || lower_c == 'l' || lower_c == 'h' || lower_c == 'v' || lower_c == 'c' || lower_c == 's' ||
        lower_c == 'q' || lower_c == 't' || lower_c == 'a' || lower_c == 'z') {
      cmd = c;
      ++p;
    } else if (cmd == 0) {
      ++p;
      continue;
    }
    const bool rel = cmd >= 'a' && cmd <= 'z';
    const char base_cmd = rel ? static_cast<char>(cmd - 'a' + 'A') : cmd;
    auto ox = [&](double x) { return rel ? cp.x + x : x; };
    auto oy = [&](double y) { return rel ? cp.y + y : y; };
    if (base_cmd == 'Z') {
      if (have_cur) {
        cp = start;
        cur.closed = true;
        if (!cur.pts.empty() && (std::fabs(cur.pts.back().x - start.x) > 1e-9 || std::fabs(cur.pts.back().y - start.y) > 1e-9)) {
          cur.pts.push_back(start);
        }
        flush();
      }
      prev_cmd = 'Z';
      cmd = 0;
      continue;
    }
    if (base_cmd == 'M') {
      double x = 0, y = 0;
      if (!next_num(x) || !next_num(y)) break;
      const Pt np{ox(x), oy(y)};
      start_sub(np);
      prev_cmd = 'M';
      cmd = rel ? 'l' : 'L';
      continue;
    }
    if (base_cmd == 'L') {
      double x = 0, y = 0;
      if (!next_num(x) || !next_num(y)) break;
      if (!have_cur) start_sub(cp);
      cp = Pt{ox(x), oy(y)};
      cur.pts.push_back(cp);
      prev_cmd = 'L';
      continue;
    }
    if (base_cmd == 'H') {
      double x = 0;
      if (!next_num(x)) break;
      if (!have_cur) start_sub(cp);
      cp.x = rel ? cp.x + x : x;
      cur.pts.push_back(cp);
      prev_cmd = 'H';
      continue;
    }
    if (base_cmd == 'V') {
      double y = 0;
      if (!next_num(y)) break;
      if (!have_cur) start_sub(cp);
      cp.y = rel ? cp.y + y : y;
      cur.pts.push_back(cp);
      prev_cmd = 'V';
      continue;
    }
    if (base_cmd == 'C') {
      double x1, y1, x2, y2, x, y;
      if (!next_num(x1) || !next_num(y1) || !next_num(x2) || !next_num(y2) || !next_num(x) || !next_num(y)) break;
      if (!have_cur) start_sub(cp);
      const Pt c1{ox(x1), oy(y1)};
      const Pt c2{ox(x2), oy(y2)};
      const Pt np{ox(x), oy(y)};
      flatten_cubic(cur.pts, cp, c1, c2, np, 16);
      last_cubic_ctrl = c2;
      cp = np;
      prev_cmd = 'C';
      continue;
    }
    if (base_cmd == 'S') {
      double x2, y2, x, y;
      if (!next_num(x2) || !next_num(y2) || !next_num(x) || !next_num(y)) break;
      if (!have_cur) start_sub(cp);
      const Pt c1 = (prev_cmd == 'C' || prev_cmd == 'S') ? Pt{2 * cp.x - last_cubic_ctrl.x, 2 * cp.y - last_cubic_ctrl.y} : cp;
      const Pt c2{ox(x2), oy(y2)};
      const Pt np{ox(x), oy(y)};
      flatten_cubic(cur.pts, cp, c1, c2, np, 16);
      last_cubic_ctrl = c2;
      cp = np;
      prev_cmd = 'S';
      continue;
    }
    if (base_cmd == 'Q') {
      double x1, y1, x, y;
      if (!next_num(x1) || !next_num(y1) || !next_num(x) || !next_num(y)) break;
      if (!have_cur) start_sub(cp);
      const Pt c1{ox(x1), oy(y1)};
      const Pt np{ox(x), oy(y)};
      flatten_quad(cur.pts, cp, c1, np, 12);
      last_quad_ctrl = c1;
      cp = np;
      prev_cmd = 'Q';
      continue;
    }
    if (base_cmd == 'T') {
      double x, y;
      if (!next_num(x) || !next_num(y)) break;
      if (!have_cur) start_sub(cp);
      const Pt c1 = (prev_cmd == 'Q' || prev_cmd == 'T') ? Pt{2 * cp.x - last_quad_ctrl.x, 2 * cp.y - last_quad_ctrl.y} : cp;
      const Pt np{ox(x), oy(y)};
      flatten_quad(cur.pts, cp, c1, np, 12);
      last_quad_ctrl = c1;
      cp = np;
      prev_cmd = 'T';
      continue;
    }
    if (base_cmd == 'A') {
      double rx, ry, rot, x, y;
      bool large = false, sweep = false;
      if (!next_num(rx) || !next_num(ry) || !next_num(rot) || !next_flag(large) || !next_flag(sweep) || !next_num(x) ||
          !next_num(y)) {
        break;
      }
      if (!have_cur) start_sub(cp);
      const Pt np{ox(x), oy(y)};
      flatten_arc(cur.pts, cp, rx, ry, rot, large, sweep, np);
      cp = np;
      prev_cmd = 'A';
      continue;
    }
    break;
  }
  flush();
  return shape;
}

Shape transform_shape(const Shape& in, const Matrix& m) {
  Shape out = in;
  for (auto& sp : out) {
    for (auto& p : sp.pts) p = apply(m, p);
  }
  return out;
}

void add_rect(Shape& s, double x, double y, double w, double h) {
  if (w <= 0.0 || h <= 0.0) return;
  Subpath sp;
  sp.closed = true;
  sp.pts = {Pt{x, y}, Pt{x + w, y}, Pt{x + w, y + h}, Pt{x, y + h}};
  s.push_back(std::move(sp));
}

void add_ellipse(Shape& s, double cx, double cy, double rx, double ry, int n = 48) {
  if (rx <= 0.0 || ry <= 0.0) return;
  Subpath sp;
  sp.closed = true;
  for (int i = 0; i < n; ++i) {
    const double a = 2.0 * kPi * static_cast<double>(i) / n;
    sp.pts.push_back(Pt{cx + rx * std::cos(a), cy + ry * std::sin(a)});
  }
  s.push_back(std::move(sp));
}

// ---- rasterizer

class Raster {
 public:
  Raster(int dot_w, int dot_h)
      : w_(dot_w), h_(dot_h), bits_(static_cast<size_t>(dot_w) * static_cast<size_t>(dot_h), 0) {}
  explicit Raster(image::Image* img)
      : w_(img != nullptr ? img->width : 0), h_(img != nullptr ? img->height : 0), img_(img) {}

  void set_paint(uint32_t rgb, double alpha) {
    pr_ = static_cast<uint8_t>((rgb >> 16) & 0xFF);
    pg_ = static_cast<uint8_t>((rgb >> 8) & 0xFF);
    pb_ = static_cast<uint8_t>(rgb & 0xFF);
    pa_ = static_cast<uint8_t>(std::clamp(alpha, 0.0, 1.0) * 255.0 + 0.5);
  }

  void fill(const Shape& shape, bool even_odd) {
    double miny = 1e30, maxy = -1e30;
    double minx = 1e30, maxx = -1e30;
    for (const auto& sp : shape) {
      for (const auto& p : sp.pts) {
        minx = std::min(minx, p.x); maxx = std::max(maxx, p.x);
        miny = std::min(miny, p.y); maxy = std::max(maxy, p.y);
      }
    }
    if (minx > maxx) return;
    const int y0 = std::max(0, static_cast<int>(std::floor(miny)) - 1);
    const int y1 = std::min(h_ - 1, static_cast<int>(std::ceil(maxy)) + 1);
    bool any = false;
    std::vector<std::pair<double, int>> xs;
    for (int y = y0; y <= y1; ++y) {
      const double sy = static_cast<double>(y) + 0.5;
      xs.clear();
      for (const auto& sp : shape) {
        const size_t n = sp.pts.size();
        if (n < 3) continue;
        for (size_t i = 0; i < n; ++i) {
          const Pt a = sp.pts[i];
          const Pt b = sp.pts[(i + 1) % n];
          if ((a.y <= sy && b.y > sy) || (b.y <= sy && a.y > sy)) {
            const double t = (sy - a.y) / (b.y - a.y);
            xs.emplace_back(a.x + t * (b.x - a.x), b.y > a.y ? 1 : -1);
          }
        }
      }
      if (xs.empty()) continue;
      std::sort(xs.begin(), xs.end(), [](const auto& l, const auto& r) { return l.first < r.first; });
      if (even_odd) {
        for (size_t i = 0; i + 1 < xs.size(); i += 2) {
          const int xa = std::max(0, static_cast<int>(std::ceil(xs[i].first - 0.5)));
          const int xb = std::min(w_ - 1, static_cast<int>(std::floor(xs[i + 1].first - 0.500001)));
          for (int x = xa; x <= xb; ++x) { paint(x, y); any = true; }
        }
      } else {
        int winding = 0;
        for (size_t i = 0; i + 1 < xs.size(); ++i) {
          winding += xs[i].second;
          if (winding != 0) {
            const int xa = std::max(0, static_cast<int>(std::ceil(xs[i].first - 0.5)));
            const int xb = std::min(w_ - 1, static_cast<int>(std::floor(xs[i + 1].first - 0.500001)));
            for (int x = xa; x <= xb; ++x) { paint(x, y); any = true; }
          }
        }
      }
    }
    if (!any) {
      const int cx = static_cast<int>(std::floor((minx + maxx) * 0.5));
      const int cy = static_cast<int>(std::floor((miny + maxy) * 0.5));
      if (cx >= 0 && cy >= 0 && cx < w_ && cy < h_) paint(cx, cy);
    }
  }

  void stroke(const Shape& shape, double radius) {
    radius = std::max(0.5, radius);
    for (const auto& sp : shape) {
      const size_t n = sp.pts.size();
      if (n < 2) continue;
      const size_t count = sp.closed ? n : n - 1;
      for (size_t i = 0; i < count; ++i) {
        const Pt a = sp.pts[i];
        const Pt b = sp.pts[(i + 1) % n];
        const double dx = b.x - a.x;
        const double dy = b.y - a.y;
        const double len = std::sqrt(dx * dx + dy * dy);
        const int steps = std::max(1, static_cast<int>(std::ceil(len / 0.5)));
        for (int s = 0; s <= steps; ++s) {
          const double t = steps == 0 ? 0.0 : static_cast<double>(s) / steps;
          stamp(a.x + dx * t, a.y + dy * t, radius);
        }
      }
    }
  }

  int width() const { return w_; }
  int height() const { return h_; }
  bool touched() const { return touched_; }
  bool at(int x, int y) const {
    if (x < 0 || y < 0 || x >= w_ || y >= h_) return false;
    return bits_[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)] != 0;
  }

 private:
  void set_bit(int x, int y) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
    bits_[static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)] = 1;
  }

  void paint(int x, int y) {
    if (x < 0 || y < 0 || x >= w_ || y >= h_) return;
    if (img_ == nullptr) {
      set_bit(x, y);
      touched_ = true;
      return;
    }
    if (pa_ == 0) return;
    touched_ = true;
    uint8_t* d = &img_->rgba[(static_cast<size_t>(y) * static_cast<size_t>(w_) + static_cast<size_t>(x)) * 4];
    const double sa = static_cast<double>(pa_) / 255.0;
    const double da = static_cast<double>(d[3]) / 255.0;
    const double oa = sa + da * (1.0 - sa);
    if (oa <= 0.0) return;
    auto mix = [&](uint8_t src, uint8_t dst) {
      const double v = (static_cast<double>(src) * sa + static_cast<double>(dst) * da * (1.0 - sa)) / oa;
      return static_cast<uint8_t>(std::clamp(v + 0.5, 0.0, 255.0));
    };
    d[0] = mix(pr_, d[0]);
    d[1] = mix(pg_, d[1]);
    d[2] = mix(pb_, d[2]);
    d[3] = static_cast<uint8_t>(std::clamp(oa * 255.0 + 0.5, 0.0, 255.0));
  }

  void stamp(double cx, double cy, double radius) {
    if (radius <= 0.5) {
      paint(static_cast<int>(std::floor(cx)), static_cast<int>(std::floor(cy)));
      return;
    }
    const int r = static_cast<int>(std::ceil(radius));
    const int x0 = static_cast<int>(std::floor(cx));
    const int y0 = static_cast<int>(std::floor(cy));
    for (int y = y0 - r; y <= y0 + r; ++y) {
      for (int x = x0 - r; x <= x0 + r; ++x) {
        const double ddx = static_cast<double>(x) + 0.5 - cx;
        const double ddy = static_cast<double>(y) + 0.5 - cy;
        if (ddx * ddx + ddy * ddy <= radius * radius) paint(x, y);
      }
    }
  }

  int w_ = 0;
  int h_ = 0;
  std::vector<uint8_t> bits_;
  image::Image* img_ = nullptr;
  bool touched_ = false;
  uint8_t pr_ = 0, pg_ = 0, pb_ = 0, pa_ = 255;
};

struct TextItem {
  double x = 0;
  double y = 0;
  std::string text;
  double font_size = 16;
  int anchor = 0;
};

void append_utf8_cp(std::string& out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

class Renderer {
 public:
  explicit Renderer(int max_cols) : max_cols_(max_cols) {}

  // Rasterizes the SVG into out (already-sized RGBA buffer) using fill/stroke
  // colours. Returns true when at least one pixel was painted.
  bool render_image(const El& root, int out_w, int out_h, image::Image& out) {
    if (out_w < 1 || out_h < 1) return false;
    double vb_x = 0, vb_y = 0, vb_w = 300, vb_h = 150;
    parse_viewbox(root, vb_x, vb_y, vb_w, vb_h);
    vb_x_ = vb_x; vb_y_ = vb_y; vb_w_ = vb_w; vb_h_ = vb_h;
    cols_ = 0; rows_ = 0;
    dot_w_ = out_w; dot_h_ = out_h;
    out.width = out_w; out.height = out_h;
    out.rgba.assign(static_cast<size_t>(out_w) * static_cast<size_t>(out_h) * 4, 0);
    ids_.clear();
    texts_.clear();
    fill_ids(root);
    Raster r(&out);
    raster_ = &r;
    raster_->set_paint(0x000000, 1.0);
    rasterize(root, view_matrix(root, static_cast<double>(out_w), static_cast<double>(out_h)), Style{}, 0);
    raster_ = nullptr;
    return r.touched();
  }

  std::string render(const El& root) {
    double vb_x = 0, vb_y = 0, vb_w = 300, vb_h = 150;
    parse_viewbox(root, vb_x, vb_y, vb_w, vb_h);
    vb_x_ = vb_x; vb_y_ = vb_y; vb_w_ = vb_w; vb_h_ = vb_h;

    cols_ = max_cols_;
    if (cols_ <= 0) cols_ = 60;
    if (cols_ < 8) cols_ = 8;
    if (cols_ > 120) cols_ = 120;
    rows_ = std::max(1, static_cast<int>(std::llround(static_cast<double>(cols_) * vb_h / (2.0 * vb_w))));
    if (rows_ > 120) {
      rows_ = 120;
      cols_ = std::max(8, static_cast<int>(std::llround(2.0 * static_cast<double>(rows_) * vb_w / vb_h)));
      if (cols_ > max_cols_ && max_cols_ >= 8) cols_ = max_cols_;
      rows_ = std::max(1, static_cast<int>(std::llround(static_cast<double>(cols_) * vb_h / (2.0 * vb_w))));
    }
    dot_w_ = cols_ * 2;
    dot_h_ = rows_ * 4;

    Raster r(dot_w_, dot_h_);
    raster_ = &r;
    fill_ids(root);

    // ViewBox -> dot grid matrix (preserveAspectRatio).
    const Matrix v = view_matrix(root, static_cast<double>(dot_w_), static_cast<double>(dot_h_));
    rasterize(root, v, Style{}, 0);
    raster_ = nullptr;
    stamp_texts();

    std::vector<std::string> lines(static_cast<size_t>(rows_));
    for (int row = 0; row < rows_; ++row) {
      std::string line;
      for (int col = 0; col < cols_; ++col) {
        const std::string& ov = overlay_[static_cast<size_t>(row) * static_cast<size_t>(cols_) + static_cast<size_t>(col)];
        if (!ov.empty()) {
          line += ov;
          continue;
        }
        unsigned mask = 0;
        const int bx = col * 2;
        const int by = row * 4;
        if (r.at(bx, by)) mask |= 0x01;
        if (r.at(bx, by + 1)) mask |= 0x02;
        if (r.at(bx, by + 2)) mask |= 0x04;
        if (r.at(bx, by + 3)) mask |= 0x40;
        if (r.at(bx + 1, by)) mask |= 0x08;
        if (r.at(bx + 1, by + 1)) mask |= 0x10;
        if (r.at(bx + 1, by + 2)) mask |= 0x20;
        if (r.at(bx + 1, by + 3)) mask |= 0x80;
        if (mask == 0xFF) {
          line += "\xE2\x96\x88";  // U+2588 FULL BLOCK
        } else if (mask != 0) {
          append_utf8_cp(line, 0x2800 + mask);
        } else {
          line.push_back(' ');
        }
      }
      while (!line.empty() && line.back() == ' ') line.pop_back();
      lines[static_cast<size_t>(row)] = std::move(line);
    }
    while (!lines.empty() && lines.back().empty()) lines.pop_back();
    std::string out;
    bool any = false;
    for (const auto& l : lines) {
      if (!l.empty()) any = true;
      out += l;
      out.push_back('\n');
    }
    return any ? out : std::string();
  }

 private:
  Matrix view_matrix(const El& root, double dot_w, double dot_h) const {
    Matrix v;
    std::string par = "xMidYMid meet";
    if (const std::string* p = root.attr("preserveAspectRatio")) par = trim(*p);
    if (par.rfind("none", 0) == 0) {
      const double sx = dot_w / vb_w_;
      const double sy = dot_h / vb_h_;
      v.a = sx; v.d = sy; v.e = -vb_x_ * sx; v.f = -vb_y_ * sy;
      return v;
    }
    const double sx = dot_w / vb_w_;
    const double sy = dot_h / vb_h_;
    const bool slice = par.find("slice") != std::string::npos;
    const double s = slice ? std::max(sx, sy) : std::min(sx, sy);
    const double used_w = vb_w_ * s;
    const double used_h = vb_h_ * s;
    double ax = (dot_w - used_w) / 2.0;
    double ay = (dot_h - used_h) / 2.0;
    if (par.find("xMin") != std::string::npos) ax = 0.0;
    else if (par.find("xMax") != std::string::npos) ax = dot_w - used_w;
    if (par.find("YMin") != std::string::npos) ay = 0.0;
    else if (par.find("YMax") != std::string::npos) ay = dot_h - used_h;
    v.a = s; v.d = s; v.e = ax - vb_x_ * s; v.f = ay - vb_y_ * s;
    return v;
  }

  void parse_viewbox(const El& root, double& x, double& y, double& w, double& h) const {
    x = 0; y = 0; w = 0; h = 0;
    if (const std::string* vb = root.attr("viewBox")) {
      const std::vector<double> n = parse_numbers(*vb);
      if (n.size() >= 4 && n[2] > 0.0 && n[3] > 0.0) {
        x = n[0]; y = n[1]; w = n[2]; h = n[3];
        return;
      }
    }
    w = parse_num(root.attr("width") ? *root.attr("width") : "", 300.0);
    h = parse_num(root.attr("height") ? *root.attr("height") : "", 150.0);
    if (w <= 0.0) w = 300.0;
    if (h <= 0.0) h = 150.0;
  }

  void fill_ids(const El& el) {
    if (const std::string* id = el.attr("id")) {
      if (!id->empty() && ids_.find(*id) == ids_.end()) ids_[*id] = &el;
    }
    for (const auto& c : el.children) fill_ids(c);
  }

  bool is_skipped(const std::string& name) const {
    static const char* kSkip[] = {"defs", "symbol", "clippath", "mask", "pattern", "marker", "title", "desc",
                                  "metadata", "style", "script", "lineargradient", "radialgradient", "filter",
                                  "foreignobject"};
    const std::string low = lower(name);
    for (const char* s : kSkip) {
      if (low == s) return true;
    }
    return false;
  }

  void rasterize_children(const El& el, const Matrix& ctm, const Style& parent, int depth) {
    for (const auto& c : el.children) rasterize(c, ctm, parent, depth);
  }

  void rasterize(const El& el, const Matrix& ctm, const Style& parent, int depth) {
    if (depth > 128 || raster_ == nullptr) return;
    if (is_skipped(el.name)) return;
    const Resolved rs = resolve_style(el, parent);
    if (rs.display_none || rs.opacity_zero) return;
    const Style& st = rs.style;

    Matrix my_ctm = ctm;
    if (const std::string* tf = el.attr("transform")) my_ctm = compose(my_ctm, parse_transform(*tf));

    const std::string name = lower(el.name);
    if (name == "g" || name == "a" || name == "switch") {
      rasterize_children(el, my_ctm, st, depth + 1);
      return;
    }
    if (name == "svg") {
      // x/y position nested <svg> viewports; they do not apply to the root.
      Matrix t;
      if (depth > 0) {
        t.e = parse_num(el.attr("x") ? *el.attr("x") : "", 0.0);
        t.f = parse_num(el.attr("y") ? *el.attr("y") : "", 0.0);
      }
      rasterize_children(el, compose(my_ctm, t), st, depth + 1);
      return;
    }
    if (name == "use") {
      std::string href;
      if (const std::string* h = el.attr("href")) href = *h;
      for (const auto& a : el.attrs) {
        if (a.first == "href" && href.empty()) href = a.second;
      }
      if (!href.empty() && href[0] == '#') href.erase(0, 1);
      const auto it = ids_.find(href);
      if (it == ids_.end()) return;
      Matrix t;
      t.e = parse_num(el.attr("x") ? *el.attr("x") : "", 0.0);
      t.f = parse_num(el.attr("y") ? *el.attr("y") : "", 0.0);
      const Matrix uctm = compose(my_ctm, t);
      const El* target = it->second;
      if (lower(target->name) == "symbol") {
        rasterize_children(*target, uctm, st, depth + 1);
      } else {
        rasterize(*target, uctm, st, depth + 1);
      }
      return;
    }
    if (name == "text") {
      if (st.visible && (st.fill || st.stroke)) render_text(el, st, depth);
      return;
    }

    Shape shape;
    if (name == "rect") {
      const double x = parse_num(el.attr("x") ? *el.attr("x") : "", 0.0);
      const double y = parse_num(el.attr("y") ? *el.attr("y") : "", 0.0);
      const double w = parse_num(el.attr("width") ? *el.attr("width") : "", 0.0);
      const double h = parse_num(el.attr("height") ? *el.attr("height") : "", 0.0);
      add_rect(shape, x, y, w, h);
    } else if (name == "circle") {
      const double cx = parse_num(el.attr("cx") ? *el.attr("cx") : "", 0.0);
      const double cy = parse_num(el.attr("cy") ? *el.attr("cy") : "", 0.0);
      const double r = parse_num(el.attr("r") ? *el.attr("r") : "", 0.0);
      add_ellipse(shape, cx, cy, r, r);
    } else if (name == "ellipse") {
      const double cx = parse_num(el.attr("cx") ? *el.attr("cx") : "", 0.0);
      const double cy = parse_num(el.attr("cy") ? *el.attr("cy") : "", 0.0);
      const double rx = parse_num(el.attr("rx") ? *el.attr("rx") : "", 0.0);
      const double ry = parse_num(el.attr("ry") ? *el.attr("ry") : "", 0.0);
      add_ellipse(shape, cx, cy, rx, ry);
    } else if (name == "line") {
      Subpath sp;
      sp.pts.push_back(Pt{parse_num(el.attr("x1") ? *el.attr("x1") : "", 0.0),
                          parse_num(el.attr("y1") ? *el.attr("y1") : "", 0.0)});
      sp.pts.push_back(Pt{parse_num(el.attr("x2") ? *el.attr("x2") : "", 0.0),
                          parse_num(el.attr("y2") ? *el.attr("y2") : "", 0.0)});
      shape.push_back(std::move(sp));
    } else if (name == "polyline" || name == "polygon") {
      if (const std::string* pts = el.attr("points")) {
        const std::vector<double> n = parse_numbers(*pts);
        Subpath sp;
        sp.closed = name == "polygon";
        for (size_t i = 0; i + 1 < n.size(); i += 2) sp.pts.push_back(Pt{n[i], n[i + 1]});
        if (sp.closed && sp.pts.size() >= 3) sp.pts.push_back(sp.pts.front());
        shape.push_back(std::move(sp));
      }
    } else if (name == "path") {
      if (const std::string* d = el.attr("d")) shape = parse_path(*d);
    } else {
      return;
    }
    if (shape.empty()) return;
    const Shape dev = transform_shape(shape, my_ctm);
    const bool paint_fill = st.fill && st.visible;
    const bool paint_stroke = st.stroke && st.visible;
    if (!paint_fill && !paint_stroke) return;
    if (paint_fill) {
      raster_->set_paint(st.fill_rgb, st.fill_opacity);
      raster_->fill(dev, st.even_odd);
    }
    if (paint_stroke) {
      const double scale = matrix_scale(my_ctm);
      raster_->set_paint(st.stroke_rgb, st.stroke_opacity);
      raster_->stroke(dev, st.stroke_width * scale * 0.5);
    }
  }

  void add_text_run(double x, double y, const std::string& text, const Style& st) {
    if (text.empty()) return;
    TextItem item;
    item.x = x;
    item.y = y;
    item.text = text;
    item.font_size = st.font_size;
    item.anchor = st.anchor;
    texts_.push_back(std::move(item));
  }

  void collect_text_children(const El& el, double& cx, double& cy, const Style& parent, std::string& run, int depth) {
    if (depth > 32) return;
    for (const auto& ch : el.children) {
      if (lower(ch.name) == "tspan") {
        const Resolved rs = resolve_style(ch, parent);
        if (rs.display_none || rs.opacity_zero) continue;
        const bool had_x = ch.attr("x") != nullptr;
        const bool had_y = ch.attr("y") != nullptr;
        if (had_x || had_y) {
          add_text_run(cx, cy, run, parent);
          run.clear();
          if (had_x) cx = parse_num(*ch.attr("x"), cx);
          if (had_y) cy = parse_num(*ch.attr("y"), cy);
        }
        if (const std::string* dx = ch.attr("dx")) cx += parse_num(*dx, 0.0);
        if (const std::string* dy = ch.attr("dy")) cy += parse_num(*dy, 0.0);
        if (!ch.text.empty()) run += ch.text;
        collect_text_children(ch, cx, cy, rs.style, run, depth + 1);
      } else {
        collect_text_children(ch, cx, cy, parent, run, depth + 1);
      }
    }
  }

  void render_text(const El& el, const Style& st, int depth) {
    if (depth > 32) return;
    double cx = parse_num(el.attr("x") ? *el.attr("x") : "", 0.0);
    double cy = parse_num(el.attr("y") ? *el.attr("y") : "", 0.0);
    if (const std::string* dx = el.attr("dx")) cx += parse_num(*dx, 0.0);
    if (const std::string* dy = el.attr("dy")) cy += parse_num(*dy, 0.0);
    std::string run = el.text;
    collect_text_children(el, cx, cy, st, run, 0);
    add_text_run(cx, cy, run, st);
  }

  // Number of terminal columns a literal text run occupies: ASCII printable
  // characters only (non-ASCII sequences and controls are not drawn).
  static int text_columns(std::string_view s) {
    int n = 0;
    for (size_t k = 0; k < s.size(); ++k) {
      const unsigned char ch = static_cast<unsigned char>(s[k]);
      if (ch >= 0x80) {
        while (k + 1 < s.size() && (static_cast<unsigned char>(s[k + 1]) & 0xC0) == 0x80) ++k;
        continue;
      }
      if (ch >= 0x20 && ch < 0x7F) ++n;
    }
    return n;
  }

  void stamp_texts() {
    overlay_.assign(static_cast<size_t>(rows_) * static_cast<size_t>(cols_), std::string());
    const double vb_to_col = static_cast<double>(cols_) / vb_w_;
    const double vb_to_row = static_cast<double>(rows_) / vb_h_;
    for (const auto& t : texts_) {
      const double fx = t.x - vb_x_;
      const double fy = t.y - vb_y_;
      int col = static_cast<int>(std::floor(fx * vb_to_col));
      const double ascent = t.font_size * 0.8;
      int row = static_cast<int>(std::floor((fy - ascent) * vb_to_row));
      if (row < 0) row = 0;
      if (row >= rows_) row = rows_ - 1;
      const int width = text_columns(t.text);
      if (t.anchor == 1) col -= width / 2;
      else if (t.anchor == 2) col -= width;
      int off = 0;
      for (size_t k = 0; k < t.text.size(); ++k) {
        const unsigned char ch = static_cast<unsigned char>(t.text[k]);
        if (ch >= 0x80) {
          // Skip the whole UTF-8 sequence: non-ASCII text is not drawn.
          while (k + 1 < t.text.size() && (static_cast<unsigned char>(t.text[k + 1]) & 0xC0) == 0x80) ++k;
          continue;
        }
        if (ch < 0x20 || ch >= 0x7F) continue;
        const int cc = col + off;
        ++off;
        if (cc < 0 || cc >= cols_) continue;
        overlay_[static_cast<size_t>(row) * static_cast<size_t>(cols_) + static_cast<size_t>(cc)].assign(1, static_cast<char>(ch));
      }
    }
  }

  int max_cols_;
  int cols_ = 60;
  int rows_ = 1;
  int dot_w_ = 120;
  int dot_h_ = 4;
  double vb_x_ = 0;
  double vb_y_ = 0;
  double vb_w_ = 300;
  double vb_h_ = 150;
  Raster* raster_ = nullptr;
  std::unordered_map<std::string, const El*> ids_;
  std::vector<TextItem> texts_;
  std::vector<std::string> overlay_;
};

std::string render_el(const El& el, int max_cols) {
  if (lower(el.name) != "svg") return {};
  Renderer r(max_cols);
  return r.render(el);
}

}  // namespace

bool looks_like_svg(std::string_view data) {
  // Skip a UTF-8 BOM, whitespace, XML declaration / comments / doctype.
  size_t i = 0;
  if (data.size() >= 3 && static_cast<unsigned char>(data[0]) == 0xEF &&
      static_cast<unsigned char>(data[1]) == 0xBB && static_cast<unsigned char>(data[2]) == 0xBF) {
    i = 3;
  }
  while (i < data.size() && is_ws(data[i])) ++i;
  for (int guard = 0; guard < 8; ++guard) {
    if (i >= data.size()) return false;
    if (data[i] == '<') {
      if (data.compare(i, 4, "<!--") == 0) {
        const size_t end = data.find("-->", i + 4);
        if (end == std::string_view::npos) return false;
        i = end + 3;
      } else if (data.compare(i, 2, "<?") == 0) {
        const size_t end = data.find("?>", i + 2);
        if (end == std::string_view::npos) return false;
        i = end + 2;
      } else if (data.compare(i, 2, "<!") == 0) {
        const size_t end = data.find('>', i + 2);
        if (end == std::string_view::npos) return false;
        i = end + 1;
      } else {
        size_t j = i + 1;
        while (j < data.size() && is_ws(data[j])) ++j;
        if (j < data.size() && data[j] == '/') ++j;
        const size_t start = j;
        while (j < data.size() && ((data[j] >= 'a' && data[j] <= 'z') ||
                                   (data[j] >= 'A' && data[j] <= 'Z') ||
                                   (data[j] >= '0' && data[j] <= '9') ||
                                   data[j] == ':' || data[j] == '_' || data[j] == '-')) ++j;
        const std::string name = lower(data.substr(start, j - start));
        return name == "svg";
      }
    }
    while (i < data.size() && is_ws(data[i])) ++i;
  }
  return false;
}

bool decode_image(std::string_view data, image::Image& out, std::string& err) {
  out = image::Image{};
  err.clear();
  if (data.empty()) {
    err = "empty SVG";
    return false;
  }
  xml::Document doc = xml::parse(data);
  if (doc.root == nullptr) {
    err = "invalid SVG";
    return false;
  }
  const xml::Node* node = nullptr;
  struct Find {
    static const xml::Node* run(const xml::Node* n) {
      if (n == nullptr || n->type != xml::NodeType::Element) return nullptr;
      if (lower(n->name) == "svg") return n;
      for (const auto& c : n->children) {
        if (const xml::Node* r = run(c.get())) return r;
      }
      return nullptr;
    }
  };
  node = Find::run(doc.root.get());
  if (node == nullptr) {
    err = "not an SVG document";
    return false;
  }
  const El root = from_xml(*node);
  double vb_x = 0, vb_y = 0, vb_w = 300, vb_h = 150;
  bool have_vb = false;
  if (const std::string* vb = root.attr("viewBox")) {
    const std::vector<double> n = parse_numbers(*vb);
    if (n.size() >= 4 && n[2] > 0.0 && n[3] > 0.0) {
      vb_x = n[0]; vb_y = n[1]; vb_w = n[2]; vb_h = n[3];
      have_vb = true;
    }
  }
  auto dim = [](const std::string* raw, double fallback) {
    if (raw == nullptr) return fallback;
    std::string v = lower(trim(*raw));
    // Strip common CSS units; only px (unitless) is meaningful here.
    double scale = 1.0;
    if (v.size() > 2 && v.compare(v.size() - 2, 2, "px") == 0) v.erase(v.size() - 2);
    else if (v.size() > 2 && v.compare(v.size() - 2, 2, "pt") == 0) { v.erase(v.size() - 2); scale = 96.0 / 72.0; }
    else if (v.size() > 2 && v.compare(v.size() - 2, 2, "em") == 0) { v.erase(v.size() - 2); scale = 16.0; }
    else if (v.size() > 1 && v.back() == '%') { return fallback; }
    const double n = parse_num(v, 0.0);
    return n > 0.0 ? n * scale : fallback;
  };
  double w = dim(root.attr("width"), have_vb ? vb_w : 300.0);
  double h = dim(root.attr("height"), have_vb ? vb_h : 150.0);
  if (!(root.attr("width") != nullptr && parse_num(lower(trim(*root.attr("width"))), 0.0) > 0.0) &&
      root.attr("height") != nullptr && h > 0.0 && have_vb) {
    w = h * vb_w / vb_h;
  } else if (root.attr("width") != nullptr && root.attr("height") == nullptr &&
             parse_num(lower(trim(*root.attr("width"))), 0.0) > 0.0 && have_vb) {
    h = w * vb_h / vb_w;
  }
  int iw = static_cast<int>(std::lround(w));
  int ih = static_cast<int>(std::lround(h));
  if (iw < 1) iw = 1;
  if (ih < 1) ih = 1;
  // Cap the raster resolution while preserving the aspect ratio. Keep tall
  // sprite sheets (for example 176x811 CSS sprites) at their native size.
  const int kMaxDim = 1024;
  if (iw > kMaxDim || ih > kMaxDim) {
    const double s = static_cast<double>(kMaxDim) / static_cast<double>(std::max(iw, ih));
    iw = std::max(1, static_cast<int>(std::lround(iw * s)));
    ih = std::max(1, static_cast<int>(std::lround(ih * s)));
  }
  if (iw > image::kMaxDimension || ih > image::kMaxDimension ||
      static_cast<size_t>(iw) * static_cast<size_t>(ih) > image::kMaxPixels) {
    err = "SVG too large";
    return false;
  }
  Renderer r(60);
  if (!r.render_image(root, iw, ih, out)) {
    out = image::Image{};
    err = "empty SVG";
    return false;
  }
  (void)vb_x; (void)vb_y;
  return true;
}

std::string render_xml(const xml::Node& root, int max_cols) {
  if (!root.is_element()) return {};
  return render_el(from_xml(root), max_cols);
}

std::string render_xml_document(const xml::Node* document_root, int max_cols) {
  if (document_root == nullptr) return {};
  const xml::Node* svg = nullptr;
  struct Find {
    static const xml::Node* run(const xml::Node* n) {
      if (n == nullptr || n->type != xml::NodeType::Element) return nullptr;
      if (lower(n->name) == "svg") return n;
      for (const auto& c : n->children) {
        if (const xml::Node* r = run(c.get())) return r;
      }
      return nullptr;
    }
  };
  svg = Find::run(document_root);
  if (svg == nullptr) return {};
  return render_xml(*svg, max_cols);
}

std::string render_html(const html::Node& svg_root, int max_cols) {
  if (svg_root.type != html::NodeType::Element || lower(svg_root.name) != "svg") return {};
  return render_el(from_html(svg_root), max_cols);
}

}  // namespace btui::svg
