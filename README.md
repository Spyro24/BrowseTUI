# btui

A terminal web browser written from scratch in C++20. Only the OS, OpenSSL and
zlib are used as external code; the terminal layer, input decoding, renderer and
browser engine are own code.

**Status: M1 — terminal layer + browser chrome.** The tab bar, toolbar
(back / forward / reload), address + search bar and settings menu work with
keyboard and mouse. Page fetching and rendering are not there yet: every page
shows a placeholder. The target and roadmap are in [PLAN.md](PLAN.md) and
[docs/PARITY.md](docs/PARITY.md).

## Build and run

Requires a C++20 compiler (g++ 13 / clang 16 or newer), CMake 3.20+, Ninja,
OpenSSL 3 and zlib.

```sh
cmake -S . -B build -G Ninja
cmake --build build
./build/btui              # starts on btui://newtab
./build/btui example.com  # starts on a URL or search query
```

A sanitizer build (ASan + UBSan) is available with `-DBTUI_SANITIZE=ON`.

## Keys

| Key | Action |
|-----|--------|
| `Ctrl-L`, `g`, `:` | Focus the address bar (the current URL is selected) |
| `Enter` / `Esc` | Navigate / cancel editing |
| `Alt-←`, `H` / `Alt-→`, `L` | Back / forward |
| `r`, `Ctrl-R` | Reload |
| `t`, `Ctrl-T` | New tab |
| `x`, `Ctrl-W` | Close tab (closing the last tab quits) |
| `T` | Reopen the last closed tab |
| `1`–`9`, `Alt-1`–`Alt-9`, `Ctrl-PgUp`/`PgDn` | Switch tab |
| `?`, `F1` | Settings menu (search engine, theme, home page, about, close) |
| `q`, `Ctrl-Q`, `Ctrl-C` | Quit |

In the settings menu: `↑`/`↓` or `j`/`k` move, `←`/`→` or `h`/`l` change
values, `Enter` selects, `Esc` closes.

Mouse: click tabs and their `×`, the `+` button, `←` `→` `⟳`, the address
field, the gear and any menu row; click the page to leave the address bar.

The address bar accepts `btui://newtab` and `btui://about`, `scheme://` URLs,
hosts with a dot (https is added), `localhost` / `127.0.0.1` (http is added),
and anything else becomes a web search with the selected engine.

`NO_COLOR=1` starts in the mono theme. Three themes exist: Default, High
contrast, Mono. Settings are kept in memory only until M6 adds the config file.

## Tests

```sh
ctest --test-dir build --output-on-failure
# or directly, optionally against another build:
python3 tests/tui_smoke.py ./build/btui
BTUI_BIN=./build-asan/btui python3 tests/tui_smoke.py
```

`tests/tui_smoke.py` drives the real binary on a pseudo-terminal, parses its
ANSI output into a cell grid and checks the rendered screen, keys, mouse,
resize, theme switching, signal handling and terminal restore.
