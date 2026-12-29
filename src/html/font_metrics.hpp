#pragma once

// Real font metric lookup for CSS font-relative units.
//
// Supports built-in metric presets for generic families and common fonts, plus
// a compact SFNT (TrueType/OpenType) parser for head/hhea/maxp/hmtx/OS/2 and
// cmap format 4/12 tables. Glyph outlines are not rasterized here; the values
// feed ch/ex/cap/ic/lh and line-height calculations in the CSS layout engine.
// Optional runtime loading: set BTUI_FONT_METRICS to an SFNT file path.

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::html {

struct FontMetrics {
  struct Cmap4Seg {
    uint16_t start = 0;
    uint16_t end = 0;
    int16_t delta = 0;
    uint16_t range_offset = 0;
  };
  struct Cmap12Group {
    uint32_t start = 0;
    uint32_t end = 0;
    uint32_t start_glyph = 0;
  };

  int units_per_em = 1000;
  int ascent = 800;
  int descent = -200;
  int line_gap = 200;
  int x_height = 520;
  int cap_height = 700;
  int zero_advance = 500;
  int space_advance = 500;
  int cjk_advance = 1000;
  uint16_t num_glyphs = 0;
  uint16_t num_hmetrics = 0;
  std::vector<uint16_t> hmtx;
  std::vector<Cmap4Seg> cmap4;
  std::vector<uint16_t> cmap4_glyph_ids;
  std::vector<Cmap12Group> cmap12;
  bool parsed = false;

  double ratio_ch() const {
    return units_per_em > 0 ? static_cast<double>(zero_advance) / static_cast<double>(units_per_em) : 0.5;
  }
  double ratio_ex() const {
    return units_per_em > 0 ? static_cast<double>(x_height) / static_cast<double>(units_per_em) : 0.52;
  }
  double ratio_cap() const {
    return units_per_em > 0 ? static_cast<double>(cap_height) / static_cast<double>(units_per_em) : 0.7;
  }
  double ratio_ic() const {
    return units_per_em > 0 ? static_cast<double>(cjk_advance) / static_cast<double>(units_per_em) : 1.0;
  }
  double ratio_lh() const {
    if (units_per_em <= 0) return 1.2;
    const double h = static_cast<double>(ascent - descent + line_gap) / static_cast<double>(units_per_em);
    return h > 0.1 ? h : 1.2;
  }
  double ch_px(int font_px) const { return static_cast<double>(font_px) * ratio_ch(); }
  double ex_px(int font_px) const { return static_cast<double>(font_px) * ratio_ex(); }
  double cap_px(int font_px) const { return static_cast<double>(font_px) * ratio_cap(); }
  double ic_px(int font_px) const { return static_cast<double>(font_px) * ratio_ic(); }
  double lh_px(int font_px) const { return static_cast<double>(font_px) * ratio_lh(); }

  int glyph_id(uint32_t cp) const {
    for (const Cmap12Group& g : cmap12) {
      if (cp >= g.start && cp <= g.end) {
        const uint32_t gid = g.start_glyph + (cp - g.start);
        return gid <= 0xffffu ? static_cast<int>(gid) : 0;
      }
    }
    if (cp > 0xffffu) return 0;
    const uint16_t c = static_cast<uint16_t>(cp);
    for (size_t i = 0; i < cmap4.size(); ++i) {
      const Cmap4Seg& seg = cmap4[i];
      if (c < seg.start || c > seg.end) continue;
      if (seg.range_offset == 0) {
        const uint16_t gid = static_cast<uint16_t>((static_cast<uint32_t>(c) + static_cast<uint16_t>(seg.delta)) & 0xffffu);
        return static_cast<int>(gid);
      }
      const long long rel = static_cast<long long>(seg.range_offset / 2) - static_cast<long long>(cmap4.size() - i) +
                            static_cast<long long>(c - seg.start);
      if (rel < 0 || static_cast<size_t>(rel) >= cmap4_glyph_ids.size()) return 0;
      const uint16_t raw = cmap4_glyph_ids[static_cast<size_t>(rel)];
      if (raw == 0) return 0;
      return static_cast<int>(static_cast<uint16_t>((raw + static_cast<uint16_t>(seg.delta)) & 0xffffu));
    }
    return 0;
  }

  int advance_units(uint32_t cp) const {
    const int gid = glyph_id(cp);
    if (gid > 0 && !hmtx.empty()) {
      const size_t idx = static_cast<size_t>(gid);
      if (idx < hmtx.size()) return hmtx[idx];
      return hmtx.back();
    }
    if (cp == U' ') return space_advance;
    if (cp == U'0') return zero_advance;
    return 0;
  }
};

namespace detail {

inline uint16_t font_u16(const uint8_t* p) {
  return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]));
}
inline int16_t font_i16(const uint8_t* p) { return static_cast<int16_t>(font_u16(p)); }
inline uint32_t font_u32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
inline std::string lower_font_family(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
  return out;
}

}  // namespace detail

// Parses core metric tables from an SFNT (TTF/OTF) byte buffer.
inline bool parse_sfnt_metrics(const uint8_t* data, size_t size, FontMetrics& out) {
  using detail::font_i16;
  using detail::font_u16;
  using detail::font_u32;
  if (data == nullptr || size < 12) return false;
  const uint32_t magic = font_u32(data);
  // 0x00010000 TrueType, 'true', 'OTTO' (CFF), 'ttcf' collection unsupported.
  if (!(magic == 0x00010000u || magic == 0x74727565u || magic == 0x4f54544fu)) return false;
  const uint16_t num_tables = font_u16(data + 4);
  if (num_tables == 0 || size < 12u + static_cast<size_t>(num_tables) * 16u) return false;

  struct TableSpan {
    const uint8_t* p = nullptr;
    size_t len = 0;
  };
  auto find_table = [&](const char tag[4]) -> TableSpan {
    for (size_t i = 0; i < num_tables; ++i) {
      const size_t off = 12u + i * 16u;
      if (data[off] == static_cast<uint8_t>(tag[0]) && data[off + 1] == static_cast<uint8_t>(tag[1]) &&
          data[off + 2] == static_cast<uint8_t>(tag[2]) && data[off + 3] == static_cast<uint8_t>(tag[3])) {
        const uint32_t toff = font_u32(data + off + 8);
        const uint32_t tlen = font_u32(data + off + 12);
        if (static_cast<size_t>(toff) <= size && static_cast<size_t>(tlen) <= size - static_cast<size_t>(toff)) {
          return TableSpan{data + toff, static_cast<size_t>(tlen)};
        }
        return TableSpan{};
      }
    }
    return TableSpan{};
  };
  auto span_has = [](const TableSpan& t, size_t off, size_t n) {
    return t.p != nullptr && off <= t.len && n <= t.len - off;
  };

  const TableSpan head = find_table("head");
  const TableSpan hhea = find_table("hhea");
  const TableSpan maxp = find_table("maxp");
  const TableSpan hmtx = find_table("hmtx");
  const TableSpan cmap = find_table("cmap");
  const TableSpan os2 = find_table("OS/2");
  if (!span_has(head, 18, 4) || !span_has(hhea, 4, 6)) return false;

  FontMetrics m;
  const uint32_t upem = font_u32(head.p + 18);  // unitsPerEm
  if (upem < 16 || upem > 65536) return false;
  m.units_per_em = static_cast<int>(upem);
  m.ascent = font_i16(hhea.p + 4);
  m.descent = font_i16(hhea.p + 6);
  m.line_gap = font_i16(hhea.p + 8);
  if (span_has(maxp, 4, 2)) m.num_glyphs = font_u16(maxp.p + 4);
  if (span_has(hhea, 34, 2)) m.num_hmetrics = font_u16(hhea.p + 34);
  if (span_has(hmtx, 0, 2) && m.num_hmetrics > 0 && m.num_hmetrics <= 0x8000u) {
    // hmtx starts with numberOfHMetrics pairs of uint16 advance/lsb until the
    // table end; we conservatively cap by 65536 entries and by the table size.
    const size_t n = std::min(static_cast<size_t>(m.num_hmetrics), hmtx.len / 4u);
    m.hmtx.assign(n, 0);
    for (size_t i = 0; i < n; ++i) m.hmtx[i] = font_u16(hmtx.p + i * 4);
  }
  if (span_has(os2, 0, 2)) {
    const uint16_t ver = font_u16(os2.p + 0);
    if (ver >= 2 && span_has(os2, 86, 4)) {
      m.x_height = font_i16(os2.p + 86);
      m.cap_height = font_i16(os2.p + 88);
    }
  }

  if (span_has(cmap, 0, 4)) {
    const uint16_t num_sub = font_u16(cmap.p + 2);
    const size_t dir_bytes = 4u + static_cast<size_t>(num_sub) * 8u;
    if (dir_bytes <= cmap.len) {
      struct SubSpan {
        const uint8_t* p = nullptr;
        size_t len = 0;
        uint16_t fmt = 0;
      };
      SubSpan best4;
      SubSpan best12;
      for (size_t i = 0; i < num_sub; ++i) {
        const size_t rec = 4u + i * 8u;
        const uint16_t platform = font_u16(cmap.p + rec);
        const uint16_t enc = font_u16(cmap.p + rec + 2);
        const uint32_t off = font_u32(cmap.p + rec + 4);
        if (static_cast<size_t>(off) > cmap.len || cmap.len - static_cast<size_t>(off) < 2u) continue;
        const uint8_t* sub = cmap.p + off;
        const size_t avail = cmap.len - static_cast<size_t>(off);
        const uint16_t fmt = font_u16(sub);
        const bool unicode = platform == 0 || (platform == 3 && (enc == 1 || enc == 10));
        if (!unicode) continue;
        size_t sub_len = avail;
        if (fmt == 4) {
          if (avail < 4u) continue;
          sub_len = std::min(static_cast<size_t>(font_u16(sub + 2)), avail);
          if (sub_len < 14u) continue;
          if (best4.p == nullptr) best4 = SubSpan{sub, sub_len, fmt};
        } else if (fmt == 12) {
          if (avail < 16u) continue;
          const uint32_t declared = font_u32(sub + 4);
          if (declared < 16u) continue;
          sub_len = std::min(static_cast<size_t>(declared), avail);
          if (best12.p == nullptr) best12 = SubSpan{sub, sub_len, fmt};
        }
      }
      if (best12.p != nullptr) {
        const size_t ngroups = static_cast<size_t>(font_u32(best12.p + 12));
        if (ngroups <= 0x10000u && ngroups <= (best12.len - 16u) / 12u) {
          for (size_t i = 0; i < ngroups; ++i) {
            const uint8_t* g = best12.p + 16u + i * 12u;
            FontMetrics::Cmap12Group gr;
            gr.start = font_u32(g);
            gr.end = font_u32(g + 4);
            gr.start_glyph = font_u32(g + 8);
            if (gr.start <= gr.end && gr.end <= 0x10ffffu) m.cmap12.push_back(gr);
          }
        }
      }
      if (best4.p != nullptr) {
        const uint16_t seg_x2 = font_u16(best4.p + 6);
        if (seg_x2 >= 2 && (seg_x2 % 2) == 0) {
          const size_t nseg = static_cast<size_t>(seg_x2 / 2);
          const size_t arrays_end = 16u + nseg * 8u;
          if (arrays_end <= best4.len) {
            const uint8_t* end_codes = best4.p + 14;
            const uint8_t* start_codes = end_codes + nseg * 2 + 2;
            const uint8_t* deltas = start_codes + nseg * 2;
            const uint8_t* range_offs = deltas + nseg * 2;
            for (size_t i = 0; i < nseg; ++i) {
              FontMetrics::Cmap4Seg seg;
              seg.end = font_u16(end_codes + i * 2);
              seg.start = font_u16(start_codes + i * 2);
              seg.delta = font_i16(deltas + i * 2);
              seg.range_offset = font_u16(range_offs + i * 2);
              m.cmap4.push_back(seg);
            }
            // Copy glyphIdArray bytes as uint16 array for relative lookups.
            const size_t off = arrays_end;
            if (off < best4.len) {
              const size_t n = (best4.len - off) / 2;
              m.cmap4_glyph_ids.resize(n, 0);
              for (size_t i = 0; i < n; ++i) m.cmap4_glyph_ids[i] = font_u16(best4.p + off + i * 2);
            }
          }
        }
      }
    }
  }

  m.zero_advance = m.advance_units(U'0');
  m.space_advance = m.advance_units(U' ');
  if (m.zero_advance <= 0) m.zero_advance = m.units_per_em / 2;
  if (m.space_advance <= 0) m.space_advance = m.zero_advance;
  const int cjk_gid = m.glyph_id(0x4e00u);
  if (cjk_gid > 0) {
    const size_t idx = static_cast<size_t>(cjk_gid);
    m.cjk_advance = idx < m.hmtx.size() ? static_cast<int>(m.hmtx[idx]) : m.units_per_em;
  } else {
    m.cjk_advance = m.units_per_em;
  }
  if (m.x_height <= 0) m.x_height = static_cast<int>(m.units_per_em * 52 / 100);
  if (m.cap_height <= 0) m.cap_height = static_cast<int>(m.units_per_em * 70 / 100);
  if (m.ascent <= m.descent) {
    m.ascent = static_cast<int>(m.units_per_em * 80 / 100);
    m.descent = -static_cast<int>(m.units_per_em * 20 / 100);
  }
  m.parsed = true;
  out = std::move(m);
  return true;
}

inline FontMetrics font_metrics_for_style(const std::vector<std::string>& families, int weight, bool italic) {
  (void)weight;
  (void)italic;
  static bool env_checked = false;
  static FontMetrics env_metrics;
  if (!env_checked) {
    env_checked = true;
    if (const char* path = std::getenv("BTUI_FONT_METRICS"); path != nullptr && *path != '\0') {
      std::ifstream in(path, std::ios::binary);
      if (in) {
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (!bytes.empty() && bytes.size() <= 64u * 1024u * 1024u) {
          parse_sfnt_metrics(bytes.data(), bytes.size(), env_metrics);
        }
      }
    }
  }
  if (env_metrics.parsed) return env_metrics;

  // Pick a family-specific preset. Values are expressed in 1000 units per em.
  // The default monospace preset keeps 0.5em zero advance to match terminal
  // cell metrics at the default 8x16 cell grid.
  std::string first;
  for (const std::string& f : families) {
    const std::string lo = detail::lower_font_family(f);
    if (lo.empty()) continue;
    first = lo;
    break;
  }
  FontMetrics m;
  if (first.find("mono") != std::string::npos || first.find("courier") != std::string::npos ||
      first.find("consol") != std::string::npos || first.find("code") != std::string::npos ||
      first.empty()) {
    m.units_per_em = 1000;
    m.ascent = 800;
    m.descent = -200;
    m.line_gap = 0;
    m.x_height = 520;
    m.cap_height = 700;
    m.zero_advance = 500;
    m.space_advance = 500;
    m.cjk_advance = 1000;
  } else if (first.find("serif") != std::string::npos || first.find("times") != std::string::npos ||
             first.find("georgia") != std::string::npos) {
    m.units_per_em = 1000;
    m.ascent = 891;
    m.descent = -216;
    m.line_gap = 42;
    m.x_height = 450;
    m.cap_height = 662;
    m.zero_advance = 500;
    m.space_advance = 250;
    m.cjk_advance = 1000;
  } else {
    // sans-serif / system-ui / default proportional
    m.units_per_em = 1000;
    m.ascent = 927;
    m.descent = -244;
    m.line_gap = 0;
    m.x_height = 519;
    m.cap_height = 700;
    m.zero_advance = 560;
    m.space_advance = 260;
    m.cjk_advance = 1000;
  }
  return m;
}

}  // namespace btui::html
