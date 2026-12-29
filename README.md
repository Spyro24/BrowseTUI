# btui

A terminal web browser written from scratch in C++20. Only the OS, OpenSSL and
zlib are used as external code; the terminal layer, input decoding, renderer and
browser engine are own code.

**Status: M5 — styled layout and interactive pages (early M7).** btui
fetches http/https URLs in the background (HTTP/1.1 over TCP or TLS with
certificate and hostname verification, redirects, chunked transfer,
gzip/deflate, timeouts and size caps) and renders HTML through its own CSS
and layout engines: charset detection (HTTP header, BOM, `<meta charset>`,
windows-1252 fallback), HTML entities, a WHATWG tokenizer and full WHATWG
tree construction (the html5lib tree-construction suite passes: 1792/1792
tests, 3549/3549 runs). The CSS engine covers the UA sheet, `<style>` and
linked external stylesheets (including recursive `@import`), inline styles,
`@media` queries, `@supports`, cascade layers and nesting, custom properties
and `var()`, the selector language (type/class/id/attribute operators,
combinators, structural and form-state pseudo-classes, `:is()`, `:where()`,
`:not()`, `:has()`, `::before`, `::after`, `::marker`), specificity,
importance, CSS-wide keywords, colours, `calc()`/`min()`/`max()`/`clamp()`,
logical properties, typography (font-size mapping, font shorthand,
line-height, spacing, transforms, decorations), boxes (width/height/min/max,
aspect-ratio, margins, padding, borders, background-colour fills,
box-sizing, overflow clipping and ellipsis, visibility, opacity), lists and
counters, flex and grid layout (tracks, `fr`, `minmax()`, `repeat()`, areas,
auto-flow row/column, dense packing, `grid-auto-columns`/`grid-auto-rows`),
tables (colspan/rowspan cells, `caption-side`, `vertical-align`,
`empty-cells: hide`, `table-layout: fixed`, border-spacing, cellpadding),
floats and `clear` with block-formatting-context containment (tables and BFC roots drop below active floats), relative
offsets, out-of-flow absolute/fixed overlays, sticky-as-static, multicol
(`column-count`, `column-width`, `column-gap`, `column-rule`), outlines,
direction `rtl` with compact bidi reordering in LTR and RTL text,
viewport units (`vw`/`vh`), CSS escapes in generated content, transparent
borders, inline and floated list items, table minimum-content column sizing,
bare `selector(...)` in `@supports`, presentational HTML attributes
(`dir`, `bgcolor`, `font`, table cell attributes, `align`), and
`<details>/<summary>`, `<ruby>`, `<q>`, reversed lists. Layout produces styled
runs with word wrap, centred/right/justified alignment, indents, box-drawing
borders, list markers, flex/grid boxes, tables with aligned columns,
preformatted blocks and inline SVG art blocks. Links are clickable (absolute,
relative, `javascript:` links ignored) and form controls are live widgets:
text, password, textarea, checkbox, radio, select, submit, reset, button and
hidden inputs, driven by mouse or keyboard (Tab, typing, Enter), submitted
as GET query strings or urlencoded POST bodies. Scripts do not run yet;
subgrid, column-span fragmentation, full bidi/writing-mode layout, absolute
positioning relative to a positioned ancestor, fixed elements pinned to the
screen while scrolling, animations/transitions, and non-translate transforms
are still open.
SVGs (standalone `image/svg+xml` pages and inline `<svg>`) are rendered as
text-symbol art: braille cells and full blocks for shapes, with `<text>`
overlaid as literal characters. PNG, GIF and baseline JPEG images (standalone `image/png` / `image/gif` /
`image/jpeg` responses, inline `data:` `<img>` and remote `<img src>`
images, including SVG images rasterized with the SVG renderer) are decoded
by btui's own decoders and drawn as coloured character art: each cell samples an 8x8 block
of the image, tries every Unicode block-element glyph (quadrants, halves,
one-eighth bars and shades) and every printable ASCII glyph (0x21–0x7E,
matched with 4-bit fractional coverage masks that approximate a common
monospace terminal font), assigns the best foreground and background colours
to that glyph, and keeps the glyph that best recreates the samples.
Semi-transparent cells match fractional glyph ink and colour to the samples
(shades give uniform 25/50/75% coverage) and transparent areas keep the
default background. Shade
glyphs are matched as 25/50/75% dither patterns; their exact dot shape varies
by terminal font. Images take their real pixel size (one image pixel is one
screen pixel): the natural grid is
`ceil(px / cell)` cells with a character cell of 8 × 18 screen pixels by
default, shrunk proportionally only when wider than the available page width.
HTML `width`/`height` attributes set the display size in CSS pixels (a missing
one follows the image's aspect ratio). Settings → Character width / Character
height calibrate the cell from 1 to 64 px and re-render open pages. `--dump`
prints standalone images as braille art. The PNG decoder uses zlib inflate
(all colour types and bit depths, palettes, tRNS transparency, all scanline
filters, Adam7 interlacing); the GIF decoder handles GIF87a/GIF89a, global and
local colour tables, LZW, transparency and interlacing, drawing the first
frame; the JPEG decoder handles baseline sequential SOF0 grayscale and YCbCr
with 4:2:0/4:2:2/4:4:4 sampling and restart markers (progressive and
arithmetic JPEG are rejected). HTML pages also have their remote `<img src>`
images fetched in the background and drawn inline (alt text is kept when an
image is missing or cannot be decoded); animations, progressive JPEG, SVG
DOM and other image formats are not supported yet.
Other non-HTML responses are shown raw. The tab bar, toolbar (back / forward /
reload), address + search bar, settings menu, keyboard/mouse page cursor with
text selection and clipboard copy, wheel scrolling and the page input-capture
model (Shift+Esc releases it) all work. Target and roadmap: [PLAN.md](PLAN.md)
and [docs/PARITY.md](docs/PARITY.md).

## Build and run

Requires a C++20 compiler (g++ 13 / clang 16 or newer), CMake 3.20+, Ninja,
OpenSSL 3 and zlib.

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/btui              # starts on btui://newtab
./build/btui example.com  # starts on a URL or search query
./build/btui btui://capture   # demo page that locks keys + mouse
```

A sanitizer build (ASan + UBSan) is available with `-DBTUI_SANITIZE=ON`.

`tools/build.sh` wraps the common builds:

```sh
tools/build.sh --fast        # quick dev build: ./build-fast/btui, Debug, browser only, no test targets
tools/build.sh               # full build in ./build (browser + tests)
tools/build.sh --test        # build in ./build, then run the whole ctest suite
tools/build.sh --asan --test # sanitizer build + tests in ./build-asan
```

`--fast` passes `-DBTUI_BUILD_TESTS=OFF` (no unit tests or html5lib runner are
compiled) and uses `-O0`, so only `btui` is built; the test targets and the
smoke-test prerequisites are left out. Without the script, the equivalent is
`cmake -S . -B build-fast -G Ninja -DCMAKE_BUILD_TYPE=Debug -DBTUI_BUILD_TESTS=OFF && cmake --build build-fast --target btui`.

## Command line

```sh
./build/btui --dump example.com      # print the visible page text to stdout
./build/btui --dump http://127.0.0.1:8000/ --timeout 5
```

`--dump URL` fetches a URL and writes the page to stdout: visible text for
HTML/XHTML (decoded, entities expanded, hidden elements dropped), text-symbol
art for SVG (braille cells / full blocks, `<text>` overlaid), braille art for
PNG, GIF and JPEG images, and the raw response bytes for anything else. A bare host gets `https://`; `localhost`,
`127.x` and `[::1]` get `http://`. It exits 0 for any HTTP response (including
4xx/5xx) and 1 for network or URL errors, printing `btui: <message>` to stderr.
`--timeout SEC` (1–3600) sets the connect, idle and total timeouts for `--dump`.

## Keys

| Key | Action |
|-----|--------|
| `Ctrl-L`, `g`, `:` | Focus the address bar (the current URL is selected) |
| `Enter` / `Esc` | Navigate / cancel editing; in the page `Enter` activates a focused button/select or submits a focused text field, `Esc` leaves the focused control or clears the selection |
| `Tab` / `Shift+Tab` | Move focus between form controls (skips hidden and disabled ones) |
| typing, `Backspace`, `Delete`, `←` `→` `Home` `End` | Edit the focused text field or textarea (`↑` `↓` move between textarea lines) |
| `Alt-←`, `H` / `Alt-→`, `L` | Back / forward |
| `r`, `Ctrl-R` | Reload |
| `t`, `Ctrl-T` | New tab |
| `x`, `Ctrl-W` | Close tab (closing the last tab quits) |
| `T` | Reopen the last closed tab |
| `1`–`9`, `Alt-1`–`Alt-9`, `Ctrl-PgUp`/`PgDn` | Switch tab |
| `?`, `F1` | Settings menu (search engine, theme, character width/height, home page, about, close) |
| `←` `→` `↑` `↓` | Move the page cursor (when the page has not locked the keys) |
| `Shift`+arrows, `Shift`+`Home`/`End` | Extend the selection from the cursor |
| `Home` / `End`, `PgUp` / `PgDn` | Start / end of line, cursor a screen up / down |
| `Space` | Scroll the page down a screen |
| `Shift+Esc` | Take arrow keys and mouse back from a page that locked them |
| `q`, `Ctrl-Q`, `Ctrl-C` | Quit |

In the settings menu: `↑`/`↓` or `j`/`k` move, `←`/`→` or `h`/`l` change
values, `Enter` selects, `Esc` closes.

The address bar accepts `btui://newtab`, `btui://about` and
`btui://capture`, `scheme://` URLs, hosts with a dot (https is added),
`localhost` / `127.0.0.1` (http is added), and anything else becomes a web
search with the selected engine. `NO_COLOR=1` starts in the mono theme. Three
themes exist: Default, High contrast, Mono. Settings are kept in memory only
until M6 adds the config file.

## Page loading

Address-bar URLs and the optional start URL are fetched on a background
thread while the UI stays responsive; the page shows `Loading…` until the
response arrives. An HTML page is shown as soon as its document response is
parsed: linked stylesheets (up to four workers, including recursive
`@import`s) and remote images then load in parallel in the background and
re-render the page as they arrive, so slow subresources never block the text.
A finished page starts with an
`HTTP <status> <reason> · <content-type> · <N> bytes` line, followed by the
page text (chunked transfer, gzip/deflate, redirects, TLS and caps are handled
by the client). HTML responses are decoded (HTTP charset, BOM, `<meta
charset>`, windows-1252 fallback), parsed and rendered by the style and
layout engines: headings, paragraphs, lists, tables, preformatted text,
bold/underline and 256-colour text keep their structure, aligned and wrapped
to the page width; scripts, templates, comments and `display: none` content
are not shown; the tab title comes from `<title>`. The `--dump` output keeps
the plain text-extraction format. SVG documents and inline `<svg>` become
blocks of braille / full-block characters (with `<text>` shown as plain
characters) inside the page; standalone SVG keeps its `<title>` as the tab
title. Other non-HTML responses (such as `text/plain`) are shown raw. Control
characters and invalid UTF-8 are replaced before anything reaches the
terminal, and very long responses are cut off with a truncation note. HTTP
error statuses (4xx/5xx) appear as pages with their body; network failures
(DNS, connection, TLS, timeout, protocol, size caps, too many redirects) show
an error page. Back/forward reuse the stored document without refetching
(including unsent form edits), `r` refetches it, and the status row reports
`Loaded HTTP ...` when the document response arrives or `Load failed: ...`
when a load fails; subresources that arrive later update the displayed page.

## Links and forms

- **Links.** Click a link to follow it; the status row shows the resolved
  target under the cursor. Relative links resolve against the page URL;
  `javascript:` and empty links do nothing (a notice explains why); only
  http/https and `btui://` targets are opened.
- **Form controls.** Text fields, password fields, textareas, checkboxes,
  radios, selects, submit/reset/button buttons and hidden inputs are drawn as
  widgets and work with mouse and keyboard: click a control to focus it, type
  to edit, `Tab`/`Shift+Tab` to move, `Space` to toggle/cycle, `Enter` to
  submit, `Esc` to leave. While a text control has focus, typing goes to the
  field instead of browser shortcuts (Ctrl/Alt shortcuts still reach the
  browser).
- **Submission.** A submit button (or Enter in a text field) sends the form's
  controls to the form's `action` (resolved against the page URL):
  `GET` appends a urlencoded query string, `POST` sends an
  `application/x-www-form-urlencoded` body with the `Content-Length` and
  `Content-Type` headers. Disabled controls and unchecked boxes/radios are
  skipped; the pressed submit button's name/value is included; redirects
  switch POST to GET for 303/301/302 and keep the body for 307/308. Reset
  restores the page's original values.
- **Cookies and storage.** An in-memory cookie jar is shared by page loads,
  Fetch/XHR and `document.cookie` (domain, path, Secure and expiry rules).
  `localStorage` is shared per origin across pages and tabs and
  `sessionStorage` per tab; both last for the life of the process and are not
  written to disk.
- **Not yet:** no external scripts, no `multipart/form-data` or file uploads,
  no keyboard link focus yet.

## Page cursor, mouse and input capture

- **Page cursor.** The page area has its own cursor, drawn as a reverse-video
  cell while the page has focus (it is hidden while the address bar, the menu
  or a dialog is open). Arrow keys, `Home`/`End` and `PgUp`/`PgDn` move it;
  moving past the viewport edge scrolls the page. `Enter` on the page is unused
  for now.
- **Mouse.** In the page: click places the cursor, drag with the left button
  selects (cell-based, like a terminal), releasing the drag copies the selected
  text to the terminal clipboard with OSC 52 and reports
  `Copied N characters` in the status row; the wheel scrolls three lines per
  notch. Clicking tabs, the toolbar buttons, the address field and the gear
  works as before, and clicking the page leaves address editing.
- **Pages that grab input.** A page can hold the arrow keys, `Home`/`End`,
  `PgUp`/`PgDn`, `Space` and the mouse (the browser-side model of the
  Keyboard Lock and Pointer Lock APIs). While it does, the page cursor does not
  move, clicks and drags do not select and the wheel does not scroll; the status
  row shows a `LOCKED keys + mouse · Shift+Esc` badge and presses explain
  themselves. **`Shift+Esc`** releases the lock and gives keys and mouse back
  to the browser. Browser shortcuts (`Ctrl-L`, `t`, `x`, `q`, `Alt-←`/`→`,
  `Ctrl-PgUp`/`PgDn`, `?`) always stay with the browser, as in real browsers.
  Locks are per tab and are released by navigating, using history, reloading
  (`r` re-requests the lock on the capture page) or closing the tab.
- **Try it:** open `btui://capture`. It locks keys and mouse on load; press
  `Shift+Esc` to release, `r` to lock it again.

Terminal notes: drag needs SGR mouse + button-motion tracking, which btui
enables (`?1002` + `?1006`); kitty, foot, wezterm, alacritty, iTerm2, xterm,
vte and Windows Terminal support this. `Shift+Esc` is made distinguishable
with `modifyOtherKeys=1` (`CSI >4;1m`), honoured by xterm, kitty, foot,
wezterm and vte; in a terminal that ignores it, Shift+Esc arrives as plain Esc
and cannot release the lock directly, but plain Esc then shows a hint and
navigating away (for example `Ctrl-L`, `Alt-←`) or closing the tab still frees
the input. OSC 52 clipboard copy works in most modern terminals; some require
enabling it in their settings.

## Tests

```sh
ctest --test-dir build --output-on-failure        # unit_url, unit_html, html5lib, tui_smoke, http_smoke, html_smoke
# or directly, optionally against another build:
python3 tests/tui_smoke.py ./build/btui
BTUI_BIN=./build-asan/btui python3 tests/tui_smoke.py
python3 tests/http_smoke.py ./build/btui          # local servers only, no internet
python3 tests/html_smoke.py ./build/btui          # HTML pipeline via --dump, local server only
python3 tests/http_real.py ./build/btui           # 13 public HTTPS sites, needs network
```

- `tests/unit_url.cpp` — URL parser unit checks.
- `tests/unit_html.cpp` — HTML engine unit and fuzz checks: entities, charset
decoding (UTF-8, UTF-16, 26 single-byte encodings), charset sniffing,
tokenizer states, tree builder, text extraction, XML parser, SVG
text-symbol renderer, page sniffing, CSS colours/declarations/selectors,
cascade/layers/custom properties/at-rules and nesting, layout (boxes, borders,
overflow, flex, grid, grid auto tracks, pseudo-elements, counters, lists,
tables (colspan/rowspan, captions, vertical alignment, empty cells, spacing,
fixed layout), floats/clear and BFC containment, relative/absolute/fixed
overlays, outlines, multicol, bidi/RTL text, presentational attributes,
`<details>/<summary>`, `<ruby>`, `<q>`, transforms, text visual properties,
external/imported stylesheets, state pseudo-classes, resolved links, form
controls, state, focus caret, hidden inputs), and random malformed-input
fuzzing with invariants.
- `tests/html5lib_runner.cpp` runs the vendored official html5lib
  tree-construction corpus (`tests/html5lib-tests/`) through btui's parser:
  1792/1792 tests, 3549/3549 runs pass (the 3 scripted files are skipped).
- `tests/tui_smoke.py` drives the real binary on a pseudo-terminal, parses its
  ANSI output into a cell grid with text, reverse-video and background
  attributes, and checks the rendered screen: chrome, keys, mouse, cursor,
  selection/copy, wheel scrolling, lock badge and Shift+Esc, resize, themes,
  signals, terminal restore, and page loading against an in-process HTTP
  server (loading state, body text, 404, error page, cached back/forward,
  reload, navigating away mid-load, control-character sanitization, HTML
  visible text/entities/lists/tables/pre, `<title>` in the tab bar, meta
  charset decoding, clicking links and relative links, CSS hiding, keyboard
  and mouse form editing, select/checkbox toggling, reset, GET submission,
  urlencoded POST with hidden inputs).
- `tests/http_smoke.py` runs btui's `--dump` against local raw TCP/TLS test
  servers: requests, redirects, chunked, gzip/deflate, caps, timeouts,
  malformed responses, CLI errors, and TLS trust/hostname/SNI checks.
- `tests/html_smoke.py` runs `--dump` against a local server and checks the
  HTML pipeline end to end: visible text and structure, script/style/template/
  comment hiding, MIME sniffing, transport/BOM/meta/fallback charsets, entity
  decoding, malformed markup, deep nesting and large inputs, plus SVG
  rendering (standalone, sniffed, braille circle, empty, inline and hidden).
- `tests/http_real.py` fetches public HTTPS sites over the real internet and
  requires HTTP 2xx with sensible extracted text; it is not part of CTest.
