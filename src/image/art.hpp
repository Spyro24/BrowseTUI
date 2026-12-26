#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image/png.hpp"
#include "term/screen.hpp"

namespace btui::image {

// One terminal cell of half-block art: U+2580 (upper half block) with the
// upper pixel as foreground and the lower pixel as background, U+2584 (lower
// half block) when only the lower pixel is opaque, or a space when neither is.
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
// max_rows rows, keeping the pixel aspect ratio (each cell holds two pixels
// vertically). Pixels are averaged in premultiplied alpha while shrinking.
Art render_halfblock(const Image& img, int max_cols, int max_rows = 0);

// Monochrome braille art (2x4 dots per cell) for plain-text output such as
// --dump: dark pixels become dots, light/transparent pixels stay blank.
std::string render_braille(const Image& img, int max_cols = 60, int max_rows = 120);

}  // namespace btui::image
