// Focused layout/painting regression tests (clip-path path(), outlines,
// flex baselines, collapsed table borders, text-wrap scoring, replaced sizes
// and inline SVG object-fit). Built as btui_css_layout_test, run via CTest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "html/font_metrics.hpp"
#include "html/layout.hpp"
#include "html/page.hpp"
#include "html/parser.hpp"
#include "html/style.hpp"
#include "html/style_internal.hpp"
#include "term/screen.hpp"

using namespace btui::html;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                          \
  do {                                                                       \
    ++g_checks;                                                              \
    if (!(cond)) {                                                           \
      ++g_failures;                                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                        \
  } while (0)

std::string visible(std::string_view s) {
  std::string out;
  for (char c : s) {
    if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out.push_back(c);
  }
  return out;
}

void expect_str_impl(std::string_view got, std::string_view want, const char* what, int line) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n  got:  [%s]\n  want: [%s]\n", __FILE__, line, what,
                 visible(got).c_str(), visible(want).c_str());
  }
}

#define EXPECT_STR(got, want) expect_str_impl((got), (want), #got, __LINE__)

RenderedPage layout_css(const std::string& html, int width, int rows = 24,
                        ImageCellPixels cells = {}) {
  PageState ps;
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  return layout_document(pc.doc, ps, "http://e/", width, nullptr, cells, nullptr, rows);
}

RenderedPage layout_css_scroll(const std::string& html, int width, int rows, int scroll_y) {
  PageState ps;
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  return layout_document(pc.doc, ps, "http://e/", width, nullptr, {}, nullptr, rows, nullptr, scroll_y);
}

const Node* find_node_by_id(const Node* n, std::string_view id) {
  if (n == nullptr) return nullptr;
  if (n->type == NodeType::Element) {
    if (const std::string* v = n->attr("id"); v != nullptr && *v == id) return n;
  }
  for (const auto& c : n->children) {
    if (const Node* hit = find_node_by_id(c.get(), id); hit != nullptr) return hit;
  }
  return nullptr;
}

ComputedStyle style_with_css(const std::string& css, bool prefers_dark = false) {
  const PageContent pc = parse_page("<!doctype html><body><div id=target>x</div></body>",
                                    "text/html; charset=utf-8");
  const Node* el = find_node_by_id(pc.doc.root.get(), "target");
  StyleSheet sheet;
  MediaContext media;
  media.prefers_dark = prefers_dark;
  sheet.add_css(css, media);
  ComputedStyle parent = root_style();
  ComputedStyle st = ua_style(*el, parent);
  CascadeContext ctx;
  ctx.parent = &parent;
  ctx.prefers_dark = prefers_dark;
  ctx.viewport_cols = 20;
  ctx.viewport_rows = 24;
  ctx.percent_base_cols = 20;
  ctx.percent_base_rows = 24;
  sheet.apply_cascade(*el, st, ctx);
  return st;
}

btui::term::Style cell_style(const RenderedPage& rp, int line, int col);
int bg_at(const RenderedPage& rp, int line, int col) { return cell_style(rp, line, col).bg.v; }

std::string line_at(const RenderedPage& rp, int i) {
  if (i < 0 || i >= static_cast<int>(rp.lines.size())) return {};
  return line_text(rp.lines[static_cast<size_t>(i)]);
}

void maybe_dump(const char* name, const RenderedPage& rp) {
  if (std::getenv("BTUI_TEST_DUMP") == nullptr) return;
  std::fprintf(stderr, "--- %s (%zu lines)\n", name, rp.lines.size());
  for (size_t i = 0; i < rp.lines.size(); ++i) {
    std::fprintf(stderr, "%2zu [%s] w=%d\n", i, visible(line_text(rp.lines[i])).c_str(),
                 line_width(rp.lines[i]));
  }
}

std::string rtrim(std::string s) {
  while (!s.empty() && s.back() == ' ') s.pop_back();
  return s;
}

int line_with(const RenderedPage& rp, std::string_view needle) {
  for (size_t i = 0; i < rp.lines.size(); ++i) {
    if (line_text(rp.lines[i]).find(needle) != std::string::npos) return static_cast<int>(i);
  }
  return -1;
}

int col_of(const RenderedPage& rp, int line, std::string_view needle) {
  const std::string t = line_at(rp, line);
  const size_t p = t.find(needle);
  if (p == std::string::npos) return -1;
  int cells = 0;
  size_t i = 0;
  while (i < p) {
    if (static_cast<unsigned char>(t[i]) < 0x80) {
      ++i;
      ++cells;
    } else {
      const size_t s0 = i;
      (void)btui::term::next_cp(t, i);
      cells += (i - s0 >= 3 && i - s0 <= 4) ? 2 : 1;
    }
  }
  return cells;
}

btui::term::Style cell_style(const RenderedPage& rp, int line, int col) {
  btui::term::Style out;
  if (line < 0 || line >= static_cast<int>(rp.lines.size()) || col < 0) return out;
  int c = 0;
  for (const PageRun& r : rp.lines[static_cast<size_t>(line)].runs) {
    size_t i = 0;
    while (i < r.text.size()) {
      const char32_t cp = btui::term::next_cp(r.text, i);
      const int w = std::max(1, btui::term::char_width(cp));
      if (col >= c && col < c + w) return r.style;
      c += w;
    }
  }
  return out;
}

int count_byte_substr(const std::string& s, std::string_view needle) {
  int n = 0;
  size_t pos = 0;
  while ((pos = s.find(needle, pos)) != std::string::npos) {
    ++n;
    pos += needle.size();
  }
  return n;
}

constexpr const char* kPng4x2B64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAIAAADwyuo0AAAAE0lEQVR4nGP4z8AARGDiPwMyBwBnsgf5Q2OaZwAAAABJRU5ErkJggg==";

void test_clip_path_path() {
  auto page = [&](const std::string& css) {
    return layout_css("<!doctype html><body><div style=\"width:8ch;height:2lh;background:#0000ff;" +
                          css + "\">ABCDEFGH<br>IJKLMNOP</div></body>",
                      20);
  };
  {
    const RenderedPage rp = page("clip-path: path('M0 0 H32 V32 H0 Z');");
    maybe_dump("path-half", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(rtrim(line_at(rp, 0)), "ABCD");
      EXPECT_STR(rtrim(line_at(rp, 1)), "IJKL");
      CHECK(line_width(rp.lines[0]) == 8);
      CHECK(cell_style(rp, 0, 4).bg.v == -1);
      CHECK(cell_style(rp, 0, 2).bg.v != -1);
    }
  }
  {
    // Relative commands and curves/arcs flatten into the same clipped region.
    const RenderedPage rel = page("clip-path: path('m0 0 h64 v32 h-64 z');");
    CHECK(rel.lines.size() == 2);
    if (rel.lines.size() == 2) {
      EXPECT_STR(rtrim(line_at(rel, 0)), "ABCDEFGH");
      EXPECT_STR(rtrim(line_at(rel, 1)), "IJKLMNOP");
    }
    const RenderedPage curve =
        page("clip-path: path('M0 0 C 0 0 32 0 32 0 L32 32 C 32 32 0 32 0 32 Z');");
    CHECK(curve.lines.size() == 2);
    if (curve.lines.size() == 2) EXPECT_STR(rtrim(line_at(curve, 0)), "ABCD");
  }
  {
    // evenodd makes the inner subpath a hole.
    const RenderedPage rp =
        page("clip-path: path(evenodd, 'M0 0 H64 V32 H0 Z M16 4 H48 V28 H16 Z');");
    maybe_dump("path-hole", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_at(rp, 0), "AB    GH");
      EXPECT_STR(line_at(rp, 1), "IJ    OP");
    }
  }
  {
    // Arc commands flatten to points and clip the curved region.
    const RenderedPage rp = page(
        "clip-path: path('M0 0 H16 A16 16 0 0 1 16 32 H0 Z');");
    maybe_dump("path-arc", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      CHECK(rtrim(line_at(rp, 0)).size() >= 4);
      CHECK(cell_style(rp, 1, 5).bg.v == -1);
    }
  }
  {
    // Malformed path data stays conservative (no clipping) and keeps text.
    const RenderedPage rp = page("clip-path: path('not a path');");
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(rtrim(line_at(rp, 0)), "ABCDEFGH");
      EXPECT_STR(rtrim(line_at(rp, 1)), "IJKLMNOP");
    }
  }
}

void test_outline_variants_and_offset() {
  const std::string top_dashed = "\xE2\x94\x8C";
  const std::string horiz_dashed = "\xE2\x94\x84";
  const std::string vert_dashed = "\xE2\x94\x86";
  const std::string horiz_dotted = "\xE2\x94\x88";
  const std::string vert_dotted = "\xE2\x94\x8A";
  const std::string top_double = "\xE2\x95\x94";
  const std::string horiz_double = "\xE2\x95\x90";
  const std::string vert_double = "\xE2\x95\x91";
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch;outline:1px dashed #ff0000\">hi</div></body>", 20);
    maybe_dump("outline-dashed", rp);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_at(rp, 0).find(top_dashed) == 0);
      CHECK(line_at(rp, 0).find(horiz_dashed) != std::string::npos);
      CHECK(line_at(rp, 1).find(vert_dashed) == 0);
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch;outline:1px dotted #ff0000\">hi</div></body>", 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_at(rp, 0).find(horiz_dotted) != std::string::npos);
      CHECK(line_at(rp, 1).find(vert_dotted) == 0);
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch;outline:1px double #ff0000\">hi</div></body>", 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_at(rp, 0).find(top_double) == 0);
      CHECK(line_at(rp, 0).find(horiz_double) != std::string::npos);
      CHECK(line_at(rp, 1).find(vert_double) == 0);
    }
  }
  {
    // outline-offset: 1ch adds a one-cell gap around the box and outline.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch;outline:1px solid #ff0000;outline-offset:1ch\">hi</div></body>",
        20);
    maybe_dump("outline-offset", rp);
    CHECK(rp.lines.size() == 5);
    if (rp.lines.size() == 5) {
      EXPECT_STR(line_at(rp, 0), "\xE2\x94\x8C\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x90");
      EXPECT_STR(line_at(rp, 1), "        ");
      CHECK(line_at(rp, 2).find("hi") != std::string::npos);
      CHECK(line_width(rp.lines[0]) == 8 && line_width(rp.lines[2]) == 8);
      EXPECT_STR(line_at(rp, 4), "\xE2\x94\x94\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x98");
    }
  }
  {
    // Negative offset paints the outline inside the box without extra rows.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:8ch;height:4lh;outline:1px solid #ff0000;"
        "outline-offset:-1ch\">A<br>B<br>C<br>D</div></body>",
        20);
    maybe_dump("outline-neg", rp);
    CHECK(rp.lines.size() == 4);
    if (rp.lines.size() == 4) {
      CHECK(line_at(rp, 0).find("A") != std::string::npos);
      CHECK(line_at(rp, 1).find("\xE2\x94\x8C") != std::string::npos);
      CHECK(line_at(rp, 2).find("\xE2\x94\x94") != std::string::npos);
      CHECK(line_at(rp, 3).find("D") != std::string::npos);
    }
  }
}

void test_flex_baseline() {
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:flex;align-items:baseline;width:20ch\">"
        "<div style=\"padding-top:1lh\">A</div><div>B</div></div></body>",
        20);
    maybe_dump("flex-baseline", rp);
    const int both = line_with(rp, "AB");
    CHECK(both >= 0);
    if (both >= 0) CHECK(both == 1);
  }
  {
    // Border rows do not count as the first baseline.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:flex;align-items:baseline;width:20ch\">"
        "<div style=\"padding-top:1lh\">A</div>"
        "<div style=\"border:1px solid #ff0000\">B</div></div></body>",
        20);
    maybe_dump("flex-baseline-border", rp);
    const int line = line_with(rp, "A");
    CHECK(line >= 0);
    if (line >= 0) CHECK(line_with(rp, "B") == line);
  }
}

void test_collapsed_border_conflicts() {
  const int RED = rgb_to_xterm(255, 0, 0);
  const int BLUE = rgb_to_xterm(0, 0, 255);
  {
    // Stronger border style (double > solid > dotted) wins the shared edge.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"border-collapse:collapse;border-spacing:0\">"
        "<tr><td style=\"border:1px dotted #ff0000\">a</td>"
        "<td style=\"border:1px solid #ff0000;border-left:1px double #0000ff\">b</td></tr>"
        "</table></body>",
        24);
    maybe_dump("table-conflict-style", rp);
    const int li = line_with(rp, "a");
    CHECK(li >= 0);
    bool saw_blue = false;
    bool saw_red = false;
    if (li >= 0) {
      for (const PageRun& run : rp.lines[static_cast<size_t>(li)].runs) {
        size_t i = 0;
        while (i < run.text.size()) {
          const char32_t cp = btui::term::next_cp(run.text, i);
          if (cp == U'\u2502') {
            if (run.style.fg.v == BLUE) saw_blue = true;
            if (run.style.fg.v == RED) saw_red = true;
          }
        }
      }
    }
    CHECK(saw_blue);
    CHECK(saw_red);
  }
  {
    // A hidden border suppresses the conflicting visible edge.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"border-collapse:collapse;border-spacing:0\">"
        "<tr><td style=\"border:1px solid #fff\">a</td>"
        "<td style=\"border:1px solid #fff;border-left:hidden\">b</td></tr>"
        "</table></body>",
        24);
    maybe_dump("table-conflict-hidden", rp);
    const int li = line_with(rp, "a");
    CHECK(li >= 0);
    if (li >= 0) CHECK(count_byte_substr(line_at(rp, li), "\xE2\x94\x82") <= 2);
  }
}

void test_text_wrap_scoring() {
  {
    const char* heading = "alpha beta gamma delta epsilon zeta";
    const RenderedPage rp = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:balance'>") + heading +
            "</div></body>",
        24);
    maybe_dump("balance-heading", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_at(rp, 0), "alpha beta gamma");
      EXPECT_STR(line_at(rp, 1), "delta epsilon zeta");
    }
  }
  {
    std::string long_text;
    for (int i = 0; i < 24; ++i) {
      if (i > 0) long_text.push_back(' ');
      long_text += "word" + std::to_string(i);
    }
    const RenderedPage norm = layout_css(
        "<!doctype html><body><div style='width:12ch'>" + long_text + "</div></body>", 12);
    const RenderedPage bal = layout_css(
        "<!doctype html><body><div style='width:12ch;text-wrap:balance'>" + long_text + "</div></body>", 12);
    maybe_dump("balance-long-norm", norm);
    maybe_dump("balance-long-bal", bal);
    CHECK(norm.lines.size() > 10);
    CHECK(bal.lines.size() == norm.lines.size());
  }
  {
    // Paragraphs longer than ten lines are still balanced.
    static const int lens[] = {7, 7, 2, 3, 9, 9, 7, 6, 8, 7, 9, 3, 8, 8, 5, 2, 6, 5, 9, 8,
                               6, 4, 9, 5, 7, 2, 8, 8, 8, 7, 3, 9, 5, 6, 2, 8};
    std::string text;
    for (size_t i = 0; i < sizeof(lens) / sizeof(lens[0]); ++i) {
      if (i > 0) text.push_back(' ');
      text.append(static_cast<size_t>(lens[i]), static_cast<char>('a' + (i % 26)));
    }
    const RenderedPage norm = layout_css(
        "<!doctype html><body><div style='width:18ch'>" + text + "</div></body>", 18);
    const RenderedPage bal = layout_css(
        "<!doctype html><body><div style='width:18ch;text-wrap:balance'>" + text + "</div></body>", 18);
    maybe_dump("balance-ragged-norm", norm);
    maybe_dump("balance-ragged-bal", bal);
    CHECK(norm.lines.size() > 10);
    CHECK(bal.lines.size() == norm.lines.size());
    bool any_diff = false;
    if (bal.lines.size() == norm.lines.size()) {
      for (size_t i = 0; i < norm.lines.size(); ++i) {
        if (line_text(bal.lines[i]) != line_text(norm.lines[i])) any_diff = true;
      }
    }
    CHECK(any_diff);
  }
  {
    const char* orphan = "alpha beta gamma delta epsilon zeta eta theta iota";
    const RenderedPage rp = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:pretty'>") + orphan +
            "</div></body>",
        24);
    maybe_dump("pretty-orphan", rp);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) CHECK(line_at(rp, 2).find(' ') != std::string::npos);
  }
}

void test_replaced_aspect_ratio_and_svg_fit() {
  {
    // 4x2 PNG with CSS aspect-ratio 1:1 and a 4-cell width becomes 4x2 cells.
    const RenderedPage rp = layout_css(
        "<!doctype html><body><img src=\"data:image/png;base64," + std::string(kPng4x2B64) +
            "\" style=\"display:block;width:4ch;aspect-ratio:1/1\"></body>",
        20, 24, ImageCellPixels{1, 2});
    maybe_dump("img-aspect", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) CHECK(line_width(rp.lines[0]) == 4);
  }
  auto svg_page = [&](const std::string& css) {
    return layout_css(
        "<!doctype html><body><svg viewBox='0 0 8 8' style='display:block;width:16ch;height:2lh;" +
            css + "'><rect width='8' height='8' fill='black'/></svg></body>",
        20, 24, ImageCellPixels{8, 16});
  };
  {
    const RenderedPage fill = svg_page("object-fit:fill");
    maybe_dump("svg-fill", fill);
    CHECK(fill.lines.size() == 2);
    if (fill.lines.size() == 2) {
      EXPECT_STR(line_at(fill, 0),
                 std::string("\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88"
                             "\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88"));
    }
  }
  {
    const RenderedPage left = svg_page("object-fit:contain;object-position:left");
    const RenderedPage center = svg_page("object-fit:contain");
    const RenderedPage right = svg_page("object-fit:contain;object-position:right");
    maybe_dump("svg-contain-left", left);
    maybe_dump("svg-contain-center", center);
    maybe_dump("svg-contain-right", right);
    CHECK(left.lines.size() == 2 && center.lines.size() == 2 && right.lines.size() == 2);
    if (left.lines.size() == 2 && center.lines.size() == 2 && right.lines.size() == 2) {
      const int bl = col_of(left, 0, "\xE2\x96\x88");
      const int bc = col_of(center, 0, "\xE2\x96\x88");
      const int br = col_of(right, 0, "\xE2\x96\x88");
      CHECK(bl == 0);
      CHECK(bc > 0 && bc >= bl);
      CHECK(br > bc);
    }
  }
  auto svg_ratio = [&](const std::string& style) {
    return layout_css(
        "<!doctype html><body><svg viewBox='0 0 8 8' style='" + style +
            "'><rect width='8' height='8' fill='black'/></svg></body>",
        30, 24, ImageCellPixels{8, 16});
  };
  {
    const RenderedPage rp = svg_ratio("display:block;height:2lh;aspect-ratio:2/1;object-fit:fill");
    maybe_dump("svg-aspect", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) CHECK(line_width(rp.lines[0]) == 8);
  }
}

void test_background_layers_and_geometry() {
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1lh;"
        "background-color:#00ff00;background-image:linear-gradient(#ff0000,#ff0000),"
        "linear-gradient(#0000ff,#0000ff);background-repeat:no-repeat;"
        "background-position:0 0,32px 0;background-size:32px 16px,32px 16px;\"></div></body>",
        16);
    maybe_dump("bg-layers", rp);
    CHECK(rp.lines.size() >= 1);
    if (!rp.lines.empty()) {
      CHECK(bg_at(rp, 0, 0) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 2) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 4) == rgb_to_xterm(0, 0, 255));
      CHECK(bg_at(rp, 0, 7) == rgb_to_xterm(0, 0, 255));
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:2lh;padding:0 2ch;"
        "background-color:#00ff00;background-image:linear-gradient(#ff0000,#ff0000);"
        "background-repeat:no-repeat;background-origin:content-box;background-size:100% 100%;"
        "background-clip:content-box;\">AB</div></body>",
        16);
    maybe_dump("bg-clip", rp);
    if (!rp.lines.empty()) {
      CHECK(bg_at(rp, 0, 0) == rgb_to_xterm(0, 255, 0));
      CHECK(bg_at(rp, 0, 4) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 11) == rgb_to_xterm(0, 255, 0));
    }
  }
  {
    auto page = [&](const std::string& blend) {
      return layout_css("<!doctype html><body style=\"margin:0\"><div style=\"width:4ch;height:1lh;"
                        "background-color:#ff0000\"><div style=\"width:2ch;height:1lh;"
                        "background-color:#0000ff;" + blend + "\"></div></div></body>",
                        12);
    };
    const RenderedPage normal = page("");
    const RenderedPage mult = page("mix-blend-mode:multiply");
    maybe_dump("blend-mult", mult);
    if (!normal.lines.empty() && !mult.lines.empty()) {
      CHECK(bg_at(normal, 0, 0) == rgb_to_xterm(0, 0, 255));
      CHECK(bg_at(normal, 0, 3) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(mult, 0, 0) != rgb_to_xterm(0, 0, 255));
      CHECK(bg_at(mult, 0, 3) == rgb_to_xterm(255, 0, 0));
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:2lh;"
        "background-image:linear-gradient(#ff0000,#ff0000);background-size:16px 16px;"
        "background-repeat:repeat-x;background-position:0 0;\"></div></body>",
        16);
    if (!rp.lines.empty()) {
      CHECK(bg_at(rp, 0, 0) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 1) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 3) == rgb_to_xterm(255, 0, 0));
      CHECK(bg_at(rp, 0, 5) == rgb_to_xterm(255, 0, 0));
      if (rp.lines.size() >= 2) CHECK(bg_at(rp, 1, 0) == -1);
    }
  }
}

void test_gradient_interpolation_and_light_dark() {
  {
    const ComputedStyle st = style_with_css(
        "div { background-image: linear-gradient(90deg in oklch longer hue, light-dark(#ff0000,#00ff00), #0000ff); }",
        true);
    CHECK(st.has_bg_gradient);
    CHECK(!st.bg_layers.empty());
    if (!st.bg_layers.empty()) {
      const Gradient& g = st.bg_layers[0].gradient;
      CHECK(g.has_interpolation);
      CHECK(g.color_space == GradientColorSpace::Oklch);
      CHECK(g.hue_method == GradientHueMethod::Longer);
      CHECK(g.stops.size() == 2);
      if (g.stops.size() == 2) {
        CHECK(g.stops[0].color.r == 0.0 && g.stops[0].color.g == 255.0 && g.stops[0].color.b == 0.0);
      }
    }
  }
  {
    auto page = [&](const std::string& interp) {
      return layout_css("<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1lh;"
                        "background-image:linear-gradient(90deg " + interp + ", #ff0000, #0000ff)\">"
                        "</div></body>",
                        16);
    };
    const RenderedPage srgb = page("");
    const RenderedPage oklab = page("in oklab");
    const RenderedPage lin = page("in srgb-linear");
    if (!srgb.lines.empty() && !oklab.lines.empty() && !lin.lines.empty()) {
      CHECK(bg_at(srgb, 0, 3) != bg_at(oklab, 0, 3));
      CHECK(bg_at(srgb, 0, 3) != bg_at(lin, 0, 3));
    }
  }
}

void test_filters_blend_and_backdrop() {
  {
    const ComputedStyle st = style_with_css(
        "div { filter: blur(8px) drop-shadow(8px 16px #ff0000) url(#f); backdrop-filter: grayscale(1); "
        "mix-blend-mode: multiply; isolation: isolate; }");
    CHECK(st.filters.size() == 3);
    if (st.filters.size() == 3) {
      CHECK(st.filters[0].kind == FilterKind::Blur && st.filters[0].value == 8.0);
      CHECK(st.filters[1].kind == FilterKind::DropShadow);
      CHECK(st.filters[1].dx == 8.0 && st.filters[1].dy == 16.0);
      CHECK(st.filters[2].kind == FilterKind::Url);
    }
    CHECK(st.backdrop_filters.size() == 1);
    CHECK(st.mix_blend_mode == BlendMode::Multiply);
    CHECK(st.isolation_isolate);
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0;background:#ffff00\"><div style=\"width:2ch;height:1lh;"
        "backdrop-filter:grayscale(1);color:#000000\">X</div></body>",
        12);
    maybe_dump("backdrop", rp);
    if (!rp.lines.empty()) {
      const int bg = cell_style(rp, 0, 0).bg.v;
      CHECK(bg >= 0);
      if (bg >= 0 && bg < 256) {
        const XtermRgb c = xterm_palette()[static_cast<size_t>(bg)];
        CHECK(c.r == c.g && c.g == c.b);
      }
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:2ch;height:1lh;"
        "filter:drop-shadow(8px 16px #ff0000);background:#0000ff\">X</div></body>",
        12);
    maybe_dump("drop-shadow", rp);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) CHECK(bg_at(rp, 1, 1) >= 0);
  }
}

void test_mask_geometry_composite_and_mode() {
  auto mask_page = [&](const std::string& style) {
    return layout_css("<!doctype html><body style=\"margin:0\"><div style=\"width:4ch;height:2lh;"
                      "mask-image:linear-gradient(#000,#000);" + style + "\">ABCD</div></body>",
                      20);
  };
  const RenderedPage alpha = mask_page("mask-mode:alpha");
  const RenderedPage lum = mask_page("mask-mode:luminance");
  maybe_dump("mask-alpha", alpha);
  maybe_dump("mask-lum", lum);
  CHECK(!alpha.lines.empty() && rtrim(line_at(alpha, 0)).size() >= 4);
  CHECK(rtrim(line_at(lum, 0)).empty());

  const RenderedPage tiled = mask_page("mask-mode:alpha;mask-size:16px 16px;mask-repeat:no-repeat;mask-position:0 0");
  maybe_dump("mask-tile", tiled);
  CHECK(!tiled.lines.empty());
  if (!tiled.lines.empty()) {
    const std::string w = line_text(tiled.lines[0]);
    CHECK(w.size() < line_text(alpha.lines.empty() ? PageLine{} : alpha.lines[0]).size());
  }
  auto comp_page = [&](const std::string& css) {
    return layout_css("<!doctype html><body style=\"margin:0\"><div style=\"width:4ch;height:2lh;"
                      "mask-image:linear-gradient(#000,#000),linear-gradient(#000,#000);" + css + "\">"
                      "</div></body>",
                      20);
  };
  const RenderedPage add = comp_page("mask-composite:add,add;mask-mode:alpha");
  const RenderedPage sub = comp_page("mask-composite:subtract,add;mask-mode:alpha");
  maybe_dump("mask-sub", sub);
  CHECK(!add.lines.empty() && !rtrim(line_at(add, 0)).empty());
  CHECK(sub.lines.empty() || rtrim(line_at(sub, 0)).empty());
}

void test_clip_path_shape_and_round() {
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:2lh;background:#0000ff;"
        "clip-path:shape(from 0 0, line to 32px 0, line to 32px 32px, line to 0 32px, close)\">"
        "ABCDEFGH<br>IJKLMNOP</div></body>",
        20);
    maybe_dump("shape", rp);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(rtrim(line_at(rp, 0)), "ABCD");
      EXPECT_STR(rtrim(line_at(rp, 1)), "IJKL");
    }
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:4lh;background:#0000ff;"
        "clip-path:inset(0 round 32px 32px)\">AAAAAAAA<br>BBBBBBBB<br>CCCCCCCC<br>DDDDDDDD</div></body>",
        20);
    maybe_dump("round", rp);
    CHECK(rp.lines.size() == 4);
    if (rp.lines.size() == 4) {
      CHECK(bg_at(rp, 0, 0) == -1);
      CHECK(bg_at(rp, 2, 2) == rgb_to_xterm(0, 0, 255));
    }
  }
}

void test_layout_gaps_table_columns_grid_fit_caption_and_multicol() {
  {
    const ComputedStyle col = style_with_css("div { display: table-column; width: 120px; }");
    CHECK(col.display == Display::TableColumn);
    const ComputedStyle cg = style_with_css("div { display: table-column-group; }");
    CHECK(cg.display == Display::TableColumnGroup);
  }
  {
    const RenderedPage base = layout_css(
        "<!doctype html><body style=\"margin:0\"><table><tr><td>A</td></tr></table></body>", 30);
    const RenderedPage wide = layout_css(
        "<!doctype html><body style=\"margin:0\"><table><col style=\"width:12ch\"><col style=\"width:12ch\">"
        "<tr><td>A</td><td>B</td></tr></table></body>",
        30);
    const RenderedPage base2 = layout_css(
        "<!doctype html><body style=\"margin:0\"><table><tr><td>A</td><td>B</td></tr></table></body>",
        30);
    maybe_dump("table-col", wide);
    CHECK(!base2.lines.empty() && !wide.lines.empty());
    if (!base2.lines.empty() && !wide.lines.empty()) {
      const int base_b = col_of(base2, 0, "B");
      const int wide_b = col_of(wide, 0, "B");
      CHECK(base_b >= 0 && wide_b >= base_b + 8);
    }
  }
  {
    auto cap_page = [&](const std::string& side) {
      return layout_css("<!doctype html><body style=\"margin:0\"><table><caption>CAP</caption>"
                        "<tr><td>ROW</td></tr></table></body><style>caption{caption-side:" + side + "}</style>",
                        20);
    };
    const RenderedPage bottom = cap_page("block-end");
    maybe_dump("caption-block-end", bottom);
    const int row_l = line_with(bottom, "ROW");
    const int cap_l = line_with(bottom, "CAP");
    CHECK(row_l >= 0 && cap_l > row_l);
  }
  {
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"display:grid;width:8ch;"
        "grid-template-columns:fit-content(3ch) 1fr\"><div>ABCDEF</div><div>B</div></div></body>",
        20);
    maybe_dump("grid-fit", rp);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) CHECK(line_width(rp.lines[0]) <= 8);
    const ComputedStyle st = style_with_css("div { grid-template-columns: fit-content(3ch) 1fr; }");
    CHECK(st.grid_columns.tracks.size() == 2);
    if (st.grid_columns.tracks.size() == 2) {
      CHECK(st.grid_columns.tracks[0].kind == GridTrack::Kind::FitContent);
    }
  }
  {
    auto cols_page = [&](const std::string& fill) {
      return layout_css("<!doctype html><body style=\"margin:0\"><div style=\"column-count:2;" + fill +
                            "\"><div style=\"height:1lh\">A</div><div style=\"height:1lh\">B</div>"
                            "<div style=\"height:1lh\">C</div><div style=\"height:1lh\">D</div></div></body>",
                        20);
    };
    const RenderedPage bal = cols_page("column-fill:balance");
    const RenderedPage aut = cols_page("column-fill:auto");
    maybe_dump("multicol-auto", aut);
    CHECK(line_at(bal, 0).find('C') != std::string::npos);
    CHECK(line_at(aut, 0).find('C') == std::string::npos);
    CHECK(line_at(aut, 2).find('C') != std::string::npos);
  }
  {
    const RenderedPage hidden = layout_css(
        "<!doctype html><body><div style=\"content-visibility:hidden\">SECRET</div></body>", 20);
    CHECK(line_with(hidden, "SECRET") < 0);
    const ComputedStyle st = style_with_css(
        "div { writing-mode: vertical-rl; text-orientation: upright; unicode-bidi: isolate; zoom: 150%; "
        "contain: paint layout; content-visibility: hidden; overflow-clip-margin: 8px; will-change: transform; }");
    CHECK(st.writing_mode == WritingMode::VerticalRl);
    CHECK(st.text_orientation == "upright");
    CHECK(st.unicode_bidi == "isolate");
    CHECK(st.zoom_percent == 150);
    CHECK(st.contain_paint && st.contain_layout);
    CHECK(st.content_visibility_hidden);
    CHECK(st.overflow_clip_margin == 1);
    CHECK(!st.will_change.empty());
  }
}

void test_css_wide_keywords_and_shorthands() {
  {
    const ComputedStyle st = style_with_css(
        "div { background: url(a.png) no-repeat left top / 10px 20px padding-box content-box fixed #123456; }");
    CHECK(st.bg_layers.size() == 1);
    if (st.bg_layers.size() == 1) {
      const ImageLayer& l = st.bg_layers[0];
      CHECK(l.kind == ImageLayer::Kind::Url);
      CHECK(l.repeat_x == BackgroundRepeat::NoRepeat && l.repeat_y == BackgroundRepeat::NoRepeat);
      CHECK(l.position == "left top");
      CHECK(l.size == "10px 20px");
      CHECK(l.origin == LayerBox::PaddingBox && l.clip == LayerBox::ContentBox);
      CHECK(l.attachment == BackgroundAttachment::Fixed);
    }
  }
  {
    ComputedStyle st = style_with_css(
        "div { background: url(a.png); background-clip: content-box; background-clip: initial; "
        "background-attachment: fixed; background-attachment: unset; mix-blend-mode: multiply; "
        "mix-blend-mode: initial; column-fill: auto; column-fill: unset; }");
    CHECK(st.bg_layers.size() == 1);
    if (st.bg_layers.size() == 1) {
      CHECK(st.bg_layers[0].clip == LayerBox::BorderBox);
      CHECK(st.bg_layers[0].attachment == BackgroundAttachment::Scroll);
    }
    CHECK(st.mix_blend_mode == BlendMode::Normal);
    CHECK(st.column_fill == ColumnFill::Balance);
    st = style_with_css(
        "div { mix-blend-mode: multiply; column-fill: auto; zoom: 150%; writing-mode: vertical-rl; "
        "isolation: isolate; content-visibility: hidden; all: initial; }");
    CHECK(st.mix_blend_mode == BlendMode::Normal);
    CHECK(st.column_fill == ColumnFill::Balance);
    CHECK(st.zoom_percent == 100);
    CHECK(st.writing_mode == WritingMode::HorizontalTb);
    CHECK(!st.isolation_isolate);
    CHECK(!st.content_visibility_hidden);
  }
  {
    const ComputedStyle st = style_with_css(
        "div { mask: url(m.png) no-repeat center / 50% 50% content-box add luminance; }");
    CHECK(st.mask_layers.size() == 1);
    if (st.mask_layers.size() == 1) {
      const ImageLayer& l = st.mask_layers[0];
      CHECK(l.kind == ImageLayer::Kind::Url);
      CHECK(l.repeat_x == BackgroundRepeat::NoRepeat);
      CHECK(l.position == "center");
      CHECK(l.size == "50% 50%");
      CHECK(l.origin == LayerBox::ContentBox && l.clip == LayerBox::ContentBox);
      CHECK(l.mask_composite == MaskComposite::Add);
      CHECK(l.mask_mode == MaskMode::Luminance);
    }
  }
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><style>"
        ".p { writing-mode: vertical-rl; text-orientation: upright; column-fill: auto; }"
        ".c { writing-mode: inherit; text-orientation: initial; column-fill: inherit; }"
        "</style></head><body><div id=p class=p><span id=c class=c>x</span></div></body>",
        "text/html");
    StyleSheet sheet;
    collect_style_sheets(pc.doc, sheet);
    const Node* p = find_node_by_id(pc.doc.root.get(), "p");
    const Node* c = find_node_by_id(pc.doc.root.get(), "c");
    CHECK(p != nullptr && c != nullptr);
    if (p != nullptr && c != nullptr) {
      ComputedStyle base = root_style();
      ComputedStyle pst = ua_style(*p, base);
      CascadeContext pctx;
      pctx.parent = &base;
      sheet.apply_cascade(*p, pst, pctx);
      ComputedStyle cst = ua_style(*c, pst);
      CascadeContext cctx;
      cctx.parent = &pst;
      sheet.apply_cascade(*c, cst, cctx);
      CHECK(cst.writing_mode == WritingMode::VerticalRl);
      CHECK(cst.text_orientation == "mixed");
      CHECK(cst.column_fill == ColumnFill::Auto);
    }
  }
}

void test_fixed_and_sticky_scroll_offsets() {
  const std::string fixed_html =
      "<!doctype html><body style=\"margin:0\"><div style=\"position:fixed;top:1lh\">FIX</div>"
      "<div style=\"height:12lh\"></div><div>END</div></body>";
  const RenderedPage f0 = layout_css_scroll(fixed_html, 20, 10, 0);
  const RenderedPage f5 = layout_css_scroll(fixed_html, 20, 10, 5);
  maybe_dump("fixed-0", f0);
  maybe_dump("fixed-5", f5);
  CHECK(line_with(f0, "FIX") == 1);
  CHECK(line_with(f5, "FIX") == 6);
  CHECK(f0.scroll_dependent);

  const std::string sticky_html =
      "<!doctype html><body style=\"margin:0\"><div style=\"height:10lh\"></div>"
      "<div style=\"position:sticky;top:1lh\">STICK</div><div style=\"height:8lh\"></div></body>";
  const RenderedPage s0 = layout_css_scroll(sticky_html, 20, 10, 0);
  const RenderedPage s12 = layout_css_scroll(sticky_html, 20, 10, 12);
  maybe_dump("sticky-0", s0);
  maybe_dump("sticky-12", s12);
  CHECK(line_with(s0, "STICK") == 10);
  CHECK(line_with(s12, "STICK") == 13);
  CHECK(s0.scroll_dependent);

  // Sticky/fixed rules that no visible element uses must not force a fresh
  // layout on every scroll.
  const std::string static_html =
      "<!doctype html><head><style>.sticky{position:sticky;top:0}.fixed{position:fixed}</style></head>"
      "<body style=\"margin:0\"><div>plain content</div><div style=\"height:30lh\"></div></body>";
  const RenderedPage plain = layout_css_scroll(static_html, 20, 10, 0);
  CHECK(!plain.scroll_dependent);
}

void test_scroll_compose_reuses_layers() {
  const std::string html =
      "<!doctype html><body style=\"margin:0\">"
      "<div id=fix style=\"position:fixed;top:1lh\">FIX</div>"
      "<div id=normal style=\"height:20lh\"></div>"
      "<div id=stick style=\"position:sticky;top:3lh\">STICK</div>"
      "<div style=\"height:8lh\"></div></body>";
  PageState ps;
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  const RenderedPage base = layout_document_base(pc.doc, ps, "http://e/", 30, nullptr, {}, nullptr, 10);
  CHECK(base.scroll_dependent);
  CHECK(base.scroll_layers.size() == 2);
  CHECK(line_with(base, "FIX") == -1);
  CHECK(line_with(base, "STICK") == -1);
  const RenderedPage c0 = compose_scroll(base, 0);
  const RenderedPage c5 = compose_scroll(base, 5);
  const RenderedPage c30 = compose_scroll(base, 30);
  CHECK(line_with(c0, "FIX") == 1);
  CHECK(line_with(c0, "STICK") == 20);
  CHECK(line_with(c5, "FIX") == 6);
  CHECK(line_with(c5, "STICK") == 20);
  CHECK(line_with(c30, "FIX") == 31);
  CHECK(line_with(c30, "STICK") == 33);
  const Node* fix = find_node_by_id(pc.doc.root.get(), "fix");
  const Node* normal = find_node_by_id(pc.doc.root.get(), "normal");
  const Node* stick = find_node_by_id(pc.doc.root.get(), "stick");
  const auto box_y = [](const RenderedPage& rp, const Node* node) {
    for (const BoxInfo& b : rp.boxes) if (b.node == node) return b.y;
    return -9999;
  };
  const auto fixed_box_y = [](const RenderedPage& rp, const Node* node) {
    for (const BoxInfo& b : rp.boxes) if (b.node == node && b.fixed) return b.y;
    return -9999;
  };
  CHECK(fixed_box_y(c0, fix) == 1 && fixed_box_y(c5, fix) == 1);
  CHECK(box_y(c5, normal) == box_y(c0, normal) - 5);
  CHECK(box_y(c0, stick) == 20 && box_y(c30, stick) == 3);
  const RenderedPage direct = layout_css_scroll(html, 30, 10, 30);
  CHECK(line_with(direct, "FIX") == line_with(c30, "FIX"));
  CHECK(line_with(direct, "STICK") == line_with(c30, "STICK"));
}

void test_motion_timelines_pseudos_and_fonts() {
  const int BLUE = rgb_to_xterm(0, 0, 255);
  {
    const ComputedStyle st = style_with_css(
        "div { offset-path: path('M 0 0 L 100 0'); offset-distance: 50%; offset-rotate: auto 30deg;"
        " offset-anchor: 25% 75%; offset-position: center; view-transition-name: card;"
        " scroll-timeline-name: --scroller; scroll-timeline-axis: inline;"
        " view-timeline-name: --view; view-timeline-axis: block; view-timeline-inset: 10%; }");
    CHECK(st.offset_path == "path('M 0 0 L 100 0')");
    CHECK(st.offset_distance == "50%");
    CHECK(st.offset_rotate == "auto 30deg");
    CHECK(st.offset_anchor == "25% 75%");
    CHECK(st.offset_position == "center");
    CHECK(st.view_transition_name == "card");
    CHECK(st.scroll_timeline_name == "--scroller");
    CHECK(st.scroll_timeline_axis == "inline");
    CHECK(st.view_timeline_name == "--view");
    CHECK(st.view_timeline_axis == "block");
    CHECK(st.view_timeline_inset == "10%");
  }
  {
    // Invalid values do not replace defaults; copy_property and all:initial cover new fields.
    const ComputedStyle bad = style_with_css(
        "div { offset-path: nope(); offset-distance: -5px; offset-rotate: 10px;"
        " view-transition-name: initial; scroll-timeline-axis: sideways; }");
    CHECK(bad.offset_path == "none");
    CHECK(bad.offset_distance == "0%");
    CHECK(bad.offset_rotate == "auto");
    CHECK(bad.view_transition_name == "none");
    CHECK(bad.scroll_timeline_axis == "block");
    const ComputedStyle set = style_with_css(
        "div { offset-path: circle(10px at center); view-transition-name: hero; font-family: monospace;"
        " font-weight: 700; font-stretch: condensed; scroll-timeline-name: --s; }");
    ComputedStyle dst = root_style();
    detail::copy_property(dst, set, "offset-path");
    detail::copy_property(dst, set, "view-transition-name");
    detail::copy_property(dst, set, "scroll-timeline-name");
    detail::copy_property(dst, set, "font-family");
    detail::copy_property(dst, set, "font-weight");
    detail::copy_property(dst, set, "font-stretch");
    CHECK(dst.offset_path == "circle(10px at center)");
    CHECK(dst.view_transition_name == "hero");
    CHECK(dst.scroll_timeline_name == "--s");
    CHECK(dst.font_weight == 700 && dst.font_stretch == "condensed");
    CHECK(dst.font_families.size() == 1 && dst.font_families[0] == "monospace");
    const ComputedStyle cleared = style_with_css(
        "div { offset-path: circle(10px); view-transition-name: hero; scroll-timeline-name: --s;"
        " all: initial; }");
    CHECK(cleared.offset_path == "none");
    CHECK(cleared.view_transition_name == "none");
    CHECK(cleared.scroll_timeline_name == "none");
  }
  {
    // Pseudo-element rules parse with selector-specific pseudo names.
    StyleSheet sheet;
    sheet.add_css(
        "::view-transition { animation-duration: 200ms; }"
        "::view-transition-group(card) { animation-duration: 300ms; }"
        "::view-transition-image-pair(card) { isolation: isolate; }"
        "::view-transition-old(card) { opacity: 0; }"
        "::view-transition-new(card) { opacity: 1; }"
        "::highlight(mark) { background-color: #ffff00; }");
    bool vt = false, group = false, pair = false, old = false, newer = false, highlight = false;
    for (const StyleRule& rule : sheet.rules()) {
      for (const ComplexSelector& sel : rule.selectors) {
        if (rule.pseudo == PseudoElement::ViewTransition && sel.pseudo == PseudoElement::ViewTransition) vt = true;
        if (sel.pseudo == PseudoElement::ViewTransitionGroup && sel.pseudo_name == "card") group = true;
        if (sel.pseudo == PseudoElement::ViewTransitionImagePair && sel.pseudo_name == "card") pair = true;
        if (sel.pseudo == PseudoElement::ViewTransitionOld && sel.pseudo_name == "card") old = true;
        if (sel.pseudo == PseudoElement::ViewTransitionNew && sel.pseudo_name == "card") newer = true;
        if (sel.pseudo == PseudoElement::Highlight && sel.pseudo_name == "mark") highlight = true;
      }
    }
    CHECK(vt && group && pair && old && newer && highlight);
  }
  {
    // Motion path translates the painted box according to path length/anchor.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0'><div style='width:4ch;height:1lh;background:#0000ff;"
        "offset-path:path(\"M 0 0 L 128 0\");offset-distance:64px;offset-rotate:0deg;"
        "offset-anchor:left top'></div></body>",
        20);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      CHECK(bg_at(rp, 0, 0) == -1);
      CHECK(bg_at(rp, 0, 8) == BLUE);
      CHECK(bg_at(rp, 0, 11) == BLUE);
      CHECK(bg_at(rp, 0, 12) == -1);
    }
  }
  {
    // Font metrics presets affect ch/ex/cap/ic/lh and layout widths.
    const ComputedStyle mono = style_with_css("div { font-family: monospace; font-size: 20px; }");
    CHECK(std::fabs(mono.font_ch_px - 10.0) < 1e-6);
    CHECK(std::fabs(mono.font_ex_px - 10.4) < 1e-6);
    CHECK(std::fabs(mono.font_cap_px - 14.0) < 1e-6);
    CHECK(std::fabs(mono.font_ic_px - 20.0) < 1e-6);
    CHECK(std::fabs(mono.font_lh_px - 20.0) < 1e-6);
    const ComputedStyle serif = style_with_css("div { font-family: serif; font-size: 16px; }");
    CHECK(std::fabs(serif.font_ex_px - 7.2) < 1e-6);
    CHECK(std::fabs(serif.font_cap_px - 10.592) < 1e-6);
    CHECK(std::fabs(serif.font_lh_px - 18.384) < 1e-6);
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0'><div style='font-family:monospace;font-size:20px;"
        "width:8ch;height:1lh;background:#0000ff'></div></body>",
        30);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      CHECK(line_width(rp.lines[0]) == 10);
      CHECK(bg_at(rp, 0, 9) == BLUE);
      CHECK(bg_at(rp, 0, 10) != BLUE);
    }
  }
  {
    // Minimal synthetic SFNT metrics parser (head/hhea/hmtx/OS2/cmap format 4).
    using Bytes = std::vector<uint8_t>;
    auto put16 = [](Bytes& b, size_t off, uint16_t v) {
      b[off] = static_cast<uint8_t>(v >> 8);
      b[off + 1] = static_cast<uint8_t>(v & 0xff);
    };
    auto put32 = [](Bytes& b, size_t off, uint32_t v) {
      b[off] = static_cast<uint8_t>(v >> 24);
      b[off + 1] = static_cast<uint8_t>((v >> 16) & 0xff);
      b[off + 2] = static_cast<uint8_t>((v >> 8) & 0xff);
      b[off + 3] = static_cast<uint8_t>(v & 0xff);
    };
    Bytes buf(12, 0);
    const uint16_t ntab = 5;
    put16(buf, 4, ntab);
    buf.resize(12 + static_cast<size_t>(ntab) * 16, 0);
    auto add_table = [&](size_t idx, const char tag[5], const Bytes& t) {
      while ((buf.size() % 4) != 0) buf.push_back(0);
      const uint32_t off = static_cast<uint32_t>(buf.size());
      const size_t d = 12 + idx * 16;
      for (int k = 0; k < 4; ++k) buf[d + static_cast<size_t>(k)] = static_cast<uint8_t>(tag[k]);
      put32(buf, d + 8, off);
      put32(buf, d + 12, static_cast<uint32_t>(t.size()));
      buf.insert(buf.end(), t.begin(), t.end());
    };
    Bytes head(54, 0), hhea(36, 0), maxp(6, 0), hmtx(12, 0), os2(90, 0), cmap(52, 0);
    put32(buf, 0, 0x00010000u);
    put32(head, 18, 2048);
    put16(hhea, 4, 1600);
    put16(hhea, 6, static_cast<uint16_t>(static_cast<int16_t>(-400)));
    put16(hhea, 8, 200);
    put16(hhea, 34, 3);
    put16(maxp, 4, 3);
    put16(hmtx, 0, 500);
    put16(hmtx, 4, 1200);
    put16(hmtx, 8, 800);
    put16(os2, 0, 2);
    put16(os2, 86, 1000);
    put16(os2, 88, 1400);
    put16(cmap, 0, 0);
    put16(cmap, 2, 1);
    put16(cmap, 4, 3);
    put16(cmap, 6, 1);
    put32(cmap, 8, 12);
    put16(cmap, 12, 4);
    put16(cmap, 14, 40);
    put16(cmap, 16, 0);
    put16(cmap, 18, 6);
    put16(cmap, 20, 0);
    put16(cmap, 22, 0);
    put16(cmap, 24, 0);
    put16(cmap, 26, 0x20);
    put16(cmap, 28, 0x30);
    put16(cmap, 30, 0xffff);
    put16(cmap, 32, 0);
    put16(cmap, 34, 0x20);
    put16(cmap, 36, 0x30);
    put16(cmap, 38, 0xffff);
    put16(cmap, 40, static_cast<uint16_t>(static_cast<int16_t>(-30)));
    put16(cmap, 42, static_cast<uint16_t>(static_cast<int16_t>(-47)));
    put16(cmap, 44, 1);
    put16(cmap, 46, 0);
    put16(cmap, 48, 0);
    put16(cmap, 50, 0);
    add_table(0, "cmap", cmap);
    add_table(1, "head", head);
    add_table(2, "hhea", hhea);
    add_table(3, "hmtx", hmtx);
    add_table(4, "OS/2", os2);
    // The parser handles a missing maxp table; hmtx/cmap/OS2 are enough for
    // this metrics check.
    FontMetrics fm;
    CHECK(parse_sfnt_metrics(buf.data(), buf.size(), fm));
    if (fm.parsed) {
      CHECK(fm.units_per_em == 2048);
      CHECK(fm.ascent == 1600 && fm.descent == -400 && fm.line_gap == 200);
      CHECK(fm.x_height == 1000 && fm.cap_height == 1400);
      CHECK(fm.glyph_id(U'0') == 1);
      CHECK(fm.advance_units(U'0') == 1200);
      CHECK(fm.advance_units(U' ') == 800);
      CHECK(std::fabs(fm.ratio_ch() - 1200.0 / 2048.0) < 1e-9);
      CHECK(std::fabs(fm.ratio_lh() - 2200.0 / 2048.0) < 1e-9);
    }
    FontMetrics bad;
    const uint8_t junk[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    CHECK(!parse_sfnt_metrics(junk, sizeof(junk), bad));
  }
  {
    // Independent scroll container: clipping, per-node scroll offset and boxes.
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><body style='margin:0'>"
        "<div id='sc' style='width:6ch;height:2lh;overflow:auto'>A<br>B<br>C<br>D</div>"
        "</body>", "text/html; charset=utf-8");
    const Node* scnode = find_node_by_id(pc.doc.root.get(), "sc");
    CHECK(scnode != nullptr);
    const RenderedPage base =
        layout_document(pc.doc, ps, "http://e/", 20, nullptr, {}, nullptr, 10);
    CHECK(line_with(base, "A") == 0);
    CHECK(line_with(base, "B") == 1);
    CHECK(line_with(base, "C") == -1);
    const BoxInfo* bi = nullptr;
    for (const BoxInfo& b : base.boxes) if (b.node == scnode) bi = &b;
    CHECK(bi != nullptr);
    if (bi != nullptr) {
      CHECK(bi->scroll_container);
      CHECK(bi->width == 6 && bi->height == 2);
      CHECK(bi->scroll_height == 4 && bi->scroll_top == 0);
    }
    if (scnode != nullptr) ps.scroll_offsets[scnode] = {0, 1};
    const RenderedPage shifted =
        layout_document(pc.doc, ps, "http://e/", 20, nullptr, {}, nullptr, 10);
    CHECK(line_with(shifted, "A") == -1);
    CHECK(line_with(shifted, "B") == 0);
    CHECK(line_with(shifted, "C") == 1);
    CHECK(line_with(shifted, "D") == -1);
    bool shifted_box = false;
    for (const BoxInfo& b : shifted.boxes) {
      if (b.node == scnode && b.scroll_top == 1) shifted_box = true;
    }
    CHECK(shifted_box);
  }
  {
    // Horizontal scroll inside an overflow container clips/shifts its text.
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><body style='margin:0'><div id='h' style='width:4ch;height:1lh;"
        "overflow:auto;white-space:nowrap'>ABCDEFGH</div></body>", "text/html; charset=utf-8");
    const Node* hn = find_node_by_id(pc.doc.root.get(), "h");
    if (hn != nullptr) ps.scroll_offsets[hn] = {2, 0};
    const RenderedPage rp =
        layout_document(pc.doc, ps, "http://e/", 20, nullptr, {}, nullptr, 10);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      CHECK(rtrim(line_at(rp, 0)) == "CDEF");
      CHECK(line_width(rp.lines[0]) == 4);
    }
    const BoxInfo* hb = nullptr;
    for (const BoxInfo& b : rp.boxes) if (b.node == hn) hb = &b;
    CHECK(hb != nullptr && hb->scroll_left == 2 && hb->scroll_width == 8);
  }
  {
    // Fixed boxes stay viewport-relative in boxes and independent of page scroll.
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><body style='margin:0'><div id='fx' style='position:fixed;top:1lh'>FIX</div>"
        "<div style='height:12lh'></div><div>END</div></body>", "text/html; charset=utf-8");
    const Node* fx = find_node_by_id(pc.doc.root.get(), "fx");
    const RenderedPage rp =
        layout_document(pc.doc, ps, "http://e/", 20, nullptr, {}, nullptr, 10, nullptr, 5);
    CHECK(line_with(rp, "FIX") == 6);
    const BoxInfo* fb = nullptr;
    for (const BoxInfo& b : rp.boxes) if (b.node == fx) fb = &b;
    CHECK(fb != nullptr && fb->fixed && fb->y == 1);
  }
  {
    // Sub-cell rounded corners paint quadrant block glyphs for fractional cells.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0'><div style='width:10ch;height:4lh;"
        "background:#0000ff;border-radius:50%'></div></body>",
        20);
    CHECK(rp.lines.size() >= 4);
    auto glyph_at = [](const RenderedPage& page, int line, int col) -> char32_t {
      if (line < 0 || line >= static_cast<int>(page.lines.size()) || col < 0) return 0;
      int c = 0;
      for (const PageRun& r : page.lines[static_cast<size_t>(line)].runs) {
        size_t i = 0;
        while (i < r.text.size()) {
          const char32_t cp = btui::term::next_cp(r.text, i);
          const int w = std::max(1, btui::term::char_width(cp));
          if (col >= c && col < c + w) return cp;
          c += w;
        }
      }
      return 0;
    };
    if (rp.lines.size() >= 4) {
      const char32_t g00 = glyph_at(rp, 0, 0);
      CHECK(g00 >= 0x2580 && g00 <= 0x259f);
      CHECK(cell_style(rp, 0, 0).bg.v == -1);
      CHECK(cell_style(rp, 0, 0).fg.v == BLUE);
      CHECK(bg_at(rp, 0, 5) == BLUE);
    }
  }
}

void test_scroll_features() {
  {
    // Flex, grid, table and multicol boxes honour overflow scroll containers.
    const Node* flexn = nullptr;
    const Node* gridn = nullptr;
    const Node* celln = nullptr;
    const Node* multin = nullptr;
    const PageContent pc = parse_page(
        "<!doctype html><body style='margin:0'>"
        "<div id='fl' style='display:flex;width:10ch'><div id='fi' style='width:6ch;height:2lh;overflow:auto'>A<br>B<br>C<br>D</div></div>"
        "<div id='gr' style='display:grid;grid-template-columns:6ch'><div id='gi' style='width:6ch;height:2lh;overflow:auto'>E<br>F<br>G</div></div>"
        "<table style='width:10ch'><tr><td id='tc' style='width:6ch;height:2lh;overflow:auto'>H<br>I<br>J</td></tr></table>"
        "<div id='mc' style='columns:2;width:12ch;height:2lh;overflow:auto'>K<br>L<br>M<br>N<br>O</div>"
        "</body>", "text/html; charset=utf-8");
    flexn = find_node_by_id(pc.doc.root.get(), "fi");
    gridn = find_node_by_id(pc.doc.root.get(), "gi");
    celln = find_node_by_id(pc.doc.root.get(), "tc");
    multin = find_node_by_id(pc.doc.root.get(), "mc");
    PageState ps;
    const RenderedPage base = layout_document(pc.doc, ps, "http://e/", 30, nullptr, {}, nullptr, 20);
    auto box_for = [](const RenderedPage& p, const Node* n) {
      for (const BoxInfo& b : p.boxes) if (b.node == n) return &b;
      return static_cast<const BoxInfo*>(nullptr);
    };
    const BoxInfo* fb = box_for(base, flexn);
    const BoxInfo* gb = box_for(base, gridn);
    const BoxInfo* tb = box_for(base, celln);
    const BoxInfo* mb = box_for(base, multin);
    CHECK(fb != nullptr && fb->scroll_container && fb->scroll_height == 4 && fb->height == 2);
    CHECK(gb != nullptr && gb->scroll_container && gb->scroll_height == 3 && gb->height == 2);
    CHECK(tb != nullptr && tb->scroll_container && tb->scroll_height >= 3 && tb->height == 2);
    CHECK(mb != nullptr && mb->scroll_container && mb->scroll_height >= 3 && mb->height == 2);
    if (flexn != nullptr) ps.scroll_offsets[flexn] = {0, 1};
    if (gridn != nullptr) ps.scroll_offsets[gridn] = {0, 1};
    if (multin != nullptr) ps.scroll_offsets[multin] = {0, 1};
    const RenderedPage shifted = layout_document(pc.doc, ps, "http://e/", 30, nullptr, {}, nullptr, 20);
    CHECK(line_with(shifted, "A") == -1);
    CHECK(line_with(shifted, "C") >= 0);
    CHECK(line_with(shifted, "G") >= 0);
  }
  {
    // Flex-item scroll container snap boxes expose alignment and child boxes.
    const PageContent pc = parse_page(
        "<!doctype html><html><head><style>html,body{margin:0;padding:0}"
        "#fl{display:flex;width:20ch}"
        "#box{width:20ch;height:3lh;overflow:auto;scroll-snap-type:y mandatory;"
        "overscroll-behavior:contain none;scrollbar-width:thin;scrollbar-color:#ff0000 #0000ff}"
        "#box div{height:2lh;scroll-snap-align:start}</style></head><body>"
        "<div id='fl'><div id='box'><div>S0</div><div>S1</div><div>S2</div></div></div></body></html>",
        "text/html; charset=utf-8");
    const Node* boxn = find_node_by_id(pc.doc.root.get(), "box");
    const Node* s1n = nullptr;
    if (boxn != nullptr) {
      int elem_index = 0;
      for (const auto& ch : boxn->children) {
        if (ch && ch->type == NodeType::Element) {
          if (elem_index == 1) { s1n = ch.get(); break; }
          ++elem_index;
        }
      }
    }
    PageState ps;
    const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 40, nullptr, {}, nullptr, 10);
    const BoxInfo* bb = nullptr;
    const BoxInfo* sb = nullptr;
    for (const BoxInfo& b : rp.boxes) {
      if (b.node == boxn) bb = &b;
      if (b.node == s1n) sb = &b;
    }
    CHECK(bb != nullptr && bb->scroll_container && bb->snap_y && bb->snap_mandatory_y);
    CHECK(bb != nullptr && bb->overscroll_contain_x && bb->overscroll_none_y);
    CHECK(bb != nullptr && bb->scrollbar_thin && bb->scrollbar_custom_color);
    CHECK(bb != nullptr && bb->height == 3 && bb->scroll_height == 6);
    CHECK(sb != nullptr && sb->snap_align_y == 1 && sb->y == 2);
    if (boxn != nullptr) ps.scroll_offsets[boxn] = {0, 2};
    const RenderedPage scrolled = layout_document(pc.doc, ps, "http://e/", 40, nullptr, {}, nullptr, 10);
    CHECK(!scrolled.lines.empty() && line_with(scrolled, "S1") >= 0);
    const std::string s0 = scrolled.lines.empty() ? std::string() : line_text(scrolled.lines[0]);
    CHECK(s0.find("\xE2\x96\x88") != std::string::npos || s0.find("\xE2\x94\x82") != std::string::npos);
  }
  {
    // Wide preformatted content records its real content width for horizontal
    // page scrolling and ScrollTimeline ranges.
    const PageContent pc = parse_page(
        "<!doctype html><html><body style='margin:0'><div style='width:160ch;white-space:pre'>"
        "LEFTAREA" + std::string(81, ' ') + "RIGHTAREA" + std::string(50, ' ') + "TAIL</div></body></html>",
        "text/html; charset=utf-8");
    PageState ps;
    const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 40, nullptr, {}, nullptr, 10);
    CHECK(rp.content_width >= 150);
  }
  {
    // Explicit scrollbar-width/color paints a character-cell thumb and track.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0'><div id='sb' style='width:5ch;height:2lh;overflow:auto;"
        "scrollbar-width:thin;scrollbar-color:#ff0000 #0000ff'>A<br>B<br>C<br>D</div></body>", 20);
    CHECK(!rp.lines.empty());
    const std::string txt = rp.lines.empty() ? std::string() : line_text(rp.lines[0]);
    CHECK(txt.find("\xE2\x96\x88") != std::string::npos || txt.find("\xE2\x94\x82") != std::string::npos);
  }
  {
    // Scroll snap and overscroll CSS values parse into computed style.
    const PageContent pc = parse_page(
        "<!doctype html><body style='margin:0'><div id='s' style=\"scroll-snap-type:x mandatory;"
        "scroll-snap-align:end start;scroll-snap-stop:always;overscroll-behavior:contain none;"
        "scrollbar-width:thin;scrollbar-color:#ff0000 #0000ff;scrollbar-gutter:stable both-edges;"
        "scroll-behavior:smooth;scroll-padding:1ch 2ch;scroll-margin:2ch 1ch\"></div></body>",
        "text/html; charset=utf-8");
    const Node* sn = find_node_by_id(pc.doc.root.get(), "s");
    CHECK(sn != nullptr);
    if (sn != nullptr) {
      ComputedStyle root = root_style();
      ComputedStyle st = ua_style(*sn, root);
      const std::string* inline_style = sn->attr("style");
      StyleSheet sheet;
      CascadeContext ctx;
      ctx.parent = &root;
      sheet.apply_cascade(*sn, st, ctx, inline_style != nullptr ? *inline_style : std::string_view{});
      CHECK(st.scroll_snap_axis == ScrollSnapAxis::X && st.scroll_snap_strictness == ScrollSnapStrictness::Mandatory);
      CHECK(st.scroll_snap_align_y == ScrollSnapAlignKind::End && st.scroll_snap_align_x == ScrollSnapAlignKind::Start);
      CHECK(st.scroll_snap_stop_always);
      CHECK(st.overscroll_x == OverscrollBehavior::Contain && st.overscroll_y == OverscrollBehavior::None);
      CHECK(st.scrollbar_width == ScrollbarWidth::Thin && !st.scrollbar_color_auto);
      CHECK(st.scrollbar_gutter == ScrollbarGutter::Stable && st.scrollbar_gutter_both);
      CHECK(st.scroll_behavior == ScrollBehavior::Smooth);
      CHECK(st.scroll_pad_top > 0 && st.scroll_pad_right > 0 && st.scroll_margin_top > 0);
    }
  }
}

void test_grid_named_lines_and_subgrid() {
  {
    const ComputedStyle st = style_with_css(
        "div { display:grid; grid-template-columns: [left] 4ch [mid] 4ch [right];"
        "grid-template-rows: [top] 1lh [bottom]; grid-column: mid / right; grid-row: top / bottom; }");
    CHECK(st.grid_columns.line_names.size() >= 3);
    if (st.grid_columns.line_names.size() >= 3) {
      CHECK(st.grid_columns.line_names[0].size() == 1 && st.grid_columns.line_names[0][0] == "left");
      CHECK(st.grid_columns.line_names[1].size() == 1 && st.grid_columns.line_names[1][0] == "mid");
      CHECK(st.grid_columns.line_names[2].size() == 1 && st.grid_columns.line_names[2][0] == "right");
    }
    CHECK(st.grid_column_start.kind == GridLine::Kind::Line && st.grid_column_start.name == "mid");
    CHECK(st.grid_column_end.kind == GridLine::Kind::Line && st.grid_column_end.name == "right");
    CHECK(st.grid_row_start.name == "top" && st.grid_row_end.name == "bottom");
  }
  {
    // Named line placement resolves named start/end and repeated occurrences.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0;font-family:monospace'>"
        "<div style='display:grid;width:12ch;grid-template-columns:[edge] 4ch [mid] 4ch [edge] 4ch [end]'>"
        "<div style='grid-column: edge 2 / end'>B</div>"
        "<div style='grid-column: edge 1 / mid'>A</div></div></body>", 20);
    maybe_dump("named-lines", rp);
    CHECK(line_at(rp, 0).find('A') == 0);
    CHECK(line_at(rp, 0).find('B') == 8);
  }
  {
    // Implicit area line names resolve <area>-start and <area>-end.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0;font-family:monospace'>"
        "<div style='display:grid;width:8ch;grid-template-columns:4ch 4ch;"
        "grid-template-areas:\"head head\" \"side main\"'>"
        "<div style='grid-column: main-start / main-end;grid-row: main-start / main-end'>M</div>"
        "<div style='grid-column: side-start / side-end;grid-row: side-start / side-end'>S</div></div></body>", 20);
    maybe_dump("area-lines", rp);
    CHECK(line_with(rp, "S") >= 0);
    const int si = line_with(rp, "S");
    if (si >= 0) CHECK(line_at(rp, si).find('S') == 0);
    const int mi = line_with(rp, "M");
    CHECK(mi >= 0);
    if (mi >= 0) CHECK(line_at(rp, mi).find('M') == 4);
    CHECK(mi == si);
  }
  {
    // Column subgrid reuses parent tracks and inherited gap.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0;font-family:monospace'>"
        "<div style='display:grid;width:9ch;column-gap:1ch;grid-template-columns:4ch 4ch'>"
        "<div style='display:grid;grid-template-columns:subgrid;grid-column:1 / span 2'>"
        "<div style='grid-column:1'>A</div><div style='grid-column:2'>B</div></div></div></body>", 20);
    maybe_dump("subgrid-cols", rp);
    const int ai = line_with(rp, "A");
    const int bi = line_with(rp, "B");
    CHECK(ai >= 0 && bi >= 0 && ai == bi);
    if (ai >= 0 && bi >= 0 && ai == bi) {
      CHECK(line_at(rp, ai).find('A') == 0);
      CHECK(line_at(rp, ai).find('B') == 5);
    }
  }
  {
    // Subgrid falls back safely when the parent is not a grid: the child
    // keeps its own normal block/grid content instead of disappearing.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style='margin:0'><div style='display:block'>"
        "<div style='display:grid;grid-template-columns:subgrid'><div>Z</div></div></div></body>", 20);
    CHECK(line_with(rp, "Z") >= 0);
  }
}

void test_border_box_fixed_height_fallback() {
  {
    // A border-box fixed height that is consumed by its border grows only
    // enough for the content row, not by the outer height again.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div id=\"b\" style=\"box-sizing:border-box;width:6ch;"
        "height:2lh;border:1px solid #ff0000\">A</div><div>B</div></body>",
        20);
    maybe_dump("border-box-height", rp);
    CHECK(rp.lines.size() == 4);
    CHECK(line_with(rp, "B") == 3);
    if (rp.lines.size() == 4) {
      CHECK(line_at(rp, 0).find("\xE2\x94\x8C") == 0);
      CHECK(line_at(rp, 1).find("A") != std::string::npos);
      CHECK(line_at(rp, 2).find("\xE2\x94\x94") == 0);
    }
    const Node* el = nullptr;
    const PageContent pc = parse_page(
        "<!doctype html><body style=\"margin:0\"><div id=\"b\" style=\"box-sizing:border-box;width:6ch;"
        "height:2lh;border:1px solid #ff0000\">A</div></body>", "text/html; charset=utf-8");
    el = find_node_by_id(pc.doc.root.get(), "b");
    PageState ps;
    const RenderedPage boxed = layout_document(pc.doc, ps, "http://e/", 20, nullptr, {}, nullptr, 24);
    int h = 0;
    for (const BoxInfo& b : boxed.boxes) if (b.node == el) h = b.height;
    CHECK(h == 3);
  }
  {
    // With vertical padding plus borders the grown content area is only the
    // line count, so the box is padding + border + content (5 rows), not 7.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div id=\"p\" style=\"box-sizing:border-box;width:10ch;"
        "height:3lh;padding:1lh;border:1px solid #ff0000\">A</div><div>B</div></body>",
        20);
    maybe_dump("border-box-height-padding", rp);
    CHECK(rp.lines.size() == 6);
    CHECK(line_with(rp, "B") == 5);
    if (rp.lines.size() == 6) CHECK(line_with(rp, "A") == 2);
  }
}

void test_float_percentage_widths_and_inline_block_projects() {
  const RenderedPage rp = layout_css(
      R"HTML(<!doctype html><body style="margin:0">
      <div style="width:100ch;overflow:hidden">
        <div class="side" style="float:left;width:35%;height:2lh">SIDEBAR TEXT</div>
        <div class="projects" style="display:inline-block;width:65%">
          <div class="proj" style="float:left;width:33%;height:3lh"><div class="txt" style="display:inline-block;max-width:65%">ALPHA BETA</div></div>
          <div class="proj" style="float:left;width:33%;height:3lh"><div class="txt" style="display:inline-block;max-width:65%">GAMMA DELTA</div></div>
          <div class="proj" style="float:left;width:33%;height:3lh"><div class="txt" style="display:inline-block;max-width:65%">EPSILON ZETA</div></div>
        </div>
      </div></body>)HTML",
      100);
  maybe_dump("float-percent-projects", rp);
  const int la = line_with(rp, "ALPHA BETA");
  const int lg = line_with(rp, "GAMMA DELTA");
  const int le = line_with(rp, "EPSILON ZETA");
  CHECK(la >= 0);
  CHECK(lg >= 0);
  CHECK(le >= 0);
  if (la >= 0) {
    const std::string row = line_at(rp, la);
    const size_t side = row.find("SIDEBAR TEXT");
    const size_t a = row.find("ALPHA BETA");
    const size_t g = row.find("GAMMA DELTA");
    const size_t e = row.find("EPSILON ZETA");
    CHECK(side != std::string::npos && a != std::string::npos && g != std::string::npos &&
          e != std::string::npos);
    CHECK(side < a && a < g && g < e);
  }
}

void test_inline_block_explicit_width_in_shrink_to_fit() {
  const int RED = rgb_to_xterm(255, 0, 0);
  const RenderedPage rp = layout_css(
      R"HTML(<!doctype html><body style="margin:0">
      <div style="width:40ch;text-align:center"><div style="display:inline-block"><span style="display:inline-block;width:22ch;height:1lh;background:#ff0000">W</span></div></div>
      </body>)HTML",
      40);
  maybe_dump("inline-block-width-shrink", rp);
  CHECK(rp.lines.size() >= 1);
  if (!rp.lines.empty()) {
    int first = -1, last = -1;
    for (int c = 0; c < 40; ++c) {
      if (bg_at(rp, 0, c) == RED) {
        if (first < 0) first = c;
        last = c;
      }
    }
    CHECK(first == 9);
    CHECK(last == 30);
  }
}

void test_input_honors_css_width() {
  const RenderedPage rp = layout_css(
      R"HTML(<!doctype html><body style="margin:0"><input style="width:30ch;box-sizing:border-box"></body>)HTML",
      40);
  maybe_dump("input-css-width", rp);
  CHECK(rp.lines.size() >= 1);
  if (!rp.lines.empty()) {
    CHECK(line_width(rp.lines[0]) == 30);
    CHECK(line_at(rp, 0).find('[') != std::string::npos);
    CHECK(line_at(rp, 0).find(']') != std::string::npos);
  }
}

void test_background_sprite_crop_position() {
  auto sprite = std::make_shared<btui::image::Image>();
  sprite->width = 16;
  sprite->height = 32;
  sprite->rgba.assign(static_cast<size_t>(sprite->width) * static_cast<size_t>(sprite->height) * 4, 0);
  for (int y = 0; y < sprite->height; ++y) {
    for (int x = 0; x < sprite->width; ++x) {
      const size_t p = (static_cast<size_t>(y) * static_cast<size_t>(sprite->width) + static_cast<size_t>(x)) * 4;
      if (y < 16) {
        sprite->rgba[p] = 255; sprite->rgba[p + 1] = 0; sprite->rgba[p + 2] = 0;
      } else {
        sprite->rgba[p] = 0; sprite->rgba[p + 1] = 255; sprite->rgba[p + 2] = 0;
      }
      sprite->rgba[p + 3] = 255;
    }
  }
  std::map<std::string, ImageResource> images;
  ImageResource res;
  res.image = sprite;
  images["http://e/sprite.png"] = res;
  PageState ps;
  const PageContent pc = parse_page(
      R"HTML(<!doctype html><body style="margin:0">
      <div style="width:16px;height:16px;background-image:url(sprite.png);background-repeat:no-repeat;background-position:0 -16px"></div>
      </body>)HTML",
      "text/html; charset=utf-8");
  const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 8, &images, ImageCellPixels{8, 16}, nullptr, 8);
  maybe_dump("bg-sprite-crop", rp);
  const int RED = rgb_to_xterm(255, 0, 0);
  const int GREEN = rgb_to_xterm(0, 255, 0);
  CHECK(rp.lines.size() >= 1);
  if (!rp.lines.empty()) {
    const btui::term::Style st = cell_style(rp, 0, 0);
    CHECK(st.fg.v != RED && st.bg.v != RED);
    CHECK(st.fg.v == GREEN || st.bg.v == GREEN);
  }
  // Vertical placement must use the actual cell pixel height (the default is
  // 18 px, not the 16 px legacy value) so centered sprites land on the right row.
  PageState ps_default;
  const PageContent pc_default = parse_page(
      R"HTML(<!doctype html><body style="margin:0">
      <div style="width:16px;height:36px;background-image:url(sprite.png);background-repeat:no-repeat;background-size:16px 16px;background-position:center"></div>
      </body>)HTML",
      "text/html; charset=utf-8");
  const RenderedPage rpd = layout_document(pc_default.doc, ps_default, "http://e/", 8, &images,
                                           ImageCellPixels{}, nullptr, 8);
  CHECK(rpd.lines.size() >= 2);
  if (rpd.lines.size() >= 2) {
    const btui::term::Style s0 = cell_style(rpd, 0, 0);
    const btui::term::Style s1 = cell_style(rpd, 1, 0);
    CHECK(s0.fg.v != RED && s0.bg.v != RED);
    CHECK(s1.fg.v == RED || s1.bg.v == RED);
  }
}

void test_visibility_and_opacity_box_painting() {
  const int RED = rgb_to_xterm(255, 0, 0);
  const int GREEN = rgb_to_xterm(0, 255, 0);
  const int BLUE = rgb_to_xterm(0, 0, 255);
  {
    // Hidden boxes keep their layout rows but paint no background, border or
    // outline glyphs.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"visibility:hidden;width:8ch;height:2lh;"
        "background:#ff0000;border:1px solid #0000ff;outline:1px solid #00ff00\">Hidden</div></body>",
        20);
    maybe_dump("visibility-hidden", rp);
    CHECK(rp.lines.size() == 4);
    CHECK(line_with(rp, "Hidden") == -1);
    for (int i = 0; i < static_cast<int>(rp.lines.size()); ++i) {
      CHECK(rtrim(line_at(rp, i)).empty());
      for (const PageRun& r : rp.lines[static_cast<size_t>(i)].runs) {
        CHECK(r.style.bg.v != RED);
        CHECK(r.style.fg.v != BLUE && r.style.fg.v != GREEN);
      }
    }
  }
  {
    // A visible descendant under a hidden parent does not inherit the hidden
    // parent's unpainted background.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"visibility:hidden;background:#ff0000\">"
        "Hidden<span style=\"visibility:visible;background:#00ff00\">Shown</span></div></body>",
        20);
    maybe_dump("visibility-child", rp);
    const int li = line_with(rp, "Shown");
    CHECK(li >= 0);
    CHECK(line_with(rp, "Hidden") == -1);
    bool saw_green = false;
    if (li >= 0) {
      for (const PageRun& r : rp.lines[static_cast<size_t>(li)].runs) {
        CHECK(r.style.bg.v != RED);
        if (r.text.find("Shown") != std::string::npos) {
          saw_green = r.style.bg.v == GREEN;
        }
      }
    }
    CHECK(saw_green);
  }
  {
    // opacity:0 boxes also keep layout space and paint no box decoration.
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"opacity:0;width:8ch;height:2lh;"
        "background:#ff0000;border:1px solid #0000ff\">Zero</div></body>",
        20);
    maybe_dump("opacity-zero", rp);
    CHECK(rp.lines.size() == 4);
    CHECK(line_with(rp, "Zero") == -1);
    for (int i = 0; i < static_cast<int>(rp.lines.size()); ++i) {
      CHECK(rtrim(line_at(rp, i)).empty());
      for (const PageRun& r : rp.lines[static_cast<size_t>(i)].runs) CHECK(r.style.bg.v != RED);
    }
  }
  {
    // A later opacity:1 declaration must be able to override opacity:0; the
    // zero rule must not leave the element permanently hidden.
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><html><head><style>
.a .x { opacity: 0; }
.b .x { opacity: 1; }
</style></head><body class="a b"><div class="x">Shown after override</div></body></html>)HTML",
        40);
    maybe_dump("opacity-override", rp);
    CHECK(line_with(rp, "Shown after override") >= 0);
  }
  {
    // opacity must not make visibility:hidden elements visible.
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="visibility:hidden;opacity:0;opacity:1">Still hidden</div></body>)HTML",
        40);
    maybe_dump("visibility-opacity-hidden", rp);
    CHECK(line_with(rp, "Still hidden") == -1);
  }
}

void test_inline_hit_target_nodes() {
  const std::string html =
      "<!doctype html><body style=\"margin:0\">"
      "<div id=outer>prefix <span id=tag onclick=\"x()\">SPAN</span> suffix</div>"
      "<div><span id=box style=\"display:inline-block;width:8ch;height:2lh\">X</span></div>"
      "</body>";
  PageState ps;
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 40);
  const Node* tag = find_node_by_id(pc.doc.root.get(), "tag");
  const Node* box = find_node_by_id(pc.doc.root.get(), "box");
  CHECK(tag != nullptr && box != nullptr);
  bool found_tag_text = false;
  for (const PageLine& ln : rp.lines) {
    for (const PageRun& r : ln.runs) {
      if (r.text.find("SPAN") != std::string::npos) {
        found_tag_text = true;
        CHECK(r.node == tag);
      }
    }
  }
  CHECK(found_tag_text);
  bool found_box = false;
  for (const BoxInfo& b : rp.boxes) {
    if (b.node == box) {
      found_box = true;
      CHECK(b.width >= 8);
      CHECK(b.height >= 2);
    }
  }
  CHECK(found_box);
}

void test_iframe_nested_layout() {
  const PageContent pc_outer = parse_page(
      "<!doctype html><body style=\"margin:0\"><p>OUTERTEXT</p>"
      "<iframe src=\"inner.html\" width=\"80\" height=\"54\"></iframe></body>",
      "text/html; charset=utf-8");
  const PageContent pc_inner = parse_page(
      "<!doctype html><body style=\"margin:0\"><p>INNERTEXT</p><a href=\"/clicked\">INLINK</a>"
      "<input id=\"cb\" type=\"checkbox\" name=\"c\"></body>",
      "text/html; charset=utf-8");
  PageState parent_state;
  PageState outer_state;
  PageState inner_state;
  std::map<std::string, std::string> empty_sheets;
  std::map<std::string, ImageResource> empty_images;
  FrameDocumentResolver resolver = [&](const Node*, const std::string& src, int, int,
                                       FrameDocumentView& out) {
    if (src == "http://e/outer.html") {
      out.doc = &pc_outer.doc;
      out.url = src;
      out.images = &empty_images;
      out.stylesheets = &empty_sheets;
      out.node_stylesheets = nullptr;
      out.state = &outer_state;
      out.loaded = true;
      return true;
    }
    if (src == "http://e/inner.html") {
      out.doc = &pc_inner.doc;
      out.url = src;
      out.images = &empty_images;
      out.stylesheets = &empty_sheets;
      out.node_stylesheets = nullptr;
      out.state = &inner_state;
      out.loaded = true;
      return true;
    }
    return false;
  };
  const PageContent pc_parent = parse_page(
      "<!doctype html><body style=\"margin:0\"><p>PARENTTEXT</p>"
      "<iframe src=\"outer.html\" width=\"160\" height=\"108\"></iframe></body>",
      "text/html; charset=utf-8");
  const RenderedPage rp = layout_document(pc_parent.doc, parent_state, "http://e/", 40, nullptr, {}, nullptr, 24,
                                          nullptr, 0, &resolver);
  CHECK(rp.lines.size() >= 7);
  bool saw_parent = false, saw_outer = false, saw_inner = false, saw_link = false;
  for (const PageLine& ln : rp.lines) {
    for (const PageRun& r : ln.runs) {
      if (r.text.find("PARENTTEXT") != std::string::npos) saw_parent = true;
      if (r.text.find("OUTERTEXT") != std::string::npos) saw_outer = true;
      if (r.text.find("INNERTEXT") != std::string::npos) saw_inner = true;
      if (r.text.find("INLINK") != std::string::npos && r.link >= 0 && r.link < static_cast<int>(rp.links.size())) {
        saw_link = true;
        CHECK(rp.links[static_cast<size_t>(r.link)].resolved == "http://e/clicked");
      }
    }
  }
  CHECK(saw_parent);
  CHECK(saw_outer);
  CHECK(saw_inner);
  CHECK(saw_link);
  CHECK(rp.frames.size() >= 2);
  const FrameInfo* outer = nullptr;
  const FrameInfo* inner = nullptr;
  for (const FrameInfo& f : rp.frames) {
    if (f.src == "http://e/outer.html") outer = &f;
    if (f.src == "http://e/inner.html") inner = &f;
  }
  CHECK(outer != nullptr && inner != nullptr);
  if (outer != nullptr && inner != nullptr) {
    CHECK(inner->x >= outer->x);
    CHECK(inner->y >= outer->y);
    CHECK(inner->width <= outer->width);
    CHECK(inner->height <= outer->height);
  }
  CHECK(rp.controls.size() == 1);
  if (!rp.controls.empty()) {
    CHECK(rp.controls[0].frame_owner != nullptr);
    CHECK(rp.controls[0].frame_owner == inner->owner);
    CHECK(rp.controls[0].frame_ctl == 0);
  }
}

void test_inline_iframe_flow() {
  const PageContent pc_inner = parse_page(
      "<!doctype html><body style=\"margin:0\">INNER</body>", "text/html; charset=utf-8");
  PageState inner_state;
  std::map<std::string, std::string> empty_sheets;
  std::map<std::string, ImageResource> empty_images;
  FrameDocumentResolver resolver = [&](const Node*, const std::string& src, int, int,
                                       FrameDocumentView& out) {
    out.doc = &pc_inner.doc;
    out.url = src;
    out.images = &empty_images;
    out.stylesheets = &empty_sheets;
    out.node_stylesheets = nullptr;
    out.state = &inner_state;
    out.loaded = true;
    return true;
  };
  // A one-row iframe stays in the inline flow between its surrounding text
  // instead of flushing to its own block rows.
  const PageContent pc_parent = parse_page(
      "<!doctype html><body style=\"margin:0\"><p style=\"margin:0\">"
      "before <iframe src=\"inner.html\" style=\"width:12ch;height:1lh;border:0;margin:0;"
      "padding:0\"></iframe> after</p></body>",
      "text/html; charset=utf-8");
  PageState parent_state;
  const RenderedPage rp = layout_document(pc_parent.doc, parent_state, "http://e/", 80, nullptr, {}, nullptr, 10,
                                          nullptr, 0, &resolver);
  const int before_row = line_with(rp, "before");
  const int inner_row = line_with(rp, "INNER");
  const int after_row = line_with(rp, "after");
  CHECK(before_row >= 0);
  CHECK(inner_row == before_row);
  CHECK(after_row == before_row);
  if (before_row >= 0) {
    CHECK(col_of(rp, before_row, "INNER") > col_of(rp, before_row, "before"));
    CHECK(col_of(rp, before_row, "after") > col_of(rp, before_row, "INNER"));
  }
  CHECK(rp.frames.size() == 1);
  if (!rp.frames.empty()) {
    CHECK(rp.frames[0].x == col_of(rp, 0, "INNER"));
    CHECK(rp.frames[0].y == inner_row);
  }
}

void test_grid_implicit_auto_columns_shrink() {
  // A display:grid box without grid-template-columns has one implicit auto
  // column.  Its max-content width must not overflow the grid container when
  // nested inside a narrow column (BBC card grids); otherwise the text runs
  // across neighbouring columns.
  const RenderedPage rp = layout_css(
      "<!doctype html><head><style>body{margin:0}"
      ".outer{display:grid;width:100ch;grid-template-columns:repeat(3,1fr);column-gap:2ch}"
      ".inner{display:grid;gap:1lh}"
      "</style></head><body><div class=\"outer\"><div>LEFT</div><div>MIDDLE</div>"
      "<div><div class=\"inner\">The attacks took place as a large prisoner exchange between Moscow and Kyiv "
      "was due to be carried out.</div></div></div></body>",
      120);
  const int row = line_with(rp, "The attacks");
  const int carried = line_with(rp, "carried");
  CHECK(row >= 0);
  CHECK(carried > row);
  for (const PageLine& ln : rp.lines) CHECK(line_width(ln) <= 100);
}

void test_revert_through_var() {
  const ComputedStyle base = style_with_css("");
  const ComputedStyle st = style_with_css(
      "div { --r: revert; color: #00ff00; color: var(--r); }");
  CHECK(st.fg.v == base.fg.v);
  const ComputedStyle all = style_with_css(
      "div { --r: revert-layer; color: #00ff00; all: var(--r); }");
  CHECK(all.fg.v == base.fg.v);
}

}  // namespace

int main() {
  test_clip_path_path();
  test_outline_variants_and_offset();
  test_flex_baseline();
  test_collapsed_border_conflicts();
  test_text_wrap_scoring();
  test_replaced_aspect_ratio_and_svg_fit();
  test_background_layers_and_geometry();
  test_gradient_interpolation_and_light_dark();
  test_filters_blend_and_backdrop();
  test_mask_geometry_composite_and_mode();
  test_clip_path_shape_and_round();
  test_layout_gaps_table_columns_grid_fit_caption_and_multicol();
  test_css_wide_keywords_and_shorthands();
  test_fixed_and_sticky_scroll_offsets();
  test_scroll_compose_reuses_layers();
  test_inline_hit_target_nodes();
  test_iframe_nested_layout();
  test_inline_iframe_flow();
  test_grid_implicit_auto_columns_shrink();
  test_revert_through_var();
  test_motion_timelines_pseudos_and_fonts();
  test_scroll_features();
  test_grid_named_lines_and_subgrid();
  test_visibility_and_opacity_box_painting();
  test_float_percentage_widths_and_inline_block_projects();
  test_inline_block_explicit_width_in_shrink_to_fit();
  test_background_sprite_crop_position();
  test_input_honors_css_width();
  test_border_box_fixed_height_fallback();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
