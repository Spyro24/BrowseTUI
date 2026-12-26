# BTUI handoff

## Project
- **btui** — a terminal web browser written from scratch in C++20.
- Workspace: `/home/spyro/Schreibtisch/BTUI`, branch `main`, local-only git repo (no remote, never push).
- Commits are authored as **Spyro24**:
  `git -c user.name=Spyro24 -c user.email=spyro24@localhost commit -m "..."`
- Plan: `PLAN.md` (target: full browser parity, milestone-based). Living feature matrix: `docs/PARITY.md` — **update it in the same commit whenever a row changes**.
- `uploads/` contains untracked user screenshots — **never commit it**.

## Current state
- HEAD: `c644873 Size images at their real pixel size with character calibration settings (8x18 px cells)`
- Working tree is clean except untracked `uploads/`.
- Recent commits:
  - `c644873` real-size images + Settings character width/height calibration (1..64 px, default 8×18 px cells).
  - `f899ba7` coloured character art (luminance ramp `@%#*+=-:. `) instead of half-block cells.
  - `994e959` GIF decoder (first frame) + background fetching of remote HTML `<img>` PNG/GIF.
  - `38fc289` PNG decoder, braille `--dump`, inline data-URI images.
  - `4a602e9` HTML 1.0/2.0 element parity work.

## Rules / conventions
- C++20, no exceptions across modules (use `Result<T>` or bool + out-param). Own terminal layer, own decoders, own parsers. External deps: OS + OpenSSL + zlib only.
- Strict warnings: `-Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion`. Keep ASan/UBSan clean.
- Sanitize page text; never pass raw HTML/CSS/JS bytes to the terminal as escapes.
- `--dump` / `extract_text` output format must stay stable; `src/html/text.cpp` untouched. `--dump` prints standalone images as braille art (tests in `tests/html_smoke.py` expect `\u2803\u2803` for 4x2 GIF and `\u281b\u281b` for 4x2 PNG).
- User feedback style: they want real browser behaviour (specs), not fixed caps/approximations where avoidable. Keep final replies terse and mention tests run.

## Build & test
- Normal + unit tests: `tools/build.sh --test` (6 ctest suites: `unit_url`, `unit_html`, `html5lib`, `tui_smoke`, `http_smoke`, `html_smoke`; ~75 s).
- ASan/UBSan: `tools/build.sh --asan --test` (~95 s). Full normal+ASan ~210 s; run in background.
- Fast build (binary only, no tests): `tools/build.sh --fast` → `build-fast/btui`; normal binary at `build/btui`; unit test binary `build/btui_html_test`.
- Rebuild unit test after edits: `cmake --build build -j`.
- `tests/tui_smoke.py` takes ~68 s and needs a live local HTTP test server; run standalone with `python3 tests/tui_smoke.py ./build/btui`.
- `python3 tests/html_smoke.py ./build/btui` is quick (~1 s).

## Current CSS engine (before the "full CSS support" work)
Files:
- `src/html/style.hpp` / `src/html/style.cpp` (977 lines total). Public API used by layout and tests:
  - `Display`, `TextAlign`, `ComputedStyle`, `StylePatch`, `parse_declarations`, `patch_empty`, `parse_css_color`, `rgb_to_xterm`.
  - `StyleRule`, `StyleSheet` (`add_css`, `apply(const Node&, ComputedStyle&)`, `rule_count`, `empty`), `collect_style_sheets(doc, sheet)`, `ua_style(el, parent)`, `root_style()`.
- Selector parser: only tag, `*`, `.class`, `#id`, `[attr]`, `[attr="v"]`, `[attr~="v"]`; combinators descendant and `>`; comma lists. Pseudo-classes/pseudo-elements, `+`, `~`, other attr operators and flags are rejected (whole selector ignored).
- `StyleSheet::add_css`: strips comments, skips **all** at-rules (`@media`, `@import`, `@layer`, `@supports`, `@keyframes` etc.), splits selector prelude and declaration body, parses declarations into one `StylePatch`. No nesting, no custom properties, no `!important` priority (marker dropped), no CSS-wide keywords.
- `StyleSheet::apply`: collects matching rules, sorts by specificity then source order, calls `StylePatch::apply_to`. No importance, no inheritance keywords, no custom properties/vars, no layers, no dynamic state.
- `parse_css_color`: #rgb/#rrggbb, comma rgb()/rgba(), ~75 named colours, transparent. Missing #rgba/#rrggbbaa, hsl()/hsla()/hwb()/lab()/lch()/oklab()/oklch()/color(), full 148 named colours, currentColor/light-dark().
- `length_cells`: px/em/rem/ch/pt, no %, calc/min/max/clamp/vw/vh, no fr; horizontal 1 cell = 8 px, vertical 1 line = 16 px hard-coded; clamps 0..60.
- `parse_declarations` supports: display (maps flex/grid/flow-root to block, inline-flex/grid to inline-block), visibility, color, background-color, background (only colour token), font-weight, font-style, text-decoration(-line), text-align, white-space, margin/padding-left, margin/padding shorthand for left + top/bottom blank lines, text-indent, margin-top/bottom, list-style(-type) none/disc/... list-none.
  - Not supported yet: width/height/min/max, margin-right, padding top/bottom/right, borders, box-sizing, position/inset/z-index, float/clear, flex properties, grid properties, gap, font-size/font-family/font shorthand/line-height/letter-spacing/word-spacing/text-transform/text-overflow/word-break/overflow-wrap, background images, outline, opacity, content/counters, logical properties, custom properties/var().
- `ComputedStyle` fields: display, visible, bold, italic, underline, fg, bg, align, pre_space, pre_line, nowrap, indent, text_indent, margin_before, margin_after, link, list_none.
- `ua_style`: inherits parent then resets non-inherited fields; UA display defaults for block/inline/table/list/controls; bold/italic/underline defaults; `align` attribute hint; mark colours; pre; links; default margins; blockquote/dd indent.
- `collect_style_sheets`: walks document for `<style>` elements (skips media not containing screen/all), concatenates text children; does **not** fetch `<link rel=stylesheet>` or `@import`; no external CSS loader exists in `src/app/loader.cpp`.

Layout integration (`src/html/layout.cpp`, `src/html/layout.hpp`):
- `Engine::run()` calls `collect_style_sheets(doc_, sheet_)`, then `walk_node`.
- `Engine::compute_style(el, parent)`: `ua_style(el, parent)` → `sheet_.apply(el, st)` → inline `style=""` via `parse_declarations` + `apply_to`.
- `run_style(st)` builds `term::Style` (bold/underline/fg/bg; link colour 75 if no fg).
- Layout is cell-grid block/inline: `Flow {base, avail, align, first_indent}`, `child_flow` applies `st.indent` and `text_indent`, `add_text` handles pre/pre-line/collapse whitespace, `flush()` wraps words/atoms into `PageLine`/`PageRun` with alignment, `layout_subtree` lays out children to a sink. Lists, tables (auto/aligned columns), forms/controls, images, inline SVG, hr, links are implemented.
- `layout_document(doc, state, base_url, width, images = nullptr, ImageCellPixels cell_pixels = {}, int viewport_height = 0?)` — current signature has `images` and `cell_pixels` (default 8×18 px). Height is not passed yet, so @media height queries need adding a viewport height or assuming 24 rows × cell_h.
- Image rendering uses `image::render_ascii` with `ArtSpec {max_cols, max_rows, cell_w, cell_h, disp_w, disp_h}` at real pixel size; HTML `<img width/height>` parsed by `px_dim_attr` in layout.cpp (CSS px, cap 100000).

## Active request: "now add full CSS support"
No code has been written for this request yet. Only investigation was done. Full CSS 2024 is a very large target (PLAN §7 says v0.2 core → v0.5 full); deliver it in tested milestones rather than claiming literal completeness.

Proposed next steps / architecture:
1. **Rewrite CSS selector + cascade core** (keep public API compatibility):
   - Extend/replace `StyleRule` internals with a real selector AST: attribute operators `= ~= |= ^= $= *=` + `i/s` flags; combinators ` `, `>`, `+`, `~`; pseudo-classes `:root, :empty, :first/last/only-child, :first/last/only-of-type, :nth-child(An+B [of S]), :nth-last-child, :nth-of-type, :nth-last-of-type, :not(), :is(), :where(), :has(), :link/:any-link/:visited, :checked, :disabled/:enabled, :required/:optional, :read-only/:read-write, :placeholder-shown, :lang(), :dir()`; pseudo-elements parsed and ignored (or later `::before/::after`).
   - Specificity with `:where()` = 0, `:is/:not/:has` = max argument specificity; `+`/`~` combinators.
   - `!important` cascade (normal then important; inline style priority), CSS-wide keywords `inherit/initial/unset/revert` (need parent style pointer or store parent values), `all` shorthand.
   - Custom properties `--x` stored raw and inherited; `var(--x, fallback)` substitution with cycle detection. Suggested: add `std::map<std::string,std::string> custom_props` to `ComputedStyle` (copied by `ua_style`), keep `parse_declarations` compatible (tests expect `--custom` to be ignored there), add a cascade/apply method that processes raw declarations.
   - Keep `StyleSheet::apply(el, st)` working for existing unit tests; add an overload/method for inline + parent cascade if needed.
2. **At-rules & media**:
   - Parse `@media` conditionals (width/height/min/max in px from viewport cols×cell_w / rows×cell_h, orientation, prefers-color-scheme/reduced-motion/contrast stubs, `not/and/or`), `@supports` (basic property/selector tests), `@layer` ordering, `@import`/external `<link rel=stylesheet>` via loader with cycle/depth guards (`PLAN.md` §7.2; requires passing viewport/media context into `collect_style_sheets`).
   - Ignore/handle `@charset`, `@keyframes`, `@font-face`, `@page`, `@namespace` gracefully. CSS nesting (`&`) as follow-up.
3. **Properties/values**:
   - Full colours: 148 named, #rgba/#rrggbbaa, rgb/hsl/hwb space+slash syntax, lab/lch/oklab/oklch/color(srgb), currentColor/light-dark().
   - Lengths: %, calc(), min/max/clamp, vw/vh, fr; avoid clamping all to 60 for layout props.
   - Typography mapping per PLAN §7.4: font-size → bold/uppercase emphasis, font shorthand, line-height blank lines, text-transform, text-decoration, letter/word-spacing, list-style types.
   - Box/layout properties the engine can honour: margin/padding all sides, width/height/min/max, border (box-drawing), background-color full box fill, box-sizing, float/clear, position/relative offsets, flex/grid, overflow, z-index, etc. (large layout work — stage it).
4. **Tests/docs**:
   - Add unit tests in `tests/unit_html.cpp` (`test_css_colors`, `test_css_declarations`, `test_css_selectors`, `test_layout_styles` around lines 2380–2600) and TUI smoke tests in `tests/tui_smoke.py` for visible CSS behaviour.
   - Existing tests to preserve: `parse_declarations("--custom: 3; ...")` ignores custom prop there; `a:hover { color: green; } p::before { content: 'x'; }` must not break/apply incorrectly in `test_css_selectors`; `collect_style_sheets` skips `media="print"` stylesheet (two sheets collected for red + screen bold).
   - Update `docs/PARITY.md` CSS row (and README feature text) in the same commit.

## Important gotchas
- When using JS/Python patch scripts, use `String.raw` (plain template literal converted `\n` into real newlines and broke scripts before).
- `tools/shell` runs in `/home/spyro/Schreibtisch/BTUI`; long commands use `background: true` and wait via kill -0 loop or background-result.
- Browser Settings menu has 7 items now: 0 Search engine, 1 Theme, 2 Character width, 3 Character height, 4 Set home, 5 About btui, 6 Close (see `src/app/browser.cpp` `menu_cycle/menu_activate/on_menu_key` and `tests/tui_smoke.py` menu tests).
- `tests/tui_smoke.py` image session calibrates cells to 1×2 px via the settings menu to keep pixel-level glyph assertions; default 8×18 checks are earlier in that session.
- `docs/PARITY.md` must be updated with every feature row change; commit excludes `uploads/`.
