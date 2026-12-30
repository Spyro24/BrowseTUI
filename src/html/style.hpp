#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "html/dom.hpp"
#include "term/screen.hpp"

namespace btui::html {

// ---------------------------------------------------------------- properties

// How an element generates boxes.
enum class Display {
  None,
  Block,
  Inline,
  InlineBlock,
  ListItem,
  Table,
  TableRowGroup,
  TableRow,
  TableCell,
  TableCaption,
  TableColumn,
  TableColumnGroup,
  Flex,
  InlineFlex,
  Grid,
  InlineGrid,
  Contents,
  FlowRoot,
};

enum class TextAlign { Left, Center, Right, Justify };
enum class TextAlignLast { Auto, Start, End, Left, Right, Center, Justify, MatchParent };
enum class TextJustify { Auto, InterWord, InterCharacter, None };
enum class TextWrap { Wrap, Nowrap, Balance, Pretty, Stable };
enum class Position { Static, Relative, Absolute, Fixed, Sticky };
enum class FloatMode { None, Left, Right };
enum class ClearMode { None, Left, Right, Both };
enum class BoxSizing { ContentBox, BorderBox };
enum class ObjectFit : uint8_t { Fill, Contain, Cover, None, ScaleDown };
enum class FlexDirection { Row, RowReverse, Column, ColumnReverse };
enum class FlexWrap { NoWrap, Wrap, WrapReverse };
enum class JustifyContent { FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly };
enum class AlignItems { Stretch, FlexStart, FlexEnd, Center, Baseline };
enum class AlignContent { Stretch, FlexStart, FlexEnd, Center, SpaceBetween, SpaceAround, SpaceEvenly };
enum class SelfAlign { Auto, Stretch, FlexStart, FlexEnd, Center, Baseline };
enum class Overflow { Visible, Hidden, Clip, Scroll, Auto };
enum class ScrollSnapAxis : uint8_t { None, X, Y, Block, Inline, Both };
enum class ScrollSnapStrictness : uint8_t { Proximity, Mandatory };
enum class ScrollSnapAlignKind : uint8_t { None, Start, Center, End };
enum class OverscrollBehavior : uint8_t { Auto, Contain, None };
enum class ScrollbarWidth : uint8_t { Auto, Thin, None };
enum class ScrollBehavior : uint8_t { Auto, Smooth };
enum class ScrollbarGutter : uint8_t { Auto, Stable };
enum class TextTransform { None, Uppercase, Lowercase, Capitalize };
enum class TextDecorationStyle : uint8_t { Solid, Double, Dotted, Dashed, Wavy };
enum class TextDecorationThicknessKind : uint8_t { Auto, FromFont, Length };
enum class TextDecorationSkipInk : uint8_t { Auto, None, All };
struct CounterStyle;

enum class ListStyleType {
  Disc,
  Circle,
  Square,
  Decimal,
  DecimalLeadingZero,
  LowerAlpha,
  UpperAlpha,
  LowerRoman,
  UpperRoman,
  LowerGreek,
  Custom,  // a @counter-style name or other custom-ident
  None,
};
enum class BorderStyle { None, Hidden, Solid, Dashed, Dotted, Double, Groove, Ridge, Inset, Outset };
enum class GridAutoFlow { Row, Column, RowDense, ColumnDense };
enum class VerticalAlign { Baseline, Top, Middle, Bottom, TextTop, TextBottom, Sub, Super };

struct BorderSide {
  BorderStyle style = BorderStyle::None;
  int width = 1;              // cells; any positive width draws 1 cell (terminal mapping)
  term::Color color{-1};
  bool current_color = true;  // border-color defaults to currentColor
  bool visible() const { return style != BorderStyle::None && style != BorderStyle::Hidden && width > 0; }
  // A transparent border reserves its cell in layout but paints no glyph.
  bool painted() const { return visible() && (current_color || color.v >= 0); }
};

// One border-radius axis length: CSS pixels or an unresolved percentage.
struct RadiusLength {
  double value = 0.0;
  bool percent = false;
  bool operator==(const RadiusLength&) const = default;
};

// One corner radius (horizontal and vertical radii).
struct CornerRadius {
  RadiusLength x{};
  RadiusLength y{};
  bool operator==(const CornerRadius&) const = default;
};

// One CSS box-shadow or text-shadow item. Lengths are stored in CSS pixels.
struct Shadow {
  bool inset = false;        // box-shadow only; always false for text-shadow
  double x = 0.0;
  double y = 0.0;
  double blur = 0.0;
  double spread = 0.0;       // box-shadow only
  bool current_color = true;
  bool transparent = false;
  double alpha = 1.0;        // colour alpha, 0..1
  term::Color color{-1};     // resolved palette colour
  bool operator==(const Shadow&) const = default;
};

struct GridTrack {
  enum class Kind { Auto, MinContent, MaxContent, FitContent, Fixed, Percent, Fraction, MinMax };
  Kind kind = Kind::Auto;
  double value = 0.0;  // cells (Fixed), percent (Percent), fr (Fraction)
  Kind min_kind = Kind::Auto;
  double min_value = 0.0;
  Kind max_kind = Kind::Auto;
  double max_value = 0.0;
};

struct GridTemplate {
  bool none = true;
  bool auto_fill = false;
  bool auto_fit = false;
  bool subgrid = false;
  // Explicit line names indexed by grid line (size = tracks.size() + 1 when
  // populated). A line can carry several names; repeated names are kept in
  // source order so occurrences can be counted from either end.
  std::vector<std::vector<std::string>> line_names;
  std::vector<GridTrack> tracks;
};

struct GridArea {
  int row_start = 0;
  int row_end = 0;
  int col_start = 0;
  int col_end = 0;
};

struct GridLine {
  enum class Kind { Auto, Line, Span };
  Kind kind = Kind::Auto;
  int value = 0;  // line number (negative counts from the end) or span count
  std::string name;  // named line or named span when non-empty
  int occurrence = 1;  // positive from start, negative from end
};

struct CounterOp {
  std::string name;
  int value = 0;
};

// One item of a CSS content list (content and string-set).
enum class ContentItemKind : uint8_t {
  String,
  Url,
  Attr,
  Counter,
  Counters,
  TargetCounter,
  TargetCounters,
  Leader,
  StringRef,
  OpenQuote,
  CloseQuote,
  NoOpenQuote,
  NoCloseQuote,
  ContentText,
};

enum class ContentAttrKind : uint8_t { Plain, String, Url, Integer, Number };

struct ContentItem {
  ContentItemKind kind = ContentItemKind::String;
  std::string value;      // literal string, attr name, counter/string name, url or leader pattern
  std::string separator;  // counters()/target-counters() separator
  std::string style;      // counter style name or symbols() text
  std::string mode;       // string() selection mode
  ContentAttrKind attr_kind = ContentAttrKind::Plain;
  bool has_fallback = false;
  std::string fallback;
};

struct StringSetEntry {
  std::string name;
  std::vector<ContentItem> items;
};

struct TimingFunction {
  enum class Kind : uint8_t { Ease, Linear, EaseIn, EaseOut, EaseInOut, StepStart, StepEnd, Steps, CubicBezier };
  enum class StepPosition : uint8_t { JumpStart, JumpEnd, JumpNone, JumpBoth, Start, End };
  Kind kind = Kind::Ease;
  int steps = 1;
  StepPosition step_position = StepPosition::End;
  double x1 = 0.25;
  double y1 = 0.1;
  double x2 = 0.25;
  double y2 = 1.0;
};

enum class AnimationDirection : uint8_t { Normal, Reverse, Alternate, AlternateReverse };
enum class AnimationFillMode : uint8_t { None, Forwards, Backwards, Both };
enum class AnimationPlayState : uint8_t { Running, Paused };
enum class TransitionBehavior : uint8_t { Normal, AllowDiscrete };

// One axis of object-position: an alignment anchor (0 = left/top, 0.5 = center,
// 1 = right/bottom) plus an optional length/percentage offset from an edge.
struct ObjectPositionAxis {
  double anchor = 0.5;
  std::string offset;
  bool has_offset = false;
  bool subtract = false;
};
struct ObjectPosition {
  ObjectPositionAxis x{};
  ObjectPositionAxis y{};
};

// CSS clip-path basic shapes and geometry boxes. Lengths are stored either as
// a raw percentage (0..100) or as CSS pixels resolved at style time.
enum class ClipPathKind : uint8_t { None, Inset, Circle, Ellipse, Polygon, Xywh, Rect, Box, Path, Shape };
enum class ClipBox : uint8_t { BorderBox, PaddingBox, ContentBox, MarginBox, FillBox, StrokeBox, ViewBox };
enum class ClipFillRule : uint8_t { NonZero, EvenOdd };
enum class ClipRadiusKind : uint8_t { Length, ClosestSide, FarthestSide };

struct ClipLength {
  double value = 0.0;
  bool percent = false;
  bool is_auto = false;
  bool operator==(const ClipLength&) const = default;
};

struct ClipPoint {
  ClipLength x{};
  ClipLength y{};
  bool operator==(const ClipPoint&) const = default;
};

struct ClipRadius {
  ClipRadiusKind kind = ClipRadiusKind::ClosestSide;
  ClipLength length{};
  bool operator==(const ClipRadius&) const = default;
};

struct ClipPositionAxis {
  double anchor = 0.5;  // 0 = left/top, 0.5 = center, 1 = right/bottom
  ClipLength offset{};
  bool has_offset = false;
  bool subtract = false;
  bool operator==(const ClipPositionAxis&) const = default;
};

struct ClipPosition {
  ClipPositionAxis x{};
  ClipPositionAxis y{};
  bool operator==(const ClipPosition&) const = default;
};

struct ClipShape {
  ClipPathKind kind = ClipPathKind::None;
  ClipBox box = ClipBox::BorderBox;
  // Inset: top, right, bottom, left offsets from the reference box edges.
  std::array<ClipLength, 4> inset{};
  // Rect: top, right, bottom, left absolute edge coordinates (auto = far edge
  // for right/bottom and 0 for top/left).
  std::array<ClipLength, 4> rect_edges{};
  ClipRadius radius_x{};
  ClipRadius radius_y{};
  ClipPosition position{};
  std::vector<ClipPoint> points;
  ClipFillRule fill_rule = ClipFillRule::NonZero;
  bool has_fill_rule = false;
  ClipLength x{};
  ClipLength y{};
  ClipLength w{};
  ClipLength h{};
  bool has_round = false;
  ClipLength round{};
  ClipLength round_ry{};
  bool has_round_ry = false;
  std::string path_data;
  bool operator==(const ClipShape&) const = default;
};

enum class TransformFunctionKind : uint8_t {
  Translate, TranslateX, TranslateY, TranslateZ, Translate3d,
  Scale, ScaleX, ScaleY, ScaleZ, Scale3d,
  Rotate, RotateX, RotateY, RotateZ, Rotate3d,
  Skew, SkewX, SkewY, Matrix, Matrix3d,
};

// One transform function. Length/percentage arguments store CSS pixels (or the
// percentage number when the matching percent flag is set); angles store
// radians; scale/matrix values store plain numbers.
struct TransformFunction {
  TransformFunctionKind kind = TransformFunctionKind::Translate;
  std::vector<double> args;
  std::vector<uint8_t> percent;
};

struct TransformLength {
  double value = 0.0;
  bool percent = false;
};

struct TransformOrigin {
  TransformLength x{50.0, true};
  TransformLength y{50.0, true};
  TransformLength z{0.0, false};
};

// One CSS filter function. blur() and drop-shadow() are approximated on the
// cell grid; url() is parsed/stored as a no-op because external SVG filters
// are not loaded.
enum class FilterKind : uint8_t { Grayscale, Sepia, Saturate, HueRotate, Invert, Opacity, Brightness, Contrast, Blur, DropShadow, Url };
struct FilterFunction {
  FilterKind kind = FilterKind::Grayscale;
  double value = 1.0;  // amount/angle/blur radius in px
  double dx = 0.0;     // drop-shadow x offset in px
  double dy = 0.0;     // drop-shadow y offset in px
  bool current_color = true;
  bool has_color = false;
  double cr = 0.0, cg = 0.0, cb = 0.0;  // drop-shadow colour when !current_color
  std::string url;
  FilterFunction() = default;
  FilterFunction(FilterKind k, double v) : kind(k), value(v) {}
  bool operator==(const FilterFunction&) const = default;
};

// Background/mask layer geometry and compositing enums.
enum class BackgroundRepeat : uint8_t { Repeat, NoRepeat, RepeatX, RepeatY, Space, Round };
enum class LayerBox : uint8_t { BorderBox, PaddingBox, ContentBox, Text };
enum class BackgroundAttachment : uint8_t { Scroll, Fixed, Local };
enum class BlendMode : uint8_t {
  Normal, Multiply, Screen, Overlay, Darken, Lighten, ColorDodge, ColorBurn,
  HardLight, SoftLight, Difference, Exclusion, Hue, Saturation, Color, Luminosity
};
enum class MaskMode : uint8_t { MatchSource, Alpha, Luminance };
enum class MaskComposite : uint8_t { Add, Subtract, Intersect, Exclude };
enum class ColumnFill : uint8_t { Balance, Auto };
enum class WritingMode : uint8_t { HorizontalTb, VerticalRl, VerticalLr, SidewaysRl, SidewaysLr };

// Structured CSS gradient representation shared by background-image and
// mask-image. Percentages are stored as 0..100, lengths as CSS pixels, angles
// as degrees; the painter resolves them against the target box.
struct GradientColor {
  double r = 0.0;
  double g = 0.0;
  double b = 0.0;
  double a = 1.0;
  bool current_color = false;
  bool operator==(const GradientColor&) const = default;
};

struct GradientComponent {
  double value = 0.0;
  bool percent = false;
  bool angle = false;
  bool operator==(const GradientComponent&) const = default;
};

struct GradientStop {
  GradientColor color;
  bool has_pos = false;
  GradientComponent pos;
  bool operator==(const GradientStop&) const = default;
};

struct GradientHint {
  size_t stop_index = 0;  // sits between stop_index-1 and stop_index
  GradientComponent pos;
  bool operator==(const GradientHint&) const = default;
};

enum class GradientKind : uint8_t { Linear, Radial, Conic };
enum class GradientDirection : uint8_t {
  Angle,
  Top,
  Right,
  Bottom,
  Left,
  TopRight,
  TopLeft,
  BottomRight,
  BottomLeft,
};
enum class GradientShape : uint8_t { Circle, Ellipse };
enum class GradientExtent : uint8_t { FarthestCorner, ClosestSide, FarthestSide, ClosestCorner, Explicit };
enum class GradientColorSpace : uint8_t {
  SRGB, SRGBLinear, DisplayP3, XYZD50, XYZD65, Lab, LCH, Oklab, Oklch, HSL, HWB
};
enum class GradientHueMethod : uint8_t { Shorter, Longer, Increasing, Decreasing };

struct GradientRadialSize {
  GradientExtent kind = GradientExtent::FarthestCorner;
  GradientComponent rx;
  GradientComponent ry;
  bool has_ry = false;
  bool operator==(const GradientRadialSize&) const = default;
};

struct GradientPositionAxis {
  double anchor = 0.5;
  GradientComponent offset;
  bool has_offset = false;
  bool subtract = false;
  bool operator==(const GradientPositionAxis&) const = default;
};

struct GradientPosition {
  GradientPositionAxis x;
  GradientPositionAxis y;
  bool operator==(const GradientPosition&) const = default;
};

struct Gradient {
  GradientKind kind = GradientKind::Linear;
  bool repeating = false;
  GradientDirection direction = GradientDirection::Angle;
  double angle_deg = 180.0;
  GradientShape shape = GradientShape::Ellipse;
  GradientRadialSize radial_size;
  GradientPosition position;
  double from_angle_deg = 0.0;
  bool has_interpolation = false;
  GradientColorSpace color_space = GradientColorSpace::SRGB;
  GradientHueMethod hue_method = GradientHueMethod::Shorter;
  std::vector<GradientStop> stops;
  std::vector<GradientHint> hints;
  bool operator==(const Gradient&) const = default;
};

struct ImageLayer {
  enum class Kind : uint8_t { None, Url, Gradient };
  Kind kind = Kind::None;
  Gradient gradient;
  std::string url;
  BackgroundRepeat repeat_x = BackgroundRepeat::Repeat;
  BackgroundRepeat repeat_y = BackgroundRepeat::Repeat;
  std::string position = "0% 0%";
  std::string size = "auto";
  LayerBox clip = LayerBox::BorderBox;
  LayerBox origin = LayerBox::PaddingBox;
  BackgroundAttachment attachment = BackgroundAttachment::Scroll;
  BlendMode blend_mode = BlendMode::Normal;
  MaskMode mask_mode = MaskMode::MatchSource;
  MaskComposite mask_composite = MaskComposite::Add;
  bool operator==(const ImageLayer&) const = default;
};

// The computed style of one element for the parts of CSS btui renders.
struct ComputedStyle {
  enum class ContainerType : uint8_t { None, InlineSize, Size };
  ContainerType container_type = ContainerType::None;
  std::vector<std::string> container_names;
  // display and visibility
  Display display = Display::Inline;
  bool visible = true;
  bool dim = false;  // effective opacity < 0.5
  double opacity = 1.0;       // own opacity property (0..1)
  double eff_opacity = 1.0;   // own and ancestor opacities multiplied
  std::vector<FilterFunction> filters;      // own filter list
  std::vector<FilterFunction> eff_filters;  // own filters then ancestor filters
  std::vector<FilterFunction> backdrop_filters;  // own backdrop-filter list
  BlendMode mix_blend_mode = BlendMode::Normal;
  bool isolation_isolate = false;
  bool creates_stacking_context = false;
  std::vector<Shadow> box_shadows;          // own box-shadow list
  std::vector<Shadow> text_shadows;         // own text-shadow list
  term::Color paint_backdrop{-1};  // painted background behind this element
  term::Color paint_bg{-1};        // painted background of this element

  // text
  bool bold = false;
  bool italic = false;
  bool underline = false;
  bool strike = false;
  bool overline = false;
  // text-decoration longhands (own; propagated to in-flow descendants by ua_style)
  term::Color deco_color{-1};
  bool deco_color_current = true;
  bool deco_color_transparent = false;
  TextDecorationStyle deco_style = TextDecorationStyle::Solid;
  TextDecorationThicknessKind deco_thickness_kind = TextDecorationThicknessKind::Auto;
  double deco_thickness_px = 0.0;
  bool underline_offset_auto = true;
  double underline_offset_px = 0.0;
  TextDecorationSkipInk deco_skip_ink = TextDecorationSkipInk::Auto;
  term::Color fg{-1};  // -1 = terminal default
  bool fg_transparent = false;  // color: transparent / rgba(...,0): text paints nothing
  term::Color bg{-1};
  TextAlign align = TextAlign::Left;
  TextAlignLast align_last = TextAlignLast::Auto;
  TextJustify text_justify = TextJustify::Auto;
  TextWrap text_wrap = TextWrap::Wrap;
  bool pre_space = false;  // white-space: pre / pre-wrap / break-spaces
  bool pre_line = false;   // white-space: pre-line
  bool pre_wrap = false;   // pre-wrap / break-spaces (preserved spaces still wrap)
  bool nowrap = false;     // white-space: nowrap
  bool break_anywhere = false;  // effective: word-break: break-all or overflow-wrap: anywhere
  bool word_break_all = false;  // word-break: break-all
  bool overflow_wrap_anywhere = false;  // overflow-wrap: anywhere
  TextTransform transform = TextTransform::None;
  bool small_caps = false;
  int font_size_px = 16;
  int root_font_size_px = 16;  // computed font-size of the root element (rem base)
  int font_level = 0;  // 0 normal, 1 small, 2 large (1.25em), 3 display (1.75em)
  int line_height = 1;     // extra line spacing level (1 normal, 2 when ratio >= 1.75)
  // Font selection and resolved metrics (derived from font-family/size).
  std::vector<std::string> font_families;
  int font_weight = 400;
  std::string font_style = "normal";
  std::string font_stretch = "normal";
  double font_ch_px = 8.0;
  double font_ex_px = 8.32;
  double font_cap_px = 11.2;
  double font_ic_px = 16.0;
  double font_lh_px = 16.0;
  double line_height_px = 0.0;  // resolved line-height when declared
  bool line_height_factor_set = false;  // inherited unitless line-height factor
  double line_height_factor = 0.0;
  int letter_spacing = 0;  // extra cells between characters (approximation)
  int word_spacing = 0;    // extra cells added to word separators
  int tab_size = 8;

  // block / inline flow (legacy fields kept in sync)
  int indent = 0;         // margin_left + padding_left + border_left, in cells
  int margin_left = 0;
  int margin_right = 0;
  int padding_left = 0;
  int padding_right = 0;
  int text_indent = 0;
  int margin_before = 0;  // blank line before the block (0 or 1)
  int margin_after = 0;   // blank line after the block (0 or 1)
  int padding_top = 0;    // blank lines of padding inside the box
  int padding_bottom = 0;
  bool margin_left_auto = false;
  bool margin_right_auto = false;
  bool margin_top_auto = false;
  bool margin_bottom_auto = false;

  bool link = false;
  bool list_none = false;
  ListStyleType list_type = ListStyleType::Disc;
  std::string list_style_name;  // custom ident when list_type is Custom
  std::shared_ptr<const CounterStyle> list_style_inline;  // symbols() anonymous style
  bool list_style_explicit = false;
  bool list_position_inside = false;
  bool has_list_image = false;  // CSS list-style-image url(...)
  std::string list_image_url;   // resolved URL text from list-style-image: url(...)

  // sizing (cells / lines; -1 = auto, max -1 = none)
  int width = -1;
  int height = -1;
  int min_width = 0;
  int max_width = -1;
  int min_height = 0;
  int max_height = -1;
  BoxSizing box_sizing = BoxSizing::ContentBox;
  int aspect_w = 0;
  int aspect_h = 0;
  ObjectFit object_fit = ObjectFit::Fill;
  ObjectPosition object_position{};

  // borders and outline
  BorderSide border_top{};
  BorderSide border_right{};
  BorderSide border_bottom{};
  BorderSide border_left{};
  BorderSide outline{};
  int outline_offset = 0;
  // Border radii in CSS order: top-left, top-right, bottom-right, bottom-left.
  std::array<CornerRadius, 4> border_radius{};

  // positioning and floats
  Position position = Position::Static;
  int top = 0;
  int right = 0;
  int bottom = 0;
  int left = 0;
  bool has_top = false;
  bool has_right = false;
  bool has_bottom = false;
  bool has_left = false;
  FloatMode float_mode = FloatMode::None;
  ClearMode clear_mode = ClearMode::None;
  int z_index = 0;
  bool z_index_auto = true;
  Overflow overflow_x = Overflow::Visible;
  Overflow overflow_y = Overflow::Visible;
  bool clip_hidden = false;  // fully collapsed clip-path:inset(...)/clip:rect(...) hides the box
  ClipShape clip_path{};     // parsed clip-path basic shape / geometry box
  ClipFillRule clip_rule = ClipFillRule::NonZero;  // inherited clip-rule fill rule
  int overflow_clip_margin = 0;  // cells beyond the clip edge (approximate)
  // Scrolling behaviour (cell-grid approximations documented in docs/PARITY.md).
  ScrollSnapAxis scroll_snap_axis = ScrollSnapAxis::None;
  ScrollSnapStrictness scroll_snap_strictness = ScrollSnapStrictness::Proximity;
  ScrollSnapAlignKind scroll_snap_align_x = ScrollSnapAlignKind::None;
  ScrollSnapAlignKind scroll_snap_align_y = ScrollSnapAlignKind::None;
  bool scroll_snap_stop_always = false;
  OverscrollBehavior overscroll_x = OverscrollBehavior::Auto;
  OverscrollBehavior overscroll_y = OverscrollBehavior::Auto;
  ScrollbarWidth scrollbar_width = ScrollbarWidth::Auto;
  bool scrollbar_color_auto = true;
  term::Color scrollbar_thumb{-1};
  term::Color scrollbar_track{-1};
  ScrollbarGutter scrollbar_gutter = ScrollbarGutter::Auto;
  bool scrollbar_gutter_both = false;
  ScrollBehavior scroll_behavior = ScrollBehavior::Auto;
  int scroll_pad_top = 0;
  int scroll_pad_right = 0;
  int scroll_pad_bottom = 0;
  int scroll_pad_left = 0;
  int scroll_margin_top = 0;
  int scroll_margin_right = 0;
  int scroll_margin_bottom = 0;
  int scroll_margin_left = 0;
  int zoom_percent = 100;        // CSS zoom; scales lengths/font cells approximately
  bool contain_paint = false;
  bool contain_layout = false;
  bool content_visibility_hidden = false;
  std::string will_change;
  bool has_mask = false;     // CSS mask image (URL or gradient, no bg fill)
  std::string mask_url;      // first mask url(...), if any
  bool has_mask_gradient = false;  // mask-image contains a gradient layer
  std::vector<ImageLayer> mask_layers;  // mask-image layers in CSS order (first on top)
  bool has_bg_image = false; // CSS background-image url(...)
  std::string bg_image_url;  // first background url(...), if any
  bool has_bg_gradient = false;  // background-image contains a gradient layer
  std::vector<ImageLayer> bg_layers;  // background-image layers in CSS order (first on top)
  std::string bg_position = "0% 0%";
  std::string bg_size = "auto";
  bool bg_repeat = true;
  bool text_ellipsis = false;
  int line_clamp = 0;      // 0 = none; 1..1000 = max visible lines with ellipsis

  // flex containers and items
  FlexDirection flex_direction = FlexDirection::Row;
  FlexWrap flex_wrap = FlexWrap::NoWrap;
  JustifyContent justify_content = JustifyContent::FlexStart;
  AlignItems align_items = AlignItems::Stretch;
  AlignContent align_content = AlignContent::Stretch;
  SelfAlign align_self = SelfAlign::Auto;
  SelfAlign justify_self = SelfAlign::Auto;
  SelfAlign justify_items = SelfAlign::Stretch;
  double flex_grow = 0.0;
  double flex_shrink = 1.0;
  bool flex_basis_auto = true;
  int flex_basis = 0;
  int order = 0;
  int row_gap = 0;
  int column_gap = 0;

  // grid containers and items
  GridTemplate grid_columns{};
  GridTemplate grid_rows{};
  GridTrack grid_auto_columns{};  // implicit column track size
  GridTrack grid_auto_rows{};     // implicit row track size
  GridAutoFlow grid_auto_flow = GridAutoFlow::Row;
  GridLine grid_column_start{};
  GridLine grid_column_end{};
  GridLine grid_row_start{};
  GridLine grid_row_end{};
  std::string grid_area_name;
  std::map<std::string, GridArea> grid_areas;

  // tables
  bool border_collapse = false;
  int border_spacing_x = 1;
  int border_spacing_y = 0;
  bool border_spacing_explicit = false;
  bool caption_bottom = false;
  bool caption_block_start = false;
  bool caption_block_end = false;
  bool table_fixed = false;
  bool empty_cells_hide = false;

  VerticalAlign vertical_align = VerticalAlign::Baseline;

  bool own_bg = false;  // background declared on this element (box painting)
  bool has_content = false;
  std::string content;
  std::string content_alt;
  std::vector<ContentItem> content_items;
  std::vector<StringSetEntry> string_set;
  std::vector<std::string> quotes;
  std::vector<CounterOp> counter_reset;
  std::vector<CounterOp> counter_increment;
  std::vector<CounterOp> counter_set;

  // multi-column layout
  int column_count = -1;   // -1 = auto, otherwise number of columns
  int column_width = -1;   // cells; -1 = auto
  bool column_gap_explicit = false;
  bool column_span_all = false;
  ColumnFill column_fill = ColumnFill::Balance;
  BorderSide column_rule{};

  // Writing modes (parsed/stored; horizontal-tb is the layout default).
  WritingMode writing_mode = WritingMode::HorizontalTb;
  std::string text_orientation = "mixed";
  std::string unicode_bidi = "normal";

  // CSS transforms: individual properties apply before the transform list
  // (translate, rotate, scale, then transform). All are non-inherited.
  std::vector<TransformFunction> transform_functions;
  bool has_translate_prop = false;
  TransformFunction translate_prop;
  bool has_rotate_prop = false;
  TransformFunction rotate_prop;
  bool has_scale_prop = false;
  TransformFunction scale_prop;
  TransformOrigin transform_origin{};
  // CSS motion path (offset-*) and view transitions / scroll-driven timelines.
  std::string offset_path = "none";
  std::string offset_distance = "0%";
  std::string offset_rotate = "auto";
  std::string offset_anchor = "auto";
  std::string offset_position = "normal";
  std::string view_transition_name = "none";
  std::string scroll_timeline_name = "none";
  std::string scroll_timeline_axis = "block";
  std::string view_timeline_name = "none";
  std::string view_timeline_axis = "block";
  std::string view_timeline_inset = "auto";
  bool rtl = false;

  // animations (parsed & stored; no runtime interpolation yet)
  std::vector<std::string> animation_names;
  std::vector<double> animation_durations;
  std::vector<TimingFunction> animation_timings;
  std::vector<double> animation_delays;
  std::vector<double> animation_iteration_counts;  // -1.0 = infinite
  std::vector<AnimationDirection> animation_directions;
  std::vector<AnimationFillMode> animation_fill_modes;
  std::vector<AnimationPlayState> animation_play_states;
  std::vector<std::string> animation_timelines;
  std::vector<std::string> animation_range_starts;
  std::vector<std::string> animation_range_ends;

  // transitions (parsed & stored; no runtime interpolation yet)
  std::vector<std::string> transition_properties;
  std::vector<double> transition_durations;
  std::vector<TimingFunction> transition_timings;
  std::vector<double> transition_delays;
  std::vector<TransitionBehavior> transition_behaviors;

  // Cyclic lookup helpers (CSS list-valued animation/transition properties).
  double effective_animation_duration(size_t i) const {
    return animation_durations.empty() ? 0.0 : animation_durations[i % animation_durations.size()];
  }
  TimingFunction effective_animation_timing(size_t i) const {
    return animation_timings.empty() ? TimingFunction{} : animation_timings[i % animation_timings.size()];
  }
  double effective_animation_delay(size_t i) const {
    return animation_delays.empty() ? 0.0 : animation_delays[i % animation_delays.size()];
  }
  double effective_animation_iteration_count(size_t i) const {
    return animation_iteration_counts.empty() ? 1.0
                                              : animation_iteration_counts[i % animation_iteration_counts.size()];
  }
  AnimationDirection effective_animation_direction(size_t i) const {
    return animation_directions.empty() ? AnimationDirection::Normal
                                        : animation_directions[i % animation_directions.size()];
  }
  AnimationFillMode effective_animation_fill_mode(size_t i) const {
    return animation_fill_modes.empty() ? AnimationFillMode::None
                                        : animation_fill_modes[i % animation_fill_modes.size()];
  }
  AnimationPlayState effective_animation_play_state(size_t i) const {
    return animation_play_states.empty() ? AnimationPlayState::Running
                                         : animation_play_states[i % animation_play_states.size()];
  }
  double effective_transition_duration(size_t i) const {
    return transition_durations.empty() ? 0.0 : transition_durations[i % transition_durations.size()];
  }
  TimingFunction effective_transition_timing(size_t i) const {
    return transition_timings.empty() ? TimingFunction{} : transition_timings[i % transition_timings.size()];
  }
  double effective_transition_delay(size_t i) const {
    return transition_delays.empty() ? 0.0 : transition_delays[i % transition_delays.size()];
  }
  TransitionBehavior effective_transition_behavior(size_t i) const {
    return transition_behaviors.empty() ? TransitionBehavior::Normal
                                        : transition_behaviors[i % transition_behaviors.size()];
  }

  // custom properties resolved on this element (inherited). Linked overlays
  // keep descendant maps cheap: a child only stores the properties it changes
  // instead of copying every inherited custom property.
  struct CustomProps {
    std::shared_ptr<const CustomProps> parent;
    std::map<std::string, std::optional<std::string>, std::less<>> changes;
    const std::string* get(std::string_view name) const;
    std::map<std::string, std::string, std::less<>> flatten() const;
  };
  std::shared_ptr<const CustomProps> custom_props;

  // Ancestor query container chain (includes this element when it establishes
  // a query container or carries a container-name, for descendants).
  struct QueryContainerInfo {
    ContainerType type = ContainerType::None;
    std::vector<std::string> names;
    int width_px = 0;
    int height_px = 0;
    std::shared_ptr<const CustomProps> custom_props;
    std::shared_ptr<const QueryContainerInfo> parent;
  };
  std::shared_ptr<const QueryContainerInfo> query_containers;

  // Deterministic fingerprint used to key the layout style cache.
  uint64_t fingerprint = 0;
};

// One CSS declaration after parsing, as a patch on a ComputedStyle. Kept for
// the legacy parse_declarations()/apply_to() API used by tests and tools.
struct StylePatch {
  std::optional<Display> display;
  std::optional<bool> visible;
  std::optional<bool> bold;
  std::optional<bool> italic;
  std::optional<bool> underline;
  std::optional<term::Color> fg;
  std::optional<term::Color> bg;
  std::optional<TextAlign> align;
  // white-space: 0 normal, 1 pre, 2 pre-wrap, 3 pre-line, 4 nowrap
  std::optional<int> white_space;
  std::optional<int> margin_left;   // cells
  std::optional<int> padding_left;  // cells
  std::optional<int> text_indent;   // cells
  std::optional<int> margin_before; // blank lines (0 or 1)
  std::optional<int> margin_after;  // blank lines (0 or 1)
  std::optional<int> margin_top_cells;
  std::optional<bool> list_none;
  std::optional<std::string> list_image_url;  // empty string clears (none)
  std::optional<int> margin_right;
  std::optional<int> padding_right;
  std::optional<int> width;
  std::optional<int> height;
  bool any_set = false;  // at least one recognised declaration was parsed

  // Merges the properties set in p on top of st.
  void apply_to(ComputedStyle& st) const;
};

// Parses a single declaration list (a style attribute or the body of a rule)
// and merges it into patch. Unknown properties and invalid values are ignored.
void parse_declarations(std::string_view text, StylePatch& patch);

// True when patch sets at least one property.
bool patch_empty(const StylePatch& patch);

// Parses a CSS colour: hex, rgb()/rgba(), hsl()/hsla(), hwb(), lab(), lch(),
// oklab(), oklch(), color(), color-mix(), light-dark(), a named colour,
// currentColor or transparent. Returns false for invalid values (transparent
// is reported as -1).
bool parse_css_color(std::string_view text, term::Color& out);

// RGB components of one xterm-256 palette entry.
struct XtermRgb {
  int r;
  int g;
  int b;
};

// The xterm-256 palette used by rgb_to_xterm and image colour matching.
const std::array<XtermRgb, 256>& xterm_palette();

// Weighted squared RGB difference used for palette matching.
inline long long xterm_color_error(int r, int g, int b, const XtermRgb& c) {
  const long long dr = r - c.r;
  const long long dg = g - c.g;
  const long long db = b - c.b;
  return 2 * dr * dr + 4 * dg * dg + 3 * db * db;
}

// Nearest xterm-256 index for an RGB triple.
int rgb_to_xterm(int r, int g, int b);

// Applies CSS filter functions and an element opacity to a palette colour.
// backdrop is the painted colour behind the element (-1 when unknown); when
// known, partial alpha is composited against it.
term::Color apply_color_filters(term::Color color, const std::vector<FilterFunction>& filters,
                                term::Color backdrop, double opacity);
// Applies a CSS blend mode to a source colour over a known backdrop.
term::Color apply_blend_mode(term::Color source, term::Color backdrop, BlendMode mode, double alpha = 1.0);
// Canonical serialization of a filter function list (empty for none).
std::string filter_functions_string(const std::vector<FilterFunction>& filters);
// Serialization of a box-shadow/text-shadow list for computed style/CSSOM.
std::string shadow_list_string(const std::vector<Shadow>& shadows, bool text_shadow,
                               term::Color current_color = term::Color{-1});

// ---------------------------------------------------------------- selectors

enum class PseudoElement {
  None,
  Before,
  After,
  FirstLine,
  FirstLetter,
  Marker,
  Placeholder,
  Selection,
  Backdrop,
  FileSelectorButton,
  Highlight,
  ViewTransition,
  ViewTransitionGroup,
  ViewTransitionImagePair,
  ViewTransitionOld,
  ViewTransitionNew,
  Unknown,
};

enum class PseudoClassKind {
  Root,
  Empty,
  FirstChild,
  LastChild,
  OnlyChild,
  FirstOfType,
  LastOfType,
  OnlyOfType,
  NthChild,
  NthLastChild,
  NthOfType,
  NthLastOfType,
  Not,
  Is,
  Where,
  Has,
  Link,
  AnyLink,
  Visited,
  Checked,
  Indeterminate,
  Disabled,
  Enabled,
  Required,
  Optional,
  ReadOnly,
  ReadWrite,
  PlaceholderShown,
  Default,
  Valid,
  Invalid,
  InRange,
  OutOfRange,
  UserValid,
  UserInvalid,
  Autofill,
  Defined,
  Fullscreen,
  Modal,
  PopoverOpen,
  Open,
  Playing,
  Paused,
  Muted,
  Focus,
  FocusWithin,
  FocusVisible,
  Hover,
  Active,
  Target,
  TargetWithin,
  Lang,
  Dir,
  Scope,
  Blank,
  NthCol,
  NthLastCol,
  LocalLink,
  Unknown,
};

enum class AttrOp { Exists, Equals, Includes, DashMatch, Prefix, Suffix, Substring };

struct SelectorList;

struct SimpleSelector {
  enum class Kind { Universal, Tag, Id, Class, Attr, PseudoClass, PseudoElement, ParentRef };
  enum class NsMode { Any, Uri };
  Kind kind = Kind::Universal;
  NsMode ns_mode = NsMode::Any;  // namespace constraint for Tag/Universal
  std::string ns_uri;            // required namespace URI when ns_mode == Uri
  std::string name;   // tag / id / class / attribute name (lowercase) / pseudo name
  std::string value;  // attribute value, lang, dir
  AttrOp attr_op = AttrOp::Exists;
  bool attr_ci = false;
  PseudoClassKind pseudo = PseudoClassKind::Unknown;
  PseudoElement pseudo_el = PseudoElement::None;
  std::shared_ptr<SelectorList> list_arg;  // :is/:where/:not/:has/:nth-child of
  int nth_a = 0;
  int nth_b = 0;
};

struct CompoundSelector {
  std::vector<SimpleSelector> parts;
};

struct ComplexSelector {
  std::vector<CompoundSelector> compounds;  // left to right
  std::vector<char> combinators;            // between compounds: ' ', '>', '+', '~'
  char leading = 0;                         // relative selector leading combinator (:has)
  PseudoElement pseudo = PseudoElement::None;
  std::string pseudo_name;                  // functional argument for ::highlight()/::view-transition-*()
};

struct SelectorList {
  std::vector<ComplexSelector> selectors;
};

struct Declaration {
  std::string name;
  std::string value;
  bool important = false;
};

struct KeyframeBlock {
  std::vector<double> offsets;           // normalized 0.0..1.0 (from=0, to=1, p%=clamp(p,0,100)/100)
  std::vector<std::string> selectors;    // normalized selector tokens ("0%", "50%", "100%", ...)
  std::vector<Declaration> declarations; // !important declarations ignored per CSS Animations spec
};

struct KeyframeRuleSet {
  std::string name;
  std::vector<KeyframeBlock> blocks;
};

// One style rule of a stylesheet (or an inline rule produced by nesting).
struct StyleRule {
  std::vector<ComplexSelector> selectors;
  std::vector<uint32_t> specificity;  // (ids << 20) | (classes << 10) | tags
  std::vector<Declaration> declarations;
  bool starting_style = false;  // parsed inside @starting-style (pre-transition state only)
  uint32_t order = 0;
  int layer = -1;  // -1 = unlayered
  PseudoElement pseudo = PseudoElement::None;
  std::shared_ptr<SelectorList> scope_start;
  std::shared_ptr<SelectorList> scope_end;
  // Each entry is one enclosing @container prelude; all must match.
  std::vector<std::string> container_queries;
  std::shared_ptr<SelectorList> outer_scope_start;
  std::shared_ptr<SelectorList> outer_scope_end;
};

// The conditional environment used while parsing/collecting stylesheets.
struct MediaContext {
  int viewport_w_px = 640;  // 80 cells x 8 px
  int viewport_h_px = 384;  // 24 lines x 16 px
  bool prefers_dark = false;
  bool prefers_reduced_motion = false;
  bool prefers_contrast_more = false;
  bool prefers_reduced_transparency = false;
  bool prefers_reduced_data = false;
  bool forced_colors = false;
  bool inverted_colors = false;
  bool monochrome = false;
  bool grid = true;  // terminal screens are character-cell grids
  bool scripting_enabled = true;
  bool pointer_fine = true;
  bool pointer_coarse = false;
  bool pointer_none = false;
  bool any_pointer_fine = true;
  bool any_pointer_coarse = false;
  bool any_pointer_none = false;
  bool hover_hover = true;
  bool hover_none = false;
  bool any_hover_hover = true;
  bool any_hover_none = false;
  std::string color_gamut = "srgb";  // srgb, p3, rec2020
  std::string video_color_gamut = "srgb";
  std::string dynamic_range = "standard";  // standard, high
  std::string video_dynamic_range = "standard";
  std::string scan = "progressive";  // progressive, interlace
  std::string light_level = "normal";  // dim, normal, washed
  std::string update = "fast";  // none, slow, fast
  std::string display_mode = "browser";  // browser, standalone, minimal-ui, fullscreen, picture-in-picture
  std::string overflow_block = "scroll";  // none, scroll, optional-paged, paged
  std::string overflow_inline = "none";
  std::string environment_blending = "opaque";
  std::string nav_controls = "none";
  std::string device_posture = "continuous";
  int color_bits = 8;
  // URL of the document being styled (used by @document predicates); when
  // empty, parsers fall back to the stylesheet base URL.
  std::string document_url;
};

// Dynamic element state used by pseudo-classes while matching selectors.
struct MatchState {
  std::string document_url;       // URL of the styled document (:local-link)
  std::string target_id;          // fragment of the document URL (:target)
  const Node* hovered = nullptr;  // element under the mouse pointer, if any
  const Node* active = nullptr;   // element being activated, if any
  const Node* focused = nullptr;  // focused element, if known
  // Live form state; return -1 to fall back to the DOM attribute.
  std::function<int(const Node&)> live_checked;
  std::function<int(const Node&)> live_selected;
  std::function<int(const Node&)> live_text_empty;  // 1 empty, 0 non-empty, -1 unknown
  std::function<int(const Node&)> live_focus_within;  // 1/0/-1
};

// Everything the cascade needs to compute one element's style.
struct CascadeContext {
  const ComputedStyle* parent = nullptr;
  const MatchState* state = nullptr;
  int percent_base_cols = 80;
  int percent_base_rows = 24;
  int viewport_cols = 80;
  int viewport_rows = 24;
  bool prefers_dark = false;
  int container_width_px = 0;
  int container_height_px = 0;
  std::shared_ptr<const ComputedStyle::QueryContainerInfo> query_containers;
  int root_font_size_px = 16;
};

// A custom counter style defined by @counter-style. Descriptor flags record
// which fields were explicitly set so system: extends can inherit the rest.
enum class CounterSystem : uint8_t { Symbolic, Cyclic, Numeric, Alphabetic, Additive, Fixed, Extends, Complex };

// Custom algorithms for the complex predefined counter styles that cannot be
// expressed with the regular counter style descriptors.
enum class CounterAlgorithm : uint8_t {
  None,
  ChineseSimplifiedInformal,
  ChineseSimplifiedFormal,
  ChineseTraditionalInformal,
  ChineseTraditionalFormal,
  EthiopicNumeric,
  NkoOrdinal
};

enum class CounterSymbolKind : uint8_t { String, Image };

// A <symbol> in a counter style: either a text string or a url() image.
struct CounterSymbol {
  CounterSymbolKind kind = CounterSymbolKind::String;
  std::string value;
  CounterSymbol() = default;
  CounterSymbol(std::string text) : value(std::move(text)) {}
  CounterSymbol(const char* text) : value(text != nullptr ? text : "") {}
  static CounterSymbol image(std::string url) {
    CounterSymbol s;
    s.kind = CounterSymbolKind::Image;
    s.value = std::move(url);
    return s;
  }
  bool is_image() const { return kind == CounterSymbolKind::Image; }
  bool operator==(const CounterSymbol&) const = default;
};

// Formatting result for a counter representation or list marker. Image
// symbols are reported separately so list-marker rendering can draw the
// fetched image through the image-art pipeline.
struct CounterFormatResult {
  bool has_image = false;
  std::string image_url;
  int image_repeat = 1;
  std::string image_prefix;  // text rendered before the image symbol
  std::string image_suffix;  // text rendered after the image symbol
  std::string text;          // full text representation when !has_image
};

struct CounterStyle {
  std::string name;
  CounterSystem system = CounterSystem::Symbolic;
  CounterAlgorithm algorithm = CounterAlgorithm::None;
  bool system_set = false;
  int fixed_first = 1;
  std::vector<CounterSymbol> symbols;
  bool symbols_set = false;
  std::vector<std::pair<int, std::string>> additive_symbols;  // strictly descending weights
  bool additive_set = false;
  std::string negative_prefix = "-";
  std::string negative_suffix;
  bool negative_set = false;
  std::string prefix;
  std::string suffix = ". ";
  bool prefix_set = false;
  bool suffix_set = false;
  int pad_length = 0;
  std::string pad_symbol;
  bool pad_set = false;
  bool range_auto = true;
  std::vector<std::pair<int, int>> ranges;  // inclusive; INT_MIN/INT_MAX mean infinity
  bool range_set = false;
  std::string fallback = "decimal";
  bool fallback_set = false;
  std::string extends_name;
};

// Built-in counter style definitions (decimal, lower-alpha, lower-roman, ...)
// or empty optional when the name is not a predefined style.
std::optional<CounterStyle> builtin_counter_style(std::string_view name);
// Resolves a counter style name (custom style or built-in) including
// system: extends inheritance. Returns false when no valid style is defined.
bool resolve_counter_style(std::string_view name, const std::map<std::string, CounterStyle>& custom,
                           CounterStyle& out);
// Generates a counter representation (without marker prefix/suffix) for value,
// following range/representation fallback chains. Unknown names use decimal.
std::string format_counter_name(std::string_view name, int value,
                                const std::map<std::string, CounterStyle>& custom);
// Parses the anonymous symbols() counter-style function.
std::optional<CounterStyle> parse_symbols_counter_style(std::string_view text);
// Serializes an anonymous symbols() style back to CSS text.
std::string serialize_symbols_counter_style(const CounterStyle& style);
// Formats an anonymous symbols() style representation (without prefix/suffix).
std::string format_inline_counter_style(const CounterStyle& style, int value,
                                        const std::map<std::string, CounterStyle>& custom);
// Marker text for a list marker: custom style prefix + representation + suffix.
std::string format_list_marker(ListStyleType type, std::string_view custom_name, int value,
                               const std::map<std::string, CounterStyle>& custom,
                               const CounterStyle* inline_style = nullptr);
// Rich formatting variants that report image symbols and can consult an
// availability predicate to fall back when an image cannot be loaded.
CounterFormatResult format_counter_name_info(
    std::string_view name, int value, const std::map<std::string, CounterStyle>& custom,
    const std::function<bool(std::string_view)>* image_available = nullptr);
CounterFormatResult format_inline_counter_style_info(
    const CounterStyle& style, int value, const std::map<std::string, CounterStyle>& custom,
    const std::function<bool(std::string_view)>* image_available = nullptr);
CounterFormatResult format_list_marker_info(
    ListStyleType type, std::string_view custom_name, int value,
    const std::map<std::string, CounterStyle>& custom,
    const CounterStyle* inline_style = nullptr,
    const std::function<bool(std::string_view)>* image_available = nullptr);

struct PropertyRegistration {
  std::string name;
  std::string syntax = "*";
  bool inherits = true;
  std::optional<std::string> initial_value;
  bool operator==(const PropertyRegistration&) const = default;
};

// Parsed descriptor-style at-rules stored for CSSOM/inspection. Descriptor
// names are lowercased; values preserve their original spelling (with URL
// references resolved against the stylesheet URL).
struct AtRuleDescriptor {
  std::string name;
  std::string value;
  bool important = false;
  bool operator==(const AtRuleDescriptor&) const = default;
};

struct PageRule {
  std::string selector;  // empty = default @page, or e.g. ":first", "wide:left"
  std::vector<AtRuleDescriptor> descriptors;
  size_t order = 0;
  bool operator==(const PageRule&) const = default;
};

struct FontFaceRule {
  std::vector<AtRuleDescriptor> descriptors;
  size_t order = 0;
  bool operator==(const FontFaceRule&) const = default;
};

struct FontFeatureValuesRule {
  std::string family;
  // Feature block name (@styleset, @swash, ...) -> descriptors.
  std::map<std::string, std::vector<AtRuleDescriptor>> blocks;
  size_t order = 0;
  bool operator==(const FontFeatureValuesRule&) const = default;
};

struct FontPaletteValuesRule {
  std::string name;  // dashed-ident (--name)
  std::vector<AtRuleDescriptor> descriptors;
  size_t order = 0;
  bool operator==(const FontPaletteValuesRule&) const = default;
};

struct ViewTransitionRule {
  std::vector<AtRuleDescriptor> descriptors;
  size_t order = 0;
  bool operator==(const ViewTransitionRule&) const = default;
};

struct PositionTryRule {
  std::string name;  // dashed-ident (--name)
  std::vector<AtRuleDescriptor> descriptors;
  size_t order = 0;
  bool operator==(const PositionTryRule&) const = default;
};

// An author stylesheet: parsed rules, @layer order and keyframe names.
class StyleSheet {
 public:
  bool register_property(PropertyRegistration registration);
  const std::map<std::string, PropertyRegistration, std::less<>>& property_registrations() const { return property_registrations_; }
  // Parses css and appends its rules. Uses a default 80x24 media context.
  void add_css(std::string_view css);
  // Parses css with an explicit media context; @import rules resolve through
  // external (absolute URL -> CSS text), relative to base_url.
  void add_css(std::string_view css, const MediaContext& media, const std::string& base_url = {},
               const std::map<std::string, std::string>* external = nullptr);
  // Legacy entry point: applies matching rules on top of st (no parent style).
  void apply(const Node& element, ComputedStyle& st) const;
  // Full cascade for one element: matched author rules, inline style, layers,
  // !important, CSS-wide keywords, custom properties and var().
  void apply_cascade(const Node& element, ComputedStyle& st, const CascadeContext& ctx,
                     std::string_view inline_style = {},
                     const std::vector<std::pair<uint32_t, uint32_t>>* prematched = nullptr) const;
  // Applies rules that target a pseudo-element on top of st (already the
  // element's computed style, with parent = &st).
  void apply_pseudo(const Node& element, ComputedStyle& st, PseudoElement pe, const CascadeContext& ctx,
                    const std::vector<std::pair<uint32_t, uint32_t>>* prematched = nullptr) const;
  bool empty() const { return rules_.empty(); }
  size_t rule_count() const { return rules_.size(); }
  const std::vector<StyleRule>& rules() const { return rules_; }
  // Background/background-image URLs of rules whose selectors match at least
  // one element in doc (used to avoid fetching unused stylesheet images).
  std::vector<std::string> used_background_urls(const Document& doc) const;
  // list-style-image URLs of rules whose selectors match at least one element
  // (including pseudo-element rules) in doc.
  std::vector<std::string> used_list_image_urls(const Document& doc) const;
  std::vector<std::string> used_counter_style_image_urls(const Document& doc) const;
  // content url() URLs of rules whose selectors match at least one element
  // (or its ::before/::after/::marker) in doc.
  std::vector<std::string> used_content_urls(const Document& doc) const;
  // Apps indices of author rules whose selectors can match element to out as
  // (rule index, selector index) pairs with the best specificity for each
  // rule. Keeps the cascade proportional to matching rules, not all rules.
  void matching_rules(const Node& element, const MatchState& state, PseudoElement target,
                      std::vector<std::pair<uint32_t, uint32_t>>& out, const CascadeContext* ctx = nullptr) const;
  bool has_pseudo_rules(PseudoElement target) const;
  // Bitmask of pseudo-class categories that depend on live form/focus state:
  // 1 = :checked/:indeterminate, 2 = :placeholder-shown/:valid/:invalid,
  // 4 = :focus-within. Zero when no rule uses any of them.
  unsigned live_state_mask() const {
    ensure_rule_index();
    return live_state_pseudo_;
  }
  bool has_live_state_classes() const { return live_state_mask() != 0; }
  bool has_container_queries() const {
    ensure_rule_index();
    return has_container_queries_;
  }
  const std::map<std::string, KeyframeRuleSet>& keyframes() const { return keyframes_; }
  const KeyframeRuleSet* find_keyframes(std::string_view name) const {
    const auto it = keyframes_.find(std::string(name));
    return it != keyframes_.end() ? &it->second : nullptr;
  }
  const std::map<std::string, CounterStyle>& counter_styles() const { return counter_styles_; }
  void register_counter_style(CounterStyle style) {
    std::string key = style.name;
    counter_styles_[std::move(key)] = std::move(style);
  }
  const std::vector<PageRule>& page_rules() const { return page_rules_; }
  const std::vector<FontFaceRule>& font_face_rules() const { return font_face_rules_; }
  const std::vector<FontFeatureValuesRule>& font_feature_values_rules() const { return font_feature_values_rules_; }
  const std::vector<FontPaletteValuesRule>& font_palette_values_rules() const { return font_palette_values_rules_; }
  const std::vector<ViewTransitionRule>& view_transition_rules() const { return view_transition_rules_; }
  const std::vector<PositionTryRule>& position_try_rules() const { return position_try_rules_; }
  const FontFeatureValuesRule* find_font_feature_values(std::string_view family) const {
    for (const FontFeatureValuesRule& r : font_feature_values_rules_) {
      if (r.family == family) return &r;
    }
    return nullptr;
  }
  const FontPaletteValuesRule* find_font_palette_values(std::string_view name) const {
    for (const FontPaletteValuesRule& r : font_palette_values_rules_) {
      if (r.name == name) return &r;
    }
    return nullptr;
  }
  const PositionTryRule* find_position_try(std::string_view name) const {
    for (const PositionTryRule& r : position_try_rules_) {
      if (r.name == name) return &r;
    }
    return nullptr;
  }

 private:
  friend struct CssParser;
  int intern_layer(const std::string& name);
  int anonymous_layer();
  void register_keyframes(KeyframeRuleSet ruleset) {
    std::string key = ruleset.name;
    keyframes_[std::move(key)] = std::move(ruleset);
  }
  void register_page_rule(PageRule rule);
  void register_font_face_rule(FontFaceRule rule);
  void register_font_feature_values_rule(FontFeatureValuesRule rule);
  void register_font_palette_values_rule(FontPaletteValuesRule rule);
  void register_view_transition_rule(ViewTransitionRule rule);
  void register_position_try_rule(PositionTryRule rule);
  void note_layer_order(int id, int order) {
    if (layer_order_.find(id) == layer_order_.end()) layer_order_[id] = order;
  }

  struct RuleIndexEntry {
    uint32_t rule = 0;
    uint32_t sel = 0;
  };
  struct RuleIndexHash {
    using is_transparent = void;
    size_t operator()(std::string_view s) const noexcept { return std::hash<std::string_view>{}(s); }
  };
  struct RuleIndexEq {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept { return a == b; }
  };
  using RuleIndexMap =
      std::unordered_map<std::string, std::vector<RuleIndexEntry>, RuleIndexHash, RuleIndexEq>;
  void rebuild_rule_index() const;
  void ensure_rule_index() const {
    if (indexed_rules_ != rules_.size()) rebuild_rule_index();
  }

  std::vector<StyleRule> rules_;
  mutable RuleIndexMap id_index_;
  mutable RuleIndexMap class_index_;
  mutable RuleIndexMap tag_index_;
  mutable RuleIndexMap attr_index_;
  mutable std::vector<RuleIndexEntry> other_index_;
  mutable size_t indexed_rules_ = 0;
  mutable uint32_t pseudo_mask_ = 0;
  mutable unsigned live_state_pseudo_ = 0;
  mutable bool has_container_queries_ = false;
  std::vector<std::string> layer_names_;
  std::map<std::string, int> layer_ids_;
  std::map<int, int> layer_order_;
  std::map<std::string, KeyframeRuleSet> keyframes_;
  std::map<std::string, PropertyRegistration, std::less<>> property_registrations_;
  std::map<std::string, CounterStyle> counter_styles_;
  std::vector<PageRule> page_rules_;
  std::vector<FontFaceRule> font_face_rules_;
  std::vector<FontFeatureValuesRule> font_feature_values_rules_;
  std::vector<FontPaletteValuesRule> font_palette_values_rules_;
  std::vector<ViewTransitionRule> view_transition_rules_;
  std::vector<PositionTryRule> position_try_rules_;
  uint32_t next_order_ = 0;
  int anonymous_layers_ = 0;
};

// Collects the rules of every <style> element (screen/all media) in document
// order into sheet. Legacy signature: default 80x24 media, no external sheets.
void collect_style_sheets(const Document& doc, StyleSheet& sheet);
// Full collection in document order: <link rel=stylesheet> (from external)
// and <style> elements, including @import resolution.
void collect_style_sheets(const Document& doc, StyleSheet& sheet, const MediaContext& media, const std::string& base_url,
                          const std::map<std::string, std::string>* external = nullptr,
                          const std::map<const Node*, std::string>* node_external = nullptr);

// Absolute http(s) URLs of <link rel=stylesheet> elements in tree order,
// resolved against the document base URL (<base href> honoured).
std::vector<std::string> collect_stylesheet_links(const Document& doc, std::string_view document_url);
// Resolves the document base URL, honouring a <base href> element.
std::string document_base_url(const Document& doc, std::string_view document_url);
// Text contents of every <style> element in document order.
std::vector<std::string> collect_inline_css_texts(const Document& doc);
// Absolute URLs of @import rules in css, resolved against base_url.
std::vector<std::string> collect_import_urls(std::string_view css, std::string_view base_url);
// Resolved absolute URLs referenced by mask/mask-image declarations (for
// fetching CSS mask images such as a wordmark logo).
std::vector<std::string> collect_mask_urls(std::string_view css, std::string_view base_url);
// Resolved absolute URLs referenced by background/background-image declarations.
std::vector<std::string> collect_background_urls(std::string_view css, std::string_view base_url);
// Resolved absolute URLs referenced by list-style-image/list-style declarations.
std::vector<std::string> collect_list_image_urls(std::string_view css, std::string_view base_url);
std::vector<std::string> collect_counter_style_urls(std::string_view css, std::string_view base_url);
// Resolved absolute URLs referenced by content url() tokens.
std::vector<std::string> collect_content_urls(std::string_view css, std::string_view base_url);

// Evaluates a media query list ("screen and (min-width: 600px), print").
bool media_query_matches(std::string_view query, const MediaContext& media);

// Base style for an element: inherited properties from parent, then the
// user-agent defaults for its tag. Call before applying author rules.
ComputedStyle ua_style(const Node& element, const ComputedStyle& parent);

// Applies HTML presentational-hint attributes (width/height/align/valign/
// bgcolor/text/color/font size/nowrap/border/dir/...) to st at the lowest
// author priority, before the author cascade. viewport sizes are in cells.
void apply_presentational_hints(const Node& element, ComputedStyle& st, int viewport_cols, int viewport_rows);

// Root style (the viewport / initial containing block).
ComputedStyle root_style();

}  // namespace btui::html
