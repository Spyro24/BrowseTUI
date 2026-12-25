# BTUI — a terminal web browser in C++ (from scratch)

## 1. What we are building

A keyboard-driven web browser that lives in the terminal: type a URL, fetch the page,
render it as styled, wrapped text, follow links, go back, keep tabs and history. Fast,
scriptable, works over SSH, no GUI, no browser engine.

**MVP (v0.1) in one sentence:** an address bar, one page view, links, back/forward,
scroll, reload — for static, server-rendered pages.

### Non-goals for the MVP
- Full CSS (flexbox/grid, floats, animations)
- JavaScript execution (see 11.2 for the later headless-backend option)
- Pixel-accurate rendering, video, canvas, WebGL

## 2. Stack & ground rules

**C++20, CMake + Ninja, one binary `btui`.** Everything application-level is written
here from scratch; the only external code linked is system libraries that cannot
sensibly be reimplemented:

| Need | Source | Own code |
|------|--------|----------|
| Compiler | g++ 13 / clang++ 18, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` | — |
| Build | CMake ≥ 3.20, Ninja, CTest | `CMakeLists.txt` |
| OS | POSIX: `termios`, `poll`, sockets, `getaddrinfo`, `fcntl`, `mmap` | wrappers with RAII |
| TLS | OpenSSL `libssl`/`libcrypto` (HTTPS is not reimplementable) | non-blocking glue, hostname verification setup |
| Compression | zlib `libz` (gzip/deflate decoding) | framing + size caps |
| Everything else | **none** | terminal control, key decoding, renderer, event loop, URL parser, HTTP/1.1 client, cookie jar, HTML tokenizer + tree builder, entity table, charset decoding, CSS subset, layout engine, UI |

Explicitly **not** used: ncurses, libcurl, lexbor/gumbo, libxml, any TUI or HTML framework.
(The system has ncurses and it is fine as a fallback for the terminal layer, but own ANSI
rendering gives us a cell grid, truecolor, diffed redraws and synchronized output without
fighting a legacy API — roughly 300 lines.)

**Why C++20 rather than C17:** the hot data structures (DOM tree, style tree, lists of
wrapped styled cells, hashmaps of headers/cookies) are pointer-heavy; `std::string`,
`std::vector`, `std::variant`, `std::span`, RAII and `std::string_view` remove most of the
footguns while costing nothing at runtime. Core algorithms stay plain procedural code.
If C is a hard requirement, the same plan applies with hand-written vectors/arenas and
the milestone count grows by roughly half.

## 3. Architecture

**Single thread, one `poll()` loop, no locks.** Non-blocking sockets (TLS included) live
in the same reactor as keyboard input and timers. Cancellation is just closing the
socket and freeing the `SSL`. This is the simplest correct design for one active fetch
per tab and a 16 ms render budget.

```
 stdin (raw) ──► key decoder ──► input mode ──► App state ──► frame diff ──► stdout
                                                  ▲   │
                                                  │   ▼
                                        NetResult │  Session (tabs, history, cookies)
                                                  │   │ URL
                                                  │   ▼
                            ┌─────────────────────┴──────────────┐
                            │  Net: non-blocking socket + TLS    │
                            │  HTTP/1.1 parse: headers, chunked, │
                            │  gzip → body bytes                 │
                            └─────────────────────┬──────────────┘
                                                  ▼
                            ┌────────────────────────────────────┐
                            │  html: decode charset → tokenize → │
                            │  tree build → DOM                  │
                            └─────────────────────┬──────────────┘
                                                  ▼
                            ┌────────────────────────────────────┐
                            │  css subset → style → layout       │
                            │  → Page (lines of styled Cells)    │
                            └────────────────────────────────────┘
```

Key rule: **the page model is independent of the terminal.** `Page` is pure data
(styled cells, link spans, form fields, title, base URL). Rendering, scrolling and
link-following only read it, which makes it unit-testable and leaves room for other
backends later.

### Modules
| Module | Responsibility |
|--------|----------------|
| `term/` | RAII terminal guard: raw mode, alternate screen, cursor hide, restore on exit/panic/signal. Non-blocking stdin, key sequence decoding (CSI/SS3/UTF-8/mouse), resize, size query, color capability detection. |
| `render/` | `Cell` grid, back buffer + front diff, SGR emission (16/256/truecolor, `NO_COLOR`), wide-char handling (`wcwidth`), synchronized-output wrapper (`\e[?2026h/l`). |
| `net/url` | RFC 3986 parse/resolve/normalize; IDNA left as-is (punycode passthrough); search-vs-URL detection. |
| `net/http` | Request builder, response parser (status line, headers, content-length, chunked, connection close), redirects (max 10), gzip inflate via zlib with output cap, timeouts, cancellation. |
| `net/tls` | `SSL_CTX` setup, SNI, `X509_VERIFY_PARAM_set1_host`, non-blocking handshake/read/write via `SSL_ERROR_WANT_READ/WRITE`. |
| `net/cookies` | RFC 6265 subset: `Set-Cookie` parsing, domain/path/expiry matching, plain-text persistence. |
| `html/charset` | BOM, `Content-Type` charset, `<meta charset>` sniffing → UTF-8 (UTF-8, Latin-1/CP1252, UTF-16 BOM; Windows-125x via a small table or `iconv`). |
| `html/entities` | HTML5 named entity table (generated by `tools/gen_entities` from the WHATWG `entities.json`) + numeric refs, emitted as a sorted static array with binary search. |
| `html/tokenizer` | Byte-exact-ish HTML tokenizer: tags, attributes (quoted/unquoted), comments, doctype, rawtext elements (`script/style/textarea/title`), character references, `\0` handling. Input sanitized, never trusts lengths. |
| `html/tree` | Tree builder: implicit `html/head/body`, void elements, auto-closing (`p`, `li`, `dt/dd`, table rows/cells, `option`), active formatting subset (`b/i/a`), text merging. Simplified insertion modes — see 11.1. |
| `css/` | `<style>` + `style=""` declaration parser; simple selectors (tag, `.class`, `#id`, descendant combinator, comma lists); properties: `color`, `background-color`, `font-weight`, `font-style`, `text-decoration`, `display`, `white-space`, margins, `text-align`. UA default stylesheet built in. |
| `layout/` | Box tree + terminal width → `Page`. Block stacking, inline flow, whitespace collapse, word wrap (incl. wide chars), lists, blockquotes, `pre`, `hr`, tables, form controls, image placeholders. |
| `page` | View model: `lines` of `Cell { char32, fg, bg, attrs, link }`, link spans, fields, title, base URL. |
| `session/` | Tabs, per-tab history, global history, bookmarks, config (`~/.config/btui/config.toml`, tiny own parser). |
| `input/` | Keymap, modes (normal, address-edit, find), user overrides. |
| `ui/` | Screens built on the render grid: page view + scrollbar, tab bar, address bar, status bar, find bar, help overlay, error page. |
| `app/` | Reactor + state machine: `poll()` on stdin/sockets/timer, transitions, fetch lifecycle, spinner. |
| `main` | CLI (`btui [URL]`, `--dump`, `--version`, `--help`, `--config`), signal setup, tracing to `btui.log` (never the terminal). |

### Error handling convention
No exceptions across module boundaries. Fallible functions return a small
`Result<T>` (value + error code/enum + message) or `bool` + out-param. Exceptions are
only used at the top level to restore the terminal. All page bytes are sanitized:
C0 controls except `\t\n`, and C1/ESC, are stripped before layout so untrusted HTML
can never emit terminal escape sequences.

## 4. Terminal layer (own, ~600 lines)

- Raw mode via `termios`: disable `ICANON|ECHO|ISIG|IXON|ICRNL`, keep `OPOST` off and write `\r\n` ourselves; alt screen `\e[?1049h`, cursor hide, bracketed paste off for v0.1.
- Input: read into a byte buffer, decode UTF-8 and escape sequences into `Key` values (`Char`, `Enter`, `Tab`, `Backspace`, `Esc`, `Up/Down/Left/Right`, `PgUp/PgDn`, `Home/End`, `Ctrl-*`, `Alt-*` for `ESC x`, `Resize`, `MouseWheel`). Lone `ESC` resolved by a short timeout so `Esc` and Alt keys both work.
- Output: build the full frame into a back buffer of cells; diff against the front buffer; emit cursor moves + SGR + text only for changed runs. One `write()` per frame wrapped in synchronized-output markers, with a fallback if `TERM` is dumb.
- Signal safety: `SIGWINCH` → resize flag via self-pipe; `SIGINT/SIGTERM/SIGHUP` → restore terminal and exit; `atexit` + `std::set_terminate` restore as last resort; `SIGSEGV` handler restores then re-raises.
- Cell widths: `wcwidth` for wide/zero-width chars; combining marks attach to the previous cell; replacement char for undecodable bytes.

## 5. Network layer (own HTTP/1.1, OpenSSL for TLS)

- URL: scheme (`http`, `https`; others rejected with a clear message), userinfo (dropped with warning), host, port, path, query, fragment (kept client-side). Default ports, empty path → `/`, percent-encoding preserved.
- Connect: `getaddrinfo` (blocking, short; it is fast in practice), non-blocking `connect`, `poll` with timeout, then TLS handshake.
- TLS: TLS 1.2+ client, SNI = host, system trust store (`SSL_CTX_set_default_verify_paths`), hostname verification mandatory, certificate errors shown as a page, never bypassed by default.
- Request: `GET` (and `POST` for forms from M7), `Host`, `User-Agent: btui/<ver>`, `Accept: text/html,...`, `Accept-Encoding: gzip`, `Connection: close`. One request per connection in v0.1.
- Response: status line, headers (case-insensitive lookup, folded-header safety), `Content-Length` or `Transfer-Encoding: chunked` or read-to-close; trailers ignored; body cap 8 MB (configurable), decompressed cap 16 MB.
- Redirects: 301/302/303/307/308, relative Location resolution, method rules, max 10 hops, loop detection.
- Timeouts: connect 10 s, headers 20 s, body idle 20 s, overall 60 s. `Esc` cancels by closing the fd and freeing the SSL object.
- Content types: `text/html`, `application/xhtml+xml` → render; `text/plain` → page with the text as-is; everything else → "cannot render" page with size/type and option to download (later).
- Security: response size caps enforced before allocation growth; decompression bomb cap; no CRLF injection in request line (host validated); redirects to non-http(s) schemes refused.

## 6. HTML & CSS subset (own)

### 6.1 Parser scope
- Tokenizer: complete enough for real pages — attributes with all quoting styles, comments, doctype, CDATA as bogus comment, rawtext for `script/style/textarea/title`, character references in text and attributes, unclosed tags at EOF.
- Tree builder: a real open-element stack with simplified insertion modes (initial, before html, before head, in head, after head, in body, in table, in table body/row/cell, in select). Covers: implicit `html/head/body`, void elements, implied end tags for `p/li/dt/dd/option/optgroup/tr/td/th/thead/tbody/tfoot`, headings closing `p`, formatting elements (`b/i/em/strong/u/s/code/a`) via a simple reconstruction list, `<table>` with implicit `tbody/tr`, stray end tags ignored, `<template>`/`<svg>`/`<math>` skipped as opaque subtrees (their text is not rendered).
- **Known gaps (documented, deliberate):** no foster parenting, no adoption agency algorithm, no `<form>` pointer insanity, no quirks-mode CSS differences. These affect malformed pages only; fixtures mark the expected simplified output.
- Entity table: full HTML5 named set generated into a static sorted array (~2 200 entries, `constexpr`-friendly, binary search). Generator lives in `tools/`, output committed so builds need no network.

### 6.2 CSS scope
- Sources: built-in UA stylesheet, `<style>` blocks (concatenated in order), `style=""` attributes (winning tie-break within specificity), presentational attributes (`bgcolor`, `color`, `width`, `align`) mapped to declarations at lowest priority.
- Selectors: type, `.class`, `#id`, `*`, descendant (`a b`), child (`a > b`), comma lists, `:first-child`/`:last-child` optionally. No pseudo-elements, no attribute selectors in v0.1.
- Cascade: origin < specificity < source order < inline. Only declaration-level properties from the table in 3; `inherit` supported for inherited properties (color, font weight/style, text-decoration, white-space, text-align); unknown values dropped.
- Colors: named CSS colors (the 148 standard names), `#rgb`, `#rrggbb`, `rgb()/rgba()`; nearest 256-color/truecolor mapping, `NO_COLOR` and mono theme.

## 7. Rendering rules (what makes or breaks it)

Start with exactly this subset, in this order:
1. **Whitespace**: collapse runs of spaces/newlines in normal flow; preserve in `<pre>`.
2. **Blocks**: `p, div, section, article, header, footer, main, nav, aside, ul, ol, blockquote, pre, table, h1–h6` stack vertically, one blank line between siblings (except inside lists/tables).
3. **Inline**: `a` (underlined, colored, focusable), `b/strong`, `i/em`, `u`, `code`, `br`, `span`.
4. **Headings**: bold + size mapped to terminal attrs (h1/h2 uppercase or ruled, h3–h6 bold), margins.
5. **Lists**: nested indent 2, `-` / `1.` bullets, continuation aligned with content.
6. **Links**: every `<a href>` is a link span with an index; `Tab/Shift-Tab` cycles focus, focused link highlighted, `Enter` follows, status bar previews the resolved URL. Same-page `#fragment` scrolls to the anchor id if present.
7. **Tables**: rows/cells detected, column widths = max cell width clamped to viewport, fixed-width columns, one space padding, no borders in v0.1.
8. **Forms** (M7): `input` → editable field, `textarea` → multi-line box, `select` → cycling widget, `button/submit` → focusable; GET and `application/x-www-form-urlencoded` POST only.
9. **Images**: `alt` text as `[image: alt]` (or `[image]`), clickable inside `<a>`.
10. **Skipped**: `script, style, noscript, template, svg, math, canvas, iframe, video, audio, object` — bodies never rendered.
11. **Overflow**: never wrap mid-word unless the word exceeds the line; long URLs break at `/ ? & = -`; ellipsis marker.
12. **Page text sanitizing**: all control characters stripped, tabs expanded to 8-column stops, Unicode bidi controls removed (prevent spoofing).

Beyond this, everything is normal block flow. No flex/grid/float/positioning.

## 8. UI & keybindings (defaults)

```
┌ [1] example.com  [2] news ────────────────────────────────┐
│                                                           │
│  page viewport (scrollable)                               │
│                                                           │
├───────────────────────────────────────────────────────────┤
│ address: https://example.com/             loading ● 42%   │
└───────────────────────────────────────────────────────────┘
```

| Key | Action | Key | Action |
|-----|--------|-----|--------|
| `:` or `g` | focus address bar | `j/k`, `↓/↑` | scroll line |
| `Enter` (address) | navigate | `Space/b`, `PgDn/PgUp` | page down/up |
| `Tab/Shift-Tab` | next/prev link or control | `gg/G` | top/bottom |
| `Enter` (link) | follow | `H/L`, `Alt-←/→` | back/forward |
| `r` | reload | `t` / `x` | new tab / close tab |
| `1–9`, `Ctrl-PgUp/PgDn` | switch tab | `/` | find in page |
| `o` | open URL in new tab | `n/N` | next/prev match |
| `y` | copy current URL (OSC 52) | `?` | help |
| `q` | quit (confirm if >1 tab) | `Esc` | cancel load / leave mode |

Config `~/.config/btui/config.toml`: keymap overrides, home page, search URL template,
user agent, color theme, body caps.

## 9. Milestones

Estimates assume one developer, steady pace, Linux primary. They are guesses.

### M0 — Skeleton (0.5 day) ← scaffolded in this repo
- CMake + Ninja, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` + ASan/UBSan option, CTest,
  `--version`/`--help`/`--dump` stub, file logging, `.gitignore`.
- **Done when:** `cmake --build build` produces `btui` and `btui --version` works.

### M1 — Terminal layer (1.5–2 days)
- `term/` + `render/`: raw mode, alt screen, key decoding, resize, cell grid, diffed SGR output,
  guaranteed restore on quit/panic/signal.
- Demo screen: colored box, scrollable list, title bar; quits with `q`.
- **Done when:** resizing, wide chars, and Ctrl-C/kill all leave the terminal clean; `TERM=dumb` degrades.

### M2 — HTTP client (2–3 days)
- `net/url`, `net/http`, `net/tls`: GET over plain HTTP then HTTPS, redirects, chunked, gzip,
  timeouts, caps, error taxonomy (DNS/TCP/TLS/HTTP/too-large/unsupported).
- `btui --dump <url>` prints raw body (v0.1 trick: to stdout).
- **Done when:** fetches 10 real HTTPS sites and a local test server handles redirect/chunked/gzip/404/500/timeout cases.

### M3 — HTML → DOM → text (2–3 days)
- `html/charset`, `html/entities`, `html/tokenizer`, `html/tree`.
- `btui --dump <url>` prints extracted visible text (scripts/styles removed, entities decoded).
- **Done when:** sensible text for 10 varied real sites; tokenizer survives the fuzz harness without ASan/UBSan findings.

### M4 — Style, layout, page view (3–4 days) — **the core**
- `css/`, `layout/`, `page`, page-viewport UI with `j/k/space/gg/G` and scrollbar.
- Golden tests: fixture HTML → expected `Page` cells at widths 40/80/120 (plus a plain-text projection).
- **Done when:** a dozen fixture pages and 5 real articles render and wrap cleanly.

### M5 — Links, navigation, address bar (2 days)
- Link focus/highlight/follow, relative URL resolution, back/forward/reload, fragments.
- Address bar editing (cursor, word delete, Home/End), loading state, in-viewport error pages.
- **Done when:** a static docs site can be browsed start to finish without leaving the TUI.

### M6 — Tabs, history, find, polish (2 days)
- Tabs with per-tab history, persisted global history, find with highlight, bookmarks,
  config file + keymap overrides, themes, mouse wheel (optional), copy URL.
- **Done when:** daily-driving simple sites is comfortable.

### M7 — Forms & cookies (2 days)
- `net/cookies`, form widgets and submission (GET + urlencoded POST), search-from-address-bar.
- **Done when:** a search results page and a login-free GET form work end to end.

### M8 — v0.1 release (1 day)
- README (keybindings, config reference, build instructions), known-limitations list,
  `--help` polish, version tag, optional static build notes.
- **Done when:** a fresh clone builds and runs following only the README.

**Total to v0.1: roughly 15–19 focused days** (the from-scratch layers — terminal, HTTP, HTML —
add about a week over the library-based plan).

## 10. Later (post-v0.1, not planned in detail)
- Better CSS: tag/class/id matching in descendant context is already there; add `display:none`,
  more properties (`border`, `width/max-width` in columns), `<center>`-era presentational hints.
- Images: sixel / kitty graphics / half-block rendering with text fallback.
- Reader mode, custom user stylesheet, dark-page inversion.
- Downloads, upload fields, multipart POST.
- HTTP/2, keep-alive, connection reuse (only if profiling says it matters).
- Headless rendering backend (11.2) for JS-heavy pages; `Page` is the seam.
- Lazy layout for huge pages, layout cache on resize, benchmark suite.

## 11. Risks & open decisions

### 11.1 Hand-written HTML parsing
A faithful HTML5 tree builder is large; a simplified one mis-nests malformed pages.
Mitigation: fixed insertion-mode list in 6.1, explicit "known gaps" section, fixtures for each
implied-end-tag rule, never let a parse quirk crash (fuzz + sanitizers in CI). Escape hatch:
swap `html/` for a vendored parser behind the same DOM interface if fidelity becomes a blocker.

### 11.2 JavaScript-heavy sites
A text-mode browser cannot run JS. Show a notice ("this page needs JavaScript; N elements
hidden"). Later option: drive a local headless Chromium via CDP, extract the rendered
DOM/accessibility tree and feed the same `style → layout` pipeline — still text, not pixels.
Not before v0.1.

### 11.3 Memory safety in C++
Untrusted HTML, compressed bombs, malformed TLS peers, integer overflows in sizes.
Mitigation: RAII everywhere (`std::unique_ptr`/`std::vector`, no raw `new/delete`), `std::span`
with bounds-checked accessors in the parser, explicit overflow-checked size math,
ASan+UBSan build in CI, fuzz targets for tokenizer/URL/decompression, clang-tidy pass.
OpenSSL objects wrapped in RAII deleters; non-blocking `SSL_read`/`SSL_write` loops handle
`WANT_READ/WANT_WRITE` and `SSL_ERROR_ZERO_RETURN` correctly.

### 11.4 OpenSSL non-blocking complexity
Handshake and renegotiation-style retries are the classic bug source. Mitigation: one
`TlsStream` class with a `StepResult { WantRead, WantWrite, Ok, Eof, Error }` state machine,
unit-tested against the local test server and `openssl s_server`; timeouts at the reactor level.

### 11.5 Terminal quirks
Wide chars (CJK, emoji), combining marks, tabs, bidi spoofing, truecolor vs 256 vs 16.
Mitigation: single width function, sanitize+bidi-strip in layout, CJK/emoji fixtures,
`NO_COLOR`/mono theme, fallback when `COLORTERM` is absent.

### 11.6 Performance
Huge pages: cap nodes (e.g. 200k) and body size; layout only what is needed; render only the
viewport; profile with `perf`; frame under 16 ms. Parse/layout on the reactor thread is fine
at these sizes; if not, move parsing to a worker thread later behind the same `Result` seam.

### 11.7 Open decisions (answer before M1)
1. Language confirmed as **C++20** (recommended) or pure C17?
2. Is linking OpenSSL + zlib acceptable, or must TLS be delegated to an external helper
   (e.g. shelling out to `curl`)? Recommendation: link OpenSSL; it is the only sane option.
3. Platform target for v0.1: Linux only (termios/POSIX) with macOS later, or both from the start?
4. Name/binary: `btui`?

## 12. Repository layout

```
btui/
├── CMakeLists.txt
├── README.md
├── PLAN.md                    ← this file
├── .gitignore
├── src/
│   ├── main.cpp               # CLI, signals, top-level
│   ├── version.hpp
│   ├── log.hpp / log.cpp      # file logging
│   ├── app/                   # reactor, state machine
│   ├── term/                  # termios guard, key decoding, resize
│   ├── render/                # cell grid, diff, SGR
│   ├── net/                   # url, http, tls, cookies
│   ├── html/                  # charset, entities, tokenizer, tree
│   ├── css/                   # declarations, selectors, computed style
│   ├── layout/                # box tree → Page
│   ├── page/                  # Page/Cell/Link/Field
│   ├── session/               # tabs, history, bookmarks, config
│   ├── input/                 # keymap, modes
│   └── ui/                    # page view, tabs, address bar, status, find
├── tools/
│   └── gen_entities/          # HTML5 entity table generator (output committed)
└── tests/
    ├── harness.hpp            # tiny assert/runner, no framework
    ├── fixtures/              # HTML pages: heading, lists, table, pre, forms, cjk, malformed…
    ├── http_server.hpp        # in-process test server (sockets)
    ├── test_*.cpp             # unit + golden snapshot tests
    └── fuzz/                  # tokenizer/url fuzz entry points (libFuzzer)
```

## 13. Testing strategy
- **Unit**: URL resolve, charset sniffing, entity decode, whitespace collapse, word wrap with
  wide chars, color mapping, sanitize, chunked decoder, gzip cap, `Set-Cookie` matching.
- **Golden snapshots**: `fixture.html` → cell snapshot at 40/80/120 columns, committed as
  plain text (attrs rendered as `{fg,bold}` markers); update only deliberately.
- **UI snapshots**: full frame at 80×24 against the test grid.
- **Integration**: local in-process HTTP server for redirects, chunked, gzip, cookies, errors,
  forms — no internet needed; separate opt-in `BTUI_NET_TESTS=1` suite for ~10 real sites.
- **Robustness**: ASan/UBSan CI build, libFuzzer targets (tokenizer, URL, charset), a
  "kill the terminal at any point" manual check for restore-on-crash.
- **Manual**: per-milestone checklist against real sites; `MANUAL_TESTS.md` log of pages that
  render badly so regressions are visible.

## 14. Immediate next steps
1. Answer 11.7 (language, OpenSSL+zlib, platform).
2. M1: terminal guard, key decoding, cell grid, diff renderer, demo screen.
3. M2: URL + plain HTTP GET behind `--dump`, then TLS.
