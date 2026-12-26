#include "image/png.hpp"

#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>

namespace btui::image {

namespace {

constexpr size_t kMaxChunkBytes = 64u * 1024u * 1024u;
constexpr size_t kMaxIdatBytes = 128u * 1024u * 1024u;

bool fail(std::string& err, const char* msg) {
  err = msg;
  return false;
}

uint32_t be32(const uint8_t* p) {
  return (uint32_t(p[0]) << 24) | (uint32_t(p[1]) << 16) | (uint32_t(p[2]) << 8) | uint32_t(p[3]);
}

uint32_t be16(const uint8_t* p) { return (uint32_t(p[0]) << 8) | uint32_t(p[1]); }

bool fourcc(const uint8_t* p, const char* s) { return std::memcmp(p, s, 4) == 0; }

bool critical_chunk(const uint8_t* p) { return p[0] >= 'A' && p[0] <= 'Z'; }

uint32_t color_channels(uint32_t color) {
  switch (color) {
    case 0: return 1;
    case 2: return 3;
    case 3: return 1;
    case 4: return 2;
    case 6: return 4;
    default: return 0;
  }
}

bool valid_depth(uint32_t color, uint32_t depth) {
  switch (color) {
    case 0: return depth == 1 || depth == 2 || depth == 4 || depth == 8 || depth == 16;
    case 2:
    case 4:
    case 6: return depth == 8 || depth == 16;
    case 3: return depth == 1 || depth == 2 || depth == 4 || depth == 8;
    default: return false;
  }
}

uint8_t paeth_byte(int a, int b, int c) {
  const int p = a + b - c;
  const int pa = std::abs(p - a);
  const int pb = std::abs(p - b);
  const int pc = std::abs(p - c);
  if (pa <= pb && pa <= pc) return static_cast<uint8_t>(a);
  if (pb <= pc) return static_cast<uint8_t>(b);
  return static_cast<uint8_t>(c);
}

// Reverses one scanline's filter in place. prev holds the unfiltered row
// above (all zeros for the first row of a pass).
bool unfilter_row(std::vector<uint8_t>& cur, const std::vector<uint8_t>& prev, size_t row_bytes, size_t bpp,
                  uint8_t filter) {
  switch (filter) {
    case 0:
      return true;
    case 1:
      for (size_t i = bpp; i < row_bytes; ++i) {
        cur[i] = static_cast<uint8_t>(cur[i] + cur[i - bpp]);
      }
      return true;
    case 2:
      for (size_t i = 0; i < row_bytes; ++i) {
        cur[i] = static_cast<uint8_t>(cur[i] + prev[i]);
      }
      return true;
    case 3:
      for (size_t i = 0; i < row_bytes; ++i) {
        const int a = i >= bpp ? cur[i - bpp] : 0;
        const int b = prev[i];
        cur[i] = static_cast<uint8_t>(cur[i] + ((a + b) >> 1));
      }
      return true;
    case 4:
      for (size_t i = 0; i < row_bytes; ++i) {
        const int a = i >= bpp ? cur[i - bpp] : 0;
        const int b = prev[i];
        const int c = i >= bpp ? prev[i - bpp] : 0;
        cur[i] = static_cast<uint8_t>(cur[i] + paeth_byte(a, b, c));
      }
      return true;
    default:
      return false;
  }
}

struct Pass {
  int x0;
  int y0;
  int dx;
  int dy;
};

constexpr Pass kAdam7[7] = {
    {0, 0, 8, 8}, {4, 0, 8, 8}, {0, 4, 4, 8}, {2, 0, 4, 4}, {0, 2, 2, 4}, {1, 0, 2, 2}, {0, 1, 1, 2},
};

struct Meta {
  uint32_t width = 0;
  uint32_t height = 0;
  uint32_t depth = 0;
  uint32_t color = 0;
  uint32_t interlace = 0;
  bool have_trns_gray = false;
  uint32_t trns_gray = 0;
  bool have_trns_rgb = false;
  uint32_t trns_r[3] = {0, 0, 0};
  std::vector<std::array<uint8_t, 3>> palette;
  std::vector<uint8_t> palette_alpha;
};

// Converts one unfiltered scanline of a pass into RGBA pixels.
bool decode_row(const Meta& m, const uint8_t* row, int y, int x0, int dx, Image& img) {
  const size_t bits_per_pixel = size_t(color_channels(m.color)) * m.depth;
  const uint32_t mask = (1u << m.depth) - 1u;
  auto sample = [&](int x, int ch) -> uint32_t {
    const size_t bit = size_t(x) * bits_per_pixel + size_t(ch) * m.depth;
    const size_t off = bit / 8;
    if (m.depth == 8) return row[off];
    if (m.depth == 16) return (uint32_t(row[off]) << 8) | row[off + 1];
    const int shift = 8 - static_cast<int>(m.depth) - static_cast<int>(bit % 8);
    return (uint32_t(row[off]) >> shift) & mask;
  };
  auto to8 = [&](uint32_t s) -> uint8_t {
    if (m.depth == 8) return static_cast<uint8_t>(s);
    if (m.depth == 16) return static_cast<uint8_t>(s >> 8);
    return static_cast<uint8_t>((s * 255u) / mask);
  };
  const int pw = static_cast<int>(m.width > uint32_t(x0) ? (m.width - uint32_t(x0) + uint32_t(dx) - 1u) / uint32_t(dx) : 0u);
  for (int x = 0; x < pw; ++x) {
    uint8_t r = 0, g = 0, b = 0, a = 255;
    switch (m.color) {
      case 0: {
        const uint32_t s = sample(x, 0);
        r = g = b = to8(s);
        if (m.have_trns_gray && s == m.trns_gray) a = 0;
        break;
      }
      case 2: {
        const uint32_t sr = sample(x, 0);
        const uint32_t sg = sample(x, 1);
        const uint32_t sb = sample(x, 2);
        r = to8(sr);
        g = to8(sg);
        b = to8(sb);
        if (m.have_trns_rgb && sr == m.trns_r[0] && sg == m.trns_r[1] && sb == m.trns_r[2]) a = 0;
        break;
      }
      case 3: {
        const uint32_t idx = sample(x, 0);
        if (idx >= m.palette.size()) return false;
        const auto& c = m.palette[idx];
        r = c[0];
        g = c[1];
        b = c[2];
        a = idx < m.palette_alpha.size() ? m.palette_alpha[idx] : 255;
        break;
      }
      case 4: {
        const uint32_t s = sample(x, 0);
        r = g = b = to8(s);
        a = to8(sample(x, 1));
        break;
      }
      case 6: {
        r = to8(sample(x, 0));
        g = to8(sample(x, 1));
        b = to8(sample(x, 2));
        a = to8(sample(x, 3));
        break;
      }
      default:
        return false;
    }
    const size_t dx_pos = size_t(x0) + size_t(x) * size_t(dx);
    if (dx_pos >= size_t(m.width) || y < 0 || size_t(y) >= size_t(m.height)) return false;
    const size_t o = (size_t(y) * size_t(m.width) + dx_pos) * 4;
    img.rgba[o] = r;
    img.rgba[o + 1] = g;
    img.rgba[o + 2] = b;
    img.rgba[o + 3] = a;
  }
  return true;
}

char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower_trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(ascii_lower(c));
  return out;
}

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

bool looks_like_png(std::string_view data) {
  static constexpr unsigned char kSig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
  if (data.size() < 8) return false;
  for (size_t i = 0; i < 8; ++i) {
    if (static_cast<unsigned char>(data[i]) != kSig[i]) return false;
  }
  return true;
}

bool decode_png(std::string_view data, Image& out, std::string& err) {
  out = Image{};
  err.clear();
  if (!looks_like_png(data)) return fail(err, "not a PNG file");

  Meta m;
  bool have_ihdr = false;
  bool have_plte = false;
  bool have_iend = false;
  bool have_idat = false;
  std::vector<uint8_t> idat;

  size_t pos = 8;
  while (pos < data.size()) {
    if (data.size() - pos < 12) return fail(err, "truncated file");
    const auto* base = reinterpret_cast<const uint8_t*>(data.data());
    const uint32_t len = be32(base + pos);
    const uint8_t* type = base + pos + 4;
    if (len > kMaxChunkBytes || size_t(len) > data.size() - pos - 12) return fail(err, "truncated file");
    const uint8_t* payload = base + pos + 8;
    const uint32_t crc = be32(payload + len);
    const uLong calc = crc32(crc32(0L, Z_NULL, 0), type, static_cast<uInt>(len + 4));
    if (calc != crc) return fail(err, "bad chunk CRC");

    if (!have_ihdr) {
      if (!fourcc(type, "IHDR") || len != 13) return fail(err, "missing header");
      m.width = be32(payload);
      m.height = be32(payload + 4);
      m.depth = payload[8];
      m.color = payload[9];
      const uint32_t comp = payload[10];
      const uint32_t filter = payload[11];
      m.interlace = payload[12];
      if (m.width == 0 || m.height == 0 || m.width > uint32_t(kMaxDimension) || m.height > uint32_t(kMaxDimension)) {
        return fail(err, "image too large");
      }
      if (size_t(m.width) * size_t(m.height) > kMaxPixels) return fail(err, "image too large");
      if (!valid_depth(m.color, m.depth) || comp != 0 || filter != 0 || m.interlace > 1) {
        return fail(err, "unsupported header");
      }
      have_ihdr = true;
    } else if (fourcc(type, "IHDR")) {
      return fail(err, "duplicate header");
    } else if (fourcc(type, "PLTE")) {
      if (have_idat) return fail(err, "palette after image data");
      if (len == 0 || len % 3 != 0 || len > 768) return fail(err, "bad palette");
      m.palette.clear();
      for (uint32_t i = 0; i < len; i += 3) {
        m.palette.push_back({payload[i], payload[i + 1], payload[i + 2]});
      }
      have_plte = true;
    } else if (fourcc(type, "tRNS")) {
      if (have_idat) return fail(err, "transparency after image data");
      if (m.color == 3) {
        if (len > m.palette.size()) return fail(err, "bad transparency chunk");
        m.palette_alpha.assign(payload, payload + len);
      } else if (m.color == 0 && len == 2) {
        m.have_trns_gray = true;
        m.trns_gray = be16(payload);
      } else if (m.color == 2 && len == 6) {
        m.have_trns_rgb = true;
        m.trns_r[0] = be16(payload);
        m.trns_r[1] = be16(payload + 2);
        m.trns_r[2] = be16(payload + 4);
      }
    } else if (fourcc(type, "IDAT")) {
      have_idat = true;
      if (idat.size() + len > kMaxIdatBytes) return fail(err, "image data too large");
      idat.insert(idat.end(), payload, payload + len);
    } else if (fourcc(type, "IEND")) {
      if (len != 0) return fail(err, "bad end chunk");
      have_iend = true;
      pos += 12 + len;
      break;
    } else if (critical_chunk(type)) {
      return fail(err, "unknown critical chunk");
    }
    pos += 12 + len;
  }
  if (!have_ihdr) return fail(err, "missing header");
  if (!have_iend) return fail(err, "truncated file");
  if (!have_idat) return fail(err, "missing image data");
  if (m.color == 3 && !have_plte) return fail(err, "missing palette");

  // Expected inflated size: each pass has a filter byte per row plus its
  // packed row bytes.
  const size_t bits_per_pixel = size_t(color_channels(m.color)) * m.depth;
  const size_t bpp = std::max<size_t>(1, (bits_per_pixel + 7) / 8);
  std::array<Pass, 7> passes{};
  size_t pass_count = 0;
  if (m.interlace == 1) {
    for (const Pass& p : kAdam7) passes[pass_count++] = p;
  } else {
    passes[pass_count++] = Pass{0, 0, 1, 1};
  }
  size_t expected = 0;
  for (size_t pi = 0; pi < pass_count; ++pi) {
    const Pass& p = passes[pi];
    const int pw = (m.width > uint32_t(p.x0)) ? static_cast<int>((m.width - uint32_t(p.x0) + uint32_t(p.dx) - 1u) / uint32_t(p.dx)) : 0;
    const int ph = (m.height > uint32_t(p.y0)) ? static_cast<int>((m.height - uint32_t(p.y0) + uint32_t(p.dy) - 1u) / uint32_t(p.dy)) : 0;
    if (pw == 0 || ph == 0) continue;
    const size_t row_bytes = (size_t(pw) * bits_per_pixel + 7) / 8;
    expected += size_t(ph) * (row_bytes + 1);
  }
  if (expected == 0) return fail(err, "image too large");

  std::vector<uint8_t> raw(expected + 1, 0);
  z_stream zs{};
  if (inflateInit(&zs) != Z_OK) return fail(err, "zlib init failed");
  zs.next_in = const_cast<Bytef*>(reinterpret_cast<const Bytef*>(idat.data()));
  zs.avail_in = static_cast<uInt>(idat.size());
  zs.next_out = reinterpret_cast<Bytef*>(raw.data());
  zs.avail_out = static_cast<uInt>(raw.size());
  const int rc = inflate(&zs, Z_FINISH);
  const size_t produced = static_cast<size_t>(zs.total_out);
  inflateEnd(&zs);
  if (rc != Z_STREAM_END) return fail(err, "corrupt image data");
  if (produced > expected) return fail(err, "too much image data");
  if (produced < expected) return fail(err, "not enough image data");

  Image img;
  img.width = static_cast<int>(m.width);
  img.height = static_cast<int>(m.height);
  img.rgba.assign(size_t(m.width) * size_t(m.height) * 4, 0);

  size_t off = 0;
  for (size_t pi = 0; pi < pass_count; ++pi) {
    const Pass& p = passes[pi];
    const int pw = (m.width > uint32_t(p.x0)) ? static_cast<int>((m.width - uint32_t(p.x0) + uint32_t(p.dx) - 1u) / uint32_t(p.dx)) : 0;
    const int ph = (m.height > uint32_t(p.y0)) ? static_cast<int>((m.height - uint32_t(p.y0) + uint32_t(p.dy) - 1u) / uint32_t(p.dy)) : 0;
    if (pw == 0 || ph == 0) continue;
    const size_t row_bytes = (size_t(pw) * bits_per_pixel + 7) / 8;
    std::vector<uint8_t> prev(row_bytes, 0);
    std::vector<uint8_t> cur(row_bytes, 0);
    for (int y = 0; y < ph; ++y) {
      if (off + 1 + row_bytes > expected) return fail(err, "not enough image data");
      const uint8_t filter = raw[off];
      std::memcpy(cur.data(), raw.data() + off + 1, row_bytes);
      off += 1 + row_bytes;
      if (!unfilter_row(cur, prev, row_bytes, bpp, filter)) return fail(err, "bad scanline filter");
      const int dest_y = p.y0 + y * p.dy;
      if (!decode_row(m, cur.data(), dest_y, p.x0, p.dx, img)) return fail(err, "bad image data");
      prev.swap(cur);
    }
  }
  out = std::move(img);
  return true;
}

bool decode_base64(std::string_view in, std::vector<uint8_t>& out) {
  out.clear();
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') continue;
    if (c == '=') break;
    int v = -1;
    if (c >= 'A' && c <= 'Z') v = c - 'A';
    else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
    else if (c >= '0' && c <= '9') v = c - '0' + 52;
    else if (c == '+') v = 62;
    else if (c == '/') v = 63;
    else return false;
    acc = (acc << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<uint8_t>((acc >> bits) & 0xff));
    }
  }
  // Leftover bits must be zero padding (2 or 4 bits for valid base64).
  if (bits >= 6) return false;
  if (bits > 0 && (acc & ((1u << bits) - 1u)) != 0) return false;
  return true;
}

bool decode_png_data_uri(std::string_view uri, Image& out, std::string& err) {
  out = Image{};
  err.clear();
  if (uri.size() < 5 || lower_trim(uri.substr(0, 5)) != "data:") return fail(err, "not a data URI");
  const size_t comma = uri.find(',');
  if (comma == std::string_view::npos) return fail(err, "malformed data URI");
  const std::string_view meta = uri.substr(5, comma - 5);
  const size_t semi = meta.find(';');
  const std::string type = lower_trim(meta.substr(0, semi == std::string_view::npos ? meta.size() : semi));
  if (type != "image/png") return fail(err, "not a PNG data URI");
  const std::string meta_lower = lower_trim(meta);
  const bool base64 = meta_lower.find("base64") != std::string::npos;
  const std::string_view payload = uri.substr(comma + 1);
  std::string bytes;
  if (base64) {
    std::vector<uint8_t> dec;
    if (!decode_base64(payload, dec)) return fail(err, "bad base64 data");
    bytes.assign(dec.begin(), dec.end());
  } else {
    bytes.reserve(payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
      const char c = payload[i];
      if (c == '%' && i + 2 < payload.size() && hex_val(payload[i + 1]) >= 0 && hex_val(payload[i + 2]) >= 0) {
        bytes.push_back(static_cast<char>((hex_val(payload[i + 1]) << 4) | hex_val(payload[i + 2])));
        i += 2;
      } else {
        bytes.push_back(c);
      }
    }
  }
  return decode_png(bytes, out, err);
}

}  // namespace btui::image
