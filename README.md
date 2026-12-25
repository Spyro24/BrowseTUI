# btui

A terminal web browser written from scratch in C++20. Only the OS, OpenSSL and
zlib are used as external code; the terminal layer, input decoding, renderer and
browser engine are own code.

**Status: M1 — terminal layer + browser chrome + page view groundwork.** The tab
bar, toolbar (back / forward / reload), address + search bar, settings menu, a
keyboard/mouse-driven page cursor with text selection and clipboard copy,
wheel scrolling, and a page input-capture model (Shift+Esc releases it) all
work. Page fetching and real page rendering are not there yet: every page
shows placeholder or internal content. Target and roadmap: [PLAN.md](PLAN.md)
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

## Keys

| Key | Action |
|-----|--------|
| `Ctrl-L`, `g`, `:` | Focus the address bar (the current URL is selected) |
| `Enter` / `Esc` | Navigate / cancel editing; in the page `Esc` clears the selection |
| `Alt-←`, `H` / `Alt-→`, `L` | Back / forward |
| `r`, `Ctrl-R` | Reload |
| `t`, `Ctrl-T` | New tab |
| `x`, `Ctrl-W` | Close tab (closing the last tab quits) |
| `T` | Reopen the last closed tab |
| `1`–`9`, `Alt-1`–`Alt-9`, `Ctrl-PgUp`/`PgDn` | Switch tab |
| `?`, `F1` | Settings menu (search engine, theme, home page, about, close) |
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
ctest --test-dir build --output-on-failure
# or directly, optionally against another build:
python3 tests/tui_smoke.py ./build/btui
BTUI_BIN=./build-asan/btui python3 tests/tui_smoke.py
```

`tests/tui_smoke.py` drives the real binary on a pseudo-terminal, parses its
ANSI output into a cell grid with text, reverse-video and background
attributes, and checks the rendered screen: chrome, keys, mouse, cursor,
selection/copy, wheel scrolling, lock badge and Shift+Esc, resize, themes,
signals and terminal restore.
