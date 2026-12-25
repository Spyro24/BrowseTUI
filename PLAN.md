# BTUI — a terminal web browser in C++ (from scratch, full modern-web target)

Browser core, CSS engine, JavaScript runtime, Web APIs and browser shell — all written
in this repo. Only the OS, OpenSSL and zlib are linked from outside.

## 1. Target: modern-browser feature parity

The goal is fixed: **v1.0 is a browser whose feature set matches a modern desktop
browser — every feature, nothing waved off as "impossible in a terminal".** The parity
matrix below is the definition of done. The terminal constrains *output fidelity*
(characters, foreground/background colour, plus a pixel channel through terminal
graphics protocols), never the platform surface: GPU-class rendering is done on the CPU,
audio goes to the OS sound device, camera/microphone come from the OS devices, DRM is a
licensed plug-in behind our own EME API. The only thing not written in this repo is the
proprietary DRM CDM binary itself (and optionally patented codec implementations) —
everything else is ours.

| Area | v1.0 target | First usable | Terminal adaptation |
|------|-------------|--------------|---------------------|
| HTML & DOM | WHATWG HTML tree construction (complete), DOM Living Standard, shadow DOM, custom elements, templates, iframes | v0.1 simple → v0.5 full | none needed — DOM is abstract |
| CSS | CSS 2024 snapshot: Selectors 4, Cascade 5 (layers, nesting, scope), grid, flex, floats, positioning, tables, multicol, variables, counters, media + container queries, transitions/animations, logical properties | v0.2 core → v0.5 full | cell-resolution layout; visual-only effects via mapping table (§7.6) |
| JavaScript | ECMAScript 2024 complete: modules, classes with private members, generators, async/await, Proxy/Reflect, typed arrays, BigInt, WeakRef, RegExp incl. lookbehind/`\p{…}`, Intl (ECMA-402) | v0.3 core → v0.5 full | bytecode VM; optional baseline compiler in v1.x |
| WebAssembly | Interpreter for wasm 1.0 + bulk memory/reference types/exception handling (JIT as post-v1.0 optimisation if benchmarks demand) | v0.9 | pure interpreter, memory-safe |
| Web APIs | DOM/HTML/CSSOM, events, fetch/XHR/WebSocket/EventSource/WebTransport, streams, workers, Service Workers, IndexedDB, storage, Canvas 2D, SVG, Web Animations, observers, crypto.subtle, URL/Blob/File, history/navigation, clipboard, notifications, dialogs, WebCodecs | v0.4 → v0.9 | see §10 |
| Graphics | Own PNG/JPEG/GIF/WebP/BMP/ICO/AVIF decoders, SVG rasterizer, sixel/kitty/iTerm2/half-block output, Canvas 2D, **WebGL 1/2 and WebGPU on own CPU software rasterizers** (GLSL ES + WGSL compilers, depth/stencil/blending, textures, compute on worker threads) | v0.8 → v0.9 | frames rendered to a pixel layer and shown via the terminal graphics protocol; resolution and frame rate limited by the terminal link (functional, not fast) |
| Media | Own demuxers (MP4/WebM/Ogg/MP3/FLAC/WAV/TS), own decoders for FLAC/Opus/Vorbis/PCM and VP8/VP9/AV1, **in-terminal audio/video playback** (audio → OS sink, video → pixel layer), MSE, Web Audio API (full graph), WebCodecs; H.264/AAC/MP3/HEVC through an optional pluggable system-codec backend | v0.8 | no quality loss in the audio path (it's digital); video frame rate/resolution bounded by terminal image bandwidth |
| DRM / EME | W3C EME API complete, own ClearKey CDM, **CDM plug-in ABI** so a user-supplied licensed CDM (e.g. Widevine) decrypts; CDM binaries are proprietary and loaded, not written | v0.8 | decrypted media plays through the normal media path |
| Real-time media | WebRTC: ICE/STUN/TURN, DTLS-SRTP, SCTP data channels, PeerConnection, simulcast; `getUserMedia` (V4L2/ALSA/PipeWire), `getDisplayMedia` (X11/Wayland portal), remote audio → OS sink, remote video → pixel layer | v0.10 | remote video plays in a pixel layer; camera capture needs no display server |
| Device APIs | Web Bluetooth (BlueZ D-Bus), WebUSB (usbfs), Web Serial (termios), WebHID (/dev/hidraw), Web MIDI (ALSA seq), Geolocation (GeoClue2 + network), sensors/IIO, Battery, Idle/Wake Lock (logind), Vibration, Network Information, Contact Picker, File System Access, Speech (speech-dispatcher backend) | v0.10 | all through real OS interfaces; permission prompts per origin |
| Payments & auth | Payment Request API, basic-card sheet, service-worker payment handlers; WebAuthn CTAP2 (USB HID, NFC/PC-SC, BLE tier), platform authenticator via TPM 2.0, passkeys, attestation, conditional UI | v0.10 | in-page/status-line UI |
| Extensions | **Unmodified Chrome/Firefox WebExtensions**: `chrome.*`/`browser.*` API host, Manifest V3 + common MV2, CRX3/XPI load + verify, Chrome Web Store / AMO update URLs, content scripts in isolated worlds, service-worker backing, popups/options pages as overlays/tabs, blocking `webRequest` + `declarativeNetRequest`, native messaging, identity loopback OAuth, devtools/omnibox/history/bookmarks/downloads/cookies APIs; measured compatibility harness with a published per-extension list | v0.11 | extension UI (popups, panels, notifications) rendered as TUI overlays |
| PDF & printing | Own PDF reader (parser, xref/object streams, filters, encryption incl. AES, Type1/TrueType/CFF/CID fonts, images, shading, annotations, forms), PDF pages rendered to pixel layers + text extraction; own PDF writer and a **real paged print layout engine** (paged media, `@page`, page breaks, headers/footers, font subsetting); print via `lp`/CUPS and Windows print spooler | v0.11 | PDF pages shown as pixel layers with a text-mode outline/reader mode |
| Networking | HTTP/1.1, HTTP/2, HTTP/3 (QUIC), WebSocket, WebTransport, proxy (HTTP CONNECT, SOCKS5, PAC), DoH, HTTP cache | v0.1 → v0.9 | none |
| Security & privacy | TLS + cert validation, SOP/CORS/CSP, mixed content, cookies 6265bis, storage partitioning, tracking protection, HTTPS-first, private windows, per-site renderer processes + OS sandbox, permissions | v0.6 → v0.7 | none |
| Browser shell | tabs/session restore, history, bookmarks, downloads, find, reader mode, zoom, private window, password manager, autofill, extensions, devtools (inspector/console/debugger/network/storage/perf), view-source, save/export, settings + about: pages, search engines, mouse | v0.4 → v0.11 | terminal-native UI |
| Platform | **Linux and native Windows** (ConPTY + Win32 console, IOCP, AppContainer/restricted-token sandbox, WASAPI, WinUSB, WinRT BLE, Windows Hello/TPM, print spooler); macOS after that (Terminal/iTerm2, CoreAudio, IOKit, sandbox) | Linux v0.1 → Windows v0.12 | one platform abstraction layer; no POSIX-only shortcuts in shared code |
| Accessibility | Full keyboard operation, themes, high contrast, NO_COLOR, reduced-motion respected, linear, screen-reader-friendly output | throughout | terminal is natively accessible |
| **External only (true boundary)** | Widevine/PlayReady/FairPlay **CDM binaries** (proprietary, licensed; our EME loads them through the CDM ABI); optional patented codec backends (H.264/AAC/HEVC) via system libraries or FFmpeg/GStreamer plug-in; third-party servers/services behind web APIs | — | everything else, including WebGL/WebGPU, WebRTC, DRM API, extensions and native Windows, is implemented in this repo |

**What parity means in a terminal.** The browser model (DOM, CSS, JS, networking,
storage, security, tabs, extensions, devtools) is complete, and so is the hardware-
facing surface: the OS gives a terminal browser everything a windowed one has — sockets,
sound devices, cameras, USB/Bluetooth/HID, TPM, files, processes. Only the *display*
is a character grid, so the rendering strategy is two-layered:

1. **Text layer** — layout on a cell grid (1 cell = 8 px, 1 line = 16 px), characters
   with foreground/background colour and attributes. Text is monospace, sizes map to
   emphasis (§7.3).
2. **Pixel layer** — any pixel-producing surface (images, `<canvas>`, WebGL/WebGPU
   framebuffers, video frames, WebRTC remote video, PDF pages, SVG) is rasterized by
   our own CPU renderers and placed in the cell grid through the best protocol the
   terminal offers: kitty graphics, sixel, iTerm2 inline images, or half-block cells
   (2 px per cell) as the universal fallback. Frame rate and resolution are bounded by
   the terminal link, not by the browser: WebGL/WebGPU/video work and produce correct
   frames, they are simply not 60 fps at 4K.

### 1.1 Reality check (read this before committing)
Full parity is a browser-engine-sized project plus a software GPU stack, a media
codec stack, a real-time communications stack, a PDF engine, an extension host and a
Windows port: Chromium, Firefox and WebKit are each millions of lines and thousands of
person-years. From scratch this is a **many-year** effort. Nothing below is
"impossible" — the staging exists so every step is useful on its own and no phase has
to be thrown away:

| Release | Milestone state | Rough solo, full-time |
|---------|-----------------|-----------------------|
| v0.1 | static text browser (core) | 3–4 weeks |
| v0.2 | CSS engine | + 4–6 weeks |
| v0.3 | JavaScript runtime core | + 10–16 weeks (≈ 4–6 months total) |
| v0.4 | Web APIs, events, live DOM, browser shell I | + 3–4 months |
| v0.5 | standards completeness: full tree builder, CSS 2024, ES2024, Web Components, workers | + 10–16 months |
| v0.6 | security architecture: multi-process, sandbox, SOP/CORS/CSP, HTTP/2, network service | + 4–6 months |
| v0.7 | privacy, passwords, service workers, devtools I | + 6–10 months |
| v0.8 | graphics pipeline, image/video/audio codecs + in-terminal A/V, Web Audio, WebCodecs, EME + CDM ABI | + 12–18 months |
| v0.9 | HTTP/3, WebSocket/WebTransport, WebAssembly, WebGL + WebGPU software rasterizers, macOS | + 10–16 months |
| v0.10 | WebRTC, capture, device APIs, payments, WebAuthn, speech | + 10–16 months |
| v0.11 | unmodified WebExtensions compatibility, PDF reader/writer, print layout, devtools II | + 10–16 months |
| v0.12 | native Windows port, platform hardening, packaging | + 8–12 months |
| v0.13 | sync, session recovery, accessibility, performance polish, packaging | + 4–6 months |
| v1.0 | parity audit, security review, conformance reports | + 2–3 months |
| | **Total** | **≈ 7–11 years solo full-time; roughly 2–3.5 years with a small funded team (6–10 engineers) working in parallel on the seams below** |

Those numbers are planning estimates, not promises. A team compresses wall-clock for
independent modules (CSS, JS built-ins, Web APIs, shell, devtools, codecs, GPU
rasterizers, platform ports) because the seams — DOM, `Page` frames, IPC, network
client, platform abstraction — are fixed from day one. The parity matrix and milestone
tables are how progress stays measurable.

## 2. Stack & ground rules

**C++20, CMake + Ninja, one installable program (browser + renderer + utility
executables from one build).** Everything application-level is written here from scratch;
the only external code is system libraries that cannot sensibly be reimplemented:

| Need | Source | Own code |
|------|--------|----------|
| Compiler | g++ 13 / clang++ 18, `-Wall -Wextra -Wpedantic -Wshadow -Wconversion` | — |
| Build | CMake ≥ 3.20, Ninja, CTest | `CMakeLists.txt` |
| OS — Linux | POSIX (`termios`, `poll`/`epoll`, sockets, `getaddrinfo`, `fcntl`, `memfd`/`mmap`, `fork`/`exec`, seccomp-bpf) plus the hardware/service interfaces a full browser needs: ALSA/PipeWire (audio out), V4L2 (camera), evdev, `/dev/hidraw`, usbfs, BlueZ via D-Bus, GeoClue2, logind, TPM 2.0 via `/dev/tpmrm0`, X11 + Wayland/xdg-desktop-portal (screen capture), `lp`/CUPS (printing) | RAII wrappers + own protocol clients (D-Bus, V4L2, ALSA, HID reports, CTAP2/HID, TPM2 command marshalling) behind one platform abstraction |
| OS — Windows (v0.12) | ConPTY + Win32 console API, IOCP/Winsock2, WASAPI, Media Foundation device enumeration, WinUSB, WinRT Bluetooth LE, Windows Hello / TPM 2.0 (TBS), DXGI desktop capture, Print Spooler, Credential/DPAPI, AppContainer + job objects for the sandbox | same modules, second platform backend; no POSIX calls outside `platform/linux` |
| OS — macOS (v0.9) | Terminal/iTerm2, CoreAudio, AVFoundation capture, IOKit USB/HID, CoreBluetooth, Security framework / Secure Enclave, ScreenCaptureKit, CUPS | third platform backend |
| TLS | OpenSSL `libssl`/`libcrypto` (HTTP/3 needs OpenSSL ≥ 3.5 QUIC API or an own QUIC-TLS layer — decision in 14.9) | non-blocking glue, verification setup |
| Compression | zlib `libz` (gzip/deflate for HTTP, PNG, WebSocket `permessage-deflate`, Compression Streams) | framing + caps |
| Everything else | **none** | terminal & graphics protocols, renderer, reactor, URL/IDNA, HTTP/1.1–3, cookies, HTML, **CSS engine**, layout, **JS runtime**, **Web APIs**, **image/video/audio codecs**, **Canvas 2D**, **WebGL/WebGPU software rasterizers**, **font parser/rasterizer/shaper**, **WebRTC stack**, **device protocol clients**, **WebAuthn/CTAP2/TPM**, **PDF reader/writer + print layout**, **extension compatibility host**, **devtools**, UI |

Explicitly **not** used: any browser engine or library (Chromium/Gecko/WebKit, Servo
parts, QuickJS, V8, JSC, Duktape, mujs, libcss, lexbor, gumbo, libxml, libpng/libjpeg/
libwebp, libsixel, ncurses, libcurl, ICU, HarfBuzz, Skia, FreeType, FFmpeg, GStreamer,
libvpx, dav1d, libopus, libwebp, usrsctp, libsrtp, OpenH264, pdfium, mupdf, archiver
libraries). **Pluggable exception:** the media element may delegate decoding of
patent-encumbered codecs (H.264/AAC/HEVC) to a system codec backend (GStreamer/FFmpeg
shared libraries loaded at runtime) and EME loads a licensed CDM binary — both are
optional plug-ins the user supplies, never build dependencies. Data files generated by our
tools and committed: HTML entities, Unicode tables (ID_Start/Continue, case folding,
bidi classes, line-break classes, normalization for `normalize()`), legacy encodings,
IDNA mapping, public suffix list, HSTS preload, local timezone rules via libc.

**Why C++20:** DOM, style trees, ASTs, GC-managed objects and layout boxes are
pointer-heavy; RAII, `std::string_view`, `std::variant`, `std::span` and `std::to_chars`
remove most footguns at zero runtime cost.

**Concurrency rule:** v0.1–v0.5 are single-process, single-threaded (own `poll` reactor).
From v0.6 the architecture is multi-process (browser / renderer / utility) with worker
threads inside renderers. The seams that make that split mechanical (`Page` frames,
`NetworkClient`, DOM boundary, IPC schema) are defined from day one (§3).

## 3. Architecture

### 3.1 v0.1–v0.5: one process, one reactor
Keyboard input, non-blocking sockets (TLS included), timers and JavaScript jobs share
one `poll()` loop — so a script's `fetch()`, a `setTimeout`, a keypress and a layout
invalidation interleave deterministically. Cancellation = close fd, free SSL.

```
 stdin ─► key decoder ─► input mode ─► App state ─► frame diff ─► stdout (+ graphics layer)
                                          ▲  │
                    NetResult / JsResult   │  ▼
                                          │ Session (tabs, history, cookies, config, downloads)
                                          │  │ URL / load
                                          │  ▼
                          ┌───────────────┴────────────────┐
                          │ Reactor: poll(stdin, sockets,  │
                          │ timers, self-pipe)  ──► tasks  │
                          └───────┬────────────────┬───────┘
                   network task   │                │  JS job / microtask / rAF
                                  ▼                ▼
                    ┌──────────────────┐  ┌──────────────────────────────┐
                    │ net: HTTP/1.1→3  │  │ js: bytecode VM + GC heap    │
                    │ TLS, cache,      │  │  ├ builtins (ES2024)         │
                    │ cookies, proxy   │  │  ├ wasm interpreter (v0.9)   │
                    └────────┬─────────┘  │  └ web/ DOM·CSSOM·Web APIs   │
                             │ bytes      └──────────────┬───────────────┘
                             ▼                           │ create/parse/mutate
                    ┌──────────────────┐                 │
                    │ html: encoding → │◄────────────────┘
                    │ tokenizer → tree │
                    │ builder → DOM    │
                    └────────┬─────────┘
                             ▼
                    ┌──────────────────────────────────────────────────┐
                    │ css: parse → selectors → cascade → computed      │
                    └──────────────────────┬───────────────────────────┘
                                           ▼
                    ┌──────────────────────────────────────────────────┐
                    │ layout: box tree + viewport → Page (styled cells)│
                    │ paint overlays: selection, focus, find           │
                    └──────────────────────┬───────────────────────────┘
                                           ▼
                       ui screens (page view, tabs, bars, dialogs, devtools)
```

Rules: **`Page` is pure data** (cell grid + image layers + link/field metadata);
**DOM is the single source of truth**; **one pipeline per settle** (DOM dirty → restyle →
relayout → paint → UI); **JS never blocks the UI** (bounded slices + interrupt budget).

### 3.2 v0.6+: multi-process, site-isolated, sandboxed (the v1.0 shape)

```
 ┌───────────────────────── browser process ─────────────────────────┐
 │ UI / terminal cell renderer + graphics layer   session: tabs,    │
 │ history, bookmarks, downloads, passwords,      extensions host,  │
 │ devtools frontend, permissions, settings, about: pages           │
 │                                                                   │
 │ network service: sockets, TLS, HTTP/1.1–3, WebSocket, cache,      │
 │ cookie jar (partitioned), HSTS, proxy/PAC, DoH, downloads, auth   │
 │ storage service: localStorage/IndexedDB/Cache/SW stores (per OS   │
 │ profile), quota, eviction, Clear-Site-Data                        │
 └───────▲───────────────────────────────────────────────▲──────────┘
         │ framed IPC (socketpair) + shared-memory frames │
 ┌───────┴───────────────┐  ┌───────────────────────┐  ┌─┴────────────────┐
 │ renderer: site A      │  │ renderer: site B      │  │ renderer: site C │
 │ HTML·DOM·CSS·layout   │  │ (one per site         │  │  …               │
 │ JS realms + workers   │  │  instance; cross-origin│ │                  │
 │ canvas, images        │  │  iframes get their own)│ │                  │
 │ sandbox: seccomp-bpf  │  │ no fs, no sockets —   │  │                  │
 │ allowlist, namespaces │  │ ipc + broker only     │  │                  │
 └───────────────────────┘  └───────────────────────┘  └──────────────────┘
 utility processes: image/codec decode (v0.8), media decode/audio sink (v0.8), GPU
 (WebGL/WebGPU software rasterizer) (v0.9), device broker for USB/HID/Bluetooth/serial
 (v0.10), extension processes (v0.7 / v0.11), PAC evaluator realm
```

- **Process model**: one renderer per *site instance* (origin scheme+eTLD+1), reused
  across same-site tabs; a cross-origin iframe gets its own renderer (site isolation).
  A crashed/killed renderer shows a "tab crashed" page; closing a tab kills its
  renderer. Private windows use an in-memory browser-partition (cookies, storage, cache).
- **Renderer sandbox**: after fork, `seccomp-bpf` allowlist (memory, futex, basic
  syscalls), no network, no filesystem except broker-mediated memfd for frames;
  namespaces/user namespaces where the kernel allows; Linux is the primary target.
- **IPC**: own schema → C++ codegen; two channels per renderer: control (ordered,
  JSON-like binary) and frames (shared memory double/triple buffer, cell grid + image
  layer commands). Every message is bounds-checked; renderer input is untrusted.
- **Who owns what**: DOM, CSS, layout and JS live only in the renderer. Cookies,
  credentials, cache, downloads and filesystem live only in the browser process.
  Renderers ask for a navigation or a fetch and get bytes + final URL, never raw
  sockets or cookies.
- **Workers**: dedicated/shared/service workers are agent threads inside the
  renderer's process (each with its own JS heap/agent); `SharedArrayBuffer` +
  `Atomics` enabled only under cross-origin isolation (COOP/COEP), like browsers.
- **Extension processes** run extension scripts isolated from page renderers and talk
  to the browser process through the extension API host.
- **Migration is staged**: v0.6 introduces the browser/renderer split with the network
  and storage services in-process (threads), v0.6.1 moves network into its own process,
  v0.7 enables seccomp sandboxing by default. Everything before v0.6 already speaks
  `NetworkClient` / `Page` frame interfaces, so the split is mechanical.

### 3.3 Modules
| Module | Responsibility |
|--------|----------------|
| `term/` | RAII terminal guard, key decoding (full kitty keyboard protocol + legacy), resize, color capability, mouse (SGR), clipboard (OSC 52), bracketed paste. |
| `gfx/` | Graphics protocols (kitty, sixel, iTerm2, half-block fallback), image layer compositing, palette quantization/dither, image scaling to cell grid, frame tick. |
| `render/` | Cell grid, front/back diff, SGR, wide chars, synchronized output. |
| `reactor/` | `poll` loop, fd registry, timers, microtask/immediate queues, self-pipe, task budgets. |
| `net/` | URL, IDNA, DNS (cache, DoH), HTTP/1.1, HTTP/2, HTTP/3, WebSocket, EventSource, cache, cookies, HSTS, proxy/PAC, downloads, auth. |
| `html/` | Encoding sniffing + legacy decoders, entities, tokenizer, tree builder, fragment parsing, XML/XHTML parser, serialization. |
| `dom/` | Node tree, attributes, classList/dataset, events (capture/bubble, shadow retargeting), mutation hooks, ranges, traversal, shadow DOM, custom element reactions. |
| `css/` | Tokenizer/parser, at-rules, selectors + matcher + specificity, cascade/layers/nesting/scope, computed values, property table, media/container queries, animations, CSSOM. |
| `layout/` | Box tree, block/inline/table/flex/grid/multicol/floats/positioning, bidi reorder, line breaking, → `Page` + image layers. |
| `page/` | View model: cells, image layers, link spans, fields, anchors, overlays, hit-testing. |
| `js/` | Values, UTF-16 strings, heap + GC, lexer, parser, bytecode, VM, baseline compiler (v1.x), RegExp, built-ins, Intl, `web/` bindings. |
| `wasm/` | Wasm binary decoder, validator, interpreter (v0.9). |
| `platform/` | Platform abstraction: event loop backend (poll/epoll/IOCP), terminal backend (termios/ConPTY), process/launch, sandbox (seccomp + namespaces / AppContainer + job objects), paths, clocks, `platform/linux`, `platform/win32`, `platform/macos`. |
| `codecs/` | Image decoders (PNG, JPEG, GIF, WebP, BMP, ICO, AVIF), SVG rasterizer; media containers (MP4, WebM, Ogg, WAV, FLAC, MP3, TS) and codecs: FLAC, Opus, Vorbis, PCM, VP8, VP9, AV1 as own code; optional plug-in backend for H.264/AAC/HEVC; media pipeline (v0.8). |
| `canvas/` | 2D rasterizer, own font stack: TrueType/OpenType parser, glyph rasterizer, hinting subset, OpenType shaping (GSUB/GPOS/ligatures/bidi joining), font fallback from system font dirs (v0.8). |
| `gpu/` | WebGL 1/2 (GLSL ES compiler → bytecode → software vertex/fragment execution + rasterizer with depth/stencil/blending/textures/framebuffers/shaders) and WebGPU (WGSL compiler, software pipeline, compute on worker threads); GPU process/threads; output as pixel layers (v0.9). |
| `media/` | `HTMLMediaElement` playback engine (audio sink via ALSA/PipeWire/WASAPI, video frames → pixel layer, A/V sync, seek, MSE, track selection), Web Audio graph, WebCodecs, capture graphs (V4L2/ALSA/AVFoundation/WASAPI, screen capture X11/Wayland portal/DXGI) (v0.8 → v0.10). |
| `rtc/` | WebRTC: ICE/STUN/TURN, DTLS (OpenSSL) + SRTP (own), SCTP data channels, PeerConnection/Sender/Receiver, jitter buffer, simulcast, statistics (v0.10). |
| `devices/` | Web Bluetooth (BlueZ D-Bus / WinRT BLE), WebUSB (usbfs / WinUSB), Web Serial, WebHID, Web MIDI, Geolocation (GeoClue2 + network), sensors, Battery, Idle/Wake Lock, Network Information, Contact Picker, Speech (speech-dispatcher / SAPI), Notifications (terminal OSC + desktop fallback) (v0.10). |
| `auth/` | Password vault, Payment Request UI + payment handlers, WebAuthn: CTAP2 client (HID/NFC/BLE), TPM 2.0 platform authenticator, CBOR/COSE, attestation verification, passkeys (v0.10). |
| `pdf/` | PDF reader (lexer, xref/object streams, filters, encryption incl. AES, Type1/TrueType/CFF/CID fonts via `canvas/` font stack, images via `codecs/`, shading, annotations, AcroForm fill) → pixel layers + text outline; PDF writer; paged print layout engine (paged media, `@page`, breaks, margins/headers/footers, font subsetting); print backends `lp`/CUPS and Windows spooler (v0.11). |
| `ext/` | Extension host: manifests (MV2/MV3, browser/chrome namespace), CRX3/XPI unpack + signature verification, API implementations (tabs, windows, scripting, storage, runtime, alarms, webRequest blocking, declarativeNetRequest, permissions, action/browserAction, options pages, contextMenus, commands, i18n, notifications, omnibox, history, bookmarks, downloads, cookies, idle, sessions, offscreen, userScripts, nativeMessaging, identity loopback, management, privacy, devtools, debugger), content-script isolated worlds, service-worker backing, popup/panel surfaces in the TUI, store update URLs (v0.11; host introduced v0.7). |
| `devtools/` | Inspector (DOM/CSS), console, debugger (breakpoints/step/watch/evaluate), network panel (with HTTP/2/3 and WS frames), storage viewer, performance, layout overlay, animation inspector (v0.7 → v0.11). |
| `ipc/` | IPC framing, shared memory, schema codegen, process launcher, sandbox setup, crash reporter (v0.6). |
| `input/` `ui/` `app/` `main` | Keymap/modes; screens (page, tabs, address, status, find, console, dialogs, settings, devtools, PDF viewer, permission prompts, payment sheet, WebAuthn prompts); app state machine and loader; CLI (`btui [URL]`, `--dump`, `--private`, `--no-js`, `--no-css`, `--profile`, `--config`, `--version`, `--help`), signals. |

### 3.4 Error-handling convention
No exceptions across module boundaries; `Result<T>` or `bool` + out-param. JS exceptions
are VM values traveling through handler tables. C++ exceptions only at top level to
restore the terminal. Page text is sanitized (C0/C1/ESC/bidi controls handled by the
bidi algorithm, never passed raw) so untrusted HTML/CSS/JS cannot emit terminal escapes.

## 4. Terminal & graphics layer

- **Terminal guard**: raw mode, alt screen, cursor hide, kitty keyboard protocol
  (`CSI > u` push/pop with progressive enhancement) plus legacy CSI/SS3/UTF-8 decoding,
  bracketed paste, SGR mouse wheel + clicks, OSC 52 clipboard read/write, `SIGWINCH`
  resize via self-pipe, guaranteed restore on exit/panic/signal (`atexit`,
  `std::set_terminate`, SIGSEGV handler restores then re-raises). `TERM=dumb` degrades.
- **Cell renderer**: back buffer of cells → diff vs front buffer → minimal cursor/SGR/text
  runs, one `write()` per frame inside synchronized-output markers (`\e[?2026h/l`).
  Colors: 16/256/truecolor detection (`COLORTERM`, terminfo), `NO_COLOR`, mono theme.
  Wide/combining/zero-width chars via `wcwidth`; bidi reordering done in layout.
- **Pixel layer** (`gfx/`, v0.8): a `Page` carries any number of pixel layers
  (images, `<canvas>`, WebGL/WebGPU framebuffers, video frames, WebRTC remote video,
  rendered PDF pages, SVG). Each layer is RGBA pixels placed at a cell rectangle and
  composited into the visible viewport; the cell grid stays on top for text/overlays.
- **Graphics layer** (`gfx/`, v0.8): picks the best protocol the terminal supports —
  kitty graphics (APC + placement + delete, plus animation frames via image
  replacement), sixel (DCS, palette quantized to ≤ 256 colors with Floyd–Steinberg
  dithering, shared registers), iTerm2 OSC 1337, and half-block fallback (`▀` fg/bg =
  2 vertical pixels per cell, colour approximating the average of the pixel pair).
  Layers are placed in cell coordinates, scaled to the cell grid (cell pixel size from
  `CSI 14 t`/`TIOCGWINSZ` `ws_xpixel`), clipped to the viewport, removed/redrawn on
  scroll with the cell diff. A 5×8 font glyph table lets the half-block fallback show
  small pixel text (canvas/PDF) readably.
- **Image codecs** (v0.8, own): PNG (zlib inflate, unfilter, Adam7), GIF (LZW,
  animation), JPEG (baseline + progressive Huffman), WebP (VP8 lossy + VP8L lossless),
  BMP/ICO, AVIF/HEIF (AV1 intra frames via the `codecs/` AV1 decoder). Downscale to the
  needed cell × pixel size before quantizing; animated images advance on the frame tick.
- **Fonts** (`canvas/`, v0.8, own): TrueType/OpenType parser (cmap, glyf/CFF outlines,
  metrics, kerning), rasterizer with anti-aliasing and a hinting subset, OpenType
  shaping (GSUB/GPOS ligatures, mark positioning, Arabic joining forms), bidi already
  from layout, system font discovery + fallback chain, font subsetting for PDF export.
  Used by canvas, SVG, PDF viewer and print. Terminal page text itself stays monospace.
- **Canvas 2D** (v0.8): own software rasterizer — paths (move/line/quad/cubic/arc/rect,
  nonzero+evenodd fill, strokes with caps/joins/dashes), gradients, patterns, clip,
  alpha compositing, transforms, shadows, filters subset, text via the font stack
  above, `getImageData/putImageData`, `toDataURL/toBlob`, `drawImage`,
  `OffscreenCanvas` (tier 2). Output is a pixel layer.
- **WebGL 1/2 and WebGPU** (`gpu/`, v0.9): both run on own CPU rasterizers.
  - WebGL: GLSL ES 1.00/3.00 compiler → bytecode; software vertex shader over own
    vector/matrix routines; triangle setup + rasterizer with depth/stencil, blending,
    culling, scissor, mipmaps, all texture formats, cube/3D/array textures, render-to-
    texture, framebuffer objects, instancing, VAOs, `readPixels`, uniforms/samplers;
    shader interpreter vectorized over 4/8/16 pixels (SSE2/AVX2, NEON); draw calls
    tiled across worker threads. Extension list: standard WebGL 1/2 extensions where
    implementable (instanced arrays, VAO, UINT index, anisotropic filtering no).
  - WebGPU: WGSL compiler → bytecode; pipeline/shader module/bind group model on the
    same rasterizer, compute shaders on worker threads (own workgroup scheduler),
    storage buffers/textures, render bundles, timestamps; `requestAdapter` reports a
    CPU adapter (fallback adapter semantics).
  - Resolution is the layer's pixel size (default canvas size; up to terminal pixel
    dimensions); frame time scales with pixels × shader cost — correct frames, low fps
    on heavy scenes at large sizes. `navigator.gpu` / `getContext('webgl2'|'webgl'|'webgpu')`
    all resolve; nothing returns `null` for lack of a GPU.
- **Video, audio, realtime media**: decoded video frames (HTMLVideoElement, WebRTC
  remote tracks, canvas draws) are pixel layers at the frame tick (default up to 30 fps,
  config); audio is written to the OS sound device by the media process (ALSA/PipeWire
  on Linux, WASAPI on Windows, CoreAudio on macOS) — no external player required.
- **Frame tick**: 20 fps default for CSS/animations, up to 60; one tick drives CSS
  transitions/animations, Web Animations, `requestAnimationFrame`, animated images,
  video frames and re-paint. The reactor wakes on the next tick deadline only when
  something is animating, so idle pages cost zero.
- **Sanitizing**: all page text goes through the same pipeline: control characters
  stripped, bidi algorithm applied (UAX #9), tabs expanded, replacement char for bad
  UTF-8. Never emit raw page bytes to the terminal.

## 5. Network & security stack

Target: everything a modern browser does on the wire and at the trust boundary.

| Layer | v1.0 scope | Since |
|-------|-----------|-------|
| URL / IDNA | WHATWG URL, full UTS #46 mapping + Punycode, percent-encoding, blob:/data:/about:/view-source:/file: | v0.1 / full v0.5 |
| DNS | resolver + cache (TTL, negative), `/etc/hosts`, IPv4/IPv6 happy-eyeballs, DoH (RFC 8484, own) optional, proxy-side DNS | v0.1 → v0.8 |
| HTTP/1.1 | requests, keep-alive pool, chunked, gzip/deflate + brotli (own decoder, v0.6) + zstd (own decoder, v0.9); advertise only what the build decodes, redirects, auth (Basic/Digest), byte ranges for media seeking, 100-continue, timeouts, caps | v0.1 |
| HTTP/2 | own framing + HPACK + flow control + ALPN + server push (ignored/disabled), connection coalescing | v0.6 |
| HTTP/3 + QUIC | own QUIC (UDP, loss recovery, flow control, 0-RTT later) + QPACK; TLS 1.3 handshake via OpenSSL QUIC API (≥ 3.5) or own TLS 1.3 layer — see 14.9 | v0.9 |
| WebSocket | RFC 6455 client, `wss`, permessage-deflate (zlib), ping/pong/close, backpressure | v0.9 |
| EventSource, WebTransport | SSE over fetch; WebTransport over HTTP/3 tier 2 | v0.9 |
| Fetch engine | Fetch Standard semantics: CORS modes, credentials, redirect modes, referrer, preflight, AbortController, streams, FormData, multipart, Blob/File, SRI (sha256/384/512) | v0.6 |
| HTTP cache | memory + disk, fresh/stale, validators (ETag/Last-Modified), `Vary`, revalidation, immutable, no-store, back/forward cache (tier) | v0.5 |
| Cookies | RFC 6265bis full: domain/path rules, prefixes (`__Host-`, `__Secure-`), SameSite (Lax default), Secure, HttpOnly, Max-Age/expires, partitioned cookies (CHIPS), third-party blocking, per-profile jar, file format documented | v0.1 → v0.7 |
| TLS | 1.2/1.3, SNI, system roots + own root store option, hostname verification, revocation soft-fail, cert error pages (never bypassed by default), client certs (tier 2), HSTS + preload list (generated), HTTPS-first / HTTPS-only modes | v0.2 → v0.7 |
| Content security | CSP Level 3 (all directives, nonces, hashes, strict-dynamic, report-only, worker/wasm sources, violation reports to console/devtools), mixed-content blocking, upgrade-insecure-requests | v0.6 |
| Cross-origin | Same-origin policy in DOM/storage, CORS in browser process, CORB/ORB-style opaque filtering, COOP/COEP/CORP, X-Frame-Options, frame-ancestors, sandboxed iframes, COOP-segregated windows | v0.6 |
| Policy headers | Referrer-Policy, Permissions-Policy (all features denied by default), `Sec-` headers, Clear-Site-Data, Origin-Agent-Cluster (logical), `Cross-Origin-Resource-Policy`, Accept-CH ignored | v0.6 |
| Privacy | private windows (in-memory partition), third-party cookie blocking, tracking-protection filter lists (EasyList/EasyPrivacy-compatible own parser, network + cosmetic rules), Global Privacy Control, DNT, DoH, per-site data manager, Clear-Site-Data/browsing-data clearing | v0.7 |
| Proxies | HTTP CONNECT, SOCKS5 (own), PAC (JS evaluated in an isolated realm using our own engine), proxy auth | v0.6 |
| Auth & forms | Basic/Digest, form POST (urlencoded/multipart/text-plain), file upload, password manager autofill hooks | v0.4 → v0.7 |
| Downloads | queue, pause/resume (Range), progress, safe filename/sanitization, "open externally", resumable metadata | v0.6 |
| Navigation security | HTTPS-first, mixed content, cross-origin redirect handling, referrer trimming, `window.opener` isolation, no-download for dangerous types without confirm | v0.6 |

## 6. HTML engine

- **Charset**: WHATWG Encoding full label set; sniffing (BOM, transport, prescan,
  fallback windows-1252); decoders generated into tables (UTF-8, UTF-16LE/BE,
  windows-125x, ISO-8859-x, KOI8-R/U, Shift_JIS, EUC-JP, GBK/gb18030, Big5, EUC-KR,
  ISO-2022-JP) — v0.6 for the CJK set, single-byte sets v0.3.
- **Entities**: full HTML5 named set generated into a sorted static array (~2 200
  entries, binary search), numeric refs, attribute-mode rules.
- **Tokenizer**: every WHATWG state (data, RCDATA, RAWTEXT, script data with its
  escape states, PLAINTEXT, tag open/end/self-closing, all attribute states, comments,
  bogus comment, DOCTYPE, CDATA section, character reference).
- **Tree construction (implemented in M3, ahead of v0.5)**: all insertion modes with
  the rules that make real pages parse identically — active formatting elements +
  **adoption agency algorithm**, **foster parenting** for table misnesting,
  reconstruction of active formatting elements, implied end tags, template insertion
  modes + `<selectedcontent>` cloning, foreign content (SVG/MathML) with integration
  points and tag/attribute case adjustment, `<form>` pointer, `<select>`, frameset-ok
  flag, scripting flag, quirks / limited-quirks / no-quirks modes. Official
  html5lib-tests tree-construction suite: 1792/1792 tests, 3549/3549 runs (3 scripted
  files skipped). Fragment parsing with a context element (`innerHTML`, `outerHTML`,
  `insertAdjacentHTML`, `DOMParser`, `Range.createContextualFragment`) is in the
  parser; DOM APIs arrive with the JS/DOM milestones.
- **Parsing lifecycle**: encoding chosen before tokenizer start, parser pause/resume
  for synchronous `<script>`, `document.write` feeds the tokenizer input stream,
  `defer`/`async`, `DOMContentLoaded`/`load` ordering, `document.readyState`,
  `document.currentScript`, `<base>`, `<meta http-equiv=refresh>`, `<meta name=color-scheme>`.
- **XML/XHTML**: own namespace-aware XML parser (`src/xml`: elements/text/comments/PIs,
  namespaces, entities, CDATA, tolerant of malformed input) — in M3 it backs
  standalone `image/svg+xml` and sniffed `<svg>` documents; `application/xhtml+xml`
  goes through the HTML parser for now; `application/xml` and XHR `responseXML` later.
- **Document features**: nested browsing contexts (`<iframe>`, `srcdoc`, sandbox,
  allow, lazy loading ignored), image maps, templates + declarative shadow DOM,
  `<dialog>` (modal via in-page overlay/status prompt), popover, `<details>`,
  form-associated elements + validation + submission encodings, labels, `autofocus`,
  `accesskey`, `tabindex`, `contenteditable` (text editing with keyboard
  caret/selection, `execCommand` subset: bold/italic/underline/insertText/createLink),
  `designMode` no, selection across text, ruby (readers' parentheses approximation),
  bdi/bdo, legacy elements and presentational attributes (full list: `font`, `center`,
  `bgcolor`, `align`, `border`, `width/height`, `cellpadding`, `<marquee>` static, etc.).
- **SVG (static)**: XML → SVG DOM subset — `path`, basic shapes, `text`, `use`, `g`,
  transforms, viewBox, fills/strokes, gradients (solid/average), `<image>`; rendered by
  the own 2D rasterizer to an image layer (v0.8). CSS animations and SMIL in SVG: CSS
  yes, SMIL no; no filters/clip paths beyond basic clip. **Already in M3**: a
  text-symbol renderer (`src/svg`) turns standalone `image/svg+xml` and inline `<svg>`
  subtrees into braille cells (2×4 dots per cell) and full blocks — paths, basic
  shapes, `use`/`defs`/`symbol`, transforms, viewBox + preserveAspectRatio, fill /
  stroke / fill-rule / opacity / visibility / style, `<text>` overlaid as literal
  ASCII characters — so SVGs are readable in the terminal before the pixel rasterizer
  exists.
- **MathML**: parsed; rendered as linear text approximation (operators and numbers
  in reading order with script markers), noted as an exception vs. a math layout engine.

## 7. CSS engine (own, from scratch)

Target: the CSS 2024 snapshot — everything that defines layout and text rendering is
implemented at cell resolution; purely visual effects are implemented through the
mapping table in 7.6 or listed as exceptions.

### 7.1 Parsing
- Tokenizer per CSS Syntax Level 3 (all token types, escapes, bad-string/bad-url
  recovery), parser for rules, at-rules with preludes/blocks, declarations, nested
  rules (CSS Nesting), nested declarations; error recovery to the next rule or
  declaration boundary, one bad declaration never drops a rule.
- Custom properties (`--x`) stored as raw token sequences; `var(--x, fallback)`
  substitution at computed-value time with cycle detection; `@property` registration
  (syntax, initial, inherits) for typed custom properties.
- `!important`, comments, `@charset`, escapes in selectors/idents, `<style>`,
  `style=""`, `<link rel=stylesheet>` (+ `media`, `disabled`, `title` alternates),
  `@import` rules, constructable stylesheets.

### 7.2 At-rules & conditionals
| At-rule | Scope |
|---------|-------|
| `@media` | full grammar (`not/only/and/or`, ranges); features: width/height/min/max (viewport cols×8, rows×16), aspect-ratio, orientation, resolution (96dpi), color, color-gamut (srgb true, p3 false), monochrome (0 with color), grid (0), hover/any-hover: none, pointer/any-pointer: none, scripting: enabled/none, update: slow, overflow-block/block, prefers-color-scheme (theme), prefers-reduced-motion (reduce), prefers-contrast (theme), forced-colors: none, display-mode: browser |
| `@supports` | `(prop: value)`, `selector(...)`, `not/and/or`, `general-enclosed` → false; backed by the real property/selector tables |
| `@import` | URL + layer() + supports() + media; fetched through the CSS loader with cycle + depth guards |
| `@layer` | statement and block forms, anonymous layers, full cascade ordering |
| `@scope` | scoping roots and limits (tier 2, post-v0.5) |
| `@container` | size queries against the nearest query container in cells (tier 2, post-v0.5) |
| `@keyframes` | parsed; used by the animation engine (7.7) |
| `@font-face` | parsed, accepted, ignored — text is always the terminal mono font |
| `@page` | parsed, ignored (no paged output) |
| `@counter-style` | basic predefined counter styles only |
| `@namespace` | honored in selectors |
| `@starting-style` | tier 3 |

### 7.3 Selectors (Level 4)
- Simple: type, universal, `.class`, `#id`, attribute (`[a]`, `=`, `~=`, `|=`, `^=`,
  `$=`, `*=`, `i`/`s` flags), `&` in nesting, pseudo-classes.
- Combinators: descendant, child, next-sibling, subsequent-sibling, column combinator (tier 3).
- Pseudo-classes: `:root`, `:empty`, `:first/last/only-child`, `:nth-child(An+B of S)`,
  `:nth-last-child`, `:first/last/only-of-type`, `:nth-of-type`, `:not()`, `:is()`,
  `:where()`, `:has()`, `:link`/`:any-link`/`:visited` (never matches: no history
  styling), `:focus`, `:focus-within`, `:focus-visible`, `:hover`, `:active`
  (from keyboard focus / mouse), `:target`, `:lang()`, `:dir()`, `:checked`,
  `:indeterminate`, `:disabled`, `:enabled`, `:required`, `:optional`,
  `:read-only`/`:read-write`, `:placeholder-shown`, `:default`, `:valid`,
  `:invalid`, `:in-range`, `:out-of-range`, `:user-valid`/`:user-invalid`,
  `:autofill`, `:defined`, `:fullscreen` (full-screen overlay), `:modal`, `:popover-open`,
  `:open`, `:playing`/`:paused` (media element state), `:muted`, `:root` inside shadows.
- Pseudo-elements: `::before`, `::after`, `::marker`, `::first-line`,
  `::first-letter`, `::selection`, `::placeholder`, `::file-selector-button`,
  `::backdrop`, `::part()`, `::slotted()`, `::details-content`, `::target-text` (tier 3).
- Matching: right-to-left over the DOM (flat-tree aware for shadow DOM/slots) with
  per-stylesheet rightmost-simple-selector buckets and a per-node cache keyed by
  stylesheet generation + element state; `:has()` bounded evaluator.
- Specificity `(a,b,c)`, source order, origin/importance, inline style, layers, scope
  proximity, `:where()` zero specificity, `:is()/:not()/:has()` max-argument specificity.

### 7.4 Cascade & computed values
- Cascade 5 order: UA normal → user normal (user stylesheet) → author normal (layers
  in order, unlayered last) → animations → author `!important` (layers reversed) →
  user `!important` → UA `!important`; transitions override animations.
- Inheritance; CSS-wide keywords `inherit`, `initial`, `unset`, `revert`,
  `revert-layer`; `all` shorthand.
- Value processing: font-size chain (`em`, `rem`, `ex/ch` = 1 cell, `lh`, `%`,
  keywords), lengths → cells (**1 cell = 1ch = 8px**, `vw/vh/vmin/vmax`,
  `svh/lvh/dvh` = vh), `calc()`, `min()/max()/clamp()`, `abs()/round()` (tier 2),
  `attr()` limited to `content`, `env()` → 0, `fr` for grid/flex, angles/times for
  animation. Percentages kept until layout where they depend on the containing block.
- Font size cannot scale glyphs in a terminal, so it maps to emphasis: `< 0.85em`
  normal, `≥ 1.25em` bold, `≥ 1.75em` bold + ruled/uppercase ("display"); weight
  ≥ 600 bold; italic attr; `small-caps` → uppercase; `line-height` ≥ 1.75 inserts a
  blank line between wrapped lines, < 1 has no effect.
- Colors: Color 4 — 148 named, hex 3/4/6/8, `rgb()/rgba()/hsl()/hsla()/hwb()/lab()/
  lch()/oklab()/oklch()/color()`, `currentColor`, `transparent`, `light-dark()`;
  real color kept, quantized to 16/256/truecolor at paint time.
- Shorthands expanded from a property table (margin, padding, border*, background,
  font, flex, grid, gap, place-*, inset, overflow, outline, list-style, columns,
  text-decoration, transition, animation, container, offset, mask, all).

### 7.5 Properties
- **Box & layout**: `display` (block, inline, inline-block, none, list-item, flex,
  inline-flex, grid, inline-grid, table + all internal table values, flow-root,
  contents, ruby*), `position` (static, relative, absolute, fixed, sticky), insets,
  `float/clear`, `width/height/min-*/max-*` (+ aspect-ratio, fit-content, min-content,
  max-content, stretch), `margin-*`, `padding-*`, borders (width/style/color, logical
  sides, radius parsed/ignored), `box-sizing`, `overflow` (visible/hidden/clip/scroll/
  auto), `z-index`, `order`, `vertical-align`, `contain`, `content-visibility`,
  `box-decoration-break`.
- **Flexbox**: direction, wrap, grow/shrink/basis, shorthand, order, justify-content,
  align-items/self/content, gap, min/max sizes, `flex: 1` semantics.
- **Grid**: template-columns/rows (`fr`, `minmax()`, `repeat()`, `auto-fill/auto-fit`,
  `auto`, line names), auto-columns/rows, auto-flow (row/column/dense),
  template-areas + `grid-area`, column/row start/end + `span`, `gap`, alignment
  (justify/align items/self/content + `place-*`), implicit tracks; subgrid tier 3.
- **Tables**: auto and fixed layout, column width distribution (min/max content),
  colspan/rowspan, border-collapse/separate + border-spacing, captions, empty-cells,
  table row/row-group/cell display, `vertical-align` in cells.
- **Multi-column**: column-count/width, column-gap, column-rule, column-span (all →
  balanced columns of cells, breaking at line boundaries); `break-*` for print ignored.
- **Floats & positioning**: full float model (left/right, clearance, line shortening
  next to floats, block formatting context roots), relative offsets, absolute against
  nearest positioned ancestor/new formatting context, fixed against the viewport
  (pinned overlay in the page model), sticky constrained to its containing block.
- **Typography & text**: `color`, `background-color`, `font-family` (ignored),
  `font-size`, `font-weight`, `font-style`, `font-variant`, `line-height`,
  `text-align`, `text-align-last`, `text-justify`, `text-indent`, `text-transform`,
  `text-decoration-line/color/style` + `text-decoration`, `text-decoration-skip-ink`
  (no), `text-emphasis` (approximated by marks), `text-shadow` (ignored), `text-overflow`,
  `white-space`, `white-space-collapse`, `word-break`, `overflow-wrap`, `hyphens`
  (own Liang pattern dictionaries for en/de/fr + none), `line-clamp`, `letter-spacing`
  (approximated by thin spaces at ≥ .2em), `word-spacing`, `tab-size`, `quotes`,
  `orphans/widows` (no), `visibility`, `opacity`, `content`, `counter-*`,
  `direction`, `unicode-bidi` (bidi algorithm always applied per UAX #9), `writing-mode`
  (horizontal only; vertical-* exception).
- **Lists/UI**: `list-style-*`, `accent-color`, `caret-color` (no), `cursor` (no),
  `user-select`, `pointer-events`, `resize` (no), `outline`, `appearance` (widgets
  are our own), `scrollbar-*` (thin coloring only), `scroll-behavior` (no smooth
  scroll; jumps), `scroll-margin/padding` (used for `scrollIntoView`), `overscroll-behavior`
  (no), `touch-action` (no).
- **Logical properties**: margin/padding/border/inset inline/block start/end mapped
  to physical sides (horizontal writing mode).
- **Presentational hints**: full HTML attribute mapping at lowest author priority.

### 7.6 Visual effects mapping (terminal adaptation table)
| Feature | Behaviour |
|---------|-----------|
| background-color, color, opacity | cells: bg/fg color; opacity ≥ .5 normal, < .5 dim, 0 hidden |
| borders (all styles) | solid box-drawing `─ │ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼` in border color on each side; width > 0 → 1 cell, thicker → 1 cell (noted) |
| border-radius, box-shadow, text-shadow | ignored (square corners, no shadows) |
| background-image, gradients | gradient → average color as background; image → pixel layer under the text via `gfx/` (average color in text-only mode), never breaks layout |
| outline | drawn like a border outside the box when visible |
| transforms: translate, scale (x/y) | approximated as cell offset / extra blank lines+indent; rotate/skew/3D ignored |
| transitions, animations | fully modeled (timing functions, iteration, direction, fill, events) for properties that affect cells: color, bg, opacity, width/height/margin/padding, inset, border-width, font-weight, visibility, transform approximation; paints at tick rate |
| filters | grayscale → dim, invert → reverse attrs, brightness/contrast → color adjust, blur ignored |
| clip-path, mask, mix-blend-mode, backdrop-filter | ignored |
| list-style-image | ignored (marker type fallback) |

### 7.7 Animations & transitions
- CSS transitions (property, duration, delay, timing functions: linear, ease*, steps,
  cubic-bezier), CSS animations (`@keyframes`, all timing keywords, iteration-count,
  direction, fill-mode, play-state, delay, `animation-*` shorthands, keyframe
  offsets, `!important` in keyframes ignored, composite replace), Web Animations API
  (`element.animate()`, `Animation`, `KeyframeEffect`, `AnimationTimeline` currentTime,
  play/pause/finish/cancel/reverse, playbackRate, finished promise, events
  `animationstart/end/iteration/cancel`, `transitionrun/start/end/cancel`).
- Driven by the frame tick; computed styles at time t are applied to the affected
  elements only; animations that only change paint (color/opacity) don't relayout.
- `prefers-reduced-motion: reduce` → animations jump to final state (config).

### 7.8 CSSOM
- `document.styleSheets` (+ `adoptedStyleSheets`), `CSSStyleSheet` (`insertRule`,
  `deleteRule`, `replace`, `replaceSync`), `CSSRule` hierarchy (style, media, supports,
  import, keyframes, font-face, layer, container, property), `CSSStyleRule.selectorText`
  re-parsing, `CSSStyleDeclaration` (`getPropertyValue/setProperty/removeProperty`,
  camelCase, `cssText`, `length/item`), inline `style` synced with `setAttribute('style')`,
  `getComputedStyle` (computed + used values in cells, pseudo-elements), `MediaQueryList`
  with `change` events, `matchMedia`, `CSS.escape`, `CSS.supports`, `CSS.registerProperty`,
  `element.computedStyleMap()` (typed OM tier 2), `getAnimations()`, `Animation` API.

### 7.9 Incremental style
Computed-style cache per element; mutation marks the nearest styled ancestor dirty;
restyle only dirty subtrees; full restyle on viewport resize, stylesheet load/change,
theme change, `:focus`/`:hover` chain change; selector match cache keyed by stylesheet
generation + state; animations touch only animating elements.

## 8. Layout & paint

Input: DOM (flat tree) + computed styles + viewport (cols × rows). Output: `Page` =
styled cell grid + image layers + overlays. Horizontal unit: 1 cell; vertical: 1 line
(16 px). Percentages resolve at layout; everything else at style time.

- **Box tree**: element boxes, anonymous block boxes around mixed block/inline content,
  anonymous table boxes, `::before/::after/::marker` generated boxes, text runs,
  replaced elements.
- **Block formatting context**: vertical stacking, full margin collapsing (adjacent
  siblings, parent/first-child, empty boxes), `width:auto`, min/max-width, height auto =
  content, min/max-height, `aspect-ratio`, `box-sizing`, `overflow` clipping/scroll.
- **Inline formatting context**: line boxes, break opportunities per UAX #14 subset
  + `word-break`/`overflow-wrap`/`hyphens`, `white-space` modes, `text-align`
  (left/center/right/justify → distributed spaces where gaps exist), `text-indent`,
  `line-clamp`, ellipsis, `vertical-align` (baseline as bottom line; sub/sup emulated
  by markers/attrs; top/middle/bottom for cells), inline-block and inline images,
  `::first-line`, `::first-letter`, `::selection` paint.
- **Floats**: left/right floats placed with clearance, following line boxes shortened
  next to them, BFC roots avoid them, `clear` implemented.
- **Tables**: auto layout with min/max content widths per column, width distribution,
  colspan/rowspan grid, border-collapse (approximated to one border) and separate,
  captions, cell vertical align, empty-cells.
- **Flexbox**: row/column/reverse, wrap, grow/shrink with min/max clamping, basis auto/
  content, justify-content, align-items/self/content, gap, order, nested flex, baseline
  as bottom.
- **Grid**: line-based placement + spans + named lines/areas, repeat/auto-fill/
  auto-fit, minmax, fr distribution (iterative, integer cells), auto placement
  (sparse/dense), implicit tracks, alignment of tracks and items inside areas, gap;
  nested grid; grid inside flex and vice versa (treat as block-level item).
- **Multi-column**: column count/width, balanced heights, gaps, column-span.
- **Positioning**: relative (paint offset), absolute (nearest positioned ancestor,
  static-position fallback), fixed (viewport-anchored overlay in `Page`, painted on
  every frame, participates in hit-testing), sticky (clamped to containing block
  during scroll), paint order = tree order with positioned/z-index on top.
- **Bidi**: UAX #9 over each line (L/I/N/AN/EN, explicit embeddings, isolates), line
  reversal at cell level; logical order for selection/copy.
- **Replaced/generated**: `img` with decoded image (graphics layer) or `[image: alt]`
  placeholder; `picture`/`source` selection (type support: own decodable formats);
  `srcset` + `sizes` picking; `canvas` → rasterizer image layer; `iframe` → nested
  document rendered into a clipped sub-area (v0.5+) with placeholder before; `svg`,
  `math`, `video/audio` (placeholder with external-player action), `object/embed`
  (placeholder), `hr`, form controls as fixed-size widgets, `marquee` static text.
- **Generated content & counters**: `content` strings/attr()/counters/quotes/url(),
  `counter-reset/increment/set`, `::marker` types (disc, circle, square, decimal,
  lower/upper-alpha, lower/upper-roman, none).
- **Paint**: borders, backgrounds, decorations, text, focus ring, find highlights,
  selection, caret, scrollbars (1 col right, row bottom when horizontal overflow),
  fixed overlay, modal backdrop/dialogs, popover layer; copy only visible lines into
  the cell grid and visible images into the graphics layer per frame. Frame budget 16 ms.
- **Geometry APIs**: `getBoundingClientRect`, `offsetWidth/Height/Top/Left`,
  `clientWidth/Height`, `scrollWidth/Height/Top/Left`, `scrollIntoView`,
  `elementFromPoint`, `IntersectionObserver`/ResizeObserver support come from layout.

## 9. JavaScript runtime (own, from scratch) — target: ECMAScript 2024 complete

Delivered in two steps: **v0.3** = the "ES2017 minus the long tail" core (Phase 3 in
§13, enough for most site scripts), **v0.5** = full ECMAScript 2024 conformance. This section describes the v0.5 target.

### 9.1 Language coverage (v0.5)
- **Lexical grammar**: Unicode identifiers (generated ID_Start/ID_Continue tables),
  numbers (decimal, hex/octal/binary, legacy octal, numeric separators, BigInt
  literals), strings (all escapes, `\u{…}`, line continuations), template literals,
  regex literals, private names, comments, hashbang, HTML-like comments (Annex B),
  full automatic semicolon insertion.
- **Expressions & statements**: everything in ES2024 — destructuring, spread/rest,
  default params, arrows, optional chaining, nullish coalescing, logical assignments,
  exponentiation, `for-await-of`, generators, async/await, async generators,
  labelled statements, `with` (sloppy), `using`/`await using` (explicit resource
  management, tier 2), `new.target`, `import.meta`, `super`, dynamic `import()`.
- **Classes**: constructor, methods, getters/setters, static members, fields
  (public/private instance and static), private methods/accessors, static
  initialization blocks, `extends` with `super` semantics, `Symbol.species`,
  class expressions, `Function.prototype.toString` returning source.
- **Functions**: closures, hoisting, `arguments` (mapped in sloppy mode), all `this`
  binding rules (incl. boxed primitives in sloppy mode), `call/apply/bind`, `new` on
  bound functions, arrow functions, default/rest params, parameter scope vs body var
  scope, proper `length`/`name`, `constructor` handling.
- **Objects & prototypes**: ordinary internal methods, property descriptors
  (writable/enumerable/configurable, accessors), `__proto__`, prototype chains,
  `Object.create/defineProperty/defineProperties/getOwnPropertyDescriptor(s)/`,
  `getPrototypeOf/setPrototypeOf`, `assign`, `fromEntries`, `entries/values/keys`,
  `freeze/seal/preventExtensions/isFrozen/isSealed/isExtensible`, `getOwnPropertyNames/
  getOwnPropertySymbols`, `hasOwn`, `groupBy`, `Object.is`, well-known symbols
  (`Symbol.iterator/asyncIterator/hasInstanceOf/isConcatSpreadable/species/toPrimitive/
  toStringTag/unscopables/match/matchAll/replace/search/split`), `Symbol.for/keyFor`.
- **Proxy & Reflect**: all traps, invariants enforced, revocable proxies, Reflect
  methods; membrane semantics used for cross-realm/worker wrappers.
- **Collections & binary data**: Map/Set/WeakMap/WeakSet (insertion order, SameValueZero,
  weak semantics with proper ephemeron GC), ArrayBuffer (incl. resizable/growable and
  `transfer`), SharedArrayBuffer + Atomics (only under cross-origin isolation),
  TypedArrays (all kinds, BigInt64 arrays), DataView.
- **Modules**: static import/export (named, default, namespace, re-export, star),
  cycles and live bindings, dynamic `import()` returning a Promise, `import.meta.url`,
  import maps (`<script type=importmap>`), JSON modules (tier 2), module scripts
  deferred by default, top-level await, `<link rel=modulepreload>`.
- **Eval & Function constructor**: `eval` (direct/indirect), `new Function`/
  `AsyncFunction`/`GeneratorFunction`, compiled with the same parser/compiler; gated
  by CSP exactly like browsers (`unsafe-eval`); syntax errors as catchable exceptions.
- **Strict & sloppy mode**: full strict semantics, Annex B web-compat sloppy semantics.
- **Unicode**: UTF-16 string semantics everywhere (code units, surrogate pairs,
  `isWellFormed`/`toWellFormed`), `normalize()` with generated NFC/NFD/NFKC/NFKD data,
  case mappings (incl. `toLocale*Case`), RegExp `u` and `v` modes.
- **Intl (ECMA-402)**: `Intl.Collator`, `NumberFormat` (incl. compact, units, currency,
  percent), `DateTimeFormat` (+ time zones via own TZ data or libc + generated zone
  rules), `PluralRules`, `RelativeTimeFormat`, `ListFormat`, `DisplayNames`,
  `Segmenter`, `DurationFormat`, `Locale` — backed by generated CLDR subset data
  (tools/gen_cldr, committed), English first with locale fallback.
- **Not in ES2024 / exceptions**: Tail calls (no shipping engine does them), decorators
  (not standard), Temporal (proposal — tier 2 later), `ShadowRealm` (tier 3).

### 9.2 Values, heap, GC
- **Value**: 16-byte tagged union — Undefined, Null, Boolean, Number (IEEE-754 double,
  int32 fast path at compile time where observable), String (GC, UTF-16), Symbol,
  BigInt (GC, sign + limbs), Object, plus internal Empty/Uninitialized/Hole.
- **Heap**: per-agent (realm/worker) non-moving mark-sweep with **shapes (hidden
  classes) + property maps + arrays with dense/sparse elements**, ephemeron handling
  for WeakMap/WeakSet/WeakRef/FinalizationRegistry, external memory accounting for
  ArrayBuffers, string interning for property keys, rope-free flat strings with lazy
  UTF-8 conversion for the DOM/terminal boundary. Generational/compacting GC is an
  option only if profiles prove it necessary (v1.x).
- **Roots**: whereas v0.3's design scanned the VM stack conservatively-by-handle, v0.5
  uses precise stack maps emitted by the compiler per safepoint (the precondition for
  a baseline compiler later); globals, frames, job queues, handle scopes, and one
  traced DOM↔JS wrapper table per renderer.
- **GC stress mode**, heap stats, leak tests (1 000 navigations → flat heap), 256 MB
  default per-renderer heap cap (browser can grant more), OOM → page/worker killed,
  browser alive.

### 9.3 Compiler & VM
- **Front end**: lexer → recursive-descent + Pratt parser for the full grammar (cover
  grammar for arrows/destructuring, all early errors, Annex B), AST with source
  positions/ranges kept for `toString`, stack traces and devtools.
- **Bytecode**: stack VM — constants pool, locals, operand stack, jump patching,
  handler table (try/catch/finally, async rejection routing), iterator helpers for
  for-of/for-in/for-await, environment records for closures, module namespace objects,
  `with`/dynamic lookup, super property access, private brand checks.
- **Frames**: function, pc, stack base, `this`, `new.target`, environment, generator
  state (suspended frames live on the heap), async state machine (await desugars to
  generator-style suspension with Promise reactions).
- **Dispatch**: computed-goto loop; inline caches for property access and global
  lookup by shape; fast paths for common built-ins; target 10–30 M simple ops/sec
  (typical ES2017-era site scripts feel instant; heavy frameworks are slow but work).
  An optional **baseline compiler** (template JIT into a per-process executable arena
  under W^X, no cross-site code sharing) is planned for v1.x only if real sites demand
  it; the security model does not depend on it.
- **Realms, agents, jobs**: one realm per window/iframe/worker scope with its own
  global + intrinsics; agents = threads (main + workers); job queues for Promise
  reactions/microtasks, shared nothing across agents except SharedArrayBuffer/Atomics
  and postMessage; `structuredClone` and postMessage use the HTML structured
  serialize/deserialize algorithm (transfers, Blob/File/ImageData/Map/Set/Date/
  RegExp/ArrayBuffer/Error, circular references).
- **Runaway protection**: time budget interrupt at calls/back-edges (default 5 s per
  task), recursion/stack cap, heap cap, regex step cap, bytecode size cap, wasm
  instruction budget. Violations → page or worker error, never a frozen UI.
- **Debugger hooks** (v0.7): breakpoint by script+offset, stepping, call-stack and
  scope inspection, evaluate-on-frame, all through the same interrupt check → zero
  cost when no debugger is attached.

### 9.4 Built-ins (v0.5 complete)
All standard objects: global functions/properties (`globalThis`, `parseInt`,
`parseFloat`, `isNaN`, `isFinite`, `encodeURI(Component)`, `decodeURI(Component)`,
`eval`, `escape/unescape`), `Infinity`, `NaN`, `undefined`; `Object`, `Function`,
`Boolean`, `Symbol`, `Error` + all native error types incl. `AggregateError` and
`SuppressedError`, `Number` (all statics, `toFixed/toExponential/toPrecision`,
`toString(radix)`, shortest round-trip formatting via `std::to_chars` + ECMAScript
exponent/layout rules), `BigInt`, `Math` (all ES2024 incl. `f16round`, `sumPrecise`
tier 2), `Date` (full spec incl. local time, `Date.parse` formats, `toLocale*` via
Intl), `String` (all methods incl. `replaceAll`, `matchAll`, `at`, `normalize`,
`isWellFormed`, `toWellFormed`, regex-aware replace/split/match/search), `RegExp`
(9.5), `Array` (all ES2024 incl. `at`, `findLast`, `toSorted/toReversed/toSpliced/
with`, `group`/`groupToMap` → `Object.groupBy`/`Map.groupBy`), `ArrayBuffer`/
`SharedArrayBuffer`, TypedArrays, `DataView`, `Atomics`, `Map`, `Set`, `WeakMap`,
`WeakSet`, `WeakRef`, `FinalizationRegistry`, `JSON`, `Promise` (+ `all`, `race`,
`allSettled`, `any`, `withResolvers`), Generator/AsyncGenerator/AsyncFunction/
Iterator/AsyncIterator prototypes (iterator helpers: `map/filter/take/drop/flatMap/
reduce/toArray/forEach/some/every/find`), `Proxy`, `Reflect`, `Symbol`, `Intl` (9.1),
`console` → ring buffer + devtools console.
**Builtins are tested against test262**, including the obscure corners (property
descriptor defaults, integer-indexed exotic arrays, sort stability, date edge cases,
fractional `toFixed`, radix formatting of BigInt, etc.).

### 9.5 RegExp engine
Backtracking VM over UTF-16 code units, full ES2024 syntax: literals, classes with
ranges/escapes/Unicode property escapes (`\p{…}`, `\P{…}` under `u/v`), `v`-mode set
notation, `.` (+ `s`), anchors, `\b/\B`, lookahead, **lookbehind**, named and
unnamed capture groups, backreferences (incl. named), alternation, greedy/lazy
quantifiers, flags `d g i m s u v y`; `lastIndex` semantics, `exec`, `test`,
`[Symbol.match/replace/search/split/matchAll]`, subclassing. Simple case folding
under `i`; full Unicode case folding in `u/v` mode; word boundaries per Unicode with
`iu`. Step budget (default 10M/match, configurable) → abort error instead of freeze.

### 9.6 WebAssembly (v0.9)
Own decoder + validator + interpreter: wasm 1.0 MVP, bulk memory, sign extension,
non-trapping float→int, reference types, multi-value, multi-memory (tier 2), tail
calls (tier 2), exception handling (tier 2); JS API (`WebAssembly.Module/Instance/
Memory/Table/Global/Tag`, `compile/instantiate(Streaming)`, `Memory.prototype.grow`,
exported functions as JS callables, `WebAssembly.Function` tier 2); WASI absent (like
browsers); SIMD 128-bit tier 3; wasm threads + shared memory tier 3 (after v1.0);
CSP `wasm-unsafe-eval` respected. Pure interpreter with a bounds-check-hoisting fast
path: safe by construction; compute-heavy code is slower than JIT-backed engines — a
performance note, not a missing feature.

### 9.7 Conformance & validation
- **test262** (pinned checkout, manifest-driven; feature flags per proposal; expected
  failures list is empty for v0.5 target) + test262 for Intl + wasm spec tests (own runner).
- **Differential oracle**: Node 18 (local, test-only) for built-in results and parser
  agreement on generated programs.
- **Fuzzing**: lexer/parser, bytecode verifier, regexp compiler/matcher, JSON, URL,
  structured clone, wasm decoder/validator — libFuzzer under ASan/UBSan.
- **GC stress** over the whole suite; heap-flat navigation/worker-termination tests.

## 10. Web platform APIs

Target: the full DOM/HTML/CSSOM/Web API surface a modern site touches, delivered in
release order per the Release column. Everything is built on the own JS runtime + DOM
+ CSS engine. Nothing is stubbed silently: until a row lands, its members are absent
and a call logs a named "not implemented in this build" diagnostic to the console and
devtools, and every open row is tracked in `docs/PARITY.md` and the README.

| Area | APIs | Since |
|------|------|-------|
| DOM core | Node, Document, DocumentType, DocumentFragment, Element, Text, Comment, CDATASection, Attr, NamedNodeMap, HTMLCollection, NodeList, DOMTokenList, DOMStringMap, Range, StaticRange, Selection (keyboard-driven), TreeWalker, NodeIterator, DOMRect, DOMException hierarchy, `insertAdjacent*`, `compareDocumentPosition`, `adoptNode`, `normalize`, `cloneNode`, `innerHTML/outerHTML/insertAdjacentHTML` (fragment parser), `textContent`, `children`, `querySelector(All)`, `matches/closest`, `getElementsBy*`, `getElementById` | v0.4 |
| Web Components | Shadow DOM (attachShadow, slots, flat tree, `::part/::slotted`, `shadowRoot`), custom elements (define, upgrade, reactions, observed attributes, customized built-ins, form-associated), `<template>` + `content`, declarative shadow DOM, `adoptedStyleSheets`, `ElementInternals` | v0.7 |
| Events | EventTarget, Event, CustomEvent, UIEvent, MouseEvent, PointerEvent (mouse only), KeyboardEvent, InputEvent, FocusEvent, SubmitEvent, FormDataEvent, DragEvent (keyboard substitute), ClipboardEvent, AnimationEvent, TransitionEvent, ErrorEvent, PromiseRejectionEvent, HashChangeEvent, PopStateEvent, MessageEvent, StorageEvent, `AbortSignal`; capture/target/bubble, once/passive/signal, retargeting through shadow roots, `isTrusted`, inline handlers, default actions | v0.4 |
| HTML | forms + constraint validation + submission (urlencoded, multipart, text/plain, FormData, submitter), `dialog`, `details/summary`, popover, contenteditable (keyboard caret/selection, `execCommand` subset), `iframe` (nested browsing context, srcdoc, sandbox), image maps, `base`, `meta refresh`, `document.write`, `document.open/close`, `currentScript`, `readyState`, `visibilityState`, `hidden`, `window.open/close/focus` (new tab), `window.opener`, `window.parent/top/frames`, `postMessage`, `atob/btoa`, `structuredClone` | v0.4–v0.5 |
| Navigation & history | `location` (full, assignment navigates), `history.pushState/replaceState/back/forward/go` + `popstate`/`hashchange`, `scrollTo/scrollBy/scroll`, fragment navigation, `beforeunload` confirmation, navigation timing (`performance.timing` subset) | v0.4 → v0.6 |
| Fetch & network | `fetch` (Request/Response/Headers, streaming bodies, AbortController, FormData, Blob/File, `keepalive`, redirect modes, credentials, CORS), XHR (async + sync? async only), `WebSocket`, `EventSource`, `navigator.sendBeacon`, `URL`/`URLSearchParams`/`URL.createObjectURL`, `TransformStream/ReadableStream/WritableStream` (Web Streams + BYOB basics, Compression Streams via zlib) | v0.4 → v0.9 |
| Storage | localStorage, sessionStorage, IndexedDB (own ordered KV store with indexes, cursors, transactions, versionchange), Cache API, `navigator.storage.estimate()/persist()`, `document.cookie` (via jar), Storage Buckets tier 3, `BroadcastChannel`, `Web Locks` | v0.5 → v0.7 |
| Workers | Dedicated workers (`new Worker`, classic + module, postMessage/structured clone/transfer, importScripts, terminate), Shared Workers, Service Workers (register, install/activate, fetch events, Cache API, navigation preload tier, Push API + `PushManager` tier 2 (v0.10, own push service), background sync tier 2), worker + main-thread `SharedArrayBuffer`/`Atomics` under COOP/COEP | v0.7 → v0.10 |
| Observers | MutationObserver, ResizeObserver, IntersectionObserver (from layout), PerformanceObserver (basic), ReportingObserver (stub) | v0.5 |
| Graphics | Canvas 2D (full 2D context surface, see §4), `toBlob/toDataURL`, `OffscreenCanvas`, `ImageBitmap`, `createImageBitmap`, `HTMLImageElement` (`src`, `srcset`, `sizes`, `naturalWidth/Height`, `decode()`), `HTMLPictureElement`, SVG DOM (static rendering), Web Animations API, `requestAnimationFrame`/`cancelAnimationFrame`; **WebGL 1/2** (`webgl`, `webgl2`, extensions, shaders, textures, FBOs, `readPixels`) and **WebGPU** (`navigator.gpu`, adapter/device/buffers/textures/pipelines/compute) on own software rasterizers | v0.8 → v0.9 |
| Media | `HTMLMediaElement` with in-terminal playback (play/pause/seek/currentTime/duration/volume/muted/rate/ended/events, `<source>` selection, `canPlayType`, audio track selection), `<track>` WebVTT cues rendered as captions, `MediaSource` (MSE: appendBuffer, SourceBuffer, segments, live), `MediaStream` (srcObject), `WebCodecs` (VideoDecoder/Encoder, AudioDecoder/Encoder, VideoFrame, AudioData, EncodedVideoChunk), `Web Audio API` complete (AudioContext/OfflineAudioContext, nodes, filters, convolver, dynamics, panner, analyser, worklets? → AudioWorklet on worker threads, decoding to buffers, media element sources, suspend/resume) | v0.8 |
| EME / DRM | `navigator.requestMediaKeySystemAccess`, `MediaKeys`, `MediaKeySession`, license requests/challenges, `encrypted` events, persistent sessions, `setMediaKeys`; own **ClearKey CDM**; **CDM plug-in ABI** (loads a user-supplied licensed CDM such as Widevine/PlayReady — the only external component in the project) | v0.8 |
| Encoding, crypto, misc | TextEncoder/TextDecoder (all WHATWG labels), Compression Streams, `crypto.getRandomValues`, `crypto.subtle` (digest, HMAC, AES-GCM/CBC/CTR/KW, RSA-OAEP/PSS, ECDSA/ECDH, HKDF/PBKDF2, Ed25519 — via OpenSSL, on a worker thread pool), `performance.now()/mark/measure/getEntries*`, `navigator.userAgent/language/languages/platform/hardwareConcurrency/onLine`, `screen`, `innerWidth/innerHeight`, `devicePixelRatio`, `matchMedia`, `getComputedStyle`, `history`, `clipboard.writeText/readText` (OSC 52), `Notification` (status-bar notice), `alert/confirm/prompt` (in-page modal), `print()` → print dialog with PDF preview / system printer / export, `window.find()`, `scrollIntoView`, `focus()/blur()` | v0.4 → v0.8 |
| Devtools & diagnostics | `console` (log/info/warn/error/debug/trace/assert/count/time/group/table/dir + live objects in console), `debugger` statement, source maps consumed by the debugger (own VLQ decoder), CSP violation reports to console, unhandled rejection events | v0.7 |
| Real-time & capture | WebRTC: `RTCPeerConnection` (ICE/STUN/TURN, offer/answer, ICE restart, perfect negotiation), `RTCDataChannel` (SCTP), `RTCRtpSender/Receiver`, `RTCRtpTransceiver`, simulcast, stats, `getUserMedia` (camera, microphone), `getDisplayMedia` (X11/Wayland portal/DXGI screen capture), `enumerateDevices`, `MediaStream`/`MediaStreamTrack` (clone, stop, constraints, applyConstraints), `RTCRtpScriptTransform` tier 2 | v0.10 |
| Devices & sensors | Web Bluetooth (`navigator.bluetooth`, GATT client, `requestDevice`, descriptors, notifications), WebUSB (`navigator.usb`, device/interface/endpoint transfers, isochronous tier 2), Web Serial (`navigator.serial`), WebHID (`navigator.hid`, reports), Web MIDI (`requestMIDIAccess`, messages, sysex), Geolocation (`watchPosition`), DeviceOrientation/Motion (IIO sensors), AmbientLight, Battery, Network Information, Vibration (bell/visual), Idle Detection, Screen Wake Lock, Contact Picker, File System Access (`showOpenFilePicker`/`showSaveFilePicker`/`showDirectoryPicker`, OPFS via IndexedDB-style sandbox), Web Share (clipboard fallback), SpeechSynthesis + SpeechRecognition (speech-dispatcher / SAPI / optional local model) | v0.10 |
| Payments & auth | Payment Request API (`PaymentRequest`, basic-card, shipping options, `canMakePayment`, `hasEnrolledInstrument`), Payment Handler API (service-worker `paymentrequest` events, `PaymentManager`), `PaymentResponse`; WebAuthn (`navigator.credentials.create/get`, `PublicKeyCredential`, CTAP2 security keys over USB HID/NFC/PC-SC/BLE, platform authenticator via TPM 2.0 / Windows Hello / Secure Enclave, resident keys/passkeys, attestation (packed/fido-u2f/tpm/none), `getClientExtensionResults`, conditional mediation in autofill), Credential Management API, Federated Credential Management (FedCM) tier 2 | v0.10 |
| PDF | `<embed>`/`<iframe>`/`<object>` PDF documents in the built-in viewer (PDF.js-style feature set: paging, zoom, text search, outline, forms fill, text layer for copy/reader mode, pixel rendering) | v0.11 |
| Desktop-class extras | Fullscreen Element API (mapped to terminal/tmux zoom or full-screen overlay), Screen Orientation (locked to natural), Presentation API (no-op `NotSupportedError` where no cast target exists — as on desktop Linux browsers), Push API via extension/background service worker with our own push service tier 2, `<portal>`/`<fencedframe>`/`<webview>` (dead or Chrome-internal — absent like in Firefox), `window.print()` → print dialog with PDF preview / system printer / export | v0.10 → v0.11 |

## 11. Browser shell features (what the user sees)

- **Tabs & windows**: unlimited tabs; new/close/reopen-closed/duplicate/pin; reorder
  (keyboard move); switch by number and cycling; tab overview/search overlay; per-tab
  history; tab groups (tier 2); session restore on start with option; crash recovery
  (per-tab "crashed" page with reload); multiple top-level windows = separate
  `btui` terminal instances sharing one profile through a single-instance lock and
  IPC (opening a second URL while running opens a new tab in the primary instance, or
  a new window with a flag).
- **Navigation**: address bar with history/autocomplete (typed history, bookmarks,
  search suggestions are local-only), back/forward with bfcache where safe, reload,
  hard reload (bypass cache), stop, home, view-source, fragment navigation,
  `beforeunload` confirmation, error pages with retry, typed navigation heuristics
  (URL vs search, `? query` → search).
- **History**: viewer with search, date grouping, delete single/range/all; persisted
  per profile; not recorded in private windows.
- **Bookmarks**: add/remove/edit, folders, bookmark manager overlay, import/export
  Netscape bookmark HTML, bookmark autocomplete in address bar, "bookmark all tabs".
- **Downloads**: queue with progress/speed/ETA, pause/resume (Range), cancel,
  destination directory (default `~/Downloads`), filename sanitization and collision
  suffixes, "open externally", dangerous-type confirmation, history of downloads,
  resumable metadata across restarts.
- **Find in page**: incremental, match count, highlight all + current, wrap,
  case-sensitive toggle, whole-word toggle.
- **Zoom**: 50–300% adjusting the px→cell mapping (layout width in CSS terms changes
  with it), per-origin zoom persistence, display-mode emphasis scaling.
- **Reader mode**: own content extraction (readability-style scoring), clean text view
  with images, adjustable width, works offline from the loaded page.
- **Private windows**: `--private` / `btui://newtab` private tab? (private = dedicated
  window); in-memory cookies/cache/storage, no history/bookmarks/downloads list
  writes, explicit indicator in the tab bar and status bar.
- **Passwords**: encrypted vault (master passphrase → own Argon2id or OpenSSL scrypt/
  PBKDF2 → AES-256-GCM records), origin-bound entries, save prompt on form submit,
  autofill on login forms (never on plain http without confirmation), password
  generator, vault lock/timeout, export/import (encrypted JSON), viewer/editor
  (`btui://passwords`).
- **Autofill**: encrypted store for form-field history (name/email/address/phone),
  suggestions overlay on form fields, editable in settings.
- **Search engines**: built-in list + user-defined, keyword shortcuts (`g word`),
  OpenSearch XML discovery on sites, default engine setting, "search with…" command.
- **Extensions** (host v0.7, compatibility target v0.11): **unmodified Chrome and
  Firefox extensions run** — `chrome.*` and `browser.*` namespaces with MV3 and the
  common MV2 surface, CRX3 and XPI unpack + signature verification, Chrome Web Store /
  AMO update URLs, service-worker (and MV2 background page) backing, content scripts
  in isolated worlds with `chrome.scripting`/`tabs.executeScript`, blocking
  `webRequest` + `declarativeNetRequest` routed through the browser process, popups/
  side panels/options pages rendered as TUI overlays or tabs, `action`/`browserAction`
  state, `contextMenus`, `commands` (keyboard shortcuts with defaults from the
  manifest), `i18n` (`_locales`), `notifications` (terminal OSC + desktop fallback),
  `omnibox`, `history`, `bookmarks`, `downloads`, `cookies`, `idle`, `sessions`,
  `offscreen`, `userScripts`, `nativeMessaging` (host manifests + stdio protocol),
  `identity` (loopback OAuth), `management`, `privacy`, `devtools` panels/pages,
  `debugger` (backed by our VM debug hooks), `alarms`, `webNavigation`, `storage`
  (local/sync/session/managed), `permissions`, `webAccessibleResources`,
  `declarativeContent` tier 2. Install from local directory/`.crx`/`.xpi`/URL, permission
  prompts, management page (`btui://extensions`) with per-extension errors, update checks.
  **Compatibility harness**: automated load + smoke-scenario runs over a pinned set of
  popular Chrome/Firefox extensions, results published in `docs/EXTENSIONS.md`; APIs an
  extension needs that are not yet implemented are reported by name (like a browser
  console error), so compatibility grows measurably instead of being promised blindly.
- **PDF viewer & printing** (v0.11): built-in viewer for PDF navigations, `<embed>`/
  `<iframe>` PDFs — pages rendered by `pdf/` to pixel layers, text layer for selection/
  find/reader mode, page thumbnails, zoom, continuous scroll, outline/bookmarks,
  document properties, AcroForm filling, password prompt for encrypted PDFs; "print"
  goes through the paged print layout engine → print preview / system printer
  (`lp`/CUPS, Windows spooler) / export PDF; "Save as PDF" from any page works.
- **Media, capture and device prompts** (v0.8 → v0.10): permission prompts for camera,
  microphone, screen capture, USB/HID/Bluetooth/Serial/MIDI devices, location,
  notifications; WebAuthn "touch your security key" / "verify with Windows Hello / TPM
  / system PIN" modal; payment sheet; media controls bar (play/pause/seek/volume/
  captions) bound to keyboard shortcuts; audio routes to the OS device and can be
  muted per tab.
- **Devtools** (v0.7, full-screen overlay or separate devtools window/tab):
  Elements (DOM tree, styles with matched rules/overridden markers, computed, box
  model, event listeners, breakpoints on DOM mutation), Console (REPL in page realm,
  live objects, helpers, copy, preserve log), Sources/Debugger (file tree, pretty
  print, breakpoints, step/continue/blackbox, scopes, watch, call stack, evaluate),
  Network (request list with filters, waterfall timings, headers, cookies, request/
  response preview, replay, offline/throttle modes, block list), Application (cookies,
  localStorage/sessionStorage, IndexedDB, Cache Storage, Service Workers), Performance
  (navigation timing, settle/restyle/layout/paint timings, long tasks, layout
  overlay), Issues (CSP, mixed content, deprecations, missing APIs), Animations
  inspector (tier 2).
- **Reader/save/print**: save page (complete HTML with `_files` assets, or single
  file/MHTML), save as text, export reader Markdown, "Save as PDF" and real printing
  through the print layout engine (§11 PDF bullet), print preview in the TUI.
- **Internal pages** (`btui://` scheme): newtab (speed dial + search), settings
  (search-engines, appearance/theme, privacy & content blocking, downloads dir, proxy,
  network/DoH, JS/CSS toggles, keymap editor, budgets, extensions, about), history,
  bookmarks, downloads, passwords, autofill, extensions, devtools, certificate
  viewer, `view-source:`, error pages, crash page, JS console.
- **Permissions & site data**: per-origin permissions (JS, cookies, images, clipboard,
  notifications, camera, microphone, screen capture, location, MIDI/sysex, USB, HID,
  Bluetooth, Serial, File System Access, persistent storage), site-data manager
  (view/clear cookies, storage, cache per origin), Clear-Site-Data handling, certificate
  exception manager (explicit, per-origin, with warning), blocked-permission log.
- **Platform integration**: single-instance/profile handling, desktop notifications
  through terminal OSC 9/777/99 with a fallback to `notify-send`/WinRT toasts, native
  file dialogs optional (built-in TUI file picker by default), `mailto:`/`tel:`/`webcal:`
  external protocol prompts, open/save files, full keyboard + mouse access to every UI
  surface (popups, dialogs, devtools).
- **Mouse**: click links/controls, wheel scroll (vertical/horizontal), middle-click
  new tab, back/forward buttons, context menu (keyboard-invoked too: open link in new
  tab, copy link/URL, save image, view source, inspect, block element? no).
- **Profile & sync** (v0.9): profile directory (`~/.local/share/btui`), multiple
  profiles via `--profile`, end-to-end encrypted sync of bookmarks/history/passwords/
  settings/extension list to a user-provided server folder (own simple sync protocol;
  no hosted service).
- **Shell integration**: `btui URL` opens in the running instance; optional
  `.desktop` entry; exit codes; `--dump` still works as a pipe-friendly
  HTML-to-text tool.

## 12. UI & keybindings (defaults; all rebindable via config)

```
┌ [1] example.com  [2] news ●  [3] docs ────────────────────────────┐
│                                                                    │
│  page viewport (cells + image layers + overlays)                   │
│                                                                    │
├────────────────────────────────────────────────────────────────────┤
│ address: https://example.com/                  loading ● 42%      │
└────────────────────────────────────────────────────────────────────┘
```

| Key | Action | Key | Action |
|-----|--------|-----|--------|
| `:`, `g`, `Ctrl-L` | focus address bar | `j/k`, `↓/↑` | scroll line |
| `Enter` (address) | navigate | `Space/b`, `PgDn/PgUp` | page down/up |
| `Tab/Shift-Tab` | next/prev link or control | `gg/G` | top/bottom |
| `Enter` (link/control) | follow / activate | `H/L`, `Alt-←/→` | back/forward |
| `r` / `Ctrl-R` | reload / hard reload | `t` / `x` / `Ctrl-Shift-T` | new tab / close / reopen |
| `1–9`, `Ctrl-PgUp/PgDn` | switch tab | `Alt-1…9` | switch tab |
| `o` | open URL in new tab | `/` or `Ctrl-F` | find in page |
| `n/N` | next/prev match | `Ctrl-D` | bookmark page |
| `y` | copy current URL | `Y` | copy link target |
| `c` or `F12` | devtools (console) | `Ctrl-U` | view source |
| `Ctrl-H` | history | `Ctrl-J` | downloads |
| `Ctrl-P` or `:`+text | command palette | `F9` | reader mode |
| `Ctrl-+` / `Ctrl--` / `Ctrl-0` | zoom / reset | `B` | bookmarks manager |
| `m` | context menu for focused element | `p` | print/export menu |
| `?` / `F1` | help | `q` / `Ctrl-Q` | quit (confirm if >1 tab) |
| `Esc` | cancel load / close overlay | `Ctrl-Shift-P` | new private window |

Config `~/.config/btui/config.toml`: keymap, home page, search engines, theme,
`js/css/images = true|false`, privacy settings, tracking-protection lists, proxy,
DoH, downloads dir, budgets (script time, heap MB, regex steps, wasm fuel), frame
tick rate, animation policy, password vault settings, extension list.

## 13. Milestones & release plan

Every release is tagged, documented and usable on its own. Estimates are for one
developer, full-time, Linux primary. The **parity matrix in §1 and `docs/PARITY.md`**
is the living definition of progress: each release updates it.

### Phase 1 — browser core → v0.1 (≈ 3–4 weeks)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| M0 | **Skeleton** — CMake/Ninja, sanitizer option, flags, `--version/--help/--dump` stubs, logging, git | 0.5 d · **done** | `cmake --build build` produces `btui` |
| M1 | **Terminal layer** — termios guard, key decoding, resize, cell grid, diffed SGR, restore on panic/signal; demo screen | 1.5–2 d · **done** | resize, wide chars, Ctrl-C/kill leave the terminal clean |
| M2 | **HTTP/1.1 client** — URL, plain GET, TLS, redirects, chunked, gzip, timeouts, caps, error taxonomy; `--dump` prints raw body | 2–3 d · **done** | 10 real HTTPS sites + local server cases pass |
| M3 | **HTML → DOM → text** — charset, entities, tokenizer, full WHATWG tree builder, XML parser, text extraction, text-symbol SVG renderer; `--dump` prints visible text / SVG art | 2–3 d · **done** | html5lib tree-construction suite green (1792/1792 tests, 3549/3549 runs); sensible text for 10 real sites; fuzz clean under ASan |
| M4 | **Layout + page view** — CSS subset (UA sheet, `<style>` sheets, inline declarations; type/class/id/attribute/compound, descendant/child/comma selectors, specificity/order), styled runs, wrap, alignment, indents, lists, aligned tables, pre, inline SVG blocks | 2–3 d · **done** | fixtures + real pages render/wrap; unit + smoke tests (`src/html/style.*`, `src/html/layout.*`) |
| M5 | **Links, navigation, address bar** — clickable absolute/relative links, `javascript:`/empty links rejected, back/forward/reload, editing, error pages | 2 d · **done** | a static docs site browsable start to finish |
| M6 | **Tabs, history, find, config, themes** | 2 d | comfortable daily use on simple sites |
| M7 | **Forms & cookies** — widgets, GET + urlencoded POST, cookie jar, search from address bar | 2 d · **partial (done: controls, keyboard/mouse editing, reset, GET + urlencoded POST with redirect rules; open: cookie jar, multipart/file upload, search page)** | search results page + GET form work |
| M8 | **v0.1 release** | 1 d | fresh clone builds and runs from README alone |

### Phase 2 — CSS engine core → v0.2 (≈ 4–6 weeks)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| C1 | **CSS parser + selectors** — tokenizer, rules, declaration lists, custom properties; selector parser/matcher, specificity; `querySelector(All)` | 4–5 d | every combinator/pseudo-class in 7.3 (minus tier 2) has fixtures |
| C2 | **Cascade & computed values** — origins/importance/layers, inheritance, CSS-wide keywords, shorthands, colors, px→cell mapping, `var()` | 4–6 d | cascade fixtures with expected computed styles; UA sheet drives default rendering |
| C3 | **Layout upgrade** — block/inline formatting, box model, borders, backgrounds, width/height/overflow, `white-space`, alignment, lists, generated content | 5–7 d | style-gallery snapshot; M4 goldens updated deliberately |
| C4 | **Tables, flexbox, floats, positioning, media queries** — `@import/@supports/@layer` | 5–8 d | flex demo pages, pricing table, real nav render at 80/120 cols |
| C5 | **Animations & transitions** — keyframes, transitions, Web Animations core, frame tick | 3–4 d | CSS animation demo pages animate at tick rate with correct events |
| C6 | **Incremental restyle + perf + v0.2 release** | 2–3 d | 5 000-node page restyle+layout < 50 ms; frame < 16 ms; supported-CSS reference published |

### Phase 3 — JavaScript runtime core → v0.3 (≈ 10–16 weeks)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| J1 | **Values, heap, GC** — tagged values, UTF-16 strings, shapes/property maps, mark-sweep, handle scopes, DOM↔JS side table, stress mode | 4–6 d | GC stress clean under ASan; heap-flat over 10k create/drop cycles |
| J2 | **Lexer + parser + AST** — ES2017 core grammar, early errors, positions; fuzz targets | 6–8 d | parse-only test262 manifest green; fuzzer hours without findings |
| J3 | **Bytecode compiler + VM core** — expressions, control flow, functions, closures, objects, prototypes, classes, exceptions/finally, budgets | 8–12 d | language suite green (closures, hoisting, `this`, prototypes, try/finally edges) |
| J4 | **Built-ins I** — Object, Function, Array, String, Number, Math, JSON, Error family, Symbol, iterators | 8–10 d | built-in test262 manifest green; JSON differential vs Node |
| J5 | **Generators, Promises, async/await** — suspendable frames, microtask queue | 5–7 d | async test262 manifest green; microtask ordering tests |
| J6 | **RegExp engine + Date + Map/Set/WeakMap/WeakSet** — backtracking VM, step cap | 5–7 d | regex fixture suite + step-cap abort test |
| J7 | **DOM + CSSOM bindings** — Node/Element/Document, events capture/bubble, `innerHTML`/fragments, `classList`, `style`, `getComputedStyle`, `querySelector` | 8–12 d | script-driven DOM pages pass; mutation → restyle → layout in tests |
| J8 | **Core Web APIs** — timers, rAF, `fetch`/XHR on the reactor, storage, URL, atob/btoa, TextEncoder/Decoder, DOMParser, MutationObserver, alert/confirm/prompt | 6–8 d | local-server tests: XHR JSON → DOM update; timer order; localStorage persist |
| J9 | **Script integration** — inline/src/defer/async, resumable tokenizer, `document.write`, input events, settle pipeline, console overlay, `--no-js` | 4–6 d | 10 real JS sites (tabs, menus, validation, fetch lists) work in the TUI |
| J10 | **Hardening + v0.3 release** — test262 manifest 100%, fuzz, leak/perf tests, docs, tag | 5–7 d | all gates green; heap-flat navigation test over real sites |

### Phase 4 — Web platform & browser shell → v0.4 (≈ 3–4 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| W1 | **Full DOM bindings** — remaining DOM core (Range/Selection, TreeWalker, DocumentFragment, attributes, geometry APIs, Shadow DOM preview) | 3–4 wks | DOM conformance suite (own WPT-derived tests) green for supported surface |
| W2 | **Web APIs batch** — Web Streams, URL/Blob/File/FileReader, StructuredClone, crypto.getRandomValues, performance, screen/navigator, history API, clipboard, notifications, dialogs | 3–5 wks | local integration tests per API |
| W3 | **Events from input** — click/focus/blur/key/input/change/submit, default actions, `:focus`/`:hover`/`:active`/`:target` styling, find/selection integration | 2 wks | keyboard + mouse driven forms and menus work on real sites |
| W4 | **Shell I** — history viewer + autocomplete, bookmarks + manager + import/export, downloads manager, find upgrades, zoom, reader mode, search engines, command palette | 4–6 wks | a user can live in it: bookmarks, downloads, reader, zoom all work |
| W5 | **Internal pages + settings + private windows** — `btui://` pages, settings UI, private partition, profile directory | 2–3 wks | settings persist; private window records nothing |
| W6 | **Real-site hardening + v0.4 release** | 2–3 wks | top-100-ish sites report in `MANUAL_TESTS.md`, crashes = 0 on the list |

### Phase 5 — standards completeness → v0.5 (≈ 10–16 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| S1 | **HTML complete** — document lifecycle, iframes/nested contexts, full forms + validation, dialog/popover/details, contenteditable, XML/XHTML + XHR `responseXML` (full tree builder, templates, foreign content and XML parsing already done in M3; html5lib tree-construction suite green) | 2–3 mo | iframe forms work; WPT HTML subset pass rate published |
| S2 | **CSS complete** — grid, floats, full positioning incl. fixed/sticky, bidi, multicol, logical props, `::first-line/letter`, hyphens, `@scope/@container`, `@property`, all 7.5 properties, CSSOM completion | 3–4 mo | CSS 2024 snapshot property checklist green or documented in 7.6 table; WPT CSS subset pass rate tracked |
| S3 | **ES2024 complete** — modules + import maps, Proxy/Reflect, typed arrays/ArrayBuffer/SAB, BigInt, eval/Function, async generators, iterator helpers, `using`, full RegExp `v` mode, normalize(), Intl (ECMA-402) | 3–4 mo | test262 manifest (ES2024) 100%; Intl test262 manifest green |
| S4 | **Web Components & observers** — shadow DOM full, custom elements, slots, ::part/::slotted, ResizeObserver, IntersectionObserver, IndexedDB, Web Streams full, crypto.subtle, dedicated workers | 2–3 mo | component-based demo site (custom elements + shadow DOM + workers) works |
| S5 | **Conformance gates + v0.5 release** — WPT-derived runner, pass-rate report, PARITY.md update | 1–2 mo | release notes state exact WPT/test262 pass rates |

### Phase 6 — security architecture & networking II → v0.6 (≈ 4–6 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| P1 | **IPC + process split** — browser process, renderer per site instance, shared-memory frames, crash recovery, schema codegen | 4–6 wks | renderer kill → tab crash page → reload works while other tabs survive |
| P2 | **Sandbox** — seccomp-bpf allowlist, namespaces, broker for files, no sockets in renderer; opt-in flag first, then default | 3–5 wks | escape-test suite; renderer cannot open files/sockets |
| P3 | **Trust boundary** — SOP, CORS, CSP 3, mixed content, COOP/COEP/CORP, X-Frame-Options/frame-ancestors, sandboxed iframes, referrer policy, Permissions-Policy, SRI, Clear-Site-Data | 5–8 wks | security test pages (CORS/CSP matrix) match browser behaviour |
| P4 | **Network service process** — cache (memory+disk, Vary, revalidation), cookies 6265bis full (SameSite, prefixes, partitioning), auth (Basic/Digest), proxy (HTTP CONNECT, SOCKS5, PAC via JS realm), DoH, downloads with resume | 4–6 wks | local h2/proxy test servers; cookie tests; resume test |
| P5 | **HTTP/2** — framing, HPACK, flow control, ALPN, connection coalescing; keep-alive pool | 3–4 wks | h2 test server + real h2 sites; header-compression tests |
| P6 | **v0.6 release** | 1–2 wks | security notes + threat model in README |

### Phase 7 — depth: privacy, passwords, extensions, devtools → v0.7 (≈ 6–10 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| Q1 | **Privacy** — tracking-protection lists (own EasyList-compatible parser, network + cosmetic filtering), third-party cookie blocking, HTTPS-first/only, GPC/DNT, per-site data manager, Clear-Site-Data/browsing-data clears | 4–6 wks | list-based ad/tracker blocking works on test pages; cosmetic rules hide elements |
| Q2 | **Passwords & autofill** — encrypted vault, Argon2id/scrypt, autofill, generator, manager page | 3–4 wks | vault round-trip + tamper tests; autofill never fires on http without confirm |
| Q3 | **Service Workers, Shared Workers, BroadcastChannel, Web Locks, storage APIs** — Cache API, SW lifecycle, fetch interception via browser process | 5–7 wks | offline-first demo site works (SW precache → offline reload) |
| Q4 | **Extensions** — manifest parser, install/permissions UI, API host in browser process, content scripts in isolated worlds, background SW, storage/tabs/runtime/scripting APIs, blocking rules, management page | 6–10 wks | sample extension (dark-mode injector + request blocker) passes its tests |
| Q5 | **Devtools** — Elements, Console, Sources/Debugger (hooks in VM), Network, Application/Storage, Performance, Layout overlay, Issues | 8–12 wks | debug a script-driven page end to end using only the TUI devtools |
| Q6 | **v0.7 release** | 1–2 wks | docs for extensions, devtools, privacy model |

### Phase 8 — graphics pipeline, media engine, DRM → v0.8 (≈ 12–18 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| G1 | **Image codecs & pipeline** — PNG, GIF, JPEG (baseline+progressive), WebP (VP8+VP8L), BMP, ICO; downscale/quantize/dither; `<img>`/`srcset`/`picture`; animated images on the tick | 2–3 mo | image gallery identical cell layout in sixel/kitty/half-block; decoders fuzz-clean |
| G2 | **`gfx/` pixel layers** — kitty, sixel, iTerm2, half-block; multiple layers (images, canvas, video, PDF) placed/clipped in scroll; cleanup on exit/crash | 1.5–2 mo | manual matrix across 5 terminals + tmux/ssh; no leaked graphics after quit/crash |
| G3 | **Font stack** — TrueType/OpenType parser, anti-aliased rasterizer, hinting subset, OpenType shaping (Latin/Greek/Cyrillic, Arabic joining, Hebrew; Indic tier 2), system font discovery + fallback, subsetting for PDF | 3–4 mo | font corpus renders; shaping fixtures; canvas/PDF text correct |
| G4 | **Canvas 2D + SVG rasterizer** — full 2D context, gradients, shadows, filters subset, transforms, `toDataURL/toBlob`, `drawImage`; SVG paths/shapes/text/use/gradients | 3–4 mo | canvas and SVG demo pages match golden pixel hashes |
| G5 | **Media core** — demuxers (MP4, WebM, Ogg, WAV, FLAC, MP3, TS), audio codecs FLAC/Opus/Vorbis/PCM, video codecs VP8/VP9, audio output to ALSA/PipeWire, playback engine (A/V sync, seek, buffering, rate), `<video>`/`<audio>` → pixel layer + sound, MSE (`appendBuffer`, live segments) | 4–6 mo | open-codec test vectors play in-terminal with sound; VP9/WebM video sites play; A/V sync within 40 ms |
| G6 | **Media II** — AV1 decoder (all profiles, film grain ignored, AVIF on top), Web Audio API complete (graph, nodes, filters, analyser, offline render, AudioWorklet), WebCodecs, `<track>` WebVTT captions, pluggable codec backend (H.264/AAC/HEVC/MP3 through GStreamer/FFmpeg/Media Foundation loaded at runtime) | 4–6 mo | AV1 test vectors decode bit-exact on the conformance set; Web Audio demos produce golden PCM; H.264/AAC play when a system backend is present |
| G7 | **EME / DRM** — `requestMediaKeySystemAccess`, MediaKeys/MediaKeySession, license exchange, `encrypted` events, persistent sessions, own ClearKey CDM, **CDM plug-in ABI + loader** for a user-supplied licensed CDM, encrypted media pipeline | 2–3 mo | ClearKey vectors pass; a user-supplied Widevine CDM decrypts an EME test stream (manual check; no CDM shipped) |
| G8 | **v0.8 release** | 1–2 wks | PARITY.md rows updated; codec/DRM licensing notes in README |

### Phase 9 — transport III, WebAssembly, GPU, macOS → v0.9 (≈ 10–16 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| H1 | **WebSocket, EventSource, WebTransport** — RFC 6455 (+ deflate), SSE over fetch, HTTP/3 WebTransport tier 2 | 1.5–2 mo | echo/chat/realtime test servers end to end |
| H2 | **HTTP/3 + QUIC** — QUIC transport (loss recovery, flow control, migration tier 2, 0-RTT later), QPACK; OpenSSL QUIC API or own TLS 1.3 layer (14.9) | 3–4 mo | h3 test server + real h3 sites; loss/reorder simulation tests |
| H3 | **WebAssembly** — binary decoder, validator, interpreter, JS API, `compileStreaming`, proposals per 9.6 | 2–3 mo | wasm spec tests (own runner) for supported proposals |
| H4 | **WebGL 1/2 software rasterizer** — GLSL ES compiler, shader VM (SSE2/AVX2/NEON), rasterizer with depth/stencil/blend/culling/scissor, textures, mipmaps, FBOs, instancing/VAOs, extensions, `readPixels`, worker-tiled draw calls | 4–6 mo | WebGL conformance suite subset (own runner) pass rate published; three.js demo scenes render correct frames |
| H5 | **WebGPU software backend** — WGSL compiler, adapter/device/pipelines/bind groups, render + compute on worker threads, storage buffers/textures, render bundles, limits/features reporting | 3–5 mo | WebGPU CTS subset pass rate published; compute demos produce correct buffers |
| H6 | **macOS port** — platform backend (Terminal/iTerm2, CoreAudio, IOKit HID/USB, CoreBluetooth, ScreenCaptureKit, Secure Enclave, CUPS), sandbox, packaging | 2–3 mo | test matrix on macOS; CI job |
| H7 | **v0.9 release** | 1–2 wks | conformance numbers in PARITY.md |

### Phase 10 — real-time, devices, payments, WebAuthn → v0.10 (≈ 10–16 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| D1 | **WebRTC transport** — ICE/STUN/TURN (own, incl. TURN over TCP/TLS), DTLS via OpenSSL, own SRTP/SRTCP, SCTP data channels (own), jitter buffer, NACK/PLI/FIR, bandwidth estimation | 4–5 mo | interop tests against a reference WebRTC peer (browser or Pion test harness) on localhost and over NAT simulation |
| D2 | **WebRTC API + capture** — PeerConnection, transceivers, sender/receiver, simulcast, stats; `getUserMedia` (V4L2, ALSA/PipeWire), `getDisplayMedia` (X11 + xdg-desktop-portal/PipeWire), `enumerateDevices`, tracks/constraints; remote audio → sink, remote video → pixel layer | 2–3 mo | video call demo works in-terminal (camera preview + remote video in pixel layers, audio through speakers) |
| D3 | **Device APIs** — Web Bluetooth (BlueZ D-Bus: GATT client, advertisements, notifications), WebUSB (usbfs), Web Serial, WebHID, Web MIDI (ALSA seq, sysex), Geolocation (GeoClue2 + network fallback), sensors (IIO), Battery, Network Information, Idle/Wake Lock (logind), Vibration (bell/visual), Contact Picker, File System Access + OPFS, Web Share | 4–6 mo | per-API integration tests with virtual/real devices (BlueZ test peripheral, USB gadget, PTY serial, uhid, GeoClue mock) |
| D4 | **Speech** — SpeechSynthesis via speech-dispatcher/SAPI, SpeechRecognition via optional local model backend | 0.5–1 mo | speak + recognize fixture audio |
| D5 | **Payments & credentials** — Payment Request sheet (basic-card), Payment Handler API via service worker, shipping options, Credential Management, FedCM tier 2 | 1–1.5 mo | test merchant page completes a payment in the TUI sheet |
| D6 | **WebAuthn** — CTAP2 client over USB HID (own hidraw), NFC/PC-SC tier 2, BLE tier 2; CBOR/COSE; attestation (packed, fido-u2f, tpm, none) verified against FIDO metadata; platform authenticator via TPM 2.0 (own TPM2 command client) and Windows Hello on Windows; resident keys/passkeys, conditional UI in autofill | 2–3 mo | WebAuthn test suite; register + sign in with a hardware key and with the TPM authenticator |
| D7 | **v0.10 release** | 1–2 wks | PARITY.md rows updated |

### Phase 11 — extension compatibility, PDF & printing, devtools II → v0.11 (≈ 10–16 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| X1 | **Extension host full** — CRX3/XPI unpack + signature verify, store update URLs, MV3 service-worker + MV2 background-page backing, content scripts + isolated worlds + `scripting`/`tabs.executeScript`, messaging, storage (local/sync/session/managed), tabs/windows, `webRequest` blocking + `declarativeNetRequest`, `action`/`browserAction` + popups, options pages, contextMenus, commands, i18n, notifications, omnibox, history, bookmarks, downloads, cookies, idle, sessions, offscreen, userScripts, nativeMessaging, identity loopback, management, privacy, devtools panels, debugger, alarms, webNavigation, permissions, webAccessibleResources | 5–7 mo | API conformance tests per namespace; extension host fuzzing (malformed CRX/manifests/messages) |
| X2 | **Compatibility harness & hardening** — pinned corpus of ~200 popular Chrome extensions + ~100 Firefox extensions, automated install/load/smoke-scenario runs, failure triage, published `docs/EXTENSIONS.md` list | 2–3 mo | measured compatibility rate published and rising; no crashes from extension input |
| X3 | **PDF reader** — lexer/parser, xref + object streams, filters (Flate, LZW, ASCII85/Hex, RunLength, DCT/JPX via image codecs), Standard/V2 encryption incl. AES, Type1/TrueType/CFF/CID fonts via `canvas/`, images, shadings, annotations, AcroForm fill, tagged-PDF text extraction, outline, links; viewer UI (continuous scroll, zoom, search, text layer, reader mode) | 4–6 mo | pdf.js corpus subset renders golden pages; text extraction F1 tracked; encrypted and form PDFs work |
| X4 | **PDF writer + print layout** — paged media (`@page` size/margin, named pages), page breaks (`break-before/after/inside`, orphans/widows), headers/footers via margin boxes, font subsetting + embedding, images, links, tagged structure; print preview, "Save as PDF", print to `lp`/CUPS | 2–3 mo | printing a complex article produces a correct multi-page PDF; `window.print()` flows work on real sites |
| X5 | **Devtools II** — debugger attach to workers/extension service workers, network WS/SSE frames, heap snapshot + diff, performance traces, layout/paint counters, animation inspector, extension devtools panels/pages | 1–2 mo | debugging a service-worker-driven site end to end in the TUI |
| X6 | **v0.11 release** | 1–2 wks | PARITY.md rows updated |

### Phase 12 — native Windows → v0.12 (≈ 8–12 months)
| # | Milestone | Est. | Done when |
|---|-----------|------|-----------|
| Y1 | **`platform/win32`** — ConPTY + Win32 console (VT input/output, resize, kitty keyboard off, mouse), IOCP reactor replacing `poll`, handle-based process launch/pipe IPC, memfd → shared memory sections, paths/clocks/encoding, MSVC/clang-cl build | 2–3 mo | `btui --version`, `--dump`, rendering and tabs work on Windows Terminal |
| Y2 | **Windows sandbox & process model** — AppContainer + restricted token + job objects, win32k lockdown, broker via ALPC/named pipes, crash reporter, single instance | 2–3 mo | sandbox escape test suite; renderer cannot open files/sockets |
| Y3 | **Windows devices & media** — WASAPI audio, Media Foundation device enumeration + codec backend, WinUSB, WinRT BLE, HID, serial, TPM/Windows Hello platform authenticator, DXGI screen capture, print spooler, toast notifications | 2–3 mo | per-API tests pass on Windows CI; video call + WebAuthn + printing work |
| Y4 | **Packaging & CI** — MSI/MSIX, Windows CI runner, POSIX-ism audit across shared code, docs | 1–2 mo | fresh Windows machine builds and runs from README |
| Y5 | **v0.12 release** | 1–2 wks | PARITY.md platform rows updated |

### Phase 13 — sync, polish, accessibility → v0.13 (≈ 4–6 months)
Self-hosted E2EE sync (bookmarks, history, passwords, settings, extension list),
full session restore/crash recovery across restarts, tab groups/tab search, certificate
viewer, autofill manager polish, keymap editor UI, accessibility audit, performance
pass on parse/restyle/layout/paint hot paths, packaging (deb/rpm/tarball/Homebrew/MSI,
man page), documentation pass.
- **Done when:** every row of the parity matrix is implemented and the external-boundary
  list is final.

### Phase 14 — v1.0 (≈ 2–3 months + buffer)
Parity audit against §1 row by row → `docs/PARITY.md` signed off, external security
review of IPC/sandbox/parsers/codecs, long fuzzing campaign, test262/WPT/WebGL/WebGPU/
wasm pass reports published, README rewritten around the supported standard set, tag v1.0.

### Phase 15 — post-v1.0 (horizon)
Baseline JIT (if benchmarks demand), Temporal, subgrid, performance parity work,
Indic shaping completion, codec additions, further extension-compatibility coverage.


## 14. Risks & open decisions

### 14.1 Scope and schedule (the dominant risk)
This is now a browser engine plus a software GPU stack, media codec stack, real-time
communications stack, PDF engine, extension-compatibility host and a Windows port:
browser-engine scale and beyond (roughly 7–11 solo years by the estimates in 1.1).
Mitigation: the release ladder (every tag is useful), the parity matrix as a fixed
definition of done, a strict "implemented or externally supplied — nothing silently
dropped" rule, and seams that let contributors own independent modules (CSS, JS
built-ins, Web APIs, codecs, GPU rasterizers, device clients, PDF, shell, devtools,
platform backends). Realistic success requires sustained funded team work; the plan is
written so a team can follow it, and so can a solo developer over a long horizon.

### 14.2 Security architecture
A hand-written browser with a hand-written sandbox and IPC is a security-critical
system. Mitigation: the process split and seccomp sandbox land before network/content
complexity grows (v0.6), single-writer IPC schemas with bounds-checked decoders,
fuzzing of every IPC message and parser, renderer never holds cookies/sockets/files,
threat model documented, external review before v1.0. v0.1–v0.5 are explicitly
single-process, single-origin — like a local tool — and says so in the README.

### 14.3 GC and memory correctness
Non-moving mark-sweep with shapes; precise stack maps from the compiler (needed for
debugging and a later baseline compiler); handle scopes for built-ins; one traced
DOM↔JS side table; GC stress mode in all tests; ASan/UBSan CI; ephemeron tests;
heap-flat navigation. Fallback if collector bugs appear: collect only at task
boundaries (simpler roots, bounded pause) before any fancier GC.

### 14.4 JS conformance & performance
test262 is ~50k tests; we target the ES2024 manifest completely (exclusions are only
Temporal/ShadowRealm/tail calls, which are not in ES2024). Performance: threaded
dispatch + inline caches + int32 fast paths; typical site scripts run fine, heavy
framework SPAs will be slow compared with JIT engines — documented; baseline compiler
deferred to v1.x and never required for correctness or security.

### 14.5 HTML/CSS fidelity
Full WHATWG tree construction + csswg tests are the only way to converge; the plan
uses html5lib-tests, WPT subsets and css-parsing tests through an own runner and
publishes pass rates. Visual effects that a cell grid cannot show are mapped by the
§7.6 table and are the project's explicit fidelity boundary.

### 14.6 Terminal graphics reality
The platform is complete (canvas, WebGL/WebGPU, video, PDF all produce correct frames);
the display path is where the variance lives: sixel/kitty/iTerm2 support varies by
terminal and multiplexer, half-block is the universal fallback at 2 px per cell, and
large pixel layers must be redrawn incrementally while scrolling. Frame rate and
effective resolution are therefore terminal-bound (a few fps for large WebGL scenes over
a slow SSH link, smooth for normal use). This is an output-fidelity limit, not a
missing feature, and every surface has a text-mode fallback (alt text, reader mode, PDF
text outline, captions).

### 14.7 Image/media codecs, patents, DRM
Own decoders are CVE-prone: fuzz every decoder, enforce dimension/size/allocation caps
before decode (decompression bombs, huge dimensions), decode in a utility process.
Open codecs (PNG, GIF, WebP, JPEG, AV1, VP8/VP9, Opus, Vorbis, FLAC) are written in
this repo. H.264/AAC/HEVC/MP3 are technically implementable from scratch but
patent-encumbered, so the default path is an optional, user-supplied system codec
backend (GStreamer/FFmpeg/Media Foundation; pluggable, never a build dependency).
DRM: the EME API, ClearKey CDM and the CDM plug-in ABI are ours; the commercial CDM
binary (Widevine/PlayReady/FairPlay) is proprietary, must be licensed from its owner,
and is loaded, never written or shipped here. Everything else — including AV1, which
most DRM-free streaming sites use — plays without any external component.

### 14.8 Network stack size
HTTP/2, QUIC/HTTP/3 are large, testable specs: h2/h3 test servers in-repo, loss/reorder
simulation, fuzzed frame decoders. If HTTP/3 slips it does not block other rows:
HTTP/2 covers the web; HTTP/3 is marked in PARITY.md until done.

### 14.9 OpenSSL and QUIC (decision needed)
Local OpenSSL is 3.0.13; QUIC APIs only exist in OpenSSL ≥ 3.5. Options: (a) require
OpenSSL ≥ 3.5 by the time v0.9 lands, (b) write the TLS 1.3 handshake layer for QUIC
ourselves on top of libcrypto primitives, (c) ship HTTP/2-only and defer HTTP/3.
Recommendation: (a) with (c) as the schedule fallback; decide before H2.

### 14.10b Platform portability
Native Windows (ConPTY, IOCP, AppContainer, WASAPI, WinUSB, WinRT BLE, TPM/Windows
Hello, DXGI, spooler) and macOS are full platform backends, not `#ifdef` sprinkles.
Mitigation: one `platform/` interface over reactor, terminal, process, sandbox,
devices, audio, print; CI builds and integration tests on all three systems from
v0.12 on; no POSIX calls outside `platform/linux`; the sandbox and IPC test suites run
on every platform.

### 14.10 Extensions compatibility & devtools
The target is unmodified WebExtensions running on a `chrome.*`/`browser.*` API host,
covered by an automated corpus harness and a published per-extension compatibility
list (X2). The risk is long-tail APIs: extensions touching exotic corners (Chrome
internal pages, profile/enterprise APIs, `chrome.gpuBenchmarking`) get named
"unsupported API" diagnostics rather than silent breakage, and compatibility grows by
measured need. Native-messaging hosts are external binaries the user installs — as in
real browsers. Devtools need VM debug hooks designed in from J2 (source positions, pc
maps) so Q5/X5 are integration, not surgery.

### 14.11 Unicode, encodings, Intl data
Everything is generated + committed: Unicode tables, legacy encodings (CJK decoders
are their own project-sized chunk — v0.6), CLDR subset for Intl, time-zone rules.
Own bidi + line breaking come from UCD data tables. Tests come from the upstream data
files' own test vectors.

### 14.12 Open decisions (answer before the relevant phase)
1. **Language**: C++20 (recommended) or pure C17?
2. **Platform order**: Linux first, native Windows at v0.12, macOS at v0.9 — confirm
   (nothing is out of scope; only the order is a choice).
3. **Time commitment**: this plan is ≈ 7–11 solo years; is that accepted, or should the
   parity target be narrowed to a smaller "modern-web-compatible" subset? (The plan
   supports stopping at any tag — v0.2, v0.3, v0.5 are all sensible endpoints.)
4. **JS**: ES2024 complete target including `eval`/`new Function` (CSP-gated) —
   confirm; Temporal/ShadowRealm as post-v1.0 tier 2.
5. **Extensions**: unmodified Chrome/Firefox WebExtensions via the compat host (v0.11),
   with compatibility measured by a corpus harness — confirm.
6. **Sync**: self-hosted E2EE only, no hosted service — confirm.
7. **Password vault**: own Argon2id vs OpenSSL scrypt/PBKDF2 — recommendation:
   Argon2id implemented in-repo if time allows, scrypt first.
8. **Tracking-protection lists**: which default lists are shipped (license review).
9. **OpenSSL ≥ 3.5 for QUIC** (14.9).
10. **DRM**: EME API + ClearKey + CDM plug-in ABI are in-repo; licensed CDMs
    (Widevine/PlayReady) are supplied by the user at runtime, never written or shipped
    here — confirm this is the intended reading of "DRM support".
11. **Patented codecs**: open codecs in-repo; H.264/AAC/HEVC/MP3 via optional
    user-supplied system backend — confirm.
12. **Name/binary**: `btui`.

## 15. Repository layout

```
btui/
├── CMakeLists.txt
├── README.md
├── PLAN.md                  ← this file
├── docs/PARITY.md           ← living feature-parity matrix (definition of done)
├── docs/THREAT_MODEL.md
├── docs/SECURITY.md
├── src/
│   ├── main.cpp / version.hpp / log.{hpp,cpp}
│   ├── reactor/             # poll/epoll loop, fd registry, timers, job queues, budgets
│   ├── term/                # termios guard, kitty keyboard, key decoding, mouse, OSC 52, resize
│   ├── gfx/                 # kitty/sixel/iTerm2/half-block, image layers, quantization
│   ├── render/              # cell grid, diff, SGR
│   ├── net/                 # url, idna, dns, doh, http1, http2, http3, quic, ws, sse, cache, cookies, hsts, proxy, pac, auth, download
│   ├── html/                # encoding, entities, tokenizer, tree builder, fragment, xml, serialize
│   ├── dom/                 # nodes, events, ranges, traversal, shadow, custom elements, mutation
│   ├── css/                 # tokenizer, parser, at-rules, selectors, cascade, properties, values, media, container, animations, cssom
│   ├── layout/              # box tree, block, inline, table, flex, grid, multicol, floats, position, bidi, linebreak, paint
│   ├── page/                # Page, Cell, ImageLayer, overlays, hit-testing
│   ├── js/                  # value, heap, gc, lexer, parser, ast, bytecode, vm, regexp, intl, modules, wasm/ (decoder, validator, interp)
│   │   └── builtins/  web/  # ES built-ins; DOM/CSSOM/Web API bindings
│   ├── platform/            # interfaces: reactor, terminal, process, sandbox, paths, audio, devices, print
│   │   ├── linux/           # epoll, termios, seccomp+namespaces, ALSA/PipeWire, V4L2, HID/USB, BlueZ D-Bus, GeoClue2, logind, TPM, X11/portal, lp/CUPS
│   │   ├── win32/           # IOCP, ConPTY, AppContainer+job objects, WASAPI, WinUSB, WinRT BLE, TBS/Windows Hello, DXGI, spooler
│   │   └── macos/           # kqueue, Terminal/iTerm2, CoreAudio, AVFoundation, IOKit, CoreBluetooth, Secure Enclave, ScreenCaptureKit, CUPS
│   ├── codecs/              # png, jpeg, gif, webp, bmp, ico, avif (AV1); containers mp4/webm/ogg/wav/flac/mp3/ts; flac, opus, vorbis, pcm, vp8, vp9, av1; optional codec plug-in backend
│   ├── canvas/              # 2D rasterizer, font stack (TrueType/OpenType parser, rasterizer, shaper, subsetter)
│   ├── gpu/                 # WebGL 1/2 + WebGPU: GLSL ES / WGSL compilers, shader VM, software rasterizer, compute scheduler
│   ├── media/               # HTMLMediaElement engine, audio sink, A/V sync, MSE, Web Audio graph, WebCodecs, capture graphs
│   ├── rtc/                 # ICE/STUN/TURN, SRTP/SRTCP, SCTP data channels, PeerConnection, jitter buffer, simulcast
│   ├── devices/             # bluetooth, usb, serial, hid, midi, geolocation, sensors, battery, idle/wakelock, notifications, speech
│   ├── auth/                # password vault, Payment Request + Payment Handler, WebAuthn (CTAP2, CBOR/COSE, TPM/platform authenticator, passkeys)
│   ├── pdf/                 # PDF reader, PDF writer, paged print layout engine, print backends
│   ├── shell/               # tabs, history, bookmarks, downloads, find, zoom, reader, private, passwords, autofill, search, sync, PDF viewer, print preview
│   ├── ext/                 # host: manifest, API namespaces, content scripts, storage, permissions, service-worker backing
│   │   └── compat/          # CRX3/XPI unpack + signature verify, chrome.*/browser.* shims, store update URLs, corpus harness runner
│   ├── devtools/            # inspector, console, debugger, network (h2/h3/ws/sse), storage, performance, heap, animation
│   ├── ipc/  process/       # framing, shm frames, schema codegen, launcher, sandbox (seccomp / AppContainer), broker, crash reporter
│   ├── session/             # profile, config, site data, permissions, cookies index, sync (E2EE), session restore
│   ├── input/  ui/  app/    # keymap/modes, screens/overlays/internal pages (PDF viewer, payment sheet, WebAuthn prompts, print preview), state machine, loader, settle
├── tools/                   # gen_entities, gen_unicode, gen_encodings, gen_cldr, gen_tz, gen_hsts, gen_psl, gen_ca; approx/ (conformance corpora fetchers)
└── tests/
    ├── harness.hpp, http_server.hpp (h1/h2/h3/ws/wss + STUN/TURN test servers)
    ├── fixtures/            # html/, css/, js/, dom/, gfx/ (golden images), pdf/, media/, rtc/, extensions/
    ├── test_*.cpp           # unit + golden snapshots
    ├── test262/  wpt/       # pinned checkouts + manifests + runners (gitignored, fetched by scripts)
    ├── wasm/  html5lib/     # spec-test runners
    ├── webgl/  webgpu_cts/  # conformance suites + own runners (fetched)
    ├── media/               # codec conformance vectors + golden PCM/frame hashes
    ├── rtc/                 # interop tests vs reference peer, loss/reorder simulation
    ├── extensions/          # pinned extension corpus + smoke scenarios -> docs/EXTENSIONS.md
    ├── pdf/                 # pdf.js corpus subset + golden page renders + text-extraction F1
    ├── integration/         # process/sandbox/security/local-server tests (Linux, Windows, macOS CI)
    ├── bench/               # perf smoke (JS, layout, parse, frame, shader)
    └── fuzz/                # html, css, js, regexp, json, url, ipc, image+media codecs, wasm, pdf, ext (CRX/XPI/manifests), shaders
```

Platform code lives only under `src/platform/<os>/`; everything else includes
`platform/platform.hpp` and never calls POSIX/Win32 APIs directly.

## 16. Testing strategy

- **Unit** across every module: URL/IDNA, encodings, entities, whitespace/wrap, color,
  selectors/specificity/cascade, value parsing, compat conversions, number formatting,
  UTF-16 ops, regexp, structured clone, CBOR/COSE, PDF object/xref parsing.
- **Golden snapshots**: HTML/CSS → cell `Page` at 40/80/120 cols; full UI frames at
  80×24; canvas/SVG/image golden pixel hashes; PDF page renders; PCM output hashes for
  Web Audio; vertex/framebuffer hashes for WebGL/WebGPU test scenes.
- **Spec suites via own runners** (pass rates published in `docs/PARITY.md` and CI, never
  silently skipped): test262 (ES2024 manifest + Intl), html5lib-tests (tree construction),
  WPT subsets (DOM, HTML, CSS, encoding, URL, fetch, streams, workers, storage, custom
  elements, WebRTC, WebAuthn, payments, devices where testable), wasm spec tests, WebGL
  conformance suite subset, WebGPU CTS subset, PDF corpus subset (pdf.js test set) with
  text-extraction F1, media codec conformance vectors, extension corpus harness
  (`docs/EXTENSIONS.md`).
- **Integration**: in-repo servers for HTTP/1.1, h2, h3, WebSocket/SSE, WebTransport,
  CORS, CSP, cookies, proxies, downloads/resume, SW offline; STUN/TURN + loss/reorder
  simulation for WebRTC; mock/virtual devices (BlueZ test peripheral, USB gadget, PTY
  serial, uhid, GeoClue mock, V4L2 loopback, virtual TPM) for device APIs and WebAuthn;
  process/sandbox tests (renderer kill, seccomp violations, IPC fuzzing) on Linux; CI
  builds and runs the same suites on Windows (v0.12) and macOS (v0.9).
- **Fuzzing**: every parser, codec, PDF objects, CRX/XPI/manifest parser, shader
  compiler, IPC decoder under ASan/UBSan with seed corpora; OSS-Fuzz-style continuous
  runs where available. Decoders run in utility processes so fuzz crashes are contained.
- **GC & leaks**: stress mode in the whole suite; heap-flat navigation tests; worker
  termination tests; ASan leak checks on shutdown paths.
- **Performance**: bench scripts (JS ops, parse, restyle, layout, frame, shader fill) with
  regression thresholds; `--stats` prints settle timings.
- **Manual**: `MANUAL_TESTS.md` real-site matrix per release (top sites by category),
  terminal matrix for gfx (kitty, foot, wezterm, alacritty, xterm, tmux, screen, ssh),
  A/V+DRM checks with a user-supplied CDM/codec backend, printing on a real printer.

## 17. Immediate next steps
1. Read §1.1 and answer §14.12 — especially decision 3 (accept the multi-year
   commitment, or set an earlier release as the planned stopping point).
2. M1–M3 are done: terminal layer and chrome; the HTTP/1.1 client (own URL
   parser, TCP/TLS with system trust and hostname/IP verification, redirects,
   chunked, gzip/deflate, timeouts and size caps, error taxonomy,
   `--dump`/`--timeout`); and the HTML pipeline (charset sniffing + legacy
   decoders, entities, WHATWG tokenizer, full WHATWG tree builder passing the
   official html5lib tree-construction suite at 1792/1792 tests and 3549/3549
   runs, visible-text extraction with structure, own XML parser and
   text-symbol SVG renderer for standalone and inline SVG). `--dump` and the
   `--dump` output now shows visible text and SVG art, and the tab bar uses
   `<title>`. M4 and M5 are done on top of that: own CSS subset (`src/html/style`),
   cell-grid layout engine (`src/html/layout`), styled/aligned page view, clickable
   links with relative URL resolution, and interactive form controls with keyboard
   and mouse editing, reset, GET query submission and urlencoded POST bodies
   (early M7). Next: M6 (find, config, themes persistence) and the rest of M7
   (cookie jar, multipart forms), then the Phase 2 CSS engine core.
3. Keep `docs/PARITY.md` (already created from the §1 table, rewritten for this target)
   updated in every release commit.
