# BTUI — feature parity matrix (living definition of done for v1.0)

Every row is either **Done** or listed as an **exception** with a reason. Update this
file in the same commit as the release that changes a row. Sources of truth for
"done": the relevant milestone gate in `PLAN.md` §13 plus the spec-suite pass rates
listed below the table.

Status values: `todo` · `partial` · `done` · `exception` · `n/a`

| Area | v1.0 target (PLAN.md) | Status | Release | Notes / exception |
|------|-----------------------|--------|---------|-------------------|
| HTML tree construction & DOM | WHATWG HTML complete, DOM Living Standard | todo | v0.1 → v0.5 | simplified builder until v0.5 |
| Shadow DOM, custom elements, templates | complete | todo | v0.5 / v0.7 | |
| CSS core (selectors, cascade, box model, flex, tables, floats, positioning) | CSS 2024: layout-affecting subset | todo | v0.2 | |
| CSS grid, multicol, bidi, logical props | complete | todo | v0.5 | subgrid tier 3 |
| CSS animations, transitions, Web Animations | complete | todo | v0.2 → v0.5 | cell-affecting properties only (see PLAN 7.6) |
| CSS media & container queries | complete | todo | v0.2 / v0.5 | features mapped per PLAN 7.2 |
| CSS visual effects | mapping table | todo | v0.2+ | radius, shadows, gradients, filters, 3D transforms: approximated or ignored — documented |
| JavaScript language | ECMAScript 2024 complete | todo | v0.3 → v0.5 | core at v0.3, full at v0.5 |
| JavaScript built-ins & Intl | ES2024 + ECMA-402 | todo | v0.3 → v0.5 | CLDR subset |
| RegExp | ES2024 (v flag, lookbehind, \p) | todo | v0.3 → v0.5 | |
| Modules & eval | import/export, import maps, eval/new Function | todo | v0.5 | CSP-gated |
| WebAssembly | wasm 1.0 interpreter + proposals | todo | v0.8 | no JIT; SIMD tier 3; no threads |
| Web APIs: DOM/HTML/CSSOM/events | see PLAN §10 | todo | v0.4 → v0.5 | |
| Web APIs: fetch, XHR, streams, WebSocket, SSE | complete | todo | v0.4 → v0.8 | |
| Web APIs: workers, service workers, IndexedDB, storage | complete | todo | v0.5 → v0.7 | SAB only under cross-origin isolation |
| Web APIs: Canvas 2D, static SVG, Web Animations | complete | todo | v0.8 | bitmap-font canvas text |
| Web APIs: WebGL/WebGPU | — | exception | — | no GPU in a terminal browser |
| Web APIs: WebRTC, media capture | — | exception | — | no camera/microphone |
| Web APIs: device APIs (BT, USB, Serial, HID, MIDI, sensors, geolocation) | — | exception | — | no hardware access |
| Web APIs: payments, WebAuthn, credentials | — | exception | — | password manager instead |
| Web APIs: Push, Notifications daemon | — | exception | — | in-session notifications only |
| Media: `<audio>`/`<video>` | external player handoff | todo | v0.8 | no in-terminal decode, MSE, EME/DRM |
| Graphics: images (PNG/JPEG/GIF/WebP/BMP/ICO) | own decoders + sixel/kitty/iTerm2/half-block | todo | v0.8 | AVIF tier 3 / exception |
| SVG | static rendering subset | todo | v0.8 | no filters, no SMIL |
| MathML | linear text approximation | todo | v0.5 | documented approximation |
| Download manager | complete | todo | v0.4 → v0.6 | |
| History, bookmarks, find, zoom, reader mode | complete | todo | v0.4 | |
| Tabs, session restore, crash recovery, tab search | complete | todo | v0.1 → v0.9 | tab groups tier 2 |
| Private windows | complete | todo | v0.4 | |
| Passwords & autofill | complete | todo | v0.7 | |
| Extensions | own WebExtensions-shaped API | todo | v0.7 | Chrome/Firefox extensions not loadable — exception |
| Devtools (elements, console, debugger, network, storage, perf) | complete | todo | v0.7 | |
| Sync | self-hosted, E2EE | todo | v0.9 | no hosted service |
| Networking: HTTP/1.1, HTTP/2 | complete | todo | v0.1 / v0.6 | |
| Networking: HTTP/3 + QUIC | complete | todo | v0.8 | requires OpenSSL ≥ 3.5 or own TLS 1.3 layer |
| Networking: proxy (HTTP CONNECT, SOCKS5, PAC), DoH, cache | complete | todo | v0.5 → v0.8 | PAC evaluated with own JS engine |
| Security: TLS, cert validation, HSTS | complete | todo | v0.2 → v0.7 | |
| Security: SOP, CORS, CSP 3, mixed content, frame protections | complete | todo | v0.6 | |
| Security: multi-process site isolation + seccomp sandbox | complete | todo | v0.6 → v0.7 | single-process before v0.6, documented |
| Security: permissions, site-data manager, Clear-Site-Data | complete | todo | v0.6 / v0.7 | |
| Privacy: tracking protection, 3rd-party cookie blocking, HTTPS-first, GPC/DNT | complete | todo | v0.7 | |
| Shell: internal pages (btui://), settings, search engines, command palette, mouse | complete | todo | v0.4 | |
| Printing | export text / Markdown / HTML | todo | v0.4 | no PDF layout engine — exception |
| Accessibility: keyboard-only operation, themes, reduced motion | complete | todo | throughout | |
| Windows / macOS native | — | exception | — | Linux primary; macOS later; Windows via WSL only |

## Conformance reports (filled at each release)

| Suite | Scope | Report |
|-------|-------|--------|
| test262 | ES2024 manifest | not yet run |
| test262 Intl | ECMA-402 manifest | not yet run |
| html5lib-tests | tree construction | not yet run |
| WPT subset | DOM, HTML, CSS, URL, encoding, fetch, streams, workers | not yet run |
| wasm spec tests | wasm 1.0 + supported proposals | not yet run |

## Exception policy

An exception must state (1) why the feature is out of reach for a terminal browser
built from scratch, (2) the substitute users get, if any, and (3) where the README
mentions it. Exceptions are reviewed at v1.0 sign-off; nothing else may be silently
omitted.
