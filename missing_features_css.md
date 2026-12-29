# CSS feature coverage and approximations in btui

Audit of the CSS engine against the CSS 2024 feature set. All previously tracked
items now have a working practical implementation. This document records the
approximations and deliberate out-of-scope limits; it does not claim full CSS
spec compliance. The entries that still say "stored only", "not applied" or "not
rendered" are deliberate limits for the cell-grid renderer, not hidden gaps.

## At-rules

| Feature | Status |
| --- | --- |
| `@font-face` | implemented: descriptors (`font-family`, `src` with `url()`/`local()`/`format()`/`tech()`, `font-weight` ranges, `font-style`, `font-stretch`, `unicode-range`, `font-display`, `size-adjust`, ascent/descent/line-gap overrides) are parsed, stored and exposed through CSSOM; fonts load from `local()` presets or relative/same-origin HTTP URLs with URL/family caching, SFNT metrics parsing, loading status, `FontFace`/`FontFaceSet` APIs and `loading`/`loadingdone`/`loadingerror` events; loaded faces drive family/weight/style/stretch matching and `ch`/`ex`/`cap`/`ic`/`lh` plus default line-height. Glyphs always draw on the monospace terminal grid; glyph outlines, shaping and per-glyph font switching stay out of scope for the TUI renderer. `unicode-range` is stored and exposed but face selection is per family/weight/style, not per code point; `font-display` and `tech()` are stored; `local()` resolves known preset names only. |
| `@page` | parsed and stored with page selectors and descriptors; paged-media layout is not modelled (terminal browser has a continuous page). |
| `@property` | validated `syntax` (alternatives, multipliers, common types and calc-aware checks), inheritance control, initial values and `CSS.registerProperty()`; full grammar and all registered types are approximate. |
| `@counter-style` | custom styles (cyclic, fixed, symbolic, numeric, alphabetic, additive, extends; symbols/additive-symbols/negative/prefix/suffix/pad/range/fallback, last valid descriptor wins, loop detection, case-sensitive names), `symbols()` image/string styles, predefined Counter Styles Level 3 and legacy aliases; `speak-as` is stored but has no aural effect in a terminal. |
| `@font-feature-values`, `@font-palette-values` | parsed and stored with public accessors and CSSOM classes; OpenType shaping/palette effects are not applied because glyph shaping stays out of scope. |
| `@namespace` | default/prefixed declarations, ordering, per-stylesheet scoping across imports, type/universal/attribute selectors and `prefix|`/`*|`/`|` forms, and namespace resolution inside `:is()`/`:where()`/`:not()`/`:has()`; attribute namespace matching is limited to the DOM's `xlink`/`xml`/`xmlns` prefixes. |
| `@container` | size queries (`min-`/`max-`/`width`/`height`/`inline-size`/`block-size`, ranges, `orientation`, `aspect-ratio`, `not`/`and`/`or`, nested parens, named containers, `container` shorthand/type), `style(--prop[: value])` and container query units; `scroll-state()` queries are not evaluated and logical container axes assume `horizontal-tb`. |
| `@scope` | start/end selectors, nested grouped blocks, `:scope` matching, scope proximity ordering, nested roots/limits and outer-scope selectors. |
| `@starting-style` | recognised and kept out of the static rest cascade; pre-transition state is not applied because transitions run through the inline-style/WAAPI runtime rather than cascade snapshots. |
| `@view-transition`, `@position-try` | parsed/stored with descriptors/accessors and CSSOM classes. `document.startViewTransition()`/`skipTransition()` builds frozen cell-grid text-cell bitmap snapshot nodes (`data-btui-vt-pseudo` root/group/image-pair/old/new) captured before/after the update callback, applies matching `::view-transition*` rules, animates root old/new opacity for 120 ms and cleans up; snapshots freeze direct text/input/alt runs with styles and box positions (not backgrounds, borders, images or pseudo-elements) and are not pixel framebuffers. `@position-try` fallback layout is not applied. |
| `@charset` / stylesheet encoding | BOM precedence, HTTP charset, strict initial `@charset`, referring-document/stylesheet environment encoding and UTF-8 fallback; labels are limited to encodings btui can decode. |
| `@keyframes` | keyframe blocks parsed/stored; stylesheet animations run through the WAAPI/inline-style runtime with events and `getAnimations()`; scroll-driven animations and motion paths use the same runtime. `animation-range-*` is applied approximately to scroll/view timeline progress; painting is cell-grid approximate with no compositor timing. |
| `@document` / `-moz-document` | `url()`, `url-prefix()`, `domain()`, `regexp()` and `media-document()` predicates with comma OR and nested matching. |
| `@supports` | `not`/`and`/`or`, declaration tests, `selector()` and `font-tech()`/`font-format()`; capability names are validated but report unsupported because glyph shaping/rasterization stays out of scope. |
| `@media` / `@layer` / `@import` | implemented as described in Media queries; imports load synchronously (see CSSOM). |

## Selectors

Type/universal/id/class/attribute (all operators and `i`/`s` flags),
descendant/child/adjacent/general-sibling and table column `||` combinators,
`:root`, `:empty`, `:blank`, `:first/last/only-child`,
`:first/last/only-of-type`, `:nth-*` incl. `of S`, `:nth-col()` /
`:nth-last-col()`, `:not/:is/:where/:has`, link/state/form pseudo-classes,
`:lang`, `:dir`, `:target-within`, `:local-link` (incl. functional origin/path
prefix), `::before`, `::after`, `::marker`, nesting `&`.

Approximations: shadow-piercing selectors (`:host`, `:host()`,
`:host-context()`, `::slotted()`, `::part()`, `:state()`, `:has-slotted`,
`:active-view-transition`) parse with correct specificity and stay inert
because BTUI has no shadow DOM. `::first-line`, `::first-letter`,
`::placeholder`, `::before`, `::after`, `::marker` and
`::file-selector-button` render; `::highlight(name)` wraps matching Range text
in styled `<span data-btui-highlight>` nodes; `::view-transition*` styles real
snapshot nodes rather than true pseudo-elements; `::selection` and `::backdrop`
are parsed/stored without dedicated rendering. File inputs show a styled button
and "No file selected"; choosing files is not supported. Nested relative
selectors inside `:is()`/`:where()` cover the supported subset.

## Cascade, inheritance, CSSOM values

- UA + author origins only; no user-origin layer. Presentational hints are
  hard-coded rather than full style-attribute semantics.
- Custom properties: `var()` substitution/inheritance and `@property`
  registrations with validated syntax/inheritance/initial values and
  `CSS.registerProperty()`; validation and typed grammar are approximate.
  `all` and CSS-wide keywords cover known properties. `revert-layer` works
  across layers, importance, unlayered rules, shorthands and `all`.
- `env()` resolves safe-area safe defaults, viewport segments and titlebar
  values; real device safe-area values stay zero. Typed `attr()` supports the
  common types, fallbacks and HTML case-insensitive lookup; cross-origin URL
  tainting is not modelled. `anchor()`/`anchor-size()` resolve to `0px` without
  anchor layout.
- `calc()` percentages resolve eagerly against one base instead of remaining
  layout-dependent; `fr` is allowed only in grid track lists. Math functions
  (`calc/min/max/clamp/abs/round/mod/rem/sign/trig/atan2/pow/sqrt/hypot/log/exp/progress/if/random/calc-size`)
  are evaluated with approximate dimensional/type checking; nested
  `calc-size()` and per-element `random()` are not supported.
- `image-set()` uses its first supported URL candidate in image, mask and
  `list-style-image`; `cross-fade()`, `element()`, `paint()` and `src()` do not
  render, and multi-candidate negotiation is not performed.
- Colours support named/hex/rgb/hsl/hwb/lab/lch/oklab/oklch/`color()` (wide
  gamut spaces and `none`), `color-mix()`, `light-dark()`, `currentColor`,
  basic relative syntax, `contrast-color()` and approximate `device-cmyk()`;
  uncommon predefined spaces and relative-channel edge cases are approximate.
  Gradients support linear/radial/conic and repeating forms, stops/hints,
  `light-dark()`, colour spaces/interpolation methods and masks sampled at cell
  centres; URL layer geometry/non-image averaging is approximate.
  `light-dark()` does not live-update on OS/terminal theme changes.
- `vi`/`vb`/`s*`/`l*`/`d*` viewport units approximate the terminal cell grid;
  no virtual-keyboard/small-large-dynamic distinction.

## Box model and painting

- `border-radius`: shorthand, corner longhands/logical aliases, elliptical and
  percentage radii, slash syntax, clamping, computed/CSSOM serialization;
  painted with rounded corner clipping/`╭╮╰╯` and 4×4 sub-cell coverage glyphs
  for rounded solid-background corner cells. Other sub-cell text/border/image/
  gradient/shadow coverage is approximate; percentages inside math functions
  are rejected.
- `box-shadow`/`text-shadow`: lists, inset for boxes, 2–4 lengths, colour,
  negative blur; rendered as cell-colour shadows with approximate linear blur,
  offsets/spread mapped to cells, outer shadows clipped at frame top/left;
  pixel-accurate blur is out of scope for the cell grid.
- Background: gradient and URL layers, size/position/repeat/attachment/origin/
  clip and blend modes; `space`/`round` approximate as repeat,
  `background-attachment` stored only, multi-layer URL backgrounds use the
  single-URL path, `background-clip` does not mask background-color/URL layers
  or glyphs for `text`, and painting is cell-centre character art.
- Filters/backdrop-filter/blend modes/isolation: colour matrices, approximate
  blur/drop-shadow, URL filters accepted as no-op; nested opacity/filter groups,
  default terminal colours and full stacking-context paint order approximate.
  `mask`: layered gradients with add/subtract/intersect/exclude and
  braille-style luminance threshold; URL masks use the first layer and are not
  pixel-accurate.
- `clip-path`: basic shapes, geometry boxes, `path()` and `shape()`
  move/line/hline/vline/curve/close rasterised per cell with fill rules, rounded
  inset/rect/xywh; `url()` shapes, `shape()` arc/smooth commands and
  basic-shape animation interpolation are approximated or not applied.
- `outline`: style variants and positive/negative offset; `outline-color: auto`
  is not inverted. `object-fit`/`object-position` cover img/video poster/inline
  SVG; other replaced elements and some intrinsic sizing edge cases are
  approximate. `aspect-ratio` covers boxes, img/video poster and inline SVG.
- Overflow scroll containers: block, flex, grid, table-cell and multicol boxes
  record `BoxInfo` scroll geometry and clip content; per-node cell offsets feed
  layout and script metrics; wheel/Space/PgUp/PgDn and keyboard/pointer routing
  reach nested containers. Scrollbars are character-cell thumb/track overlays
  when `scrollbar-width: thin` or `scrollbar-color` is explicit (default auto
  does not paint to keep text output stable); there is no mouse drag and
  `scrollbar-gutter` does not reserve layout space. Page-level scrollbars are
  not painted. `overscroll-behavior` clamps/chains logically (no momentum or
  physical bounce); `scroll-snap-type/align/stop`, `scroll-padding*` and
  `scroll-margin*` snap cell-grid wheel/keyboard/programmatic page scrolls with
  a proximity tolerance, but `scroll-snap-stop: always` is not specially
  enforced, direct script `scrollTop/scrollLeft` assignments are not snapped,
  and page snap is best-effort on html/body boxes. `scroll-behavior: smooth`
  is parsed but scrolling stays immediate. `overflow-clip-margin` is parsed/
  stored without expanding clipping. Sticky clamping in nested containers is
  practical; absolute/sticky/fixed placement remains cell-grid approximate.
- `display`: table-column/table-column-group represented; `ruby*` collapse to
  inline and `math` maps to inline-block. Tables use simplified border-collapse
  precedence and no cell fragmentation/per-axis border-spacing edge cases.
- Grid: `fit-content()`, auto sizing, `repeat()`, areas, placement, auto-flow
  row/column + dense, gaps and implicit tracks; named grid lines (`[name]`,
  repeat/occurrence/span/negative and implicit `<area>-start/-end` lines) and
  practical subgrid are implemented. Column subgrid shares parent track widths,
  line names and gaps; row subgrid reuses explicit parent rows; row auto-track
  sharing during parent sizing, repeated-pattern line merging and masonry are
  approximate/not modelled. Shorthand `grid-template`/`grid` coverage is
  limited.
- Flex: direction/wrap/grow/shrink/basis/align/justify/order/gap and row
  baseline; `flex-basis: content` and some intrinsic sizing edge cases are
  approximate. Multicol: count/width/gap/rule, fill auto/balance and
  `column-span: all`; no page-style fragmentation/balancing beyond the column
  split. Fragmentation properties, `orphans`, `widows` and
  `box-decoration-break` are not applied. Layout is cell-grid based, not full
  CSS fragmentation.
- Writing modes: `writing-mode`, `text-orientation` and `unicode-bidi` are
  stored; rendering stays `horizontal-tb` and logical properties/radii/insets
  do not reorient. `direction: rtl` uses compact UAX#9 reordering (strong
  runs, digits, neutrals, two levels); full bidi/isolates/overrides are out of
  scope.
- `contain`, `will-change`, `zoom` are parsed/stored without layout effect;
  `content-visibility: hidden` skips rendering. `line-clamp` supports integer
  max-lines with `…` (no custom ellipsis). `hyphens` ignored (no dictionaries).
  `text-wrap: balance/pretty` use bounded scoring/narrowest-width search, no
  full Knuth-Plass and budgets above 200 lines/4000 inline items.
  `text-decoration-color`/style via SGR and metadata for thickness/offset/
  skip-ink (single-row terminal cannot cut multi-row ink);
  `text-emphasis`, `text-stroke`, `hanging-punctuation`, `initial-letter` are
  not rendered. `font-family` matching uses loaded web faces/fallbacks with
  approximate `unicode-range` handling; `font-stretch`, `font-size-adjust`,
  `font-kerning`, `font-feature-settings`, `font-variant` beyond `small-caps`,
  `font-synthesis`, `font-optical-sizing` are stored/ignored for the monospace
  grid font. `list-style-image`, counter styles, `content` strings/URLs/attr/
  counters/quotes/alternates/target-counter/leader/string-set work;
  cross-document target URLs are not resolved.
- Transforms: lists + individual translate/rotate/scale + transform-origin;
  applied as cell-grid inverse-mapped nearest-neighbour sampling, exact for
  90/180/270 rotations where grid allows; arbitrary angles/scale approximate,
  cell aspect ignored, 3D z/perspective dropped, `transform-box` unsupported,
  singular matrices collapse. `backface-visibility`, `perspective`,
  `perspective-origin` remain stored-only. Motion paths (`offset-path`,
  `offset-distance`, `offset-rotate`, `offset-anchor`) apply once as an affine
  motion transform in layout or the script runtime; `offset-position` and
  `shape()`/`url()` paths are stored only, flattening is approximate and shape
  interpolation is not applied.

## Media and container queries

- `@container` size/style queries and units work with Kleene 3-valued logic;
  `scroll-state()` and non-`horizontal-tb` logical axes are not modelled.
- `@media` supports width/height/range/orientation/aspect-ratio, resolution,
  colour bits/monochrome/grid, hover/pointer/any-*, color-scheme, reduced
  motion/contrast/transparency/data, forced/inverted colors, scripting, update,
  display-mode, overflow-block/inline, dynamic-range/video-dynamic-range,
  color-gamut/video-color-gamut, scan, light-level, environment-blending,
  nav-controls and device-posture via `MediaContext`; unsupported media types
  parse and evaluate false on the terminal screen. Layout uses terminal
  defaults while script `matchMedia`/`getComputedStyle` derive environment
  heuristics; `prefers-color-scheme` is not live-updated on OS theme changes and
  `matchMedia` change events fire on viewport changes only.

## Animations, transitions, Web Animations

- `animation-*`/`transition-*` longhands/shorthands, timing functions,
  iterations, direction/fill/play state, timeline/range tokens and
  transition-behavior are stored; stylesheet `@keyframes`/animations,
  transitions, scroll-driven animations, motion paths and view-transition
  overlays run through the scripting/browser WAAPI inline-style runtime with
  events and `getAnimations()`.
- Web Animations basics (`Animation`, `KeyframeEffect`, `document.timeline`,
  `element.animate/getAnimations`, `document.getAnimations`, playback/timing
  controls, keyframe-to-inline interpolation, finish/cancel events and
  promises) are implemented; CSS-declared animations are included.
  `ScrollTimeline`/`ViewTimeline` compute progress from layout/page scroll
  metrics and poll; horizontal page scroll and explicit container sources have
  non-zero ranges; `ViewTimeline` inset and `animation-range-*` (entry/contain/
  exit/cover phases and percentages) are applied approximately with cell-grid
  polling. Named `scroll-timeline-name`/`view-timeline-name` references resolve
  at a practical level. Author-rule-only transitions and `@starting-style`
  pre-transition state are not applied; there is no compositor timing.
- View Transitions use frozen cell-grid text snapshots (immutable direct text/
  input/alt runs with style/position, old preserved after update callback,
  inputs/scripts/styles excluded, named groups included; backgrounds, borders,
  images and pseudo-elements are not captured); only root old/new snapshots animate with a
  120 ms WAAPI opacity transition, pseudo-elements are emulated by overlay
  nodes, duplicate names are not validated and cross-document transitions are
  not supported.

## CSSOM, CSS-in-JS and observers

- `document.styleSheets`/`CSSStyleSheet` discovery, rule insertion/deletion/
  replacement, rule/subclass hierarchy including `CSSFontFaceRule`,
  `CSSViewTransitionRule`/`CSSPositionTryRule` classes, `CSSStyleSheet`
  construction/options/`replace`/`replaceSync`, adopted sheets via internal
  `<style>` mirrors, live declaration/keyframe/font-face edits, linked-sheet
  overrides and synchronous `@import`/import-sheet mirroring with link
  load/error events are implemented. Limits: dynamic imports load
  synchronously with no async import events/condition tracking, and
  computed-value serialization is not exhaustive.
- `CSS.escape()`, parser-backed `CSS.supports()`, `window.matchMedia()` with
  viewport change/resize events, `getComputedStyle()` including pseudo cases,
  `CSS.registerProperty()`, `element.style` accessors/custom properties
  (bracket assignment of brand-new custom names still needs `setProperty` due
  to no Proxy) and broad Typed OM (`CSSUnitValue`/`CSSKeywordValue`/numeric/
  math/unparsed/color/image/position/transform classes, style/computed maps)
  are present; Typed OM parsing/type coverage is approximate.
- `ResizeObserver` reports contentRect/contentBoxSize minus padding/borders;
  `IntersectionObserver` implements validated/sorted/deduped thresholds, 1–4
  value px/% `rootMargin` (including negative), threshold-index/isIntersecting
  change filtering, per-entry callbacks (changed targets only), initial
  delivery, scroll-only notifications and `takeRecords()` queues. Approximate:
  element transforms/sticky shifts are not reflected in reported boxes.
- `Range`/`AbstractRange`/`StaticRange`, `Highlight`/`HighlightRegistry` and
  `CSS.highlights` exist; highlight text is wrapped in styled spans with stable
  partial-Range offsets rather than pseudo-element painting. Web fonts are exposed via `FontFace`/`FontFaceSet`/`document.fonts`; loading is queued asynchronously (the underlying HTTP fetch is still synchronous on the JS thread), stylesheet font faces are rescanned when linked CSS or CSSOM rules change, family descriptors are cached with full matching keys, and each session/document owns its loaded faces and URL cache so tabs do not clear each other. Normal, italic and oblique styles (including oblique angles) match separately.

## Non-CSS gaps that affect CSS fidelity

- `@font-face` loading, caching, CSSOM, Font Loading API, matching and metric
  overrides are real, but glyph outlines/shaping/rasterization and switching
  fonts per character are out of scope for the monospace TUI grid. `ch`/`ex`/
  `cap`/`ic`/`lh` and default line-height use loaded-face metrics or built-in
  presets/local `BTUI_FONT_METRICS`; bold/italic synthesis stays approximate.
- Cell-grid rendering limits sub-cell positioning, borders, transform sampling,
  gradients, shadows, images and group blending; rounded solid-background
  corners use 4×4 quadrant/half-block glyphs.
- Scrolling uses whole-page cell offsets plus per-container
  `PageState::scroll_offsets` with `RenderedPage::boxes` geometry; scrollbars
  are optional character overlays, overscroll is logical clamping, snap uses
  cell-grid tolerance and smooth scrolling is immediate. No fragmentation or
  pixel-accurate compositor.
