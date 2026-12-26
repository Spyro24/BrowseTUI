#include "image/art.hpp"

#include <algorithm>
#include <array>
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

// Each terminal cell is sampled on an 8x8 grid so one-eighth block glyphs and
// shade patterns can be matched directly against the image.
constexpr int kSamples = 8;
constexpr int kSampleCount = kSamples * kSamples;

int quantize_color(int r, int g, int b) {
  return html::rgb_to_xterm(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b, 0, 255));
}

int quantize_mean(long long sr, long long sg, long long sb, int n) {
  const double inv = 1.0 / static_cast<double>(n);
  return quantize_color(static_cast<int>(std::lround(static_cast<double>(sr) * inv)),
                        static_cast<int>(std::lround(static_cast<double>(sg) * inv)),
                        static_cast<int>(std::lround(static_cast<double>(sb) * inv)));
}

struct Glyph {
  char32_t ch = U' ';
  std::array<uint8_t, kSampleCount> ink{};
  double shade = -1.0;  // uniform coverage for shade glyphs; -1 = binary mask
};

std::vector<Glyph> make_glyphs() {
  std::vector<Glyph> glyphs;
  auto add_binary = [&glyphs](char32_t ch, auto inside) {
    Glyph g;
    g.ch = ch;
    for (int y = 0; y < kSamples; ++y) {
      for (int x = 0; x < kSamples; ++x) {
        g.ink[static_cast<size_t>(y * kSamples + x)] = inside(x, y) ? 1 : 0;
      }
    }
    glyphs.push_back(g);
  };

  // Full block first: uniform cells tie with other masks, so keep the simple
  // solid glyph.
  add_binary(U'\x2588', [](int, int) { return true; });

  // Quadrant and half blocks. Bit 0 = top-left, 1 = top-right, 2 = bottom-left,
  // 3 = bottom-right. Numeric order puts upper/left forms before opposite ones.
  static constexpr char32_t kQuadrants[16] = {
      U' ',     U'\x2598', U'\x259D', U'\x2580', U'\x2596', U'\x258C', U'\x259E', U'\x259B',
      U'\x2597', U'\x259A', U'\x2590', U'\x259C', U'\x2584', U'\x2599', U'\x259F', U'\x2588',
  };
  for (unsigned mask = 1; mask < 15; ++mask) {
    add_binary(kQuadrants[mask], [mask](int x, int y) {
      const int q = (y < kSamples / 2 ? 0 : 2) + (x < kSamples / 2 ? 0 : 1);
      return ((mask >> q) & 1u) != 0;
    });
  }

  // Upper one-eighth block.
  add_binary(U'\x2594', [](int, int y) { return y == 0; });

  // Lower one-eighth to seven-eighths bars (skip the half and full blocks
  // already present in the quadrant set).
  struct Fraction {
    char32_t ch;
    int k;
  };
  static constexpr Fraction kLower[] = {
      {U'\x2581', 1}, {U'\x2582', 2}, {U'\x2583', 3}, {U'\x2585', 5}, {U'\x2586', 6}, {U'\x2587', 7},
  };
  for (const Fraction& f : kLower) {
    add_binary(f.ch, [f](int, int y) { return y >= kSamples - f.k; });
  }

  // Right one-eighth block before the left fractional bars: complementary
  // shapes tie, and the narrow right bar is the clearer match for a right edge.
  add_binary(U'\x2595', [](int x, int) { return x == kSamples - 1; });
  static constexpr Fraction kLeft[] = {
      {U'\x258F', 1}, {U'\x258E', 2}, {U'\x258D', 3}, {U'\x258B', 5}, {U'\x258A', 6}, {U'\x2589', 7},
  };
  for (const Fraction& f : kLeft) {
    add_binary(f.ch, [f](int x, int) { return x < f.k; });
  }

  // Shade glyphs: dithered masks for opaque cells and uniform coverage for
  // semi-transparent cells.
  auto add_shade = [&glyphs](char32_t ch, double p, int pattern) {
    Glyph g;
    g.ch = ch;
    g.shade = p;
    for (int y = 0; y < kSamples; ++y) {
      for (int x = 0; x < kSamples; ++x) {
        bool inked = false;
        if (pattern == 0) {
          inked = (x % 2 == 0) && (y % 2 == 0);  // 25% light dots
        } else if (pattern == 1) {
          inked = ((x + y) % 2 == 0);  // 50% checker
        } else {
          inked = !((x % 2 == 0) && (y % 2 == 0));  // 75% dense dots
        }
        g.ink[static_cast<size_t>(y * kSamples + x)] = inked ? 1 : 0;
      }
    }
    glyphs.push_back(g);
  };
  add_shade(U'\x2591', 0.25, 0);
  add_shade(U'\x2592', 0.5, 1);
  add_shade(U'\x2593', 0.75, 2);
  return glyphs;
}

const std::vector<Glyph>& block_glyphs() {
  static const std::vector<Glyph> glyphs = make_glyphs();
  return glyphs;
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
  // Eight samples per cell in each direction: enough for one-eighth bars and
  // shade dither patterns.
  const int sw = cols * kSamples;
  const int sh = rows * kSamples;
  std::vector<uint8_t> scaled;
  scale_rgba(img, sw, sh, scaled);
  art.cols = cols;
  art.rows = rows;
  art.cells.resize(static_cast<size_t>(cols) * static_cast<size_t>(rows));
  const std::vector<Glyph>& glyphs = block_glyphs();
  const std::array<html::XtermRgb, 256>& palette = html::xterm_palette();
  for (int y = 0; y < rows; ++y) {
    for (int x = 0; x < cols; ++x) {
      ArtCell& cell = art.cells[static_cast<size_t>(y) * static_cast<size_t>(cols) + static_cast<size_t>(x)];
      int sr[kSampleCount] = {};
      int sg[kSampleCount] = {};
      int sb[kSampleCount] = {};
      int sa[kSampleCount] = {};
      int min_alpha = 255;
      int max_alpha = 0;
      for (int sy = 0; sy < kSamples; ++sy) {
        for (int sx = 0; sx < kSamples; ++sx) {
          const int i = sy * kSamples + sx;
          const uint8_t* p = &scaled[(static_cast<size_t>(y * kSamples + sy) * static_cast<size_t>(sw) +
                                      static_cast<size_t>(x * kSamples + sx)) * 4];
          sr[i] = p[0];
          sg[i] = p[1];
          sb[i] = p[2];
          sa[i] = p[3];
          min_alpha = std::min(min_alpha, sa[i]);
          max_alpha = std::max(max_alpha, sa[i]);
        }
      }
      if (max_alpha == 0) continue;  // fully transparent: default blank cell

      if (min_alpha >= 250) {
        // Fully opaque cell: try every block glyph as a two-colour split. The
        // glyph's inked samples use the foreground colour, the rest use the
        // background colour. Pick the split with the smallest palette error.
        double best_err = 1e300;
        char32_t best_ch = U' ';
        int best_fg = -1;
        int best_bg = -1;
        for (const Glyph& g : glyphs) {
          long long fr = 0, fg = 0, fb = 0, br = 0, bg = 0, bb = 0;
          int nf = 0;
          for (int i = 0; i < kSampleCount; ++i) {
            if (g.ink[static_cast<size_t>(i)] != 0) {
              fr += sr[i];
              fg += sg[i];
              fb += sb[i];
              ++nf;
            } else {
              br += sr[i];
              bg += sg[i];
              bb += sb[i];
            }
          }
          if (nf == 0) continue;
          int fg_idx = 0;
          int bg_idx = 0;
          if (nf == kSampleCount) {
            // Full block: no background samples; use one colour for both.
            fg_idx = quantize_mean(fr, fg, fb, nf);
            bg_idx = fg_idx;
          } else {
            fg_idx = quantize_mean(fr, fg, fb, nf);
            bg_idx = quantize_mean(br, bg, bb, kSampleCount - nf);
          }
          const html::XtermRgb& fgc = palette[static_cast<size_t>(fg_idx)];
          const html::XtermRgb& bgc = palette[static_cast<size_t>(bg_idx)];
          long long err = 0;
          for (int i = 0; i < kSampleCount; ++i) {
            const html::XtermRgb& ref = g.ink[static_cast<size_t>(i)] != 0 ? fgc : bgc;
            err += html::xterm_color_error(sr[i], sg[i], sb[i], ref);
          }
          if (static_cast<double>(err) < best_err) {
            best_err = static_cast<double>(err);
            best_ch = g.ch;
            best_fg = fg_idx;
            best_bg = bg_idx;
          }
        }
        cell.ch = best_ch;
        cell.fg = term::Color{best_fg};
        cell.bg = term::Color{best_bg};
        continue;
      }

      // Partially transparent cell: keep the default background and choose the
      // glyph whose ink coverage and ink colour best match the samples. Shades
      // supply uniform 25/50/75% coverage for semi-transparent cells.
      constexpr double kMaxColorError = 9.0 * 255.0 * 255.0;
      double best_err = 1e300;
      const Glyph* best_glyph = nullptr;
      int best_fg = -1;
      for (const Glyph& g : glyphs) {
        double coverage_err = 0.0;
        double ink_weight = 0.0;
        double color_r = 0.0, color_g = 0.0, color_b = 0.0;
        for (int i = 0; i < kSampleCount; ++i) {
          const double a = static_cast<double>(sa[i]) / 255.0;
          const double c = g.shade >= 0.0 ? g.shade : static_cast<double>(g.ink[static_cast<size_t>(i)]);
          const double diff = a - c;
          coverage_err += diff * diff;
          const double w = a * c;
          if (w > 0.0) {
            ink_weight += w;
            color_r += static_cast<double>(sr[i]) * w;
            color_g += static_cast<double>(sg[i]) * w;
            color_b += static_cast<double>(sb[i]) * w;
          }
        }
        int fg_idx = -1;
        double color_loss = 0.0;
        if (ink_weight > 0.0) {
          const double inv = 1.0 / ink_weight;
          fg_idx = quantize_color(static_cast<int>(std::lround(color_r * inv)),
                                  static_cast<int>(std::lround(color_g * inv)),
                                  static_cast<int>(std::lround(color_b * inv)));
          const html::XtermRgb& fgc = palette[static_cast<size_t>(fg_idx)];
          double color_err = 0.0;
          for (int i = 0; i < kSampleCount; ++i) {
            const double a = static_cast<double>(sa[i]) / 255.0;
            const double c = g.shade >= 0.0 ? g.shade : static_cast<double>(g.ink[static_cast<size_t>(i)]);
            color_err += a * c * static_cast<double>(html::xterm_color_error(sr[i], sg[i], sb[i], fgc));
          }
          color_loss = color_err / (ink_weight * kMaxColorError);
        }
        const double err = coverage_err / static_cast<double>(kSampleCount) + color_loss;
        if (err < best_err) {
          best_err = err;
          best_glyph = &g;
          best_fg = fg_idx;
        }
      }
      double space_err = 0.0;
      for (int i = 0; i < kSampleCount; ++i) {
        const double a = static_cast<double>(sa[i]) / 255.0;
        space_err += a * a;
      }
      if (best_glyph == nullptr || best_fg < 0 || space_err / static_cast<double>(kSampleCount) < best_err) {
        continue;  // blank default cell
      }
      cell.ch = best_glyph->ch;
      cell.fg = term::Color{best_fg};
      cell.bg = term::Color{-1};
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
