# BTUI — a terminal web browser in C++ (from scratch)

Browser core, CSS engine and JavaScript runtime, all written in this repo. Only the
OS, OpenSSL and zlib are linked from outside.

## 1. What we are building

A keyboard-driven web browser that lives in the terminal: type a URL, fetch the page,
apply its CSS, run its JavaScript, and render the result as styled, wrapped text.
Follow links, go back, keep tabs and history. Fast, scriptable, works over SSH, no GUI,
no browser engine underneath.

Three pillars, built in this order:

| Pillar | What it owns | Release |
|--------|--------------|---------|
| **Browser core** | terminal layer, HTTP/1.1+TLS, HTML parser, DOM, text layout, UI | **v0.1** static pages, **v0.2** CSS |
| **CSS engine** (own) | CSS parser, selectors, cascade, computed values, box model, flexbox, media queries | **v0.2** |
| **JavaScript runtime** (own) | lexer, parser, bytecode VM, GC, built-ins, RegExp, DOM/Web API bindings, event loop | **v0.3** |

### Non-goals
- Pixel-accurate rendering, video, canvas, WebGL, SVG rendering
- JIT, WebAssembly, threads/SharedArrayBuffer
- 100% web-platform conformance; we target "static and moderately dynamic real sites
  render and work", with gaps listed in the README
- `eval` / `new Function` (code generation from strings) — off in v0.3, revisited later

## 2. Stack & ground rules

**C++20, CMake + Ninja, one binary `btui`.** Everything application-level is written
here from scratch; the only external code is system libraries that cannot sensibly be
reimplemented:

| Need | Source | Own code |
|------|--------|----------|
| Compiler | g++ 13 / clang++ 18, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` | — |
| Build | CMake ≥ 3.20, Ninja, CTest | `CMakeLists.txt` |
| OS | POSIX: `termios`, `poll`, sockets, `getaddrinfo`, `fcntl` | RAII wrappers |
| TLS | OpenSSL `libssl`/`libcrypto` | non-blocking glue, hostname verification setup |
| Compression | zlib `libz` | framing + size caps |
| Everything else | **none** | terminal, renderer, reactor, URL, HTTP, cookies, HTML, **CSS engine**, layout, **JS runtime (lexer/parser/compiler/VM/GC/regexp/built-ins/Web APIs)**, UI |

Explicitly **not** used: ncurses, libcurl, lexbor/gumbo, libxml, any TUI/HTML/CSS/JS
library or engine (no QuickJS, V8, JavaScriptCore, Duktape, mujs, libcss, servo bits).
`std::to_chars` for double formatting and `std::from_chars` for parsing are standard
library and allowed.

**Why C++20 rather than C17:** DOM, style trees, ASTs, GC-managed objects and wrapped
cell lists are pointer-heavy; RAII, `std::string_view`, `std::variant`, `std::span` and
containers remove most footguns at zero runtime cost. Algorithms stay plain procedural
code. If C is a hard requirement, the same plan applies with hand-written arenas/vectors
and roughly 1.5× the time.

## 3. Architecture

**One thread, one `poll()` reactor, no locks.** Keyboard input, non-blocking sockets
(TLS included), timers and JavaScript jobs all live in the same event loop. That is
what lets a script's `fetch()`, a `setTimeout`, a keypress and a layout invalidation
interleave deterministically. Cancellation is closing the fd and freeing the `SSL`.

```
 stdin ─► key decoder ─► input mode ─► App state ─► frame diff ─► stdout
                                          ▲  │
                    NetResult / JsResult   │  ▼
                                          │ Session (tabs, history, cookies, config)
                                          │  │ URL / load
                                          │  ▼
                          ┌───────────────┴────────────────┐
                          │ Reactor: poll(stdin, sockets,  │
                          │ timers, self-pipe)  ──► tasks  │
                          └───────┬────────────────┬───────┘
                   network task   │                │  JS job / microtask
                                  ▼                ▼
                    ┌──────────────────┐  ┌──────────────────────────────┐
                    │ net: HTTP/1.1    │  │ js: bytecode VM + GC heap    │
                    │ TLS, redirects,  │  │            ▲   │             │
                    │ gzip, cookies    │  │   compile  │   ▼             │
                    └────────┬─────────┘  │  ┌─────────┴──────────────┐  │
                             │ bytes      │  │ DOM / CSSOM / Web APIs │  │
                             ▼            │  │ (document, Element,    │  │
                    ┌──────────────────┐  │  │  style, events, fetch) │  │
                    │ html: charset →  │  │  └───────────┬────────────┘  │
                    │ tokenizer → tree │◄─┼──────────────┘ create/parse │
                    │ builder → DOM    │  └──────────────┼───────────────┘
                    └────────┬─────────┘                 │ mutation → dirty
                             ▼                           ▼
                    ┌──────────────────────────────────────────────────┐
                    │ css: parse → selectors → cascade → computed      │
                    └──────────────────────┬───────────────────────────┘
                                           ▼
                    ┌──────────────────────────────────────────────────┐
                    │ layout: box tree + viewport → Page (styled cells)│
                    └──────────────────────┬───────────────────────────┘
                                           ▼
                                  ui screens (page view, tabs, bars)
```

Key rules:
- **`Page` is pure data** (lines of styled cells, link spans, form fields, title, base
  URL) and independent of the terminal. Rendering, scrolling and hit-testing only read it.
- **DOM is the single source of truth.** HTML parsing, JS DOM APIs, form state and CSS
  matching all operate on the same node tree. JS mutations mark nodes/ancestors dirty.
- **One pipeline per update:** DOM dirty → restyle (selector match + cascade) → relayout
  (dirty subtree, or whole page if the viewport width changed) → paint into the frame.
  The pipeline runs when the reactor is idle and JS has nothing queued (the "settle" step),
  so a burst of DOM changes costs one layout, not one per change.
- **JS never blocks the UI.** Scripts run in bounded slices on the same thread; a budget
  interrupt aborts runaway code and shows a page-level error, the browser stays alive.

### Modules
| Module | Responsibility |
|--------|----------------|
| `term/` | RAII terminal guard (raw mode, alt screen, restore on exit/panic/signal), key decoding, resize, color capability. |
| `render/` | Cell grid, front/back diff, SGR emission (16/256/truecolor, `NO_COLOR`), wide chars, synchronized output. |
| `reactor/` | `poll()` loop, fd registry, timers (min-heap), immediate/microtask queues, self-pipe wakeups, task budget accounting. |
| `net/` | `url` (RFC 3986), `http` (request/response, chunked, redirects, gzip caps), `tls` (OpenSSL, SNI, verify), `cookies` (RFC 6265 subset). |
| `html/` | charset sniffing, HTML5 entity table (generated), tokenizer, tree builder → `dom::Document`. |
| `dom/` | Node tree (Element/Text/Comment/Document/DocumentFragment), attributes, classList/dataset, events (capture/target/bubble, listeners), mutation hooks, HTML fragment serialization. |
| `css/` | tokenizer + parser (rules, at-rules, declarations, `!important`, `var()`), selector parser/matcher + specificity, stylesheet & UA sheet, cascade, computed values, property table. |
| `layout/` | Box tree, block/inline/table/flex formatting, absolute positioning, borders/margins/padding in cells, text wrap, → `Page`. |
| `page/` | View model: `Cell { char32, fg, bg, attrs, link }`, link spans, fields, title, base URL, anchors. |
| `js/` | `value` (tagged value), `heap` + `gc` (mark-sweep), `lexer`, `parser` + `ast`, `bytecode` compiler, `vm` (frames, environments, exceptions, builtins), `regexp`, `builtins/`, `web/` (DOM/CSSOM/events/fetch/timers/storage), `jobs` (promises/microtasks). |
| `session/` | Tabs, per-tab history, global history, bookmarks, config (`~/.config/btui/config.toml`, own parser). |
| `input/` | Keymap, modes (normal, address-edit, find), overrides. |
| `ui/` | Page view + scrollbar, tab bar, address bar, status bar, find bar, help, error pages, JS error console. |
| `app/` | State machine tying reactor, session, loader, pipeline and UI together. |
| `main` | CLI (`btui [URL]`, `--dump`, `--version`, `--help`, `--config`, `--no-js`, `--no-css`), signals. |

### Error handling convention
No exceptions across module boundaries; fallible functions return `Result<T>` or
`bool` + out-param. JS exceptions are VM values traveling through handler tables, never
C++ exceptions. C++ exceptions only at top level to restore the terminal. All page
text is sanitized: C0 controls except `\t\n`, C1/ESC and bidi controls are stripped
before layout, so untrusted HTML, CSS or JS can never emit terminal escape sequences.

## 4. Terminal layer (own, ~600 lines)

- Raw mode via `termios`; alt screen; cursor hide; restore on exit, panic, and `SIGINT/SIGTERM/SIGHUP` (atexit + terminate handler + SIGSEGV handler that restores then re-raises).
- Input: non-blocking stdin, UTF-8 + CSI/SS3 decoding into `Key` (`Char`, `Enter`, `Tab`, `Backspace`, `Esc`, arrows, `PgUp/PgDn`, `Home/End`, `Ctrl-*`, `Alt-*` via ESC prefix, `Resize`, `MouseWheel`). Lone ESC resolved by short timeout.
- Output: back buffer of cells, diff against front buffer, emit cursor moves + SGR + text only for changed runs, one `write()` per frame inside synchronized-output markers.
- Cell widths via `wcwidth`; combining marks attach to the previous cell; replacement char for undecodable bytes. `SIGWINCH` → resize flag via self-pipe.

## 5. Network layer (own HTTP/1.1, OpenSSL for TLS)

- URL: RFC 3986 parse/resolve/normalize; schemes `http`, `https` (others → clear error page); fragment kept client-side; empty path → `/`.
- Connect: `getaddrinfo`, non-blocking connect, poll with timeout, TLS handshake. TLS 1.2+, SNI, system trust store, hostname verification mandatory; certificate errors shown as a page, never bypassed by default.
- Request: `GET` and urlencoded `POST`, `Host`, `User-Agent: btui/<ver>`, `Accept`, `Accept-Encoding: gzip`, `Connection: close`. One request per connection in v0.3.
- Response: status line, case-insensitive headers, `Content-Length` | `chunked` | read-to-close, body cap 8 MB, decompressed cap 16 MB, redirects (301/302/303/307/308, relative Location, method rules, max 10, loop detection).
- Timeouts: connect 10 s, headers 20 s, body idle 20 s, overall 60 s. Cancel = close fd, free SSL. `TlsStream::step()` state machine (`WantRead/WantWrite/Ok/Eof/Error`) unit-tested against the local test server.
- Content types: `text/html`, `application/xhtml+xml` → render; `text/plain` → as-is page; others → "cannot render" page with type and size. `application/javascript` for scripts.

## 6. HTML

- Charset: BOM, `Content-Type`, `<meta charset>` → UTF-8 (UTF-8, Latin-1/CP1252, UTF-16 BOM; CP125x via table or `iconv` which is libc).
- Entities: full HTML5 named set generated into a sorted static array (~2 200 entries, binary search) by `tools/gen_entities`; output committed.
- Tokenizer: tags, attributes in all quoting styles, comments, doctype, CDATA-as-bogus-comment, rawtext for `script/style/textarea/title`, character references in text and attributes, unclosed tags at EOF.
- Tree builder: open-element stack, simplified insertion modes (initial, before html/head, in head, after head, in body, in table, in table body/row/cell, in select). Implicit `html/head/body`, void elements, implied end tags (`p/li/dt/dd/option/optgroup/tr/td/th/thead/tbody/tfoot`), formatting elements (`b/i/em/strong/u/s/code/a`) via a reconstruction list, stray end tags ignored, `template/svg/math` skipped as opaque subtrees.
- **Known gaps (deliberate):** no foster parenting, no adoption agency algorithm, simplified `<form>` pointer handling, no quirks-mode differences. Affects malformed pages only; fixtures pin the simplified output. Fragment parsing (`innerHTML`, `insertAdjacentHTML`) uses the same tokenizer/tree builder with a context element.
- Serialization (`innerHTML` getter, `outerHTML`): escaped text/attributes, void elements, raw text for script/style.

## 7. CSS engine (own, from scratch)

### 7.1 Parsing
- Tokenizer per CSS Syntax Level 3: idents, functions, at-keywords, hashes, strings, urls, numbers/dimensions/percentages, delim, whitespace, comments, escapes; bad-string/bad-url recovery; error recovery to the next rule or declaration boundary.
- Parser: qualified rules, at-rules with prelude + block, declaration lists; CSS Nesting parsed as flat selectors where feasible (tier 2).
- At-rules: `@media` (7.5), `@import` (fetch + splice, cycle/depth guard, respects media), `@supports` (property-support test), `@layer` (ordered layers in the cascade), `@charset`; `@font-face`, `@keyframes`, `@page`, `@container` parsed and skipped safely.
- Declarations: custom properties (`--x`) stored raw; `var(--x, fallback)` substituted at computed-value time with cycle detection; `!important`; one bad declaration is dropped, never the whole rule.

### 7.2 Selectors
- Simple: type, universal, `.class`, `#id`, attribute (`[a]`, `=`, `~=`, `|=`, `^=`, `$=`, `*=` with `i`/`s` flags), pseudo-classes.
- Combinators: descendant, child `>`, next-sibling `+`, subsequent-sibling `~`.
- Pseudo-classes: `:root`, `:empty`, `:first-child`, `:last-child`, `:only-child`, `:nth-child(An+B [of S])`, `:nth-last-child`, `:first-of-type`, `:last-of-type`, `:only-of-type`, `:nth-of-type`, `:nth-last-of-type`, `:not()`, `:is()`, `:where()`, `:has()` (tier 2, no nesting), `:link`/`:any-link` (`a[href]`, `area[href]`), `:focus`, `:focus-within`, `:focus-visible` (= focus), `:hover` (= pointer/focused element), `:active` (= focused), `:checked`, `:disabled`, `:enabled`, `:required`, `:optional`, `:read-only`/`:read-write`, `:placeholder-shown`, `:target`, `:lang()` (from `lang` attr).
- Pseudo-elements: `::before`, `::after` (with `content`), `::marker` (driven by UA list rules), `::selection`/`::placeholder` skipped.
- Matching: right-to-left over the DOM; each stylesheet keeps buckets by rightmost simple selector (id / class / tag); results cached per (node, stylesheet generation). `:has()` bounded evaluator to avoid blowups.
- Specificity `(a,b,c)`, source order, origin/importance, inline style, `@layer` order.

### 7.3 Cascade & computed values
- Order: UA normal → author normal (layers in declaration order, unlayered wins) → author `!important` → UA `!important`.
- Inheritance for inherited properties; CSS-wide keywords `inherit`, `initial`, `unset`, `revert`.
- Computed-value stage: font-size chain (`em`, `rem`, `%`, keywords), lengths converted to terminal cells — **1 cell = 1ch = 8px**, so `8px = 1 cell`, `1em = font-size/8 cells`; `vw/vh` = viewport cols/rows; percentages kept until layout. Non-zero lengths round up to at least 1 cell for borders/padding/margins; box widths floor to whole cells.
- Font size cannot change glyph size in a terminal, so it maps to emphasis: `< 0.85em` normal, `≥ 1.25em` bold, `≥ 1.75em` bold + ruled/uppercase ("display"), weight ≥ 600 bold, italic attr, `font-variant: small-caps` → uppercase.
- Shorthand expansion: margin, padding, border*, background (color part), font (size/weight/style/line-height), flex, gap, list-style, overflow, outline, inset, place-*.
- Colors: 148 named, hex 3/4/6/8, `rgb()/rgba()/hsl()/hsla()` (comma and space syntax), `currentColor`, `transparent`; real value kept, quantized to 16/256/truecolor at paint time; `NO_COLOR` and mono theme force defaults.
- `calc()` with `+ - * /` over lengths/percentages/numbers (tier 2: `min()/max()/clamp()`), `attr()` for `content` (tier 2).

### 7.4 Property table (v0.2 target)
- **Box**: `display` (block, inline, inline-block, none, list-item, flex, inline-flex, table, inline-table, table-row-group/header-group/footer-group/row/cell/caption, contents), `position` (static, relative, absolute, fixed, sticky→relative), `top/right/bottom/left/inset`, `float/clear`, `width/height/min-*/max-*` (plus HTML attributes), `margin-*`, `padding-*`, `border-*-width/style/color`, `box-sizing`, `overflow(-x/-y)`, `z-index`, `vertical-align` (sub/sup approximated).
- **Typography**: `color`, `background-color`, `font-family` (ignored, always monospace), `font-size` (emphasis mapping), `font-weight`, `font-style`, `font-variant`, `line-height` (≥ 1.75 inserts a blank line between wrapped lines; otherwise ignored), `text-align` (left/center/right/justify→left), `text-decoration` + color, `text-transform`, `text-indent`, `text-overflow` (ellipsis), `white-space`, `word-break`, `overflow-wrap`, `letter-spacing` (ignored), `visibility`, `opacity` (≥ 0.5 normal, < 0.5 dim, 0 hidden), `content`, `direction` (ltr only, rtl falls back with notice).
- **Lists/tables**: `list-style-type` (disc, circle, square, decimal, lower/upper-alpha, lower/upper-roman, none), `list-style-position`, `border-collapse`, `border-spacing`, `table-layout`, `caption-side` (top only), `empty-cells`.
- **Flexbox**: `flex-direction`, `flex-wrap`, `flex-grow`, `flex-shrink`, `flex-basis`, `flex`, `order`, `justify-content`, `align-items`, `align-self`, `align-content`, `gap/row-gap/column-gap`.
- **Parsed but ignored**: transforms, transitions, animations (jump to final state), filters, shadows, grid (rendered as block flow), `background-image` (a `[img]`-style placeholder is not drawn).
- **Presentational hints**: `bgcolor`, `color`, `width`, `height`, `align`, `border`, `cellpadding/cellspacing`, `size`, `face`, `<font>` mapped to declarations at lowest author priority.

### 7.5 Media queries & feature mapping
- `@media` and `<link media>`: `all`/`screen` true, `print`/`speech` false, `not`, `only`, `and`, comma lists.
- Features: `width/min-width/max-width` (viewport cols × 8px), `height/min-height/max-height` (rows × 16px), `aspect-ratio`, `orientation`, `hover: none`, `pointer: none`, `prefers-reduced-motion: reduce`, `prefers-color-scheme` (theme setting), `color`, `monochrome`, `scripting: enabled`.
- Range syntax (`(width >= 800px)`) supported by the same evaluator.

### 7.6 Incremental style
- Computed style cached per element; mutation marks the nearest styled ancestor dirty; restyle only dirty subtrees; full restyle on viewport resize, stylesheet load/change, `:focus`/`:hover` change; selector match cache keyed by stylesheet generation.

### 7.7 CSSOM (the surface JS sees)
- `document.styleSheets`, `CSSStyleSheet.insertRule/deleteRule/cssRules`, `CSSStyleRule`, `element.style` (`CSSStyleDeclaration` with camelCase properties, `getPropertyValue/setProperty/removeProperty/cssText`), `getComputedStyle(el)` (read-only), `matchMedia()` (matches + inert change listener), `CSS.escape`. No typed OM, no animation API.

## 8. Layout & rendering

Input: DOM + computed styles + viewport (cols × rows). Output: `Page` = absolute grid of styled cells. Horizontal unit: 1 cell; vertical: 1 line (16px). `%` resolved at layout, everything else at style time.

- **Box tree**: element boxes, anonymous block boxes around mixed block/inline content, anonymous table boxes, `::before/::after` generated boxes, text runs.
- **Block formatting**: vertical stacking; margin collapsing (adjacent siblings, parent/first-child, empty boxes); `width:auto` fills containing block minus margins/borders/padding; min/max-width; height auto = content; min/max-height; `box-sizing`; `overflow:hidden` clips.
- **Inline formatting**: line boxes, break opportunities at spaces/hyphens/soft breaks, `white-space` modes (normal, nowrap, pre, pre-wrap, pre-line, break-spaces), `text-align`, `text-indent` on first line, long-word breaking, ellipsis for nowrap+overflow.
- **Borders**: any non-none style with width > 0 drawn as solid box-drawing `─ │ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼` in the border color on each present side; radius ignored (square).
- **Backgrounds**: fill cells behind the box; `visibility:hidden` hides without removing space; `opacity` dims.
- **Tables**: auto table layout — min/max content widths per column, distribute to viewport, `colspan`/`rowspan`, `border-collapse` approximated, caption on top, cells aligned per `vertical-align` (top/middle/bottom in their row).
- **Flexbox**: row/column, wrap/wrap-reverse, grow/shrink resolved by iterative integer-cell distribution from `flex-basis`, `justify-content`, `align-items/self`, `align-content`, `gap`, `order`; nested flex supported.
- **Positioning**: `relative` offsets painted result without changing flow; `absolute` against nearest positioned ancestor (static position fallback); `fixed` approximated as absolute (pinned headers are post-v0.3); paint order = tree order with positioned boxes on top.
- **Floats**: approximated — a float narrower than half the container is placed left/right and following inline content in the same block avoids it via reduced available width; complex exclusions fall back to block stacking. Documented gap.
- **Replaced/generated**: `img` → `[image: alt]` placeholder (clickable inside `a`); `hr` → rule line; form controls → fixed-size widgets; `iframe/canvas/video/svg/math/template/object` → `[iframe: src]`-style placeholder or nothing; `script/style/noscript` never rendered.
- **Sanitizing**: C0 controls (except tab/newline), C1/ESC, bidi controls stripped; tabs → next 8-col stop; zero-width joiner handling via `wcwidth`.
- **Scrollbar**: 1 column at the right, proportional thumb, shown when content exceeds the viewport.
- **Viewport-only painting**: layout produces the full `Page` lazily per block; paint copies only visible lines into the cell grid; the frame budget is 16 ms.

## 9. JavaScript runtime (own, from scratch)

### 9.1 Language target for v0.3: "ES2017 minus the long tail"
- **Lexical**: Unicode identifiers (category tables for ID_Start/ID_Continue), numbers (decimal, hex/octal/binary, legacy octal in sloppy mode), strings and escapes (`\x`, `\u`, `\u{...}`), template literals, comments, automatic semicolon insertion.
- **Expressions**: all ES2017 operators plus `**`, `??`, `?.`, `&&=`, `||=`, `??=`; destructuring (array/object, nested, defaults); spread/rest; arrow functions; classes (`extends`, `super`, `static`, getters/setters; public fields tier 2, no private members in v0.3); tagged templates (basic); `new.target`; `typeof/in/instanceof/delete`.
- **Statements**: `var/let/const` (TDZ), function declarations/expressions with hoisting, `for`, `for-in`, `for-of` (array, string, Map, Set, arguments, NodeList, iterator protocol), `switch`, `try/catch/finally`, `throw`, labels, `with` (sloppy only), `debugger`.
- **Functions**: closures, default/rest params, `arguments` (mapped in sloppy mode), all `this` binding rules, `call/apply/bind`, `Function.prototype.toString` returns source slice, arrows inherit `this`.
- **Objects**: prototype chains, property descriptors (writable/enumerable/configurable), getters/setters, `for-in` order (integer keys ascending, then insertion), arrays with proper `length`/sparse semantics and all mutations.
- **Generators and async**: `function*`/`yield`/`yield*` via suspendable frames; `Promise` with spec job/microtask ordering; `async`/`await` compiled to resumable functions on top of generators; `queueMicrotask`.
- **Strict mode**: full semantics; sloppy mode supported where real sites depend on it (octal literals, `with`, undeclared assignment → global, mapped arguments, boxed `this`).
- **Excluded in v0.3** (clean error or silent "not supported" per case): `eval`, `new Function`, `Proxy`, most of `Reflect`, BigInt, private class members, `WeakRef`, `Intl`, typed arrays/ArrayBuffer, ES modules (`type=module`, import/export), workers, WebAssembly. Tier 2 (v0.3.x): modules, typed arrays, `Reflect`, `Intl` subset. Never: JIT, Wasm, threads.

### 9.2 Values, heap, GC
- **Value**: 16-byte tagged union — Undefined, Null, Boolean, Number (IEEE-754 double), String, Symbol, Object, plus internal Empty/Uninitialized (holes, TDZ).
- **Strings are UTF-16** (GC-managed buffers) so `length`, indexing, `charCodeAt`, surrogate pairs and regex offsets match JS semantics exactly; conversion to UTF-8 happens only at DOM/terminal/network boundaries.
- **Heap**: non-moving mark-sweep over GC things: Strings, Shapes/PropertyMaps, Objects (ordinary, arrays, functions, bound functions), Environments (closures), suspended generator/async frames, Promises, RegExps. Property keys interned.
- **Roots**: VM value stack, call frames, global object, job queues, active handles; **DOM↔JS** is a side table traversed during marking (a DOM node keeping its wrapper alive, wrapper pointing at the node) — no leaks when a page is closed. Temporary roots via a small `Handle` scope API used by built-ins.
- **Collection** on allocation threshold with adaptive sizing; **GC stress mode** (collect every allocation for N allocations) in tests; heap stats in `btui --js-heap-stats`; leak check: 1 000 navigations leave the heap flat.
- **OOM**: heap cap (default 256 MB per tab) aborts that page's JS context with an error banner, browser stays alive.

### 9.3 Compiler & VM
- **Front end**: lexer → recursive-descent + Pratt parser → AST with source positions; early errors (duplicate lexical names, bad `break/continue`, `return` outside function, strict-mode restrictions, invalid assignment targets); source kept for `toString` and stack traces.
- **Bytecode**: stack-based VM. Per function: constants pool, locals, operand stack, jump targets, exception handler table (pc range → handler, stack depth, finally routing). Closures via Environment records and upvalues; `with`/global dynamic lookup through the environment chain.
- **Frames**: function, pc, stack base, `this`, `new.target`, environment; generators/async suspend by copying the frame to the heap.
- **Dispatch**: computed-goto or switch loop; inline caches for property access are a post-v0.3 optimization only if profiles demand it. Target: 5–10M simple ops/sec — enough for typical site scripts.
- **Exceptions**: JS `throw` unwinds to the innermost matching handler, runs `finally` on every exit path, builds `Error.stack` from frames (`url:line:col`).
- **Runaway protection**: interrupt counter decremented at function entry and loop back-edges; at zero → "script exceeded its time budget" (default 5 s per task, configurable), that page's scripts are disabled until reload, UI never froze.
- **Call depth / stack cap**, and a bytecode size cap per script, to keep memory bounded.

### 9.4 Built-ins (v0.3)
`Object`, `Function`, `Boolean`, `Symbol` (well-known symbols + iterator protocol), `Error` + `TypeError ReferenceError SyntaxError RangeError URIError EvalError AggregateError`, `Number` (incl. `toFixed/toPrecision/toString(radix)`, `isInteger/isSafeInteger`, `parseInt/parseFloat`; shortest round-trip formatting built on `std::to_chars` plus ECMAScript's exponent/padding rules), `String` (all ES2017 methods, `replace` with function/replacement patterns, `split`, `match`, `search`, `matchAll`), `Array` (all ES2017 methods + `flat/flatMap`), `Math`, `Date` (UTC/local via libc, ISO string, components, `Date.parse` for ISO), `JSON` (parse/stringify with reviver/replacer/space/toJSON), `RegExp` (9.5), `Map/Set/WeakMap/WeakSet` (insertion order), `Promise` (+ `all/race/allSettled`), `Generator`/`AsyncFunction` prototypes, globals (`isNaN`, `parseInt`, `encodeURI(Component)`, `decodeURI(Component)`, `globalThis`), `console` → ring buffer shown in a JS-console overlay, never stdout.

### 9.5 RegExp engine
- Own backtracking VM over UTF-16 code units. Syntax: literals, classes (`\d\D\s\S\w\W`, ranges, negation), escapes, `.` (+ `s` flag), anchors `^ $`, `\b \B`, lookahead `(?=)`/`(?!)`, groups, non-capturing groups, backreferences, alternation, greedy/lazy quantifiers `* + ? {n,m}`; flags `g i m s u y`. Tier 2: lookbehind, named groups, full Unicode case folding (`u` mode property escapes), `d` flag.
- Parser → node graph → compiled backtracking program with a **step counter** (default 10M steps per match): catastrophic backtracking becomes an abort error, not a frozen terminal.
- Shared by `String.prototype.match/replace/split/search` and `RegExp.prototype.exec/test`.

### 9.6 Web API bindings (v0.3 target)
- **Window/globals**: `window`, `self`, `globalThis`, `document`, `location` (read-only href/protocol/host/pathname/search/hash/origin in v0.3), `history` (`length`, `back/forward/go` on tab history; `pushState/replaceState` tier 2), `navigator` (`userAgent`, `language`, `platform`, `onLine`), `innerWidth/innerHeight` (CSS px: cols×8, rows×16), `screen`, `localStorage/sessionStorage` (per-origin, file-backed, 5 MB cap), `console`, timers (`setTimeout/setInterval/clear*`, clamped ≥ 4 ms, nested ≥ 4 ms after 4 levels), `requestAnimationFrame` (~16 ms, callbacks run before paint), `queueMicrotask`, `performance.now()`, `fetch` (Promise; Headers/Request/Response basics; GET/POST, text/json/arrayBuffer), `XMLHttpRequest` (async; `open/send/setRequestHeader/onload/onerror/onreadystatechange/status/readyState/responseText/response/responseType`), `URL`/`URLSearchParams`, `atob/btoa`, `TextEncoder/TextDecoder`, `DOMParser` (text/html), `MutationObserver` (microtask delivery), `Event`/`CustomEvent`/`MouseEvent`/`KeyboardEvent`/`FocusEvent`/`InputEvent`, `getComputedStyle`, `matchMedia`, `alert/confirm/prompt` → in-page modal in the status area, `Image` (no-op loader).
- **DOM core**: `EventTarget` (`add/removeEventListener` with once/passive/capture, `dispatchEvent`, inline `on*` attributes and properties; capture → target → bubble; `stopPropagation/preventDefault`), `Node` (`nodeType/Name/Value`, `textContent`, parent/child/sibling traversal, `appendChild/insertBefore/removeChild/replaceChild/cloneNode/contains/normalize`), `Document` (`getElementById`, `getElementsByTagName/ClassName/Name`, `querySelector(All)` using the CSS selector engine, `createElement/TextNode/Comment/DocumentFragment`, `head/body/documentElement`, `readyState`, `currentScript`, `title`, `cookie`, `URL`, `referrer`, `forms/links/images`, `styleSheets`), `Element` (`tagName/id/className/classList/attributes/get/set/remove/hasAttribute`, `dataset`, `innerHTML/outerHTML/insertAdjacentHTML`, element traversal properties, `querySelector(All)`, `matches/closest`, `style`, approximate `getBoundingClientRect`/`offsetWidth/Height`, `scrollIntoView`, `focus/blur`, `click()`, form-control `value/checked/selected/disabled`), `Text`, `Comment`, `DocumentFragment`, `HTMLCollection`/`NodeList` (live vs static per common usage), `DOMTokenList`, `CSSStyleDeclaration`, `Storage`, `FormData` (basic).
- **Forms**: `input` (text, password, checkbox, radio, hidden, submit, button, search, number, email, url, tel, range → text field), `textarea`, `select/option`, `button`; events `input/change/submit/focus/blur/click/keydown/keyup`; `form.submit()/requestSubmit()`, validity stubs (`checkValidity()` true unless `required` empty).
- **`document.write`**: during parsing, text is fed back into the tokenizer; after load it wipes and rewrites the document, like `document.open()`.
- **Origin policy**: single-origin model — page scripts may fetch any URL, cookies come from the jar. Deliberately weaker than a real browser; documented, and a config switch (`js.network = false`) disables fetch/XHR.

### 9.7 Script loading & event loop integration
- Classic scripts: inline and `<script src>` (fetched through the same cache-less loader, executed before `DOMContentLoaded`); `defer` → after parse, in order; `async` → on arrival, in any order; parser-inserted scripts pause tokenization (our tokenizer is resumable). `onload`/`onerror` of `body`, `img`, `script` fire; `DOMContentLoaded` and `load` are dispatched.
- **Task sources** on the reactor: input events, network completions, timers, `rAF`, script-parse tasks. After every task: drain the **microtask queue** to empty (Promises, MutationObserver, `queueMicrotask`). Then if nothing is pending: settle (restyle → relayout) and paint.
- **DOM events from input**: link clicks, form submits, focus/blur, keydown/keyup/input reach JS listeners before the default browser action (which is skipped if `preventDefault()`), same order as a browser.
- **Dirty → restyle → relayout → paint** runs once per settle; navigation to a new document destroys the JS context (heap, timers, observers), so no leaks across pages.
- **Error surface**: uncaught exceptions and syntax errors go to the JS console overlay (`F12`-like key) and a dismissible status-bar badge, never fatal to the browser.

### 9.8 Safety model
- Interpreter only → no executable memory, no JIT bugs, no sandbox escape via codegen; all VM memory access goes through bounds-checked handles and checked casts that abort to a JS `TypeError` (or page-kill) rather than UB in release.
- Budgets: time per task (5 s), recursion depth, heap cap, regex step cap, script/bytecode size cap, fetch response caps, localStorage cap.
- Untrusted bytes from HTML/CSS/JS never reach the terminal unsanitized (section 8).
- Explicit threat-model note in the README: scripts run in-process, so resource limits are the boundary; run with `--no-js` or `js.network=false` for untrusted pages.

### 9.9 Conformance & validation
- **test262** (official ECMAScript suite, pinned checkout under `tests/test262`, gitignored) driven by a small harness with a manifest of the supported feature set; target: 100% of the manifest, and the pass count tracked per milestone so regressions are visible. Async/generators/an asyncTest harness included.
- **Optional differential oracle** for the parser and evaluator: Node 18 is available locally; a script runs random/synthetic programs through both and diffs results (not a build or test dependency).
- **Fuzzing**: libFuzzer targets for lexer/parser, bytecode verifier, regexp compiler/matcher, JSON, `URL`, file-format-independent; all run under ASan+UBSan.
- **GC tests**: stress mode over the whole test suite; heap-flat navigation test; DOM/JS cycle collection tests.
- **Performance smoke**: `tests/bench/` scripts (fib, property-heavy loop, regexp) with rough thresholds in CI to catch 10× regressions.

## 10. UI & keybindings (defaults)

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
| `Enter` (link/control) | follow / activate | `H/L`, `Alt-←/→` | back/forward |
| `r` | reload | `t` / `x` | new tab / close tab |
| `1–9`, `Ctrl-PgUp/PgDn` | switch tab | `/` | find in page |
| `o` | open URL in new tab | `n/N` | next/prev match |
| `y` | copy current URL (OSC 52) | `c` | JS console / error log |
| `?` | help | `q` | quit (confirm if >1 tab) |
| `Esc` | cancel load / close overlay | `Ctrl-R` | reload without cache |

Config `~/.config/btui/config.toml`: keymap overrides, home page, search URL template,
user agent, theme, `js = true|false`, `js.network = true|false`, `css = true|false`,
budget limits (script time, heap MB, regex steps), body caps.

## 11. Milestones

Each release is usable on its own: **v0.1** static text browser, **v0.2** full CSS
rendering, **v0.3** JavaScript. Estimates are guesses for one developer, Linux primary.
The JS engine is the largest piece — bigger than everything before it combined — so the
order is deliberate: CSS comes first because the JS DOM bindings reuse selector matching
and computed styles, and because a CSS-capable browser is already useful on its own.

### Phase 1 — browser core → v0.1 (≈ 3–4 weeks)

| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| M0 | **Skeleton** — CMake/Ninja, sanitizer option, flags, `--version/--help/--dump` stubs, logging, git | 0.5 d · **done** | `cmake --build build` produces `btui` |
| M1 | **Terminal layer** — termios guard, key decoding, resize, cell grid, diffed SGR output, restore on panic/signal; demo screen | 1.5–2 d | resize, wide chars, Ctrl-C/kill all leave the terminal clean |
| M2 | **HTTP client** — URL, plain HTTP GET, TLS, redirects, chunked, gzip, timeouts, caps, error taxonomy; `--dump` prints raw body | 2–3 d | 10 real HTTPS sites + local server cases pass |
| M3 | **HTML → DOM → text** — charset, entities, tokenizer, tree builder; `--dump` prints visible text | 2–3 d | sensible text for 10 real sites; fuzz clean under ASan |
| M4 | **Layout + page view** (minimal style: UA sheet, inline declarations, presentational hints — behind the interface the CSS engine later implements) | 2–3 d | fixture pages and 5 real articles render and wrap; golden tests |
| M5 | **Links, navigation, address bar** — focus/follow, relative URLs, back/forward/reload, fragments, editing, error pages | 2 d | a static docs site browsable start to finish |
| M6 | **Tabs, history, find, config, themes** | 2 d | daily-driving simple sites is comfortable |
| M7 | **Forms & cookies** — widgets, GET + urlencoded POST, cookie jar, search from address bar | 2 d | search results page and a GET form work |
| M8 | **v0.1 release** — README, keybindings, known limitations, tag | 1 d | fresh clone builds and runs from README alone |

### Phase 2 — CSS engine → v0.2 (≈ 4–6 weeks)

| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| C1 | **CSS parser + selectors** — tokenizer, rules, at-rule skeletons, declarations, custom properties; selector parser/matcher, specificity; `querySelector(All)` on DOM | 4–5 d | selector fixtures (every combinator/pseudo-class in 7.2) pass; `querySelector` golden tests |
| C2 | **Cascade & computed values** — origins/importance/layers, inheritance, CSS-wide keywords, shorthand expansion, colors, length/emphasis mapping, `var()` | 4–6 d | cascade fixtures with expected computed styles; UA sheet drives default rendering |
| C3 | **Layout upgrade** — block/inline formatting contexts, margins/padding/borders/background, width/height/min/max/overflow, `white-space`, alignment, lists, `::before/::after` | 5–7 d | style-gallery fixture renders as pinned snapshots; old M4 goldens either pass or are deliberately updated |
| C4 | **Tables, flexbox, positioning, floats, media queries** — `@import/@supports`, table layout with spans, row/column flex, absolute/relative, float approximation | 5–8 d | flex demo pages, a real pricing table and a real site nav render correctly at 80 and 120 cols |
| C5 | **Incremental restyle + performance** — dirty propagation, selector cache, resize/restyle timing | 2–3 d | 5 000-node page: restyle + layout under 50 ms; frame under 16 ms |
| C6 | **v0.2 release** — supported-CSS reference, theme/docs, fixtures, tag | 1–2 d | README documents every supported property and every known gap |

### Phase 3 — JavaScript runtime → v0.3 (≈ 10–16 weeks)

| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| J1 | **Values, heap, GC** — tagged values, UTF-16 strings, shapes/property maps, objects, mark-sweep, handle scopes, DOM↔JS side table, stress mode | 4–6 d | unit tests + GC stress harness clean under ASan; heap-flat after 10k create/drop cycles |
| J2 | **Lexer + parser + AST** — full 9.1 grammar, early errors, positions; fuzz targets | 6–8 d | parse-only test262 manifest green; fuzzer hours without findings |
| J3 | **Bytecode compiler + VM core** — expressions, control flow, functions, closures, objects, prototypes, classes, exceptions/finally, depth + time budgets | 8–12 d | language test suite green (closures, hoisting, `this`, prototypes, try/finally edge cases) |
| J4 | **Built-ins I** — Object, Function, Array, String, Number, Math, JSON, Error family, Symbol, iterators | 8–10 d | built-in test262 manifest green; JSON round-trip differential vs Node |
| J5 | **Generators, Promises, async/await** — suspendable frames, microtask queue, `queueMicrotask` | 5–7 d | async test262 manifest green; prompt microtask ordering tests |
| J6 | **RegExp engine + Date + Map/Set/WeakMap/WeakSet** — backtracking VM, step cap, string methods on top | 5–7 d | regex fixture suite + step-cap abort test; `Date` UTC/local tests |
| J7 | **DOM + CSSOM bindings** — Node/Element/Document, events with capture/bubble, `innerHTML`/fragments, `classList`, `style`, `getComputedStyle`, `querySelector` via `css/` | 8–12 d | script-driven DOM test pages pass; mutation → restyle → layout observed in tests |
| J8 | **Web APIs** — timers, rAF, `fetch`/XHR on the reactor, storage, URL/URLSearchParams, atob/btoa, TextEncoder/Decoder, DOMParser, MutationObserver, alert/confirm/prompt | 6–8 d | local-server integration tests: XHR JSON → DOM update; timer ordering; localStorage persists across restarts |
| J9 | **Script integration** — inline/src/defer/async, resumable tokenizer pause, `document.write`, events from input, settle pipeline, JS console overlay, `--no-js` | 4–6 d | 10 real JS-using sites (tabs, menus, form validation, fetch lists) work in the TUI |
| J10 | **Hardening** — test262 manifest 100%, GC stress, fuzz, leak/perf tests, differential runs, docs | 5–8 d | all gates green in CI; heap-flat navigation test over real sites |
| J11 | **v0.3 release** — supported-JS reference, exclusions list, tag | 1–2 d | README states exactly what JS/CSS/DOM is supported |

**Totals (solo, focused):** Phase 1 ≈ 3–4 weeks · Phase 2 ≈ 4–6 weeks ·
Phase 3 ≈ 10–16 weeks → **v0.3 in roughly 4–6 months**. Those numbers are deliberately
sober: a from-scratch CSS engine plus a from-scratch JS engine plus DOM bindings is a
serious systems project, and the table above is how it stays shippable in between.

### Phase 4 — post-v0.3 (horizon, not scheduled)
ES modules, typed arrays/ArrayBuffer, `Reflect` + `Proxy`, CSS grid subset, pinned
`position: fixed`, CSS Nesting, `@container`, downloads/uploads, `import` maps, faster
layout (incremental paint/dirty lines), image rendering (sixel/kitty), reader mode.

## 12. Risks & open decisions

### 12.1 Scope (the big one)
Three engines in one repo. Mitigation: the release ladder — v0.1 is useful without CSS or
JS, v0.2 without JS; every phase ends in a tagged, documented, tested state; nothing in
phase 3 changes phase 1/2 interfaces (the `css/` selector matcher and computed styles are
the contract the JS bindings consume).

### 12.2 GC and memory correctness
Hand-written GC is where C++ projects die. Mitigation: non-moving mark-sweep only; all
roots go through explicit handle scopes; DOM/JS references live in one traced side table;
GC-stress mode runs the whole test suite; ASan/UBSan in CI; a precise-write-barrier-free
design avoids the usual generational bugs. If collection bugs appear, the fallback is
"collect only at task boundaries" (bounded pause, simpler roots) before any fancier GC.

### 12.3 JS conformance rabbit hole
Full test262 is ~50k tests and includes features we explicitly exclude. Mitigation:
manifest-driven subset tied to 9.1, tracked as a number per milestone; feature exclusions
produce clear errors; differential testing vs Node 18 for built-ins we claim to support.

### 12.4 Regex and runaway scripts
Backtracking regexes and infinite loops can freeze a single-threaded browser. Mitigation:
step cap in the regex VM, time budget interrupt in the VM loop checked at calls/back-edges,
heap cap, recursion cap; all produce a page-level error and never block the UI.

### 12.5 Hand-written HTML + CSS fidelity
Malformed pages and complex CSS will render approximately. Mitigation: documented gaps
per phase; fixture + snapshot discipline; the DOM/CSSOM boundaries are narrow enough that
a vendored HTML tokenizer could be swapped in later without touching JS or layout.

### 12.6 Web API surface is unbounded
Every site uses a different slice of the DOM. Mitigation: tier lists in 9.4/9.6; a
"missing API" report in the JS console names the exact property accessed; `MANUAL_TESTS.md`
tracks real sites; add APIs by observed need, not by spec completeness.

### 12.7 Security
In-process JS means the process boundary is the only boundary: no JIT/Wasm keeps memory
safety, budgets bound CPU/memory, page text is sanitized before the terminal. Scripts can
make cross-origin requests by design (9.6) — documented, switchable off. Cookie jar is
plain text; say so. No sandbox claim beyond that.

### 12.8 Unicode
Strings are UTF-16 internally, UTF-8 at boundaries; identifier tables, case folding and
widths come from generated tables (`tools/gen_unicode`, output committed). Full Unicode
case folding and \p{...} escapes are tier 2; ASCII/Latin-1 fast paths first.

### 12.9 Open decisions (answer before the relevant phase starts)
1. **Language**: C++20 (recommended) or pure C17?
2. **System libs**: linking OpenSSL + zlib is assumed — confirm.
3. **Platform**: Linux-only for v0.1–v0.3 (termios/POSIX) with macOS later, or both from M1?
4. **JS target**: confirm 9.1 — "ES2017 minus the long tail", `eval`/`new Function` excluded,
   modules in v0.3.x rather than v0.3.
5. **CSS target**: confirm 7.2–7.4 (flexbox yes, grid rendered as block, floats approximated,
   `position: fixed` approximated).
6. **test262**: vendor a pinned checkout under `tests/` (gitignored, fetched by a script) — ok?
7. **Name/binary**: `btui`?

## 13. Repository layout

```
btui/
├── CMakeLists.txt
├── README.md
├── PLAN.md                    ← this file
├── .gitignore
├── src/
│   ├── main.cpp / version.hpp / log.{hpp,cpp}
│   ├── reactor/               # poll loop, fd registry, timers, job queues, budgets
│   ├── term/                  # termios guard, key decoding, resize
│   ├── render/                # cell grid, diff, SGR
│   ├── net/                   # url, http, tls, cookies
│   ├── html/                  # charset, entities, tokenizer, tree builder, fragment parsing
│   ├── dom/                   # Document/Node/Element, events, mutation hooks, serialization
│   ├── css/                   # tokenizer, parser, selectors, cascade, properties, computed values, media
│   ├── layout/                # box tree, block/inline/table/flex, positioning, paint → Page
│   ├── page/                  # Page/Cell/Link/Field
│   ├── js/
│   │   ├── value/ heap/ gc/   # tagged values, UTF-16 strings, shapes, mark-sweep, handles
│   │   ├── lexer/ parser/ ast/ bytecode/ vm/ regexp/
│   │   ├── builtins/          # object, function, array, string, number, math, json, date, promise…
│   │   └── web/               # window, document, element, events, timers, fetch/xhr, storage, cssom
│   ├── session/               # tabs, history, bookmarks, config, storage files
│   ├── input/                 # keymap, modes
│   ├── ui/                    # page view, tabs, address bar, status, find, js console
│   └── app/                   # app state machine, loader, settle pipeline
├── tools/
│   ├── gen_entities/          # HTML5 named entities → entities.inc (committed)
│   └── gen_unicode/           # ID_Start/Continue, case folding tables → unicode.inc (committed)
└── tests/
    ├── harness.hpp            # tiny assert/runner, no framework
    ├── fixtures/              # html/, css/, js/ feature pages
    ├── http_server.hpp        # in-process test server (sockets)
    ├── test_*.cpp             # unit + golden snapshot tests
    ├── test262/               # pinned checkout + manifest + runner (gitignored)
    ├── bench/                 # perf smoke scripts (fib, property loop, regexp)
    └── fuzz/                  # tokenizer, css, js parser, bytecode, regexp, json, url
```

## 14. Testing strategy

- **Unit**: URL resolve, charset, entities, whitespace collapse, wrap with wide chars, color
  mapping, sanitize, chunked/gzip caps, cookies, length/emphasis mapping, selector matching,
  specificity, cascade, shorthand expansion, value↔string conversions, number formatting,
  UTF-16 string ops.
- **Golden snapshots**: fixture HTML/CSS → `Page` cell snapshot at 40/80/120 columns
  (attrs rendered as markers); full 80×24 frame snapshots for UI; update only deliberately.
- **JS language tests**: own suite per feature + **test262** manifest run in CI (parse-only
  gate from J2, execution gate from J3 on).
- **Integration**: in-process HTTP server for redirects, chunked, gzip, cookies, errors,
  forms, XHR/fetch, timers ordering, DOM mutation → relayout; opt-in `BTUI_NET_TESTS=1` suite
  for ~10 real sites.
- **Robustness**: ASan/UBSan CI build; libFuzzer targets (HTML, CSS, JS parser/bytecode
  verifier, regexp, JSON, URL); GC stress mode; "kill at any point" terminal-restore check.
- **Performance smoke**: bench scripts with loose thresholds to catch 10× regressions;
  settle-time stats printed by `--stats`.
- **Manual**: per-milestone checklist against real sites; `MANUAL_TESTS.md` log of pages
  that render badly or scripts that error, so gaps and regressions stay visible.

## 15. Immediate next steps
1. Answer 12.9 (at minimum: C++20 vs C, JS/CSS target confirmation).
2. Start M1: terminal guard, key decoding, cell grid, diff renderer, demo screen.
3. M2: URL + plain HTTP GET behind `--dump`, then TLS.
4. Keep M0–M8 (v0.1) shipping before touching `css/` or `js/` code.

