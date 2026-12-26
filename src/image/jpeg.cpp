#include "image/jpeg.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace btui::image {

namespace {

constexpr int kZigzag[64] = {
    0,  1,  8, 16,  9,  2,  3, 10, 17, 24, 32, 25, 18, 11,  4,  5,
   12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,  6,  7, 14, 21, 28,
   35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
   58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63};

struct HuffTable {
  bool valid = false;
  int mincode[17] = {};
  int maxcode[17] = {};
  int valptr[17] = {};
  std::array<uint8_t, 256> values{};
  int count = 0;
};

struct Component {
  int id = 0;
  int h = 1;
  int v = 1;
  int tq = 0;
  int plane_w = 0;
  int plane_h = 0;
  int dc_pred = 0;
  std::vector<uint8_t> plane;
};

struct BitReader {
  std::string_view data;
  size_t pos = 0;
  uint32_t bits = 0;
  int nbits = 0;
  bool error = false;

  int next_bit() {
    if (nbits == 0) {
      if (pos >= data.size()) {
        error = true;
        return 0;
      }
      uint8_t b = static_cast<uint8_t>(data[pos++]);
      if (b == 0xFF) {
        if (pos >= data.size()) {
          error = true;
          return 0;
        }
        const uint8_t n = static_cast<uint8_t>(data[pos]);
        if (n == 0x00) {
          ++pos;
        } else {
          // A marker inside entropy data before the expected end.
          error = true;
          return 0;
        }
      }
      bits = b;
      nbits = 8;
    }
    --nbits;
    return static_cast<int>((bits >> nbits) & 1u);
  }

  int read_bits(int n) {
    int v = 0;
    for (int i = 0; i < n; ++i) v = (v << 1) | next_bit();
    return v;
  }

  int decode(const HuffTable& ht) {
    if (!ht.valid) {
      error = true;
      return 0;
    }
    int code = 0;
    for (int len = 1; len <= 16; ++len) {
      code = (code << 1) | next_bit();
      if (error) return 0;
      if (ht.maxcode[len] >= 0 && code <= ht.maxcode[len]) {
        const int idx = ht.valptr[len] + (code - ht.mincode[len]);
        if (idx < 0 || idx >= ht.count) {
          error = true;
          return 0;
        }
        return ht.values[static_cast<size_t>(idx)];
      }
    }
    error = true;
    return 0;
  }

  int receive_extend(int s) {
    if (s <= 0) return 0;
    if (s > 16) {
      error = true;
      return 0;
    }
    const int v = read_bits(s);
    if (v < (1 << (s - 1))) return v - ((1 << s) - 1);
    return v;
  }

  void align_restart() {
    nbits = 0;
    while (pos < data.size() && static_cast<uint8_t>(data[pos]) != 0xFF) ++pos;
    while (pos < data.size() && static_cast<uint8_t>(data[pos]) == 0xFF) ++pos;
    if (pos < data.size()) {
      const uint8_t m = static_cast<uint8_t>(data[pos]);
      if (m >= 0xD0 && m <= 0xD7) {
        ++pos;
      } else {
        error = true;
      }
    } else {
      error = true;
    }
    nbits = 0;
  }
};

bool fail(std::string& err, const char* msg) {
  err = msg;
  return false;
}

void build_huffman(HuffTable& ht, const uint8_t counts[16], const uint8_t* vals, int total) {
  ht = HuffTable{};
  ht.valid = true;
  ht.count = total;
  int k = 0;
  int code = 0;
  for (int len = 1; len <= 16; ++len) {
    ht.valptr[len] = k;
    ht.mincode[len] = code;
    const int n = counts[len - 1];
    for (int i = 0; i < n && k < 256; ++i) {
      if (k < total) ht.values[static_cast<size_t>(k)] = vals[k];
      ++k;
    }
    code += n;
    ht.maxcode[len] = n > 0 ? code - 1 : -1;
    code <<= 1;
  }
}

const double (*cos_table())[8] {
  static const auto table = []() {
    struct Table {
      double v[8][8];
    };
    static Table t{};
    const double pi = std::acos(-1.0);
    for (int u = 0; u < 8; ++u) {
      const double cu = u == 0 ? (1.0 / std::sqrt(2.0)) : 1.0;
      for (int x = 0; x < 8; ++x) {
        t.v[u][x] = 0.5 * cu * std::cos((2.0 * x + 1.0) * static_cast<double>(u) * pi / 16.0);
      }
    }
    return t;
  }();
  return table.v;
}

void idct_block(const int32_t* in, uint8_t* out, int stride, int max_x, int max_y) {
  const double (*C)[8] = cos_table();
  double tmp[64];
  for (int y = 0; y < 8; ++y) {
    for (int x = 0; x < 8; ++x) {
      double sum = 0.0;
      for (int u = 0; u < 8; ++u) sum += static_cast<double>(in[y * 8 + u]) * C[u][x];
      tmp[y * 8 + x] = sum;
    }
  }
  for (int x = 0; x < 8 && x < max_x; ++x) {
    for (int y = 0; y < 8 && y < max_y; ++y) {
      double sum = 0.0;
      for (int v = 0; v < 8; ++v) sum += tmp[v * 8 + x] * C[v][y];
      long v = std::lround(sum) + 128;
      if (v < 0) v = 0;
      if (v > 255) v = 255;
      out[y * stride + x] = static_cast<uint8_t>(v);
    }
  }
}

int clamp_u8(double v) {
  long n = std::lround(v);
  if (n < 0) n = 0;
  if (n > 255) n = 255;
  return static_cast<int>(n);
}

}  // namespace

bool looks_like_jpeg(std::string_view data) {
  return data.size() >= 2 && static_cast<uint8_t>(data[0]) == 0xFF && static_cast<uint8_t>(data[1]) == 0xD8;
}

bool decode_jpeg(std::string_view data, Image& out, std::string& err) {
  out = Image{};
  err.clear();
  if (!looks_like_jpeg(data)) return fail(err, "not a JPEG");
  size_t pos = 2;
  int width = 0;
  int height = 0;
  int ncomp = 0;
  int max_h = 1;
  int max_v = 1;
  std::vector<Component> comps;
  uint16_t quant[4][64] = {};
  bool quant_set[4] = {};
  HuffTable dc_tables[4];
  HuffTable ac_tables[4];
  int restart_interval = 0;
  bool saw_sof = false;

  auto read_u16 = [&](size_t p) -> int {
    return (static_cast<int>(static_cast<uint8_t>(data[p])) << 8) | static_cast<int>(static_cast<uint8_t>(data[p + 1]));
  };

  while (pos < data.size()) {
    while (pos < data.size() && static_cast<uint8_t>(data[pos]) != 0xFF) ++pos;
    while (pos < data.size() && static_cast<uint8_t>(data[pos]) == 0xFF) ++pos;
    if (pos >= data.size()) break;
    const uint8_t marker = static_cast<uint8_t>(data[pos++]);
    if (marker == 0xD8 || marker == 0x01 || (marker >= 0xD0 && marker <= 0xD7)) continue;
    if (marker == 0xD9) break;
    if (pos + 2 > data.size()) return fail(err, "truncated JPEG segment");
    const int seg_len = read_u16(pos);
    if (seg_len < 2 || pos + static_cast<size_t>(seg_len) > data.size()) return fail(err, "bad JPEG segment length");
    const size_t seg_start = pos + 2;
    const size_t seg_end = pos + static_cast<size_t>(seg_len);

    if (marker == 0xDB) {
      size_t p = seg_start;
      while (p < seg_end) {
        const uint8_t pq_tq = static_cast<uint8_t>(data[p++]);
        const int pq = pq_tq >> 4;
        const int tq = pq_tq & 15;
        if (tq >= 4) return fail(err, "bad JPEG quant table id");
        const int need = pq == 0 ? 64 : 128;
        if (p + static_cast<size_t>(need) > seg_end) return fail(err, "truncated JPEG quant table");
        for (int i = 0; i < 64; ++i) {
          if (pq == 0) {
            quant[tq][i] = static_cast<uint16_t>(static_cast<uint8_t>(data[p + static_cast<size_t>(i)]));
          } else {
            quant[tq][i] = static_cast<uint16_t>(read_u16(p + static_cast<size_t>(i) * 2));
          }
        }
        quant_set[tq] = true;
        p += static_cast<size_t>(need);
      }
    } else if (marker == 0xC0 || marker == 0xC1) {
      if (seg_end - seg_start < 6) return fail(err, "truncated JPEG frame header");
      const int precision = static_cast<uint8_t>(data[seg_start]);
      if (precision != 8) return fail(err, "unsupported JPEG precision");
      height = read_u16(seg_start + 1);
      width = read_u16(seg_start + 3);
      ncomp = static_cast<uint8_t>(data[seg_start + 5]);
      if (width <= 0 || height <= 0 || width > kMaxDimension || height > kMaxDimension) return fail(err, "JPEG dimensions out of range");
      if (static_cast<size_t>(width) * static_cast<size_t>(height) > kMaxPixels) return fail(err, "JPEG too large");
      if (ncomp != 1 && ncomp != 3) return fail(err, "unsupported JPEG component count");
      if (seg_start + 6 + static_cast<size_t>(ncomp) * 3 > seg_end) return fail(err, "truncated JPEG frame header");
      comps.assign(static_cast<size_t>(ncomp), Component{});
      max_h = 1;
      max_v = 1;
      for (int i = 0; i < ncomp; ++i) {
        const size_t p = seg_start + 6 + static_cast<size_t>(i) * 3;
        Component& c = comps[static_cast<size_t>(i)];
        c.id = static_cast<uint8_t>(data[p]);
        c.h = static_cast<uint8_t>(data[p + 1]) >> 4;
        c.v = static_cast<uint8_t>(data[p + 1]) & 15;
        c.tq = static_cast<uint8_t>(data[p + 2]);
        if (c.h < 1 || c.h > 4 || c.v < 1 || c.v > 4 || c.tq >= 4) return fail(err, "bad JPEG sampling factors");
        max_h = std::max(max_h, c.h);
        max_v = std::max(max_v, c.v);
      }
      saw_sof = true;
    } else if (marker == 0xC2) {
      return fail(err, "progressive JPEG not supported");
    } else if (marker == 0xC4) {
      size_t p = seg_start;
      while (p < seg_end) {
        const uint8_t tc_th = static_cast<uint8_t>(data[p++]);
        const int tc = tc_th >> 4;
        const int th = tc_th & 15;
        if (tc > 1 || th >= 4) return fail(err, "bad JPEG Huffman table id");
        if (p + 16 > seg_end) return fail(err, "truncated JPEG Huffman table");
        const uint8_t* counts = reinterpret_cast<const uint8_t*>(data.data() + p);
        int total = 0;
        for (int i = 0; i < 16; ++i) total += counts[i];
        p += 16;
        if (total > 256 || p + static_cast<size_t>(total) > seg_end) return fail(err, "bad JPEG Huffman table");
        if (tc == 0) build_huffman(dc_tables[th], counts, reinterpret_cast<const uint8_t*>(data.data() + p), total);
        else build_huffman(ac_tables[th], counts, reinterpret_cast<const uint8_t*>(data.data() + p), total);
        p += static_cast<size_t>(total);
      }
    } else if (marker == 0xDD) {
      if (seg_len < 4) return fail(err, "bad JPEG restart segment");
      restart_interval = read_u16(seg_start);
    } else if (marker == 0xDA) {
      if (!saw_sof) return fail(err, "JPEG scan before frame");
      if (seg_end - seg_start < 1) return fail(err, "truncated JPEG scan header");
      const int ns = static_cast<uint8_t>(data[seg_start]);
      if (ns != ncomp) return fail(err, "unsupported JPEG scan layout");
      if (seg_start + 1 + static_cast<size_t>(ns) * 2 + 3 > seg_end) return fail(err, "truncated JPEG scan header");
      std::vector<int> scan_dc(static_cast<size_t>(ns), 0);
      std::vector<int> scan_ac(static_cast<size_t>(ns), 0);
      std::vector<int> scan_idx(static_cast<size_t>(ns), 0);
      for (int i = 0; i < ns; ++i) {
        const size_t p = seg_start + 1 + static_cast<size_t>(i) * 2;
        const int cid = static_cast<uint8_t>(data[p]);
        const int tables = static_cast<uint8_t>(data[p + 1]);
        int found = -1;
        for (int k = 0; k < ncomp; ++k) {
          if (comps[static_cast<size_t>(k)].id == cid) {
            found = k;
            break;
          }
        }
        if (found < 0) return fail(err, "JPEG scan references unknown component");
        scan_idx[static_cast<size_t>(i)] = found;
        scan_dc[static_cast<size_t>(i)] = tables >> 4;
        scan_ac[static_cast<size_t>(i)] = tables & 15;
        if (scan_dc[static_cast<size_t>(i)] >= 4 || scan_ac[static_cast<size_t>(i)] >= 4) return fail(err, "bad JPEG scan table id");
      }
      const size_t ss_pos = seg_start + 1 + static_cast<size_t>(ns) * 2;
      const int ss = static_cast<uint8_t>(data[ss_pos]);
      const int se = static_cast<uint8_t>(data[ss_pos + 1]);
      const int ah_al = static_cast<uint8_t>(data[ss_pos + 2]);
      if (ss != 0 || se != 63 || ah_al != 0) return fail(err, "progressive JPEG not supported");
      for (const auto& c : comps) {
        if (!quant_set[c.tq]) return fail(err, "JPEG missing quant table");
      }

      for (int i = 0; i < ncomp; ++i) {
        Component& c = comps[static_cast<size_t>(i)];
        c.plane_w = (width * c.h + max_h - 1) / max_h;
        c.plane_h = (height * c.v + max_v - 1) / max_v;
        if (c.plane_w <= 0 || c.plane_h <= 0) return fail(err, "bad JPEG component size");
        c.plane.assign(static_cast<size_t>(c.plane_w) * static_cast<size_t>(c.plane_h), 0);
        c.dc_pred = 0;
      }

      const int mcu_w = std::max(1, (width + 8 * max_h - 1) / (8 * max_h));
      const int mcu_h = std::max(1, (height + 8 * max_v - 1) / (8 * max_v));
      const int total_mcus = mcu_w * mcu_h;
      BitReader br{data, seg_end};
      const uint16_t* qtab = quant[0];
      (void)qtab;
      int32_t block[64] = {};
      uint8_t pixels[64] = {};
      int mcu_since_restart = 0;
      int decoded_mcus = 0;
      for (int my = 0; my < mcu_h; ++my) {
        for (int mx = 0; mx < mcu_w; ++mx) {
          for (int si = 0; si < ns; ++si) {
            const int ci = scan_idx[static_cast<size_t>(si)];
            Component& c = comps[static_cast<size_t>(ci)];
            const HuffTable& dct = dc_tables[scan_dc[static_cast<size_t>(si)]];
            const HuffTable& act = ac_tables[scan_ac[static_cast<size_t>(si)]];
            const uint16_t* q = quant[c.tq];
            for (int by = 0; by < c.v; ++by) {
              for (int bx = 0; bx < c.h; ++bx) {
                std::memset(block, 0, sizeof(block));
                const int s = br.decode(dct);
                if (br.error) return fail(err, "bad JPEG Huffman data");
                c.dc_pred += br.receive_extend(s);
                block[0] = c.dc_pred * static_cast<int32_t>(q[0]);
                int k = 1;
                while (k < 64) {
                  const int rs = br.decode(act);
                  if (br.error) return fail(err, "bad JPEG Huffman data");
                  const int r = rs >> 4;
                  const int sz = rs & 15;
                  if (sz == 0) {
                    if (r == 15) {
                      k += 16;
                      continue;
                    }
                    break;
                  }
                  k += r;
                  if (k >= 64) return fail(err, "bad JPEG coefficient run");
                  const int v = br.receive_extend(sz);
                  if (br.error) return fail(err, "bad JPEG coefficient");
                  block[kZigzag[k]] = v * static_cast<int32_t>(q[k]);
                  ++k;
                }
                const int block_x = mx * c.h + bx;
                const int block_y = my * c.v + by;
                const int px0 = block_x * 8;
                const int py0 = block_y * 8;
                if (px0 >= c.plane_w || py0 >= c.plane_h) continue;
                const int max_x = std::min(8, c.plane_w - px0);
                const int max_y = std::min(8, c.plane_h - py0);
                std::memset(pixels, 0, sizeof(pixels));
                idct_block(block, pixels, 8, max_x, max_y);
                for (int y = 0; y < max_y; ++y) {
                  std::memcpy(c.plane.data() + static_cast<size_t>(py0 + y) * static_cast<size_t>(c.plane_w) + static_cast<size_t>(px0),
                              pixels + y * 8, static_cast<size_t>(max_x));
                }
              }
            }
          }
          ++decoded_mcus;
          ++mcu_since_restart;
          if (restart_interval > 0 && mcu_since_restart == restart_interval && decoded_mcus < total_mcus) {
            br.align_restart();
            if (br.error) return fail(err, "bad JPEG restart marker");
            mcu_since_restart = 0;
            for (auto& c : comps) c.dc_pred = 0;
          }
        }
      }
      if (br.error) return fail(err, "bad JPEG entropy data");

      out.width = width;
      out.height = height;
      out.rgba.assign(static_cast<size_t>(width) * static_cast<size_t>(height) * 4u, 255u);
      for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
          const size_t o = (static_cast<size_t>(y) * static_cast<size_t>(width) + static_cast<size_t>(x)) * 4u;
          if (ncomp == 1) {
            const Component& c = comps[0];
            const int sx = std::min(c.plane_w - 1, x * c.h / max_h);
            const int sy = std::min(c.plane_h - 1, y * c.v / max_v);
            const uint8_t v = c.plane[static_cast<size_t>(sy) * static_cast<size_t>(c.plane_w) + static_cast<size_t>(sx)];
            out.rgba[o] = out.rgba[o + 1] = out.rgba[o + 2] = v;
            out.rgba[o + 3] = 255;
          } else {
            const Component& cy = comps[0];
            const Component& cb = comps[1];
            const Component& cr = comps[2];
            const int yx = std::min(cy.plane_w - 1, x * cy.h / max_h);
            const int yy = std::min(cy.plane_h - 1, y * cy.v / max_v);
            const int bx = std::min(cb.plane_w - 1, x * cb.h / max_h);
            const int by = std::min(cb.plane_h - 1, y * cb.v / max_v);
            const int rx = std::min(cr.plane_w - 1, x * cr.h / max_h);
            const int ry = std::min(cr.plane_h - 1, y * cr.v / max_v);
            const double Y = cy.plane[static_cast<size_t>(yy) * static_cast<size_t>(cy.plane_w) + static_cast<size_t>(yx)];
            const double Cb = cb.plane[static_cast<size_t>(by) * static_cast<size_t>(cb.plane_w) + static_cast<size_t>(bx)] - 128.0;
            const double Cr = cr.plane[static_cast<size_t>(ry) * static_cast<size_t>(cr.plane_w) + static_cast<size_t>(rx)] - 128.0;
            out.rgba[o] = static_cast<uint8_t>(clamp_u8(Y + 1.402 * Cr));
            out.rgba[o + 1] = static_cast<uint8_t>(clamp_u8(Y - 0.344136 * Cb - 0.714136 * Cr));
            out.rgba[o + 2] = static_cast<uint8_t>(clamp_u8(Y + 1.772 * Cb));
            out.rgba[o + 3] = 255;
          }
        }
      }
      return true;
    } else if (marker >= 0xC0 && marker <= 0xCF) {
      // Unsupported SOF variant (lossless, hierarchical, arithmetic, etc.).
      return fail(err, "unsupported JPEG coding process");
    }
    pos = seg_end;
  }
  return fail(err, "JPEG has no image data");
}

}  // namespace btui::image
