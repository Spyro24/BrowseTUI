#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>

namespace btui::html {

enum class Encoding {
  Utf8,
  Utf16Le,
  Utf16Be,
  Cp1250,
  Cp1251,
  Cp1252,
  Cp1253,
  Cp1254,
  Cp1255,
  Cp1256,
  Cp1257,
  Cp1258,
  Cp874,
  Iso8859_2,
  Iso8859_3,
  Iso8859_4,
  Iso8859_5,
  Iso8859_6,
  Iso8859_7,
  Iso8859_8,
  Iso8859_10,
  Iso8859_13,
  Iso8859_14,
  Iso8859_15,
  Iso8859_16,
  Koi8R,
  Koi8U,
  MacRoman,
  Ibm866,
};

// Maps a WHATWG encoding label (case/whitespace insensitive) to an encoding.
// Returns nullopt for labels btui does not decode yet (CJK, ISO-2022-*); the
// charset sniffer then falls back to windows-1252.
std::optional<Encoding> encoding_from_label(std::string_view label);

// Canonical name ("utf-8", "windows-1252", ...).
std::string_view encoding_name(Encoding enc);

// Decodes bytes with enc, dropping skip_bom leading BOM bytes. Invalid input
// becomes U+FFFD following the WHATWG decoder error rules.
std::string decode_bytes(std::string_view bytes, Encoding enc, size_t skip_bom = 0);

struct SniffResult {
  Encoding encoding = Encoding::Cp1252;
  size_t bom_len = 0;           // bytes of BOM to drop before decoding
  bool from_transport = false;  // Content-Type charset was used
  bool from_prescan = false;    // a <meta>/<?xml> prescan picked the encoding
};

// Sniffs an HTML document's encoding: BOM, then the Content-Type charset
// parameter, then a <meta> prescan over the first 1024 bytes, then the
// windows-1252 fallback.
SniffResult sniff_encoding(std::string_view bytes, std::string_view content_type);

// Extracts the charset= parameter from a Content-Type value ("" if absent).
std::string_view content_type_charset(std::string_view content_type);

// Result of CSS style sheet byte-stream decoding per CSS Syntax: BOM first,
// then a fallback encoding from the transport charset, an initial
// `@charset "...";` rule (searched in the first 1024 bytes), the referring
// document/stylesheet environment encoding, or UTF-8. text is UTF-8.
struct CssDecodeResult {
  std::string text;
  Encoding encoding = Encoding::Utf8;  // encoding actually used to decode
  size_t bom_len = 0;                  // bytes of BOM dropped
};

CssDecodeResult decode_stylesheet(std::string_view bytes, std::string_view content_type,
                                  std::optional<Encoding> environment = std::nullopt);

// Prescans raw markup (first limit bytes) for <meta charset>,
// <meta http-equiv="content-type" content="...charset=..."> or
// <?xml ... encoding="...">. Returns nullopt when none decodes to an encoding.
std::optional<Encoding> prescan_meta_encoding(std::string_view bytes, size_t limit = 1024);

}  // namespace btui::html
