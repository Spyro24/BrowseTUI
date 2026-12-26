#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image/png.hpp"
#include "term/screen.hpp"

namespace btui::image {

// One terminal cell of character art. The renderer samples each cell on an
// 8x8 grid, tries every Unicode block-element glyph (quadrants, halves,
// one-eighth bars and shades) plus every printable ASCII glyph (0x21..0x7E
// with fractional coverage masks) and keeps the glyph plus foreground and
// background colours that best recreate the samples. Transparent cells stay
// blank with the terminal default colours.
struct ArtCell {
  char32_t ch = U' ';
  term::Color fg{};  // foreground (ink) colour
  term::Color bg{};  // background colour (-1 = terminal default)
};

struct Art {
  int cols = 0;
  int rows = 0;
  std::vector<ArtCell> cells;  // rows * cols

  bool empty() const { return cols <= 0 || rows <= 0; }
  const ArtCell& at(int x, int y) const { return cells[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)]; }
};

// How to draw an image on the character grid. A cell is cell_w x cell_h
// screen pixels (8 x 18 by default), so the image occupies its real pixel
// size on screen: one image pixel is one screen pixel. disp_w / disp_h give
// the display size in screen pixels (e.g. from HTML width/height attributes);
// 0 means the image's intrinsic width/height. The result is scaled down
// (never up) to fit max_cols columns, or max_rows rows when max_rows > 0.
struct ArtSpec {
  int max_cols = 80;
  int max_rows = 0;  // 0 = no row limit
  int cell_w = 8;
  int cell_h = 18;
  int disp_w = 0;
  int disp_h = 0;
};

// Renders img on a character grid of ceil(px_w / cell_w) columns by
// ceil(px_h / cell_h) rows (before any shrink to fit). Each cell samples an
// 8x8 block of the image (box-filtered), tests every block-element and
// printable ASCII glyph with its best foreground/background colours, and
// draws the lowest-error glyph. Partially transparent cells match the glyph
// ink coverage to the alpha mask and keep the default background; fully
// transparent cells stay blank.
Art render_ascii(const Image& img, const ArtSpec& spec);

// Monochrome braille art (2x4 dots per cell) for plain-text output such as
// --dump: dark pixels become dots, light/transparent pixels stay blank.
std::string render_braille(const Image& img, int max_cols = 60, int max_rows = 120);

}  // namespace btui::image
