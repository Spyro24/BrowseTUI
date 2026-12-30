#include "image/art.hpp"

#include "image/ascii_font.hpp"

#include <algorithm>
#include <array>
#include <climits>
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
      const size_t rh = y1 - y0;
      const size_t rw = x1 - x0;
      if (rh <= 8 && rw <= 8) {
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
      } else {
        // Large downscale: sample an 8x8 grid across the source region. At
        // terminal-cell scale the average colour and alpha stay representative
        // while huge photos become cheap to draw.
        const size_t sy_n = std::min<size_t>(8, rh);
        const size_t sx_n = std::min<size_t>(8, rw);
        for (size_t iy = 0; iy < sy_n; ++iy) {
          const size_t y = y0 + (iy * rh + rh / 2) / sy_n;
          for (size_t ix = 0; ix < sx_n; ++ix) {
            const size_t x = x0 + (ix * rw + rw / 2) / sx_n;
            const uint8_t* p = &img.rgba[(y * sw + x) * 4];
            const uint64_t a = p[3];
            sr += static_cast<uint64_t>(p[0]) * a;
            sg += static_cast<uint64_t>(p[1]) * a;
            sb += static_cast<uint64_t>(p[2]) * a;
            sa += a;
            ++n;
          }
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

// Exact nearest xterm-256 palette entry with the same weighted metric and
// lowest-index tie-break as rgb_to_xterm, but without scanning the 256-entry
// table for every glyph fit: the 6x6x6 colour cube minimises independently per
// channel, so only the 16 base colours, that one cube entry and the 24 greys
// need checking. Candidates are still visited in ascending palette index.
int quantize_color(int r, int g, int b) {
  r = std::clamp(r, 0, 255);
  g = std::clamp(g, 0, 255);
  b = std::clamp(b, 0, 255);
  // Exact direct-mapped memoization: quantize_color is a pure function of the
  // RGB triple and the palette, and glyph fitting calls it millions of times
  // on repeated colours.
  constexpr size_t kCacheSize = 1u << 16;
  thread_local std::array<uint32_t, kCacheSize> cache_keys{};
  thread_local std::array<uint8_t, kCacheSize> cache_vals{};
  const uint32_t key = (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
  const size_t slot = ((key * 2654435761u) >> 8) & (kCacheSize - 1);
  const uint32_t tag = key + 1;
  if (cache_keys[slot] == tag) return cache_vals[slot];

  const auto& table = html::xterm_palette();
  int best = 0;
  int best_d = INT_MAX;
  auto consider = [&](int idx) {
    const html::XtermRgb& c = table[static_cast<size_t>(idx)];
    const int dr = r - c.r, dg = g - c.g, db = b - c.b;
    const int d = 2 * dr * dr + 4 * dg * dg + 3 * db * db;
    if (d < best_d) {
      best_d = d;
      best = idx;
    }
  };
  for (int i = 0; i < 16; ++i) consider(i);
  static constexpr int kLevels[6] = {0, 95, 135, 175, 215, 255};
  static const std::array<uint8_t, 256> kNearest = [] {
    std::array<uint8_t, 256> t{};
    for (int v = 0; v < 256; ++v) {
      int bi = 0;
      int bd = INT_MAX;
      for (int i = 0; i < 6; ++i) {
        const int d = (v - kLevels[i]) * (v - kLevels[i]);
        if (d < bd) {
          bd = d;
          bi = i;
        }
      }
      t[static_cast<size_t>(v)] = static_cast<uint8_t>(bi);
    }
    return t;
  }();
  consider(16 + 36 * kNearest[static_cast<size_t>(r)] + 6 * kNearest[static_cast<size_t>(g)] +
           kNearest[static_cast<size_t>(b)]);
  // Grey ramp: minimises 9v^2 - 2(2r+4g+3b)v, so with v = 8 + 10i the best
  // index is one of the two integers around (2r+4g+3b-72)/90. Checking the
  // floor and next index in ascending order keeps the lowest-index tie-break.
  const int s = 2 * r + 4 * g + 3 * b;
  int gi = s <= 72 ? 0 : (s - 72) / 90;
  if (gi > 23) gi = 23;
  consider(232 + gi);
  if (gi < 23) consider(232 + gi + 1);
  cache_keys[slot] = tag;
  cache_vals[slot] = static_cast<uint8_t>(best);
  return best;
}

int quantize_mean(long long sr, long long sg, long long sb, int n) {
  const double inv = 1.0 / static_cast<double>(n);
  return quantize_color(static_cast<int>(std::lround(static_cast<double>(sr) * inv)),
                        static_cast<int>(std::lround(static_cast<double>(sg) * inv)),
                        static_cast<int>(std::lround(static_cast<double>(sb) * inv)));
}

struct Glyph {
  char32_t ch = U' ';
  std::array<uint8_t, kSampleCount> ink{};  // 0..255 ink coverage per sample
  double shade = -1.0;  // uniform coverage for shade glyphs in alpha matching
  bool fractional = false;  // true for antialiased ASCII glyph masks
  // Precomputed per-glyph coverage statistics for fractional glyphs, plus the
  // sample indices with nonzero coverage so fits and sums skip blank samples.
  double sum_w = 0.0;
  double sum_ww = 0.0;
  std::array<uint8_t, kSampleCount> active_idx{};
  std::array<double, kSampleCount> active_w{};
  int active_count = 0;
};

double glyph_coverage(const Glyph& g, int i) {
  if (g.shade >= 0.0) return g.shade;
  return static_cast<double>(g.ink[static_cast<size_t>(i)]) / 255.0;
}

std::vector<Glyph> make_glyphs() {
  std::vector<Glyph> glyphs;
  auto add_binary = [&glyphs](char32_t ch, auto inside) {
    Glyph g;
    g.ch = ch;
    for (int y = 0; y < kSamples; ++y) {
      for (int x = 0; x < kSamples; ++x) {
        g.ink[static_cast<size_t>(y * kSamples + x)] = inside(x, y) ? 255 : 0;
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
        g.ink[static_cast<size_t>(y * kSamples + x)] = inked ? 255 : 0;
      }
    }
    glyphs.push_back(g);
  };
  add_shade(U'\x2591', 0.25, 0);
  add_shade(U'\x2592', 0.5, 1);
  add_shade(U'\x2593', 0.75, 2);

  // Printable ASCII glyphs, after the block glyphs so exact block matches win
  // ties. Their 4-bit coverage masks give antialiased edges for finer shapes.
  for (size_t gi = 0; gi < kAsciiGlyphMasks.size(); ++gi) {
    Glyph g;
    g.ch = static_cast<char32_t>(0x21) + static_cast<char32_t>(gi);
    g.fractional = true;
    for (int i = 0; i < kSampleCount; ++i) {
      const uint64_t word = kAsciiGlyphMasks[gi][static_cast<size_t>(i / 16)];
      const unsigned q = static_cast<unsigned>((word >> (4 * (i % 16))) & 0xFu);
      const uint8_t cov = static_cast<uint8_t>(q * 17u);
      g.ink[static_cast<size_t>(i)] = cov;
      if (cov != 0) {
        const double w = static_cast<double>(cov) / 255.0;
        g.active_idx[static_cast<size_t>(g.active_count)] = static_cast<uint8_t>(i);
        g.active_w[static_cast<size_t>(g.active_count)] = w;
        ++g.active_count;
        g.sum_w += w;
        g.sum_ww += w * w;
      }
    }
    glyphs.push_back(std::move(g));
  }
  // Non-fractional glyphs use binary masks; record their inked samples so
  // fits only visit the nonzero coverage positions.
  for (Glyph& g : glyphs) {
    if (g.fractional) continue;
    for (int i = 0; i < kSampleCount; ++i) {
      if (g.ink[static_cast<size_t>(i)] != 0) {
        g.active_idx[static_cast<size_t>(g.active_count)] = static_cast<uint8_t>(i);
        g.active_w[static_cast<size_t>(g.active_count)] = 1.0;
        ++g.active_count;
      }
    }
  }
  return glyphs;
}

const std::vector<Glyph>& all_glyphs() {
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
  const std::vector<Glyph>& glyphs = all_glyphs();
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
        // Fully opaque cell: try every block glyph as a two-colour split and
        // every ASCII glyph as a fractional-coverage fit. The glyph's inked
        // samples use the foreground colour, the rest the background colour.
        // Pick the split with the smallest palette error.
        bool uniform = true;
        for (int i = 1; i < kSampleCount; ++i) {
          if (sr[i] != sr[0] || sg[i] != sg[0] || sb[i] != sb[0]) {
            uniform = false;
            break;
          }
        }
        if (uniform) {
          const int idx = quantize_color(sr[0], sg[0], sb[0]);
          cell.ch = U'\x2588';
          cell.fg = term::Color{idx};
          cell.bg = term::Color{idx};
          continue;
        }
        double s1_r = 0.0, s1_g = 0.0, s1_b = 0.0;
        double s2_r = 0.0, s2_g = 0.0, s2_b = 0.0;
        long long t1_r = 0, t1_g = 0, t1_b = 0;
        long long t2_r = 0, t2_g = 0, t2_b = 0;
        for (int i = 0; i < kSampleCount; ++i) {
          const double r = static_cast<double>(sr[i]);
          const double g = static_cast<double>(sg[i]);
          const double b = static_cast<double>(sb[i]);
          s1_r += r;
          s1_g += g;
          s1_b += b;
          s2_r += r * r;
          s2_g += g * g;
          s2_b += b * b;
          t1_r += sr[i];
          t1_g += sg[i];
          t1_b += sb[i];
          t2_r += static_cast<long long>(sr[i]) * sr[i];
          t2_g += static_cast<long long>(sg[i]) * sg[i];
          t2_b += static_cast<long long>(sb[i]) * sb[i];
        }
        double best_err = 1e300;
        char32_t best_ch = U' ';
        int best_fg = -1;
        int best_bg = -1;
        for (const Glyph& g : glyphs) {
          if (g.fractional) {
            // Least-squares fit of sample = bg + coverage * (fg - bg) per
            // channel, then score the palette-quantized colours with the same
            // expanded squared-error sum as the binary block path.
            double sw_r = 0.0, sw_g = 0.0, sw_b = 0.0;
            for (int ai = 0; ai < g.active_count; ++ai) {
              const int i = g.active_idx[static_cast<size_t>(ai)];
              const double w = g.active_w[static_cast<size_t>(ai)];
              sw_r += w * static_cast<double>(sr[i]);
              sw_g += w * static_cast<double>(sg[i]);
              sw_b += w * static_cast<double>(sb[i]);
            }
            if (g.sum_w <= 1e-9) continue;
            const double n = static_cast<double>(kSampleCount);
            const double denom = n * g.sum_ww - g.sum_w * g.sum_w;
            if (denom > 1e-9) {
              // The unquantized least-squares fit is a lower bound for this
              // glyph's palette error, so skip glyphs that cannot beat the
              // current best before quantizing two colours.
              const double nr = n * sw_r - g.sum_w * s1_r;
              const double ng = n * sw_g - g.sum_w * s1_g;
              const double nb = n * sw_b - g.sum_w * s1_b;
              auto continuous_residual = [&](double s1, double s2, double num) {
                const double res = s2 - s1 * s1 / n - num * num / (n * denom);
                return res > 0.0 ? res : 0.0;
              };
              const double cont_err = 2.0 * continuous_residual(s1_r, s2_r, nr) +
                                      4.0 * continuous_residual(s1_g, s2_g, ng) +
                                      3.0 * continuous_residual(s1_b, s2_b, nb);
              if (cont_err > best_err * (1.0 + 1e-9) + 1e-6) continue;
            }
            int fg_idx = 0;
            int bg_idx = 0;
            if (denom > 1e-9) {
              const double dr = (n * sw_r - g.sum_w * s1_r) / denom;
              const double dg = (n * sw_g - g.sum_w * s1_g) / denom;
              const double db = (n * sw_b - g.sum_w * s1_b) / denom;
              const double bg_r = (s1_r - g.sum_w * dr) / n;
              const double bg_g = (s1_g - g.sum_w * dg) / n;
              const double bg_b = (s1_b - g.sum_w * db) / n;
              fg_idx = quantize_color(static_cast<int>(std::lround(bg_r + dr)),
                                      static_cast<int>(std::lround(bg_g + dg)),
                                      static_cast<int>(std::lround(bg_b + db)));
              bg_idx = quantize_color(static_cast<int>(std::lround(bg_r)),
                                      static_cast<int>(std::lround(bg_g)),
                                      static_cast<int>(std::lround(bg_b)));
            } else {
              fg_idx = quantize_mean(static_cast<long long>(std::llround(s1_r)),
                                     static_cast<long long>(std::llround(s1_g)),
                                     static_cast<long long>(std::llround(s1_b)), kSampleCount);
              bg_idx = fg_idx;
            }
            const html::XtermRgb& fgc = palette[static_cast<size_t>(fg_idx)];
            const html::XtermRgb& bgc = palette[static_cast<size_t>(bg_idx)];
            const double b_r = static_cast<double>(bgc.r), d_r = static_cast<double>(fgc.r - bgc.r);
            const double b_g = static_cast<double>(bgc.g), d_g = static_cast<double>(fgc.g - bgc.g);
            const double b_b = static_cast<double>(bgc.b), d_b = static_cast<double>(fgc.b - bgc.b);
            auto channel_error = [n, &g](double s1, double s2, double b, double d, double sw_s) {
              const double e = s2 - 2.0 * b * s1 - 2.0 * d * sw_s + n * b * b +
                               2.0 * b * d * g.sum_w + d * d * g.sum_ww;
              return std::max(0.0, e);
            };
            const double err = 2.0 * channel_error(s1_r, s2_r, b_r, d_r, sw_r) +
                               4.0 * channel_error(s1_g, s2_g, b_g, d_g, sw_g) +
                               3.0 * channel_error(s1_b, s2_b, b_b, d_b, sw_b);
            if (err < best_err) {
              best_err = err;
              best_ch = g.ch;
              best_fg = fg_idx;
              best_bg = bg_idx;
            }
            continue;
          }
          long long fr = 0, fg = 0, fb = 0;
          int nf = 0;
          for (int ai = 0; ai < g.active_count; ++ai) {
            const int i = g.active_idx[static_cast<size_t>(ai)];
            fr += sr[i];
            fg += sg[i];
            fb += sb[i];
            ++nf;
          }
          if (nf == 0) continue;
          const long long br = t1_r - fr, bg = t1_g - fg, bb = t1_b - fb;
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
          const long long nb = kSampleCount - nf;
          auto chan_error = [](long long t2, long long ink_sum, long long bg_sum, int nfi, int nbi, int fgv, int bgv) {
            return t2 - 2LL * fgv * ink_sum - 2LL * bgv * bg_sum + static_cast<long long>(nfi) * fgv * fgv +
                   static_cast<long long>(nbi) * bgv * bgv;
          };
          const long long err = 2LL * chan_error(t2_r, fr, br, nf, static_cast<int>(nb), fgc.r, bgc.r) +
                                4LL * chan_error(t2_g, fg, bg, nf, static_cast<int>(nb), fgc.g, bgc.g) +
                                3LL * chan_error(t2_b, fb, bb, nf, static_cast<int>(nb), fgc.b, bgc.b);
          if (static_cast<double>(err) < best_err) {
            best_err = static_cast<double>(err);
            best_ch = g.ch;
            best_fg = fg_idx;
            best_bg = bg_idx;
            if (err == 0) break;
          }
        }
        cell.ch = best_ch;
        cell.fg = term::Color{best_fg};
        cell.bg = term::Color{best_bg};
        continue;
      }

      // Partially transparent cell: keep the default background and choose the
      // glyph whose ink coverage and ink colour best match the samples. ASCII
      // glyphs use fractional per-sample coverage; shades supply uniform
      // 25/50/75% coverage for semi-transparent cells.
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
          const double c = glyph_coverage(g, i);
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
            const double c = glyph_coverage(g, i);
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
