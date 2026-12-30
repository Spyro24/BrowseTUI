#include "html/style_internal.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::html::detail {

namespace {


bool is_border_style_word(std::string_view t) {
  const std::string s = lower_str(t);
  return s == "none" || s == "hidden" || s == "solid" || s == "dashed" || s == "dotted" || s == "double" ||
         s == "groove" || s == "ridge" || s == "inset" || s == "outset";
}

bool looks_like_width(std::string_view t) {
  const std::string s = lower_str(t);
  if (s == "thin" || s == "medium" || s == "thick") return true;
  return eval_length_px(t, 16.0, 0.0, 640, 384).has_value();
}

bool looks_like_color(std::string_view t) {
  if (ieq(t, "currentcolor")) return true;
  double r = 0, g = 0, b = 0, a = 1;
  return parse_color_rgb(t, r, g, b, a);
}

struct BorderParts {
  bool has_width = false;
  bool has_style = false;
  bool has_color = false;
  std::string width;
  std::string style;
  std::string color;
};

BorderParts parse_border_parts(std::string_view value) {
  BorderParts bp;
  for (const std::string_view tok : split_top_level_ws(value)) {
    if (!bp.has_style && is_border_style_word(tok)) {
      bp.style = std::string(tok);
      bp.has_style = true;
    } else if (!bp.has_width && looks_like_width(tok)) {
      bp.width = std::string(tok);
      bp.has_width = true;
    } else if (!bp.has_color && looks_like_color(tok)) {
      bp.color = std::string(tok);
      bp.has_color = true;
    }
  }
  if (!bp.has_width) bp.width = "medium";
  if (!bp.has_style) bp.style = "none";
  if (!bp.has_color) bp.color = "currentcolor";
  return bp;
}

using Out = std::vector<std::pair<std::string, std::string>>;

void emit_kw(Out& out, std::initializer_list<const char*> names, std::string_view kw) {
  for (const char* n : names) out.emplace_back(n, std::string(kw));
}

void emit_sides(Out& out, const char* prefix, std::string_view suffix, std::initializer_list<const char*> sides,
                std::string_view value) {
  const auto toks = split_top_level_ws(value);
  if (toks.empty() || toks.size() > 4) return;
  auto pick = [&](size_t idx) -> std::string_view {
    switch (toks.size()) {
      case 1: return toks[0];
      case 2: return (idx % 2 == 0) ? toks[0] : toks[1];
      case 3: return idx == 0 ? toks[0] : idx == 2 ? toks[2] : toks[1];
      default: return toks[idx];
    }
  };
  size_t si = 0;
  for (const char* side : sides) {
    std::string name = std::string(prefix) + side + std::string(suffix);
    out.emplace_back(std::move(name), std::string(pick(si)));
    ++si;
  }
}

void emit_side_pair(Out& out, const char* prefix, std::string_view suffix, const char* first, const char* second,
                    std::string_view value) {
  const auto toks = split_top_level_ws(value);
  if (toks.empty() || toks.size() > 2) return;
  out.emplace_back(std::string(prefix) + first + std::string(suffix), std::string(toks[0]));
  out.emplace_back(std::string(prefix) + second + std::string(suffix),
                   std::string(toks.size() > 1 ? toks[1] : toks[0]));
}

void emit_border_all(Out& out, const BorderParts& bp) {
  for (const char* side : {"top", "right", "bottom", "left"}) {
    out.emplace_back(std::string("border-") + side + "-width", bp.width);
    out.emplace_back(std::string("border-") + side + "-style", bp.style);
    out.emplace_back(std::string("border-") + side + "-color", bp.color);
  }
}

void emit_border_sides(Out& out, const BorderParts& bp, std::initializer_list<const char*> sides) {
  for (const char* side : sides) {
    out.emplace_back(std::string("border-") + side + "-width", bp.width);
    out.emplace_back(std::string("border-") + side + "-style", bp.style);
    out.emplace_back(std::string("border-") + side + "-color", bp.color);
  }
}

}  // namespace

std::string_view lower_sv(std::string_view s, std::string& buf) {
  bool upper = false;
  for (char c : s) {
    if (c >= 'A' && c <= 'Z') {
      upper = true;
      break;
    }
  }
  if (!upper) return s;
  buf.clear();
  buf.reserve(s.size());
  for (char c : s) buf.push_back(ascii_lower(c));
  return buf;
}

std::string_view normalize_property_sv(std::string_view name, std::string& buf) {
  std::string_view s = lower_sv(trim_sv(name), buf);
  if (s.size() >= 2 && s[0] == '-' && s[1] == '-') return s;
  if (s.size() > 2 && s[0] == '-' && s[1] != '-') {
    const size_t dash = s.find('-', 1);
    if (dash != std::string_view::npos && dash > 1) {
      const std::string_view prefix = s.substr(1, dash - 1);
      if (prefix == "webkit" || prefix == "moz" || prefix == "ms" || prefix == "o") {
        s = s.substr(dash + 1);
      }
    }
  }
  static const std::pair<std::string_view, std::string_view> kAliases[] = {
      {"margin-inline-start", "margin-left"},     {"margin-inline-end", "margin-right"},
      {"margin-block-start", "margin-top"},       {"margin-block-end", "margin-bottom"},
      {"padding-inline-start", "padding-left"},   {"padding-inline-end", "padding-right"},
      {"padding-block-start", "padding-top"},     {"padding-block-end", "padding-bottom"},
      {"inset-inline-start", "left"},             {"inset-inline-end", "right"},
      {"inset-block-start", "top"},               {"inset-block-end", "bottom"},
      {"border-inline-start", "border-left"},     {"border-inline-end", "border-right"},
      {"border-block-start", "border-top"},       {"border-block-end", "border-bottom"},
      {"border-inline-start-width", "border-left-width"}, {"border-inline-end-width", "border-right-width"},
      {"border-block-start-width", "border-top-width"},   {"border-block-end-width", "border-bottom-width"},
      {"border-inline-start-style", "border-left-style"}, {"border-inline-end-style", "border-right-style"},
      {"border-block-start-style", "border-top-style"},   {"border-block-end-style", "border-bottom-style"},
      {"border-inline-start-color", "border-left-color"}, {"border-inline-end-color", "border-right-color"},
      {"border-block-start-color", "border-top-color"},   {"border-block-end-color", "border-bottom-color"},
      {"border-start-start-radius", "border-top-left-radius"},
      {"border-start-end-radius", "border-top-right-radius"},
      {"border-end-start-radius", "border-bottom-left-radius"},
      {"border-end-end-radius", "border-bottom-right-radius"},
      {"inline-size", "width"},                   {"block-size", "height"},
      {"min-inline-size", "min-width"},           {"max-inline-size", "max-width"},
      {"min-block-size", "min-height"},           {"max-block-size", "max-height"},
      {"overflow-inline", "overflow-x"},          {"overflow-block", "overflow-y"},
      {"word-wrap", "overflow-wrap"},             {"grid-row-gap", "row-gap"},
      {"grid-column-gap", "column-gap"},          {"grid-gap", "gap"},
  };
  static const std::unordered_map<std::string_view, std::string_view> kAliasMap(std::begin(kAliases), std::end(kAliases));
  const auto it = kAliasMap.find(s);
  if (it != kAliasMap.end()) return it->second;
  return s;
}

std::string normalize_property(std::string_view name) {
  std::string buf;
  const std::string_view v = normalize_property_sv(name, buf);
  return std::string(v);
}

bool known_property(std::string_view name) {
  static const std::set<std::string> kKnown = {
      "all", "display", "position", "top", "right", "bottom", "left", "float", "clear", "z-index", "visibility",
      "opacity", "color", "background-color", "background-image", "background-position", "background-size",
      "background-repeat", "background-attachment", "background-clip", "background-origin", "background-blend-mode",
      "width", "height", "min-width", "min-height", "max-width", "max-height", "box-sizing", "aspect-ratio",
      "margin-top", "margin-right", "margin-bottom", "margin-left", "padding-top", "padding-right", "padding-bottom",
      "padding-left", "border-top-width", "border-right-width", "border-bottom-width", "border-left-width",
      "border-top-style", "border-right-style", "border-bottom-style", "border-left-style", "border-top-color",
      "border-right-color", "border-bottom-color", "border-left-color", "border-radius", "border-top-left-radius",
      "border-top-right-radius", "border-bottom-left-radius", "border-bottom-right-radius", "border-collapse",
      "border-spacing", "caption-side", "table-layout", "empty-cells", "vertical-align", "overflow-x", "overflow-y",
      "text-overflow", "text-align", "text-indent", "text-transform", "text-decoration-line", "text-decoration-color",
      "text-decoration-style", "text-decoration-thickness", "text-underline-offset", "text-decoration-skip-ink", "letter-spacing", "word-spacing", "line-height",
      "white-space", "white-space-collapse", "text-wrap", "word-break", "overflow-wrap", "hyphens", "font-size",
      "font-weight", "font-style", "font-variant-caps", "font-family", "font-stretch", "font-feature-settings", "font-kerning",
      "offset-path", "offset-distance", "offset-rotate", "offset-anchor", "offset-position",
      "view-transition-name", "scroll-timeline-name", "scroll-timeline-axis", "view-timeline-name",
      "view-timeline-axis", "view-timeline-inset",
      "tab-size", "list-style-type", "list-style-position", "list-style-image", "flex-direction", "flex-wrap",
      "justify-content", "align-items", "align-content", "align-self", "justify-self", "justify-items", "flex-grow",
      "flex-shrink", "flex-basis", "order", "row-gap", "column-gap", "grid-template-columns", "grid-template-rows",
      "grid-template-areas", "grid-auto-flow", "grid-auto-columns", "grid-auto-rows", "grid-column-start",
      "grid-column-end", "grid-row-start", "grid-row-end", "grid-area-name", "transform", "translate", "rotate",
      "scale", "transform-origin", "content", "string-set", "quotes", "counter-reset", "counter-increment", "counter-set", "direction", "unicode-bidi",
      "outline-width", "outline-style", "outline-color", "outline-offset", "filter", "box-shadow", "text-shadow",
      "cursor", "user-select", "pointer-events", "resize", "appearance", "accent-color", "caret-color",
      "scroll-behavior", "scrollbar-color", "scrollbar-width", "object-fit", "object-position",
      "column-count", "column-width", "column-span", "column-rule-width", "column-rule-style", "column-rule-color",
      "columns", "column-rule", "break-before", "break-after", "break-inside",
      "contain", "content-visibility", "will-change", "isolation", "mix-blend-mode", "clip", "clip-path", "clip-rule", "mask",
      "container", "container-name", "container-type",
      "mask-image", "mask-repeat", "mask-position", "mask-size", "mask-mode", "mask-composite", "mask-origin",
      "perspective", "backface-visibility", "writing-mode", "transition", "transition-property",
      "transition-duration", "transition-timing-function", "transition-delay", "transition-behavior",
      "animation", "animation-name", "animation-duration", "animation-timing-function", "animation-delay",
      "animation-iteration-count", "animation-direction", "animation-fill-mode", "animation-play-state",
      "animation-timeline", "animation-range-start", "animation-range-end",
      "opacity-filter", "zoom", "line-clamp",
      "box-orient", "box-flex", "box-align", "box-pack", "user-drag", "tap-highlight-color", "text-size-adjust",
      "touch-action", "image-rendering", "overflow-anchor",
      "forced-color-adjust", "color-scheme", "print-color-adjust", "text-rendering", "font-synthesis",
      // shorthands handled by expand_shorthand
      "margin", "padding", "inset", "border", "border-top", "border-right", "border-bottom", "border-left",
      "border-width", "border-style", "border-color", "background", "font", "flex", "flex-flow", "gap",
      "place-items", "place-content", "place-self", "overflow", "list-style", "text-decoration", "outline",
      "grid-column", "grid-row", "grid-area", "grid-template", "grid", "margin-inline", "margin-block",
      "padding-inline", "padding-block", "inset-inline", "inset-block", "border-inline", "border-block",
      "border-inline-width", "border-inline-style", "border-inline-color", "border-block-width",
      "border-block-style", "border-block-color",
  };
  std::string nbuf;
  return kKnown.count(std::string(normalize_property_sv(name, nbuf))) != 0;
}

bool expand_shorthand(std::string_view name, std::string_view value, const PropEnv& env, const ComputedStyle& st,
                      Out& out) {
  std::string nbuf;
  std::string_view nm = lower_sv(trim_sv(name), nbuf);
  if (nm.size() > 1 && nm[0] == '-' && nm[1] != '-') {
    // Strip vendor prefix, but keep logical shorthand names intact.
    const size_t dash = nm.find('-', 1);
    if (dash != std::string_view::npos && dash > 1) {
      const std::string_view prefix = nm.substr(1, dash - 1);
      if (prefix == "webkit" || prefix == "moz" || prefix == "ms" || prefix == "o") {
        const std::string_view rest = nm.substr(dash + 1);
        if (rest == "flex") nm = "flex";
        else if (rest == "flex-flow") nm = "flex-flow";
        else if (rest == "text-decoration") nm = "text-decoration";
        else if (rest == "box-sizing") nm = "box-sizing";
        else if (rest == "animation") nm = "animation";
        else if (rest == "transition") nm = "transition";
      }
    }
  }
  const std::string_view v = trim_sv(value);
  if (v.empty()) return false;
  const int kw = wide_keyword(v);
  if (nm == "border-radius") {
    static const char* const kCorners[] = {"border-top-left-radius", "border-top-right-radius",
                                           "border-bottom-right-radius", "border-bottom-left-radius"};
    if (kw) {
      emit_kw(out, {"border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius",
                    "border-bottom-left-radius"}, v);
      return true;
    }
    const auto parts = split_top_level(v, '/');
    if (parts.size() > 2) return true;
    const auto htoks = split_top_level_ws(trim_sv(parts[0]));
    if (htoks.empty() || htoks.size() > 4) return true;
    std::vector<std::string_view> vtoks;
    if (parts.size() == 2) {
      vtoks = split_top_level_ws(trim_sv(parts[1]));
      if (vtoks.empty() || vtoks.size() > 4) return true;
    }
    auto valid_side = [&](const std::vector<std::string_view>& toks) {
      for (const std::string_view tok : toks) {
        RadiusLength rl;
        if (!parse_radius_token(tok, env, st, rl)) return false;
      }
      return true;
    };
    if (!valid_side(htoks)) return true;
    if (parts.size() == 2 && !valid_side(vtoks)) return true;
    auto pick = [](const std::vector<std::string_view>& toks, size_t idx) -> std::string_view {
      switch (toks.size()) {
        case 1: return toks[0];
        case 2: return idx % 2 == 0 ? toks[0] : toks[1];
        case 3: return idx == 0 ? toks[0] : idx == 2 ? toks[2] : toks[1];
        default: return toks[idx];
      }
    };
    for (size_t i = 0; i < 4; ++i) {
      const std::string_view h = pick(htoks, i);
      std::string val(h);
      if (parts.size() == 2) {
        const std::string_view vv = pick(vtoks, i);
        if (vv != h) {
          val.push_back(' ');
          val.append(vv);
        }
      }
      out.emplace_back(kCorners[i], std::move(val));
    }
    return true;
  }
  if (nm == "container") {
    if (kw) {
      emit_kw(out, {"container-name", "container-type"}, v);
      return true;
    }
    const auto parts = split_top_level(v, '/');
    if (parts.size() > 2) return true;
    const std::string_view name_part = trim_sv(parts[0]);
    const std::string_view type_part = parts.size() == 2 ? trim_sv(parts[1]) : std::string_view("normal");
    const std::string type_lo = lower_str(type_part);
    if (type_lo != "normal" && type_lo != "inline-size" && type_lo != "size") return true;
    out.emplace_back("container-name", name_part.empty() ? std::string("none") : std::string(name_part));
    out.emplace_back("container-type", type_lo);
    return true;
  }
  if (nm == "margin" || nm == "padding" || nm == "inset") {
    if (kw) {
      if (nm == "margin") emit_kw(out, {"margin-top", "margin-right", "margin-bottom", "margin-left"}, v);
      else if (nm == "padding") emit_kw(out, {"padding-top", "padding-right", "padding-bottom", "padding-left"}, v);
      else emit_kw(out, {"top", "right", "bottom", "left"}, v);
      return true;
    }
    emit_sides(out, nm == "margin" ? "margin-" : nm == "padding" ? "padding-" : "", "",
               {"top", "right", "bottom", "left"}, v);
    return true;
  }
  if (nm == "margin-inline" || nm == "margin-block" || nm == "padding-inline" || nm == "padding-block" ||
      nm == "inset-inline" || nm == "inset-block") {
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return true;
    const std::string first = std::string(toks[0]);
    const std::string second = std::string(toks.size() > 1 ? toks[1] : toks[0]);
    if (nm == "margin-inline") {
      out.emplace_back("margin-left", first);
      out.emplace_back("margin-right", second);
    } else if (nm == "margin-block") {
      out.emplace_back("margin-top", first);
      out.emplace_back("margin-bottom", second);
    } else if (nm == "padding-inline") {
      out.emplace_back("padding-left", first);
      out.emplace_back("padding-right", second);
    } else if (nm == "padding-block") {
      out.emplace_back("padding-top", first);
      out.emplace_back("padding-bottom", second);
    } else if (nm == "inset-inline") {
      out.emplace_back("left", first);
      out.emplace_back("right", second);
    } else {
      out.emplace_back("top", first);
      out.emplace_back("bottom", second);
    }
    return true;
  }
  if (nm == "border-width" || nm == "border-style" || nm == "border-color") {
    const std::string_view sfx = nm == "border-width" ? "-width" : nm == "border-style" ? "-style" : "-color";
    if (kw) {
      const std::string_view prefix = "border-";
      for (const char* side : {"top", "right", "bottom", "left"}) {
        out.emplace_back(std::string(prefix) + side + std::string(sfx), std::string(v));
      }
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 4) return true;
    auto pick = [&](size_t idx) -> std::string_view {
      switch (toks.size()) {
        case 1: return toks[0];
        case 2: return (idx % 2 == 0) ? toks[0] : toks[1];
        case 3: return idx == 0 ? toks[0] : idx == 2 ? toks[2] : toks[1];
        default: return toks[idx];
      }
    };
    size_t si = 0;
    for (const char* side : {"top", "right", "bottom", "left"}) {
      out.emplace_back(std::string("border-") + side + std::string(sfx), std::string(pick(si)));
      ++si;
    }
    return true;
  }
  if (nm == "border" || nm == "border-top" || nm == "border-right" || nm == "border-bottom" || nm == "border-left") {
    if (kw) {
      if (nm == "border") {
        emit_kw(out, {"border-top-width", "border-right-width", "border-bottom-width", "border-left-width"}, v);
        emit_kw(out, {"border-top-style", "border-right-style", "border-bottom-style", "border-left-style"}, v);
        emit_kw(out, {"border-top-color", "border-right-color", "border-bottom-color", "border-left-color"}, v);
      } else {
        const std::string side(nm.substr(7));
        out.emplace_back("border-" + side + "-width", std::string(v));
        out.emplace_back("border-" + side + "-style", std::string(v));
        out.emplace_back("border-" + side + "-color", std::string(v));
      }
      return true;
    }
    const BorderParts bp = parse_border_parts(v);
    if (nm == "border") emit_border_all(out, bp);
    else if (nm == "border-top") emit_border_sides(out, bp, {"top"});
    else if (nm == "border-right") emit_border_sides(out, bp, {"right"});
    else if (nm == "border-bottom") emit_border_sides(out, bp, {"bottom"});
    else emit_border_sides(out, bp, {"left"});
    return true;
  }
  if (nm == "border-inline" || nm == "border-block") {
    const bool inline_axis = nm == "border-inline";
    if (kw) {
      if (inline_axis) {
        emit_kw(out, {"border-left-width", "border-right-width"}, v);
        emit_kw(out, {"border-left-style", "border-right-style"}, v);
        emit_kw(out, {"border-left-color", "border-right-color"}, v);
      } else {
        emit_kw(out, {"border-top-width", "border-bottom-width"}, v);
        emit_kw(out, {"border-top-style", "border-bottom-style"}, v);
        emit_kw(out, {"border-top-color", "border-bottom-color"}, v);
      }
      return true;
    }
    const BorderParts bp = parse_border_parts(v);
    if (inline_axis) emit_border_sides(out, bp, {"left", "right"});
    else emit_border_sides(out, bp, {"top", "bottom"});
    return true;
  }
  if (nm == "border-inline-width" || nm == "border-inline-style" || nm == "border-inline-color" ||
      nm == "border-block-width" || nm == "border-block-style" || nm == "border-block-color") {
    const bool inline_axis = nm.rfind("border-inline", 0) == 0;
    const std::string suffix = nm.find("-width") != std::string::npos   ? "-width"
                               : nm.find("-style") != std::string::npos ? "-style"
                                                                       : "-color";
    if (inline_axis) emit_side_pair(out, "border-", suffix, "left", "right", v);
    else emit_side_pair(out, "border-", suffix, "top", "bottom", v);
    return true;
  }
  if (nm == "background") {
    if (kw) {
      emit_kw(out, {"background-color", "background-image", "background-position", "background-size",
                    "background-repeat", "background-attachment", "background-origin", "background-clip"}, v);
      return true;
    }
    // Expand every layer's image/geometry/clip/origin/attachment longhands.
    const auto layers = split_top_level(v, ',');
    const size_t nlayers = layers.empty() ? 1 : layers.size();
    std::string color = "transparent";
    std::vector<std::string> images;
    std::vector<std::string> poses(nlayers, "0% 0%");
    std::vector<std::string> sizes(nlayers, "auto");
    std::vector<std::string> repeats(nlayers, "repeat");
    std::vector<std::string> attachments(nlayers, "scroll");
    std::vector<std::string> origins(nlayers, "padding-box");
    std::vector<std::string> clips(nlayers, "border-box");
    auto looks_len_or_pct = [](std::string_view t) {
      if (t.empty()) return false;
      const std::string s = lower_str(t);
      if (s == "auto" || s == "cover" || s == "contain") return true;
      const char last = s.back();
      if (last == '%' || (last >= '0' && last <= '9')) return true;
      return eval_length_px(t, 16.0, 0.0, 640, 384).has_value();
    };
    auto is_gradient_token = [](const std::string& s) {
      if (s.empty() || s.back() != ')') return false;
      return s.rfind("linear-gradient(", 0) == 0 || s.rfind("radial-gradient(", 0) == 0 ||
             s.rfind("conic-gradient(", 0) == 0 || s.rfind("repeating-linear-gradient(", 0) == 0 ||
             s.rfind("repeating-radial-gradient(", 0) == 0 || s.rfind("repeating-conic-gradient(", 0) == 0;
    };
    for (size_t li = 0; li < nlayers; ++li) {
      const std::string_view cur = layers.empty() ? v : layers[li];
      bool layer_has_image = false;
      bool slash = false;
      bool box_seen = false;
      std::string pos, size;
      for (const std::string_view tok : split_top_level_ws(cur)) {
        const std::string tl = lower_str(tok);
        const size_t u = tl.find("url(");
        if (u != std::string_view::npos) {
          size_t a = u + 4;
          while (a < tok.size() && is_ws(tok[a])) ++a;
          size_t b = a;
          if (b < tok.size() && (tok[b] == '"' || tok[b] == '\'')) {
            const char q = tok[b++];
            a = b;
            while (b < tok.size() && tok[b] != q) ++b;
          } else {
            while (b < tok.size() && tok[b] != ')') ++b;
          }
          const std::string_view raw = trim_sv(tok.substr(a, b - a));
          if (!raw.empty() && !ieq(raw, "none")) images.push_back("url(\"" + std::string(raw) + "\")");
          else images.emplace_back("none");
          layer_has_image = true;
          continue;
        }
        if (is_gradient_token(tl)) {
          images.emplace_back(trim_sv(tok));
          layer_has_image = true;
          continue;
        }
        if (tl == "none") {
          images.emplace_back("none");
          layer_has_image = true;
          continue;
        }
        if (tl == "no-repeat" || tl == "repeat" || tl == "repeat-x" || tl == "repeat-y" || tl == "space" || tl == "round") {
          repeats[li] = tl;
          continue;
        }
        if (tl == "border-box" || tl == "padding-box" || tl == "content-box" || tl == "text") {
          if (!box_seen) {
            origins[li] = tl == "text" ? "padding-box" : tl;
            clips[li] = tl;
            box_seen = true;
          } else {
            clips[li] = tl;
          }
          continue;
        }
        if (tl == "scroll" || tl == "fixed" || tl == "local") {
          attachments[li] = tl;
          continue;
        }
        if (li + 1 == nlayers) {
          if (ieq(tok, "currentcolor")) { color = "currentcolor"; continue; }
          double cr = 0, cg = 0, cb = 0, ca = 1;
          if (parse_color_rgb(tok, cr, cg, cb, ca)) { color = std::string(tok); continue; }
        }
        if (tl == "/") { slash = true; continue; }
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
        if (tl == "left" || tl == "right" || tl == "top" || tl == "bottom" || tl == "center" || looks_len_or_pct(tok)) {
          if (!pos.empty()) pos += ' ';
          pos += std::string(tok);
        }
      }
      if (!pos.empty()) poses[li] = pos;
      if (!size.empty()) sizes[li] = size;
      if (!layer_has_image) images.emplace_back("none");
    }
    auto join_list = [](const std::vector<std::string>& vals) {
      std::string r = vals[0];
      for (size_t i = 1; i < vals.size(); ++i) { r += ", "; r += vals[i]; }
      return r;
    };
    out.emplace_back("background-color", color);
    out.emplace_back("background-image", join_list(images));
    out.emplace_back("background-position", join_list(poses));
    out.emplace_back("background-size", join_list(sizes));
    out.emplace_back("background-repeat", join_list(repeats));
    out.emplace_back("background-attachment", join_list(attachments));
    out.emplace_back("background-origin", join_list(origins));
    out.emplace_back("background-clip", join_list(clips));
    return true;
  }
  if (nm == "font") {
    if (kw) {
      emit_kw(out, {"font-style", "font-variant-caps", "font-weight", "font-stretch", "font-size", "line-height", "font-family"}, v);
      return true;
    }
    std::vector<std::string_view> toks = split_top_level_ws(v);
    std::string style = "normal";
    std::string variant = "normal";
    std::string weight = "normal";
    bool found_size = false;
    std::string size_val;
    std::string lh = "normal";
    size_t family_start = toks.size();
    auto is_size_word = [](std::string_view t) {
      const std::string s = lower_str(t);
      return s == "xx-small" || s == "x-small" || s == "small" || s == "medium" || s == "large" ||
             s == "x-large" || s == "xx-large" || s == "xxx-large" || s == "smaller" || s == "larger";
    };
    for (size_t i = 0; i < toks.size(); ++i) {
      std::string_view t = toks[i];
      if (found_size) break;
      std::string tl = lower_str(t);
      if (tl == "italic" || tl == "oblique") { style = tl; continue; }
      if (tl == "small-caps") { variant = "small-caps"; continue; }
      if (tl == "bold" || tl == "bolder" || tl == "lighter" ||
          (!tl.empty() && std::all_of(tl.begin(), tl.end(), is_digit) && tl.size() == 3)) {
        weight = tl;
        continue;
      }
      if (tl == "normal") continue;
      // Size token, possibly with "/line-height".
      std::string_view cand = t;
      std::string_view tail;
      const size_t slash = t.find('/');
      if (slash != std::string_view::npos) {
        cand = t.substr(0, slash);
        tail = trim_sv(t.substr(slash + 1));
      }
      const bool is_len = eval_length_px(cand, 16.0, 16.0, 640, 384).has_value();
      if (!is_size_word(cand) && !is_len) {
        // Unknown token before the size: keep scanning (family only appears after).
        continue;
      }
      size_val = std::string(cand);
      found_size = true;
      family_start = i + 1;
      if (!tail.empty()) {
        lh = std::string(tail);
      } else if (i + 1 < toks.size()) {
        std::string_view next = toks[i + 1];
        if (!next.empty() && next[0] == '/') {
          if (next.size() > 1) {
            lh = std::string(trim_sv(next.substr(1)));
            ++i;
            family_start = i + 1;
          } else if (i + 2 < toks.size()) {
            lh = std::string(toks[i + 2]);
            i += 2;
            family_start = i + 1;
          }
        }
      }
    }
    if (!found_size) return true;
    out.emplace_back("font-style", style);
    out.emplace_back("font-variant-caps", variant);
    out.emplace_back("font-weight", weight);
    out.emplace_back("font-stretch", "normal");
    out.emplace_back("font-size", size_val);
    out.emplace_back("line-height", lh);
    if (family_start < toks.size()) {
      std::string fam;
      for (size_t fi = family_start; fi < toks.size(); ++fi) {
        if (!fam.empty()) fam.push_back(' ');
        fam.append(toks[fi]);
      }
      out.emplace_back("font-family", fam);
    }
    return true;
  }
  if (nm == "flex") {
    if (kw) {
      emit_kw(out, {"flex-grow", "flex-shrink", "flex-basis"}, v);
      return true;
    }
    const std::string lo = lower_str(v);
    if (lo == "none") {
      out.emplace_back("flex-grow", "0");
      out.emplace_back("flex-shrink", "0");
      out.emplace_back("flex-basis", "auto");
      return true;
    }
    if (lo == "auto") {
      out.emplace_back("flex-grow", "1");
      out.emplace_back("flex-shrink", "1");
      out.emplace_back("flex-basis", "auto");
      return true;
    }
    std::string grow, shrink, basis;
    int numbers = 0;
    bool saw_basis = false;
    for (const std::string_view tok : split_top_level_ws(v)) {
      bool oknum = !tok.empty();
      bool dot = false;
      for (char c : tok) {
        if (c == '.') {
          if (dot) oknum = false;
          dot = true;
        } else if (!is_digit(c)) {
          oknum = false;
        }
      }
      if (oknum) {
        if (numbers == 0) grow = std::string(tok);
        else if (numbers == 1) shrink = std::string(tok);
        else saw_basis = true;
        ++numbers;
        continue;
      }
      if (!saw_basis) {
        basis = std::string(tok);
        saw_basis = true;
      }
    }
    if (numbers == 0 && !saw_basis) return true;
    if (numbers == 0) grow = "1";
    if (numbers <= 1) shrink = "1";
    if (!saw_basis) basis = "0";
    out.emplace_back("flex-grow", grow);
    out.emplace_back("flex-shrink", shrink);
    out.emplace_back("flex-basis", basis);
    return true;
  }
  if (nm == "flex-flow") {
    if (kw) {
      emit_kw(out, {"flex-direction", "flex-wrap"}, v);
      return true;
    }
    std::string dir = "row";
    std::string wrap = "nowrap";
    for (const std::string_view tok : split_top_level_ws(v)) {
      const std::string lo = lower_str(tok);
      if (lo == "row" || lo == "row-reverse" || lo == "column" || lo == "column-reverse") dir = lo;
      else if (lo == "nowrap" || lo == "wrap" || lo == "wrap-reverse") wrap = lo;
    }
    out.emplace_back("flex-direction", dir);
    out.emplace_back("flex-wrap", wrap);
    return true;
  }
  if (nm == "gap") {
    if (kw) {
      emit_kw(out, {"row-gap", "column-gap"}, v);
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return true;
    out.emplace_back("row-gap", std::string(toks[0]));
    out.emplace_back("column-gap", std::string(toks.size() > 1 ? toks[1] : toks[0]));
    return true;
  }
  if (nm == "place-items" || nm == "place-content" || nm == "place-self") {
    const char* first = nm == "place-items" ? "align-items" : nm == "place-content" ? "align-content" : "align-self";
    const char* second = nm == "place-items" ? "justify-items" : nm == "place-content" ? "justify-content" : "justify-self";
    if (kw) {
      out.emplace_back(first, std::string(v));
      out.emplace_back(second, std::string(v));
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return true;
    out.emplace_back(first, std::string(toks[0]));
    out.emplace_back(second, std::string(toks.size() > 1 ? toks[1] : toks[0]));
    return true;
  }
  if (nm == "overflow") {
    if (kw) {
      emit_kw(out, {"overflow-x", "overflow-y"}, v);
      return true;
    }
    const auto toks = split_top_level_ws(v);
    if (toks.empty() || toks.size() > 2) return true;
    out.emplace_back("overflow-x", std::string(toks[0]));
    out.emplace_back("overflow-y", std::string(toks.size() > 1 ? toks[1] : toks[0]));
    return true;
  }
  if (nm == "list-style") {
    if (kw) {
      emit_kw(out, {"list-style-type", "list-style-position", "list-style-image"}, v);
      return true;
    }
    std::string type = "disc";
    std::string pos = "outside";
    std::string image = "none";
    const auto toks = split_top_level_ws(v);
    bool any_type = false;
    bool any_image = false;
    for (const std::string_view tok : toks) {
      const std::string lo = lower_str(tok);
      if (lo == "inside" || lo == "outside") { pos = lo; continue; }
      if (lo.rfind("url(", 0) == 0) {
        bool is_none = false;
        std::string url;
        if (!parse_css_url_or_none(tok, is_none, url)) return false;
        image = is_none ? "none" : "url(\"" + url + "\")";
        any_image = true;
        continue;
      }
      if (lo.rfind("symbols(", 0) == 0) {
        if (!any_type) { type = std::string(tok); any_type = true; }
        continue;
      }
      if (lo == "none") {
        if (!any_type) { type = "none"; any_type = true; }
        else if (!any_image) { image = "none"; any_image = true; }
        continue;
      }
      if (lo == "disc" || lo == "circle" || lo == "square" || lo == "decimal" || lo == "decimal-leading-zero" ||
          lo == "lower-alpha" || lo == "upper-alpha" || lo == "lower-latin" || lo == "upper-latin" ||
          lo == "lower-roman" || lo == "upper-roman" || lo == "lower-greek") {
        type = lo;
        any_type = true;
        continue;
      }
      if (!any_type) {
        size_t ident_end = 0;
        std::string ident;
        if (read_css_ident(tok, ident_end, ident) && ident_end == tok.size()) {
          type = std::move(ident);
          any_type = true;
        }
      }
    }
    (void)any_type;
    (void)any_image;
    out.emplace_back("list-style-type", type);
    out.emplace_back("list-style-position", pos);
    out.emplace_back("list-style-image", image);
    return true;
  }
  if (nm == "text-decoration") {
    if (kw) {
      emit_kw(out, {"text-decoration-line", "text-decoration-color", "text-decoration-style",
                    "text-decoration-thickness"}, v);
      return true;
    }
    std::vector<std::string> lines;
    bool has_line = false;
    bool has_color = false;
    bool has_style = false;
    bool has_thickness = false;
    std::string color = "currentcolor";
    std::string style = "solid";
    std::string thickness = "auto";
    bool valid = true;
    for (const std::string_view raw_tok : split_top_level_ws(v)) {
      const std::string_view tok = trim_sv(raw_tok);
      if (tok.empty()) continue;
      const std::string lo = lower_str(tok);
      if (lo == "underline" || lo == "overline" || lo == "line-through" || lo == "blink") {
        if (std::find(lines.begin(), lines.end(), lo) == lines.end()) lines.push_back(lo);
        has_line = true;
        continue;
      }
      if (lo == "none") {
        lines.clear();
        lines.push_back("none");
        has_line = true;
        continue;
      }
      if (lo == "solid" || lo == "double" || lo == "dotted" || lo == "dashed" || lo == "wavy") {
        if (has_style) { valid = false; break; }
        style = lo;
        has_style = true;
        continue;
      }
      if (lo == "auto" || lo == "from-font") {
        if (has_thickness) { valid = false; break; }
        thickness = lo;
        has_thickness = true;
        continue;
      }
      if (!has_color && looks_like_color(tok)) {
        color = std::string(tok);
        has_color = true;
        continue;
      }
      if (!has_thickness && eval_length_px(tok, 16.0, 16.0, 640, 384).has_value()) {
        thickness = std::string(tok);
        has_thickness = true;
        continue;
      }
      valid = false;
      break;
    }
    if (!valid) return true;
    (void)has_line;
    std::string joined;
    for (const std::string& l : lines) {
      if (!joined.empty()) joined.push_back(' ');
      joined += l;
    }
    if (joined.empty()) joined = "none";
    out.emplace_back("text-decoration-line", joined);
    out.emplace_back("text-decoration-color", color);
    out.emplace_back("text-decoration-style", style);
    out.emplace_back("text-decoration-thickness", thickness);
    return true;
  }
  if (nm == "outline") {
    if (kw) {
      emit_kw(out, {"outline-width", "outline-style", "outline-color"}, v);
      return true;
    }
    const BorderParts bp = parse_border_parts(v);
    out.emplace_back("outline-width", bp.width);
    out.emplace_back("outline-style", bp.style);
    out.emplace_back("outline-color", bp.color);
    return true;
  }
  if (nm == "column-rule") {
    if (kw) {
      emit_kw(out, {"column-rule-width", "column-rule-style", "column-rule-color"}, v);
      return true;
    }
    const BorderParts bp = parse_border_parts(v);
    out.emplace_back("column-rule-width", bp.width);
    out.emplace_back("column-rule-style", bp.style);
    out.emplace_back("column-rule-color", bp.color);
    return true;
  }
  if (nm == "columns") {
    if (kw) {
      emit_kw(out, {"column-count", "column-width"}, v);
      return true;
    }
    std::string count = "auto";
    std::string width = "auto";
    for (const std::string_view tok : split_top_level_ws(v)) {
      const std::string lo = lower_str(tok);
      if (lo == "auto") continue;
      bool is_num = !tok.empty();
      for (char c : tok) {
        if (c < '0' || c > '9') { is_num = false; break; }
      }
      if (is_num) count = std::string(tok);
      else width = std::string(tok);
    }
    out.emplace_back("column-count", count);
    out.emplace_back("column-width", width);
    return true;
  }
  if (nm == "grid-column" || nm == "grid-row") {
    const std::string_view prefix = nm == "grid-column" ? "grid-column-" : "grid-row-";
    if (kw) {
      out.emplace_back(std::string(prefix) + "start", std::string(v));
      out.emplace_back(std::string(prefix) + "end", std::string(v));
      return true;
    }
    const auto parts = split_top_level(v, '/');
    if (parts.empty() || parts.size() > 2) return true;
    out.emplace_back(std::string(prefix) + "start", std::string(trim_sv(parts[0])));
    out.emplace_back(std::string(prefix) + "end", std::string(parts.size() > 1 ? trim_sv(parts[1]) : "auto"));
    return true;
  }
  if (nm == "grid-area") {
    if (kw) {
      emit_kw(out, {"grid-row-start", "grid-column-start", "grid-row-end", "grid-column-end"}, v);
      return true;
    }
    const auto parts = split_top_level(v, '/');
    const std::string first = std::string(trim_sv(parts[0]));
    const bool is_ident = !first.empty() && first[0] != '-' && first[0] != '+' &&
                          (first[0] < '0' || first[0] > '9');
    if (parts.size() == 1 && is_ident) {
      out.emplace_back("grid-area-name", first);
      out.emplace_back("grid-row-start", "auto");
      out.emplace_back("grid-column-start", "auto");
      out.emplace_back("grid-row-end", "auto");
      out.emplace_back("grid-column-end", "auto");
      return true;
    }
    auto at = [&](size_t idx) -> std::string {
      return idx < parts.size() ? std::string(trim_sv(parts[idx])) : std::string("auto");
    };
    out.emplace_back("grid-row-start", at(0));
    out.emplace_back("grid-column-start", at(1));
    out.emplace_back("grid-row-end", at(2));
    out.emplace_back("grid-column-end", at(3));
    return true;
  }
  if (nm == "grid-template" || nm == "grid") {
    if (kw) {
      out.emplace_back("grid-template-rows", std::string(v));
      out.emplace_back("grid-template-columns", std::string(v));
      return true;
    }
    const auto parts = split_top_level(v, '/');
    if (parts.size() == 1) {
      if (ieq(trim_sv(parts[0]), "none")) {
        out.emplace_back("grid-template-rows", "none");
        out.emplace_back("grid-template-columns", "none");
      }
      return true;
    }
    if (parts.size() == 2) {
      out.emplace_back("grid-template-rows", std::string(trim_sv(parts[0])));
      out.emplace_back("grid-template-columns", std::string(trim_sv(parts[1])));
    }
    return true;
  }
  if (nm == "animation") {
    if (kw) {
      emit_kw(out, {"animation-name", "animation-duration", "animation-timing-function", "animation-delay",
                    "animation-iteration-count", "animation-direction", "animation-fill-mode",
                    "animation-play-state"}, v);
      return true;
    }
    std::vector<std::string> names, durations, timings, delays, counts, dirs, fills, plays;
    for (const std::string_view layer : split_top_level(v, ',')) {
      const std::string_view l = trim_sv(layer);
      if (l.empty()) return true;
      std::string anim_name = "none", duration = "0s", timing = "ease", delay = "0s", count = "1",
                  dir = "normal", fill = "none", play = "running";
      int time_count = 0;
      for (const std::string_view tok : split_top_level_ws(l)) {
        double secs = 0.0;
        if (parse_css_time_s(tok, secs)) {
          if (time_count >= 2) return true;
          if (time_count == 0) {
            if (secs < 0.0) return true;
            duration = std::string(tok);
          } else {
            delay = std::string(tok);
          }
          ++time_count;
          continue;
        }
        TimingFunction tf;
        if (parse_timing_function(tok, tf)) {
          timing = std::string(tok);
          continue;
        }
        double ic = 0.0;
        if (parse_animation_iteration_count(tok, ic)) {
          count = std::string(tok);
          continue;
        }
        AnimationDirection ad;
        if (parse_animation_direction(tok, ad)) {
          dir = std::string(tok);
          continue;
        }
        AnimationFillMode af;
        if (parse_animation_fill_mode(tok, af)) {
          fill = std::string(tok);
          continue;
        }
        AnimationPlayState ap;
        if (parse_animation_play_state(tok, ap)) {
          play = std::string(tok);
          continue;
        }
        if (ieq(tok, "none")) {
          anim_name = "none";
          continue;
        }
        std::string kname;
        if (!is_valid_keyframe_name(tok, kname)) return true;
        anim_name = std::move(kname);
      }
      names.push_back(std::move(anim_name));
      durations.push_back(std::move(duration));
      timings.push_back(std::move(timing));
      delays.push_back(std::move(delay));
      counts.push_back(std::move(count));
      dirs.push_back(std::move(dir));
      fills.push_back(std::move(fill));
      plays.push_back(std::move(play));
    }
    auto join = [](const std::vector<std::string>& xs) {
      std::string res;
      for (const std::string& x : xs) {
        if (!res.empty()) res += ", ";
        res += x;
      }
      return res;
    };
    out.emplace_back("animation-name", join(names));
    out.emplace_back("animation-duration", join(durations));
    out.emplace_back("animation-timing-function", join(timings));
    out.emplace_back("animation-delay", join(delays));
    out.emplace_back("animation-iteration-count", join(counts));
    out.emplace_back("animation-direction", join(dirs));
    out.emplace_back("animation-fill-mode", join(fills));
    out.emplace_back("animation-play-state", join(plays));
    return true;
  }
  if (nm == "transition") {
    if (kw) {
      emit_kw(out, {"transition-property", "transition-duration", "transition-timing-function",
                    "transition-delay", "transition-behavior"}, v);
      return true;
    }
    std::vector<std::string> props, durations, timings, delays, behaviors;
    for (const std::string_view layer : split_top_level(v, ',')) {
      const std::string_view l = trim_sv(layer);
      if (l.empty()) return true;
      std::string prop = "all", duration = "0s", timing = "ease", delay = "0s", behavior = "normal";
      bool has_prop = false;
      int time_count = 0;
      size_t idx = 0;
      for (const std::string_view tok : split_top_level_ws(l)) {
        double secs = 0.0;
        if (parse_css_time_s(tok, secs)) {
          if (time_count >= 2) return true;
          if (time_count == 0) {
            if (secs < 0.0) return true;
            duration = std::string(tok);
          } else {
            delay = std::string(tok);
          }
          ++time_count;
          ++idx;
          continue;
        }
        TimingFunction tf;
        if (parse_timing_function(tok, tf)) {
          timing = std::string(tok);
          ++idx;
          continue;
        }
        TransitionBehavior tb;
        if (idx > 0 && parse_transition_behavior(tok, tb)) {
          behavior = std::string(tok);
          ++idx;
          continue;
        }
        if (has_prop) return true;
        if (ieq(tok, "none")) {
          prop = "none";
        } else if (ieq(tok, "all")) {
          prop = "all";
        } else {
          std::string pname;
          if (!is_valid_keyframe_name(tok, pname)) return true;
          prop = std::move(pname);
        }
        has_prop = true;
        ++idx;
      }
      props.push_back(std::move(prop));
      durations.push_back(std::move(duration));
      timings.push_back(std::move(timing));
      delays.push_back(std::move(delay));
      behaviors.push_back(std::move(behavior));
    }
    auto join = [](const std::vector<std::string>& xs) {
      std::string res;
      for (const std::string& x : xs) {
        if (!res.empty()) res += ", ";
        res += x;
      }
      return res;
    };
    out.emplace_back("transition-property", join(props));
    out.emplace_back("transition-duration", join(durations));
    out.emplace_back("transition-timing-function", join(timings));
    out.emplace_back("transition-delay", join(delays));
    out.emplace_back("transition-behavior", join(behaviors));
    return true;
  }
  return false;
}

}  // namespace btui::html::detail
