// Focused layout/painting regression tests (clip-path path(), outlines,
// flex baselines, collapsed table borders, text-wrap scoring, replaced sizes
// and inline SVG object-fit). Built as btui_css_layout_test, run via CTest.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "html/layout.hpp"
#include "html/page.hpp"
#include "html/parser.hpp"
#include "html/style.hpp"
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

  const std::string sticky_html =
      "<!doctype html><body style=\"margin:0\"><div style=\"height:10lh\"></div>"
      "<div style=\"position:sticky;top:1lh\">STICK</div><div style=\"height:8lh\"></div></body>";
  const RenderedPage s0 = layout_css_scroll(sticky_html, 20, 10, 0);
  const RenderedPage s12 = layout_css_scroll(sticky_html, 20, 10, 12);
  maybe_dump("sticky-0", s0);
  maybe_dump("sticky-12", s12);
  CHECK(line_with(s0, "STICK") == 10);
  CHECK(line_with(s12, "STICK") == 13);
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
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
