#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/style.hpp"

namespace btui::html::detail {

// Environment for resolving property values relative to one element.
struct PropEnv {
  const Node* element = nullptr;
  const ComputedStyle* parent = nullptr;
  int percent_cols = 80;
  int percent_rows = 24;
  bool prefers_dark = false;
  int viewport_w_px = 640;
  int viewport_h_px = 384;
  int container_w_px = 640;
  int container_h_px = 384;
  int root_font_px = 16;
  const ComputedStyle::CustomProps* custom_props = nullptr;
};

// ---------------------------------------------------------------- utilities

bool is_ws(char c);
bool is_digit(char c);
char ascii_lower(char c);
std::string lower_str(std::string_view s);
bool ieq(std::string_view a, std::string_view b);
std::string_view trim_sv(std::string_view s);
std::string strip_css_comments(std::string_view css);
// Splits s at every top-level occurrence of sep (outside (), [], strings).
std::vector<std::string_view> split_top_level(std::string_view s, char sep);
// Splits s at top-level whitespace, keeping parenthesised groups together.
std::vector<std::string_view> split_top_level_ws(std::string_view s);
void append_utf8_cp(std::string& out, char32_t cp);
// Parses one <string> token (or a <custom-ident> when allow_ident is true),
// decoding CSS escapes; returns false for trailing tokens.
bool parse_css_symbol_token(std::string_view tok, bool allow_ident, std::string& out);
// Parses one counter-style <symbol>: a string (or custom-ident when allowed) or
// a url(...) image. Returns false for malformed values.
bool parse_css_counter_symbol(std::string_view tok, bool allow_ident, CounterSymbol& out);
bool read_css_ident(std::string_view s, size_t& i, std::string& out);
bool is_ident_char(char c);
// Parses a CSS list-style-image value: none or url(...) (quoted/unquoted,
// surrounding whitespace, case-insensitive none/url). Sets is_none or url.
bool parse_css_url_or_none(std::string_view value, bool& is_none, std::string& url);
// Parses a linear/radial/conic gradient (including repeating variants).
// Returns false for invalid syntax without modifying out.
bool parse_gradient(std::string_view text, const PropEnv& env, const ComputedStyle& st, Gradient& out);
// Resolves font-family/metrics into ComputedStyle's font-* px fields.
void recompute_font_metrics(ComputedStyle& st);
// Serializes a gradient or an image-layer list back to canonical CSS.
std::string serialize_gradient(const Gradient& g);
std::string serialize_image_layers(const std::vector<ImageLayer>& layers);

// ------------------------------------------------------------------ colours

// Parses a CSS colour into RGB (0..255) and alpha (0..1). currentColor and
// light-dark()'s dark branch are handled by resolve_color().
bool parse_color_rgb(std::string_view text, double& r, double& g, double& b, double& a);
// Resolves a colour value for a property; empty optional means invalid.
// current_color is the element's colour for currentColor.
std::optional<term::Color> resolve_color(std::string_view value, const PropEnv& env, term::Color current_color);

// ------------------------------------------------------------------ lengths

// Evaluates a CSS length (px, em, rem, ch, ex, pt, pc, in, cm, mm, %, vw,
// vh, vmin, vmax, calc(), min(), max(), clamp(), abs()) to CSS pixels.
// em_px is the font size used for em; base_px is the base for percentages.
std::optional<double> eval_length_px(std::string_view text, double em_px, double base_px, int vw_px, int vh_px,
                                     double root_px = 16.0, int container_w_px = 640, int container_h_px = 384,
                                     const ComputedStyle* style = nullptr);
// Converts a length to whole cells (horizontal) or lines (vertical).
std::optional<int> len_cells(std::string_view text, bool vertical, const PropEnv& env, const ComputedStyle& st,
                             bool allow_negative);

// --------------------------------------------------------------- properties

// Validates a registered custom-property syntax string itself.
bool property_syntax_valid(std::string_view syntax);
// Validates a value against a registered custom-property syntax string
// (alternatives separated by "|", e.g. "<color> | <length>").
bool property_value_accepts_syntax(std::string_view syntax, std::string_view value);
std::string normalize_property(std::string_view name);
// Normalized property name as a view into name or buf (avoids allocation).
std::string_view normalize_property_sv(std::string_view name, std::string& buf);
std::string_view lower_sv(std::string_view s, std::string& buf);
bool known_property(std::string_view name);
// Expands a shorthand into longhand (name, value) pairs. Returns false when
// name is not a shorthand handled here.
bool expand_shorthand(std::string_view name, std::string_view value, const PropEnv& env, const ComputedStyle& st,
                      std::vector<std::pair<std::string, std::string>>& out);
// Parses one border-radius <length-percentage> token (non-negative).
bool parse_radius_token(std::string_view text, const PropEnv& env, const ComputedStyle& st, RadiusLength& out);
// Serializes a corner radius or the four-corner shorthand for computed style.
std::string border_radius_corner_string(const CornerRadius& r);
std::string border_radius_shorthand_string(const std::array<CornerRadius, 4>& r);
// Applies one longhand declaration value to st. Returns true when the property
// is recognised and the value was valid/applied (ignored-but-known properties
// return true as well).
bool apply_longhand(ComputedStyle& st, std::string_view name, std::string_view value, const PropEnv& env);
// Applies a longhand value, honouring CSS-wide keywords.
bool apply_longhand_or_keyword(ComputedStyle& st, std::string_view name, std::string_view value, const PropEnv& env,
                               const ComputedStyle& base, const ComputedStyle* parent);
// Copies one longhand property (and any fields it owns) from src to dst.
void copy_property(ComputedStyle& dst, const ComputedStyle& src, std::string_view prop);
bool is_inherited(std::string_view prop);
// 0 none, 1 inherit, 2 initial, 3 unset, 4 revert, 5 revert-layer.
int wide_keyword(std::string_view value);
void recompute_indent(ComputedStyle& st);
// Parses a content property value (none/normal handled by the caller).
// Returns false for malformed values without modifying out.
bool parse_content_list(std::string_view value, std::vector<ContentItem>& out);
// Parses a full content value including an optional top-level / "alt" suffix.
bool parse_content_value(std::string_view value, std::vector<ContentItem>& out, std::string& main_out,
                         std::string& alt, bool& has_alt);
// Parses a string-set property value into named-string assignments.
bool parse_string_set_value(std::string_view value, std::vector<StringSetEntry>& out);
// Computes effective opacity/filter/painted-background values for an element
// whose own properties have been cascaded, relative to its parent style.
void finalize_style(ComputedStyle& st, const ComputedStyle& parent);

// Parses a declaration list (used by rules, inline style and the legacy API).
std::vector<Declaration> parse_declaration_list(std::string_view text);
// Parses one "name: value [!important]" segment.
bool parse_declaration(std::string_view segment, Declaration& out);
// Parses a declaration list into (name, value) pairs with !important removed.
// Handles nested braces in custom property values conservatively.
std::string_view strip_important(std::string_view value, bool& important);
// Substitutes var(--x, fallback) references using props (already resolved);
// returns false when a reference cannot be resolved and has no fallback.
bool expand_vars(std::string_view value, const std::map<std::string, std::string>& props, std::string& out);
// Generic var() substitution: resolve(name, out) returns the value of --name.
// Fallbacks are substituted recursively with the same resolver.
bool substitute_vars(std::string_view value, const std::function<bool(std::string_view, std::string&)>& resolve,
                     std::string& out);

// Applies one declaration (after var substitution is handled by the caller)
// including shorthands and CSS-wide keywords. Returns true when it had an
// effect or was a recognised no-op.
bool apply_declaration(ComputedStyle& st, std::string_view raw_name, std::string_view value, const PropEnv& env,
                       const ComputedStyle& base, const ComputedStyle* parent,
                       const std::map<std::string, std::string>* custom);
// Resolves typed attr() and env() calls in a declaration value.
bool substitute_attr_env(std::string_view value, const PropEnv& env, std::string& out, bool allow_attr);
// Applies every longhand of the `all` shorthand.
void apply_all(ComputedStyle& st, int keyword, const ComputedStyle& base, const ComputedStyle* parent);

// ------------------------------------------------------------- transforms

bool apply_transform_property(ComputedStyle& st, std::string_view value, const PropEnv& env);
bool apply_translate_property(ComputedStyle& st, std::string_view value, const PropEnv& env);
bool apply_rotate_property(ComputedStyle& st, std::string_view value, const PropEnv& env);
bool apply_scale_property(ComputedStyle& st, std::string_view value, const PropEnv& env);
bool apply_transform_origin_property(ComputedStyle& st, std::string_view value, const PropEnv& env);
std::string transform_functions_string(const std::vector<TransformFunction>& fns);
std::string translate_property_string(const ComputedStyle& st);
std::string rotate_property_string(const ComputedStyle& st);
std::string scale_property_string(const ComputedStyle& st);
std::string transform_origin_string(const ComputedStyle& st);

// Parses "An+B" (whitespace allowed). Returns false on invalid syntax.
bool parse_an_plus_b(std::string_view text, int& a, int& b);

// --------------------------------------------------- animations/transitions

bool parse_css_number(std::string_view text, double& out);
bool parse_css_time_s(std::string_view token, double& out_seconds);
bool parse_timing_function(std::string_view token, TimingFunction& out);
bool parse_animation_iteration_count(std::string_view token, double& out);
bool parse_animation_direction(std::string_view token, AnimationDirection& out);
bool parse_animation_fill_mode(std::string_view token, AnimationFillMode& out);
bool parse_animation_play_state(std::string_view token, AnimationPlayState& out);
bool parse_transition_behavior(std::string_view token, TransitionBehavior& out);
bool is_valid_keyframe_name(std::string_view raw, std::string& out_name);
bool parse_animation_timeline_token(std::string_view token, std::string& out);
bool parse_animation_range_token(std::string_view token, std::string& out);

// ------------------------------------------------------------ content/attr

using ContentAttrKind = btui::html::ContentAttrKind;
struct ContentAttrRef {
  std::string name;
  ContentAttrKind kind = ContentAttrKind::Plain;
  bool has_fallback = false;
  std::string fallback;
};
struct ContentToken {
  enum class Kind : uint8_t { Text, Url, Attr, Counter, Counters, Quote };
  Kind kind = Kind::Text;
  std::string text;  // decoded string text, URL, or quote keyword
  std::string arg;   // raw counter()/counters() argument
  ContentAttrRef attr;
};
struct ContentDecl {
  std::string main;
  std::vector<ContentToken> tokens;
  std::string alt;
  bool has_alt = false;
};
// Parses the interior of attr(): <name> type(<type>, <fallback>?)?, <fallback>?
bool parse_attr_ref(std::string_view spec, ContentAttrRef& out);
// Parses a CSS content value list (strings, url(), attr(), counters, quotes).
bool parse_content_tokens(std::string_view text, std::vector<ContentToken>& out);
// Parses a content declaration including an optional top-level / <string> alt.
bool parse_content_declaration(std::string_view text, ContentDecl& out);

// ---------------------------------------------------------------- selectors

// Namespace declarations for a style sheet: "" maps to the default namespace,
// other keys are namespace prefixes (case-sensitive). URI may be empty (null ns).
using NamespaceMap = std::map<std::string, std::string>;

// Parses a comma-separated selector list. forgiving ignores invalid entries
// (used by :is()/:where()/:has()); otherwise one invalid selector fails all.
// namespaces supplies the style sheet's @namespace declarations for
// namespace-qualified type/universal selectors (nullptr = none declared).
bool parse_selector_list(std::string_view text, bool allow_relative, bool forgiving, SelectorList& out,
                         const NamespaceMap* namespaces = nullptr);
uint32_t specificity_of(const ComplexSelector& sel);
bool matches_selector_list(const SelectorList& list, const Node& el, const MatchState& state);
bool matches_complex(const ComplexSelector& sel, const Node& el, const MatchState& state, const Node* scope = nullptr);

// ------------------------------------------------------------------ supports

bool supports_condition_matches(std::string_view cond, const MediaContext& media);
bool container_query_matches(std::string_view prelude, const CascadeContext& ctx);
void resolve_container_units(const CascadeContext& ctx, int vw_px, int vh_px,
                             int& out_cw_px, int& out_ch_px);

}  // namespace btui::html::detail
