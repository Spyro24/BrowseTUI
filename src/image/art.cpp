#include "image/art.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

#include "html/style.hpp"
#include "term/screen.hpp"

namespace btui::image {

namespace {

// Fits a w x h image into max_w x max_h pixels without upscaling and without
// distorting the aspect ratio. max_h <= 0 means no height limit.
void fit_dims(int w, int h, int max_w, int max_h, int& tw, int& th) {
  tw = std::max(1, w);
  th = std::max(1, h);
  if (max_w < 1) max_w = 1;
  double scale = 1.0;
  if (w > max_w) scale = std::min(scale, static_cast<double>(max_w) / static_cast<double>(w));
  if (max_h > 0 && h > max_h) scale = std::min(scale, static_cast<double>(max_h) / static_cast<double>(h));
  if (scale < 1.0) {
    tw = static_cast<int>(std::llround(static_cast<double>(w) * scale));
    th = static_cast<int>(std::llround(static_cast<double>(h) * scale));
  }
  tw = std::clamp(tw, 1, max_w);
  if (max_h > 0) th = std::clamp(th, 1, max_h);
}

// Box-filter downscale to tw x th RGBA8 (premultiplied averaging). Copies the
// pixels unchanged when the dimensions match.
void scale_rgba(const Image& img, int tw, int th, std::vector<uint8_t>& out) {
  const size_t sw = static_cast<size_t>(img.width);
  const size_t sh = static_cast<size_t>(img.height);
  if (tw == img.width && th == img.height) {
    out = img.rgba;
    return;
  }
  out.assign(static_cast<size_t>(tw) * static_cast<size_t>(th) * 4, 0);
  for (int ty = 0; ty < th; ++ty) {
    const size_t y0 = static_cast<size_t>(ty) * sh / static_cast<size_t>(th);
    size_t y1 = (static_cast<size_t>(ty) + 1) * sh / static_cast<size_t>(th);
    if (y1 <= y0) y1 = y0 + 1;
    if (y1 > sh) y1 = sh;
    for (int tx = 0; tx < tw; ++tx) {
      const size_t x0 = static_cast<size_t>(tx) * sw / static_cast<size_t>(tw);
      size_t x1 = (static_cast<size_t>(tx) + 1) * sw / static_cast<size_t>(tw);
      if (x1 <= x0) x1 = x0 + 1;
      if (x1 > sw) x1 = sw;
      uint64_t sr = 0, sg = 0, sb = 0, sa = 0, n = 0;
      for (size_t y = y0; y < y1; ++y) {
        for (size_t x = x0; x < x1; ++x) {
          const uint8_t* p = &img.rgba[(y * sw + x) * 4];
          const uint64_t a = p[3];
          sr += static_cast<uint64_t>(p[0]) * a;
          sg += static_cast<uint64_t>(p[1]) * a;
          sb += static_cast<uint64_t>(p[2]) * a;
          sa += a;
          ++n;
        }
      }
      uint8_t* d = &out[(static_cast<size_t>(ty) * static_cast<size_t>(tw) + static_cast<size_t>(tx)) * 4];
      if (sa > 0) {
        d[0] = static_cast<uint8_t>(sr / sa);
        d[1] = static_cast<uint8_t>(sg / sa);
        d[2] = static_cast<uint8_t>(sb / sa);
        d[3] = static_cast<uint8_t>(sa / n);
      } else {
        d[0] = d[1] = d[2] = d[3] = 0;
      }
    }
  }
}

term::Color xterm_of(const uint8_t* rgb) {
  return term::Color{html::rgb_to_xterm(rgb[0], rgb[1], rgb[2])};
}

}  // namespace

Art render_ascii(const Image& img, const ArtSpec& spec) {
  Art art;
  if (img.empty() || img.rgba.size() != static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4) return art;
  if (spec.max_cols < 1) return art;
  const int cell_w = std::max(1, spec.cell_w);
  const int cell_h = std::max(1, spec.cell_h);
  const int px_w = spec.disp_w > 0 ? spec.disp_w : img.width;
  const int px_h = spec.disp_h > 0 ? spec.disp_h : img.height;
  // Real pixel size: one image pixel is one screen pixel, so the image covers
  // ceil(px_w / cell_w) columns and ceil(px_h / cell_h) rows of cells.
  const double nat_cols = static_cast<double>(std::max(1, (px_w + cell_w - 1) / cell_w));
  const double nat_rows = static_cast<double>(std::max(1, (px_h + cell_h - 1) / cell_h));
  double scale = std::min(1.0, static_cast<double>(spec.max_cols) / nat_cols);
  if (spec.max_rows > 0) scale = std::min(scale, static_cast<double>(spec.max_rows) / nat_rows);
  const int cols = std::clamp(static_cast<int>(std::lround(nat_cols * scale)), 1, spec.max_cols);
  int rows = std::max(1, static_cast<int>(std::lround(nat_rows * scale)));
  if (spec.max_rows > 0) rows = std::min(rows, spec.max_rows);
  std::vector<uint8_t> scaled;
  scale_rgba(img, cols, rows, scaled);
  static constexpr char kRamp[] = "@%#*+=-:. ";  // dark (dense) to light (sparse)
  constexpr int kRampLen = 10;
  art.cols = cols;
  art.rows = rows;
  art.cells.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
  for (int y = 0; y < rows; ++y) {
    for (int x = 0; x < cols; ++x) {
      const uint8_t* p = &scaled[(static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)) * 4];
      ArtCell& cell = art.cells[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)];
      if (p[3] < 128) continue;  // transparent: default blank cell
      const uint32_t lum = (299u * p[0] + 587u * p[1] + 114u * p[2]) / 1000u;
      const int idx = static_cast<int>(lum * static_cast<uint32_t>(kRampLen - 1) / 255u);
      cell.ch = static_cast<char32_t>(static_cast<unsigned char>(kRamp[idx]));
      if (cell.ch != U' ') cell.fg = xterm_of(p);
    }
  }
  return art;
}

std::string render_braille(const Image& img, int max_cols, int max_rows) {
  if (img.empty() || img.rgba.size() != static_cast<size_t>(img.width) * static_cast<size_t>(img.height) * 4) return {};
  if (max_cols < 1) return {};
  int tw = 0, th = 0;
  fit_dims(img.width, img.height, max_cols * 2, max_rows > 0 ? max_rows * 4 : 0, tw, th);
  std::vector<uint8_t> scaled;
  scale_rgba(img, tw, th, scaled);
  const int cols = (tw + 1) / 2;
  const int rows = (th + 3) / 4;
  bool any = false;
  std::string out;
  // Braille dot bits by sub-cell position (x in 0..1, y in 0..3).
  static constexpr uint8_t kDots[4][2] = {{0x01, 0x08}, {0x02, 0x10}, {0x04, 0x20}, {0x40, 0x80}};
  std::string line;
  for (int cy = 0; cy < rows; ++cy) {
    line.clear();
    for (int cx = 0; cx < cols; ++cx) {
      uint8_t mask = 0;
      for (int sy = 0; sy < 4; ++sy) {
        for (int sx = 0; sx < 2; ++sx) {
          const int px = cx * 2 + sx;
          const int py = cy * 4 + sy;
          if (px >= tw || py >= th) continue;
          const uint8_t* p = &scaled[(static_cast<size_t>(py) * static_cast<size_t>(tw) + static_cast<size_t>(px)) * 4];
          // Composite over white, then treat dark pixels as dots.
          const uint32_t a = p[3];
          const uint32_t r = (uint32_t(p[0]) * a + 255u * (255u - a)) / 255u;
          const uint32_t g = (uint32_t(p[1]) * a + 255u * (255u - a)) / 255u;
          const uint32_t b = (uint32_t(p[2]) * a + 255u * (255u - a)) / 255u;
          const uint32_t lum = (299u * r + 587u * g + 114u * b) / 1000u;
          if (lum < 128u) mask = static_cast<uint8_t>(mask | kDots[sy][sx]);
        }
      }
      if (mask == 0) {
        line.push_back(' ');
      } else {
        any = true;
        term::append_utf8(line, 0x2800 + mask);
      }
    }
    while (!line.empty() && line.back() == ' ') line.pop_back();
    out += line;
    out.push_back('\n');
  }
  if (!any) return {};
  return out;
}

}  // namespace btui::image
