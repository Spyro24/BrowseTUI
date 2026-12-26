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

// One quadrant-block glyph for each of the 16 possible 2x2 bit patterns.
// Bit 0 = top-left, bit 1 = top-right, bit 2 = bottom-left, bit 3 = bottom-right.
char32_t quadrant_glyph(unsigned mask) {
  static constexpr char32_t kGlyphs[16] = {
      U' ',     U'\x2598', U'\x259D', U'\x2580', U'\x2596', U'\x258C', U'\x259E', U'\x259B',
      U'\x2597', U'\x259A', U'\x2590', U'\x259C', U'\x2584', U'\x2599', U'\x259F', U'\x2588',
  };
  return kGlyphs[mask & 15u];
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
  // Two samples per cell horizontally and vertically for the quadrant glyph.
  const int sw = cols * 2;
  const int sh = rows * 2;
  std::vector<uint8_t> scaled;
  scale_rgba(img, sw, sh, scaled);
  art.cols = cols;
  art.rows = rows;
  art.cells.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
  for (int y = 0; y < rows; ++y) {
    for (int x = 0; x < cols; ++x) {
      ArtCell& cell = art.cells[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)];
      // Sub-pixel order: top-left, top-right, bottom-left, bottom-right.
      int rgb[4][3] = {};
      bool opaque[4] = {};
      int opaque_mask = 0;
      int opaque_count = 0;
      long sum_r = 0, sum_g = 0, sum_b = 0;
      for (int sy = 0; sy < 2; ++sy) {
        for (int sx = 0; sx < 2; ++sx) {
          const int i = sy * 2 + sx;
          const uint8_t* p = &scaled[(static_cast<size_t>(y * 2 + sy) * static_cast<size_t>(sw) +
                                      static_cast<size_t>(x * 2 + sx)) * 4];
          rgb[i][0] = p[0];
          rgb[i][1] = p[1];
          rgb[i][2] = p[2];
          opaque[i] = p[3] >= 128;
          if (opaque[i]) {
            opaque_mask |= 1 << i;
            ++opaque_count;
            sum_r += p[0];
            sum_g += p[1];
            sum_b += p[2];
          }
        }
      }
      if (opaque_count == 0) continue;  // fully transparent: default blank cell
      if (opaque_count < 4) {
        // Keep transparent quadrants on the default background; all opaque
        // quadrants share one averaged ink colour.
        cell.ch = quadrant_glyph(static_cast<unsigned>(opaque_mask));
        const uint8_t avg[3] = {static_cast<uint8_t>(sum_r / opaque_count), static_cast<uint8_t>(sum_g / opaque_count),
                                static_cast<uint8_t>(sum_b / opaque_count)};
        cell.fg = xterm_of(avg);
        cell.bg = term::Color{-1};
        continue;
      }
      const bool same = rgb[0][0] == rgb[1][0] && rgb[0][0] == rgb[2][0] && rgb[0][0] == rgb[3][0] &&
                        rgb[0][1] == rgb[1][1] && rgb[0][1] == rgb[2][1] && rgb[0][1] == rgb[3][1] &&
                        rgb[0][2] == rgb[1][2] && rgb[0][2] == rgb[2][2] && rgb[0][2] == rgb[3][2];
      if (same) {
        cell.ch = quadrant_glyph(15);
        const uint8_t same_rgb[3] = {static_cast<uint8_t>(rgb[0][0]), static_cast<uint8_t>(rgb[0][1]),
                                     static_cast<uint8_t>(rgb[0][2])};
        cell.fg = xterm_of(same_rgb);
        cell.bg = cell.fg;
        continue;
      }
      // Pick the quadrant mask whose two colour groups (ink/foreground vs
      // background) minimise squared RGB error over the four samples.
      double best_err = 1e300;
      unsigned best_mask = 15;
      int best_fg[3] = {rgb[0][0], rgb[0][1], rgb[0][2]};
      int best_bg[3] = {rgb[0][0], rgb[0][1], rgb[0][2]};
      for (unsigned mask = 1; mask < 15; ++mask) {
        long fr = 0, fg = 0, fb = 0, br = 0, bg = 0, bb = 0;
        int nf = 0;
        for (int i = 0; i < 4; ++i) {
          if (mask & (1u << i)) {
            fr += rgb[i][0];
            fg += rgb[i][1];
            fb += rgb[i][2];
            ++nf;
          } else {
            br += rgb[i][0];
            bg += rgb[i][1];
            bb += rgb[i][2];
          }
        }
        const int nb = 4 - nf;
        const double fmr = static_cast<double>(fr) / nf;
        const double fmg = static_cast<double>(fg) / nf;
        const double fmb = static_cast<double>(fb) / nf;
        const double bmr = static_cast<double>(br) / nb;
        const double bmg = static_cast<double>(bg) / nb;
        const double bmb = static_cast<double>(bb) / nb;
        double err = 0.0;
        for (int i = 0; i < 4; ++i) {
          const bool on = (mask & (1u << i)) != 0;
          const double dr = static_cast<double>(rgb[i][0]) - (on ? fmr : bmr);
          const double dg = static_cast<double>(rgb[i][1]) - (on ? fmg : bmg);
          const double db = static_cast<double>(rgb[i][2]) - (on ? fmb : bmb);
          err += dr * dr + dg * dg + db * db;
        }
        if (err < best_err - 1e-9) {
          best_err = err;
          best_mask = mask;
          best_fg[0] = static_cast<int>(std::lround(fmr));
          best_fg[1] = static_cast<int>(std::lround(fmg));
          best_fg[2] = static_cast<int>(std::lround(fmb));
          best_bg[0] = static_cast<int>(std::lround(bmr));
          best_bg[1] = static_cast<int>(std::lround(bmg));
          best_bg[2] = static_cast<int>(std::lround(bmb));
        }
      }
      const uint8_t fg_rgb[3] = {static_cast<uint8_t>(best_fg[0]), static_cast<uint8_t>(best_fg[1]),
                                 static_cast<uint8_t>(best_fg[2])};
      const uint8_t bg_rgb[3] = {static_cast<uint8_t>(best_bg[0]), static_cast<uint8_t>(best_bg[1]),
                                 static_cast<uint8_t>(best_bg[2])};
      cell.ch = quadrant_glyph(best_mask);
      cell.fg = xterm_of(fg_rgb);
      cell.bg = xterm_of(bg_rgb);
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
