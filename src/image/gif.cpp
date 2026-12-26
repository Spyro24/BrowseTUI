#include "image/gif.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <utility>
#include <vector>

namespace btui::image {

namespace {

bool fail(std::string& err, const char* msg) {
  err = msg;
  return false;
}

uint16_t le16(const uint8_t* p) {
  return static_cast<uint16_t>(uint32_t(p[0]) | (uint32_t(p[1]) << 8));
}

// Cursor over the file bytes with bounds checks.
struct Reader {
  const uint8_t* data = nullptr;
  size_t size = 0;
  size_t pos = 0;

  bool need(size_t n) const { return n <= size - pos; }
  bool u8(uint8_t& v) {
    if (!need(1)) return false;
    v = data[pos++];
    return true;
  }
  bool u16(uint16_t& v) {
    if (!need(2)) return false;
    v = le16(data + pos);
    pos += 2;
    return true;
  }
  bool bytes(const uint8_t*& p, size_t n) {
    if (!need(n)) return false;
    p = data + pos;
    pos += n;
    return true;
  }
  // Reads a chain of sub-blocks (length byte, data, ..., zero byte).
  bool sub_blocks(std::vector<uint8_t>& out) {
    for (;;) {
      uint8_t len = 0;
      if (!u8(len)) return false;
      if (len == 0) return true;
      if (!need(len)) return false;
      out.insert(out.end(), data + pos, data + pos + len);
      pos += len;
    }
  }
  // Skips a chain of sub-blocks.
  bool skip_sub_blocks() {
    for (;;) {
      uint8_t len = 0;
      if (!u8(len)) return false;
      if (len == 0) return true;
      if (!need(len)) return false;
      pos += len;
    }
  }
};

struct Color {
  uint8_t r = 0;
  uint8_t g = 0;
  uint8_t b = 0;
};

bool read_table(Reader& r, size_t n, std::vector<Color>& out) {
  if (n == 0 || n > 256) return false;
  const uint8_t* p = nullptr;
  if (!r.bytes(p, n * 3)) return false;
  out.resize(n);
  for (size_t i = 0; i < n; ++i) {
    out[i] = Color{p[i * 3], p[i * 3 + 1], p[i * 3 + 2]};
  }
  return true;
}

// GIF LZW: variable code size (min_code_size+1 .. 12 bits), LSB-first bit
// packing, clear/end codes at 2^min and 2^min+1, dictionary up to 4096.
bool lzw_decode(const std::vector<uint8_t>& data, int min_code_size, size_t max_pixels,
                std::vector<uint8_t>& out, bool& ended) {
  out.clear();
  ended = false;
  if (min_code_size < 2 || min_code_size > 8) return false;
  const int clear = 1 << min_code_size;
  const int end = clear + 1;
  std::array<int, 4096> prefix{};
  std::array<uint8_t, 4096> suffix{};
  std::array<uint8_t, 4096> stack{};
  int next = end + 1;
  int code_size = min_code_size + 1;
  int old = -1;
  uint8_t first = 0;
  uint32_t bitbuf = 0;
  int bits = 0;
  size_t in_pos = 0;

  auto read_code = [&](int& code) -> bool {
    while (bits < code_size) {
      if (in_pos >= data.size()) return false;
      bitbuf |= uint32_t(data[in_pos++]) << bits;
      bits += 8;
    }
    code = static_cast<int>(bitbuf & ((1u << code_size) - 1u));
    bitbuf >>= code_size;
    bits -= code_size;
    return true;
  };

  for (;;) {
    int code = 0;
    if (!read_code(code)) return false;
    if (code == clear) {
      next = end + 1;
      code_size = min_code_size + 1;
      old = -1;
      continue;
    }
    if (code == end) {
      ended = true;
      return true;
    }
    if (code > next || code >= 4096) return false;
    int sp = 0;
    int c = code;
    if (c == next) {
      if (old < 0) return false;
      stack[static_cast<size_t>(sp++)] = first;
      c = old;
    }
    int guard = 0;
    while (c >= clear) {
      if (c >= next || c >= 4096 || ++guard > 4096) return false;
      if (sp >= 4096) return false;
      stack[static_cast<size_t>(sp++)] = suffix[static_cast<size_t>(c)];
      c = prefix[static_cast<size_t>(c)];
    }
    const uint8_t first_byte = static_cast<uint8_t>(c);
    if (sp >= 4096) return false;
    stack[static_cast<size_t>(sp++)] = first_byte;
    if (old >= 0 && next < 4096) {
      prefix[static_cast<size_t>(next)] = old;
      suffix[static_cast<size_t>(next)] = first_byte;
      ++next;
      if (next == (1 << code_size) && code_size < 12) ++code_size;
    }
    old = code;
    first = first_byte;
    for (int i = sp - 1; i >= 0; --i) {
      if (out.size() >= max_pixels) return false;  // more pixels than the frame holds
      out.push_back(stack[static_cast<size_t>(i)]);
    }
  }
}

}  // namespace

bool looks_like_gif(std::string_view data) {
  if (data.size() < 6) return false;
  return std::memcmp(data.data(), "GIF87a", 6) == 0 || std::memcmp(data.data(), "GIF89a", 6) == 0;
}

bool decode_gif(std::string_view data, Image& out, std::string& err) {
  out = Image{};
  err.clear();
  if (!looks_like_gif(data)) return fail(err, "not a GIF file");

  Reader r{reinterpret_cast<const uint8_t*>(data.data()), data.size(), 6};
  uint16_t sw = 0, sh = 0;
  uint8_t packed = 0, bg = 0, aspect = 0;
  if (!r.u16(sw) || !r.u16(sh) || !r.u8(packed) || !r.u8(bg) || !r.u8(aspect)) return fail(err, "truncated file");
  if (sw == 0 || sh == 0 || sw > uint32_t(kMaxDimension) || sh > uint32_t(kMaxDimension)) {
    return fail(err, "image too large");
  }
  if (size_t(sw) * size_t(sh) > kMaxPixels) return fail(err, "image too large");

  std::vector<Color> gct;
  if ((packed & 0x80u) != 0) {
    if (!read_table(r, size_t(1) << ((packed & 7u) + 1u), gct)) return fail(err, "truncated file");
  }

  int transparent = -1;
  for (;;) {
    uint8_t intro = 0;
    if (!r.u8(intro)) return fail(err, "truncated file");
    if (intro == 0x3Bu) return fail(err, "missing image data");
    if (intro == 0x21u) {
      uint8_t label = 0;
      if (!r.u8(label)) return fail(err, "truncated file");
      if (label == 0xF9u) {
        // Graphic Control Extension: fixed-size block, then a zero terminator.
        uint8_t size = 0;
        if (!r.u8(size) || size != 4) return fail(err, "corrupt image data");
        uint8_t gp = 0, term = 0;
        uint16_t delay = 0;
        uint8_t ti = 0;
        if (!r.u8(gp) || !r.u16(delay) || !r.u8(ti) || !r.u8(term)) return fail(err, "truncated file");
        if (term != 0) return fail(err, "corrupt image data");
        transparent = (gp & 1u) != 0 ? static_cast<int>(ti) : -1;
      } else {
        if (!r.skip_sub_blocks()) return fail(err, "truncated file");
      }
      continue;
    }
    if (intro != 0x2Cu) return fail(err, "corrupt image data");

    // Image descriptor.
    uint16_t left = 0, top = 0, iw = 0, ih = 0;
    uint8_t ipacked = 0;
    if (!r.u16(left) || !r.u16(top) || !r.u16(iw) || !r.u16(ih) || !r.u8(ipacked)) {
      return fail(err, "truncated file");
    }
    if (iw == 0 || ih == 0) return fail(err, "corrupt image data");
    if (uint32_t(left) + iw > sw || uint32_t(top) + ih > sh) return fail(err, "bad image data");

    std::vector<Color> lct;
    const std::vector<Color>* palette = &gct;
    if ((ipacked & 0x80u) != 0) {
      if (!read_table(r, size_t(1) << ((ipacked & 7u) + 1u), lct)) return fail(err, "truncated file");
      palette = &lct;
    }
    if (palette->empty()) return fail(err, "missing palette");

    uint8_t min_code = 0;
    if (!r.u8(min_code)) return fail(err, "truncated file");
    std::vector<uint8_t> lzw;
    if (!r.sub_blocks(lzw)) return fail(err, "truncated file");
    std::vector<uint8_t> indices;
    bool ended = false;
    const size_t npix = size_t(iw) * size_t(ih);
    if (!lzw_decode(lzw, min_code, npix, indices, ended)) return fail(err, "corrupt image data");
    if (!ended || indices.size() != npix) return fail(err, "corrupt image data");

    Image canvas;
    canvas.width = static_cast<int>(sw);
    canvas.height = static_cast<int>(sh);
    canvas.rgba.assign(size_t(sw) * size_t(sh) * 4, 0);

    auto write_row = [&](int y, const uint8_t* row) -> bool {
      for (uint16_t x = 0; x < iw; ++x) {
        const uint8_t idx = row[x];
        if (size_t(idx) >= palette->size()) return false;
        if (static_cast<int>(idx) == transparent) continue;
        const Color& c = (*palette)[static_cast<size_t>(idx)];
        const size_t o = (size_t(top) + size_t(y)) * size_t(sw) + size_t(left) + size_t(x);
        canvas.rgba[o * 4] = c.r;
        canvas.rgba[o * 4 + 1] = c.g;
        canvas.rgba[o * 4 + 2] = c.b;
        canvas.rgba[o * 4 + 3] = 255;
      }
      return true;
    };

    const bool interlaced = (ipacked & 0x40u) != 0;
    if (!interlaced) {
      for (uint16_t y = 0; y < ih; ++y) {
        if (!write_row(static_cast<int>(y), &indices[size_t(y) * size_t(iw)])) return fail(err, "bad image data");
      }
    } else {
      static constexpr int kStart[4] = {0, 4, 2, 1};
      static constexpr int kStep[4] = {8, 8, 4, 2};
      size_t src_row = 0;
      for (int pass = 0; pass < 4; ++pass) {
        for (int y = kStart[pass]; y < static_cast<int>(ih); y += kStep[pass]) {
          if (src_row >= ih) return fail(err, "corrupt image data");
          if (!write_row(y, &indices[src_row * size_t(iw)])) return fail(err, "bad image data");
          ++src_row;
        }
      }
      if (src_row != ih) return fail(err, "corrupt image data");
    }
    out = std::move(canvas);
    return true;  // first frame is enough; later frames are ignored
  }
}

}  // namespace btui::image
