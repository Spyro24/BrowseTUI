#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image/png.hpp"
#include "term/screen.hpp"

namespace btui::image {

// Limits for inline image art so a picture never crowds out the page text.
inline constexpr int kMaxImageCols = 40;
inline constexpr int kMaxImageRows = 16;

// One terminal cell of character art: a printable ASCII glyph from a
// luminance ramp (dark pixels get dense glyphs, light ones sparse glyphs) in
// the sampled colour, over the terminal's default background. Transparent
// cells and white pixels are plain spaces with the default colours.
struct ArtCell {
  char32_t ch = U' ';
  term::Color fg{};
  term::Color bg{};
};

struct Art {
  int cols = 0;
  int rows = 0;
  std::vector<ArtCell> cells;  // rows * cols

  bool empty() const { return cols <= 0 || rows <= 0; }
  const ArtCell& at(int x, int y) const { return cells[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)]; }
};

// Scales img down (never up) to fit max_cols columns and, when max_rows > 0,
// max_rows rows, keeping the aspect ratio of character cells (about twice as
// tall as wide: one column per pixel, two pixel rows per cell row). Each cell
// is one premultiplied box-averaged sample: opaque samples (alpha >= 128)
// become a glyph from the ramp "@%#*+=-:. " (dark to light) in the sample's
// xterm colour, transparent samples stay blank.
Art render_ascii(const Image& img, int max_cols, int max_rows = 0);

// Monochrome braille art (2x4 dots per cell) for plain-text output such as
// --dump: dark pixels become dots, light/transparent pixels stay blank.
std::string render_braille(const Image& img, int max_cols = 60, int max_rows = 120);

}  // namespace btui::image
