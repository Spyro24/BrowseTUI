#include "html/style_internal.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/url.hpp"

namespace btui::html::detail {

namespace {

size_t find_top_colon(std::string_view s) {
  int paren = 0;
  int bracket = 0;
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
    else if (c == '[') ++bracket;
    else if (c == ']' && bracket > 0) --bracket;
    else if (c == ':' && paren == 0 && bracket == 0) return i;
  }
  return std::string_view::npos;
}

bool is_custom_prop(std::string_view name) { return name.size() >= 2 && name[0] == '-' && name[1] == '-'; }

}  // namespace

void recompute_indent(ComputedStyle& st) {
  st.indent = st.margin_left + st.padding_left + (st.border_left.visible() ? 1 : 0);
}

int wide_keyword(std::string_view value) {
  const std::string_view v = trim_sv(value);
  switch (v.size()) {
    case 5: return ieq(v, "unset") ? 3 : 0;
    case 6: return ieq(v, "revert") ? 4 : 0;
    case 7:
      if (ieq(v, "inherit")) return 1;
      if (ieq(v, "initial")) return 2;
      return 0;
    case 12: return ieq(v, "revert-layer") ? 5 : 0;
    default: return 0;
  }
}

bool is_inherited(std::string_view prop) {
  std::string nbuf;
  const std::string_view n = normalize_property_sv(prop, nbuf);
  static const std::set<std::string> kInherited = {
      "color", "visibility", "cursor", "direction", "font-family", "font-size", "font-style", "font-weight", "font-stretch",
      "font-variant-caps", "line-height", "letter-spacing", "word-spacing", "text-align", "text-align-last", "text-justify", "text-indent",
      "text-transform", "white-space", "white-space-collapse", "text-wrap", "text-wrap-mode", "text-wrap-style", "word-break", "overflow-wrap", "hyphens",
      "tab-size", "list-style-type", "list-style-position", "list-style-image", "quotes", "border-collapse",
      "border-spacing", "caption-side", "empty-cells", "clip-rule", "writing-mode", "text-orientation",
  };
  return kInherited.count(std::string(n)) != 0;
}

void copy_property(ComputedStyle& dst, const ComputedStyle& src, std::string_view prop) {
  std::string nbuf;
  const std::string_view n = normalize_property_sv(prop, nbuf);
  if (n == "display") dst.display = src.display;
  else if (n == "visibility") dst.visible = src.visible;
  else if (n == "opacity") {
    dst.visible = src.visible;
    dst.dim = src.dim;
    dst.opacity = src.opacity;
  }
  else if (n == "color") {
    dst.fg = src.fg;
    dst.fg_transparent = src.fg_transparent;
    if (src.fg.v >= 0) dst.link = false;
  } else if (n == "background-color") { dst.bg = src.bg; dst.own_bg = src.own_bg; }
  else if (n == "background-image") {
    dst.has_bg_image = src.has_bg_image;
    dst.bg_image_url = src.bg_image_url;
    dst.has_bg_gradient = src.has_bg_gradient;
    dst.bg_layers = src.bg_layers;
  }
  else if (n == "background-position") {
    dst.bg_position = src.bg_position;
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].position = i < src.bg_layers.size() ? src.bg_layers[i].position : ImageLayer{}.position;
    }
  }
  else if (n == "background-size") {
    dst.bg_size = src.bg_size;
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].size = i < src.bg_layers.size() ? src.bg_layers[i].size : ImageLayer{}.size;
    }
  }
  else if (n == "background-repeat") {
    dst.bg_repeat = src.bg_repeat;
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      const ImageLayer& s = i < src.bg_layers.size() ? src.bg_layers[i] : ImageLayer{};
      dst.bg_layers[i].repeat_x = s.repeat_x;
      dst.bg_layers[i].repeat_y = s.repeat_y;
    }
  }
  else if (n == "background-attachment") {
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].attachment = i < src.bg_layers.size() ? src.bg_layers[i].attachment : ImageLayer{}.attachment;
    }
  }
  else if (n == "background-clip") {
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].clip = i < src.bg_layers.size() ? src.bg_layers[i].clip : ImageLayer{}.clip;
    }
  }
  else if (n == "background-origin") {
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].origin = i < src.bg_layers.size() ? src.bg_layers[i].origin : ImageLayer{}.origin;
    }
  }
  else if (n == "background-blend-mode") {
    for (size_t i = 0; i < dst.bg_layers.size(); ++i) {
      dst.bg_layers[i].blend_mode = i < src.bg_layers.size() ? src.bg_layers[i].blend_mode : ImageLayer{}.blend_mode;
    }
  }
  else if (n == "width") dst.width = src.width;
  else if (n == "height") dst.height = src.height;
  else if (n == "min-width") dst.min_width = src.min_width;
  else if (n == "min-height") dst.min_height = src.min_height;
  else if (n == "max-width") dst.max_width = src.max_width;
  else if (n == "max-height") dst.max_height = src.max_height;
  else if (n == "box-sizing") dst.box_sizing = src.box_sizing;
  else if (n == "aspect-ratio") { dst.aspect_w = src.aspect_w; dst.aspect_h = src.aspect_h; }
  else if (n == "object-fit") dst.object_fit = src.object_fit;
  else if (n == "object-position") dst.object_position = src.object_position;
  else if (n == "margin-top") { dst.margin_before = src.margin_before; dst.margin_top_auto = src.margin_top_auto; }
  else if (n == "margin-right") { dst.margin_right = src.margin_right; dst.margin_right_auto = src.margin_right_auto; }
  else if (n == "margin-bottom") { dst.margin_after = src.margin_after; dst.margin_bottom_auto = src.margin_bottom_auto; }
  else if (n == "margin-left") { dst.margin_left = src.margin_left; dst.margin_left_auto = src.margin_left_auto; }
  else if (n == "padding-top") dst.padding_top = src.padding_top;
  else if (n == "padding-right") dst.padding_right = src.padding_right;
  else if (n == "padding-bottom") dst.padding_bottom = src.padding_bottom;
  else if (n == "padding-left") dst.padding_left = src.padding_left;
  else if (n == "border-top-width") dst.border_top.width = src.border_top.width;
  else if (n == "border-top-style") dst.border_top.style = src.border_top.style;
  else if (n == "border-top-color") { dst.border_top.color = src.border_top.color; dst.border_top.current_color = src.border_top.current_color; }
  else if (n == "border-right-width") dst.border_right.width = src.border_right.width;
  else if (n == "border-right-style") dst.border_right.style = src.border_right.style;
  else if (n == "border-right-color") { dst.border_right.color = src.border_right.color; dst.border_right.current_color = src.border_right.current_color; }
  else if (n == "border-bottom-width") dst.border_bottom.width = src.border_bottom.width;
  else if (n == "border-bottom-style") dst.border_bottom.style = src.border_bottom.style;
  else if (n == "border-bottom-color") { dst.border_bottom.color = src.border_bottom.color; dst.border_bottom.current_color = src.border_bottom.current_color; }
  else if (n == "border-left-width") dst.border_left.width = src.border_left.width;
  else if (n == "border-left-style") dst.border_left.style = src.border_left.style;
  else if (n == "border-left-color") { dst.border_left.color = src.border_left.color; dst.border_left.current_color = src.border_left.current_color; }
  else if (n == "outline-width") dst.outline.width = src.outline.width;
  else if (n == "outline-style") dst.outline.style = src.outline.style;
  else if (n == "outline-color") { dst.outline.color = src.outline.color; dst.outline.current_color = src.outline.current_color; }
  else if (n == "outline-offset") dst.outline_offset = src.outline_offset;
  else if (n == "border-top-left-radius") dst.border_radius[0] = src.border_radius[0];
  else if (n == "border-top-right-radius") dst.border_radius[1] = src.border_radius[1];
  else if (n == "border-bottom-right-radius") dst.border_radius[2] = src.border_radius[2];
  else if (n == "border-bottom-left-radius") dst.border_radius[3] = src.border_radius[3];
  else if (n == "border-collapse") dst.border_collapse = src.border_collapse;
  else if (n == "border-spacing") { dst.border_spacing_x = src.border_spacing_x; dst.border_spacing_y = src.border_spacing_y; dst.border_spacing_explicit = src.border_spacing_explicit; }
  else if (n == "caption-side") {
    dst.caption_bottom = src.caption_bottom;
    dst.caption_block_start = src.caption_block_start;
    dst.caption_block_end = src.caption_block_end;
  }
  else if (n == "table-layout") dst.table_fixed = src.table_fixed;
  else if (n == "empty-cells") dst.empty_cells_hide = src.empty_cells_hide;
  else if (n == "vertical-align") dst.vertical_align = src.vertical_align;
  else if (n == "overflow-x") dst.overflow_x = src.overflow_x;
  else if (n == "overflow-y") dst.overflow_y = src.overflow_y;
  else if (n == "scroll-snap-type") {
    dst.scroll_snap_axis = src.scroll_snap_axis;
    dst.scroll_snap_strictness = src.scroll_snap_strictness;
  }
  else if (n == "scroll-snap-align") {
    dst.scroll_snap_align_x = src.scroll_snap_align_x;
    dst.scroll_snap_align_y = src.scroll_snap_align_y;
  }
  else if (n == "scroll-snap-stop") dst.scroll_snap_stop_always = src.scroll_snap_stop_always;
  else if (n == "overscroll-behavior") {
    dst.overscroll_x = src.overscroll_x;
    dst.overscroll_y = src.overscroll_y;
  }
  else if (n == "overscroll-behavior-x") dst.overscroll_x = src.overscroll_x;
  else if (n == "overscroll-behavior-y") dst.overscroll_y = src.overscroll_y;
  else if (n == "scrollbar-width") dst.scrollbar_width = src.scrollbar_width;
  else if (n == "scrollbar-color") {
    dst.scrollbar_color_auto = src.scrollbar_color_auto;
    dst.scrollbar_thumb = src.scrollbar_thumb;
    dst.scrollbar_track = src.scrollbar_track;
  }
  else if (n == "scrollbar-gutter") {
    dst.scrollbar_gutter = src.scrollbar_gutter;
    dst.scrollbar_gutter_both = src.scrollbar_gutter_both;
  }
  else if (n == "scroll-behavior") dst.scroll_behavior = src.scroll_behavior;
  else if (n == "scroll-padding-top") dst.scroll_pad_top = src.scroll_pad_top;
  else if (n == "scroll-padding-right") dst.scroll_pad_right = src.scroll_pad_right;
  else if (n == "scroll-padding-bottom") dst.scroll_pad_bottom = src.scroll_pad_bottom;
  else if (n == "scroll-padding-left") dst.scroll_pad_left = src.scroll_pad_left;
  else if (n == "scroll-margin-top") dst.scroll_margin_top = src.scroll_margin_top;
  else if (n == "scroll-margin-right") dst.scroll_margin_right = src.scroll_margin_right;
  else if (n == "scroll-margin-bottom") dst.scroll_margin_bottom = src.scroll_margin_bottom;
  else if (n == "scroll-margin-left") dst.scroll_margin_left = src.scroll_margin_left;
  else if (n == "box-shadow") dst.box_shadows = src.box_shadows;
  else if (n == "text-shadow") dst.text_shadows = src.text_shadows;
  else if (n == "clip-path" || n == "clip") { dst.clip_path = src.clip_path; dst.clip_hidden = src.clip_hidden; }
  else if (n == "clip-rule") dst.clip_rule = src.clip_rule;
  else if (n == "mask" || n == "mask-image") {
    dst.has_mask = src.has_mask;
    dst.mask_url = src.mask_url;
    dst.has_mask_gradient = src.has_mask_gradient;
    dst.mask_layers = src.mask_layers;
  }
  else if (n == "mask-position") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].position = i < src.mask_layers.size() ? src.mask_layers[i].position : ImageLayer{}.position;
    }
  }
  else if (n == "mask-size") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].size = i < src.mask_layers.size() ? src.mask_layers[i].size : ImageLayer{}.size;
    }
  }
  else if (n == "mask-repeat") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      const ImageLayer& s = i < src.mask_layers.size() ? src.mask_layers[i] : ImageLayer{};
      dst.mask_layers[i].repeat_x = s.repeat_x;
      dst.mask_layers[i].repeat_y = s.repeat_y;
    }
  }
  else if (n == "mask-mode") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].mask_mode = i < src.mask_layers.size() ? src.mask_layers[i].mask_mode : ImageLayer{}.mask_mode;
    }
  }
  else if (n == "mask-composite") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].mask_composite = i < src.mask_layers.size() ? src.mask_layers[i].mask_composite : ImageLayer{}.mask_composite;
    }
  }
  else if (n == "mask-origin") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].origin = i < src.mask_layers.size() ? src.mask_layers[i].origin : ImageLayer{}.origin;
    }
  }
  else if (n == "mask-clip") {
    for (size_t i = 0; i < dst.mask_layers.size(); ++i) {
      dst.mask_layers[i].clip = i < src.mask_layers.size() ? src.mask_layers[i].clip : ImageLayer{}.clip;
    }
  }
  else if (n == "text-overflow") dst.text_ellipsis = src.text_ellipsis;
  else if (n == "line-clamp") dst.line_clamp = src.line_clamp;
  else if (n == "animation-name") dst.animation_names = src.animation_names;
  else if (n == "animation-duration") dst.animation_durations = src.animation_durations;
  else if (n == "animation-timing-function") dst.animation_timings = src.animation_timings;
  else if (n == "animation-delay") dst.animation_delays = src.animation_delays;
  else if (n == "animation-iteration-count") dst.animation_iteration_counts = src.animation_iteration_counts;
  else if (n == "animation-direction") dst.animation_directions = src.animation_directions;
  else if (n == "animation-fill-mode") dst.animation_fill_modes = src.animation_fill_modes;
  else if (n == "animation-play-state") dst.animation_play_states = src.animation_play_states;
  else if (n == "animation-timeline") dst.animation_timelines = src.animation_timelines;
  else if (n == "animation-range-start") dst.animation_range_starts = src.animation_range_starts;
  else if (n == "animation-range-end") dst.animation_range_ends = src.animation_range_ends;
  else if (n == "transition-property") dst.transition_properties = src.transition_properties;
  else if (n == "transition-duration") dst.transition_durations = src.transition_durations;
  else if (n == "transition-timing-function") dst.transition_timings = src.transition_timings;
  else if (n == "transition-delay") dst.transition_delays = src.transition_delays;
  else if (n == "transition-behavior") dst.transition_behaviors = src.transition_behaviors;
  else if (n == "text-align") dst.align = src.align;
  else if (n == "text-align-last") dst.align_last = src.align_last;
  else if (n == "text-justify") dst.text_justify = src.text_justify;
  else if (n == "text-indent") dst.text_indent = src.text_indent;
  else if (n == "text-transform") dst.transform = src.transform;
  else if (n == "text-decoration-line") { dst.underline = src.underline; dst.strike = src.strike; dst.overline = src.overline; }
  else if (n == "text-decoration-color") {
    dst.deco_color = src.deco_color;
    dst.deco_color_current = src.deco_color_current;
    dst.deco_color_transparent = src.deco_color_transparent;
  }
  else if (n == "text-decoration-style") dst.deco_style = src.deco_style;
  else if (n == "text-decoration-thickness") {
    dst.deco_thickness_kind = src.deco_thickness_kind;
    dst.deco_thickness_px = src.deco_thickness_px;
  }
  else if (n == "text-underline-offset") {
    dst.underline_offset_auto = src.underline_offset_auto;
    dst.underline_offset_px = src.underline_offset_px;
  }
  else if (n == "text-decoration-skip-ink") dst.deco_skip_ink = src.deco_skip_ink;
  else if (n == "letter-spacing") dst.letter_spacing = src.letter_spacing;
  else if (n == "word-spacing") dst.word_spacing = src.word_spacing;
  else if (n == "line-height") {
    dst.line_height = src.line_height;
    dst.line_height_px = src.line_height_px;
    dst.line_height_factor_set = src.line_height_factor_set;
    dst.line_height_factor = src.line_height_factor;
  }
  else if (n == "white-space") { dst.pre_space = src.pre_space; dst.pre_line = src.pre_line; dst.pre_wrap = src.pre_wrap; dst.nowrap = src.nowrap; }
  else if (n == "white-space-collapse") dst.pre_space = src.pre_space;
  else if (n == "text-wrap" || n == "text-wrap-mode" || n == "text-wrap-style") { dst.nowrap = src.nowrap; dst.text_wrap = src.text_wrap; }
  else if (n == "word-break" || n == "overflow-wrap") {
    dst.break_anywhere = src.break_anywhere;
    dst.word_break_all = src.word_break_all;
    dst.overflow_wrap_anywhere = src.overflow_wrap_anywhere;
  }
  else if (n == "font-size") { dst.font_size_px = src.font_size_px; dst.font_level = src.font_level; }
  else if (n == "font-weight") { dst.bold = src.bold; dst.font_weight = src.font_weight; }
  else if (n == "font-style") { dst.italic = src.italic; dst.font_style = src.font_style; }
  else if (n == "font-stretch") dst.font_stretch = src.font_stretch;
  else if (n == "font-variant-caps" || n == "font-variant") dst.small_caps = src.small_caps;
  else if (n == "font-family") dst.font_families = src.font_families;
  else if (n == "tab-size") dst.tab_size = src.tab_size;
  else if (n == "direction") dst.rtl = src.rtl;
  else if (n == "list-style-type") {
    dst.list_type = src.list_type;
    dst.list_style_name = src.list_style_name;
    dst.list_style_inline = src.list_style_inline;
    dst.list_none = src.list_none;
    dst.list_style_explicit = src.list_style_explicit;
  }
  else if (n == "list-style-position") dst.list_position_inside = src.list_position_inside;
  else if (n == "list-style-image") {
    dst.has_list_image = src.has_list_image;
    dst.list_image_url = src.list_image_url;
  }
  else if (n == "flex-direction") dst.flex_direction = src.flex_direction;
  else if (n == "flex-wrap") dst.flex_wrap = src.flex_wrap;
  else if (n == "justify-content") dst.justify_content = src.justify_content;
  else if (n == "align-items") dst.align_items = src.align_items;
  else if (n == "align-content") dst.align_content = src.align_content;
  else if (n == "align-self") dst.align_self = src.align_self;
  else if (n == "justify-self") dst.justify_self = src.justify_self;
  else if (n == "justify-items") dst.justify_items = src.justify_items;
  else if (n == "flex-grow") dst.flex_grow = src.flex_grow;
  else if (n == "flex-shrink") dst.flex_shrink = src.flex_shrink;
  else if (n == "flex-basis") { dst.flex_basis_auto = src.flex_basis_auto; dst.flex_basis = src.flex_basis; }
  else if (n == "order") dst.order = src.order;
  else if (n == "row-gap") dst.row_gap = src.row_gap;
  else if (n == "column-gap") { dst.column_gap = src.column_gap; dst.column_gap_explicit = src.column_gap_explicit; }
  else if (n == "column-count") dst.column_count = src.column_count;
  else if (n == "column-width") dst.column_width = src.column_width;
  else if (n == "column-span") dst.column_span_all = src.column_span_all;
  else if (n == "column-rule-width") dst.column_rule.width = src.column_rule.width;
  else if (n == "column-rule-style") dst.column_rule.style = src.column_rule.style;
  else if (n == "column-rule-color") { dst.column_rule.color = src.column_rule.color; dst.column_rule.current_color = src.column_rule.current_color; }
  else if (n == "grid-auto-columns") dst.grid_auto_columns = src.grid_auto_columns;
  else if (n == "grid-auto-rows") dst.grid_auto_rows = src.grid_auto_rows;
  else if (n == "grid-template-columns") dst.grid_columns = src.grid_columns;
  else if (n == "grid-template-rows") dst.grid_rows = src.grid_rows;
  else if (n == "grid-template-areas") dst.grid_areas = src.grid_areas;
  else if (n == "grid-auto-flow") dst.grid_auto_flow = src.grid_auto_flow;
  else if (n == "grid-column-start") dst.grid_column_start = src.grid_column_start;
  else if (n == "grid-column-end") dst.grid_column_end = src.grid_column_end;
  else if (n == "grid-row-start") dst.grid_row_start = src.grid_row_start;
  else if (n == "grid-row-end") dst.grid_row_end = src.grid_row_end;
  else if (n == "grid-area-name") dst.grid_area_name = src.grid_area_name;
  else if (n == "transform") dst.transform_functions = src.transform_functions;
  else if (n == "translate") {
    dst.has_translate_prop = src.has_translate_prop;
    dst.translate_prop = src.translate_prop;
  }
  else if (n == "rotate") {
    dst.has_rotate_prop = src.has_rotate_prop;
    dst.rotate_prop = src.rotate_prop;
  }
  else if (n == "scale") {
    dst.has_scale_prop = src.has_scale_prop;
    dst.scale_prop = src.scale_prop;
  }
  else if (n == "transform-origin") dst.transform_origin = src.transform_origin;
  else if (n == "offset-path") dst.offset_path = src.offset_path;
  else if (n == "offset-distance") dst.offset_distance = src.offset_distance;
  else if (n == "offset-rotate") dst.offset_rotate = src.offset_rotate;
  else if (n == "offset-anchor") dst.offset_anchor = src.offset_anchor;
  else if (n == "offset-position") dst.offset_position = src.offset_position;
  else if (n == "view-transition-name") dst.view_transition_name = src.view_transition_name;
  else if (n == "scroll-timeline-name") dst.scroll_timeline_name = src.scroll_timeline_name;
  else if (n == "scroll-timeline-axis") dst.scroll_timeline_axis = src.scroll_timeline_axis;
  else if (n == "view-timeline-name") dst.view_timeline_name = src.view_timeline_name;
  else if (n == "view-timeline-axis") dst.view_timeline_axis = src.view_timeline_axis;
  else if (n == "view-timeline-inset") dst.view_timeline_inset = src.view_timeline_inset;
  else if (n == "content") {
    dst.has_content = src.has_content;
    dst.content = src.content;
    dst.content_alt = src.content_alt;
    dst.content_items = src.content_items;
  }
  else if (n == "string-set") dst.string_set = src.string_set;
  else if (n == "quotes") dst.quotes = src.quotes;
  else if (n == "counter-reset") dst.counter_reset = src.counter_reset;
  else if (n == "counter-increment") dst.counter_increment = src.counter_increment;
  else if (n == "counter-set") dst.counter_set = src.counter_set;
  else if (n == "filter") { dst.dim = src.dim; dst.filters = src.filters; }
  else if (n == "backdrop-filter" || n == "-webkit-backdrop-filter") dst.backdrop_filters = src.backdrop_filters;
  else if (n == "mix-blend-mode") dst.mix_blend_mode = src.mix_blend_mode;
  else if (n == "isolation") dst.isolation_isolate = src.isolation_isolate;
  else if (n == "column-fill") dst.column_fill = src.column_fill;
  else if (n == "content-visibility") dst.content_visibility_hidden = src.content_visibility_hidden;
  else if (n == "contain") { dst.contain_paint = src.contain_paint; dst.contain_layout = src.contain_layout; }
  else if (n == "overflow-clip-margin") dst.overflow_clip_margin = src.overflow_clip_margin;
  else if (n == "zoom") dst.zoom_percent = src.zoom_percent;
  else if (n == "will-change") dst.will_change = src.will_change;
  else if (n == "writing-mode") dst.writing_mode = src.writing_mode;
  else if (n == "text-orientation") dst.text_orientation = src.text_orientation;
  else if (n == "unicode-bidi") dst.unicode_bidi = src.unicode_bidi;
  else if (n == "container-name") dst.container_names = src.container_names;
  else if (n == "container-type") dst.container_type = src.container_type;
}

bool parse_an_plus_b(std::string_view text, int& a, int& b) {
  std::string s;
  for (char c : text) {
    if (!is_ws(c)) s.push_back(ascii_lower(c));
  }
  a = 0;
  b = 0;
  if (s.empty()) return false;
  if (s == "odd") { a = 2; b = 1; return true; }
  if (s == "even") { a = 2; b = 0; return true; }
  size_t i = 0;
  int sign = 1;
  if (s[i] == '+' || s[i] == '-') {
    sign = s[i] == '-' ? -1 : 1;
    ++i;
  }
  if (i < s.size() && s[i] == 'n') {
    a = sign;
    ++i;
    if (i < s.size()) {
      int bsign = 1;
      if (s[i] == '+' || s[i] == '-') {
        bsign = s[i] == '-' ? -1 : 1;
        ++i;
      }
      if (i >= s.size()) return false;
      long long num = 0;
      bool anyd = false;
      while (i < s.size() && is_digit(s[i])) {
        anyd = true;
        num = num * 10 + (s[i] - '0');
        if (num > 1000000000LL) return false;
        ++i;
      }
      if (!anyd || i != s.size()) return false;
      b = static_cast<int>(bsign * num);
    }
    return true;
  }
  long long num = 0;
  size_t digits = 0;
  while (i < s.size() && is_digit(s[i])) {
    num = num * 10 + (s[i] - '0');
    if (num > 1000000000LL) return false;
    ++i;
    ++digits;
  }
  if (digits == 0) return false;
  if (i < s.size() && s[i] == 'n') {
    a = sign * static_cast<int>(num);
    ++i;
    if (i < s.size()) {
      int bsign = 1;
      if (s[i] == '+' || s[i] == '-') {
        bsign = s[i] == '-' ? -1 : 1;
        ++i;
      }
      if (i < s.size()) {
        long long bn = 0;
        while (i < s.size() && is_digit(s[i])) {
          bn = bn * 10 + (s[i] - '0');
          if (bn > 1000000000LL) return false;
          ++i;
        }
        if (i != s.size()) return false;
        b = static_cast<int>(bsign * bn);
      }
    }
    return true;
  }
  if (i != s.size()) return false;
  a = 0;
  b = sign * static_cast<int>(num);
  return true;
}

std::string_view strip_important(std::string_view value, bool& important) {
  important = false;
  std::string_view v = trim_sv(value);
  int paren = 0;
  char quote = 0;
  size_t bang = std::string_view::npos;
  for (size_t i = 0; i < v.size(); ++i) {
    const char c = v[i];
    if (quote != 0) {
      if (c == '\\') { ++i; continue; }
      if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '!' && paren == 0) bang = i;
  }
  if (bang == std::string_view::npos) return v;
  if (ieq(trim_sv(v.substr(bang + 1)), "important")) {
    important = true;
    return trim_sv(v.substr(0, bang));
  }
  return v;
}

bool parse_declaration(std::string_view segment, Declaration& out) {
  const std::string_view s = trim_sv(segment);
  if (s.empty()) return false;
  const size_t colon = find_top_colon(s);
  if (colon == std::string_view::npos) return false;
  std::string name = std::string(trim_sv(s.substr(0, colon)));
  if (name.empty()) return false;
  if (!is_custom_prop(name)) name = lower_str(name);
  std::string_view value = trim_sv(s.substr(colon + 1));
  bool important = false;
  value = strip_important(value, important);
  out.name = std::move(name);
  out.value = std::string(value);
  out.important = important;
  if (out.value.empty() && !is_custom_prop(out.name)) return false;
  return true;
}

std::vector<Declaration> parse_declaration_list(std::string_view text) {
  std::vector<Declaration> out;
  const std::string clean = strip_css_comments(text);
  for (const std::string_view seg : split_top_level(clean, ';')) {
    Declaration d;
    if (parse_declaration(seg, d)) out.push_back(std::move(d));
  }
  return out;
}

bool substitute_vars(std::string_view value, const std::function<bool(std::string_view, std::string&)>& resolve,
                     std::string& out) {
  out.clear();
  size_t i = 0;
  while (i < value.size()) {
    const char c = value[i];
    if (c == '"' || c == '\'') {
      const char q = c;
      out.push_back(c);
      ++i;
      while (i < value.size()) {
        const char d = value[i++];
        out.push_back(d);
        if (d == '\\' && i < value.size()) {
          out.push_back(value[i++]);
          continue;
        }
        if (d == q) break;
      }
      continue;
    }
    const bool maybe_var = (c == 'v' || c == 'V') && i + 3 < value.size() && ascii_lower(value[i + 1]) == 'a' &&
                           ascii_lower(value[i + 2]) == 'r' && value[i + 3] == '(' &&
                           (i == 0 || !(is_ident_char(value[i - 1]) && value[i - 1] != ')'));
    if (!maybe_var) {
      out.push_back(c);
      ++i;
      continue;
    }
    // Find the matching ')'.
    size_t j = i + 4;
    int depth = 1;
    char quote = 0;
    while (j < value.size() && depth > 0) {
      const char d = value[j];
      if (quote != 0) {
        if (d == '\\') ++j;
        else if (d == quote) quote = 0;
      } else if (d == '"' || d == '\'') {
        quote = d;
      } else if (d == '(') {
        ++depth;
      } else if (d == ')') {
        --depth;
        if (depth == 0) break;
      }
      ++j;
    }
    if (depth != 0) return false;
    const std::string_view inner = value.substr(i + 4, j - i - 4);
    // Split at the first top-level comma.
    size_t comma = std::string_view::npos;
    int pdepth = 0;
    char qc = 0;
    for (size_t k = 0; k < inner.size(); ++k) {
      const char d = inner[k];
      if (qc != 0) {
        if (d == '\\') ++k;
        else if (d == qc) qc = 0;
        continue;
      }
      if (d == '"' || d == '\'') qc = d;
      else if (d == '(') ++pdepth;
      else if (d == ')' && pdepth > 0) --pdepth;
      else if (d == ',' && pdepth == 0) {
        comma = k;
        break;
      }
    }
    const std::string_view name = trim_sv(comma == std::string_view::npos ? inner : inner.substr(0, comma));
    if (!is_custom_prop(name)) return false;
    std::string repl;
    bool ok = resolve(name, repl);
    if (!ok) {
      if (comma != std::string_view::npos) {
        const std::string_view fb = trim_sv(inner.substr(comma + 1));
        if (!substitute_vars(fb, resolve, repl)) return false;
        ok = true;
      }
    }
    if (!ok) return false;
    out.append(repl);
    i = j + 1;
  }
  return true;
}

bool expand_vars(std::string_view value, const ComputedStyle::CustomProps& props, std::string& out) {
  auto resolver = [&props](std::string_view name, std::string& repl) -> bool {
    const std::string* v = props.get(name);
    if (v == nullptr) return false;
    repl = *v;
    return true;
  };
  return substitute_vars(value, resolver, out);
}

bool apply_longhand_or_keyword(ComputedStyle& st, std::string_view name, std::string_view value, const PropEnv& env,
                               const ComputedStyle& base, const ComputedStyle* parent) {
  std::string nbuf;
  const std::string_view l = normalize_property_sv(name, nbuf);
  const int kw = wide_keyword(value);
  if (kw != 0) {
    const ComputedStyle* src = nullptr;
    if (kw == 1) src = parent;
    else if (kw == 3) src = (is_inherited(l) && parent != nullptr) ? parent : nullptr;
    else if (kw == 4 || kw == 5) src = &base;
    if (src != nullptr) {
      copy_property(st, *src, l);
    } else {
      ComputedStyle fresh;
      copy_property(st, fresh, l);
    }
    return true;
  }
  return apply_longhand(st, l, value, env);
}

void apply_all(ComputedStyle& st, int keyword, const ComputedStyle& base, const ComputedStyle* parent) {
  static const char* const kAll[] = {
      "display", "visibility", "opacity", "color", "background-color", "background-image", "background-position",
      "background-size", "background-repeat", "background-attachment", "background-clip", "background-origin",
      "background-blend-mode", "width", "height", "min-width", "min-height",
      "max-width", "max-height", "box-sizing", "aspect-ratio", "object-fit", "object-position", "margin-top", "margin-right", "margin-bottom",
      "margin-left", "padding-top", "padding-right", "padding-bottom", "padding-left", "border-top-width",
      "border-top-style", "border-top-color", "border-right-width", "border-right-style", "border-right-color",
      "border-bottom-width", "border-bottom-style", "border-bottom-color", "border-left-width", "border-left-style",
      "border-left-color", "outline-width", "outline-style", "outline-color", "outline-offset",
      "border-top-left-radius", "border-top-right-radius", "border-bottom-right-radius", "border-bottom-left-radius", "border-collapse",
      "border-spacing", "caption-side", "table-layout", "empty-cells", "vertical-align", "overflow-x", "overflow-y",
      "text-overflow", "line-clamp", "clip-path", "clip", "clip-rule", "mask", "mask-image", "mask-position",
      "mask-size", "mask-repeat", "mask-mode", "mask-composite", "mask-origin", "mask-clip", "text-align", "text-align-last", "text-justify", "text-indent", "text-transform", "text-decoration-line", "text-decoration-color", "text-decoration-style", "text-decoration-thickness", "text-underline-offset", "text-decoration-skip-ink", "letter-spacing",
      "word-spacing", "line-height", "white-space", "text-wrap", "text-wrap-mode", "text-wrap-style", "word-break", "overflow-wrap", "hyphens", "font-size",
      "font-weight", "font-style", "font-stretch", "font-variant-caps", "font-family", "tab-size", "direction", "list-style-type",
      "list-style-position", "list-style-image", "flex-direction", "flex-wrap", "justify-content", "align-items",
      "align-content", "align-self", "justify-self", "justify-items", "flex-grow", "flex-shrink", "flex-basis",
      "order", "row-gap", "column-gap", "column-count", "column-width", "column-span", "column-rule-width",
      "column-rule-style", "column-rule-color", "grid-template-columns", "grid-template-rows", "grid-template-areas",
      "grid-auto-flow", "grid-auto-columns", "grid-auto-rows", "grid-column-start", "grid-column-end",
      "grid-row-start", "grid-row-end", "transform", "translate", "rotate", "scale", "transform-origin",
      "offset-path", "offset-distance", "offset-rotate", "offset-anchor", "offset-position", "view-transition-name",
      "scroll-timeline-name", "scroll-timeline-axis", "view-timeline-name", "view-timeline-axis", "view-timeline-inset",
      "scroll-snap-type", "scroll-snap-align", "scroll-snap-stop", "overscroll-behavior-x", "overscroll-behavior-y",
      "scrollbar-width", "scrollbar-color", "scrollbar-gutter", "scroll-behavior",
      "scroll-padding-top", "scroll-padding-right", "scroll-padding-bottom", "scroll-padding-left",
      "scroll-margin-top", "scroll-margin-right", "scroll-margin-bottom", "scroll-margin-left",
      "content", "string-set", "quotes", "counter-reset", "counter-increment",
      "counter-set", "filter", "backdrop-filter", "mix-blend-mode", "isolation", "box-shadow", "text-shadow", "column-fill",
      "content-visibility", "contain", "overflow-clip-margin", "zoom", "will-change", "writing-mode", "text-orientation",
      "unicode-bidi", "animation-name", "animation-duration", "animation-timing-function",
      "animation-delay", "animation-iteration-count", "animation-direction", "animation-fill-mode",
      "animation-play-state", "animation-timeline", "animation-range-start", "animation-range-end",
      "transition-property", "transition-duration", "transition-timing-function", "transition-delay",
      "transition-behavior",
  };
  for (const char* p : kAll) {
    const ComputedStyle* src = nullptr;
    if (keyword == 1) src = parent;
    else if (keyword == 3) src = (is_inherited(p) && parent != nullptr) ? parent : nullptr;
    else if (keyword == 4 || keyword == 5) src = &base;
    if (src != nullptr) copy_property(st, *src, p);
    else {
      ComputedStyle fresh;
      copy_property(st, fresh, p);
    }
  }
}

namespace {

enum class AttrValueType : uint8_t {
  String,
  Url,
  Color,
  Length,
  LengthPercentage,
  Percentage,
  Number,
  Integer,
  Angle,
  Time,
  Frequency,
  Resolution,
};

struct ParsedAttrCall {
  std::string name;
  AttrValueType type = AttrValueType::String;
  bool has_fallback = false;
  std::string fallback;
};

bool starts_with_ieq(std::string_view s, std::string_view prefix) {
  if (s.size() < prefix.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(s[i]) != ascii_lower(prefix[i])) return false;
  }
  return true;
}

bool looks_like_math_function(std::string_view t) {
  return starts_with_ieq(t, "calc(") || starts_with_ieq(t, "min(") || starts_with_ieq(t, "max(") ||
         starts_with_ieq(t, "clamp(") || starts_with_ieq(t, "abs(");
}

bool find_matching_paren(std::string_view s, size_t open_paren, size_t& close_paren) {
  int depth = 1;
  char quote = 0;
  for (size_t i = open_paren + 1; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') {
        if (i + 1 < s.size()) ++i;
      } else if (c == quote) {
        quote = 0;
      }
      continue;
    }
    if (c == '"' || c == '\'') {
      quote = c;
    } else if (c == '(') {
      ++depth;
    } else if (c == ')') {
      --depth;
      if (depth == 0) {
        close_paren = i;
        return true;
      }
    }
  }
  return false;
}

bool find_top_level_comma(std::string_view s, size_t& pos) {
  int paren = 0;
  int bracket = 0;
  int brace = 0;
  char quote = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') {
        if (i + 1 < s.size()) ++i;
      } else if (c == quote) {
        quote = 0;
      }
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == '[') ++bracket;
    else if (c == ']' && bracket > 0) --bracket;
    else if (c == '{') ++brace;
    else if (c == '}' && brace > 0) --brace;
    else if (c == ',' && paren == 0 && bracket == 0 && brace == 0) {
      pos = i;
      return true;
    }
  }
  return false;
}

bool normalize_attr_type(std::string_view raw, AttrValueType& out) {
  std::string norm;
  norm.reserve(raw.size());
  for (char c : raw) {
    if (!is_ws(c)) norm.push_back(ascii_lower(c));
  }
  if (norm.size() >= 2 && norm.front() == '<' && norm.back() == '>') {
    norm = norm.substr(1, norm.size() - 2);
  }
  if (norm == "string") out = AttrValueType::String;
  else if (norm == "url") out = AttrValueType::Url;
  else if (norm == "color") out = AttrValueType::Color;
  else if (norm == "length") out = AttrValueType::Length;
  else if (norm == "length-percentage") out = AttrValueType::LengthPercentage;
  else if (norm == "percentage") out = AttrValueType::Percentage;
  else if (norm == "number") out = AttrValueType::Number;
  else if (norm == "integer") out = AttrValueType::Integer;
  else if (norm == "angle") out = AttrValueType::Angle;
  else if (norm == "time") out = AttrValueType::Time;
  else if (norm == "frequency") out = AttrValueType::Frequency;
  else if (norm == "resolution") out = AttrValueType::Resolution;
  else return false;
  return true;
}

bool parse_attr_type_syntax(std::string_view raw, AttrValueType& out) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  const auto alts = split_top_level(t, '|');
  if (alts.size() == 1) return normalize_attr_type(t, out);
  bool has_length = false;
  bool has_percentage = false;
  bool has_length_percentage = false;
  bool has_number = false;
  bool has_integer = false;
  for (std::string_view alt : alts) {
    AttrValueType at = AttrValueType::String;
    if (!normalize_attr_type(trim_sv(alt), at)) return false;
    if (at == AttrValueType::Length) has_length = true;
    else if (at == AttrValueType::Percentage) has_percentage = true;
    else if (at == AttrValueType::LengthPercentage) has_length_percentage = true;
    else if (at == AttrValueType::Number) has_number = true;
    else if (at == AttrValueType::Integer) has_integer = true;
    else return false;  // other types cannot be narrowed as unions
  }
  const bool length_family = has_length || has_percentage || has_length_percentage;
  const bool number_family = has_number || has_integer;
  if (length_family && number_family) return false;
  if (!length_family && !number_family) return false;
  if (length_family) {
    // <length> | <percentage>, <length> | <length-percentage>, etc. narrow to
    // a length-percentage when more than one dimension kind can match.
    if (has_percentage || has_length_percentage) {
      out = AttrValueType::LengthPercentage;
    } else {
      out = AttrValueType::Length;
    }
    return true;
  }
  out = AttrValueType::Number;
  return true;
}

bool parse_general_attr_call(std::string_view spec, ParsedAttrCall& out) {
  out = ParsedAttrCall{};
  const size_t n = spec.size();
  size_t i = 0;
  while (i < n && is_ws(spec[i])) ++i;
  if (!read_css_ident(spec, i, out.name) || out.name.empty()) return false;
  while (i < n && is_ws(spec[i])) ++i;
  if (i < n) {
    const size_t save = i;
    std::string kw;
    if (read_css_ident(spec, i, kw) && ieq(kw, "type") && i < n && spec[i] == '(') {
      size_t close = 0;
      if (!find_matching_paren(spec, i, close)) return false;
      const std::string_view inner = spec.substr(i + 1, close - i - 1);
      std::string_view syntax = inner;
      size_t inner_comma = 0;
      if (find_top_level_comma(inner, inner_comma)) {
        syntax = inner.substr(0, inner_comma);
        out.has_fallback = true;
        out.fallback = std::string(trim_sv(inner.substr(inner_comma + 1)));
      }
      if (!parse_attr_type_syntax(syntax, out.type)) return false;
      i = close + 1;
      while (i < n && is_ws(spec[i])) ++i;
    } else {
      i = save;
    }
    if (i < n) {
      if (spec[i] != ',') return false;
      ++i;
      out.has_fallback = true;
      out.fallback = std::string(trim_sv(spec.substr(i)));
      i = n;
    }
  }
  return true;
}

const std::string* find_attr_for_value(const Node* el, std::string_view name) {
  if (el == nullptr || el->type != NodeType::Element) return nullptr;
  if (el->ns == Namespace::Html) {
    for (const Attr& a : el->attrs) {
      if (ieq(a.name, name)) return &a.value;
    }
    return nullptr;
  }
  return el->attr(name);
}

bool parse_strict_integer_value(std::string_view raw, std::string& out) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  size_t i = 0;
  bool negative = false;
  if (t[i] == '+' || t[i] == '-') {
    negative = t[i] == '-';
    ++i;
  }
  if (i >= t.size()) return false;
  constexpr long long kMax = std::numeric_limits<long long>::max();
  long long value = 0;
  bool any = false;
  for (; i < t.size(); ++i) {
    if (!is_digit(t[i])) return false;
    const int digit = t[i] - '0';
    if (value > (kMax - digit) / 10) value = kMax;
    else value = value * 10 + digit;
    any = true;
  }
  if (!any) return false;
  if (negative) out = std::to_string(value == kMax ? std::numeric_limits<long long>::min() : -value);
  else out = std::to_string(value);
  return true;
}

bool format_attr_number_value(std::string_view raw, std::string& out) {
  double d = 0.0;
  if (!parse_css_number(trim_sv(raw), d)) return false;
  if (d == 0.0) d = 0.0;
  char buf[64];
  std::snprintf(buf, sizeof(buf), "%.12g", d);
  out = buf;
  return true;
}

bool split_number_unit(std::string_view raw, double& num, std::string& unit) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  size_t i = 0;
  if (t[i] == '+' || t[i] == '-') ++i;
  bool any_digit = false;
  while (i < t.size() && is_digit(t[i])) {
    any_digit = true;
    ++i;
  }
  if (i < t.size() && t[i] == '.') {
    ++i;
    while (i < t.size() && is_digit(t[i])) {
      any_digit = true;
      ++i;
    }
  }
  if (!any_digit) return false;
  if (i < t.size() && (t[i] == 'e' || t[i] == 'E')) {
    const size_t exp_pos = i;
    ++i;
    if (i < t.size() && (t[i] == '+' || t[i] == '-')) ++i;
    bool any_exp = false;
    while (i < t.size() && is_digit(t[i])) {
      any_exp = true;
      ++i;
    }
    if (!any_exp) i = exp_pos;
  }
  double parsed = 0.0;
  if (!parse_css_number(t.substr(0, i), parsed)) return false;
  num = parsed;
  const std::string_view suffix = t.substr(i);
  if (suffix.empty()) {
    unit.clear();
    return true;
  }
  for (char c : suffix) {
    if (is_ws(c)) return false;
    const unsigned char u = static_cast<unsigned char>(c);
    if (!((u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z'))) return false;
  }
  unit = lower_str(suffix);
  return true;
}

bool valid_attr_length(std::string_view raw, bool allow_percent) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  if (!allow_percent && t.find('%') != std::string_view::npos) return false;
  return eval_length_px(t, 16.0, 100.0, 640, 384, 16.0, 640, 384).has_value();
}

bool valid_attr_angle(std::string_view raw) {
  const std::string_view t = trim_sv(raw);
  if (t.empty()) return false;
  double num = 0.0;
  std::string unit;
  if (split_number_unit(t, num, unit)) {
    if (unit.empty()) return num == 0.0;
    return unit == "deg" || unit == "rad" || unit == "grad" || unit == "turn";
  }
  if (looks_like_math_function(t)) {
    const std::string lo = lower_str(t);
    return lo.find("deg") != std::string::npos || lo.find("rad") != std::string::npos ||
           lo.find("grad") != std::string::npos || lo.find("turn") != std::string::npos;
  }
  return false;
}

bool valid_attr_frequency(std::string_view raw) {
  const std::string_view t = trim_sv(raw);
  double num = 0.0;
  std::string unit;
  if (split_number_unit(t, num, unit)) return unit == "hz" || unit == "khz";
  if (looks_like_math_function(t)) {
    const std::string lo = lower_str(t);
    return lo.find("hz") != std::string::npos;
  }
  return false;
}

bool valid_attr_resolution(std::string_view raw) {
  const std::string_view t = trim_sv(raw);
  double num = 0.0;
  std::string unit;
  if (split_number_unit(t, num, unit)) {
    return unit == "dpi" || unit == "dpcm" || unit == "dppx" || unit == "x";
  }
  if (looks_like_math_function(t)) {
    const std::string lo = lower_str(t);
    return lo.find("dpi") != std::string::npos || lo.find("dpcm") != std::string::npos ||
           lo.find("dppx") != std::string::npos;
  }
  return false;
}

bool valid_attr_time(std::string_view raw) {
  const std::string_view t = trim_sv(raw);
  double seconds = 0.0;
  if (parse_css_time_s(t, seconds)) return true;
  if (looks_like_math_function(t)) {
    const std::string lo = lower_str(t);
    return lo.find("ms") != std::string::npos || lo.find('s') != std::string::npos;
  }
  return false;
}

std::string css_quote_string(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 2);
  out.push_back('"');
  for (char ch : s) {
    const unsigned char u = static_cast<unsigned char>(ch);
    if (ch == '"' || ch == '\\') {
      out.push_back('\\');
      out.push_back(ch);
    } else if (u == '\n') {
      out += "\\a ";
    } else if (u == '\r') {
      out += "\\d ";
    } else if (u == '\f') {
      out += "\\c ";
    } else if (u == 0) {
      out += "\\0 ";
    } else {
      out.push_back(ch);
    }
  }
  out.push_back('"');
  return out;
}

bool decode_attr_url_value(std::string_view raw, std::string& out_url) {
  std::string_view raw_trim = trim_sv(raw);
  if (raw_trim.empty()) return false;
  std::string_view inner = raw_trim;
  if (raw_trim.size() >= 5 && ieq(raw_trim.substr(0, 4), "url(") && raw_trim.back() == ')') {
    inner = trim_sv(raw_trim.substr(4, raw_trim.size() - 5));
    if (inner.empty()) return false;
    if (inner.front() == '"' || inner.front() == '\'') {
      std::string decoded;
      if (!parse_css_symbol_token(inner, false, decoded)) return false;
      out_url = std::move(decoded);
    } else {
      for (char ch : inner) {
        const unsigned char u = static_cast<unsigned char>(ch);
        if (is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' || u < 0x20) return false;
      }
      out_url = std::string(inner);
    }
  } else {
    for (char ch : raw_trim) {
      const unsigned char u = static_cast<unsigned char>(ch);
      if (is_ws(ch) || ch == '"' || ch == '\'' || ch == '(' || ch == ')' || u < 0x20) return false;
    }
    out_url = std::string(raw_trim);
  }
  if (out_url.empty()) return false;
  static const net::Url kDummy = [] {
    auto parsed = net::parse_url("http://example.invalid/");
    return parsed ? *parsed : net::Url{};
  }();
  if (!kDummy.valid()) return false;
  return net::parse_url(out_url, &kDummy).has_value();
}

bool convert_attr_value(AttrValueType type, std::string_view raw, const PropEnv& env, std::string& out) {
  switch (type) {
    case AttrValueType::String:
      out = css_quote_string(raw);
      return true;
    case AttrValueType::Url: {
      std::string url;
      if (!decode_attr_url_value(raw, url)) return false;
      out = "url(" + css_quote_string(url) + ")";
      return true;
    }
    case AttrValueType::Color: {
      const std::string_view t = trim_sv(raw);
      if (t.empty()) return false;
      if (!resolve_color(t, env, term::Color{0})) return false;
      out.assign(t);
      return true;
    }
    case AttrValueType::Length:
      if (!valid_attr_length(raw, false)) return false;
      out.assign(trim_sv(raw));
      return true;
    case AttrValueType::LengthPercentage:
      if (!valid_attr_length(raw, true)) return false;
      out.assign(trim_sv(raw));
      return true;
    case AttrValueType::Percentage: {
      const std::string_view t = trim_sv(raw);
      if (t.find('%') == std::string_view::npos || !valid_attr_length(t, true)) return false;
      out.assign(t);
      return true;
    }
    case AttrValueType::Number:
      return format_attr_number_value(raw, out);
    case AttrValueType::Integer:
      return parse_strict_integer_value(raw, out);
    case AttrValueType::Angle:
      if (!valid_attr_angle(raw)) return false;
      out.assign(trim_sv(raw));
      return true;
    case AttrValueType::Time:
      if (!valid_attr_time(raw)) return false;
      out.assign(trim_sv(raw));
      return true;
    case AttrValueType::Frequency:
      if (!valid_attr_frequency(raw)) return false;
      out.assign(trim_sv(raw));
      return true;
    case AttrValueType::Resolution:
      if (!valid_attr_resolution(raw)) return false;
      out.assign(trim_sv(raw));
      return true;
  }
  return false;
}

bool substitute_attr_env_impl(std::string_view value, const PropEnv& env, std::string& out, int depth,
                              bool allow_attr);

bool resolve_env_call(std::string_view inside, const PropEnv& env, std::string& repl, int depth,
                      bool allow_attr) {
  const auto args = split_top_level(inside, ',');
  if (args.empty()) return false;
  const std::string_view first = trim_sv(args[0]);
  size_t sp = 0;
  while (sp < first.size() && !is_ws(first[sp])) ++sp;
  const std::string name = lower_str(first.substr(0, sp));
  const std::string_view extra = trim_sv(first.substr(sp));
  bool known = false;
  if (name == "safe-area-inset-top" || name == "safe-area-inset-right" || name == "safe-area-inset-bottom" ||
      name == "safe-area-inset-left" || name == "keyboard-inset-top" || name == "keyboard-inset-right" ||
      name == "keyboard-inset-bottom" || name == "keyboard-inset-left" || name == "keyboard-inset-width" ||
      name == "keyboard-inset-height") {
    if (args.size() == 1) {
      repl = "0";
      known = true;
    } else {
      const std::string_view fb = trim_sv(args.back());
      if (fb == "0" || eval_length_px(fb, 16.0, 0.0, env.viewport_w_px, env.viewport_h_px,
                                      static_cast<double>(env.root_font_px), env.container_w_px,
                                      env.container_h_px).has_value()) {
        repl = "0";
        known = true;
      }
    }
  } else if (name == "viewport-segment-width" || name == "viewport-segment-height" ||
             name == "viewport-segment-left" || name == "viewport-segment-right" ||
             name == "viewport-segment-top" || name == "viewport-segment-bottom") {
    if (extra == "0 0") {
      if (name == "viewport-segment-width") repl = std::to_string(std::max(0, env.viewport_w_px)) + "px";
      else if (name == "viewport-segment-height") repl = std::to_string(std::max(0, env.viewport_h_px)) + "px";
      else repl = "0";
      known = true;
    }
  } else if (name == "titlebar-area-x" || name == "titlebar-area-y") {
    repl = "0";
    known = true;
  } else if (name == "titlebar-area-width") {
    repl = std::to_string(std::max(0, env.viewport_w_px)) + "px";
    known = true;
  } else if (name == "titlebar-area-height") {
    repl = std::to_string(std::max(0, env.viewport_h_px)) + "px";
    known = true;
  }
  if (known) return true;
  if (args.size() > 1) {
    const std::string_view fb = trim_sv(args.back());
    return substitute_attr_env_impl(fb, env, repl, depth + 1, allow_attr);
  }
  repl = "0";
  return true;
}

size_t find_top_level_colon(std::string_view s) {
  int paren = 0;
  char quote = 0;
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (quote != 0) {
      if (c == '\\') ++i;
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (c == '(') ++paren;
    else if (c == ')' && paren > 0) --paren;
    else if (c == ':' && paren == 0) return i;
  }
  return std::string_view::npos;
}

bool eval_if_condition(std::string_view raw, const PropEnv& env, int depth = 0) {
  if (depth > 16) return false;
  std::string_view cond = trim_sv(raw);
  if (cond.empty()) return false;
  const std::string lo = lower_str(cond);
  if (lo == "else") return true;
  if (lo.rfind("not ", 0) == 0) return !eval_if_condition(cond.substr(4), env, depth + 1);
  MediaContext media;
  media.viewport_w_px = env.viewport_w_px;
  media.viewport_h_px = env.viewport_h_px;
  media.prefers_dark = env.prefers_dark;
  if (cond.back() == ')' && lo.rfind("media(", 0) == 0) {
    const std::string_view inner = trim_sv(cond.substr(6, cond.size() - 7));
    std::string q(inner);
    if (!inner.empty() && inner.front() != '(' && !ieq(trim_sv(inner.substr(0, std::min<size_t>(3, inner.size()))), "not")) {
      if (inner.find(':') != std::string_view::npos) q = "(" + q + ")";
    }
    return media_query_matches(q, media);
  }
  if (cond.back() == ')' && lo.rfind("supports(", 0) == 0) {
    const std::string_view inner = trim_sv(cond.substr(9, cond.size() - 10));
    std::string q(inner);
    if (!inner.empty() && inner.front() != '(' && inner.size() < 8) q = "(" + q + ")";
    else if (!inner.empty() && inner.front() != '(' && inner.find(':') != std::string_view::npos) q = "(" + q + ")";
    return supports_condition_matches(q, media);
  }
  if (cond.back() == ')' && lo.rfind("style(", 0) == 0) {
    const std::string_view inner = trim_sv(cond.substr(6, cond.size() - 7));
    const size_t colon = find_top_level_colon(inner);
    const std::string_view name = trim_sv(colon == std::string_view::npos ? inner : inner.substr(0, colon));
    if (name.size() < 3 || name[0] != '-' || name[1] != '-' || env.custom_props == nullptr) return false;
    const std::string* prop_val = env.custom_props->get(name);
    if (prop_val == nullptr) return false;
    if (colon == std::string_view::npos) return true;
    const std::string_view want = trim_sv(inner.substr(colon + 1));
    return trim_sv(*prop_val) == want;
  }
  return false;
}

bool resolve_if_call(std::string_view inside, const PropEnv& env, std::string& repl, int depth, bool allow_attr) {
  for (const std::string_view raw_branch : split_top_level(inside, ';')) {
    const std::string_view branch = trim_sv(raw_branch);
    if (branch.empty()) continue;
    const size_t colon = find_top_level_colon(branch);
    if (colon == std::string_view::npos) return false;
    const std::string_view cond = trim_sv(branch.substr(0, colon));
    if (!eval_if_condition(cond, env)) continue;
    const std::string_view value = trim_sv(branch.substr(colon + 1));
    if (value.empty()) return false;
    std::string chosen;
    if (!substitute_attr_env_impl(value, env, chosen, depth + 1, allow_attr)) return false;
    if (trim_sv(chosen).empty()) return false;
    repl = std::move(chosen);
    return true;
  }
  return false;
}

bool resolve_attr_call(std::string_view inside, const PropEnv& env, std::string& repl, int depth,
                       bool allow_attr) {
  ParsedAttrCall call;
  if (!parse_general_attr_call(inside, call)) return false;
  const std::string* attr_value = find_attr_for_value(env.element, call.name);
  std::string converted;
  bool ok = false;
  if (attr_value != nullptr) ok = convert_attr_value(call.type, *attr_value, env, converted);
  if (!ok) {
    if (!call.has_fallback) return false;
    if (!substitute_attr_env_impl(call.fallback, env, converted, depth + 1, allow_attr)) return false;
  }
  repl = std::move(converted);
  return true;
}

bool substitute_attr_env_impl(std::string_view value, const PropEnv& env, std::string& out, int depth,
                              bool allow_attr) {
  if (depth > 8) return false;
  std::string result;
  result.reserve(value.size());
  size_t i = 0;
  while (i < value.size()) {
    const char c = value[i];
    if (c == '"' || c == '\'') {
      size_t j = i + 1;
      while (j < value.size()) {
        const char d = value[j++];
        if (d == '\\') {
          if (j < value.size()) ++j;
          continue;
        }
        if (d == c) break;
      }
      result.append(value.substr(i, j - i));
      i = j;
      continue;
    }
    const bool boundary = i == 0 || !is_ident_char(value[i - 1]);
    if (allow_attr && boundary && i + 5 <= value.size() && ieq(value.substr(i, 5), "attr(")) {
      size_t close = 0;
      if (!find_matching_paren(value, i + 4, close)) return false;
      const std::string_view inside = value.substr(i + 5, close - i - 5);
      std::string repl;
      if (!resolve_attr_call(inside, env, repl, depth, allow_attr)) return false;
      result += repl;
      i = close + 1;
      continue;
    }
    if (boundary && i + 4 <= value.size() && ieq(value.substr(i, 4), "env(")) {
      size_t close = 0;
      if (!find_matching_paren(value, i + 3, close)) return false;
      const std::string_view inside = value.substr(i + 4, close - i - 4);
      std::string repl;
      if (!resolve_env_call(inside, env, repl, depth, allow_attr)) return false;
      result += repl;
      i = close + 1;
      continue;
    }
    if (boundary && i + 3 <= value.size() && ieq(value.substr(i, 3), "if(")) {
      size_t close = 0;
      if (!find_matching_paren(value, i + 2, close)) return false;
      const std::string_view inside = value.substr(i + 3, close - i - 3);
      std::string repl;
      if (!resolve_if_call(inside, env, repl, depth, allow_attr)) return false;
      result += repl;
      i = close + 1;
      continue;
    }
    result.push_back(c);
    ++i;
  }
  out = std::move(result);
  return true;
}

bool has_attr_env_function(std::string_view value) {
  const size_t n = value.size();
  if (n < 3) return false;
  for (size_t i = 0; i + 3 <= n; ++i) {
    if (i > 0 && is_ident_char(value[i - 1])) continue;
    const char c = value[i] | 0x20;
    if (c == 'a') {
      if (i + 5 <= n && ieq(value.substr(i, 5), "attr(")) return true;
    } else if (c == 'e') {
      if (i + 4 <= n && ieq(value.substr(i, 4), "env(")) return true;
    } else if (c == 'i') {
      if (i + 3 <= n && ieq(value.substr(i, 3), "if(")) return true;
    }
  }
  return false;
}

}  // namespace

bool substitute_attr_env(std::string_view value, const PropEnv& env, std::string& out, bool allow_attr) {
  return substitute_attr_env_impl(value, env, out, 0, allow_attr);
}

bool apply_declaration(ComputedStyle& st, std::string_view raw_name, std::string_view value, const PropEnv& env,
                       const ComputedStyle& base, const ComputedStyle* parent,
                       const ComputedStyle::CustomProps* custom) {
  std::string nbuf;
  std::string_view name = trim_sv(raw_name);
  if (name.empty()) return false;
  if (is_custom_prop(name)) return false;
  name = lower_sv(name, nbuf);
  std::string_view val = trim_sv(value);
  std::string resolved_storage;
  const bool allow_attr = name != "content" && name != "string-set";
  if (has_attr_env_function(val)) {
    if (!substitute_attr_env(val, env, resolved_storage, allow_attr)) return false;
    val = trim_sv(resolved_storage);
    if (val.empty()) return false;
  }
  // var() substitution: an invalid substitution makes the declaration behave as unset.
  if (val.find("var(") != std::string_view::npos || val.find("VAR(") != std::string_view::npos) {
    static const ComputedStyle::CustomProps kEmptyCustom;
    const bool ok = expand_vars(val, custom != nullptr ? *custom : kEmptyCustom, resolved_storage);
    if (!ok) {
      apply_declaration(st, name, "unset", env, base, parent, nullptr);
      return true;
    }
    val = trim_sv(resolved_storage);
    if (val.empty()) {
      apply_declaration(st, name, "unset", env, base, parent, nullptr);
      return true;
    }
    if (has_attr_env_function(val)) {
      if (!substitute_attr_env(val, env, resolved_storage, allow_attr)) return false;
      val = trim_sv(resolved_storage);
      if (val.empty()) return false;
    }
  }
  const int kw = wide_keyword(val);
  if (name == "all") {
    if (kw == 0) return false;
    apply_all(st, kw, base, parent);
    return true;
  }
  std::vector<std::pair<std::string, std::string>> parts;
  if (expand_shorthand(name, val, env, st, parts)) {
    for (const auto& part : parts) {
      apply_longhand_or_keyword(st, part.first, part.second, env, base, parent);
    }
    return true;
  }
  return apply_longhand_or_keyword(st, name, val, env, base, parent);
}

}  // namespace btui::html::detail
