# BTUI — feature parity matrix (living definition of done for v1.0)

Every row is either **in target** (`todo` / `partial` / `done`) with the release that
delivers it, or belongs to the **External boundary** at the bottom (things that are
proprietary or live outside the browser). Update this file in the same commit as the
release that changes a row. Sources of truth for "done": the relevant milestone gate in
`PLAN.md` §13 plus the spec-suite pass rates listed below the table.

Status values: `todo` · `partial` · `done`

| Area | v1.0 target (PLAN.md) | Status | Release | Notes |
|------|-----------------------|--------|---------|-------|
| HTML tree construction & DOM | WHATWG HTML complete, DOM Living Standard | partial | v0.1 → v0.5 | v0.1 (M3+): charset sniffing (HTTP/BOM/meta/windows-1252 fallback, 26 single-byte encodings, UTF-8/UTF-16), full entity set, WHATWG tokenizer and full tree construction (active formatting + adoption agency, foster parenting, templates + selectedcontent, SVG/MathML foreign content with tag/attribute case adjustment, fragment parsing, quirks modes) — official html5lib tree-construction suite 1792/1792 tests, 3549/3549 runs (3 scripted files skipped); visible-text extraction, own XML parser, text-symbol SVG renderer (braille / full blocks + overlaid `<text>`); M4/M5: own CSS subset and layout engine, clickable links, live form controls (text, password, textarea, checkbox, radio, select, submit, reset, button, hidden) with GET / urlencoded POST submission and reset (early M7), with text edits, caret movement and focus changes updating control runs in place instead of re-laying out; HTML semantics: presentational attributes (dir, body bgcolor/text, font color/size, table/td/tr width/height/bgcolor/border/valign/nowrap, cellpadding/cellspacing, img align, hr width/color/align), `<details>/<summary>` disclosure with marker, `<ruby>/<rt>/<rp>`, `<q>` quotes, `<ol reversed>` / `<li type>`; DOM APIs, scripting, shadow DOM, cookies and the full CSS engine still open |
| Shadow DOM, custom elements, templates | complete | todo | v0.5 / v0.7 | |
| CSS core (selectors, cascade, box model, flex, tables, floats, positioning) | CSS 2024: layout-affecting subset | partial | v0.2 | M4+ CSS engine: UA sheet, `<style>` + inline + external `<link rel=stylesheet>` with recursive `@import` (size/count/time guards), `@media`/`@supports`/`@layer`, CSS nesting, custom properties/`var()` with cycles, full selectors (attribute operators/flags, ` `, `>`, `+`, `~`, `:root`, `:empty`, `:first/last/only-child/of-type`, `:nth-*`, `:not/:is/:where/:has`, link/state/form pseudo-classes, `:lang`, `:dir`, `::before/::after/::marker`), specificity with `:where`/`:is`/`:not`/`:has`, `!important`, layers, CSS-wide keywords and `all`, colours (all named/hex/rgb/hsl/hwb/lab/lch/oklab/oklch/color/currentColor/light-dark), `calc/min/max/clamp`, logical properties (matched rules are indexed by rare selector, `:is()`/`:where()` and attribute buckets so large sheets do not scan every rule per element; linked stylesheets load on a parallel worker pool with images, update the displayed document progressively, and coalesce subresource re-layouts until loading finishes; cached selector/rule matching and computed styles keep re-layouts fast); typography (font-size mapping, shorthand, line-height, letter/word-spacing, transform, decoration, visibility, opacity/grayscale dim, white-space, text-indent, tab-size), boxes (width/height/min/max, aspect-ratio, margin/padding all sides + auto, box-drawing borders, background fill, box-sizing, overflow visible/hidden/clip clipping + ellipsis, clip-path inset/rect and legacy clip rect hiding, CSS mask/mask-image URLs fetched and drawn, inline-block boxes with borders/background, font-size emphasis mapping), flex (direction/wrap/grow/shrink/basis/align/justify/order/gap), grid (fixed/percent/fr/auto/minmax incl. minmax(min, fr), repeat auto-fill/fit, areas, line/span placement, auto-flow row/column + dense, gaps), tables (display:table/row/cell/caption, styled table boxes with width/border/background, border-collapse/border-spacing x+y, colspan/rowspan cell grid (rowspan=0 spans the rest), caption-side top/bottom, vertical-align top/middle/bottom in cells, empty-cells: hide, table-layout: fixed, column width distribution, cellpadding/cellspacing, cell/row/table backgrounds), floats and clear (left/right float placement, line shortening, clear/`<br clear>`, BFC containment in cells/flex/grid items/inline-blocks/floats, tables and BFC roots drop below active floats), out-of-flow absolute and fixed overlays (absolute anchors at the current block content origin with left/right/top/bottom insets, absolute children of flex/grid items and deferred block boxes, fixed pins to the viewport origin in the rendered page, sticky behaves static), outline painting, multicol (column-count, column-width, column-gap, column-rule, line-balanced columns), grid-auto-columns/grid-auto-rows for implicit tracks, lists (all types, start/value/reversed, `<li type>`, ::marker content/style, inside/outside), counters/quotes/content, relative offsets, `direction: rtl` with compact UAX#9 bidi reordering in LTR and RTL flows (strong RTL runs, LTR runs, digits, neutrals, two embedding levels), translate transforms, two-pass form-state styles, cell-grid block/inline layout, flex/grid items lay out widgets, details, forms, links and masked boxes through their item path, escape-aware CSS comment/split/selector scanning, pre, inline SVG art. viewport units (`vw`/`vh` from the layout viewport), CSS escapes in generated content (hex escapes, line continuations), transparent borders reserving space without painted glyphs, inline `li` items with generated content, floated list items plus float margins in placement/width, one-line inline images sharing a text line, table minimum-content column sizing (falling back to proportional shrink when tighter than the sum of minima), bare `selector(...)` in `@supports`. Open: subgrid, column-span, full bidi/writing modes, absolute positioning relative to the nearest positioned ancestor, fixed elements pinned during scroll, non-translate transforms, CSS animations/transitions |
| CSS grid, multicol, bidi, logical props | complete | partial | v0.5 | grid (fr/minmax/repeat/areas/auto-flow row+column/dense, gaps, auto sizing, grid-auto-columns/rows), multicol columns (column-count/width/gap/rule), compact UAX#9 bidi reordering in RTL flows, and logical properties are in the core engine; subgrid, column-span fragmentation and full bidi/writing modes still open |
| CSS animations, transitions, Web Animations | complete | todo | v0.2 → v0.5 | cell-affecting properties only (PLAN §7.6) |
| CSS media & container queries | complete | partial | v0.2 / v0.5 | `@media` (width/height/min/max, orientation, media types, `not`/`and`/`or` lists, screen/all vs print), `@supports` property and selector tests (including bare `selector(...)` / `font-tech(...)` / `font-format(...)` conditions), media-qualified `<link>` and `@import`, external stylesheet fetching from `<link>` and inline `<style>@import`; all linked stylesheets are fetched and each link's media query is evaluated per layout viewport on resize; container queries and full range/feature coverage still open |
| CSS visual effects | mapping table | partial | v0.2+ | box-drawing borders/background fills, outline boxes, text decorations, opacity/grayscale dim, translate transforms with cell offsets, overflow clipping/ellipsis, clip-path/clip hiding, CSS mask-image rendered as monochrome braille art at the element box (background fill suppressed); radius, shadows, gradients, filters, 3D transforms still open per §7.6 |
| JavaScript language | ECMAScript 2024 complete | todo | v0.3 → v0.5 | core at v0.3, full at v0.5 |
| JavaScript built-ins & Intl | ES2024 + ECMA-402 | todo | v0.3 → v0.5 | CLDR subset |
| RegExp | ES2024 (v flag, lookbehind, \p) | todo | v0.3 → v0.5 | |
| Modules & eval | import/export, import maps, eval/new Function | todo | v0.5 | CSP-gated |
| WebAssembly | wasm 1.0 interpreter + proposals | partial | v0.9 | standalone engine in `src/wasm` (decoder, validator, interpreter): wasm 1.0 MVP, bulk memory, sign extension, non-trapping float→int, reference types, multi-value, multi-memory, tail calls, exception handling; capability-limited host imports (explicit `ImportObject`, no ambient or WASI imports; shared memory/table/global/tag across instances; host callbacks validated) with sandbox limits (fuel, memory, table, call depth, wall-clock timeout); SIMD/threads tier 3 (post-v1.0); JS `WebAssembly` API waits for the JS runtime |
| Web APIs: DOM/HTML/CSSOM/events | see PLAN §10 | todo | v0.4 → v0.5 | |
| Web APIs: fetch, XHR, streams, WebSocket, SSE, WebTransport | complete | todo | v0.4 → v0.9 | |
| Web APIs: workers, service workers, IndexedDB, storage | complete | todo | v0.5 → v0.7 | SAB only under cross-origin isolation |
| Web APIs: Canvas 2D, SVG, Web Animations | complete | partial | v0.8 | text-symbol SVG renderer already in M3 (shapes, paths, transforms, `use`, viewBox, fill/stroke, overlaid `<text>`; standalone `image/svg+xml` and inline `<svg>` rendered as braille / full-block character art; SVG subresources (`<img>` / CSS images) rasterized to RGBA at natural size (capped at 512 px) and drawn as character art; locale-independent SVG number parsing); SVG DOM, gradients as colours, real font stack (TTF/OTF parser, rasterizer, shaper), Canvas 2D and Web Animations at v0.8 |
| Graphics: images (PNG/JPEG/GIF/WebP/BMP/ICO/AVIF) | own decoders + pixel layers | partial | v0.8 | M5 (early): own PNG decoder (zlib inflate; colour types 0/2/3/4/6, depths 1/2/4/8/16, PLTE, tRNS, all five filters, Adam7 interlacing, CRC checks, size caps) own GIF decoder (GIF87a/GIF89a, global/local colour tables, LZW, transparency, interlacing, frame offset onto the logical screen, first frame only) and own baseline JPEG decoder (SOF0, grayscale and YCbCr 4:2:0/4:2:2/4:4:4, restart markers; progressive/arithmetic rejected) for standalone `image/png`/`image/gif`/`image/jpeg` responses, inline `data:` `<img>`, and remote HTML `<img src>` images including rasterized SVG (fetched in the background after the HTML loads: up to 16 images, 4 MB each, 4 workers, 12 s budget; alt text when missing/failed); decoders for WebP/BMP/ICO/AVIF (AV1/intra decoder is own code), progressive/arithmetic JPEG, GIF animation and pixel layers still open |
| Graphics: terminal output | kitty / sixel / iTerm2 / half-block | partial | v0.8 | M5 (early): coloured block-element and ASCII character art — each cell box-filter samples an 8x8 pixel grid, tests every Unicode block-element glyph (quadrants, halves, one-eighth bars and shade blocks) and every printable ASCII glyph (0x21..0x7E, matched with 4-bit fractional coverage masks approximating a common monospace terminal font and a least-squares foreground/background fit), picks the best two-colour foreground/background split for each glyph and draws the lowest-error glyph with xterm-256 colours; semi-transparent cells match fractional glyph ink and colour to the alpha mask with shades modelled as 25/50/75% dither patterns (exact dots vary by terminal font) and the default background showing through, and fully transparent cells stay blank — drawn at real pixel size: HTML `width`/`height` attributes in CSS px or intrinsic size, 8 × 18 screen-pixel character cells by default, cell grid `ceil(px / cell)`, shrunk proportionally only to fit the available width; Settings character width/height calibration (1..64 px) for PNG/GIF pages and HTML images (aligned inside centred/right flows); monochrome braille art for CSS mask images and `--dump` (standalone images). Kitty graphics, sixel, iTerm2 protocol images and animations still open |
| Graphics: WebGL 1/2 | own CPU software rasterizer | todo | v0.9 | GLSL ES compiler, shaders, textures, FBOs, extensions |
| Graphics: WebGPU | own CPU software backend | todo | v0.9 | WGSL compiler, render + compute, adapters report CPU adapter |
| Fonts & shaping | TrueType/OpenType, shaping, fallback, subsetting | todo | v0.8 | full stack; Indic tier 2 |
| Media: `<audio>`/`<video>` | in-terminal playback by own media engine | todo | v0.8 | demuxers MP4/WebM/Ogg/WAV/FLAC/MP3/TS; own FLAC/Opus/Vorbis/PCM/VP8/VP9/AV1 |
| Media: MSE, Web Audio API, WebCodecs | complete | todo | v0.8 | audio through OS sink (ALSA/PipeWire/WASAPI/CoreAudio) |
| Media: H.264/AAC/HEVC/MP3 | optional system codec backend | todo | v0.8 | plug-in loaded at runtime; see External boundary |
| EME / DRM | EME API + ClearKey + CDM plug-in ABI | todo | v0.8 | user-supplied licensed CDM; see External boundary |
| WebRTC: PeerConnection, ICE/STUN/TURN, DTLS, SRTP, data channels | complete | todo | v0.10 | interop tested against a reference peer |
| WebRTC: getUserMedia, getDisplayMedia, device enumeration, tracks | complete | todo | v0.10 | V4L2/ALSA, X11/xdg-desktop-portal, DXGI, AVFoundation |
| Device APIs (Bluetooth, USB, Serial, HID, MIDI, Geolocation, sensors, Battery, Network Info, Idle/Wake Lock, Vibration, Contact Picker, File System Access, Speech) | complete | todo | v0.10 | real OS interfaces; permission prompts |
| Payments (Payment Request, Payment Handler) & Credential Management | complete | todo | v0.10 | FedCM tier 2 |
| WebAuthn / passkeys | complete | todo | v0.10 | CTAP2 USB HID/NFC/BLE, TPM 2.0 and platform authenticators, attestation |
| Push & notifications | complete | todo | v0.10 | Push API + own push service tier 2; terminal OSC / desktop notifications |
| MathML | linear text approximation | todo | v0.5 | documented approximation |
| Download manager | complete | todo | v0.4 → v0.6 | |
| History, bookmarks, find, zoom, reader mode | complete | todo | v0.4 | |
| Tabs, session restore, crash recovery, tab search | complete | partial | v0.1 → v0.9 | tab bar, per-tab history, new/close/reopen tab work; session restore, crash recovery, tab search and tab groups later |
| Private windows | complete | todo | v0.4 | |
| Passwords & autofill | complete | todo | v0.7 | encrypted vault |
| Extensions: unmodified Chrome & Firefox WebExtensions | compatibility host (chrome.*/browser.*, MV2+MV3) | todo | v0.11 (host v0.7) | measured by corpus harness → docs/EXTENSIONS.md; unsupported APIs named |
| PDF reader & AcroForm | complete (own PDF engine) | todo | v0.11 | pages as pixel layers + text layer |
| PDF writer & printing | real paged layout, print preview, system printer | todo | v0.11 | lp/CUPS, Windows spooler, "Save as PDF" |
| Devtools: elements, console, debugger, network, storage, perf | complete | todo | v0.7 → v0.11 | HTTP/2/3 + WS frames, workers, heap, animation inspector |
| Sync | self-hosted, E2EE | todo | v0.13 | no hosted service |
| Networking: HTTP/1.1, HTTP/2 | complete | partial | v0.1 / v0.6 | HTTP/1.1 GET client done (TLS + cert/hostname check, redirects, chunked, gzip/deflate, timeouts, caps, `--dump`); HTML documents render as soon as the main response arrives, while linked CSS (parallel worker pool) and images fetch in parallel and the page re-renders progressively without a layout per arriving resource; keep-alive pool, auth, ranges, brotli/zstd and HTTP/2 (v0.6) still open |
| Networking: HTTP/3 + QUIC | complete | todo | v0.9 | requires OpenSSL ≥ 3.5 or own TLS 1.3 layer |
| Networking: proxy (HTTP CONNECT, SOCKS5, PAC), DoH, cache | complete | todo | v0.5 → v0.8 | PAC evaluated with own JS engine |
| Security: TLS, cert validation, HSTS | complete | partial | v0.2 → v0.7 | TLS 1.2/1.3 with system roots (or `SSL_CERT_FILE`) and hostname/IP verification in the HTTP client; cert-error pages, HSTS/HTTPS-first and revocation later |
| Security: SOP, CORS, CSP 3, mixed content, frame protections | complete | todo | v0.6 | |
| Security: multi-process site isolation + sandbox | complete | todo | v0.6 → v0.7 | seccomp+namespaces on Linux, AppContainer+job objects on Windows |
| Security: permissions, site-data manager, Clear-Site-Data | complete | todo | v0.6 / v0.7 | |
| Privacy: tracking protection, 3rd-party cookie blocking, HTTPS-first, GPC/DNT | complete | todo | v0.7 | |
| Shell: internal pages (btui://), settings, search engines, command palette, mouse | complete | partial | v0.4 | btui://newtab, about, capture; address/search bar; settings menu (search engine, theme, home, about); page cursor, mouse selection/copy, wheel, input-capture model; command palette and persistent settings later |
| Accessibility: keyboard-only operation, themes, reduced motion | complete | todo | throughout | |
| Platforms: Linux | complete | todo | v0.1 → v0.12 | primary platform |
| Platforms: macOS | complete | todo | v0.9 | platform backend, packaging, CI |
| Platforms: Windows (native) | complete | todo | v0.12 | ConPTY, IOCP, WASAPI, WinUSB, AppContainer, TPM/Windows Hello, spooler |
| Packaging & installers | complete | todo | v0.12 → v0.13 | deb/rpm/tarball/Homebrew/MSI/MSIX, man page |

## External boundary (the only things not implemented here)

| Item | Why | What BTUI provides |
|------|-----|--------------------|
| Commercial DRM CDM binaries (Widevine, PlayReady, FairPlay) | proprietary, licensed from their owners; cannot be written or redistributed in this repo | complete EME API + ClearKey CDM + CDM plug-in ABI/loader; the user supplies a licensed CDM at runtime |
| H.264/AAC/HEVC/MP3 decoders | patent-encumbered formats | open codecs (VP8/VP9/AV1/Opus/Vorbis/FLAC/PCM) in-repo; optional runtime plug-in to a system codec backend (GStreamer/FFmpeg/Media Foundation) |
| Native-messaging hosts | external binaries installed by the user, as in every browser | complete `nativeMessaging` API + host manifest + stdio protocol |
| Remote servers (websites, STUN/TURN, push service, sync server, certificate authorities) | not part of the browser | clients for all of them; push service and sync server are self-hostable parts of this repo/plan |
| Codec/DRM patent licences | legal, not technical | documented in README |

## Conformance reports (filled at each release)

| Suite | Scope | Report |
|-------|-------|--------|
| test262 | ES2024 manifest | not yet run |
| test262 Intl | ECMA-402 manifest | not yet run |
| html5lib-tests | tree construction | passed at v0.1/M3+: 1792/1792 tests, 3549/3549 runs (3 scripted files skipped) via `btui_html5lib_test` |
| WPT subset | DOM, HTML, CSS, URL, encoding, fetch, streams, workers, WebRTC, WebAuthn, payments | not yet run |
| wasm spec tests | wasm 1.0 + supported proposals | engine unit tests passing (`btui_wasm_test`, 457 checks: decode/validate/traps, numeric, control flow, memory, bulk memory, reference types, tables, globals/start, host imports and sandbox limits, multi-memory, tail calls, exception handling) and own binary-module WAST runner passing (`btui_wasm_spec` on smoke and numeric fixtures: invoke/get, traps, NaN modes, exhaustion, malformed/invalid/unlinkable/uninstantiable, cross-module register/imports); upstream text-format spec suite needs a WAT assembler and is not yet wired |
| WebGL conformance suite (subset) | v0.9 gate | not yet run |
| WebGPU CTS (subset) | v0.9 gate | not yet run |
| Media codec conformance vectors | v0.8 gate | not yet run |
| PDF corpus (pdf.js test set subset) + text extraction F1 | v0.11 gate | not yet run |
| Extension corpus harness | v0.11 gate → docs/EXTENSIONS.md | not yet run |

## Policy

Nothing is "not planned". Every row above is in target with a release. A row may be
`partial` only while its release is in progress; at its release gate it is either
`done` (conformance numbers published) or the gap is entered in the External boundary
table with a stated reason. Nothing may be silently omitted, and an API that is absent
from a build reports itself by name in the console/devtools. This file is reviewed at
v1.0 sign-off.
