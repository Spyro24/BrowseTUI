#include "html/style_internal.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

namespace btui::html::detail {

bool parse_css_url_or_none(std::string_view value, bool& is_none, std::string& url) {
  is_none = false;
  url.clear();
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  if (ieq(v, "none")) {
    is_none = true;
    return true;
  }
  if (v.size() > 11 && ieq(v.substr(0, 10), "image-set(") && v.back() == ')') {
    const std::string_view inner = trim_sv(v.substr(10, v.size() - 11));
    for (const std::string_view raw_cand : split_top_level(inner, ',')) {
      const auto toks = split_top_level_ws(raw_cand);
      if (toks.empty()) continue;
      const std::string_view first = trim_sv(toks[0]);
      bool dummy_none = false;
      std::string candidate_url;
      if (parse_css_url_or_none(first, dummy_none, candidate_url) && !dummy_none && !candidate_url.empty()) {
        url = std::move(candidate_url);
        return true;
      }
      if (!first.empty() && (first.front() == '"' || first.front() == '\'')) {
        std::string decoded;
        if (parse_css_symbol_token(first, false, decoded) && !decoded.empty()) {
          url = std::move(decoded);
          return true;
        }
      }
    }
    return false;
  }
  if (v.size() < 5 || !ieq(v.substr(0, 4), "url(")) return false;
  size_t i = 4;
  while (i < v.size() && is_ws(v[i])) ++i;
  if (i >= v.size()) return false;
  std::string raw;
  if (v[i] == '"' || v[i] == '\'') {
    const char q = v[i++];
    bool closed = false;
    while (i < v.size()) {
      const char c = v[i++];
      if (c == '\\' && i < v.size()) {
        const char n = v[i++];
        if (n == q || n == '\\') raw.push_back(n);
        else {
          raw.push_back('\\');
          raw.push_back(n);
        }
      } else if (c == q) {
        closed = true;
        break;
      } else {
        raw.push_back(c);
      }
    }
    if (!closed) return false;
    while (i < v.size() && is_ws(v[i])) ++i;
    if (i >= v.size() || v[i] != ')') return false;
    ++i;
    while (i < v.size() && is_ws(v[i])) ++i;
    if (i != v.size()) return false;
    raw = std::string(trim_sv(raw));
  } else {
    const size_t close = v.find(')', i);
    if (close == std::string_view::npos) return false;
    size_t a = i;
    while (a < close && is_ws(v[a])) ++a;
    size_t b = close;
    while (b > a && is_ws(v[b - 1])) --b;
    for (size_t k = a; k < b; ++k) {
      const char c = v[k];
      if (is_ws(c) || c == '"' || c == '\'' || c == '(') return false;
    }
    raw = std::string(v.substr(a, b - a));
    size_t after = close + 1;
    while (after < v.size() && is_ws(v[after])) ++after;
    if (after != v.size()) return false;
  }
  if (raw.empty()) return false;
  url = std::move(raw);
  return true;
}

namespace {

bool parse_plain_number(std::string_view t, double& v) {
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
  if (!digits || i != t.size()) return false;
  v = whole + frac;
  if (neg) v = -v;
  return true;
}

bool parse_integer(std::string_view t, int& out) {
  double d = 0;
  if (!parse_plain_number(t, d)) return false;
  out = static_cast<int>(std::lround(d));
  return true;
}

bool parse_filter_amount(std::string_view arg, double def, bool clamp_unit, double& out) {
  arg = trim_sv(arg);
  if (arg.empty()) {
    out = def;
    return true;
  }
  double n = 0.0;
  if (arg.back() == '%') {
    if (!parse_plain_number(arg.substr(0, arg.size() - 1), n)) return false;
    n /= 100.0;
  } else if (!parse_plain_number(arg, n)) {
    return false;
  }
  if (clamp_unit) n = std::clamp(n, 0.0, 1.0);
  else if (n < 0.0) n = 0.0;
  out = n;
  return true;
}

bool parse_filter_angle(std::string_view arg, double& deg) {
  arg = trim_sv(arg);
  if (arg.empty()) {
    deg = 0.0;
    return true;
  }
  std::string lo = lower_str(arg);
  double n = 0.0;
  if (lo.size() > 3 && lo.compare(lo.size() - 3, 3, "deg") == 0) {
    if (!parse_plain_number(arg.substr(0, arg.size() - 3), n)) return false;
  } else if (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "grad") == 0) {
    if (!parse_plain_number(arg.substr(0, arg.size() - 4), n)) return false;
    n *= 0.9;
  } else if (lo.size() > 3 && lo.compare(lo.size() - 3, 3, "rad") == 0) {
    if (!parse_plain_number(arg.substr(0, arg.size() - 3), n)) return false;
    n *= 180.0 / 3.14159265358979323846;
  } else if (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "turn") == 0) {
    if (!parse_plain_number(arg.substr(0, arg.size() - 4), n)) return false;
    n *= 360.0;
  } else if (!parse_plain_number(arg, n)) {
    return false;
  }
  deg = n;
  return true;
}

bool parse_filter_list(std::string_view value, std::vector<FilterFunction>& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  if (ieq(v, "none")) {
    out.clear();
    return true;
  }
  out.clear();
  for (std::string_view raw_tok : split_top_level_ws(v)) {
    const std::string_view tok = trim_sv(raw_tok);
    if (tok.empty()) continue;
    const size_t open = tok.find('(');
    if (open == std::string_view::npos || open == 0 || tok.back() != ')' || open + 1 >= tok.size()) return false;
    const std::string name = lower_str(trim_sv(tok.substr(0, open)));
    const std::string_view arg = trim_sv(tok.substr(open + 1, tok.size() - open - 2));
    FilterFunction f;
    if (name == "blur") {
      f.kind = FilterKind::Blur;
      double px = 0.0;
      if (arg.empty()) px = 0.0;
      else {
        const auto vpx = eval_length_px(arg, 16.0, 0.0, 640, 384, 16.0, 640, 384);
        if (!vpx || *vpx < 0.0) return false;
        px = *vpx;
      }
      f.value = px;
      out.push_back(f);
      continue;
    }
    if (name == "drop-shadow") {
      f.kind = FilterKind::DropShadow;
      if (arg.empty()) return false;
      const auto toks = split_top_level_ws(arg);
      std::array<double, 3> lens{};
      int nlen = 0;
      bool have_color = false;
      double cr = 0, cg = 0, cb = 0, ca = 1;
      for (std::string_view raw_lt : toks) {
        const std::string_view lt = trim_sv(raw_lt);
        if (lt.empty()) continue;
        const auto lpx = eval_length_px(lt, 16.0, 0.0, 640, 384, 16.0, 640, 384);
        if (lpx && nlen < 3 && lt.find('%') == std::string_view::npos) {
          lens[static_cast<size_t>(nlen++)] = *lpx;
          continue;
        }
        if (have_color) return false;
        have_color = true;
        if (ieq(lt, "currentcolor")) {
          f.current_color = true;
        } else {
          if (!parse_color_rgb(lt, cr, cg, cb, ca)) return false;
          f.has_color = true;
          f.current_color = false;
          f.value = ca;
          f.cr = cr;
          f.cg = cg;
          f.cb = cb;
        }
      }
      if (nlen < 2) return false;
      f.dx = lens[0];
      f.dy = lens[1];
      if (nlen >= 3) {
        f.value = lens[2];
      } else if (!have_color) {
        f.value = 0.0;
      }
      if (!have_color) f.current_color = true;
      out.push_back(f);
      continue;
    }
    if (name == "url") {
      f.kind = FilterKind::Url;
      f.url = std::string(arg);
      out.push_back(f);
      continue;
    }
    if (name == "grayscale") {
      f.kind = FilterKind::Grayscale;
      if (!parse_filter_amount(arg, 1.0, true, f.value)) return false;
    } else if (name == "sepia") {
      f.kind = FilterKind::Sepia;
      if (!parse_filter_amount(arg, 1.0, true, f.value)) return false;
    } else if (name == "saturate") {
      f.kind = FilterKind::Saturate;
      if (!parse_filter_amount(arg, 1.0, false, f.value)) return false;
    } else if (name == "hue-rotate") {
      f.kind = FilterKind::HueRotate;
      if (!parse_filter_angle(arg, f.value)) return false;
    } else if (name == "invert") {
      f.kind = FilterKind::Invert;
      if (!parse_filter_amount(arg, 1.0, true, f.value)) return false;
    } else if (name == "opacity") {
      f.kind = FilterKind::Opacity;
      if (!parse_filter_amount(arg, 1.0, true, f.value)) return false;
    } else if (name == "brightness") {
      f.kind = FilterKind::Brightness;
      if (!parse_filter_amount(arg, 1.0, false, f.value)) return false;
    } else if (name == "contrast") {
      f.kind = FilterKind::Contrast;
      if (!parse_filter_amount(arg, 1.0, false, f.value)) return false;
    } else {
      return false;
    }
    out.push_back(f);
  }
  return true;
}

size_t find_top_comma(std::string_view s) {
  int paren = 0;
  char quote = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') { ++i; continue; }
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == ',' && paren == 0) return i;
  }
  return std::string_view::npos;
}

bool parse_simple_track(std::string_view tok, bool horizontal, const PropEnv& env, const ComputedStyle& st,
                        GridTrack& out) {
  const std::string_view tv = trim_sv(tok);
  const std::string lo = lower_str(tv);
  if (lo == "auto") {
    out.kind = GridTrack::Kind::Auto;
    return true;
  }
  if (lo.rfind("fit-content(", 0) == 0 && lo.back() == ')') {
    const std::string_view inner = trim_sv(tv.substr(12, tv.size() - 13));
    if (inner.empty()) return false;
    const auto cells = len_cells(inner, !horizontal, env, st, false);
    if (!cells) return false;
    out.kind = GridTrack::Kind::FitContent;
    out.value = static_cast<double>(std::max(1, *cells));
    return true;
  }
  if (lo == "fit-content") {
    out.kind = GridTrack::Kind::Auto;
    return true;
  }
  if (lo == "min-content") {
    out.kind = GridTrack::Kind::MinContent;
    return true;
  }
  if (lo == "max-content") {
    out.kind = GridTrack::Kind::MaxContent;
    return true;
  }
  if (lo.size() >= 3 && lo.compare(lo.size() - 2, 2, "fr") == 0) {
    double n = 0;
    if (!parse_plain_number(tok.substr(0, tok.size() - 2), n) || n < 0) return false;
    out.kind = GridTrack::Kind::Fraction;
    out.value = n;
    return true;
  }
  if (!lo.empty() && lo.back() == '%') {
    double n = 0;
    if (!parse_plain_number(tok.substr(0, tok.size() - 1), n) || n < 0) return false;
    out.kind = GridTrack::Kind::Percent;
    out.value = n;
    return true;
  }
  const auto cells = len_cells(tok, !horizontal, env, st, false);
  if (!cells) return false;
  out.kind = GridTrack::Kind::Fixed;
  out.value = static_cast<double>(*cells);
  return true;
}

bool parse_grid_track_token(std::string_view tok, bool horizontal, const PropEnv& env, const ComputedStyle& st,
                            GridTrack& out) {
  tok = trim_sv(tok);
  const std::string lo = lower_str(tok);
  if (lo.rfind("minmax(", 0) == 0 && lo.back() == ')') {
    const std::string_view inner = trim_sv(tok.substr(7, tok.size() - 8));
    const size_t comma = find_top_comma(inner);
    if (comma == std::string_view::npos) return false;
    GridTrack mn, mx;
    if (!parse_simple_track(trim_sv(inner.substr(0, comma)), horizontal, env, st, mn)) return false;
    if (!parse_simple_track(trim_sv(inner.substr(comma + 1)), horizontal, env, st, mx)) return false;
    out.kind = GridTrack::Kind::MinMax;
    out.min_kind = mn.kind;
    out.min_value = mn.value;
    out.max_kind = mx.kind;
    out.max_value = mx.value;
    return true;
  }
  return parse_simple_track(tok, horizontal, env, st, out);
}

void parse_grid_template(std::string_view value, bool horizontal, const PropEnv& env, const ComputedStyle& st,
                         GridTemplate& out) {
  out = GridTemplate{};
  const std::string_view v = trim_sv(value);
  const std::string lo = lower_str(v);

  if (v.empty() || lo == "none") return;
  out.none = false;
  auto ensure_lines = [&]() {
    if (out.line_names.size() < out.tracks.size() + 1) out.line_names.resize(out.tracks.size() + 1);
  };
  auto add_line_names = [&](std::string_view tok) {
    if (tok.size() < 2 || tok.front() != '[' || tok.back() != ']') return;
    ensure_lines();
    const std::string_view inner = trim_sv(tok.substr(1, tok.size() - 2));
    for (const std::string_view n : split_top_level_ws(inner)) {
      const std::string s = std::string(n);
      if (!s.empty() && out.line_names.back().size() < 32) out.line_names.back().push_back(s);
    }
  };
  if (lo == "subgrid" || (lo.rfind("subgrid ", 0) == 0)) {
    out.subgrid = true;
    ensure_lines();
    for (const std::string_view tok : split_top_level_ws(v)) {
      const std::string tlo = lower_str(tok);
      if (tlo == "subgrid") continue;
      if (tok.front() == '[' && tok.back() == ']') add_line_names(tok);
    }
    return;
  }
  std::vector<GridTrack> pattern;
  bool auto_repeat = false;
  std::function<void(std::string_view, GridTemplate&, int)> parse_tokens;
  parse_tokens = [&](std::string_view list, GridTemplate& dst, int repeat_count) {
    for (const std::string_view tok : split_top_level_ws(list)) {
      if (tok.empty()) continue;
      if (tok.front() == '[' && tok.back() == ']') {
        if (dst.line_names.size() < dst.tracks.size() + 1) dst.line_names.resize(dst.tracks.size() + 1);
        const std::string_view inner = trim_sv(tok.substr(1, tok.size() - 2));
        for (const std::string_view n : split_top_level_ws(inner)) {
          const std::string s = std::string(n);
          if (!s.empty() && dst.line_names.back().size() < 32) dst.line_names.back().push_back(s);
        }
        continue;
      }
      const std::string tlo = lower_str(tok);
      if (tlo.rfind("repeat(", 0) == 0 && tlo.back() == ')') {
        const std::string_view inner = trim_sv(tok.substr(7, tok.size() - 8));
        const size_t comma = find_top_comma(inner);
        if (comma == std::string_view::npos) continue;
        const std::string_view count_sv = trim_sv(inner.substr(0, comma));
        const std::string_view list_sv = inner.substr(comma + 1);
        const std::string clo = lower_str(count_sv);
        GridTemplate sub;
        parse_tokens(list_sv, sub, 1);
        if (sub.tracks.empty()) continue;
        if (dst.tracks.empty() && repeat_count == 1 && (clo == "auto-fill" || clo == "auto-fit")) {
          auto_repeat = true;
          if (clo == "auto-fit") dst.auto_fit = true;
          else dst.auto_fill = true;
          for (const GridTrack& tr : sub.tracks) {
            if (dst.tracks.size() < 128) dst.tracks.push_back(tr);
          }
          const auto& src_lines = sub.line_names;
          for (size_t li = 0; li < src_lines.size(); ++li) {
            if (dst.line_names.size() <= li) dst.line_names.resize(li + 1);
            for (const std::string& nm : src_lines[li]) {
              if (dst.line_names[li].size() < 32) dst.line_names[li].push_back(nm);
            }
          }
          continue;
        }
        int n = 0;
        if (!parse_integer(count_sv, n) || n < 1) continue;
        n = std::min(n, 64);
        for (int k = 0; k < n; ++k) {
          const size_t base_line = dst.tracks.size();
          for (const GridTrack& tr : sub.tracks) {
            if (dst.tracks.size() < 128) dst.tracks.push_back(tr);
          }
          for (size_t li = 0; li < sub.line_names.size(); ++li) {
            const size_t target = base_line + li;
            if (target >= 129 || (li == 0 && k > 0)) continue;
            if (dst.line_names.size() <= target) dst.line_names.resize(target + 1);
            for (const std::string& nm : sub.line_names[li]) {
              if (dst.line_names[target].size() < 32) dst.line_names[target].push_back(nm);
            }
          }
        }
        continue;
      }
      GridTrack tr;
      if (parse_grid_track_token(tok, horizontal, env, st, tr)) {
        if (dst.tracks.size() < 128) dst.tracks.push_back(tr);
      }
    }
  };
  GridTemplate parsed;
  parse_tokens(v, parsed, 1);
  out.tracks = std::move(parsed.tracks);
  out.line_names = std::move(parsed.line_names);
  out.auto_fill = out.auto_fill || parsed.auto_fill;
  out.auto_fit = out.auto_fit || parsed.auto_fit;
  if (out.line_names.size() < out.tracks.size() + 1) out.line_names.resize(out.tracks.size() + 1);
  if (auto_repeat && !pattern.empty()) {
    out.auto_fill = out.auto_fill || !out.auto_fit;
    out.tracks = pattern;
  }
}

void parse_grid_areas(std::string_view value, std::map<std::string, GridArea>& areas) {
  areas.clear();
  int row = 0;
  size_t i = 0;
  while (i < value.size()) {
    while (i < value.size() && is_ws(value[i])) ++i;
    if (i >= value.size()) break;
    if (value[i] != '"' && value[i] != '\'') { ++i; continue; }
    const char q = value[i++];
    std::string row_text;
    while (i < value.size() && value[i] != q) {
      if (value[i] == '\\' && i + 1 < value.size()) {
        row_text.push_back(value[i + 1]);
        i += 2;
        continue;
      }
      row_text.push_back(value[i++]);
    }
    if (i < value.size()) ++i;
    int col = 0;
    for (const std::string_view cell : split_top_level_ws(row_text)) {
      bool dots = true;
      for (char c : cell) {
        if (c != '.' && c != 'x' && c != 'X') { dots = false; break; }
      }
      if (dots) {
        ++col;
        continue;
      }
      const std::string name(cell);
      auto it = areas.find(name);
      if (it == areas.end()) {
        GridArea a;
        a.row_start = row + 1;
        a.row_end = row + 2;
        a.col_start = col + 1;
        a.col_end = col + 2;
        areas.emplace(name, a);
      } else {
        it->second.row_end = std::max(it->second.row_end, row + 2);
        it->second.col_end = std::max(it->second.col_end, col + 2);
      }
      ++col;
    }
    ++row;
  }
}

bool parse_quoted_list(std::string_view value, std::vector<std::string>& out) {
  out.clear();
  size_t i = 0;
  bool any = false;
  while (i < value.size()) {
    while (i < value.size() && is_ws(value[i])) ++i;
    if (i >= value.size()) break;
    const char c = value[i];
    if (c != '"' && c != '\'') return false;
    ++i;
    std::string item;
    while (i < value.size() && value[i] != c) {
      if (value[i] == '\\' && i + 1 < value.size()) {
        item.push_back(value[i + 1]);
        i += 2;
        continue;
      }
      item.push_back(value[i++]);
    }
    if (i >= value.size()) return false;
    ++i;
    out.push_back(std::move(item));
    any = true;
  }
  return any;
}

void parse_counter_ops(std::string_view value, int default_val, std::vector<CounterOp>& out) {
  out.clear();
  if (ieq(trim_sv(value), "none")) return;
  const auto toks = split_top_level_ws(value);
  size_t i = 0;
  while (i < toks.size()) {
    const std::string name(toks[i]);
    if (name.empty() || is_digit(name[0]) || name[0] == '-' || name[0] == '+') { ++i; continue; }
    ++i;
    int val = default_val;
    if (i < toks.size()) {
      int parsed = 0;
      if (parse_integer(toks[i], parsed)) {
        val = parsed;
        ++i;
      }
    }
    out.push_back(CounterOp{name, val});
  }
}

bool parse_grid_line(std::string_view value, GridLine& out) {
  const auto toks = split_top_level_ws(value);
  if (toks.empty()) return false;
  const std::string first = lower_str(toks[0]);
  out = GridLine{};
  if (first == "auto") return true;
  auto is_integer_token = [](std::string_view tok, int& n) {
    return parse_integer(tok, n) && n != 0;
  };
  auto is_ident = [](std::string_view tok) {
    if (tok.empty()) return false;
    const char c = tok[0];
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_' || c == '-')) return false;
    for (char ch : tok) {
      if (!((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '_' || ch == '-')) return false;
    }
    return true;
  };
  if (first == "span") {
    int n = 1;
    int occ = 1;
    std::string name;
    for (size_t i = 1; i < toks.size(); ++i) {
      int v = 0;
      if (is_integer_token(toks[i], v)) {
        if (name.empty()) n = std::max(1, v);
        else occ = v;
      } else if (name.empty() && is_ident(toks[i])) {
        name = std::string(toks[i]);
      }
    }
    out.kind = GridLine::Kind::Span;
    out.value = n;
    out.name = name;
    out.occurrence = occ;
    return true;
  }
  int line = 0;
  int occ = 1;
  std::string name;
  for (size_t i = 0; i < toks.size(); ++i) {
    int v = 0;
    if (line == 0 && is_integer_token(toks[i], v)) line = v;
    else if (name.empty() && is_ident(toks[i])) name = std::string(toks[i]);
    else if (is_integer_token(toks[i], v)) occ = v;
  }
  if (!name.empty()) {
    out.kind = GridLine::Kind::Line;
    out.name = name;
    out.occurrence = line != 0 ? line : occ;
    return true;
  }
  if (line != 0) {
    out.kind = GridLine::Kind::Line;
    out.value = line;
    return true;
  }
  return true;
}

namespace {

struct TransformArgLength {
  double value = 0.0;
  bool percent = false;
};

bool parse_transform_length(std::string_view tok, bool allow_percent, const PropEnv& env, const ComputedStyle& st,
                            TransformArgLength& out) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    if (!allow_percent) return false;
    double n = 0.0;
    if (!parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
    out.value = n;
    out.percent = true;
    return true;
  }
  const auto px = eval_length_px(tok, static_cast<double>(st.font_size_px), 0.0, env.viewport_w_px,
                                 env.viewport_h_px, static_cast<double>(env.root_font_px),
                                 env.container_w_px, env.container_h_px);
  if (!px || !std::isfinite(*px)) return false;
  out.value = *px;
  out.percent = false;
  return true;
}

bool parse_transform_angle(std::string_view tok, double& radians) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  const std::string lo = lower_str(tok);
  auto with_unit = [&](std::string_view suffix, double scale) -> bool {
    if (lo.size() <= suffix.size() || lo.compare(lo.size() - suffix.size(), suffix.size(), suffix) != 0) return false;
    double n = 0.0;
    if (!parse_css_number(std::string_view(lo).substr(0, lo.size() - suffix.size()), n) || !std::isfinite(n)) return false;
    radians = n * scale;
    return true;
  };
  constexpr double kPi = 3.14159265358979323846;
  if (with_unit("deg", kPi / 180.0)) return true;
  if (with_unit("grad", kPi / 200.0)) return true;
  if (with_unit("rad", 1.0)) return true;
  if (with_unit("turn", 2.0 * kPi)) return true;
  double n = 0.0;
  if (parse_css_number(lo, n) && std::isfinite(n) && n == 0.0) {
    radians = 0.0;
    return true;
  }
  return false;
}

bool parse_transform_number(std::string_view tok, double& out) {
  if (!parse_css_number(trim_sv(tok), out) || !std::isfinite(out)) return false;
  return true;
}

bool parse_transform_number_percent(std::string_view tok, double& out) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    double n = 0.0;
    if (!parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
    out = n / 100.0;
    return true;
  }
  return parse_transform_number(tok, out);
}

bool split_transform_args(std::string_view inner, std::vector<std::string_view>& out) {
  out.clear();
  const bool has_comma = inner.find(',') != std::string_view::npos;
  if (has_comma) {
    const auto parts = split_top_level(inner, ',');
    for (const std::string_view part : parts) {
      const auto ws = split_top_level_ws(part);
      if (ws.size() != 1) return false;
      out.push_back(ws[0]);
    }
  } else {
    out = split_top_level_ws(inner);
  }
  return !out.empty();
}

bool build_transform_function(std::string_view name, const std::vector<std::string_view>& toks,
                              const PropEnv& env, const ComputedStyle& st, TransformFunction& out) {
  out = TransformFunction{};
  auto length_args = [&](size_t count, bool allow_percent) -> bool {
    if (toks.size() != count) return false;
    for (size_t i = 0; i < count; ++i) {
      TransformArgLength len;
      if (!parse_transform_length(toks[i], allow_percent, env, st, len)) return false;
      out.args.push_back(len.value);
      out.percent.push_back(len.percent ? 1 : 0);
    }
    return true;
  };
  auto angle_one = [&]() -> bool {
    if (toks.size() != 1) return false;
    double a = 0.0;
    if (!parse_transform_angle(toks[0], a)) return false;
    out.args.push_back(a);
    return true;
  };
  auto num_args = [&](size_t count) -> bool {
    if (toks.size() != count) return false;
    for (size_t i = 0; i < count; ++i) {
      double n = 0.0;
      if (!parse_transform_number(toks[i], n)) return false;
      out.args.push_back(n);
    }
    return true;
  };
  if (name == "translate") {
    if (toks.size() < 1 || toks.size() > 2) return false;
    out.kind = TransformFunctionKind::Translate;
    TransformArgLength x, y;
    if (!parse_transform_length(toks[0], true, env, st, x)) return false;
    if (toks.size() == 2 && !parse_transform_length(toks[1], true, env, st, y)) return false;
    out.args = {x.value, y.value};
    out.percent = {static_cast<uint8_t>(x.percent ? 1 : 0), static_cast<uint8_t>(y.percent ? 1 : 0)};
    return true;
  }
  if (name == "translatex") { out.kind = TransformFunctionKind::TranslateX; return length_args(1, true); }
  if (name == "translatey") { out.kind = TransformFunctionKind::TranslateY; return length_args(1, true); }
  if (name == "translatez") { out.kind = TransformFunctionKind::TranslateZ; return length_args(1, false); }
  if (name == "translate3d") {
    if (toks.size() != 3) return false;
    out.kind = TransformFunctionKind::Translate3d;
    TransformArgLength x, y, z;
    if (!parse_transform_length(toks[0], true, env, st, x)) return false;
    if (!parse_transform_length(toks[1], true, env, st, y)) return false;
    if (!parse_transform_length(toks[2], false, env, st, z)) return false;
    out.args = {x.value, y.value, z.value};
    out.percent = {static_cast<uint8_t>(x.percent ? 1 : 0), static_cast<uint8_t>(y.percent ? 1 : 0), 0};
    return true;
  }
  if (name == "scale") {
    if (toks.size() < 1 || toks.size() > 2) return false;
    out.kind = TransformFunctionKind::Scale;
    double sx = 0.0, sy = 0.0;
    if (!parse_transform_number_percent(toks[0], sx)) return false;
    sy = sx;
    if (toks.size() == 2 && !parse_transform_number_percent(toks[1], sy)) return false;
    out.args = {sx, sy};
    return true;
  }
  if (name == "scalex" || name == "scaley" || name == "scalez") {
    out.kind = name == "scalex" ? TransformFunctionKind::ScaleX
              : name == "scaley" ? TransformFunctionKind::ScaleY : TransformFunctionKind::ScaleZ;
    if (toks.size() != 1) return false;
    double n = 0.0;
    if (name == "scalez" ? !parse_transform_number(toks[0], n) : !parse_transform_number_percent(toks[0], n)) return false;
    out.args.push_back(n);
    return true;
  }
  if (name == "scale3d") {
    out.kind = TransformFunctionKind::Scale3d;
    if (toks.size() != 3) return false;
    for (const std::string_view t : toks) {
      double n = 0.0;
      if (!parse_transform_number_percent(t, n)) return false;
      out.args.push_back(n);
    }
    return true;
  }
  if (name == "rotate") { out.kind = TransformFunctionKind::Rotate; return angle_one(); }
  if (name == "rotatex") { out.kind = TransformFunctionKind::RotateX; return angle_one(); }
  if (name == "rotatey") { out.kind = TransformFunctionKind::RotateY; return angle_one(); }
  if (name == "rotatez") { out.kind = TransformFunctionKind::RotateZ; return angle_one(); }
  if (name == "rotate3d") {
    out.kind = TransformFunctionKind::Rotate3d;
    if (toks.size() != 4) return false;
    double x = 0.0, y = 0.0, z = 0.0, a = 0.0;
    if (!parse_transform_number(toks[0], x) || !parse_transform_number(toks[1], y) ||
        !parse_transform_number(toks[2], z) || !parse_transform_angle(toks[3], a)) return false;
    out.args = {x, y, z, a};
    return true;
  }
  if (name == "skew") {
    if (toks.size() < 1 || toks.size() > 2) return false;
    out.kind = TransformFunctionKind::Skew;
    double ax = 0.0, ay = 0.0;
    if (!parse_transform_angle(toks[0], ax)) return false;
    if (toks.size() == 2 && !parse_transform_angle(toks[1], ay)) return false;
    out.args = {ax, ay};
    return true;
  }
  if (name == "skewx") { out.kind = TransformFunctionKind::SkewX; return angle_one(); }
  if (name == "skewy") { out.kind = TransformFunctionKind::SkewY; return angle_one(); }
  if (name == "matrix") { out.kind = TransformFunctionKind::Matrix; return num_args(6); }
  if (name == "matrix3d") { out.kind = TransformFunctionKind::Matrix3d; return num_args(16); }
  return false;
}

bool parse_transform_functions(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                               std::vector<TransformFunction>& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  if (ieq(v, "none")) {
    out.clear();
    return true;
  }
  std::vector<TransformFunction> parsed;
  size_t pos = 0;
  while (pos < v.size()) {
    while (pos < v.size() && is_ws(v[pos])) ++pos;
    if (pos >= v.size()) break;
    if (v[pos] == ',') return false;
    std::string fname;
    if (!read_css_ident(v, pos, fname)) return false;
    while (pos < v.size() && is_ws(v[pos])) ++pos;
    if (pos >= v.size() || v[pos] != '(') return false;
    ++pos;
    const size_t inner_start = pos;
    int depth = 1;
    char quote = 0;
    while (pos < v.size() && depth > 0) {
      const char c = v[pos];
      if (quote != 0) {
        if (c == '\\' && pos + 1 < v.size()) ++pos;
        else if (c == quote) quote = 0;
      } else if (c == '"' || c == '\'') {
        quote = c;
      } else if (c == '(') {
        ++depth;
      } else if (c == ')') {
        --depth;
        if (depth == 0) break;
      }
      ++pos;
    }
    if (depth != 0) return false;
    const std::string_view inner = v.substr(inner_start, pos - inner_start);
    if (pos < v.size()) ++pos;
    std::vector<std::string_view> toks;
    if (!split_transform_args(inner, toks)) return false;
    TransformFunction fn;
    if (!build_transform_function(lower_str(fname), toks, env, st, fn)) return false;
    parsed.push_back(std::move(fn));
    while (pos < v.size() && is_ws(v[pos])) ++pos;
    if (pos < v.size() && v[pos] == ',') return false;
  }
  if (parsed.empty()) return false;
  out = std::move(parsed);
  return true;
}

bool parse_translate_property(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                              TransformFunction& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty() || v.find(',') != std::string_view::npos) return false;
  const auto toks = split_top_level_ws(v);
  if (toks.empty() || toks.size() > 3) return false;
  TransformArgLength x, y, z;
  if (!parse_transform_length(toks[0], true, env, st, x)) return false;
  if (toks.size() >= 2 && !parse_transform_length(toks[1], true, env, st, y)) return false;
  if (toks.size() == 3 && !parse_transform_length(toks[2], false, env, st, z)) return false;
  out = TransformFunction{};
  out.kind = TransformFunctionKind::Translate3d;
  out.args = {x.value, y.value, z.value};
  out.percent = {static_cast<uint8_t>(x.percent ? 1 : 0), static_cast<uint8_t>(y.percent ? 1 : 0), 0};
  return true;
}

bool parse_rotate_property(std::string_view value, TransformFunction& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  const auto toks = split_top_level_ws(v);
  if (toks.empty()) return false;
  out = TransformFunction{};
  if (toks.size() == 1) {
    double a = 0.0;
    if (!parse_transform_angle(toks[0], a)) return false;
    out.kind = TransformFunctionKind::Rotate;
    out.args = {a};
    return true;
  }
  if (toks.size() == 2) {
    const std::string axis = lower_str(toks[0]);
    double x = 0.0, y = 0.0, z = 0.0;
    if (axis == "x") x = 1.0;
    else if (axis == "y") y = 1.0;
    else if (axis == "z") z = 1.0;
    else return false;
    double a = 0.0;
    if (!parse_transform_angle(toks[1], a)) return false;
    out.kind = TransformFunctionKind::Rotate3d;
    out.args = {x, y, z, a};
    return true;
  }
  if (toks.size() == 4) {
    double x = 0.0, y = 0.0, z = 0.0, a = 0.0;
    if (!parse_transform_number(toks[0], x) || !parse_transform_number(toks[1], y) ||
        !parse_transform_number(toks[2], z) || !parse_transform_angle(toks[3], a)) return false;
    out.kind = TransformFunctionKind::Rotate3d;
    out.args = {x, y, z, a};
    return true;
  }
  return false;
}

bool parse_scale_property(std::string_view value, TransformFunction& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty() || v.find(',') != std::string_view::npos) return false;
  const auto toks = split_top_level_ws(v);
  if (toks.empty() || toks.size() > 3) return false;
  double vals[3] = {1.0, 1.0, 1.0};
  for (size_t i = 0; i < toks.size(); ++i) {
    if (!parse_transform_number_percent(toks[i], vals[i])) return false;
  }
  if (toks.size() == 1) vals[1] = vals[0];
  out = TransformFunction{};
  out.kind = TransformFunctionKind::Scale3d;
  out.args = {vals[0], vals[1], vals[2]};
  return true;
}

struct OriginComponent {
  enum class Axis : uint8_t { None, Horizontal, Vertical, Center };
  Axis axis = Axis::None;
  double percent = 50.0;
};

bool parse_origin_component(std::string_view tok, const PropEnv& env, const ComputedStyle& st,
                            TransformLength& out, OriginComponent& comp) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  comp = OriginComponent{};
  const std::string lo = lower_str(tok);
  if (lo == "left") { comp.axis = OriginComponent::Axis::Horizontal; comp.percent = 0.0; out = {0.0, true}; return true; }
  if (lo == "right") { comp.axis = OriginComponent::Axis::Horizontal; comp.percent = 100.0; out = {100.0, true}; return true; }
  if (lo == "top") { comp.axis = OriginComponent::Axis::Vertical; comp.percent = 0.0; out = {0.0, true}; return true; }
  if (lo == "bottom") { comp.axis = OriginComponent::Axis::Vertical; comp.percent = 100.0; out = {100.0, true}; return true; }
  if (lo == "center") { comp.axis = OriginComponent::Axis::Center; comp.percent = 50.0; out = {50.0, true}; return true; }
  TransformArgLength len;
  if (!parse_transform_length(tok, true, env, st, len)) return false;
  out = TransformLength{len.value, len.percent};
  comp.axis = OriginComponent::Axis::None;
  return true;
}

bool parse_transform_origin(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                            TransformOrigin& out) {
  const std::string_view v = trim_sv(value);
  if (v.empty() || v.find(',') != std::string_view::npos) return false;
  const auto toks = split_top_level_ws(v);
  if (toks.empty() || toks.size() > 3) return false;
  TransformOrigin parsed;
  TransformLength a, b;
  OriginComponent ka, kb;
  if (!parse_origin_component(toks[0], env, st, a, ka)) return false;
  if (toks.size() == 1) {
    if (ka.axis == OriginComponent::Axis::Vertical) {
      parsed.x = TransformLength{50.0, true};
      parsed.y = a;
    } else {
      parsed.x = a;
      parsed.y = TransformLength{50.0, true};
    }
  } else {
    if (!parse_origin_component(toks[1], env, st, b, kb)) return false;
    if (ka.axis == OriginComponent::Axis::Vertical) {
      if (kb.axis == OriginComponent::Axis::Vertical) return false;
      parsed.x = b;
      parsed.y = a;
    } else if (kb.axis == OriginComponent::Axis::Vertical) {
      parsed.x = a;
      parsed.y = b;
    } else if (ka.axis == OriginComponent::Axis::Horizontal &&
               kb.axis == OriginComponent::Axis::Horizontal) {
      return false;
    } else if (kb.axis == OriginComponent::Axis::Horizontal) {
      if (ka.axis != OriginComponent::Axis::Center) return false;
      parsed.x = b;
      parsed.y = a;
    } else {
      parsed.x = a;
      parsed.y = b;
    }
    if (toks.size() == 3) {
      TransformArgLength z;
      if (!parse_transform_length(toks[2], false, env, st, z)) return false;
      parsed.z = TransformLength{z.value, false};
    }
  }
  out = parsed;
  return true;
}

std::string fmt_transform_number(double v) {
  if (v == 0.0) v = 0.0;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.6g", v);
  return std::string(buf);
}

std::string transform_length_text(double value, bool percent) {
  if (percent) return fmt_transform_number(value) + "%";
  return fmt_transform_number(value) + "px";
}

std::string transform_angle_text(double radians) {
  constexpr double kDeg = 180.0 / 3.14159265358979323846;
  return fmt_transform_number(radians * kDeg) + "deg";
}

std::string transform_function_text(const TransformFunction& fn) {
  auto n = [&](size_t i) { return i < fn.args.size() ? fmt_transform_number(fn.args[i]) : std::string("0"); };
  auto len = [&](size_t i) {
    const bool pct = i < fn.percent.size() && fn.percent[i] != 0;
    return transform_length_text(i < fn.args.size() ? fn.args[i] : 0.0, pct);
  };
  switch (fn.kind) {
    case TransformFunctionKind::Translate:
      return "translate(" + len(0) + ", " + len(1) + ")";
    case TransformFunctionKind::TranslateX: return "translateX(" + len(0) + ")";
    case TransformFunctionKind::TranslateY: return "translateY(" + len(0) + ")";
    case TransformFunctionKind::TranslateZ: return "translateZ(" + len(0) + ")";
    case TransformFunctionKind::Translate3d:
      return "translate3d(" + len(0) + ", " + len(1) + ", " + len(2) + ")";
    case TransformFunctionKind::Scale: return "scale(" + n(0) + ", " + n(1) + ")";
    case TransformFunctionKind::ScaleX: return "scaleX(" + n(0) + ")";
    case TransformFunctionKind::ScaleY: return "scaleY(" + n(0) + ")";
    case TransformFunctionKind::ScaleZ: return "scaleZ(" + n(0) + ")";
    case TransformFunctionKind::Scale3d: return "scale3d(" + n(0) + ", " + n(1) + ", " + n(2) + ")";
    case TransformFunctionKind::Rotate: return "rotate(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::RotateX: return "rotateX(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::RotateY: return "rotateY(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::RotateZ: return "rotateZ(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::Rotate3d:
      return "rotate3d(" + n(0) + ", " + n(1) + ", " + n(2) + ", " +
             transform_angle_text(fn.args.size() > 3 ? fn.args[3] : 0.0) + ")";
    case TransformFunctionKind::Skew:
      return "skew(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ", " +
             transform_angle_text(fn.args.size() > 1 ? fn.args[1] : 0.0) + ")";
    case TransformFunctionKind::SkewX: return "skewX(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::SkewY: return "skewY(" + transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]) + ")";
    case TransformFunctionKind::Matrix: {
      std::string out = "matrix(";
      for (size_t i = 0; i < 6; ++i) {
        if (i) out += ", ";
        out += n(i);
      }
      return out + ")";
    }
    case TransformFunctionKind::Matrix3d: {
      std::string out = "matrix3d(";
      for (size_t i = 0; i < 16; ++i) {
        if (i) out += ", ";
        out += n(i);
      }
      return out + ")";
    }
  }
  return "none";
}

}  // namespace
}  // namespace

bool parse_radius_token(std::string_view text, const PropEnv& env, const ComputedStyle& st, RadiusLength& out) {
  const std::string_view tok = trim_sv(text);
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    double n = 0.0;
    if (!parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n) || n < 0.0) return false;
    out = RadiusLength{n, true};
    return true;
  }
  // Percentages inside math functions cannot stay unresolved; reject them.
  if (tok.find('%') != std::string_view::npos) return false;
  const double font_px = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
  const auto px = eval_length_px(tok, font_px, 0.0, env.viewport_w_px, env.viewport_h_px,
                                 static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
  if (!px || !std::isfinite(*px) || *px < 0.0) return false;
  out = RadiusLength{*px, false};
  return true;
}

namespace {

std::string radius_length_text(const RadiusLength& l) {
  double v = l.value == 0.0 ? 0.0 : l.value;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.6g", v);
  return std::string(buf) + (l.percent ? "%" : "px");
}

std::string collapse_radius_sequence(const std::array<std::string, 4>& t) {
  if (t[0] == t[1] && t[1] == t[2] && t[2] == t[3]) return t[0];
  if (t[0] == t[2] && t[1] == t[3]) return t[0] + " " + t[1];
  if (t[1] == t[3]) return t[0] + " " + t[1] + " " + t[2];
  return t[0] + " " + t[1] + " " + t[2] + " " + t[3];
}

}  // namespace

std::string border_radius_corner_string(const CornerRadius& r) {
  const std::string x = radius_length_text(r.x);
  if (r.x == r.y) return x;
  return x + " " + radius_length_text(r.y);
}

std::string border_radius_shorthand_string(const std::array<CornerRadius, 4>& r) {
  std::array<std::string, 4> h;
  std::array<std::string, 4> v;
  bool square = true;
  for (size_t i = 0; i < 4; ++i) {
    h[i] = radius_length_text(r[i].x);
    v[i] = radius_length_text(r[i].y);
    if (!(r[i].x == r[i].y)) square = false;
  }
  const std::string hs = collapse_radius_sequence(h);
  if (square) return hs;
  return hs + " / " + collapse_radius_sequence(v);
}

bool apply_transform_property(ComputedStyle& st, std::string_view value, const PropEnv& env) {
  std::vector<TransformFunction> parsed;
  if (!parse_transform_functions(value, env, st, parsed)) return false;
  st.transform_functions = std::move(parsed);
  return true;
}

bool apply_translate_property(ComputedStyle& st, std::string_view value, const PropEnv& env) {
  const std::string lo = lower_str(trim_sv(value));
  if (lo == "none") {
    st.has_translate_prop = false;
    st.translate_prop = TransformFunction{};
    return true;
  }
  TransformFunction parsed;
  if (!parse_translate_property(value, env, st, parsed)) return false;
  st.has_translate_prop = true;
  st.translate_prop = std::move(parsed);
  return true;
}

bool apply_rotate_property(ComputedStyle& st, std::string_view value, const PropEnv& env) {
  (void)env;
  const std::string lo = lower_str(trim_sv(value));
  if (lo == "none") {
    st.has_rotate_prop = false;
    st.rotate_prop = TransformFunction{};
    return true;
  }
  TransformFunction parsed;
  if (!parse_rotate_property(value, parsed)) return false;
  st.has_rotate_prop = true;
  st.rotate_prop = std::move(parsed);
  return true;
}

bool apply_scale_property(ComputedStyle& st, std::string_view value, const PropEnv& env) {
  (void)env;
  const std::string lo = lower_str(trim_sv(value));
  if (lo == "none") {
    st.has_scale_prop = false;
    st.scale_prop = TransformFunction{};
    return true;
  }
  TransformFunction parsed;
  if (!parse_scale_property(value, parsed)) return false;
  st.has_scale_prop = true;
  st.scale_prop = std::move(parsed);
  return true;
}

bool apply_transform_origin_property(ComputedStyle& st, std::string_view value, const PropEnv& env) {
  TransformOrigin parsed;
  if (!parse_transform_origin(value, env, st, parsed)) return false;
  st.transform_origin = parsed;
  return true;
}

std::string transform_functions_string(const std::vector<TransformFunction>& fns) {
  if (fns.empty()) return "none";
  std::string out;
  for (size_t i = 0; i < fns.size(); ++i) {
    if (i) out.push_back(' ');
    out += transform_function_text(fns[i]);
  }
  return out;
}

std::string translate_property_string(const ComputedStyle& st) {
  if (!st.has_translate_prop) return "none";
  const auto& fn = st.translate_prop;
  auto len = [&](size_t i) {
    const bool pct = i < fn.percent.size() && fn.percent[i] != 0;
    return transform_length_text(i < fn.args.size() ? fn.args[i] : 0.0, pct);
  };
  std::string out = len(0);
  const double y = fn.args.size() > 1 ? fn.args[1] : 0.0;
  const double z = fn.args.size() > 2 ? fn.args[2] : 0.0;
  if (y != 0.0 || z != 0.0) out += " " + len(1);
  if (z != 0.0) out += " " + len(2);
  return out;
}

std::string rotate_property_string(const ComputedStyle& st) {
  if (!st.has_rotate_prop) return "none";
  const auto& fn = st.rotate_prop;
  if (fn.kind == TransformFunctionKind::Rotate3d) {
    auto n = [&](size_t i) { return i < fn.args.size() ? fmt_transform_number(fn.args[i]) : std::string("0"); };
    const double x = fn.args.size() > 0 ? fn.args[0] : 0.0;
    const double y = fn.args.size() > 1 ? fn.args[1] : 0.0;
    const double z = fn.args.size() > 2 ? fn.args[2] : 0.0;
    const double a = fn.args.size() > 3 ? fn.args[3] : 0.0;
    if (x == 1.0 && y == 0.0 && z == 0.0) return "x " + transform_angle_text(a);
    if (x == 0.0 && y == 1.0 && z == 0.0) return "y " + transform_angle_text(a);
    if (x == 0.0 && y == 0.0 && z == 1.0) return "z " + transform_angle_text(a);
    return n(0) + " " + n(1) + " " + n(2) + " " + transform_angle_text(a);
  }
  return transform_angle_text(fn.args.empty() ? 0.0 : fn.args[0]);
}

std::string scale_property_string(const ComputedStyle& st) {
  if (!st.has_scale_prop) return "none";
  const auto& fn = st.scale_prop;
  const double sx = fn.args.size() > 0 ? fn.args[0] : 1.0;
  const double sy = fn.args.size() > 1 ? fn.args[1] : sx;
  const double sz = fn.args.size() > 2 ? fn.args[2] : 1.0;
  if (sz != 1.0) return fmt_transform_number(sx) + " " + fmt_transform_number(sy) + " " + fmt_transform_number(sz);
  if (sy != sx) return fmt_transform_number(sx) + " " + fmt_transform_number(sy);
  return fmt_transform_number(sx);
}

std::string transform_origin_string(const ComputedStyle& st) {
  auto len = [](const TransformLength& l) { return transform_length_text(l.value, l.percent); };
  std::string out = len(st.transform_origin.x) + " " + len(st.transform_origin.y);
  if (st.transform_origin.z.value != 0.0) out += " " + len(st.transform_origin.z);
  return out;
}

namespace {

bool pure_percentage(std::string_view tok, double& fraction) {
  tok = trim_sv(tok);
  if (tok.size() < 2 || tok.back() != '%') return false;
  double n = 0.0;
  if (!parse_css_number(tok.substr(0, tok.size() - 1), n)) return false;
  fraction = n / 100.0;
  return true;
}

bool is_position_length(std::string_view tok, double em_px, const PropEnv& env) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  return eval_length_px(tok, em_px, 100.0, env.viewport_w_px, env.viewport_h_px,
                        static_cast<double>(env.root_font_px), 640, 384).has_value();
}

bool set_position_keyword(ObjectPositionAxis& axis, std::string_view tok, bool horizontal) {
  const std::string kw = lower_str(trim_sv(tok));
  if (kw == "center") {
    axis.anchor = 0.5;
    return true;
  }
  if (horizontal) {
    if (kw == "left") axis.anchor = 0.0;
    else if (kw == "right") axis.anchor = 1.0;
    else return false;
  } else {
    if (kw == "top") axis.anchor = 0.0;
    else if (kw == "bottom") axis.anchor = 1.0;
    else return false;
  }
  axis.offset.clear();
  axis.has_offset = false;
  axis.subtract = false;
  return true;
}

void set_position_coord(ObjectPositionAxis& axis, std::string_view tok) {
  double pct = 0.0;
  if (pure_percentage(tok, pct)) {
    axis.anchor = pct;
    axis.offset.clear();
    axis.has_offset = false;
    axis.subtract = false;
    return;
  }
  axis.anchor = 0.0;
  axis.offset = std::string(trim_sv(tok));
  axis.has_offset = true;
  axis.subtract = false;
}

bool parse_object_position(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                           ObjectPosition& out) {
  const auto toks = split_top_level_ws(value);
  if (toks.empty() || toks.size() == 3 || toks.size() > 4) return false;
  const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
  auto keyword_axis = [](std::string_view tok) {
    const std::string kw = lower_str(trim_sv(tok));
    if (kw == "left" || kw == "right") return 0;
    if (kw == "top" || kw == "bottom") return 1;
    if (kw == "center") return 2;
    return -1;
  };
  ObjectPosition pos;
  if (toks.size() == 1) {
    const int ka = keyword_axis(toks[0]);
    if (ka == 2) return true;  // center center (defaults)
    if (ka == 0) {
      if (!set_position_keyword(pos.x, toks[0], true)) return false;
      out = std::move(pos);
      return true;
    }
    if (ka == 1) {
      if (!set_position_keyword(pos.y, toks[0], false)) return false;
      out = std::move(pos);
      return true;
    }
    if (!is_position_length(toks[0], em_px, env)) return false;
    set_position_coord(pos.x, toks[0]);
    out = std::move(pos);
    return true;
  }
  if (toks.size() == 2) {
    const int ka = keyword_axis(toks[0]);
    const int kb = keyword_axis(toks[1]);
    if (ka >= 0 && kb >= 0) {
      if (ka == 2 && kb == 2) return true;
      if (ka == 2) {
        if (kb == 0) {
          set_position_keyword(pos.x, toks[1], true);
          set_position_keyword(pos.y, "center", false);
        } else {
          set_position_keyword(pos.x, "center", true);
          set_position_keyword(pos.y, toks[1], false);
        }
        out = std::move(pos);
        return true;
      }
      if (kb == 2) {
        if (ka == 0) {
          set_position_keyword(pos.x, toks[0], true);
          set_position_keyword(pos.y, "center", false);
        } else {
          set_position_keyword(pos.x, "center", true);
          set_position_keyword(pos.y, toks[0], false);
        }
        out = std::move(pos);
        return true;
      }
      if (ka == kb) return false;
      if (ka == 0) {
        set_position_keyword(pos.x, toks[0], true);
        set_position_keyword(pos.y, toks[1], false);
      } else {
        set_position_keyword(pos.x, toks[1], true);
        set_position_keyword(pos.y, toks[0], false);
      }
      out = std::move(pos);
      return true;
    }
    if (ka >= 0) {
      // A keyword followed by a length/percentage: keyword is horizontal.
      if (ka == 1 || !is_position_length(toks[1], em_px, env)) return false;
      set_position_keyword(pos.x, toks[0], true);
      set_position_coord(pos.y, toks[1]);
      out = std::move(pos);
      return true;
    }
    if (kb >= 0) {
      // A length/percentage followed by a keyword: keyword must be vertical.
      if (kb == 0 || !is_position_length(toks[0], em_px, env)) return false;
      set_position_coord(pos.x, toks[0]);
      set_position_keyword(pos.y, toks[1], false);
      out = std::move(pos);
      return true;
    }
    if (!is_position_length(toks[0], em_px, env) || !is_position_length(toks[1], em_px, env)) return false;
    set_position_coord(pos.x, toks[0]);
    set_position_coord(pos.y, toks[1]);
    out = std::move(pos);
    return true;
  }
  // Four values: two edge-keyword + offset pairs (one per axis).
  bool seen_x = false, seen_y = false;
  for (size_t i = 0; i < toks.size(); i += 2) {
    const std::string kw = lower_str(trim_sv(toks[i]));
    int axis = -1;
    if (kw == "left" || kw == "right") axis = 0;
    else if (kw == "top" || kw == "bottom") axis = 1;
    if (axis < 0 || !is_position_length(toks[i + 1], em_px, env)) return false;
    ObjectPositionAxis& target = axis == 0 ? pos.x : pos.y;
    bool& seen = axis == 0 ? seen_x : seen_y;
    if (seen) return false;
    seen = true;
    const bool far = kw == "right" || kw == "bottom";
    target.anchor = far ? 1.0 : 0.0;
    target.offset = std::string(trim_sv(toks[i + 1]));
    target.has_offset = true;
    target.subtract = far;
  }
  if (!seen_x || !seen_y) return false;
  out = std::move(pos);
  return true;
}

bool parse_clip_length_token(std::string_view tok, const PropEnv& env, const ComputedStyle& st, ClipLength& out,
                             bool allow_negative) {
  tok = trim_sv(tok);
  out = ClipLength{};
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    double n = 0.0;
    if (!parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
    out.value = n;
    out.percent = true;
  } else {
    const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
    const auto px = eval_length_px(tok, em_px, 100.0, env.viewport_w_px, env.viewport_h_px,
                                   static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
    if (!px || !std::isfinite(*px)) return false;
    out.value = *px;
    out.percent = false;
  }
  if (!allow_negative && out.value < 0.0) return false;
  return true;
}

bool parse_clip_radius_token(std::string_view tok, const PropEnv& env, const ComputedStyle& st, ClipRadius& out) {
  const std::string lo = lower_str(trim_sv(tok));
  if (lo == "closest-side") {
    out.kind = ClipRadiusKind::ClosestSide;
    out.length = ClipLength{};
    return true;
  }
  if (lo == "farthest-side") {
    out.kind = ClipRadiusKind::FarthestSide;
    out.length = ClipLength{};
    return true;
  }
  out.kind = ClipRadiusKind::Length;
  return parse_clip_length_token(tok, env, st, out.length, false);
}

bool parse_clip_position_value(std::string_view text, const PropEnv& env, const ComputedStyle& st,
                               ClipPosition& out) {
  ObjectPosition op;
  if (!parse_object_position(text, env, st, op)) return false;
  out = ClipPosition{};
  out.x.anchor = op.x.anchor;
  out.x.subtract = op.x.subtract;
  if (op.x.has_offset) {
    if (!parse_clip_length_token(op.x.offset, env, st, out.x.offset, true)) return false;
    out.x.has_offset = true;
  }
  out.y.anchor = op.y.anchor;
  out.y.subtract = op.y.subtract;
  if (op.y.has_offset) {
    if (!parse_clip_length_token(op.y.offset, env, st, out.y.offset, true)) return false;
    out.y.has_offset = true;
  }
  return true;
}

bool clip_box_keyword(std::string_view tok, ClipBox& out) {
  const std::string lo = lower_str(trim_sv(tok));
  if (lo == "border-box") out = ClipBox::BorderBox;
  else if (lo == "padding-box") out = ClipBox::PaddingBox;
  else if (lo == "content-box") out = ClipBox::ContentBox;
  else if (lo == "margin-box") out = ClipBox::MarginBox;
  else if (lo == "fill-box") out = ClipBox::FillBox;
  else if (lo == "stroke-box") out = ClipBox::StrokeBox;
  else if (lo == "view-box") out = ClipBox::ViewBox;
  else return false;
  return true;
}

bool split_clip_shape_at(std::string_view inner, std::vector<std::string_view>& before,
                         std::vector<std::string_view>& after, bool& has_at) {
  const auto toks = split_top_level_ws(inner);
  before.clear();
  after.clear();
  has_at = false;
  for (std::string_view t : toks) {
    if (!has_at && ieq(trim_sv(t), "at")) {
      has_at = true;
      continue;
    }
    if (has_at) after.push_back(t);
    else before.push_back(t);
  }
  if (has_at && after.empty()) return false;
  return true;
}

bool parse_clip_shape_function(std::string_view tok, const PropEnv& env, const ComputedStyle& st, ClipShape& out) {
  tok = trim_sv(tok);
  if (tok.empty() || tok.back() != ')') return false;
  const size_t open = tok.find('(');
  if (open == std::string_view::npos || open == 0) return false;
  const std::string name = lower_str(trim_sv(tok.substr(0, open)));
  const std::string_view inner = trim_sv(tok.substr(open + 1, tok.size() - open - 2));
  auto split_round = [&](std::vector<std::string_view>& geom, bool& has_round) -> bool {
    const auto toks = split_top_level_ws(inner);
    geom.clear();
    has_round = false;
    out.round = ClipLength{};
    out.round_ry = ClipLength{};
    out.has_round_ry = false;
    bool seen_round = false;
    std::vector<std::string_view> after;
    for (std::string_view t : toks) {
      if (!seen_round && ieq(trim_sv(t), "round")) {
        seen_round = true;
        has_round = true;
        continue;
      }
      if (seen_round) {
        after.push_back(t);
      } else {
        geom.push_back(t);
      }
    }
    if (seen_round) {
      if (after.empty() || after.size() > 2) return false;
      if (!parse_clip_length_token(after[0], env, st, out.round, false)) return false;
      if (after.size() == 2) {
        if (!parse_clip_length_token(after[1], env, st, out.round_ry, false)) return false;
        out.has_round_ry = true;
      } else {
        out.round_ry = out.round;
      }
    }
    return true;
  };

  if (name == "inset") {
    std::vector<std::string_view> toks;
    bool has_round = false;
    if (!split_round(toks, has_round)) return false;
    if (toks.empty() || toks.size() > 4) return false;
    ClipLength vals[4];
    for (size_t i = 0; i < toks.size(); ++i) {
      if (!parse_clip_length_token(toks[i], env, st, vals[i], true)) return false;
    }
    ClipLength top, right, bottom, left;
    if (toks.size() == 1) {
      top = right = bottom = left = vals[0];
    } else if (toks.size() == 2) {
      top = bottom = vals[0];
      right = left = vals[1];
    } else if (toks.size() == 3) {
      top = vals[0];
      right = left = vals[1];
      bottom = vals[2];
    } else {
      top = vals[0];
      right = vals[1];
      bottom = vals[2];
      left = vals[3];
    }
    out.kind = ClipPathKind::Inset;
    out.inset = {top, right, bottom, left};
    out.has_round = has_round;
    return true;
  }
  if (name == "rect") {
    std::vector<std::string_view> parts;
    bool has_round = false;
    const auto comma_parts = split_top_level(inner, ',');
    if (comma_parts.size() > 1) {
      if (comma_parts.size() != 4) return false;
      parts.assign(comma_parts.begin(), comma_parts.end());
    } else {
      std::vector<std::string_view> toks;
      if (!split_round(toks, has_round)) return false;
      if (toks.size() != 4) return false;
      parts = std::move(toks);
    }
    out.kind = ClipPathKind::Rect;
    for (size_t i = 0; i < 4; ++i) {
      const std::string_view t = trim_sv(parts[i]);
      if (ieq(t, "auto")) {
        out.rect_edges[i] = ClipLength{};
        out.rect_edges[i].is_auto = true;
      } else if (!parse_clip_length_token(t, env, st, out.rect_edges[i], true)) {
        return false;
      }
    }
    out.has_round = has_round;
    return true;
  }
  if (name == "circle" || name == "ellipse") {
    std::vector<std::string_view> geom;
    std::vector<std::string_view> pos;
    bool has_at = false;
    if (!split_clip_shape_at(inner, geom, pos, has_at)) return false;
    out.kind = name == "circle" ? ClipPathKind::Circle : ClipPathKind::Ellipse;
    if (has_at) {
      std::string pos_text;
      for (std::string_view t : pos) {
        if (!pos_text.empty()) pos_text.push_back(' ');
        pos_text.append(t.data(), t.size());
      }
      if (!parse_clip_position_value(pos_text, env, st, out.position)) return false;
    }
    if (name == "circle") {
      if (geom.empty()) {
        out.radius_x.kind = ClipRadiusKind::ClosestSide;
      } else if (geom.size() == 1) {
        if (!parse_clip_radius_token(geom[0], env, st, out.radius_x)) return false;
      } else {
        return false;
      }
    } else {
      if (geom.empty()) {
        out.radius_x.kind = ClipRadiusKind::ClosestSide;
        out.radius_y.kind = ClipRadiusKind::ClosestSide;
      } else if (geom.size() == 2) {
        if (!parse_clip_radius_token(geom[0], env, st, out.radius_x)) return false;
        if (!parse_clip_radius_token(geom[1], env, st, out.radius_y)) return false;
      } else {
        return false;
      }
    }
    return true;
  }
  if (name == "polygon") {
    if (inner.empty()) return false;
    const auto parts = split_top_level(inner, ',');
    if (parts.empty()) return false;
    size_t start = 0;
    const std::string first = lower_str(trim_sv(parts[0]));
    if (first == "nonzero" || first == "evenodd") {
      out.fill_rule = first == "evenodd" ? ClipFillRule::EvenOdd : ClipFillRule::NonZero;
      out.has_fill_rule = true;
      start = 1;
    }
    if (parts.size() - start < 3) return false;
    out.kind = ClipPathKind::Polygon;
    out.points.clear();
    for (size_t i = start; i < parts.size(); ++i) {
      const auto toks = split_top_level_ws(parts[i]);
      if (toks.size() != 2) return false;
      ClipPoint pt;
      if (!parse_clip_length_token(toks[0], env, st, pt.x, true)) return false;
      if (!parse_clip_length_token(toks[1], env, st, pt.y, true)) return false;
      out.points.push_back(pt);
    }
    return true;
  }
  if (name == "xywh") {
    std::vector<std::string_view> toks;
    bool has_round = false;
    if (!split_round(toks, has_round)) return false;
    if (toks.size() != 4) return false;
    if (!parse_clip_length_token(toks[0], env, st, out.x, true)) return false;
    if (!parse_clip_length_token(toks[1], env, st, out.y, true)) return false;
    if (!parse_clip_length_token(toks[2], env, st, out.w, false)) return false;
    if (!parse_clip_length_token(toks[3], env, st, out.h, false)) return false;
    out.kind = ClipPathKind::Xywh;
    out.has_round = has_round;
    return true;
  }
  if (name == "shape") {
    // CSS shape(): convert supported commands to SVG path data in CSS px so
    // the existing clip rasteriser can flatten curves/arcs.
    auto shape_coord = [&](std::string_view tk, bool horizontal, double& value) -> bool {
      ClipLength l;
      if (!parse_clip_length_token(tk, env, st, l, true)) return false;
      if (l.percent) {
        const double extent = horizontal ? static_cast<double>(env.viewport_w_px) : static_cast<double>(env.viewport_h_px);
        value = l.value * 0.01 * extent;
      } else {
        value = l.value;
      }
      return true;
    };
    auto num = [](double v) -> std::string {
      char buf[64];
      std::snprintf(buf, sizeof buf, "%.6g", v);
      return buf;
    };
    const auto parts = split_top_level(inner, ',');
    if (parts.empty()) return false;
    const auto from_toks = split_top_level_ws(trim_sv(parts[0]));
    if (from_toks.size() != 3 || !ieq(trim_sv(from_toks[0]), "from")) return false;
    double cx = 0.0, cy = 0.0;
    if (!shape_coord(from_toks[1], true, cx) || !shape_coord(from_toks[2], false, cy)) return false;
    std::string path = "M" + num(cx) + " " + num(cy);
    for (size_t pi = 1; pi < parts.size(); ++pi) {
      const auto toks = split_top_level_ws(trim_sv(parts[pi]));
      if (toks.empty()) return false;
      const std::string cmd = lower_str(trim_sv(toks[0]));
      if (cmd == "close") {
        if (toks.size() != 1) return false;
        path += " Z";
        continue;
      }
      bool relative = false;
      size_t ti = 1;
      if (ti < toks.size()) {
        const std::string rel = lower_str(trim_sv(toks[ti]));
        if (rel == "to") { relative = false; ++ti; }
        else if (rel == "by") { relative = true; ++ti; }
      }
      const size_t nargs = toks.size() - ti;
      if (cmd == "move" || cmd == "line") {
        if (nargs != 2) return false;
        double x = 0, y = 0;
        if (!shape_coord(toks[ti], true, x) || !shape_coord(toks[ti + 1], false, y)) return false;
        if (relative) { x += cx; y += cy; }
        cx = x; cy = y;
        path += cmd == "move" ? " M" : " L";
        path += num(cx) + " " + num(cy);
      } else if (cmd == "hline") {
        if (nargs != 1) return false;
        double x = 0;
        if (!shape_coord(toks[ti], true, x)) return false;
        if (relative) x += cx;
        cx = x;
        path += " H" + num(cx);
      } else if (cmd == "vline") {
        if (nargs != 1) return false;
        double y = 0;
        if (!shape_coord(toks[ti], false, y)) return false;
        if (relative) y += cy;
        cy = y;
        path += " V" + num(cy);
      } else if (cmd == "curve") {
        if (nargs != 6) return false;
        double vals[6]{};
        for (size_t k = 0; k < 6; ++k) {
          if (!shape_coord(toks[ti + k], k % 2 == 0, vals[k])) return false;
          if (relative) vals[k] += (k % 2 == 0) ? cx : cy;
        }
        path += " C";
        for (size_t k = 0; k < 6; ++k) path += (k ? " " : "") + num(vals[k]);
        cx = vals[4]; cy = vals[5];
      } else {
        return false;
      }
    }
    out.kind = ClipPathKind::Shape;
    out.path_data = std::move(path);
    return true;
  }
  if (name == "path") {
    // Optional fill-rule followed by a quoted SVG path string. The path
    // geometry is stored but not rasterised yet (see missing_features_css.md).
    std::string_view rest = inner;
    size_t i = 0;
    while (i < rest.size() && is_ws(rest[i])) ++i;
    const size_t ws_start = i;
    while (i < rest.size() && !is_ws(rest[i]) && rest[i] != ',') ++i;
    const std::string head = lower_str(rest.substr(ws_start, i - ws_start));
    if (head == "nonzero" || head == "evenodd") {
      out.fill_rule = head == "evenodd" ? ClipFillRule::EvenOdd : ClipFillRule::NonZero;
      out.has_fill_rule = true;
      while (i < rest.size() && (is_ws(rest[i]) || rest[i] == ',')) ++i;
      rest = trim_sv(rest.substr(i));
    }
    if (rest.size() < 2 || (rest.front() != '"' && rest.front() != '\'') || rest.back() != rest.front()) {
      return false;
    }
    out.kind = ClipPathKind::Path;
    out.path_data = std::string(rest.substr(1, rest.size() - 2));
    return true;
  }
  return false;
}

bool parse_shadow_list(std::string_view value, bool text_shadow, const PropEnv& env, const ComputedStyle& st,
                       std::vector<Shadow>& out) {
  out.clear();
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  if (ieq(v, "none")) return true;
  const double font_px = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
  const term::Color current = env.parent != nullptr ? env.parent->fg : st.fg;
  for (const std::string_view raw_seg : split_top_level(v, ',')) {
    const std::string_view seg = trim_sv(raw_seg);
    if (seg.empty()) return false;
    Shadow sh;
    std::array<double, 4> lens{};
    int nlen = 0;
    bool have_color = false;
    for (const std::string_view raw_tok : split_top_level_ws(seg)) {
      const std::string_view tok = trim_sv(raw_tok);
      if (tok.empty()) continue;
      if (ieq(tok, "inset")) {
        if (text_shadow || sh.inset) return false;
        sh.inset = true;
        continue;
      }
      // Try a length first. Percentages are not allowed in shadows.
      if (tok.find('%') == std::string_view::npos && nlen < 4) {
        const auto px = eval_length_px(tok, font_px, 0.0, env.viewport_w_px, env.viewport_h_px,
                                       static_cast<double>(env.root_font_px), env.container_w_px,
                                       env.container_h_px);
        if (px) {
          lens[static_cast<size_t>(nlen++)] = *px;
          continue;
        }
      }
      if (have_color) return false;
      const bool is_current = ieq(tok, "currentcolor");
      const auto c = resolve_color(tok, env, current);
      if (!c) return false;
      sh.current_color = is_current;
      sh.color = *c;
      double r = 0.0, g = 0.0, b = 0.0, a = 1.0;
      bool have_alpha = false;
      if (!is_current) {
        have_alpha = parse_color_rgb(tok, r, g, b, a);
        if (!have_alpha && tok.size() > 11 && ieq(tok.substr(0, 11), "light-dark(") && tok.back() == ')') {
          const auto parts = split_top_level(tok.substr(11, tok.size() - 12), ',');
          if (parts.size() == 2) {
            const std::string_view pick = trim_sv(env.prefers_dark ? parts[1] : parts[0]);
            have_alpha = parse_color_rgb(pick, r, g, b, a);
          }
        }
      }
      if (!have_alpha) a = 1.0;
      if (a < 0.0) a = 0.0;
      if (a > 1.0) a = 1.0;
      sh.alpha = a;
      sh.transparent = ieq(tok, "transparent") || (!is_current && c->v < 0) || a <= 0.0;
      have_color = true;
    }
    const int max_len = text_shadow ? 3 : 4;
    if (nlen < 2 || nlen > max_len) return false;
    if (text_shadow && sh.inset) return false;
    sh.x = lens[0];
    sh.y = lens[1];
    sh.blur = nlen >= 3 ? lens[2] : 0.0;
    sh.spread = (!text_shadow && nlen >= 4) ? lens[3] : 0.0;
    if (sh.blur < 0.0) return false;
    out.push_back(sh);
  }
  return !out.empty();
}

std::string grad_format_num(double v) {
  if (!std::isfinite(v) || std::fabs(v) < 1e-9) v = 0.0;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.4g", v);
  return buf;
}

bool parse_grad_angle(std::string_view tok, double& deg) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  const std::string lo = lower_str(tok);
  double n = 0.0;
  if (lo.size() > 3 && lo.compare(lo.size() - 3, 3, "deg") == 0) {
    if (!parse_css_number(tok.substr(0, tok.size() - 3), n)) return false;
    deg = n;
  } else if (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "grad") == 0) {
    if (!parse_css_number(tok.substr(0, tok.size() - 4), n)) return false;
    deg = n * 0.9;
  } else if (lo.size() > 3 && lo.compare(lo.size() - 3, 3, "rad") == 0) {
    if (!parse_css_number(tok.substr(0, tok.size() - 3), n)) return false;
    deg = n * 180.0 / 3.14159265358979323846;
  } else if (lo.size() > 4 && lo.compare(lo.size() - 4, 4, "turn") == 0) {
    if (!parse_css_number(tok.substr(0, tok.size() - 4), n)) return false;
    deg = n * 360.0;
  } else {
    if (!parse_css_number(tok, n)) return false;
    deg = n;
  }
  return std::isfinite(deg);
}

bool parse_grad_component(std::string_view tok, const PropEnv& env, const ComputedStyle& st, bool allow_angle,
                          bool allow_negative, GradientComponent& out) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  if (tok.back() == '%') {
    double n = 0.0;
    if (!parse_css_number(tok.substr(0, tok.size() - 1), n) || !std::isfinite(n)) return false;
    if (!allow_negative && n < 0.0) return false;
    out = GradientComponent{n, true, false};
    return true;
  }
  if (allow_angle) {
    double deg = 0.0;
    if (parse_grad_angle(tok, deg)) {
      out = GradientComponent{deg, false, true};
      return true;
    }
  }
  const double em_px = st.font_size_px > 0 ? static_cast<double>(st.font_size_px) : 16.0;
  const auto px = eval_length_px(tok, em_px, 100.0, env.viewport_w_px, env.viewport_h_px,
                                 static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
  if (!px || !std::isfinite(*px)) return false;
  if (!allow_negative && *px < 0.0) return false;
  out = GradientComponent{*px, false, false};
  return true;
}

bool parse_grad_color(std::string_view tok, GradientColor& out, bool prefers_dark = false) {
  tok = trim_sv(tok);
  if (tok.empty()) return false;
  if (ieq(tok, "currentcolor")) {
    out = GradientColor{};
    out.current_color = true;
    return true;
  }
  if (tok.size() > 11 && ieq(tok.substr(0, 11), "light-dark(") && tok.back() == ')') {
    const auto parts = split_top_level(tok.substr(11, tok.size() - 12), ',');
    if (parts.size() != 2) return false;
    const std::string_view pick = trim_sv(prefers_dark ? parts[1] : parts[0]);
    return parse_grad_color(pick, out, prefers_dark);
  }
  double r = 0.0, g = 0.0, b = 0.0, a = 1.0;
  if (!parse_color_rgb(tok, r, g, b, a)) return false;
  if (r < 0.0 || g < 0.0 || b < 0.0) return false;
  out = GradientColor{r, g, b, std::clamp(a, 0.0, 1.0), false};
  return true;
}

bool grad_arg_starts_with_color(std::string_view arg) {
  const auto toks = split_top_level_ws(trim_sv(arg));
  if (toks.empty()) return false;
  GradientColor c;
  return parse_grad_color(toks[0], c);
}

bool parse_linear_direction(std::string_view arg, Gradient& g) {
  const auto toks = split_top_level_ws(trim_sv(arg));
  if (toks.empty()) return false;
  const std::string first = lower_str(trim_sv(toks[0]));
  if (first == "to") {
    if (toks.size() != 2 && toks.size() != 3) return false;
    const std::string a = lower_str(trim_sv(toks[1]));
    if (toks.size() == 2) {
      if (a == "top") g.direction = GradientDirection::Top;
      else if (a == "right") g.direction = GradientDirection::Right;
      else if (a == "bottom") g.direction = GradientDirection::Bottom;
      else if (a == "left") g.direction = GradientDirection::Left;
      else return false;
      return true;
    }
    const std::string b = lower_str(trim_sv(toks[2]));
    bool h1 = a == "left" || a == "right", v1 = a == "top" || a == "bottom";
    bool h2 = b == "left" || b == "right", v2 = b == "top" || b == "bottom";
    if (!((h1 && v2) || (v1 && h2))) return false;
    const std::string h = h1 ? a : b;
    const std::string v = v1 ? a : b;
    if (h == "right" && v == "top") g.direction = GradientDirection::TopRight;
    else if (h == "left" && v == "top") g.direction = GradientDirection::TopLeft;
    else if (h == "right" && v == "bottom") g.direction = GradientDirection::BottomRight;
    else if (h == "left" && v == "bottom") g.direction = GradientDirection::BottomLeft;
    else return false;
    return true;
  }
  if (toks.size() != 1) return false;
  double deg = 0.0;
  if (!parse_grad_angle(trim_sv(toks[0]), deg)) return false;
  g.direction = GradientDirection::Angle;
  g.angle_deg = deg;
  return true;
}

bool radial_extent_keyword(std::string_view tok, GradientExtent& out) {
  const std::string lo = lower_str(tok);
  if (lo == "closest-side") out = GradientExtent::ClosestSide;
  else if (lo == "farthest-side") out = GradientExtent::FarthestSide;
  else if (lo == "closest-corner") out = GradientExtent::ClosestCorner;
  else if (lo == "farthest-corner") out = GradientExtent::FarthestCorner;
  else return false;
  return true;
}

bool gradient_axis_from_object(const ObjectPositionAxis& src, const PropEnv& env, const ComputedStyle& st,
                               GradientPositionAxis& out) {
  out = GradientPositionAxis{};
  out.anchor = src.anchor;
  out.has_offset = src.has_offset;
  out.subtract = src.subtract;
  if (src.has_offset) {
    if (!parse_grad_component(src.offset, env, st, false, true, out.offset)) return false;
  }
  return true;
}

bool parse_gradient_position_from_tokens(const std::vector<std::string_view>& toks, size_t start,
                                         const PropEnv& env, const ComputedStyle& st, GradientPosition& out) {
  if (start >= toks.size()) return false;
  std::string pos;
  for (size_t i = start; i < toks.size(); ++i) {
    if (!pos.empty()) pos.push_back(' ');
    pos.append(toks[i].data(), toks[i].size());
  }
  ObjectPosition op;
  if (!parse_object_position(pos, env, st, op)) return false;
  if (!gradient_axis_from_object(op.x, env, st, out.x)) return false;
  if (!gradient_axis_from_object(op.y, env, st, out.y)) return false;
  return true;
}

bool parse_radial_prelude(std::string_view arg, const PropEnv& env, const ComputedStyle& st, Gradient& g) {
  const auto toks = split_top_level_ws(trim_sv(arg));
  if (toks.empty()) return false;
  size_t at_idx = toks.size();
  for (size_t i = 0; i < toks.size(); ++i) {
    if (ieq(trim_sv(toks[i]), "at")) {
      if (at_idx != toks.size()) return false;
      at_idx = i;
    }
  }
  if (at_idx != toks.size()) {
    if (at_idx == 0 || at_idx + 1 >= toks.size()) return false;
    if (!parse_gradient_position_from_tokens(toks, at_idx + 1, env, st, g.position)) return false;
  }
  bool shape_set = false;
  bool size_kw = false;
  GradientShape shape = GradientShape::Ellipse;
  GradientExtent extent = GradientExtent::FarthestCorner;
  std::vector<GradientComponent> dims;
  for (size_t i = 0; i < at_idx; ++i) {
    const std::string lo = lower_str(trim_sv(toks[i]));
    if (lo == "circle" || lo == "ellipse") {
      if (shape_set) return false;
      shape_set = true;
      shape = lo == "circle" ? GradientShape::Circle : GradientShape::Ellipse;
      continue;
    }
    GradientExtent ext;
    if (radial_extent_keyword(lo, ext)) {
      if (size_kw || !dims.empty()) return false;
      size_kw = true;
      extent = ext;
      continue;
    }
    GradientComponent comp;
    if (!parse_grad_component(toks[i], env, st, false, false, comp)) return false;
    if (size_kw) return false;
    dims.push_back(comp);
  }
  if (dims.size() > 2) return false;
  g.shape = shape_set ? shape : (dims.size() == 1 ? GradientShape::Circle : GradientShape::Ellipse);
  if (dims.size() == 1) {
    if (shape_set && shape == GradientShape::Ellipse) return false;
    g.radial_size.kind = GradientExtent::Explicit;
    g.radial_size.rx = dims[0];
    g.radial_size.has_ry = false;
  } else if (dims.size() == 2) {
    if (shape_set && shape == GradientShape::Circle) return false;
    g.radial_size.kind = GradientExtent::Explicit;
    g.radial_size.rx = dims[0];
    g.radial_size.ry = dims[1];
    g.radial_size.has_ry = true;
  } else {
    g.radial_size.kind = size_kw ? extent : GradientExtent::FarthestCorner;
  }
  return true;
}

bool parse_conic_prelude(std::string_view arg, const PropEnv& env, const ComputedStyle& st, Gradient& g) {
  const auto toks = split_top_level_ws(trim_sv(arg));
  if (toks.empty()) return false;
  bool seen_from = false, seen_at = false;
  for (size_t i = 0; i < toks.size();) {
    const std::string lo = lower_str(trim_sv(toks[i]));
    if (lo == "from") {
      if (seen_from || i + 1 >= toks.size()) return false;
      if (!parse_grad_angle(toks[i + 1], g.from_angle_deg)) return false;
      seen_from = true;
      i += 2;
      continue;
    }
    if (lo == "at") {
      if (seen_at || i + 1 >= toks.size()) return false;
      size_t end = i + 1;
      while (end < toks.size() && !ieq(trim_sv(toks[end]), "from")) ++end;
      if (!parse_gradient_position_from_tokens(toks, i + 1, env, st, g.position)) return false;
      seen_at = true;
      i = end;
      continue;
    }
    return false;
  }
  return seen_from || seen_at;
}

bool parse_gradient_stops(const std::vector<std::string_view>& args, size_t start, bool conic, const PropEnv& env,
                          const ComputedStyle& st, Gradient& g) {
  g.stops.clear();
  g.hints.clear();
  for (size_t i = start; i < args.size(); ++i) {
    const std::string_view arg = trim_sv(args[i]);
    if (arg.empty()) return false;
    const auto toks = split_top_level_ws(arg);
    if (toks.empty()) return false;
    GradientStop stop;
    const bool color = parse_grad_color(toks[0], stop.color, env.prefers_dark);
    if (color) {
      if (toks.size() > 3) return false;
      std::vector<GradientComponent> positions;
      for (size_t j = 1; j < toks.size(); ++j) {
        GradientComponent comp;
        if (!parse_grad_component(toks[j], env, st, conic, true, comp)) return false;
        positions.push_back(comp);
      }
      if (positions.empty()) {
        stop.has_pos = false;
        g.stops.push_back(stop);
      } else if (positions.size() == 1) {
        stop.has_pos = true;
        stop.pos = positions[0];
        g.stops.push_back(stop);
      } else {
        if (positions[0].percent == positions[1].percent && positions[0].angle == positions[1].angle &&
            positions[1].value < positions[0].value) {
          return false;
        }
        stop.has_pos = true;
        stop.pos = positions[0];
        g.stops.push_back(stop);
        stop.pos = positions[1];
        g.stops.push_back(stop);
      }
      continue;
    }
    if (toks.size() != 1) return false;
    GradientComponent comp;
    if (!parse_grad_component(toks[0], env, st, conic, true, comp)) return false;
    if (g.stops.empty()) return false;
    for (const GradientHint& h : g.hints) {
      if (h.stop_index == g.stops.size()) return false;
    }
    GradientHint hint;
    hint.stop_index = g.stops.size();
    hint.pos = comp;
    g.hints.push_back(hint);
  }
  if (g.stops.size() < 2) return false;
  for (const GradientHint& h : g.hints) {
    if (h.stop_index == 0 || h.stop_index >= g.stops.size()) return false;
  }
  return true;
}

bool parse_gradient_impl(std::string_view text, const PropEnv& env, const ComputedStyle& st, Gradient& out) {
  text = trim_sv(text);
  if (text.empty() || text.back() != ')') return false;
  const size_t open = text.find('(');
  if (open == std::string_view::npos || open == 0 || open + 1 >= text.size()) return false;
  const std::string name = lower_str(trim_sv(text.substr(0, open)));
  Gradient g;
  if (name == "linear-gradient") g.kind = GradientKind::Linear;
  else if (name == "repeating-linear-gradient") { g.kind = GradientKind::Linear; g.repeating = true; }
  else if (name == "radial-gradient") g.kind = GradientKind::Radial;
  else if (name == "repeating-radial-gradient") { g.kind = GradientKind::Radial; g.repeating = true; }
  else if (name == "conic-gradient") g.kind = GradientKind::Conic;
  else if (name == "repeating-conic-gradient") { g.kind = GradientKind::Conic; g.repeating = true; }
  else return false;
  const std::string_view inner = trim_sv(text.substr(open + 1, text.size() - open - 2));
  if (inner.empty()) return false;
  const auto args = split_top_level(inner, ',');
  if (args.empty()) return false;
  size_t start = 0;
  std::string first_arg(args[0]);
  // Extract an optional interpolate method clause (`in <space> [<hue> hue]`)
  // from the first gradient argument. The prelude before it may be a
  // direction/shape/position; a gradient whose first argument is only the
  // method starts its colour stops at the next argument.
  {
    const auto toks = split_top_level_ws(trim_sv(args[0]));
    size_t in_idx = toks.size();
    for (size_t ti = 0; ti < toks.size(); ++ti) {
      if (ieq(trim_sv(toks[ti]), "in")) { in_idx = ti; break; }
    }
    if (in_idx < toks.size()) {
      if (in_idx + 1 >= toks.size()) return false;
      const std::string cs = lower_str(trim_sv(toks[in_idx + 1]));
      g.has_interpolation = true;
      if (cs == "srgb") g.color_space = GradientColorSpace::SRGB;
      else if (cs == "srgb-linear") g.color_space = GradientColorSpace::SRGBLinear;
      else if (cs == "display-p3") g.color_space = GradientColorSpace::DisplayP3;
      else if (cs == "xyz-d50") g.color_space = GradientColorSpace::XYZD50;
      else if (cs == "xyz" || cs == "xyz-d65") g.color_space = GradientColorSpace::XYZD65;
      else if (cs == "lab") g.color_space = GradientColorSpace::Lab;
      else if (cs == "lch") g.color_space = GradientColorSpace::LCH;
      else if (cs == "oklab") g.color_space = GradientColorSpace::Oklab;
      else if (cs == "oklch") g.color_space = GradientColorSpace::Oklch;
      else if (cs == "hsl") g.color_space = GradientColorSpace::HSL;
      else if (cs == "hwb") g.color_space = GradientColorSpace::HWB;
      else return false;
      size_t extra = in_idx + 2;
      if (extra < toks.size()) {
        const std::string hm = lower_str(trim_sv(toks[extra]));
        if (hm == "shorter") g.hue_method = GradientHueMethod::Shorter;
        else if (hm == "longer") g.hue_method = GradientHueMethod::Longer;
        else if (hm == "increasing") g.hue_method = GradientHueMethod::Increasing;
        else if (hm == "decreasing") g.hue_method = GradientHueMethod::Decreasing;
        else return false;
        ++extra;
        if (extra >= toks.size() || !ieq(trim_sv(toks[extra]), "hue")) return false;
        ++extra;
      }
      if (extra != toks.size()) return false;
      if (in_idx == 0) {
        start = 1;  // no direction/shape prelude before the colour stops
      } else {
        first_arg.clear();
        for (size_t ti = 0; ti < in_idx; ++ti) {
          if (!first_arg.empty()) first_arg += ' ';
          first_arg.append(toks[ti].data(), toks[ti].size());
        }
      }
    }
  }
  if (start == 0 && !grad_arg_starts_with_color(first_arg)) {
    bool ok = false;
    if (g.kind == GradientKind::Linear) ok = parse_linear_direction(first_arg, g);
    else if (g.kind == GradientKind::Radial) ok = parse_radial_prelude(first_arg, env, st, g);
    else ok = parse_conic_prelude(first_arg, env, st, g);
    if (!ok) return false;
    start = 1;
  }
  if (!parse_gradient_stops(args, start, g.kind == GradientKind::Conic, env, st, g)) return false;
  out = std::move(g);
  return true;
}

std::string serialize_grad_component(const GradientComponent& c) {
  std::string s = grad_format_num(c.value);
  if (c.percent) s.push_back('%');
  else if (c.angle) s += "deg";
  else s += "px";
  return s;
}

std::string serialize_grad_color(const GradientColor& c) {
  if (c.current_color) return "currentcolor";
  const std::string r = grad_format_num(std::round(c.r));
  const std::string g = grad_format_num(std::round(c.g));
  const std::string b = grad_format_num(std::round(c.b));
  if (c.a >= 0.9999) return "rgb(" + r + ", " + g + ", " + b + ")";
  return "rgba(" + r + ", " + g + ", " + b + ", " + grad_format_num(c.a) + ")";
}

std::string serialize_grad_axis_pair(const GradientPositionAxis& ax, bool horizontal) {
  const char* lo = horizontal ? "left" : "top";
  const char* hi = horizontal ? "right" : "bottom";
  if (ax.has_offset) {
    const std::string off = serialize_grad_component(ax.offset);
    return std::string(ax.subtract ? hi : lo) + " " + off;
  }
  if (std::fabs(ax.anchor - 0.5) < 1e-6) return std::string(lo) + " 50%";
  return std::string(ax.anchor >= 0.5 ? hi : lo) + " 0px";
}

std::string serialize_grad_position(const GradientPosition& pos) {
  if (!pos.x.has_offset && !pos.y.has_offset) {
    auto one = [](const GradientPositionAxis& ax, bool horizontal) -> std::string {
      if (std::fabs(ax.anchor - 0.5) < 1e-6) return "center";
      if (ax.anchor < 0.5) return horizontal ? "left" : "top";
      return horizontal ? "right" : "bottom";
    };
    const std::string x = one(pos.x, true);
    const std::string y = one(pos.y, false);
    if (x == "center" && y == "center") return "center";
    return x + " " + y;
  }
  return serialize_grad_axis_pair(pos.x, true) + " " + serialize_grad_axis_pair(pos.y, false);
}

std::string serialize_image_layer(const ImageLayer& layer) {
  if (layer.kind == ImageLayer::Kind::None) return "none";
  if (layer.kind == ImageLayer::Kind::Url) return "url(\"" + layer.url + "\")";
  const Gradient& g = layer.gradient;
  std::string name;
  if (g.repeating) name = "repeating-";
  if (g.kind == GradientKind::Linear) name += "linear-gradient(";
  else if (g.kind == GradientKind::Radial) name += "radial-gradient(";
  else name += "conic-gradient(";
  std::string out = name;
  if (g.kind == GradientKind::Linear) {
    switch (g.direction) {
      case GradientDirection::Angle: out += grad_format_num(g.angle_deg) + "deg"; break;
      case GradientDirection::Top: out += "to top"; break;
      case GradientDirection::Right: out += "to right"; break;
      case GradientDirection::Bottom: out += "to bottom"; break;
      case GradientDirection::Left: out += "to left"; break;
      case GradientDirection::TopRight: out += "to top right"; break;
      case GradientDirection::TopLeft: out += "to top left"; break;
      case GradientDirection::BottomRight: out += "to bottom right"; break;
      case GradientDirection::BottomLeft: out += "to bottom left"; break;
    }
    out += ", ";
  } else if (g.kind == GradientKind::Radial) {
    out += g.shape == GradientShape::Circle ? "circle" : "ellipse";
    out += ' ';
    if (g.radial_size.kind == GradientExtent::Explicit) {
      out += serialize_grad_component(g.radial_size.rx);
      if (g.radial_size.has_ry) {
        out += ' ';
        out += serialize_grad_component(g.radial_size.ry);
      }
    } else {
      switch (g.radial_size.kind) {
        case GradientExtent::ClosestSide: out += "closest-side"; break;
        case GradientExtent::FarthestSide: out += "farthest-side"; break;
        case GradientExtent::ClosestCorner: out += "closest-corner"; break;
        case GradientExtent::FarthestCorner: out += "farthest-corner"; break;
        case GradientExtent::Explicit: break;
      }
    }
    out += " at ";
    out += serialize_grad_position(g.position);
    out += ", ";
  } else {
    out += "from " + grad_format_num(g.from_angle_deg) + "deg at ";
    out += serialize_grad_position(g.position);
    out += ", ";
  }
  if (g.has_interpolation) {
    // Canonical form puts the interpolation method after any direction or
    // shape prelude, before the first comma.
    const char* sp = "srgb";
    switch (g.color_space) {
      case GradientColorSpace::SRGB: sp = "srgb"; break;
      case GradientColorSpace::SRGBLinear: sp = "srgb-linear"; break;
      case GradientColorSpace::DisplayP3: sp = "display-p3"; break;
      case GradientColorSpace::XYZD50: sp = "xyz-d50"; break;
      case GradientColorSpace::XYZD65: sp = "xyz"; break;
      case GradientColorSpace::Lab: sp = "lab"; break;
      case GradientColorSpace::LCH: sp = "lch"; break;
      case GradientColorSpace::Oklab: sp = "oklab"; break;
      case GradientColorSpace::Oklch: sp = "oklch"; break;
      case GradientColorSpace::HSL: sp = "hsl"; break;
      case GradientColorSpace::HWB: sp = "hwb"; break;
    }
    if (out.size() >= 2 && out.compare(out.size() - 2, 2, ", ") == 0) {
      out.insert(out.size() - 2, std::string(" in ") + sp);
    } else {
      if (out.back() != '(') out += ' ';
      out += "in ";
      out += sp;
      out += ", ";
    }
    if (g.hue_method != GradientHueMethod::Shorter) {
      // Insert the hue method before the comma separator.
      const char* hm = g.hue_method == GradientHueMethod::Longer ? "longer"
                       : g.hue_method == GradientHueMethod::Increasing ? "increasing"
                                                                     : "decreasing";
      const size_t pos = out.rfind(", ");
      if (pos != std::string::npos) out.insert(pos, std::string(" ") + hm + " hue");
    }
  }
  auto emit_hint = [&](size_t before) {
    for (const GradientHint& h : g.hints) {
      if (h.stop_index == before) {
        out += serialize_grad_component(h.pos);
        out += ", ";
      }
    }
  };
  for (size_t i = 0; i < g.stops.size(); ++i) {
    emit_hint(i);
    const GradientStop& s = g.stops[i];
    out += serialize_grad_color(s.color);
    if (s.has_pos) {
      out += ' ';
      out += serialize_grad_component(s.pos);
    }
    if (i + 1 < g.stops.size()) out += ", ";
  }
  out.push_back(')');
  return out;
}

std::string serialize_image_layers_impl(const std::vector<ImageLayer>& layers) {
  if (layers.empty()) return "none";
  std::string out;
  for (size_t i = 0; i < layers.size(); ++i) {
    if (i != 0) out += ", ";
    out += serialize_image_layer(layers[i]);
  }
  return out;
}

bool parse_image_layers_impl(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                             std::vector<ImageLayer>& out) {
  value = trim_sv(value);
  if (value.empty()) return false;
  if (ieq(value, "none")) {
    out.clear();
    return true;
  }
  std::vector<ImageLayer> layers;
  for (const std::string_view raw_part : split_top_level(value, ',')) {
    const std::string_view part = trim_sv(raw_part);
    if (part.empty()) return false;
    ImageLayer layer;
    if (ieq(part, "none")) {
      layer.kind = ImageLayer::Kind::None;
      layers.push_back(std::move(layer));
      continue;
    }
    bool is_none = false;
    std::string url;
    if (parse_css_url_or_none(part, is_none, url)) {
      if (is_none) layer.kind = ImageLayer::Kind::None;
      else {
        layer.kind = ImageLayer::Kind::Url;
        layer.url = std::move(url);
      }
      layers.push_back(std::move(layer));
      continue;
    }
    Gradient g;
    if (parse_gradient_impl(part, env, st, g)) {
      layer.kind = ImageLayer::Kind::Gradient;
      layer.gradient = std::move(g);
      layers.push_back(std::move(layer));
      continue;
    }
    return false;
  }
  out = std::move(layers);
  return true;
}

bool parse_layer_box(std::string_view tok, LayerBox& out, bool allow_text);
bool parse_repeat_pair(std::string_view value, BackgroundRepeat& rx, BackgroundRepeat& ry);

bool parse_mask_shorthand_layers(std::string_view value, const PropEnv& env, const ComputedStyle& st,
                                 std::vector<ImageLayer>& out) {
  std::vector<ImageLayer> layers;
  bool any_image = false;
  auto looks_len_or_pct = [](std::string_view t) {
    if (t.empty()) return false;
    const std::string s = lower_str(trim_sv(t));
    if (s == "auto" || s == "cover" || s == "contain" || s == "center" || s == "left" ||
        s == "right" || s == "top" || s == "bottom") return true;
    const char last = s.back();
    if (last == '%' || (last >= '0' && last <= '9') || s.find('(') != std::string::npos) return true;
    return eval_length_px(t, 16.0, 0.0, 640, 384).has_value();
  };
  for (const std::string_view raw_part : split_top_level(trim_sv(value), ',')) {
    const std::string_view part = trim_sv(raw_part);
    if (part.empty()) return false;
    ImageLayer layer;
    bool layer_has_image = false;
    bool slash = false;
    bool box_seen = false;
    std::string pos, size;
    for (const std::string_view raw_tok : split_top_level_ws(part)) {
      const std::string_view tok = trim_sv(raw_tok);
      if (tok.empty()) continue;
      bool is_none = false;
      std::string url;
      if (parse_css_url_or_none(tok, is_none, url)) {
        if (is_none) layer.kind = ImageLayer::Kind::None;
        else {
          layer.kind = ImageLayer::Kind::Url;
          layer.url = std::move(url);
        }
        layer_has_image = true;
        any_image = true;
        continue;
      }
      const std::string lo = lower_str(tok);
      if (lo.rfind("linear-gradient(", 0) == 0 || lo.rfind("radial-gradient(", 0) == 0 ||
          lo.rfind("conic-gradient(", 0) == 0 || lo.rfind("repeating-linear-gradient(", 0) == 0 ||
          lo.rfind("repeating-radial-gradient(", 0) == 0 || lo.rfind("repeating-conic-gradient(", 0) == 0) {
        Gradient g;
        if (!parse_gradient_impl(tok, env, st, g)) return false;
        layer.kind = ImageLayer::Kind::Gradient;
        layer.gradient = std::move(g);
        layer_has_image = true;
        any_image = true;
        continue;
      }
      if (lo == "match-source") { layer.mask_mode = MaskMode::MatchSource; continue; }
      if (lo == "alpha") { layer.mask_mode = MaskMode::Alpha; continue; }
      if (lo == "luminance") { layer.mask_mode = MaskMode::Luminance; continue; }
      if (lo == "add") { layer.mask_composite = MaskComposite::Add; continue; }
      if (lo == "subtract") { layer.mask_composite = MaskComposite::Subtract; continue; }
      if (lo == "intersect") { layer.mask_composite = MaskComposite::Intersect; continue; }
      if (lo == "exclude") { layer.mask_composite = MaskComposite::Exclude; continue; }
      if (lo == "no-repeat" || lo == "repeat" || lo == "repeat-x" || lo == "repeat-y" ||
          lo == "space" || lo == "round") {
        parse_repeat_pair(tok, layer.repeat_x, layer.repeat_y);
        continue;
      }
      LayerBox box = LayerBox::BorderBox;
      if (parse_layer_box(tok, box, false)) {
        if (!box_seen) { layer.origin = box; layer.clip = box; box_seen = true; }
        else layer.clip = box;
        continue;
      }
      if (lo == "/") { slash = true; continue; }
      const size_t sp = tok.find('/');
      if (sp != std::string_view::npos) {
        const std::string_view before = trim_sv(tok.substr(0, sp));
        const std::string_view after = trim_sv(tok.substr(sp + 1));
        if (!before.empty()) pos += (pos.empty() ? "" : " ") + std::string(before);
        if (!after.empty()) size += (size.empty() ? "" : " ") + std::string(after);
        slash = true;
        continue;
      }
      if (slash) {
        if (!size.empty()) size += ' ';
        size += std::string(tok);
        continue;
      }
      if (looks_len_or_pct(tok)) {
        if (!pos.empty()) pos += ' ';
        pos += std::string(tok);
      }
    }
    if (!pos.empty()) layer.position = lower_str(pos);
    if (!size.empty()) layer.size = lower_str(size);
    if (!layer_has_image) layer.kind = ImageLayer::Kind::None;
    layers.push_back(std::move(layer));
  }
  if (!any_image) {
    out.clear();
    return true;
  }
  out = std::move(layers);
  return true;
}

void sync_bg_legacy_fields(ComputedStyle& st) {
  if (st.bg_layers.empty()) return;
  size_t pick = 0;
  for (size_t i = 0; i < st.bg_layers.size(); ++i) {
    if (st.bg_layers[i].kind == ImageLayer::Kind::Url) {
      pick = i;
      break;
    }
  }
  const ImageLayer& layer = st.bg_layers[pick];
  st.bg_position = layer.position;
  st.bg_size = layer.size;
  st.bg_repeat = layer.repeat_x != BackgroundRepeat::NoRepeat || layer.repeat_y != BackgroundRepeat::NoRepeat;
}

void assign_image_layer_flags(ComputedStyle& st, const std::vector<ImageLayer>& layers, bool mask) {
  bool has_url = false;
  bool has_gradient = false;
  std::string first_url;
  for (const ImageLayer& layer : layers) {
    if (layer.kind == ImageLayer::Kind::Url) {
      if (!has_url) first_url = layer.url;
      has_url = true;
    } else if (layer.kind == ImageLayer::Kind::Gradient) {
      has_gradient = true;
    }
  }
  std::vector<ImageLayer> out = layers;
  // Preserve geometry/compositing longhands parsed before the image list.
  // Short lists repeat cyclically to cover every layer, as in CSS.
  const std::vector<ImageLayer>& old = mask ? st.mask_layers : st.bg_layers;
  for (size_t i = 0; i < out.size() && !old.empty(); ++i) {
    const ImageLayer& src = old[i % old.size()];
    out[i].repeat_x = src.repeat_x;
    out[i].repeat_y = src.repeat_y;
    out[i].position = src.position;
    out[i].size = src.size;
    out[i].clip = src.clip;
    out[i].origin = src.origin;
    out[i].attachment = src.attachment;
    out[i].blend_mode = src.blend_mode;
    out[i].mask_mode = src.mask_mode;
    out[i].mask_composite = src.mask_composite;
  }
  if (mask) {
    st.mask_layers = std::move(out);
    st.mask_url = first_url;
    st.has_mask = has_url || has_gradient;
    st.has_mask_gradient = has_gradient;
  } else {
    st.bg_layers = std::move(out);
    st.bg_image_url = first_url;
    st.has_bg_image = has_url;
    st.has_bg_gradient = has_gradient;
    sync_bg_legacy_fields(st);
  }
}

// Ensures a layer list has at least n entries so longhands can be parsed in
// any order relative to background-image/mask-image.
void ensure_layer_count(std::vector<ImageLayer>& layers, size_t n) {
  while (layers.size() < n) {
    ImageLayer l;
    if (!layers.empty()) {
      l.repeat_x = layers.back().repeat_x;
      l.repeat_y = layers.back().repeat_y;
      l.position = layers.back().position;
      l.size = layers.back().size;
      l.clip = layers.back().clip;
      l.origin = layers.back().origin;
      l.attachment = layers.back().attachment;
      l.blend_mode = layers.back().blend_mode;
      l.mask_mode = layers.back().mask_mode;
      l.mask_composite = layers.back().mask_composite;
    }
    layers.push_back(std::move(l));
  }
}

bool parse_layer_box(std::string_view tok, LayerBox& out, bool allow_text) {
  const std::string lo = lower_str(trim_sv(tok));
  if (lo == "border-box") out = LayerBox::BorderBox;
  else if (lo == "padding-box") out = LayerBox::PaddingBox;
  else if (lo == "content-box" || lo == "fill-box") out = LayerBox::ContentBox;
  else if (lo == "margin-box" || lo == "stroke-box" || lo == "view-box" || lo == "no-clip")
    out = LayerBox::BorderBox;
  else if (allow_text && lo == "text") out = LayerBox::Text;
  else return false;
  return true;
}

bool parse_blend_mode(std::string_view tok, BlendMode& out) {
  const std::string lo = lower_str(trim_sv(tok));
  if (lo == "normal") out = BlendMode::Normal;
  else if (lo == "multiply") out = BlendMode::Multiply;
  else if (lo == "screen") out = BlendMode::Screen;
  else if (lo == "overlay") out = BlendMode::Overlay;
  else if (lo == "darken") out = BlendMode::Darken;
  else if (lo == "lighten") out = BlendMode::Lighten;
  else if (lo == "color-dodge") out = BlendMode::ColorDodge;
  else if (lo == "color-burn") out = BlendMode::ColorBurn;
  else if (lo == "hard-light") out = BlendMode::HardLight;
  else if (lo == "soft-light") out = BlendMode::SoftLight;
  else if (lo == "difference") out = BlendMode::Difference;
  else if (lo == "exclusion") out = BlendMode::Exclusion;
  else if (lo == "hue") out = BlendMode::Hue;
  else if (lo == "saturation") out = BlendMode::Saturation;
  else if (lo == "color") out = BlendMode::Color;
  else if (lo == "luminosity") out = BlendMode::Luminosity;
  else return false;
  return true;
}

bool parse_repeat_pair(std::string_view value, BackgroundRepeat& rx, BackgroundRepeat& ry) {
  const auto toks = split_top_level_ws(trim_sv(value));
  if (toks.empty() || toks.size() > 2) return false;
  auto one = [](std::string_view t, BackgroundRepeat& out) -> bool {
    const std::string lo = lower_str(trim_sv(t));
    if (lo == "repeat") out = BackgroundRepeat::Repeat;
    else if (lo == "no-repeat") out = BackgroundRepeat::NoRepeat;
    else if (lo == "space") out = BackgroundRepeat::Space;
    else if (lo == "round") out = BackgroundRepeat::Round;
    else if (lo == "repeat-x" || lo == "repeat-y") return false;
    else return false;
    return true;
  };
  const std::string first = lower_str(trim_sv(toks[0]));
  if (toks.size() == 1 && (first == "repeat-x" || first == "repeat-y")) {
    rx = first == "repeat-x" ? BackgroundRepeat::Repeat : BackgroundRepeat::NoRepeat;
    ry = first == "repeat-y" ? BackgroundRepeat::Repeat : BackgroundRepeat::NoRepeat;
    return true;
  }
  if (!one(toks[0], rx)) return false;
  ry = rx;
  if (toks.size() == 2 && !one(toks[1], ry)) return false;
  return true;
}

}  // namespace

bool parse_gradient(std::string_view text, const PropEnv& env, const ComputedStyle& st, Gradient& out) {
  return parse_gradient_impl(text, env, st, out);
}

std::string serialize_gradient(const Gradient& g) {
  ImageLayer layer;
  layer.kind = ImageLayer::Kind::Gradient;
  layer.gradient = g;
  return serialize_image_layer(layer);
}

std::string serialize_image_layers(const std::vector<ImageLayer>& layers) {
  return serialize_image_layers_impl(layers);
}

bool apply_longhand(ComputedStyle& st, std::string_view name, std::string_view value, const PropEnv& env) {
  std::string nbuf;
  const std::string_view n = normalize_property_sv(name, nbuf);
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  const std::string lo = lower_str(v);
  if (n == "container-name") {
    if (lo == "none") {
      st.container_names.clear();
      return true;
    }
    std::vector<std::string> parsed;
    for (auto part : split_top_level_ws(v)) {
      const std::string plo = lower_str(part);
      if (plo == "none" || plo == "and" || plo == "or" || plo == "not") return false;
      parsed.emplace_back(part);
    }
    if (parsed.empty()) return false;
    st.container_names = std::move(parsed);
    return true;
  }
  if (n == "container-type") {
    if (lo == "size") st.container_type = ComputedStyle::ContainerType::Size;
    else if (lo == "inline-size") st.container_type = ComputedStyle::ContainerType::InlineSize;
    else if (lo == "normal") st.container_type = ComputedStyle::ContainerType::None;
    else return false;
    return true;
  }
  if (n == "container") {
    const auto parts = split_top_level(v, '/');
    if (parts.size() > 2) return false;
    const std::string t = parts.size() == 1 ? "normal" : lower_str(trim_sv(parts[1]));
    ComputedStyle::ContainerType ctype = ComputedStyle::ContainerType::None;
    if (t == "size") ctype = ComputedStyle::ContainerType::Size;
    else if (t == "inline-size") ctype = ComputedStyle::ContainerType::InlineSize;
    else if (t == "normal") ctype = ComputedStyle::ContainerType::None;
    else return false;
    std::vector<std::string> parsed;
    const std::string_view name_part = trim_sv(parts[0]);
    if (!ieq(name_part, "none")) {
      for (auto part : split_top_level_ws(name_part)) {
        const std::string plo = lower_str(part);
        if (plo == "none" || plo == "and" || plo == "or" || plo == "not") return false;
        parsed.emplace_back(part);
      }
      if (parsed.empty()) return false;
    }
    st.container_names = std::move(parsed);
    st.container_type = ctype;
    return true;
  }
  if (n == "object-fit") {
    if (lo == "fill") st.object_fit = ObjectFit::Fill;
    else if (lo == "contain") st.object_fit = ObjectFit::Contain;
    else if (lo == "cover") st.object_fit = ObjectFit::Cover;
    else if (lo == "none") st.object_fit = ObjectFit::None;
    else if (lo == "scale-down") st.object_fit = ObjectFit::ScaleDown;
    else return false;
    return true;
  }
  if (n == "object-position") {
    ObjectPosition pos;
    if (!parse_object_position(v, env, st, pos)) return false;
    st.object_position = std::move(pos);
    return true;
  }
  if (n == "animation-name") {
    if (lo == "none") {
      st.animation_names.clear();
      return true;
    }
    std::vector<std::string> names;
    for (const std::string_view part : split_top_level(v, ',')) {
      const std::string_view t = trim_sv(part);
      if (t.empty()) return false;
      if (ieq(t, "none")) {
        names.emplace_back("none");
        continue;
      }
      std::string kname;
      if (!is_valid_keyframe_name(t, kname)) return false;
      names.push_back(std::move(kname));
    }
    if (names.empty()) return false;
    st.animation_names = std::move(names);
    return true;
  }
  if (n == "animation-duration" || n == "transition-duration" ||
      n == "animation-delay" || n == "transition-delay") {
    const bool is_duration = n == "animation-duration" || n == "transition-duration";
    std::vector<double> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      const std::string_view t = trim_sv(part);
      double secs = 0.0;
      if (!parse_css_time_s(t, secs)) return false;
      if (is_duration && secs < 0.0) return false;
      vals.push_back(secs);
    }
    if (vals.empty()) return false;
    if (n == "animation-duration") st.animation_durations = std::move(vals);
    else if (n == "animation-delay") st.animation_delays = std::move(vals);
    else if (n == "transition-duration") st.transition_durations = std::move(vals);
    else st.transition_delays = std::move(vals);
    return true;
  }
  if (n == "animation-timing-function" || n == "transition-timing-function") {
    std::vector<TimingFunction> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      TimingFunction tf;
      if (!parse_timing_function(trim_sv(part), tf)) return false;
      vals.push_back(tf);
    }
    if (vals.empty()) return false;
    if (n == "animation-timing-function") st.animation_timings = std::move(vals);
    else st.transition_timings = std::move(vals);
    return true;
  }
  if (n == "animation-iteration-count") {
    std::vector<double> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      double c = 0.0;
      if (!parse_animation_iteration_count(trim_sv(part), c)) return false;
      vals.push_back(c);
    }
    if (vals.empty()) return false;
    st.animation_iteration_counts = std::move(vals);
    return true;
  }
  if (n == "animation-direction" || n == "animation-fill-mode" || n == "animation-play-state") {
    std::vector<AnimationDirection> dirs;
    std::vector<AnimationFillMode> fills;
    std::vector<AnimationPlayState> plays;
    for (const std::string_view part : split_top_level(v, ',')) {
      const std::string_view t = trim_sv(part);
      if (n == "animation-direction") {
        AnimationDirection d;
        if (!parse_animation_direction(t, d)) return false;
        dirs.push_back(d);
      } else if (n == "animation-fill-mode") {
        AnimationFillMode f;
        if (!parse_animation_fill_mode(t, f)) return false;
        fills.push_back(f);
      } else {
        AnimationPlayState ps;
        if (!parse_animation_play_state(t, ps)) return false;
        plays.push_back(ps);
      }
    }
    if (n == "animation-direction") {
      if (dirs.empty()) return false;
      st.animation_directions = std::move(dirs);
    } else if (n == "animation-fill-mode") {
      if (fills.empty()) return false;
      st.animation_fill_modes = std::move(fills);
    } else {
      if (plays.empty()) return false;
      st.animation_play_states = std::move(plays);
    }
    return true;
  }
  if (n == "animation-timeline") {
    std::vector<std::string> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      std::string out;
      if (!parse_animation_timeline_token(trim_sv(part), out)) return false;
      vals.push_back(std::move(out));
    }
    if (vals.empty()) return false;
    st.animation_timelines = std::move(vals);
    return true;
  }
  if (n == "animation-range-start" || n == "animation-range-end") {
    std::vector<std::string> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      std::string out;
      if (!parse_animation_range_token(trim_sv(part), out)) return false;
      vals.push_back(std::move(out));
    }
    if (vals.empty()) return false;
    if (n == "animation-range-start") st.animation_range_starts = std::move(vals);
    else st.animation_range_ends = std::move(vals);
    return true;
  }
  if (n == "transition-property") {
    if (lo == "none") {
      st.transition_properties.clear();
      return true;
    }
    std::vector<std::string> props;
    for (const std::string_view part : split_top_level(v, ',')) {
      const std::string_view t = trim_sv(part);
      if (t.empty() || ieq(t, "none")) return false;
      if (ieq(t, "all")) {
        props.emplace_back("all");
        continue;
      }
      std::string pname;
      if (!is_valid_keyframe_name(t, pname)) return false;
      props.push_back(std::move(pname));
    }
    if (props.empty()) return false;
    st.transition_properties = std::move(props);
    return true;
  }
  if (n == "transition-behavior") {
    std::vector<TransitionBehavior> vals;
    for (const std::string_view part : split_top_level(v, ',')) {
      TransitionBehavior b;
      if (!parse_transition_behavior(trim_sv(part), b)) return false;
      vals.push_back(b);
    }
    if (vals.empty()) return false;
    st.transition_behaviors = std::move(vals);
    return true;
  }

  auto color_of = [&](term::Color current) -> std::optional<term::Color> { return resolve_color(v, env, current); };
  auto set_border_side = [&](BorderSide& side, std::string_view which) -> bool {
    if (which == "width") {
      double px = 0;
      if (lo == "thin") px = 1;
      else if (lo == "medium") px = 3;
      else if (lo == "thick") px = 5;
      else {
        const auto lpx = eval_length_px(v, static_cast<double>(st.font_size_px), 0.0,
                                          env.viewport_w_px, env.viewport_h_px,
                                          static_cast<double>(env.root_font_px),
                                          env.container_w_px, env.container_h_px);
        if (!lpx) return false;
        px = *lpx;
      }
      side.width = px > 0.0 ? 1 : 0;  // terminal mapping: any positive width draws one cell
      return true;
    }
    if (which == "style") {
      BorderStyle bs = BorderStyle::None;
      if (lo == "none") bs = BorderStyle::None;
      else if (lo == "hidden") bs = BorderStyle::Hidden;
      else if (lo == "solid") bs = BorderStyle::Solid;
      else if (lo == "dashed") bs = BorderStyle::Dashed;
      else if (lo == "dotted") bs = BorderStyle::Dotted;
      else if (lo == "double") bs = BorderStyle::Double;
      else if (lo == "groove") bs = BorderStyle::Groove;
      else if (lo == "ridge") bs = BorderStyle::Ridge;
      else if (lo == "inset") bs = BorderStyle::Inset;
      else if (lo == "outset") bs = BorderStyle::Outset;
      else return false;
      side.style = bs;
      return true;
    }
    if (which == "color") {
      if (ieq(v, "currentcolor")) {
        side.current_color = true;
        return true;
      }
      const auto c = color_of(st.fg);
      if (!c) return false;
      side.current_color = false;
      side.color = *c;
      return true;
    }
    return false;
  };

  if (n == "display") {
    if (lo == "none") st.display = Display::None;
    else if (lo == "block") st.display = Display::Block;
    else if (lo == "inline") st.display = Display::Inline;
    else if (lo == "inline-block") st.display = Display::InlineBlock;
    else if (lo == "list-item") st.display = Display::ListItem;
    else if (lo == "flex" || lo == "-webkit-box" || lo == "-ms-flexbox") st.display = Display::Flex;
    else if (lo == "inline-flex") st.display = Display::InlineFlex;
    else if (lo == "grid" || lo == "inline-grid") st.display = lo == "grid" ? Display::Grid : Display::InlineGrid;
    else if (lo == "table" || lo == "inline-table") st.display = Display::Table;
    else if (lo == "table-row-group" || lo == "table-header-group" || lo == "table-footer-group")
      st.display = Display::TableRowGroup;
    else if (lo == "table-row") st.display = Display::TableRow;
    else if (lo == "table-cell") st.display = Display::TableCell;
    else if (lo == "table-column") st.display = Display::TableColumn;
    else if (lo == "table-column-group") st.display = Display::TableColumnGroup;
    else if (lo == "table-caption") st.display = Display::TableCaption;
    else if (lo == "flow-root") st.display = Display::FlowRoot;
    else if (lo == "contents") st.display = Display::Contents;
    else if (lo == "ruby" || lo == "ruby-base" || lo == "ruby-text" || lo == "ruby-base-container" ||
             lo == "ruby-text-container") st.display = Display::Inline;
    else if (lo == "math") st.display = Display::InlineBlock;
    else if (lo == "block flow-root" || lo == "flow-root block") st.display = Display::FlowRoot;
    else if (lo.find("flex") != std::string::npos) st.display = Display::Flex;
    else if (lo.find("grid") != std::string::npos) st.display = Display::Grid;
    else if (lo.find("list-item") != std::string::npos) st.display = Display::ListItem;
    else if (lo.find("inline") != std::string::npos) st.display = Display::Inline;
    else if (lo.find("block") != std::string::npos) st.display = Display::Block;
    else return false;
    return true;
  }
  if (n == "visibility") {
    if (lo == "visible") st.visible = true;
    else if (lo == "hidden" || lo == "collapse") st.visible = false;
    else return false;
    return true;
  }
  if (n == "opacity") {
    double val = 0;
    if (!parse_plain_number(v, val) && !(v.back() == '%' && parse_plain_number(v.substr(0, v.size() - 1), val))) {
      return false;
    }
    if (v.back() == '%') val /= 100.0;
    val = std::clamp(val, 0.0, 1.0);
    st.opacity = val;
    st.dim = val < 0.5;
    return true;
  }
  if (n == "position") {
    if (lo == "static") st.position = Position::Static;
    else if (lo == "relative") st.position = Position::Relative;
    else if (lo == "absolute") st.position = Position::Absolute;
    else if (lo == "fixed") st.position = Position::Fixed;
    else if (lo == "sticky" || lo == "-webkit-sticky") st.position = Position::Sticky;
    else return false;
    return true;
  }
  if (n == "top" || n == "right" || n == "bottom" || n == "left") {
    bool& has = n == "top" ? st.has_top : n == "right" ? st.has_right : n == "bottom" ? st.has_bottom : st.has_left;
    int& dst = n == "top" ? st.top : n == "right" ? st.right : n == "bottom" ? st.bottom : st.left;
    if (lo == "auto") {
      has = false;
      dst = 0;
      return true;
    }
    const bool vertical = n == "top" || n == "bottom";
    // Percentage top/bottom in a containing block without a definite height
    // computes to auto (the static position), not against the viewport.
    if (vertical && env.percent_rows < 0 && v.find('%') != std::string_view::npos) {
      has = false;
      dst = 0;
      return true;
    }
    const auto c = len_cells(v, vertical, env, st, true);
    if (!c) return false;
    has = true;
    dst = *c;
    return true;
  }
  if (n == "float") {
    if (lo == "none") st.float_mode = FloatMode::None;
    else if (lo == "left" || lo == "inline-start") st.float_mode = FloatMode::Left;
    else if (lo == "right" || lo == "inline-end") st.float_mode = FloatMode::Right;
    else return false;
    return true;
  }
  if (n == "clear") {
    if (lo == "none") st.clear_mode = ClearMode::None;
    else if (lo == "left" || lo == "inline-start") st.clear_mode = ClearMode::Left;
    else if (lo == "right" || lo == "inline-end") st.clear_mode = ClearMode::Right;
    else if (lo == "both") st.clear_mode = ClearMode::Both;
    else return false;
    return true;
  }
  if (n == "z-index") {
    if (lo == "auto") {
      st.z_index_auto = true;
      st.z_index = 0;
      return true;
    }
    int z = 0;
    if (!parse_integer(v, z)) return false;
    st.z_index_auto = false;
    st.z_index = z;
    return true;
  }
  if (n == "color") {
    const term::Color base = env.parent != nullptr ? env.parent->fg : st.fg;
    const auto c = resolve_color(v, env, base);
    if (!c) return false;
    bool transparent = ieq(v, "transparent");
    double cr = 0, cg = 0, cb = 0, ca = 1;
    if (!transparent && parse_color_rgb(v, cr, cg, cb, ca) && ca <= 0.0) transparent = true;
    if (!transparent && v.size() > 11 && ieq(v.substr(0, 11), "light-dark(") && v.back() == ')') {
      const auto parts = split_top_level(v.substr(11, v.size() - 12), ',');
      if (parts.size() == 2) {
        const std::string_view pick = trim_sv(env.prefers_dark ? parts[1] : parts[0]);
        transparent = ieq(pick, "transparent");
        if (!transparent && parse_color_rgb(pick, cr, cg, cb, ca) && ca <= 0.0) transparent = true;
      }
    }
    st.fg = *c;
    st.fg_transparent = transparent;
    if (c->v >= 0) st.link = false;
    return true;
  }
  if (n == "background-color") {
    const auto c = color_of(st.fg);
    if (!c) return false;
    st.bg = *c;
    st.own_bg = true;
    return true;
  }
  if (n == "background-image") {
    std::vector<ImageLayer> layers;
    if (!parse_image_layers_impl(v, env, st, layers)) return false;
    assign_image_layer_flags(st, layers, false);
    return true;
  }
  if (n == "background-position") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<std::string> vals;
    vals.reserve(parts.size());
    for (const std::string_view raw : parts) {
      const std::string_view p = trim_sv(raw);
      if (p.empty()) return false;
      vals.push_back(lower_str(p));
    }
    ensure_layer_count(st.bg_layers, vals.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) st.bg_layers[i].position = vals[i % vals.size()];
    sync_bg_legacy_fields(st);
    return true;
  }
  if (n == "background-size") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<std::string> vals;
    vals.reserve(parts.size());
    for (const std::string_view raw : parts) {
      const std::string_view p = trim_sv(raw);
      if (p.empty()) return false;
      vals.push_back(lower_str(p));
    }
    ensure_layer_count(st.bg_layers, vals.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) st.bg_layers[i].size = vals[i % vals.size()];
    sync_bg_legacy_fields(st);
    return true;
  }
  if (n == "background-repeat") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<BackgroundRepeat> rx, ry;
    rx.reserve(parts.size());
    ry.reserve(parts.size());
    for (const std::string_view part : parts) {
      BackgroundRepeat x = BackgroundRepeat::Repeat, y = BackgroundRepeat::Repeat;
      if (!parse_repeat_pair(part, x, y)) return false;
      rx.push_back(x);
      ry.push_back(y);
    }
    ensure_layer_count(st.bg_layers, rx.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) {
      st.bg_layers[i].repeat_x = rx[i % rx.size()];
      st.bg_layers[i].repeat_y = ry[i % ry.size()];
    }
    sync_bg_legacy_fields(st);
    return true;
  }
  if (n == "background-attachment") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<BackgroundAttachment> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      const std::string t = lower_str(trim_sv(part));
      if (t == "scroll") vals.push_back(BackgroundAttachment::Scroll);
      else if (t == "fixed") vals.push_back(BackgroundAttachment::Fixed);
      else if (t == "local") vals.push_back(BackgroundAttachment::Local);
      else return false;
    }
    ensure_layer_count(st.bg_layers, vals.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) st.bg_layers[i].attachment = vals[i % vals.size()];
    return true;
  }
  if (n == "background-clip" || n == "background-origin") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<LayerBox> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      LayerBox box = LayerBox::BorderBox;
      if (!parse_layer_box(part, box, n == "background-clip")) return false;
      vals.push_back(box);
    }
    ensure_layer_count(st.bg_layers, vals.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) {
      if (n == "background-clip") st.bg_layers[i].clip = vals[i % vals.size()];
      else st.bg_layers[i].origin = vals[i % vals.size()];
    }
    return true;
  }
  if (n == "background-blend-mode") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<BlendMode> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      BlendMode bm = BlendMode::Normal;
      if (!parse_blend_mode(part, bm)) return false;
      vals.push_back(bm);
    }
    ensure_layer_count(st.bg_layers, vals.size());
    for (size_t i = 0; i < st.bg_layers.size(); ++i) st.bg_layers[i].blend_mode = vals[i % vals.size()];
    return true;
  }
  if (n == "width" || n == "height" || n == "min-width" || n == "min-height" || n == "max-width" ||
      n == "max-height") {
    const bool vertical = n == "height" || n == "min-height" || n == "max-height";
    const bool is_max = n.rfind("max-", 0) == 0;
    const bool is_min = n.rfind("min-", 0) == 0;
    if (lo == "auto" || lo == "min-content" || lo == "max-content" || lo == "fit-content" || lo == "stretch" ||
        lo == "-webkit-fill-available") {
      if (n == "width") st.width = -1;
      else if (n == "height") st.height = -1;
      else if (is_min) {
        if (n == "min-width") st.min_width = 0;
        else st.min_height = 0;
      } else {
        if (n == "max-width") st.max_width = -1;
        else st.max_height = -1;
      }
      return true;
    }
    if (lo == "none" && is_max) {
      if (n == "max-width") st.max_width = -1;
      else st.max_height = -1;
      return true;
    }
    // A percentage height whose containing block has no definite height
    // behaves as auto. env.percent_rows < 0 signals that here.
    if (vertical && env.percent_rows < 0 && v.find('%') != std::string_view::npos) {
      if (n == "height") st.height = -1;
      else if (n == "max-height") st.max_height = -1;
      else if (n == "min-height") st.min_height = 0;
      return true;
    }
    const auto c = len_cells(v, vertical, env, st, false);
    if (!c) return false;
    const int val = std::max(0, *c);
    if (n == "width") st.width = val;
    else if (n == "height") st.height = val;
    else if (n == "min-width") st.min_width = val;
    else if (n == "min-height") st.min_height = val;
    else if (n == "max-width") st.max_width = val;
    else st.max_height = val;
    return true;
  }
  if (n == "box-sizing") {
    if (lo == "content-box") st.box_sizing = BoxSizing::ContentBox;
    else if (lo == "border-box") st.box_sizing = BoxSizing::BorderBox;
    else return false;
    return true;
  }
  if (n == "aspect-ratio") {
    if (lo == "auto") {
      st.aspect_w = 0;
      st.aspect_h = 0;
      return true;
    }
    std::string_view t = v;
    if (t.rfind("auto ", 0) == 0) t = trim_sv(t.substr(5));
    const auto parts = split_top_level(t, '/');
    double a = 0, b = 1;
    if (parts.size() == 1) {
      if (!parse_plain_number(parts[0], a) || a <= 0) return false;
    } else if (parts.size() == 2) {
      if (!parse_plain_number(parts[0], a) || !parse_plain_number(parts[1], b) || a <= 0 || b <= 0) return false;
    } else {
      return false;
    }
    st.aspect_w = std::max(1, static_cast<int>(std::lround(a * 1000.0)));
    st.aspect_h = std::max(1, static_cast<int>(std::lround(b * 1000.0)));
    return true;
  }
  if (n == "margin-left" || n == "margin-right") {
    bool& autof = n == "margin-left" ? st.margin_left_auto : st.margin_right_auto;
    int& dst = n == "margin-left" ? st.margin_left : st.margin_right;
    if (lo == "auto") {
      autof = true;
      dst = 0;
      return true;
    }
    const auto c = len_cells(v, false, env, st, true);
    if (!c) return false;
    autof = false;
    dst = std::clamp(*c, -500, 5000);
    return true;
  }
  if (n == "margin-top" || n == "margin-bottom") {
    bool& autof = n == "margin-top" ? st.margin_top_auto : st.margin_bottom_auto;
    int& flag = n == "margin-top" ? st.margin_before : st.margin_after;
    if (lo == "auto") {
      autof = true;
      flag = 0;
      return true;
    }
    const auto c = len_cells(v, true, env, st, true);
    if (!c) return false;
    autof = false;
    flag = *c > 0 ? 1 : 0;
    return true;
  }
  if (n == "padding-left" || n == "padding-right") {
    int& dst = n == "padding-left" ? st.padding_left : st.padding_right;
    const auto c = len_cells(v, false, env, st, false);
    if (!c) return false;
    dst = std::clamp(*c, 0, 500);
    return true;
  }
  if (n == "padding-top" || n == "padding-bottom") {
    int& dst = n == "padding-top" ? st.padding_top : st.padding_bottom;
    const auto c = len_cells(v, true, env, st, false);
    if (!c) return false;
    dst = std::clamp(*c, 0, 50);
    return true;
  }
  if (n == "text-indent") {
    const auto c = len_cells(v, false, env, st, true);
    if (!c) return false;
    st.text_indent = std::clamp(*c, -200, 2000);
    return true;
  }
  if (n == "text-align") {
    if (lo == "left" || lo == "start" || lo == "-webkit-left" || lo == "match-parent") st.align = TextAlign::Left;
    else if (lo == "center" || lo == "-webkit-center" || lo == "-moz-center") st.align = TextAlign::Center;
    else if (lo == "right" || lo == "end" || lo == "-webkit-right" || lo == "-moz-right") st.align = TextAlign::Right;
    else if (lo == "justify" || lo == "justify-all") st.align = TextAlign::Justify;
    else return false;
    return true;
  }
  if (n == "text-align-last") {
    if (lo == "auto") st.align_last = TextAlignLast::Auto;
    else if (lo == "start") st.align_last = TextAlignLast::Start;
    else if (lo == "end") st.align_last = TextAlignLast::End;
    else if (lo == "left") st.align_last = TextAlignLast::Left;
    else if (lo == "right") st.align_last = TextAlignLast::Right;
    else if (lo == "center") st.align_last = TextAlignLast::Center;
    else if (lo == "justify") st.align_last = TextAlignLast::Justify;
    else if (lo == "match-parent") st.align_last = TextAlignLast::MatchParent;
    else return false;
    return true;
  }
  if (n == "text-justify") {
    if (lo == "auto") st.text_justify = TextJustify::Auto;
    else if (lo == "inter-word") st.text_justify = TextJustify::InterWord;
    else if (lo == "inter-character") st.text_justify = TextJustify::InterCharacter;
    else if (lo == "none") st.text_justify = TextJustify::None;
    else return false;
    return true;
  }
  if (n == "text-transform") {
    if (lo == "none") st.transform = TextTransform::None;
    else if (lo == "uppercase") st.transform = TextTransform::Uppercase;
    else if (lo == "lowercase") st.transform = TextTransform::Lowercase;
    else if (lo == "capitalize") st.transform = TextTransform::Capitalize;
    else if (lo == "full-width" || lo == "full-size-kana") return true;
    else return false;
    return true;
  }
  if (n == "letter-spacing") {
    if (lo == "normal") {
      st.letter_spacing = 0;
      return true;
    }
    const auto px = eval_length_px(v, static_cast<double>(st.font_size_px), 0.0,
                                   env.viewport_w_px, env.viewport_h_px,
                                   static_cast<double>(env.root_font_px),
                                   env.container_w_px, env.container_h_px);
    if (!px) return false;
    const double ratio = st.font_size_px > 0 ? *px / static_cast<double>(st.font_size_px) : 0.0;
    int cells = static_cast<int>(std::lround(*px / 8.0));
    if (cells == 0 && ratio >= 0.2) cells = 1;
    st.letter_spacing = std::clamp(cells, 0, 4);
    return true;
  }
  if (n == "word-spacing") {
    if (lo == "normal") {
      st.word_spacing = 0;
      return true;
    }
    const auto c = len_cells(v, false, env, st, true);
    if (!c) return false;
    st.word_spacing = std::clamp(*c, 0, 20);
    return true;
  }
  if (n == "line-height") {
    if (lo == "normal") {
      st.line_height = 1;
      st.line_height_px = 0.0;
      st.line_height_factor_set = false;
      st.line_height_factor = 0.0;
      recompute_font_metrics(st);
      return true;
    }
    double num = 0;
    if (v.back() == '%') {
      if (!parse_plain_number(v.substr(0, v.size() - 1), num)) return false;
      const double ratio = num / 100.0;
      st.line_height_factor_set = false;
      st.line_height_factor = 0.0;
      st.line_height_px = ratio * static_cast<double>(st.font_size_px);
      st.line_height = ratio >= 1.75 ? 2 : 1;
    } else if (parse_plain_number(v, num)) {
      // Unitless line-height inherits as a factor of the descendant's font-size.
      st.line_height_factor_set = true;
      st.line_height_factor = num;
      st.line_height_px = num * static_cast<double>(st.font_size_px);
      st.line_height = num >= 1.75 ? 2 : 1;
    } else {
      const auto px = eval_length_px(v, static_cast<double>(st.font_size_px), static_cast<double>(st.font_size_px) * 1.2,
                                     env.viewport_w_px, env.viewport_h_px,
                                     static_cast<double>(env.root_font_px),
                                     env.container_w_px, env.container_h_px);
      if (!px) return false;
      st.line_height_factor_set = false;
      st.line_height_factor = 0.0;
      st.line_height_px = *px;
      st.line_height = st.font_size_px > 0 && *px / static_cast<double>(st.font_size_px) >= 1.75 ? 2 : 1;
    }
    recompute_font_metrics(st);
    return true;
  }

  // CSS motion path, view transitions and scroll/view timeline longhands.
  if (n == "offset-path" || n == "offset-distance" || n == "offset-rotate" || n == "offset-anchor" ||
      n == "offset-position" || n == "view-transition-name" || n == "scroll-timeline-name" ||
      n == "scroll-timeline-axis" || n == "view-timeline-name" || n == "view-timeline-axis" ||
      n == "view-timeline-inset") {
    auto valid_custom_ident = [](std::string_view tok) {
      if (tok.empty()) return false;
      const std::string tl = lower_str(tok);
      if (tl == "none" || tl == "default" || tl == "initial" || tl == "inherit" || tl == "unset" ||
          tl == "revert" || tl == "revert-layer" || tl == "auto") return false;
      const unsigned char c0 = static_cast<unsigned char>(tok[0]);
      if (!(std::isalpha(c0) || c0 == '_' || c0 == '-')) return false;
      for (char c : tok) {
        const unsigned char uc = static_cast<unsigned char>(c);
        if (!(std::isalnum(uc) || uc == '_' || uc == '-')) return false;
      }
      return true;
    };
    if (n == "offset-path") {
      if (lo == "none") { st.offset_path = "none"; return true; }
      bool is_none = false;
      std::string url;
      if (parse_css_url_or_none(v, is_none, url)) {
        if (is_none) { st.offset_path = "none"; return true; }
        st.offset_path = "url(\"" + url + "\")";
        return true;
      }
      const size_t open = v.find('(');
      if (open == std::string_view::npos || v.back() != ')') return false;
      const std::string fn = lower_str(trim_sv(v.substr(0, open)));
      const bool known = fn == "circle" || fn == "ellipse" || fn == "inset" || fn == "polygon" || fn == "path" ||
                         fn == "ray" || fn == "shape" || fn == "rect" || fn == "xywh";
      if (!known) return false;
      const std::string_view inner = trim_sv(v.substr(open + 1, v.size() - open - 2));
      if (inner.empty()) return false;
      st.offset_path = std::string(v);
      return true;
    }
    if (n == "offset-distance") {
      const double fs = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
      const auto px = eval_length_px(v, fs, 100.0, env.viewport_w_px, env.viewport_h_px,
                                     static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
      if (!px || !std::isfinite(*px) || *px < 0.0) return false;
      st.offset_distance = std::string(v);
      return true;
    }
    if (n == "offset-rotate") {
      const auto toks = split_top_level_ws(v);
      if (toks.empty() || toks.size() > 2) return false;
      double ang = 0.0;
      if (toks.size() == 1) {
        if (lo == "auto" || lo == "reverse") { st.offset_rotate = lo; return true; }
        if (!parse_transform_angle(toks[0], ang)) return false;
        st.offset_rotate = std::string(v);
        return true;
      }
      const std::string first = lower_str(toks[0]);
      if ((first != "auto" && first != "reverse") || !parse_transform_angle(toks[1], ang)) return false;
      st.offset_rotate = first + " " + std::string(trim_sv(toks[1]));
      return true;
    }
    if (n == "offset-anchor" || n == "offset-position") {
      const bool anchor = n == "offset-anchor";
      if (lo == "auto" || lo == "normal") {
        if (anchor) st.offset_anchor = lo;
        else st.offset_position = lo;
        return true;
      }
      ObjectPosition pos;
      if (!parse_object_position(v, env, st, pos)) return false;
      if (anchor) st.offset_anchor = std::string(v);
      else st.offset_position = std::string(v);
      return true;
    }
    if (n == "view-transition-name") {
      if (lo == "none") { st.view_transition_name = "none"; return true; }
      if (!valid_custom_ident(v)) return false;
      st.view_transition_name = std::string(v);
      return true;
    }
    if (n == "scroll-timeline-name" || n == "view-timeline-name") {
      const bool scroll = n == "scroll-timeline-name";
      if (lo == "none") { (scroll ? st.scroll_timeline_name : st.view_timeline_name) = "none"; return true; }
      std::string joined;
      for (std::string_view part : split_top_level(v, ',')) {
        const std::string_view t = trim_sv(part);
        if (!valid_custom_ident(t)) return false;
        if (!joined.empty()) joined += ", ";
        joined += t;
      }
      if (joined.empty()) return false;
      (scroll ? st.scroll_timeline_name : st.view_timeline_name) = std::move(joined);
      return true;
    }
    if (n == "scroll-timeline-axis" || n == "view-timeline-axis") {
      const bool scroll = n == "scroll-timeline-axis";
      std::string joined;
      for (std::string_view part : split_top_level(v, ',')) {
        const std::string t = lower_str(trim_sv(part));
        if (t != "block" && t != "inline" && t != "x" && t != "y") return false;
        if (!joined.empty()) joined += ", ";
        joined += t;
      }
      if (joined.empty()) return false;
      (scroll ? st.scroll_timeline_axis : st.view_timeline_axis) = std::move(joined);
      return true;
    }
    if (n == "view-timeline-inset") {
      if (lo == "auto") { st.view_timeline_inset = "auto"; return true; }
      const auto toks = split_top_level_ws(v);
      if (toks.empty() || toks.size() > 2) return false;
      const double fs = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
      for (std::string_view tok : toks) {
        if (ieq(tok, "auto")) continue;
        const auto px = eval_length_px(tok, fs, 100.0, env.viewport_w_px, env.viewport_h_px,
                                       static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
        if (!px) return false;
      }
      st.view_timeline_inset = std::string(v);
      return true;
    }
  }
  if (n == "white-space") {
    if (lo == "normal") {
      st.pre_space = st.pre_line = st.pre_wrap = st.nowrap = false;
    } else if (lo == "pre") {
      st.pre_space = true;
      st.pre_line = st.pre_wrap = st.nowrap = false;
    } else if (lo == "nowrap") {
      st.nowrap = true;
      st.pre_space = st.pre_line = st.pre_wrap = false;
    } else if (lo == "pre-wrap") {
      st.pre_space = true;
      st.pre_wrap = true;
      st.pre_line = st.nowrap = false;
    } else if (lo == "break-spaces") {
      st.pre_space = true;
      st.pre_wrap = true;
      st.pre_line = st.nowrap = false;
    } else if (lo == "pre-line") {
      st.pre_line = true;
      st.pre_space = st.pre_wrap = st.nowrap = false;
    } else {
      return false;
    }
    return true;
  }
  if (n == "white-space-collapse") {
    if (lo == "collapse") st.pre_space = false;
    else if (lo == "preserve" || lo == "preserve-breaks" || lo == "break-spaces") st.pre_space = true;
    return true;
  }
  if (n == "text-wrap") {
    bool have_mode = false;
    bool mode_nowrap = false;
    bool have_style = false;
    TextWrap wrap_style = TextWrap::Wrap;
    size_t pos = 0;
    while (pos < v.size()) {
      while (pos < v.size() && (v[pos] == ' ' || v[pos] == '\t')) ++pos;
      const size_t start = pos;
      while (pos < v.size() && v[pos] != ' ' && v[pos] != '\t') ++pos;
      if (start == pos) break;
      std::string p(v.substr(start, pos - start));
      std::transform(p.begin(), p.end(), p.begin(), ascii_lower);
      if (p == "wrap" || p == "nowrap") {
        if (have_mode) return false;
        have_mode = true;
        mode_nowrap = (p == "nowrap");
      } else if (p == "balance" || p == "pretty" || p == "stable") {
        if (have_style) return false;
        have_style = true;
        wrap_style = p == "balance" ? TextWrap::Balance
                     : p == "pretty" ? TextWrap::Pretty
                                     : TextWrap::Stable;
      } else return false;
    }
    if (!have_mode && !have_style) return false;
    st.nowrap = mode_nowrap;
    st.text_wrap = mode_nowrap ? TextWrap::Nowrap : wrap_style;
    return true;
  }
  if (n == "text-wrap-mode") {
    if (lo == "nowrap") { st.nowrap = true; st.text_wrap = TextWrap::Nowrap; }
    else if (lo == "wrap") { st.nowrap = false; st.text_wrap = TextWrap::Wrap; }
    else return false;
    return true;
  }
  if (n == "text-wrap-style") {
    TextWrap ws = TextWrap::Wrap;
    if (lo == "auto") ws = TextWrap::Wrap;
    else if (lo == "balance") ws = TextWrap::Balance;
    else if (lo == "pretty") ws = TextWrap::Pretty;
    else if (lo == "stable") ws = TextWrap::Stable;
    else return false;
    if (!st.nowrap) st.text_wrap = ws;
    return true;
  }
  if (n == "word-break") {
    // break-word is the legacy alias of overflow-wrap: break-word: it only
    // splits a word when the word cannot fit on a line by itself, which the
    // normal wrap path already handles. Only break-all/anywhere break words
    // greedily between ordinary spaces.
    if (lo == "break-all") st.word_break_all = true;
    else if (lo == "normal" || lo == "keep-all" || lo == "auto-phrase" || lo == "break-word")
      st.word_break_all = false;
    else return false;
    st.break_anywhere = st.word_break_all || st.overflow_wrap_anywhere;
    return true;
  }
  if (n == "overflow-wrap") {
    if (lo == "normal" || lo == "break-word") st.overflow_wrap_anywhere = false;
    else if (lo == "anywhere") st.overflow_wrap_anywhere = true;
    else return false;
    st.break_anywhere = st.word_break_all || st.overflow_wrap_anywhere;
    return true;
  }
  if (n == "hyphens") return true;
  if (n == "text-overflow") {
    if (lo == "clip" || lo == "initial" || lo == "unset") st.text_ellipsis = false;
    else if (lo == "ellipsis") st.text_ellipsis = true;
    else return false;
    return true;
  }
  if (n == "line-clamp") {
    if (lo == "none") {
      st.line_clamp = 0;
      return true;
    }
    if (lo.empty()) return false;
    int val = 0;
    for (char c : lo) {
      if (c < '0' || c > '9') return false;
      if (val < 1001) val = val * 10 + (c - '0');
    }
    if (val <= 0) return false;
    st.line_clamp = std::clamp(val, 1, 1000);
    return true;
  }
  if (n == "tab-size") {
    double num = 0;
    if (!parse_plain_number(v, num)) return false;
    st.tab_size = std::clamp(static_cast<int>(std::lround(num)), 1, 16);
    return true;
  }
  if (n == "direction") {
    if (lo == "ltr") st.rtl = false;
    else if (lo == "rtl") st.rtl = true;
    else return false;
    return true;
  }
  if (n == "font-size") {
    const double parent_px = env.parent != nullptr ? static_cast<double>(env.parent->font_size_px) : 16.0;
    double px = 0;
    static const std::pair<const char*, double> kSizes[] = {
        {"xx-small", 9.0}, {"x-small", 10.0}, {"small", 13.0}, {"medium", 16.0}, {"large", 18.0},
        {"x-large", 24.0}, {"xx-large", 32.0}, {"xxx-large", 48.0},
    };
    bool found = false;
    for (const auto& kw : kSizes) {
      if (lo == kw.first) { px = kw.second; found = true; break; }
    }
    if (!found) {
      if (lo == "smaller") { px = parent_px * 0.8; found = true; }
      else if (lo == "larger") { px = parent_px * 1.2; found = true; }
      else if (lo == "math") { px = parent_px; found = true; }
    }
    if (!found) {
      const auto parsed = eval_length_px(v, parent_px, parent_px,
                                         env.viewport_w_px, env.viewport_h_px,
                                         static_cast<double>(env.root_font_px),
                                         env.container_w_px, env.container_h_px);
      if (!parsed) return false;
      px = *parsed;
    }
    px = std::clamp(px, 0.0, 200.0);
    st.font_size_px = static_cast<int>(std::lround(px));
    const double ratio = px / 16.0;
    if (px <= 0.0) st.font_level = 0;
    else if (ratio < 0.85) st.font_level = 1;
    else if (ratio >= 1.9) st.font_level = 3;
    else if (ratio >= 1.25) st.font_level = 2;
    else st.font_level = 0;
    recompute_font_metrics(st);
    return true;
  }
  if (n == "font-weight") {
    if (lo == "normal") { st.bold = false; st.font_weight = 400; }
    else if (lo == "bold") { st.bold = true; st.font_weight = 700; }
    else if (lo == "bolder") {
      const int base = env.parent != nullptr ? env.parent->font_weight : 400;
      st.font_weight = base < 400 ? 400 : base < 600 ? 700 : 900;
      st.bold = st.font_weight >= 600;
    } else if (lo == "lighter") {
      const int base = env.parent != nullptr ? env.parent->font_weight : 400;
      st.font_weight = base < 600 ? 100 : base < 800 ? 400 : 700;
      st.bold = st.font_weight >= 600;
    } else {
      int w = 0;
      if (!parse_integer(v, w) || w < 1 || w > 1000) return false;
      st.bold = w >= 600;
      st.font_weight = w;
    }
    recompute_font_metrics(st);
    return true;
  }
  if (n == "font-style") {
    if (lo == "normal") { st.italic = false; st.font_style = "normal"; }
    else if (lo == "italic") { st.italic = true; st.font_style = "italic"; }
    else if (lo == "oblique" || lo.rfind("oblique ", 0) == 0) {
      st.italic = true;
      st.font_style = std::string(v);
    }     else return false;
    recompute_font_metrics(st);
    return true;
  }
  if (n == "font-stretch") {
    static const std::set<std::string> kStretch = {"normal", "ultra-condensed", "extra-condensed", "condensed",
                                                   "semi-condensed", "semi-expanded", "expanded", "extra-expanded",
                                                   "ultra-expanded"};
    if (kStretch.count(lo) != 0) { st.font_stretch = lo; recompute_font_metrics(st); return true; }
    if (v.size() > 1 && v.back() == '%') {
      double num = 0.0;
      if (!parse_plain_number(v.substr(0, v.size() - 1), num) || num <= 0.0) return false;
      st.font_stretch = std::string(v);
      recompute_font_metrics(st);
      return true;
    }
    return false;
  }
  if (n == "font-variant-caps" || n == "font-variant") {
    if (lo == "normal" || lo == "none") st.small_caps = false;
    else if (lo.find("small-caps") != std::string::npos) st.small_caps = true;
    else return true;
    return true;
  }
  if (n == "font-family") {
    std::vector<std::string> families;
    for (std::string_view part : split_top_level(v, ',')) {
      const std::string_view t = trim_sv(part);
      if (t.empty()) return false;
      std::string family;
      if (t.front() == '"' || t.front() == '\'') {
        if (!parse_css_symbol_token(t, false, family) || family.empty()) return false;
      } else {
        std::string joined;
        for (std::string_view tok : split_top_level_ws(t)) {
          if (tok.empty()) continue;
          if (tok.find_first_of("\"'(),") != std::string_view::npos) return false;
          if (!joined.empty()) joined.push_back(' ');
          joined.append(tok);
        }
        if (joined.empty()) return false;
        family = std::move(joined);
      }
      families.push_back(std::move(family));
    }
    if (families.empty()) return false;
    st.font_families = std::move(families);
    recompute_font_metrics(st);
    return true;
  }

  // Border radii (longhands).
  if (n == "border-top-left-radius" || n == "border-top-right-radius" || n == "border-bottom-right-radius" ||
      n == "border-bottom-left-radius") {
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return false;
    RadiusLength rx, ry;
    if (!parse_radius_token(toks[0], env, st, rx)) return false;
    if (toks.size() == 2) {
      if (!parse_radius_token(toks[1], env, st, ry)) return false;
    } else {
      ry = rx;
    }
    const size_t idx = n == "border-top-left-radius" ? 0
                       : n == "border-top-right-radius" ? 1
                       : n == "border-bottom-right-radius" ? 2
                       : 3;
    st.border_radius[idx] = CornerRadius{rx, ry};
    return true;
  }

  // Borders.
  if (n.rfind("border-", 0) == 0 && (n.size() > 15 || n == "border-top-width" || n == "border-top-style" ||
                                     n == "border-top-color")) {
    struct SideRef { const char* prefix; BorderSide* side; };
    const SideRef sides[4] = {{"border-top-", &st.border_top}, {"border-right-", &st.border_right},
                              {"border-bottom-", &st.border_bottom}, {"border-left-", &st.border_left}};
    for (const SideRef& sr : sides) {
      const size_t plen = std::char_traits<char>::length(sr.prefix);
      if (n.size() > plen && n.compare(0, plen, sr.prefix) == 0) {
        return set_border_side(*sr.side, std::string_view(n).substr(plen));
      }
    }
  }
  if (n == "outline-width" || n == "outline-style" || n == "outline-color") {
    const std::string_view which = n.substr(8);
    return set_border_side(st.outline, which);
  }
  if (n == "outline-offset") {
    const auto c = len_cells(v, false, env, st, true);
    if (!c) return false;
    st.outline_offset = *c;
    return true;
  }
  if (n == "border-collapse") {
    if (lo == "collapse") st.border_collapse = true;
    else if (lo == "separate") st.border_collapse = false;
    else return false;
    return true;
  }
  if (n == "border-spacing") {
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return false;
    const auto x = len_cells(toks[0], false, env, st, false);
    if (!x) return false;
    st.border_spacing_x = std::clamp(*x, 0, 50);
    st.border_spacing_y = 0;
    st.border_spacing_explicit = true;
    if (toks.size() > 1) {
      const auto y = len_cells(toks[1], true, env, st, false);
      if (!y) return false;
      st.border_spacing_y = std::clamp(*y, 0, 50);
    }
    return true;
  }
  if (n == "caption-side") {
    if (lo == "bottom") {
      st.caption_bottom = true;
      st.caption_block_start = false;
      st.caption_block_end = true;
    } else if (lo == "top") {
      st.caption_bottom = false;
      st.caption_block_start = true;
      st.caption_block_end = false;
    } else if (lo == "block-start" || lo == "inline-start") {
      st.caption_bottom = false;
      st.caption_block_start = true;
      st.caption_block_end = false;
    } else if (lo == "block-end" || lo == "inline-end") {
      st.caption_bottom = true;
      st.caption_block_start = false;
      st.caption_block_end = true;
    } else return false;
    return true;
  }
  if (n == "table-layout") {
    if (lo == "fixed") st.table_fixed = true;
    else if (lo == "auto") st.table_fixed = false;
    else return false;
    return true;
  }
  if (n == "empty-cells") {
    if (lo == "hide") st.empty_cells_hide = true;
    else if (lo == "show") st.empty_cells_hide = false;
    else return false;
    return true;
  }
  if (n == "vertical-align") {
    if (lo == "baseline" || lo == "auto") st.vertical_align = VerticalAlign::Baseline;
    else if (lo == "top") st.vertical_align = VerticalAlign::Top;
    else if (lo == "middle") st.vertical_align = VerticalAlign::Middle;
    else if (lo == "bottom") st.vertical_align = VerticalAlign::Bottom;
    else if (lo == "text-top") st.vertical_align = VerticalAlign::TextTop;
    else if (lo == "text-bottom") st.vertical_align = VerticalAlign::TextBottom;
    else if (lo == "sub") st.vertical_align = VerticalAlign::Sub;
    else if (lo == "super") st.vertical_align = VerticalAlign::Super;
    else if (eval_length_px(v, static_cast<double>(st.font_size_px), 0.0,
                            env.viewport_w_px, env.viewport_h_px,
                            static_cast<double>(env.root_font_px),
                            env.container_w_px, env.container_h_px))
      return true;
    else return false;
    return true;
  }
  if (n == "overflow-x" || n == "overflow-y") {
    Overflow ov = Overflow::Visible;
    if (lo == "visible") ov = Overflow::Visible;
    else if (lo == "hidden") ov = Overflow::Hidden;
    else if (lo == "clip") ov = Overflow::Clip;
    else if (lo == "scroll") ov = Overflow::Scroll;
    else if (lo == "auto" || lo == "overlay") ov = Overflow::Auto;
    else return false;
    if (n == "overflow-x") st.overflow_x = ov;
    else st.overflow_y = ov;
    return true;
  }
  if (n == "scroll-snap-type") {
    const auto toks = split_top_level_ws(v);
    if (toks.empty()) return false;
    if (toks.size() == 1 && ieq(toks[0], "none")) {
      st.scroll_snap_axis = ScrollSnapAxis::None;
      return true;
    }
    ScrollSnapAxis axis = ScrollSnapAxis::None;
    ScrollSnapStrictness strict = ScrollSnapStrictness::Proximity;
    bool has_axis = false;
    for (std::string_view tok : toks) {
      const std::string t = lower_str(tok);
      if (t == "x") { axis = ScrollSnapAxis::X; has_axis = true; }
      else if (t == "y") { axis = ScrollSnapAxis::Y; has_axis = true; }
      else if (t == "block") { axis = ScrollSnapAxis::Block; has_axis = true; }
      else if (t == "inline") { axis = ScrollSnapAxis::Inline; has_axis = true; }
      else if (t == "both") { axis = ScrollSnapAxis::Both; has_axis = true; }
      else if (t == "mandatory") strict = ScrollSnapStrictness::Mandatory;
      else if (t == "proximity") strict = ScrollSnapStrictness::Proximity;
      else return false;
    }
    if (!has_axis) return false;
    st.scroll_snap_axis = axis;
    st.scroll_snap_strictness = strict;
    return true;
  }
  if (n == "scroll-snap-align") {
    auto parse_align = [](std::string_view tok, ScrollSnapAlignKind& out) -> bool {
      const std::string t = lower_str(tok);
      if (t == "none") out = ScrollSnapAlignKind::None;
      else if (t == "start") out = ScrollSnapAlignKind::Start;
      else if (t == "center") out = ScrollSnapAlignKind::Center;
      else if (t == "end") out = ScrollSnapAlignKind::End;
      else return false;
      return true;
    };
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return false;
    ScrollSnapAlignKind block = ScrollSnapAlignKind::None;
    ScrollSnapAlignKind inline_axis = ScrollSnapAlignKind::None;
    if (!parse_align(toks[0], block)) return false;
    inline_axis = block;
    if (toks.size() == 2 && !parse_align(toks[1], inline_axis)) return false;
    st.scroll_snap_align_y = block;
    st.scroll_snap_align_x = inline_axis;
    return true;
  }
  if (n == "scroll-snap-stop") {
    if (lo == "normal") st.scroll_snap_stop_always = false;
    else if (lo == "always") st.scroll_snap_stop_always = true;
    else return false;
    return true;
  }
  if (n == "overscroll-behavior" || n == "overscroll-behavior-x" || n == "overscroll-behavior-y") {
    auto parse_ob = [&](std::string_view tok, OverscrollBehavior& out) -> bool {
      const std::string t = lower_str(tok);
      if (t == "auto") out = OverscrollBehavior::Auto;
      else if (t == "contain") out = OverscrollBehavior::Contain;
      else if (t == "none") out = OverscrollBehavior::None;
      else return false;
      return true;
    };
    if (n == "overscroll-behavior-x") return parse_ob(trim_sv(v), st.overscroll_x);
    if (n == "overscroll-behavior-y") return parse_ob(trim_sv(v), st.overscroll_y);
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return false;
    OverscrollBehavior x = OverscrollBehavior::Auto, y = OverscrollBehavior::Auto;
    if (!parse_ob(toks[0], x)) return false;
    y = x;
    if (toks.size() == 2 && !parse_ob(toks[1], y)) return false;
    st.overscroll_x = x;
    st.overscroll_y = y;
    return true;
  }
  if (n == "scrollbar-width") {
    if (lo == "auto") st.scrollbar_width = ScrollbarWidth::Auto;
    else if (lo == "thin") st.scrollbar_width = ScrollbarWidth::Thin;
    else if (lo == "none") st.scrollbar_width = ScrollbarWidth::None;
    else return false;
    return true;
  }
  if (n == "scrollbar-color") {
    if (lo == "auto") {
      st.scrollbar_color_auto = true;
      st.scrollbar_thumb = term::Color{-1};
      st.scrollbar_track = term::Color{-1};
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.size() != 2) return false;
    const auto thumb = resolve_color(trim_sv(toks[0]), env, st.fg);
    const auto track = resolve_color(trim_sv(toks[1]), env, st.fg);
    if (!thumb || !track) return false;
    st.scrollbar_color_auto = false;
    st.scrollbar_thumb = *thumb;
    st.scrollbar_track = *track;
    return true;
  }
  if (n == "scrollbar-gutter") {
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return false;
    ScrollbarGutter gutter = ScrollbarGutter::Auto;
    bool both = false;
    bool has_stable = false;
    for (std::string_view tok : toks) {
      const std::string t = lower_str(tok);
      if (t == "auto") {
        if (toks.size() != 1) return false;
        gutter = ScrollbarGutter::Auto;
      } else if (t == "stable") {
        gutter = ScrollbarGutter::Stable;
        has_stable = true;
      } else if (t == "both-edges") {
        both = true;
      } else return false;
    }
    if (both && !has_stable) return false;
    if (both && (toks.size() != 2 || lower_str(toks[0]) != "stable")) return false;
    st.scrollbar_gutter = gutter;
    st.scrollbar_gutter_both = both;
    return true;
  }
  if (n == "scroll-behavior") {
    if (lo == "auto") st.scroll_behavior = ScrollBehavior::Auto;
    else if (lo == "smooth") st.scroll_behavior = ScrollBehavior::Smooth;
    else return false;
    return true;
  }
  if (n == "scroll-padding" || n == "scroll-margin") {
    auto parse_box = [&](std::string_view box_value, const char* which) -> bool {
      const auto toks = split_top_level_ws(box_value);
      if (toks.empty() || toks.size() > 4) return false;
      int vals[4] = {0, 0, 0, 0};
      for (size_t i = 0; i < toks.size(); ++i) {
        if (ieq(trim_sv(toks[i]), "auto") && std::string_view(which) == "padding") {
          vals[i] = 0;
          continue;
        }
        // CSS order: top, right, bottom, left. Vertical lengths use lines.
        const bool vertical = i == 0 || i == 2;
        const auto cells = len_cells(toks[i], vertical, env, st, false);
        if (!cells) return false;
        vals[i] = std::max(0, *cells);
      }
      int t = vals[0], r = vals[0], b = vals[0], l = vals[0];
      if (toks.size() == 2) { r = l = vals[1]; b = vals[0]; }
      else if (toks.size() == 3) { r = l = vals[1]; b = vals[2]; }
      else if (toks.size() == 4) { t = vals[0]; r = vals[1]; b = vals[2]; l = vals[3]; }
      if (std::string_view(which) == "padding") {
        st.scroll_pad_top = t; st.scroll_pad_right = r; st.scroll_pad_bottom = b; st.scroll_pad_left = l;
      } else {
        st.scroll_margin_top = t; st.scroll_margin_right = r; st.scroll_margin_bottom = b; st.scroll_margin_left = l;
      }
      return true;
    };
    return parse_box(v, n == "scroll-padding" ? "padding" : "margin");
  }
  if (n == "scroll-padding-top" || n == "scroll-padding-right" || n == "scroll-padding-bottom" ||
      n == "scroll-padding-left" || n == "scroll-margin-top" || n == "scroll-margin-right" ||
      n == "scroll-margin-bottom" || n == "scroll-margin-left") {
    if (lo == "auto" && n.rfind("scroll-padding", 0) == 0) return true;
    const bool top = n.size() >= 6 && n.compare(n.size() - 6, 6, "-top") == 0;
    const bool bottom = n.size() >= 7 && n.compare(n.size() - 7, 7, "-bottom") == 0;
    const bool vertical = top || bottom;
    const auto cells = len_cells(v, vertical, env, st, false);
    if (!cells) return false;
    const int val = std::max(0, *cells);
    if (n == "scroll-padding-top") st.scroll_pad_top = val;
    else if (n == "scroll-padding-right") st.scroll_pad_right = val;
    else if (n == "scroll-padding-bottom") st.scroll_pad_bottom = val;
    else if (n == "scroll-padding-left") st.scroll_pad_left = val;
    else if (n == "scroll-margin-top") st.scroll_margin_top = val;
    else if (n == "scroll-margin-right") st.scroll_margin_right = val;
    else if (n == "scroll-margin-bottom") st.scroll_margin_bottom = val;
    else if (n == "scroll-margin-left") st.scroll_margin_left = val;
    return true;
  }
  // Flexbox.
  if (n == "flex-direction") {
    if (lo == "row") st.flex_direction = FlexDirection::Row;
    else if (lo == "row-reverse") st.flex_direction = FlexDirection::RowReverse;
    else if (lo == "column") st.flex_direction = FlexDirection::Column;
    else if (lo == "column-reverse") st.flex_direction = FlexDirection::ColumnReverse;
    else return false;
    return true;
  }
  if (n == "flex-wrap") {
    if (lo == "nowrap") st.flex_wrap = FlexWrap::NoWrap;
    else if (lo == "wrap") st.flex_wrap = FlexWrap::Wrap;
    else if (lo == "wrap-reverse") st.flex_wrap = FlexWrap::WrapReverse;
    else return false;
    return true;
  }
  if (n == "justify-content" || n == "align-content") {
    if (lo == "normal" || lo == "stretch") {
      if (n == "align-content") st.align_content = AlignContent::Stretch;
      else st.justify_content = JustifyContent::FlexStart;
      return true;
    }
    if (lo == "flex-start" || lo == "start" || lo == "left") {
      if (n == "align-content") st.align_content = AlignContent::FlexStart;
      else st.justify_content = JustifyContent::FlexStart;
    } else if (lo == "flex-end" || lo == "end" || lo == "right") {
      if (n == "align-content") st.align_content = AlignContent::FlexEnd;
      else st.justify_content = JustifyContent::FlexEnd;
    } else if (lo == "center") {
      if (n == "align-content") st.align_content = AlignContent::Center;
      else st.justify_content = JustifyContent::Center;
    } else if (lo == "space-between") {
      if (n == "align-content") st.align_content = AlignContent::SpaceBetween;
      else st.justify_content = JustifyContent::SpaceBetween;
    } else if (lo == "space-around") {
      if (n == "align-content") st.align_content = AlignContent::SpaceAround;
      else st.justify_content = JustifyContent::SpaceAround;
    } else if (lo == "space-evenly") {
      if (n == "align-content") st.align_content = AlignContent::SpaceEvenly;
      else st.justify_content = JustifyContent::SpaceEvenly;
    } else {
      return false;
    }
    return true;
  }
  if (n == "align-items" || n == "align-self" || n == "justify-self" || n == "justify-items") {
    if (lo == "auto") {
      if (n == "align-self") st.align_self = SelfAlign::Auto;
      else if (n == "justify-self") st.justify_self = SelfAlign::Auto;
      else if (n == "justify-items") st.justify_items = SelfAlign::Stretch;
      else st.align_items = AlignItems::Stretch;
      return true;
    }
    if (lo == "normal" || lo == "stretch") {
      if (n == "align-self") st.align_self = SelfAlign::Stretch;
      else if (n == "justify-self") st.justify_self = SelfAlign::Stretch;
      else if (n == "justify-items") st.justify_items = SelfAlign::Stretch;
      else st.align_items = AlignItems::Stretch;
      return true;
    }
    SelfAlign sa = SelfAlign::FlexStart;
    if (lo == "flex-start" || lo == "start" || lo == "self-start" || lo == "left") sa = SelfAlign::FlexStart;
    else if (lo == "flex-end" || lo == "end" || lo == "self-end" || lo == "right") sa = SelfAlign::FlexEnd;
    else if (lo == "center") sa = SelfAlign::Center;
    else if (lo == "baseline" || lo == "first baseline" || lo == "last baseline") sa = SelfAlign::Baseline;
    else return false;
    if (n == "align-self") st.align_self = sa;
    else if (n == "justify-self") st.justify_self = sa;
    else if (n == "justify-items") st.justify_items = sa;
    else st.align_items = sa == SelfAlign::FlexStart ? AlignItems::FlexStart
                          : sa == SelfAlign::FlexEnd ? AlignItems::FlexEnd
                          : sa == SelfAlign::Center ? AlignItems::Center
                                                    : AlignItems::Baseline;
    return true;
  }
  if (n == "flex-grow" || n == "flex-shrink") {
    double num = 0;
    if (!parse_plain_number(v, num)) return false;
    num = std::clamp(num, 0.0, 1000.0);
    if (n == "flex-grow") st.flex_grow = num;
    else st.flex_shrink = num;
    return true;
  }
  if (n == "flex-basis") {
    if (lo == "auto" || lo == "content" || lo == "min-content" || lo == "max-content" || lo == "fit-content") {
      st.flex_basis_auto = true;
      st.flex_basis = 0;
      return true;
    }
    const auto c = len_cells(v, false, env, st, false);
    if (!c) return false;
    st.flex_basis_auto = false;
    st.flex_basis = std::max(0, *c);
    return true;
  }
  if (n == "order") {
    int o = 0;
    if (!parse_integer(v, o)) return false;
    st.order = o;
    return true;
  }
  if (n == "row-gap" || n == "column-gap") {
    if (lo == "normal") {
      if (n == "row-gap") st.row_gap = 0;
      else {
        st.column_gap = 0;
        st.column_gap_explicit = false;
      }
      return true;
    }
    const bool vertical = n == "row-gap";
    const auto c = len_cells(v, vertical, env, st, false);
    if (!c) return false;
    if (vertical) st.row_gap = std::clamp(*c, 0, 50);
    else {
      st.column_gap = std::clamp(*c, 0, 500);
      st.column_gap_explicit = true;
    }
    return true;
  }
  // Multi-column layout.
  if (n == "column-fill") {
    if (lo == "auto") st.column_fill = ColumnFill::Auto;
    else if (lo == "balance") st.column_fill = ColumnFill::Balance;
    else return false;
    return true;
  }
  if (n == "column-count") {
    if (lo == "auto") {
      st.column_count = -1;
      return true;
    }
    int cnt = 0;
    if (!parse_integer(v, cnt) || cnt < 1) return false;
    st.column_count = std::clamp(cnt, 1, 64);
    return true;
  }
  if (n == "column-width") {
    if (lo == "auto") {
      st.column_width = -1;
      return true;
    }
    const auto c = len_cells(v, false, env, st, false);
    if (!c) return false;
    st.column_width = std::clamp(*c, 1, 500);
    return true;
  }
  if (n == "column-span") {
    if (lo == "none") st.column_span_all = false;
    else if (lo == "all") st.column_span_all = true;
    else return false;
    return true;
  }
  if (n == "column-rule-width" || n == "column-rule-style" || n == "column-rule-color") {
    return set_border_side(st.column_rule, std::string_view(n).substr(12));
  }
  // Grid.
  if (n == "grid-template-columns") {
    parse_grid_template(v, true, env, st, st.grid_columns);
    return true;
  }
  if (n == "grid-template-rows") {
    parse_grid_template(v, false, env, st, st.grid_rows);
    return true;
  }
  if (n == "grid-template-areas") {
    parse_grid_areas(v, st.grid_areas);
    return true;
  }
  if (n == "grid-auto-flow") {
    const bool dense = lo.find("dense") != std::string::npos;
    if (lo.find("column") != std::string::npos) st.grid_auto_flow = dense ? GridAutoFlow::ColumnDense : GridAutoFlow::Column;
    else if (lo.find("row") != std::string::npos || dense) st.grid_auto_flow = dense ? GridAutoFlow::RowDense : GridAutoFlow::Row;
    else return false;
    return true;
  }
  if (n == "grid-auto-columns" || n == "grid-auto-rows") {
    const bool horizontal = n == "grid-auto-columns";
    const auto toks = split_top_level_ws(v);
    GridTrack tr;
    if (toks.empty() || !parse_grid_track_token(toks[0], horizontal, env, st, tr)) return false;
    if (horizontal) st.grid_auto_columns = tr;
    else st.grid_auto_rows = tr;
    return true;
  }
  if (n == "grid-column-start" || n == "grid-column-end" || n == "grid-row-start" || n == "grid-row-end") {
    GridLine gl;
    if (!parse_grid_line(v, gl)) return false;
    if (n == "grid-column-start") st.grid_column_start = gl;
    else if (n == "grid-column-end") st.grid_column_end = gl;
    else if (n == "grid-row-start") st.grid_row_start = gl;
    else st.grid_row_end = gl;
    return true;
  }
  if (n == "grid-area-name") {
    st.grid_area_name = std::string(trim_sv(v));
    return true;
  }
  if (n == "transform") return apply_transform_property(st, v, env);
  if (n == "translate") return apply_translate_property(st, v, env);
  if (n == "rotate") return apply_rotate_property(st, v, env);
  if (n == "scale") return apply_scale_property(st, v, env);
  if (n == "transform-origin") return apply_transform_origin_property(st, v, env);
  if (n == "content") {
    if (lo == "none" || lo == "normal") {
      st.has_content = false;
      st.content.clear();
      st.content_alt.clear();
      st.content_items.clear();
      return true;
    }
    std::vector<ContentItem> items;
    std::string main_out, alt;
    bool has_alt = false;
    if (!detail::parse_content_value(v, items, main_out, alt, has_alt)) return false;
    st.has_content = true;
    st.content = std::move(main_out);
    st.content_alt = has_alt ? std::move(alt) : std::string();
    st.content_items = std::move(items);
    return true;
  }
  if (n == "string-set") {
    if (lo == "none") {
      st.string_set.clear();
      return true;
    }
    std::vector<StringSetEntry> entries;
    if (!parse_string_set_value(v, entries)) return false;
    st.string_set = std::move(entries);
    return true;
  }
  if (n == "quotes") {
    if (lo == "none") {
      st.quotes = {std::string()};
      return true;
    }
    if (lo == "auto") {
      st.quotes.clear();
      return true;
    }
    std::vector<std::string> qs;
    if (!parse_quoted_list(v, qs)) return false;
    st.quotes = std::move(qs);
    return true;
  }
  if (n == "counter-reset" || n == "counter-increment" || n == "counter-set") {
    const int def = n == "counter-increment" ? 1 : 0;
    std::vector<CounterOp> ops;
    parse_counter_ops(v, def, ops);
    if (n == "counter-reset") st.counter_reset = std::move(ops);
    else if (n == "counter-increment") st.counter_increment = std::move(ops);
    else st.counter_set = std::move(ops);
    return true;
  }
  if (n == "filter") {
    std::vector<FilterFunction> funcs;
    if (!parse_filter_list(v, funcs)) return false;
    st.filters = std::move(funcs);
    return true;
  }
  if (n == "backdrop-filter" || n == "-webkit-backdrop-filter") {
    std::vector<FilterFunction> funcs;
    if (!parse_filter_list(v, funcs)) return false;
    st.backdrop_filters = std::move(funcs);
    return true;
  }
  if (n == "mix-blend-mode") {
    BlendMode bm = BlendMode::Normal;
    if (!parse_blend_mode(v, bm)) return false;
    st.mix_blend_mode = bm;
    return true;
  }
  if (n == "isolation") {
    if (lo == "isolate") st.isolation_isolate = true;
    else if (lo == "auto") st.isolation_isolate = false;
    else return false;
    return true;
  }
  if (n == "overflow-clip-margin") {
    const auto c = len_cells(v, false, env, st, false);
    if (!c) return false;
    st.overflow_clip_margin = std::clamp(*c, 0, 50);
    return true;
  }
  if (n == "zoom") {
    double z = 1.0;
    if (v.back() == '%') {
      if (!parse_plain_number(v.substr(0, v.size() - 1), z)) return false;
      z /= 100.0;
    } else if (!parse_plain_number(v, z)) {
      return false;
    }
    if (!std::isfinite(z) || z <= 0.0) return false;
    st.zoom_percent = std::clamp(static_cast<int>(std::lround(z * 100.0)), 25, 500);
    return true;
  }
  if (n == "contain") {
    if (lo == "none") {
      st.contain_paint = false;
      st.contain_layout = false;
      return true;
    }
    bool paint = false, layout = false;
    for (std::string_view raw_tok : split_top_level_ws(v)) {
      const std::string t = lower_str(trim_sv(raw_tok));
      if (t == "strict" || t == "content") { paint = true; layout = true; }
      else if (t == "paint") paint = true;
      else if (t == "layout" || t == "inline-size" || t == "size" || t == "style") layout = true;
      else return false;
    }
    st.contain_paint = paint;
    st.contain_layout = layout;
    return true;
  }
  if (n == "content-visibility") {
    if (lo == "visible" || lo == "auto") st.content_visibility_hidden = false;
    else if (lo == "hidden") st.content_visibility_hidden = true;
    else return false;
    return true;
  }
  if (n == "will-change") {
    if (lo == "auto" || lo == "scroll-position" || lo == "contents" || lo == "opacity" || lo == "transform" ||
        lo.find(' ') != std::string::npos) {
      st.will_change = std::string(lo);
      return true;
    }
    return false;
  }
  if (n == "writing-mode") {
    if (lo == "horizontal-tb") st.writing_mode = WritingMode::HorizontalTb;
    else if (lo == "vertical-rl") st.writing_mode = WritingMode::VerticalRl;
    else if (lo == "vertical-lr") st.writing_mode = WritingMode::VerticalLr;
    else if (lo == "sideways-rl") st.writing_mode = WritingMode::SidewaysRl;
    else if (lo == "sideways-lr") st.writing_mode = WritingMode::SidewaysLr;
    else return false;
    return true;
  }
  if (n == "text-orientation") {
    if (lo == "mixed" || lo == "upright" || lo == "sideways" || lo == "sideways-right") {
      st.text_orientation = std::string(lo);
      return true;
    }
    return false;
  }
  if (n == "unicode-bidi") {
    if (lo == "normal" || lo == "embed" || lo == "isolate" || lo == "bidi-override" ||
        lo == "isolate-override" || lo == "plaintext") {
      st.unicode_bidi = std::string(lo);
      return true;
    }
    return false;
  }
  if (n == "list-style-type") {
    if (lo.rfind("symbols(", 0) == 0) {
      auto parsed = parse_symbols_counter_style(v);
      if (!parsed) return false;
      st.list_type = ListStyleType::Custom;
      st.list_style_name.clear();
      st.list_style_inline = std::make_shared<const CounterStyle>(std::move(*parsed));
      st.list_none = false;
      st.list_style_explicit = true;
      return true;
    }
    ListStyleType lt = ListStyleType::Disc;
    std::string custom_name;
    if (lo == "disc") lt = ListStyleType::Disc;
    else if (lo == "circle") lt = ListStyleType::Circle;
    else if (lo == "square") lt = ListStyleType::Square;
    else if (lo == "decimal") lt = ListStyleType::Decimal;
    else if (lo == "decimal-leading-zero") lt = ListStyleType::DecimalLeadingZero;
    else if (lo == "lower-alpha" || lo == "lower-latin") lt = ListStyleType::LowerAlpha;
    else if (lo == "upper-alpha" || lo == "upper-latin") lt = ListStyleType::UpperAlpha;
    else if (lo == "lower-roman") lt = ListStyleType::LowerRoman;
    else if (lo == "upper-roman") lt = ListStyleType::UpperRoman;
    else if (lo == "lower-greek") lt = ListStyleType::LowerGreek;
    else if (lo == "none") lt = ListStyleType::None;
    else {
      size_t i = 0;
      std::string ident;
      if (wide_keyword(v) != 0 || lo == "default" || !read_css_ident(v, i, ident) || i != v.size()) return false;
      lt = ListStyleType::Custom;
      custom_name = std::move(ident);
    }
    st.list_type = lt;
    st.list_style_name = std::move(custom_name);
    st.list_style_inline.reset();
    st.list_none = lt == ListStyleType::None;
    st.list_style_explicit = true;
    return true;
  }
  if (n == "list-style-position") {
    if (lo == "inside") st.list_position_inside = true;
    else if (lo == "outside") st.list_position_inside = false;
    else return false;
    return true;
  }
  if (n == "mask" || n == "mask-image") {
    std::vector<ImageLayer> layers;
    const bool ok = n == "mask" ? parse_mask_shorthand_layers(v, env, st, layers)
                                : parse_image_layers_impl(v, env, st, layers);
    if (!ok) return false;
    assign_image_layer_flags(st, layers, true);
    return true;
  }
  if (n == "mask-position") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<std::string> vals;
    vals.reserve(parts.size());
    for (const std::string_view raw : parts) {
      const std::string_view p = trim_sv(raw);
      if (p.empty()) return false;
      vals.push_back(lower_str(p));
    }
    ensure_layer_count(st.mask_layers, vals.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) st.mask_layers[i].position = vals[i % vals.size()];
    return true;
  }
  if (n == "mask-size") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<std::string> vals;
    vals.reserve(parts.size());
    for (const std::string_view raw : parts) {
      const std::string_view p = trim_sv(raw);
      if (p.empty()) return false;
      vals.push_back(lower_str(p));
    }
    ensure_layer_count(st.mask_layers, vals.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) st.mask_layers[i].size = vals[i % vals.size()];
    return true;
  }
  if (n == "mask-repeat") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<BackgroundRepeat> rx, ry;
    rx.reserve(parts.size());
    ry.reserve(parts.size());
    for (const std::string_view part : parts) {
      BackgroundRepeat x = BackgroundRepeat::Repeat, y = BackgroundRepeat::Repeat;
      if (!parse_repeat_pair(part, x, y)) return false;
      rx.push_back(x);
      ry.push_back(y);
    }
    ensure_layer_count(st.mask_layers, rx.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) {
      st.mask_layers[i].repeat_x = rx[i % rx.size()];
      st.mask_layers[i].repeat_y = ry[i % ry.size()];
    }
    return true;
  }
  if (n == "mask-origin" || n == "mask-clip") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<LayerBox> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      LayerBox box = LayerBox::BorderBox;
      if (!parse_layer_box(part, box, false)) return false;
      vals.push_back(box);
    }
    ensure_layer_count(st.mask_layers, vals.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) {
      if (n == "mask-origin") st.mask_layers[i].origin = vals[i % vals.size()];
      else st.mask_layers[i].clip = vals[i % vals.size()];
    }
    return true;
  }
  if (n == "mask-mode") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<MaskMode> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      const std::string t = lower_str(trim_sv(part));
      if (t == "match-source") vals.push_back(MaskMode::MatchSource);
      else if (t == "alpha") vals.push_back(MaskMode::Alpha);
      else if (t == "luminance") vals.push_back(MaskMode::Luminance);
      else return false;
    }
    ensure_layer_count(st.mask_layers, vals.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) st.mask_layers[i].mask_mode = vals[i % vals.size()];
    return true;
  }
  if (n == "mask-composite") {
    const auto parts = split_top_level(v, ',');
    if (parts.empty()) return false;
    std::vector<MaskComposite> vals;
    vals.reserve(parts.size());
    for (const std::string_view part : parts) {
      const std::string t = lower_str(trim_sv(part));
      if (t == "add") vals.push_back(MaskComposite::Add);
      else if (t == "subtract") vals.push_back(MaskComposite::Subtract);
      else if (t == "intersect") vals.push_back(MaskComposite::Intersect);
      else if (t == "exclude") vals.push_back(MaskComposite::Exclude);
      else return false;
    }
    ensure_layer_count(st.mask_layers, vals.size());
    for (size_t i = 0; i < st.mask_layers.size(); ++i) st.mask_layers[i].mask_composite = vals[i % vals.size()];
    return true;
  }
  if (n == "box-shadow" || n == "text-shadow") {
    const bool is_text = n == "text-shadow";
    if (lo == "none") {
      if (is_text) st.text_shadows.clear();
      else st.box_shadows.clear();
      return true;
    }
    std::vector<Shadow> list;
    if (!parse_shadow_list(v, is_text, env, st, list)) return false;
    if (is_text) st.text_shadows = std::move(list);
    else st.box_shadows = std::move(list);
    return true;
  }
  if (n == "clip-path") {
    if (ieq(v, "none")) {
      st.clip_path = ClipShape{};
      st.clip_hidden = false;
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.empty()) return false;
    ClipShape parsed;
    bool have_shape = false;
    bool have_box = false;
    ClipBox box = ClipBox::BorderBox;
    for (std::string_view tok : toks) {
      ClipBox bw;
      if (clip_box_keyword(tok, bw)) {
        if (have_box) return false;
        have_box = true;
        box = bw;
        continue;
      }
      if (tok.find('(') == std::string_view::npos) return false;
      if (have_shape) return false;
      if (!parse_clip_shape_function(tok, env, st, parsed)) return false;
      have_shape = true;
    }
    if (!have_shape && !have_box) return false;
    if (!have_shape) {
      parsed = ClipShape{};
      parsed.kind = ClipPathKind::Box;
    }
    parsed.box = box;
    bool hide = false;
    if (parsed.kind == ClipPathKind::Inset) {
      const auto& in = parsed.inset;
      const bool all_pct = in[0].percent && in[1].percent && in[2].percent && in[3].percent;
      if (all_pct &&
          (in[0].value + in[2].value >= 100.0 - 1e-6 || in[1].value + in[3].value >= 100.0 - 1e-6)) {
        hide = true;
      }
    }
    st.clip_path = std::move(parsed);
    st.clip_hidden = hide;
    return true;
  }
  if (n == "clip-rule") {
    if (lo == "nonzero") st.clip_rule = ClipFillRule::NonZero;
    else if (lo == "evenodd") st.clip_rule = ClipFillRule::EvenOdd;
    else return false;
    return true;
  }
  if (n == "clip") {
    if (lo == "auto") {
      st.clip_path = ClipShape{};
      st.clip_hidden = false;
      return true;
    }
    if (lo.rfind("rect(", 0) != 0) return false;
    ClipShape parsed;
    if (!parse_clip_shape_function(v, env, st, parsed) || parsed.kind != ClipPathKind::Rect) return false;
    bool hide = false;
    const auto& e = parsed.rect_edges;
    bool any_auto = false;
    for (const ClipLength& l : e) any_auto = any_auto || l.is_auto;
    if (!any_auto && e[0].percent == e[2].percent && e[1].percent == e[3].percent &&
        (e[2].value <= e[0].value || e[1].value <= e[3].value)) {
      hide = true;
    }
    st.clip_path = std::move(parsed);
    st.clip_hidden = hide;
    return true;
  }
  if (n == "list-style-image") {
    bool is_none = false;
    std::string url;
    if (!parse_css_url_or_none(v, is_none, url)) return false;
    st.has_list_image = !is_none;
    st.list_image_url = is_none ? std::string() : std::move(url);
    return true;
  }
  if (n == "text-decoration-line") {
    const auto toks = split_top_level_ws(v);
    bool underline = false;
    bool overline = false;
    bool strike = false;
    bool any = false;
    for (const std::string_view t : toks) {
      const std::string tl = lower_str(t);
      if (tl == "underline") { underline = true; any = true; }
      else if (tl == "overline") { overline = true; any = true; }
      else if (tl == "line-through") { strike = true; any = true; }
      else if (tl == "blink") { any = true; }
      else if (tl == "none") { underline = overline = strike = false; any = true; }
      else return false;
    }
    if (!any) return false;
    st.underline = underline;
    st.overline = overline;
    st.strike = strike;
    return true;
  }
  if (n == "text-decoration-color") {
    if (lo == "currentcolor") {
      st.deco_color = term::Color{-1};
      st.deco_color_current = true;
      st.deco_color_transparent = false;
      return true;
    }
    const term::Color base = env.parent != nullptr ? env.parent->fg : st.fg;
    const auto c = resolve_color(v, env, base);
    if (!c) return false;
    bool transparent = ieq(v, "transparent");
    double cr = 0, cg = 0, cb = 0, ca = 1;
    if (!transparent && parse_color_rgb(v, cr, cg, cb, ca) && ca <= 0.0) transparent = true;
    if (!transparent && v.size() > 11 && ieq(v.substr(0, 11), "light-dark(") && v.back() == ')') {
      const auto parts = split_top_level(v.substr(11, v.size() - 12), ',');
      if (parts.size() == 2) {
        const std::string_view pick = trim_sv(env.prefers_dark ? parts[1] : parts[0]);
        transparent = ieq(pick, "transparent");
        if (!transparent && parse_color_rgb(pick, cr, cg, cb, ca) && ca <= 0.0) transparent = true;
      }
    }
    st.deco_color = *c;
    st.deco_color_current = false;
    st.deco_color_transparent = transparent;
    return true;
  }
  if (n == "text-decoration-style") {
    if (lo == "solid") st.deco_style = TextDecorationStyle::Solid;
    else if (lo == "double") st.deco_style = TextDecorationStyle::Double;
    else if (lo == "dotted") st.deco_style = TextDecorationStyle::Dotted;
    else if (lo == "dashed") st.deco_style = TextDecorationStyle::Dashed;
    else if (lo == "wavy") st.deco_style = TextDecorationStyle::Wavy;
    else return false;
    return true;
  }
  if (n == "text-decoration-thickness") {
    if (lo == "auto") {
      st.deco_thickness_kind = TextDecorationThicknessKind::Auto;
      st.deco_thickness_px = 0.0;
      return true;
    }
    if (lo == "from-font") {
      st.deco_thickness_kind = TextDecorationThicknessKind::FromFont;
      st.deco_thickness_px = 0.0;
      return true;
    }
    const double font_px = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
    const auto px = eval_length_px(v, font_px, font_px, env.viewport_w_px, env.viewport_h_px,
                                   static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
    if (!px || *px < 0.0) return false;
    st.deco_thickness_kind = TextDecorationThicknessKind::Length;
    st.deco_thickness_px = *px;
    return true;
  }
  if (n == "text-underline-offset") {
    if (lo == "auto") {
      st.underline_offset_auto = true;
      st.underline_offset_px = 0.0;
      return true;
    }
    const double font_px = static_cast<double>(st.font_size_px > 0 ? st.font_size_px : 16);
    const auto px = eval_length_px(v, font_px, font_px, env.viewport_w_px, env.viewport_h_px,
                                   static_cast<double>(env.root_font_px), env.container_w_px, env.container_h_px);
    if (!px || *px < 0.0) return false;
    st.underline_offset_auto = false;
    st.underline_offset_px = *px;
    return true;
  }
  if (n == "text-decoration-skip-ink") {
    if (lo == "auto") st.deco_skip_ink = TextDecorationSkipInk::Auto;
    else if (lo == "none") st.deco_skip_ink = TextDecorationSkipInk::None;
    else if (lo == "all") st.deco_skip_ink = TextDecorationSkipInk::All;
    else return false;
    return true;
  }
  if (n == "border-radius" || n == "background" || n == "border" || n == "outline" || n == "font" || n == "flex" || n == "gap" ||
      n == "inset" || n == "margin" || n == "padding" || n == "overflow" || n == "list-style" ||
      n == "text-decoration" || n == "place-items" || n == "place-content" || n == "place-self" ||
      n == "columns" || n == "column-rule" ||
      n == "grid-column" || n == "grid-row" || n == "grid-area" || n == "grid-template" || n == "grid") {
    return false;  // shorthands are expanded before apply_longhand
  }
  // Recognised properties with no cell-grid effect (or a purely visual effect we ignore).
  static const std::set<std::string> kIgnored = {
      "transition", "transition-property", "transition-duration",
      "transition-timing-function", "transition-delay", "animation", "animation-name", "animation-duration",
      "animation-timing-function", "animation-delay", "animation-iteration-count", "animation-direction",
      "animation-fill-mode", "animation-play-state", "cursor", "user-select", "pointer-events", "resize",
      "appearance", "accent-color", "caret-color",
      "break-before", "break-after", "break-inside", "contain", "content-visibility", "will-change", "isolation",
      "mix-blend-mode", "mask", "perspective", "backface-visibility", "writing-mode", "unicode-bidi",
      "zoom", "box-orient", "box-flex", "box-align", "box-pack", "user-drag", "tap-highlight-color",
      "text-size-adjust", "touch-action", "image-rendering",
      "overflow-anchor", "forced-color-adjust", "color-scheme", "print-color-adjust", "text-rendering",
      "font-synthesis", "font-feature-settings", "font-kerning",
  };
  return kIgnored.count(std::string(n)) != 0;
}

}  // namespace btui::html::detail
