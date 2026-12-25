# BTUI — a terminal web browser

## 1. What we are building

A keyboard-driven web browser that lives in the terminal: type a URL, fetch the page,
render it as styled, wrapped text in the terminal, follow links, go back, keep tabs
and history. Fast, scriptable, works over SSH, no GUI required.

**MVP (v0.1) in one sentence:** an address bar, one page view, links, back/forward,
scroll, and reload — for static, server-rendered pages.

### Non-goals for the MVP
- Full CSS (flexbox/grid, floats, animations)
- JavaScript execution (see 8.2 for the later headless-backend option)
- Pixel-accurate rendering, video, canvas, WebGL

## 2. Chosen stack

**Rust + ratatui + crossterm**, with:
- `reqwest` (rustls) for HTTP(S), cookies, redirects, gzip/brotli, timeouts
- `html5ever` / `markup5ever_rcdom` for spec-compliant HTML parsing
- `url` for URL resolution and normalization
- `tracing` for debug logging to a file (never to the terminal)

Why Rust: single static binary, the strongest TUI ecosystem (ratatui), and the
parser/network crates are mature. Why not the alternatives:
- Go + bubbletea — equally fine and faster to iterate; swap in before Milestone 0 if preferred.
- Python + textual — quickest prototype, but slow startup and packaging pain for a binary tool.
- Node + blessed — not a good fit for a distributable TUI.

> This stack is a recommendation. Decide before writing code; everything in
> section 6 (milestones) is stack-agnostic.

## 3. Architecture

```
 keyboard / mouse events
          │
          ▼
 ┌──────────────────┐   commands    ┌─────────────────────────────┐
 │  App / UI state  │──────────────▶│  Session                    │
 │  tabs, focus,    │◀──────────────│  history, cookies, cache    │
 │  address bar,    │   page model  └─────────────┬───────────────┘
 └────────┬─────────┘                             │ URL
          │ frame buffers                         ▼
          ▼                          ┌─────────────────────────────┐
 ┌──────────────────┐                │  Network (async, reqwest)   │
 │  Renderer        │                │  fetch, redirects, TLS,     │
 │  (ratatui)       │                │  charset, content-type      │
 └────────┬─────────┘                └─────────────┬───────────────┘
          │                                         │ bytes
          ▼                                         ▼
 ┌──────────────────┐                ┌─────────────────────────────┐
 │  Terminal        │                │  Parser → DOM tree          │
 │  (crossterm)     │                └─────────────┬───────────────┘
 └──────────────────┘                              ▼
                                 ┌─────────────────────────────┐
                                 │  Style → Layout → Page      │
                                 │  (lines of styled cells,    │
                                 │   link spans, form widgets) │
                                 └─────────────────────────────┘
```

Key rule: **the page model is independent of the terminal**. `Page` is a pure data
structure (styled text lines + metadata), produced from HTML and a viewport width.
Rendering, scrolling, and link-following only read it. This makes it unit-testable
and lets us swap in a different backend later.

### Modules (Rust crates inside one binary)
| Module    | Responsibility |
|-----------|----------------|
| `net`     | Fetch URL → `{ final_url, status, content_type, body }`. Redirects, gzip, cookies jar, TLS, user agent, timeouts, max body size. |
| `dom`     | HTML bytes → DOM tree (html5ever). Charset detection (BOM, meta charset, content-type), fallback UTF-8 lossy. |
| `style`   | DOM → styled box tree: default UA stylesheet subset (h1–h6, p, div, li, pre, code, b, i, u, a, table, form controls), inline `<style>` and `style=""` for color/bold/underline/margin/display. No selectors beyond simple tag/class/id rules. |
| `layout`  | Box tree + terminal width → `Page` (lines of `Cell { ch, fg, bg, attrs, link }`). Block stacking, inline flow, word wrap, whitespace collapsing, preformatted text, list indentation/bullets, blockquote prefix, hr, basic tables (column widths from content), form controls as fixed-width widgets. |
| `page`    | The view model: lines, link spans with ids, form fields, title, base URL, scroll anchor helpers. |
| `ui`      | Screens: page view, tab bar, address bar (with editing), status bar (URL preview on hover, load progress, errors), find bar, help overlay. |
| `session` | Tab list, per-tab history stack (back/forward/reload), global history, bookmarks, cookies, config. |
| `input`   | Keymap (default + user overrides from config file), modes (normal, address-edit, find, command). |
| `app`     | Event loop: crossterm events + async network results → state transitions. |
| `main`    | CLI args (`btui [URL]`, `--dump` for non-interactive text output, `--config`), terminal setup/teardown (raw mode, alt screen, panic hook restoring the terminal). |

### Async model
One async runtime (tokio) owns the network; the UI runs a synchronous loop that
polls terminal input. Use a channel: spawn fetch tasks, send `NetResult` back,
`select!` on (terminal event, network result, tick). UI never blocks on the network;
a spinner in the status bar shows loading, Esc cancels (drop the task).

## 4. Rendering rules (the part that makes or breaks it)

Start with this exact subset, in this order:
1. **Whitespace**: collapse runs of spaces/newlines in normal flow; preserve in `<pre>`.
2. **Blocks**: `p, div, section, article, header, footer, ul, ol, blockquote, pre, table, h1–h6`
   stack vertically with one blank line between siblings (except inside lists/tables).
3. **Inline**: `a` (underlined, colored, focusable), `b/strong`, `i/em`, `u`, `code`, `br`.
4. **Headings**: bold, larger visual weight (uppercase or prefix rule), size mapping to terminal attrs.
5. **Lists**: nested indent of 2, `-` / `1.` bullets, wrap continuation aligned.
6. **Links**: every `<a href>` becomes a link span with an index; Tab/Shift-Tab cycles focus,
   focused link is highlighted, Enter follows; status bar previews resolved URL.
7. **Tables**: detect `<table>` rows/cells; compute column widths from max cell width, clamp to
   viewport; cells laid out as fixed-width columns; borders optional.
8. **Forms**: `input` → editable field drawn in brackets, `textarea` → box, `select` → cycling
   widget, `button/submit` → focusable. Only GET forms and same-page POST in v0.1 (urlencoded only).
9. **Images**: `alt` text in brackets, e.g. `[image: alt text]`; clickable if inside `<a>`.
10. **Unsupported**: skip `script, style, noscript, svg, canvas, iframe, video, audio` bodies.
11. **Horizontal overflow**: never wrap mid-word unless a word is wider than the line; allow
    breaking long URLs, show `…`.
12. **Colors**: map CSS named colors and `#rgb/#rrggbb` to the nearest 256-color/truecolor value;
    respect `NO_COLOR` and a `mono` theme; default to terminal fg/bg.

Anything beyond this (float, flex, positioned elements) is treated as normal block flow.

## 5. UI & keybindings (defaults)

```
┌ tabs: [1] example.com  [2] news ─────────────────────────┐
│                                                           │
│  page viewport (scrollable)                               │
│                                                           │
├───────────────────────────────────────────────────────────┤
│ address: https://example.com/            loading ● 42%    │
└───────────────────────────────────────────────────────────┘
```

| Key | Action | Key | Action |
|-----|--------|-----|--------|
| `:` or `g` | focus address bar | `j/k`, `↓/↑` | scroll line |
| `Enter` (address) | navigate | `Space/b`, `PgDn/PgUp` | page down/up |
| `Tab/Shift-Tab` | next/prev link or control | `gg/G` | top/bottom |
| `Enter` (link) | follow | `H/L` or `Alt-←/→` | back/forward |
| `r` | reload | `t` / `x` | new tab / close tab |
| `1–9`, `Ctrl-PgUp/PgDn` | switch tab | `/` | find in page |
| `o` | open URL in new tab | `y` | copy current URL (OSC 52) |
| `?` | help | `q` | quit (confirm if >1 tab) |

Config file (`~/.config/btui/config.toml`): keymap overrides, home page, search
engine URL template, user agent, color theme, max body size.

## 6. Milestones

Each milestone ends with something runnable and demonstrable. Estimates assume one
developer at a steady pace; they are guesses, not commitments.

### M0 — Skeleton (0.5 day)
- `cargo new`, module stubs, CI-ready `cargo fmt/clippy/test`, tracing to file.
- Empty alternate-screen app that quits on `q` and always restores the terminal (also on panic).
- **Done when:** `cargo run` shows a blank frame and exits cleanly.

### M1 — Fetch & dump (1 day)
- `net` + `dom`: CLI `btui --dump <url>` prints extracted visible text (tags stripped,
  scripts/styles removed, entities decoded, charset handled).
- Error paths: DNS failure, TLS error, timeout, 404/500, unsupported content-type, binary body.
- **Done when:** `btui --dump https://example.com` prints sensible text for 10 varied real sites.

### M2 — Static page renderer (2–3 days) — **the core**
- `style` + `layout` + `page` for the subset in section 4 (no forms yet).
- Full-screen viewer with j/k/space/gg/G scrolling and a scrollbar.
- Golden tests: fixture HTML → expected `Page` lines at widths 40/80/120.
- **Done when:** a dozen fixture pages and 5 real articles render cleanly and wrap correctly.

### M3 — Links, navigation, address bar (1–2 days)
- Link focus/highlight, Enter to follow, relative URL resolution, back/forward/reload.
- Address bar editing (cursor, word delete, Home/End), Enter navigates, Esc cancels.
- Loading state, cancellation, error pages inside the viewport (not crashes).
- **Done when:** you can browse a static site (e.g. a docs site) start to finish without leaving the TUI.

### M4 — Tabs, history, find, polish (2 days)
- Tabs (new/close/switch, per-tab history), global history persisted to disk.
- Find-in-page with highlight and next/prev. Bookmark toggle (persisted).
- Themes, `NO_COLOR`, resize handling, mouse wheel scrolling (optional).
- **Done when:** daily-driving simple sites is comfortable.

### M5 — Forms & search (2 days)
- Text inputs, textarea, select, submit buttons; GET and urlencoded POST; cookies kept across requests.
- Search from address bar when input is not a URL (configurable template).
- **Done when:** a search engine results page and a login-free GET form work end to end.

### M6 — v0.1 release (1 day)
- README with keybindings + config reference, `--help`, cross-platform build notes
  (Linux, macOS, Windows Terminal), version tag, known-limitations section.
- **Done when:** a fresh clone builds and runs following only the README.

**Total to v0.1: roughly 9–12 focused days.**

## 7. Later (post-v0.1, not planned in detail)
- **Better CSS**: simple selector matching, class/id rules, inheritance, `display:none`.
- **Images**: sixel / kitty graphics protocol / half-block rendering, with a text fallback.
- **Reader mode**, dark-mode inversion of light pages, custom stylesheets.
- **Downloads** (`d`) and upload fields, POST multipart.
- **Headless rendering backend (8.2)** for JS-heavy pages.
- **Tabs as sessions**, restore on start; `btui --dump` as a pipe-friendly HTML-to-text tool.
- **Performance**: incremental layout on resize, caching of parsed pages, render only the visible viewport (already assumed by design).

## 8. Risks & open decisions

### 8.1 Layout complexity
HTML/CSS layout can absorb unlimited effort. Mitigation: the fixed subset in section 4,
treated as "everything else is block flow"; fixtures + golden tests; no attempt at pixel fidelity.

### 8.2 JavaScript-heavy sites
Text-mode rendering can't run JS. Decide per page whether to show a notice ("this page needs
JavaScript — N elements hidden"). Later option: a second backend that drives a local headless
Chromium via CDP, extracts the rendered DOM/accessibility tree, and feeds it into the same
`style → layout` pipeline (still text, not pixels). Keep `Page` as the seam so this can be added
without touching the UI. Not before v0.1.

### 8.3 Terminal quirks
Wide characters (CJK, emoji), combining marks, tabs, control characters in page text, truecolor vs 256.
Mitigation: one cell-width function (unicode-width), sanitize all page text (strip control chars),
test with CJK/emoji fixtures, `NO_COLOR`/mono theme.

### 8.4 Network & security
Untrusted HTML must never reach the terminal as escape sequences (strip ESC/CSI/C1 before layout).
TLS via rustls + webpki roots. Cap response size and decompression (zip-bomb guard).
No JS engine in text mode = no script attack surface. Cookies stored in a plain file for now; say so in README.

### 8.5 Performance
Huge pages (multi-MB DOM): cap node count / body size; layout only the viewport lazily if needed;
profile before optimizing; rendering must stay under ~16 ms per frame.

### 8.6 Open decisions (need an answer before M0)
1. Stack: Rust + ratatui (recommended) vs Go + bubbletea vs Python + textual?
2. Browser name/binary: `btui`?
3. After v0.1, is JS support (8.2) a goal, or is "text-mode only, fast" the identity?

## 9. Repository layout

```
btui/
├── Cargo.toml
├── README.md
├── PLAN.md              ← this file
├── src/
│   ├── main.rs          # CLI, terminal lifecycle
│   ├── app.rs           # event loop, state transitions
│   ├── input.rs         # keymap, modes
│   ├── net.rs           # fetch, cookies, errors
│   ├── dom.rs           # parse + charset
│   ├── style.rs         # UA styles + inline styles
│   ├── layout.rs        # box tree → Page lines
│   ├── page.rs          # Page/Cell/Link/Field view model
│   ├── session.rs       # tabs, history, bookmarks, config
│   └── ui/              # ratatui widgets: page view, address bar, tabs, status, find
├── tests/
│   ├── fixtures/        # HTML pages (heading, nested lists, table, pre, forms, cjk, …)
│   └── render.rs        # golden snapshot tests
└── .gitignore           # /target, *.log
```

## 10. Testing strategy
- **Unit**: charset detection, URL resolution, whitespace collapsing, word wrap (with wide chars),
  color mapping, escape-sequence sanitizing.
- **Golden snapshots**: `fixture.html` → text snapshot at 40/80/120 columns; update only on purpose.
- **UI snapshots**: ratatui `TestBackend` for the full frame (tabs, address bar, focused link).
- **Integration**: spin up a tiny local HTTP server in tests for redirects, cookies, errors, forms —
  no internet needed in CI; a separate opt-in suite hits ~10 real sites.
- **Manual**: a checklist per milestone against real sites; keep a `MANUAL_TESTS.md` log of pages
  that render badly, so regressions are noticeable.

## 11. Immediate next steps
1. Answer the open decisions in 8.6.
2. Start M0: scaffold the project, terminal setup/teardown, `q` to quit.
3. Move to M1 and get `--dump` working before touching any layout code.
