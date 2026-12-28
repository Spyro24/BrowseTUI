# Missing CSS features in btui

Audit of the CSS engine against the CSS 2024 feature set. "Recognized" means the
parser accepts the syntax without discarding the rule; "ignored" means it is
stored as a known property/at-rule and has no effect on layout or painting.
Items listed here are either not parsed at all or are approximated well below
spec behaviour.

## At-rules

| Feature | Status |
| --- | --- |
| `@font-face` | ignored (no web fonts; `font-family` is ignored) |
| `@page` | ignored (no paged media) |
| `@property` | implemented for common typed syntaxes, inheritance control and initial values; validation is approximate |
| `@counter-style` | implemented for custom counter styles (cyclic, fixed, symbolic, numeric, alphabetic, additive and extends systems; symbols/additive-symbols/negative/prefix/suffix/pad/range/fallback descriptors, last valid descriptor wins, invalid descriptors ignored, loop detection, case-sensitive names, list markers and `counter()`/`counters()`), anonymous `symbols()` styles with string and `url()` image symbols (fetched via the stylesheet-image loader and drawn as marker art, falling back on load failure), and the predefined Counter Styles Level 3 styles: numeric scripts (arabic-indic, bengali, cambodian/khmer, cjk-decimal, devanagari, gujarati, gurmukhi, kannada, lao, malayalam, mongolian, myanmar, oriya, persian, tamil, telugu, thai, tibetan), additive armenian/upper-armenian/lower-armenian, georgian and hebrew, alphabetic hiragana/hiragana-iroha/katakana/katakana-iroha, fixed cjk-earthly-branch/cjk-heavenly-stem, disclosure-open/closed glyphs, Japanese/Korean/Chinese longhand styles and legacy aliases, ethiopic-numeric and nko-ordinal; `speak-as` behaviour remains missing |
| `@font-feature-values`, `@font-palette-values` | ignored |
| `@namespace` | implemented: default and prefixed declarations using string or `url()` values, last declaration wins, must follow `@charset`/`@import` and precede other rules/at-rules, per-stylesheet scoping across `@import`, prefix case sensitivity, type/universal/attribute selectors with default namespace, `prefix|`, `*|` and `|` forms, and namespace resolution inside `:is()`/`:where()`/`:not()`/`:has()`/nth-of arguments; attribute namespace matching is limited to the DOM's `xlink`/`xml`/`xmlns` prefixes |
| `@container` | implemented for size queries (`min-`/`max-`/`width`/`height`/`inline-size`/`block-size`, range syntax, `orientation`, `aspect-ratio`, `not`/`and`/`or`, nested parens, comma lists, named containers, `container` shorthand, `container-type: inline-size/size`), `style(--prop: value)` / `style(--prop)` queries, and container query units (`cqw`/`cqh`/`cqi`/`cqb`/`cqmin`/`cqmax` with viewport fallback); `scroll-state()` queries and writing-mode-relative `cqi`/`cqb` axes remain missing |
| `@scope` | start selectors, optional end limits, nested grouped blocks, and scoped `:scope` matching are enforced; cascade scope proximity and nested-root-relative starts are partial |
| `@starting-style` | parsed by unwrapping; treated as normal style rules instead of pre-transition state |
| `@view-transition`, `@position-try` | not parsed |
| `@charset` / stylesheet encoding | implemented for fetched stylesheets per CSS Syntax: BOM precedence (UTF-8/UTF-16LE/BE), HTTP Content-Type charset, strict initial `@charset "label";` in the first 1024 bytes (UTF-16 labels map to UTF-8, invalid/strictness failures fall through), referring document/stylesheet environment encoding across `@import`, then UTF-8; inline `<style>` uses the document encoding. Labels remain limited to the encodings btui can decode |
| `@keyframes` | keyframe blocks are parsed and stored (from/to/percentage selectors, comma lists, !important ignored, last definition wins, grouped inside matching at-rules); keyframes are not yet evaluated at runtime |
| `@document` / `-moz-document` | implemented: `url()` (exact match), `url-prefix()`, `domain()` (host and subdomains), `regexp()` (ECMAScript regex over the document URL, invalid patterns ignored) and `media-document()` (all/video/audio/image or media query); comma-separated predicate lists are OR-ed and matching rules are parsed in place |
| `@supports` | supports `not`/`and`/`or`, declaration tests, `selector()`, and rejects `font-tech()`/`font-format()`; no general function/value grammar support |
| `@media` | see Media queries |
| `@layer`, `@import` (layer/supports/media), `@media` | implemented |

## Selectors

Supported: type/universal/id/class/attribute (all operators, `i`/`s` flags),
descendant/child/adjacent/general-sibling combinators, `:root`, `:empty`,
`:first/last/only-child`, `:first/last/only-of-type`, `:nth-*` (including
`of S`), `:not/:is/:where/:has`, link/state/form pseudo-classes,
`:lang`, `:dir`, `:nth-child`, `::before`, `::after`, `::marker`, nesting
`&`.

Missing or not honoured:

- Column combinator (`||`) and shadow-piercing selectors.
- `:host`, `:host()`, `:host-context()`, `::slotted()`, `::part()`, `:state()`, `:blank`, `:local-link`, `:target-within`, `:active-view-transition`, `:has-slotted`.
- Pseudo-elements only partially rendered: `::first-line`, `::first-letter`, `::placeholder`, `::before`, `::after`, `::marker`, and `::file-selector-button` are applied; `::selection` and `::backdrop` are parsed but not rendered. File inputs show a styled button and a plain “No file selected” label; choosing files is not supported.
- `:nth-col()`, `:nth-last-col()`.
- `@scope` proximity ordering and complex nested-root-relative start selectors remain incomplete.
- Selector nesting inside `:is()`/`:where()` with relative selectors is limited to the supported subset.

## Cascade, inheritance, CSSOM values

- No user-origin stylesheet layer; only UA + author rules.
- No style-attribute presentational hint distinction beyond the hard-coded hints.
- Custom properties: `var()` substitution with fallback and inheritance works; `@property` registrations support common typed syntax validation, `inherits`, initial values, and programmatic registration through `CSS.registerProperty()` (validated name/syntax/inherits/initial value, duplicate registration conflict errors). Validation and type grammar are approximate; `env()` remains limited to fallback/default values, and typed `attr()` is resolved in regular property declarations but not inside custom property values.
- `all` and CSS-wide keywords are supported for known properties only.
- No `revert-layer` beyond the basic keyword handling (verify against layers in edge cases).

## Values, units, functions, colours

- Units missing: `rex`/`rch`/`ric`/`rcap` (approximated from root font size), `rlh` is mapped to the current em rather than the root line-height; `ch`/`ex`/`ic`/`cap` are all approximated as 8 px rather than real font metrics; `rem` is hard-coded to 16 px instead of the root element's font size; container query units (`cqw`/`cqh`/`cqi`/`cqb`/`cqmin`/`cqmax`) assume `horizontal-tb`.
- `vi`/`vb`/`s*`/`l*`/`d*` viewport units are approximated from the terminal cell grid; no virtual keyboard/small-large-dynamic distinction.
- Math functions: `calc()`, `min()`, `max()`, `clamp()`, `abs()`, `round()`, `mod()`, `rem()`, `sign()`, `sin()`, `cos()`, `tan()`, `asin()`, `acos()`, `atan()`, `atan2()`, `pow()`, `sqrt()`, `hypot()`, `log()`, and `exp()` are evaluated by the calc parser; `progress()`, `random()`, `calc-size()`, anchor functions (`anchor()`, `anchor-size()`), and `if()` remain missing. Advanced dimensional/type checking is approximate.
- `calc()` percentages are resolved eagerly against one base and cannot stay unresolved for layout-dependent resolution; `fr` is only allowed in grid track lists.
- `attr()` in CSS property values supports typed parsing (`<string>`, `<url>`, `<color>`, `<length>`, `<length-percentage>`, `<percentage>`, `<number>`, `<integer>`, `<angle>`, `<time>`, `<frequency>`, `<resolution>`), fallbacks (including nested `attr()`/`env()` and commas/functions) and HTML case-insensitive attribute lookup; missing/invalid values without fallback drop the declaration. The legacy `type(<string>, 'fallback')` syntax and `type(<length> | <percentage>)`/`type(<number> | <integer>)` unions are accepted; other attr() syntax not supported, `attr()` is not resolved in custom properties, and security-sensitive URL/origin restrictions (e.g. cross-origin attr() URL tainting) are not modelled. `env()` (safe-area insets etc.) remains missing beyond default/fallback values.
- Functions missing: `image-set()`, `cross-fade()`, `element()`, `paint()`, `src()`, `url()` inside `content` (target-counter/counters and leader/string are implemented).
- Colours: named/hex/`rgb`/`hsl`/`hwb`/`lab`/`lch`/`oklab`/`oklch`/`color()`/`color-mix()`/`light-dark()`/`currentColor`, basic relative rgb/hsl/hwb syntax, `contrast-color()`, approximate `device-cmyk()`, and legacy/system colour names resolve. `color-mix()` supports sRGB and sRGB-linear; perceptual interpolation spaces, full relative channel math, and hue interpolation methods remain incomplete.
- Gradients (`linear-gradient()`, `radial-gradient()`, `conic-gradient()`, and all repeating variants including `repeating-conic-gradient()`) parse into structured directions/shapes/sizes/positions, colour stops with positions and double-position stops, hints, `currentColor` and CSS-wide keywords, and serialize back to canonical CSS. They paint as background images and are used as masks, sampled at cell centres in sRGB; interpolation is sRGB only, and non-sRGB interpolation colour spaces, interpolation hints/position edge cases, `in <color-space>` syntax and per-layer mask geometry longhands remain approximate or unsupported. In non-image colour contexts gradients still collapse to an average colour.
- `light-dark()` always takes the first branch rather than following the colour scheme outside media contexts.

## Box model and painting

- `border-radius`: shorthand, four corner longhands, logical corner aliases, elliptical `x y` radii, `/` syntax, percentages (resolved against the border box at render time), clamping, CSS-wide keywords and computed style/CSSOM serialization are implemented. Cell-grid rendering clips cells outside the rounded border box via corner-ellipse tests at cell centres, shapes painted border corners with `╭╮╰╯`, and applies to background fills/image art, borders, outlines (expanded radii) and box-shadow shapes; sub-cell curvature and per-side glyph shaping beyond corner cells are approximate, and percentages inside math functions are rejected.
- `box-shadow`, `text-shadow`: `none` and comma-separated shadow lists (inset for box-shadow, 2–4 / 2–3 lengths, optional colour defaulting to currentColor, negative blur and percentages rejected) are parsed, inherit through CSS-wide keywords/copying and are exposed in computed style/CSSOM. Rendering approximates them with cell background colours: offsets/spread map to terminal cells, blur uses a linear alpha falloff, first shadow paints on top, outer box shadows skip the element's border box, and inset shadows tint the padding-box interior behind glyphs. Outer shadows cannot extend above or left of the element frame (clipped at row/col 0) and blur is not pixel-accurate.
- `background`: gradient layers and URL layers are recognised in `background`/`background-image` (first layer on top); per-layer repeat/position/size only partly honoured (the first layer drives colour/position/size/repeat), and `image-set()` is missing. `background-clip`, `background-origin`, `background-attachment`, `background-blend-mode` ignored. `background-repeat` collapses `space`/`round`/`repeat-x/y` to tiled/not-tiled. Background painting is coloured character art sampled at cell centres, not pixel-accurate.
- `filter`: colour functions (`grayscale()`, `sepia()`, `saturate()`, `hue-rotate()`, `invert()`, `opacity()`, `brightness()`, `contrast()`) in lists are applied as colour matrices/transforms and inherit through descendants; `blur()`, `drop-shadow()` and `url()` are accepted but not rendered. `backdrop-filter` not supported; nested opacity/filter groups and default terminal colours are approximate.
- `mix-blend-mode`, `isolation` ignored.
- `mask` / `mask-image`: a single `url()` or gradient layer is rendered as monochrome braille art (gradient masks threshold sampled alpha at >0.5 over 2x4 braille dots; URL masks keep their existing rendering); `mask-repeat`, `mask-position`, `mask-size`, `mask-mode`, `mask-composite`, `mask-origin`, `mask-clip` ignored; multi-layer masks use the first non-none layer and luminance masks are approximated by alpha.
- `clip-path`: basic shapes `circle()`, `ellipse()`, `polygon()`, `xywh()`, `inset()` and legacy `rect()`/`clip`, geometry box keywords and `clip-rule` are clipped per cell; `path()` is parsed/stored but not rasterised (conservative: no clipping), and `shape()`, `url()`, `round` radii, `basic-shape` animation/interpolation remain unsupported.
- `outline`: drawn as a box; `outline-style` variants are not rendered differently and `outline-offset` has limited effect; `outline-color: auto`/invert not modelled.
- `opacity`: effective opacity multiplies through ancestors and blends foreground/background/border/image colours against the nearest known painted backdrop; nested groups and default terminal colours are approximate, and fully transparent content is hidden.
- `z-index` orders overlay layers (positioned/float boxes) within their BFC, but there are no full stacking contexts, nested-context paint order, or `isolation` interaction.
- `object-fit` and `object-position` apply to `<img>` and `<video>` poster character art; inline SVG and other replaced elements do not use them yet.
- `aspect-ratio` supported for basic boxes but not as a general replaced-element constraint.
- `overflow: scroll`/`auto` behave like clipped boxes; no scrollable boxes, scrollbars, `overflow-clip-margin`, or overscroll behaviour.
- `display`: table-column / table-column-group not represented; `ruby`* display values collapse to inline; `math` maps to inline-block.
- Tables: no subgrid; `border-collapse` conflict resolution is simplified; `caption-side: block-start/block-end` unsupported (only top/bottom); no table cell fragmentation; no `border-spacing` per-axis edge cases.
- Grid: no subgrid, no named grid lines (`[name]` tokens skipped), no implicit named lines, no `fit-content()` argument sizing (treated as `auto`), no `masonry`; `grid-template`/`grid` shorthands support only a limited subset; `grid-auto-flow: dense` works.
- Flex: `flex-basis: content`, intrinsic sizing edge cases, and baseline alignment are approximate.
- Multicol: `column-span: all` breaks balanced column groups around full-width spans; no fragmentation/balancing across pages beyond the current simple column split; `column-fill` missing.
- Fragmentation: `break-before`/`break-after`/`break-inside`, `orphans`, `widows`, `box-decoration-break` ignored.
- Multicol/table/grid layout is cell-grid based, not full CSS box-sizing/fragmentation.
- Logical properties are aliased assuming horizontal-tb: `float: inline-start/end` and `clear` work, but logical properties do not follow `writing-mode`; logical border radii and `inset` variants are incomplete.
- `writing-mode` (vertical-rl/vertical-lr/sideways), `text-orientation`, `unicode-bidi` ignored (only `direction: rtl` with compact bidi reordering).
- `direction: rtl` only performs compact UAX#9 reordering (strong RTL/LTR runs, digits, neutrals, two embedding levels); full Unicode bidi algorithm, isolates/overrides, and bidi in all layout modes are missing.
- `position: absolute` uses the nearest positioned ancestor (relative/absolute/fixed/sticky) padding box, or the initial containing block; bottom resolution uses explicit ancestor height when known and falls back to viewport height for auto-height ancestors. `position: sticky` acts as a positioned containing block/stacking layer but its offsets are ignored (no scroll-aware sticking because scrolling is a whole-page line offset); `position: fixed` is pinned to the viewport during layout but scrolls with the page because scrolling is a whole-page line offset.
- `contain`, `content-visibility`, `will-change`, `zoom`, `scroll-behavior`, `scroll-margin`/`scroll-padding`, `scroll-snap-*`, `overscroll-behavior` ignored.
- `line-clamp` (and `-webkit-line-clamp` alias) supports integer max-lines with `…` truncation (no custom ellipsis strings).
- `hyphens` ignored (no hyphenation dictionaries).
- `text-wrap: balance/pretty` use a compact single-pass width search (no Knuth-Plass / full-paragraph scoring; `balance` caps at 10 lines).
- Text-decoration longhands (`text-decoration-color`, `text-decoration-style`, `text-decoration-thickness`, `text-underline-offset`, `text-decoration-skip-ink`) are parsed, inherited/propagated and exposed in computed style; terminal rendering approximates decoration colour and underline style via SGR 58 and 4:x, while thickness/offset are carried in cell-style metadata and skip-ink is recorded (the single-row terminal cell cannot paint multi-row decorations or cut ink).
- `text-emphasis`, `text-stroke`, `hanging-punctuation`, `initial-letter` missing/ignored.
- `font-family`, `font-stretch`, `font-size-adjust`, `font-kerning`, `font-feature-settings`, `font-variant` beyond `small-caps`, `font-synthesis`, `font-optical-sizing` ignored; only a rough size->cell map with bold/italic/small-caps and underline exists.
- `list-style-image` supports `none` and `url(...)` (longhand and `list-style` shorthand any-order parsing, inherited, matching-rule URL collection/resolution against the stylesheet, fetched through the image pipeline, drawn as a compact character-art marker with fallback to `list-style-type` and precedence over counter-style markers). `list-style-type` supports the built-in set (disc, circle, square, decimal, decimal-leading-zero, alpha/latin, roman, lower-greek, none), all predefined Counter Styles Level 3 styles (including CJK/ethiopic/armenian/georgian and disclosure glyphs), custom `@counter-style` names and anonymous `symbols()` styles (cyclic/numeric/alphabetic/symbolic/fixed with string and `url()` image symbols; numeric/alphabetic/additive image combinations are rejected per spec); image symbols are collected from referenced `@counter-style` rules and inline `symbols()` values, fetched through the image pipeline, drawn as character-art markers, and fall back to the next available symbol or the style fallback/decimal when an image fails to load.
- `content`: supports strings, `url()` images (fetched from matching rules and rendered as inline/block image art, resolved against the stylesheet), plain `attr()` strings and typed `attr(name type(<string>|<url>|<integer>|<number>), fallback)` with element attribute lookup (HTML case-insensitive names) and per-type fallbacks, `counter()`/`counters()` with built-in styles, custom `@counter-style` styles and `symbols()`, quotes, and `content: / "alt"` alternates (used as fallback text for unavailable content images), `target-counter()`/`target-counters()` (same-document URL-fragment targets with counter reset/increment/set and list-item values, built-in/custom/`symbols()` styles, nested joining), `leader()` line filling (dotted/solid/space/custom patterns), and `string()`/`string-set` (strings, `attr()`, `counter()`, `content()`, multiple assignments, first/start/last/first-except in document order); missing cross-document target URLs; in `content` only plain `attr()` strings and typed `attr()` for `<string>`/`<url>`/`<integer>`/`<number>` are supported (other types work in general property values); `counter-set` works (including on pseudo-elements).
- Transforms: `transform` lists parse and store `translate()`, `translateX/Y/Z()`, `translate3d()` (x/y), `scale()`, `scaleX/Y/Z()`, `scale3d()`, `rotate()`, `rotateX/Y/Z()`, `rotate3d()`, `skew()`, `skewX/Y()`, `matrix()`, `matrix3d()` and `none`; the individual `translate`/`rotate`/`scale` properties and `transform-origin` (keywords, lengths, percentages, z offset) are parsed, stored, copied and exposed in computed style. Rendering applies a cell-grid affine approximation by inverse-mapped nearest-neighbour sampling: 90/180/270-degree rotations and integer cell offsets map exactly where the grid allows, arbitrary angles sample the nearest cell, scale is nearest-neighbour, and cell aspect ratio is ignored. 3D z components/perspective are dropped (`rotateX`/`rotateY` use cosine scaling), `transform-box` is unsupported, percentages resolve at render time against the element border box (falling back to layout width when no box size exists), and singular matrices collapse the box. Malformed declarations preserve the previous value.
- `will-change`, `backface-visibility`, `perspective` ignored.

## Media queries

- `@container` evaluates size queries (`width`/`inline-size`/`height`/`block-size`, range syntax, `orientation`, `aspect-ratio`, `not`/`and`/`or`, nested parens, comma lists, named containers, `container` shorthand) and `style(--prop[: value])` queries against computed ancestor container styles with Kleene 3-valued logic; `scroll-state()` queries and non-`horizontal-tb` logical axes are not modelled.
- `@media` supports width/height/min/max, range syntax, orientation, aspect-ratio, resolution, colour bits, monochrome, grid, hover/pointer, prefers-color-scheme/reduced-motion/contrast/reduced-transparency/reduced-data, forced-colors, inverted-colors, scripting, update, display-mode, overflow-block/inline, dynamic-range, color-gamut, environment-blending, nav-controls, device-posture with static/forced values.
- Missing or unmodelled media features: `prefers-reduced-data` only static; `any-pointer`/`hover` are fixed; `color-gamut` only srgb; `video-color-gamut`; `monochrome`/`grid` static; `scan`; `light-level`; `pointer`/`hover` capability negotiation; `overflow-block`/`overflow-inline` from actual viewport; `scripting` from whether scripts are enabled; `display-mode` from actual display mode; `prefers-color-scheme` driven by media context only (not live OS/terminal theme changes unless re-layout is triggered); no media query change events.
- Media types: only `screen`, `all`, `print`, `not`/`only` handled; other types (`speech`, `tv`, `projection`, etc.) fall through as false.

## Animations, transitions, Web Animations

- `animation-*` and `transition-*` longhands and shorthands (`animation`, `transition`, `animation-name`, `animation-duration`, `animation-timing-function`, `animation-delay`, `animation-iteration-count`, `animation-direction`, `animation-fill-mode`, `animation-play-state`, `animation-timeline` tokens, `animation-range-start`/`end` tokens, `transition-property`, `transition-duration`, `transition-timing-function`, `transition-delay`, `transition-behavior`) are parsed and stored on computed styles (seconds/ms conversion, comma lists with cyclic effective-value helpers, ease/linear/steps()/cubic-bezier timing functions, infinite iterations, CSS-wide keywords and `all` copying). Runtime keyframe evaluation, interpolation, transitions between style changes, and animated painting are not implemented.
- `@keyframes` blocks are stored in the stylesheet (normalized `0%`..`100%` offsets/selectors per keyframe rule, declarations with `!important` dropped, last same-name definition wins).
- No `element.animate()`, `getAnimations()`, `Animation`/`KeyframeEffect` APIs, Web Animations timeline, or scroll-driven animations.
- No CSS transitions on pseudo-class/style changes.
- No CSS motion path (`offset-path`, `offset-distance`, `offset-rotate`, `offset-anchor`).
- No View Transitions CSS/API.

## CSSOM and CSS-in-JS APIs

- `document.styleSheets`/`CSSStyleSheet` discovery for style and stylesheet link elements, rule insertion/deletion/replacement, `CSSRuleList`/`StyleSheetList` (`item()`/`length`), `CSSRule` constants on constructor and prototype, and the `CSSRule` subclass hierarchy (`CSSStyleRule`, `CSSImportRule`, `CSSMediaRule`, `CSSSupportsRule`, `CSSLayerBlockRule`, `CSSContainerRule`, `CSSScopeRule`, `CSSKeyframesRule`, `CSSKeyframeRule`, `CSSFontFaceRule`, `CSSPageRule`, `CSSPropertyRule`, `CSSCounterStyleRule`, `CSSNamespaceRule`) are present. Live declaration/selector/keyframe/font-face/page/grouping rule edits and `@keyframes` `appendRule`/`deleteRule`/`findRule` persist to owning `<style>` sheet text. Edits to linked sheets, constructable/adopted sheets (`adoptedStyleSheets`), and their connection to layout remain incomplete.
- `CSS.escape()` and parser-backed `CSS.supports()` are available. `window.matchMedia()` uses the CSS media matcher and reports change events on viewport updates; change listeners and window resize events are supported. User preference media features remain fixed to the terminal defaults. `getComputedStyle()` applies the existing cascade for common properties and `::before`/`::after`/`::marker` through a read-only declaration view; exhaustive computed-value serialization and some terminal color/geometry precision remain open. `CSS.registerProperty()` validates and stores custom property definitions (name/syntax/inherits/initial value, duplicate registration errors) and feeds computed custom property resolution. CSS Typed OM (`CSSUnitValue` etc.) remains missing.
- `element.style` supports `cssText`, `getPropertyValue`, `setProperty` (including `!important` priority), `removeProperty`, `item`, `length`, and camelCase accessors covering the engine's recognized property families, including animation/transition, layout, masks, and vendor-prefixed transform/transition/animation aliases. Custom properties are supported through `getPropertyValue`/`setProperty`; bracket access such as `style['--x']` is not implemented. Future parser property additions still require updating the JS accessor list.
- No `@import` dynamic loading via CSSOM and no `<link>` load/error sheet APIs beyond the loader; `CSSStyleSheet.disabled` toggles the owner `<style>`/`<link>` `disabled` attribute and disabled sheets are skipped by the cascade and layout.
- No `ResizeObserver`/`IntersectionObserver`-driven CSS, no `@media` listeners, no `CSS highlighting`/`CustomHighlight`.

## Non-CSS gaps that affect CSS fidelity

- No real font stack, glyph metrics, or font loading: sizing/spacing for `ch`/`ex`/`cap`/`lh`, `line-height`, bold/italic synthesis is approximate.
- Cell-grid rendering limits sub-cell positioning, sub-cell borders and radius curvature, fractional transforms, gradients, shadows, and approximate opacity/group blending.
- Scrolling is a whole-page line offset, so fixed/sticky/scroll-snap/anchor behaviour cannot match a scrolling viewport.
