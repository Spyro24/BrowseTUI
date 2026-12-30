// Unit tests for the HTML module (entities, charset, tokenizer, tree builder,
// text extraction, page sniffing). Built as btui_html_test, run via CTest.
#include <zlib.h>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/charset.hpp"
#include "html/dom.hpp"
#include "html/entities.hpp"
#include "html/layout.hpp"
#include "term/screen.hpp"
#include "html/page.hpp"
#include "html/parser.hpp"
#include "html/style.hpp"
#include "html/style_internal.hpp"
#include "html/text.hpp"
#include "html/tokenizer.hpp"
#include "image/art.hpp"
#include "image/decode.hpp"
#include "image/gif.hpp"
#include "image/png.hpp"
#include "svg/svg.hpp"
#include "xml/xml.hpp"

using namespace btui::html;
namespace image = btui::image;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
    }                                                                            \
  } while (0)

std::string visible(std::string_view s) {
  std::string out;
  for (char c : s) {
    if (c == '\n') out += "\\n";
    else if (c == '\r') out += "\\r";
    else if (c == '\t') out += "\\t";
    else out.push_back(c);
  }
  return out;
}

void expect_str_impl(std::string_view got, std::string_view want, const char* what, int line) {
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: %s\n  got:  [%s]\n  want: [%s]\n", __FILE__, line, what,
                 visible(got).c_str(), visible(want).c_str());
  }
}

#define EXPECT_STR(got, want) expect_str_impl((got), (want), #got, __LINE__)

std::string bytes(std::initializer_list<int> xs) {
  std::string s;
  for (int x : xs) s.push_back(static_cast<char>(x));
  return s;
}

std::string u8(std::initializer_list<char32_t> cps) {
  std::string out;
  for (char32_t cp : cps) {
    if (cp <= 0x7F) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
  }
  return out;
}

std::string text_of(std::string_view html) {
  ParseResult r = parse_html(std::string(html));
  return extract_text(r.doc);
}

void expect_text(std::string_view html, std::string_view want, int line) {
  ParseResult r = parse_html(std::string(html));
  const std::string got = extract_text(r.doc);
  ++g_checks;
  if (got != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s:%d: text of [%s]\n  got:  [%s]\n  want: [%s]\n", __FILE__, line,
                 visible(html).c_str(), visible(got).c_str(), visible(want).c_str());
  }
}

#define CHECK_TEXT(html, want) expect_text((html), (want), __LINE__)

bool has_text(std::string_view html, std::string_view needle) {
  const std::string t = text_of(html);
  return t.find(needle) != std::string::npos;
}

bool utf8_valid(std::string_view s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    size_t len = 0;
    uint32_t cp = 0;
    if (c < 0x80) {
      ++i;
      continue;
    } else if ((c & 0xE0) == 0xC0) {
      len = 2;
      cp = c & 0x1F;
    } else if ((c & 0xF0) == 0xE0) {
      len = 3;
      cp = c & 0x0F;
    } else if ((c & 0xF8) == 0xF0) {
      len = 4;
      cp = c & 0x07;
    } else {
      return false;
    }
    if (i + len > s.size()) return false;
    for (size_t k = 1; k < len; ++k) {
      const unsigned char cc = static_cast<unsigned char>(s[i + k]);
      if ((cc & 0xC0) != 0x80) return false;
      cp = (cp << 6) | (cc & 0x3F);
    }
    const bool overlong = (len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000);
    if (overlong || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return false;
    i += len;
  }
  return true;
}

// Finds the element with this tag under n (nullptr if none).
const Node* find_in(const Node* n, std::string_view tag) { return find_first(n, tag); }

// Like find_first, but ignores the namespace (for SVG / MathML elements).
const Node* find_any(const Node* n, std::string_view tag) {
  if (n == nullptr) return nullptr;
  if (n->is_element(tag)) return n;
  for (const auto& c : n->children) {
    if (const Node* f = find_any(c.get(), tag); f != nullptr) return f;
  }
  return nullptr;
}

const Node* child_at(const Node* n, size_t idx) {
  return idx < n->children.size() ? n->children[idx].get() : nullptr;
}

std::vector<Token> tokenize(const std::string& input) {
  Tokenizer tk(input);
  std::vector<Token> out;
  for (;;) {
    Token t = tk.next();
    if (t.type == TokenType::Eof) break;
    out.push_back(std::move(t));
  }
  return out;
}

// ---------------------------------------------------------------- entities

void test_entities() {
  std::string out;
  size_t n = 0;
  CHECK(decode_named_ref("amp;", false, n, out));
  CHECK(n == 4);
  EXPECT_STR(out, "&");

  out.clear();
  CHECK(decode_named_ref("AMP;", false, n, out));
  EXPECT_STR(out, "&");

  out.clear();
  CHECK(decode_named_ref("nbsp;x", true, n, out));
  CHECK(n == 5);
  EXPECT_STR(out, bytes({0xC2, 0xA0}));

  out.clear();
  CHECK(decode_named_ref("mdash;", false, n, out));
  EXPECT_STR(out, bytes({0xE2, 0x80, 0x94}));

  out.clear();
  CHECK(decode_named_ref("notin;", false, n, out));
  CHECK(n == 6);
  EXPECT_STR(out, bytes({0xE2, 0x88, 0x89}));

  // Legacy names without ';': decoded in text, but not in attributes when
  // followed by an alphanumeric or '='.
  out.clear();
  CHECK(decode_named_ref("copy x", false, n, out));
  CHECK(n == 4);
  EXPECT_STR(out, bytes({0xC2, 0xA9}));

  out.clear();
  CHECK(!decode_named_ref("copyx", true, n, out));
  out.clear();
  CHECK(decode_named_ref("copyx", false, n, out));
  CHECK(n == 4);
  EXPECT_STR(out, bytes({0xC2, 0xA9}));

  out.clear();
  CHECK(!decode_named_ref("copy=1", true, n, out));
  out.clear();
  CHECK(decode_named_ref("copy;x", true, n, out));
  CHECK(n == 5);
  EXPECT_STR(out, bytes({0xC2, 0xA9}));

  // "not" is a legacy prefix of "notin;": longest match wins.
  out.clear();
  CHECK(decode_named_ref("notit;", false, n, out));
  CHECK(n == 3);
  EXPECT_STR(out, bytes({0xC2, 0xAC}));

  // At end of input the attribute exception does not apply.
  out.clear();
  CHECK(decode_named_ref("amp", true, n, out));
  CHECK(n == 3);
  EXPECT_STR(out, "&");

  out.clear();
  CHECK(!decode_named_ref("bogus;", false, n, out));
  CHECK(!decode_named_ref(";", false, n, out));
  CHECK(!decode_named_ref("", false, n, out));

  // Numeric references.
  out.clear();
  CHECK(decode_numeric_ref("65;", n, out));
  CHECK(n == 3);
  EXPECT_STR(out, "A");

  out.clear();
  CHECK(decode_numeric_ref("x41;", n, out));
  CHECK(n == 4);
  EXPECT_STR(out, "A");

  out.clear();
  CHECK(decode_numeric_ref("X41", n, out));  // missing ';' still decodes
  CHECK(n == 3);
  EXPECT_STR(out, "A");

  out.clear();
  CHECK(decode_numeric_ref("0;", n, out));
  EXPECT_STR(out, bytes({0xEF, 0xBF, 0xBD}));

  out.clear();
  CHECK(decode_numeric_ref("xD800;", n, out));
  EXPECT_STR(out, bytes({0xEF, 0xBF, 0xBD}));

  out.clear();
  CHECK(decode_numeric_ref("x110000;", n, out));
  EXPECT_STR(out, bytes({0xEF, 0xBF, 0xBD}));

  out.clear();
  CHECK(decode_numeric_ref("x80;", n, out));  // windows-1252 replacement: euro
  EXPECT_STR(out, bytes({0xE2, 0x82, 0xAC}));

  out.clear();
  CHECK(decode_numeric_ref("x9F;", n, out));
  EXPECT_STR(out, bytes({0xC5, 0xB8}));

  out.clear();
  CHECK(decode_numeric_ref("x1F600;", n, out));
  EXPECT_STR(out, bytes({0xF0, 0x9F, 0x98, 0x80}));

  CHECK(!decode_numeric_ref("xZZ;", n, out));
  CHECK(!decode_numeric_ref(";", n, out));

  out.clear();
  append_code_point(out, 0x41);
  append_code_point(out, 0xD800);
  append_code_point(out, 0x1F600);
  EXPECT_STR(out, std::string("A") + bytes({0xEF, 0xBF, 0xBD, 0xF0, 0x9F, 0x98, 0x80}));
}

// ---------------------------------------------------------------- charset

void test_charset_labels() {
  CHECK(encoding_from_label("UTF-8") == Encoding::Utf8);
  CHECK(encoding_from_label("  utf8 ") == Encoding::Utf8);
  CHECK(encoding_from_label("unicode-1-1-utf-8") == Encoding::Utf8);
  CHECK(encoding_from_label("latin1") == Encoding::Cp1252);
  CHECK(encoding_from_label("ISO-8859-1") == Encoding::Cp1252);
  CHECK(encoding_from_label("us-ascii") == Encoding::Cp1252);
  CHECK(encoding_from_label("windows-1251") == Encoding::Cp1251);
  CHECK(encoding_from_label("KOI8-R") == Encoding::Koi8R);
  CHECK(encoding_from_label("koi8-u") == Encoding::Koi8U);
  CHECK(encoding_from_label("macintosh") == Encoding::MacRoman);
  CHECK(encoding_from_label("ibm866") == Encoding::Ibm866);
  CHECK(encoding_from_label("ISO-8859-2") == Encoding::Iso8859_2);
  CHECK(encoding_from_label("iso-8859-15") == Encoding::Iso8859_15);
  CHECK(encoding_from_label("windows-874") == Encoding::Cp874);
  CHECK(encoding_from_label("windows-1258") == Encoding::Cp1258);
  CHECK(!encoding_from_label("shift_jis").has_value());
  CHECK(!encoding_from_label("gbk").has_value());
  CHECK(!encoding_from_label("iso-2022-jp").has_value());
  CHECK(!encoding_from_label("bogus").has_value());
  CHECK(!encoding_from_label("").has_value());

  EXPECT_STR(encoding_name(Encoding::Utf8), "utf-8");
  EXPECT_STR(encoding_name(Encoding::Cp1252), "windows-1252");
  EXPECT_STR(encoding_name(Encoding::Utf16Le), "utf-16le");
  EXPECT_STR(encoding_name(Encoding::Iso8859_2), "iso-8859-2");
}

void test_charset_decode() {
  // windows-1252: C1 range comes from the Windows table.
  EXPECT_STR(decode_bytes(bytes({0x80}), Encoding::Cp1252), bytes({0xE2, 0x82, 0xAC}));
  EXPECT_STR(decode_bytes(bytes({0x93, 0x94}), Encoding::Cp1252), bytes({0xE2, 0x80, 0x9C, 0xE2, 0x80, 0x9D}));
  EXPECT_STR(decode_bytes(bytes({0xE9}), Encoding::Cp1252), bytes({0xC3, 0xA9}));
  // Undefined windows-1252 slots keep their C1 code point (browser quirk).
  EXPECT_STR(decode_bytes(bytes({0x81}), Encoding::Cp1252), bytes({0xC2, 0x81}));

  // windows-1251 Cyrillic.
  EXPECT_STR(decode_bytes(bytes({0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2}), Encoding::Cp1251),
             bytes({0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5, 0xD1, 0x82}));

  // UTF-8 with BOM skip, invalid bytes and truncated sequences.
  EXPECT_STR(decode_bytes(bytes({0xEF, 0xBB, 0xBF, 'a', 'b'}), Encoding::Utf8, 3), "ab");
  EXPECT_STR(decode_bytes(bytes({'a', 0xC3, '(', 'b'}), Encoding::Utf8),
             std::string("a") + bytes({0xEF, 0xBF, 0xBD}) + "(b");
  EXPECT_STR(decode_bytes(bytes({0xE2, 0x82}), Encoding::Utf8), bytes({0xEF, 0xBF, 0xBD}));
  EXPECT_STR(decode_bytes(bytes({0xFF, 'x'}), Encoding::Utf8), std::string(bytes({0xEF, 0xBF, 0xBD})) + "x");
  EXPECT_STR(decode_bytes(bytes({0xC0, 0xAF}), Encoding::Utf8), bytes({0xEF, 0xBF, 0xBD, 0xEF, 0xBF, 0xBD}));

  // UTF-16 LE/BE including surrogate pairs, lone surrogates and odd bytes.
  EXPECT_STR(decode_bytes(bytes({0x41, 0x00, 0x42, 0x00}), Encoding::Utf16Le), "AB");
  EXPECT_STR(decode_bytes(bytes({0x3D, 0xD8, 0x00, 0xDE}), Encoding::Utf16Le), bytes({0xF0, 0x9F, 0x98, 0x80}));
  EXPECT_STR(decode_bytes(bytes({0x00, 0xD8, 0x41, 0x00}), Encoding::Utf16Le),
             std::string(bytes({0xEF, 0xBF, 0xBD})) + "A");
  EXPECT_STR(decode_bytes(bytes({0x41, 0x00, 0x42}), Encoding::Utf16Le),
             std::string("A") + bytes({0xEF, 0xBF, 0xBD}));
  EXPECT_STR(decode_bytes(bytes({0x00, 0x41, 0x00, 0x42}), Encoding::Utf16Be), "AB");
}

void test_charset_sniff() {
  {
    const SniffResult r = sniff_encoding(bytes({0xEF, 0xBB, 0xBF, '<', 'p', '>'}), "text/html; charset=windows-1252");
    CHECK(r.encoding == Encoding::Utf8);
    CHECK(r.bom_len == 3);
    CHECK(!r.from_transport);
  }
  {
    const SniffResult r = sniff_encoding(bytes({0xFF, 0xFE, '<', 0}), "text/html");
    CHECK(r.encoding == Encoding::Utf16Le);
    CHECK(r.bom_len == 2);
  }
  {
    const SniffResult r = sniff_encoding(bytes({0xFE, 0xFF, 0, '<'}), "text/html");
    CHECK(r.encoding == Encoding::Utf16Be);
    CHECK(r.bom_len == 2);
  }
  {
    // Content-Type charset beats the <meta>.
    const SniffResult r = sniff_encoding("<meta charset=\"koi8-r\"><p>x", "text/html; charset=windows-1251");
    CHECK(r.encoding == Encoding::Cp1251);
    CHECK(r.from_transport);
    CHECK(!r.from_prescan);
  }
  {
    const SniffResult r = sniff_encoding("<meta charset=\"koi8-r\"><p>x", "text/html");
    CHECK(r.encoding == Encoding::Koi8R);
    CHECK(r.from_prescan);
  }
  {
    const SniffResult r = sniff_encoding(
        "<meta http-equiv=\"Content-Type\" content=\"text/html; charset=iso-8859-2\">", "text/html");
    CHECK(r.encoding == Encoding::Iso8859_2);
    CHECK(r.from_prescan);
  }
  {
    const SniffResult r = sniff_encoding("<?xml version=\"1.0\" encoding=\"windows-1254\"?><html>", "application/xhtml+xml");
    CHECK(r.encoding == Encoding::Cp1254);
    CHECK(r.from_prescan);
  }
  {
    // A commented-out meta is ignored; a real one later in the prescan wins.
    const SniffResult r = sniff_encoding("<!-- <meta charset=\"koi8-r\"> --><meta charset=\"windows-1250\">", "text/html");
    CHECK(r.encoding == Encoding::Cp1250);
  }
  {
    // Only the first 1024 bytes are prescanned.
    std::string body = "<p>";
    body.append(1100, ' ');
    body += "<meta charset=\"koi8-r\">";
    const SniffResult r = sniff_encoding(body, "text/html");
    CHECK(r.encoding == Encoding::Cp1252);
    CHECK(!r.from_prescan);
  }
  {
    // Unsupported labels are ignored, falling through to the fallback.
    const SniffResult r = sniff_encoding("<meta charset=\"shift_jis\"><p>x", "text/html");
    CHECK(r.encoding == Encoding::Cp1252);
    CHECK(!r.from_prescan);
  }
  {
    const SniffResult r = sniff_encoding("plain", "");
    CHECK(r.encoding == Encoding::Cp1252);
    CHECK(r.bom_len == 0);
  }

  EXPECT_STR(content_type_charset("text/html; charset=windows-1251"), "windows-1251");
  EXPECT_STR(content_type_charset("text/html; charset=\"utf-8\""), "utf-8");
  EXPECT_STR(content_type_charset("text/html"), "");
  EXPECT_STR(content_type_charset(""), "");
}

void test_css_stylesheet_decoding() {
  // Default fallback is UTF-8.
  {
    const CssDecodeResult r = decode_stylesheet("p{color:red}", "text/css");
    EXPECT_STR(r.text, "p{color:red}");
    CHECK(r.encoding == Encoding::Utf8);
    CHECK(r.bom_len == 0);
  }
  // HTTP Content-Type charset wins over @charset and environment, and
  // unsupported transport labels fall through.
  {
    std::string raw = "p{content:\"";
    raw.push_back(static_cast<char>(0xE9));
    raw += "\"}";
    const CssDecodeResult r = decode_stylesheet(raw, "text/css; charset=windows-1252", Encoding::Cp1251);
    CHECK(r.encoding == Encoding::Cp1252);
    EXPECT_STR(r.text, "p{content:\"" + bytes({0xC3, 0xA9}) + "\"}");
  }
  {
    const CssDecodeResult r = decode_stylesheet("@charset \"windows-1252\";x",
                                                "text/css; charset=bogus", Encoding::Utf8);
    CHECK(r.encoding == Encoding::Cp1252);
    EXPECT_STR(r.text, "@charset \"windows-1252\";x");
  }
  {
    const CssDecodeResult r = decode_stylesheet("@charset \"windows-1252\";x",
                                                "text/css; charset=utf-8", std::nullopt);
    CHECK(r.encoding == Encoding::Utf8);
  }

  // A strict @charset "label"; prefix selects the encoding; UTF-16 labels are
  // treated as UTF-8. The declaration is not a real at-rule and is strict.
  {
    std::string raw = "@charset \"windows-1252\";\n";
    raw.push_back(static_cast<char>(0xE9));
    const CssDecodeResult r = decode_stylesheet(raw, "text/css", std::nullopt);
    CHECK(r.encoding == Encoding::Cp1252);
    EXPECT_STR(r.text, "@charset \"windows-1252\";\n" + bytes({0xC3, 0xA9}));
  }
  {
    const CssDecodeResult r = decode_stylesheet("@charset \"UTF-16BE\";x", "text/css", std::nullopt);
    CHECK(r.encoding == Encoding::Utf8);
  }
  {
    // Two spaces after @charset, or single quotes, do not match.
    std::string raw1 = "@charset  \"windows-1252\";";
    raw1.push_back(static_cast<char>(0xE9));
    const CssDecodeResult r1 = decode_stylesheet(raw1, "text/css", Encoding::Cp1251);
    CHECK(r1.encoding == Encoding::Cp1251);
    EXPECT_STR(r1.text.substr(raw1.size() - 1), bytes({0xD0, 0xB9}));
    std::string raw2 = "@charset 'windows-1252';";
    raw2.push_back(static_cast<char>(0xE9));
    const CssDecodeResult r2 = decode_stylesheet(raw2, "text/css", std::nullopt);
    CHECK(r2.encoding == Encoding::Utf8);
  }
  {
    // The closing quote/semicolon must land within the first 1024 bytes.
    std::string raw = "@charset \"";
    raw.append(1010, ' ');
    raw += "windows-1252\";";
    raw.push_back(static_cast<char>(0xE9));
    const CssDecodeResult r = decode_stylesheet(raw, "text/css", std::nullopt);
    CHECK(r.encoding == Encoding::Utf8);
  }
  {
    // Unknown labels in @charset fall through to environment / UTF-8.
    const CssDecodeResult r = decode_stylesheet("@charset \"shift_jis\";x", "text/css", Encoding::Cp1250);
    CHECK(r.encoding == Encoding::Cp1250);
  }

  // Environment encoding is used when neither transport nor @charset exists.
  {
    std::string raw;
    raw.push_back(static_cast<char>(0xE9));
    const CssDecodeResult r = decode_stylesheet(raw, "text/css", Encoding::Cp1252);
    CHECK(r.encoding == Encoding::Cp1252);
    EXPECT_STR(r.text, bytes({0xC3, 0xA9}));
  }

  // BOMs take precedence over every fallback.
  {
    std::string raw = bytes({0xEF, 0xBB, 0xBF, 'a', 0xE9});
    const CssDecodeResult r = decode_stylesheet(raw, "text/css; charset=windows-1252", Encoding::Cp1252);
    CHECK(r.encoding == Encoding::Utf8);
    CHECK(r.bom_len == 3);
    EXPECT_STR(r.text, std::string("a") + bytes({0xEF, 0xBF, 0xBD}));
  }
  {
    std::string raw = bytes({0xFF, 0xFE, 'p', 0, '{', 0, '}', 0});
    const CssDecodeResult r = decode_stylesheet(raw, "text/css; charset=utf-8", Encoding::Cp1252);
    CHECK(r.encoding == Encoding::Utf16Le);
    CHECK(r.bom_len == 2);
    EXPECT_STR(r.text, "p{}");
  }
  {
    std::string raw = bytes({0xFE, 0xFF, 0, 'p', 0, '{', 0, '}'});
    const CssDecodeResult r = decode_stylesheet(raw, "text/css", std::nullopt);
    CHECK(r.encoding == Encoding::Utf16Be);
    CHECK(r.bom_len == 2);
    EXPECT_STR(r.text, "p{}");
  }
}

// ---------------------------------------------------------------- tokenizer

void test_tokenizer_tags() {
  const auto ts = tokenize("<P CLASS=\"x\" id=y disabled>Hi &amp; <br/></P>");
  CHECK(ts.size() == 4);
  if (ts.size() != 4) return;
  CHECK(ts[0].type == TokenType::StartTag);
  EXPECT_STR(ts[0].name, "p");
  CHECK(ts[0].attrs.size() == 3);
  if (ts[0].attrs.size() == 3) {
    EXPECT_STR(ts[0].attrs[0].first, "class");
    EXPECT_STR(ts[0].attrs[0].second, "x");
    EXPECT_STR(ts[0].attrs[1].first, "id");
    EXPECT_STR(ts[0].attrs[1].second, "y");
    EXPECT_STR(ts[0].attrs[2].first, "disabled");
    EXPECT_STR(ts[0].attrs[2].second, "");
  }
  CHECK(ts[1].type == TokenType::Character);
  EXPECT_STR(ts[1].data, "Hi & ");
  CHECK(ts[2].type == TokenType::StartTag);
  EXPECT_STR(ts[2].name, "br");
  CHECK(ts[2].self_closing);
  CHECK(ts[3].type == TokenType::EndTag);
  EXPECT_STR(ts[3].name, "p");

  // Duplicate attributes: the first wins.
  {
    const auto d = tokenize("<p a=1 A=2 b='3' c=\"4\">");
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].attrs.size() == 3);
      if (d[0].attrs.size() == 3) {
        EXPECT_STR(d[0].attrs[0].second, "1");
        EXPECT_STR(d[0].attrs[1].second, "3");
        EXPECT_STR(d[0].attrs[2].second, "4");
      }
    }
  }

  // Attribute character-reference rule and unquoted values.
  {
    const auto d = tokenize("<a href=\"?a=1&copy=2&amp;b=3&copy;\" title=x&copyy>");
    CHECK(d.size() == 1);
    if (d.size() == 1 && d[0].attrs.size() == 2) {
      EXPECT_STR(d[0].attrs[0].second, "?a=1&copy=2&b=3" + bytes({0xC2, 0xA9}));
      EXPECT_STR(d[0].attrs[1].second, "x&copyy");
    } else {
      CHECK(false);
    }
  }
  {
    // '/' inside an unquoted value belongs to the value.
    const auto d = tokenize("<a href=/x/>");
    CHECK(d.size() == 1);
    if (d.size() == 1 && d[0].attrs.size() == 1) {
      EXPECT_STR(d[0].attrs[0].second, "/x/");
      CHECK(!d[0].self_closing);
    } else {
      CHECK(false);
    }
  }
  {
    const auto d = tokenize("<img src=x />");
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].self_closing);
      CHECK(d[0].attrs.size() == 1);
      if (d[0].attrs.size() == 1) EXPECT_STR(d[0].attrs[0].second, "x");
    }
  }

  // Too many attributes are capped rather than growing without bound.
  {
    std::string tag = "<p";
    for (int i = 0; i < 1100; ++i) tag += " a" + std::to_string(i) + "=1";
    tag += ">";
    const auto d = tokenize(tag);
    CHECK(d.size() == 1);
    if (d.size() == 1) CHECK(d[0].attrs.size() == 1024);
  }

  // Newline normalization, NUL replacement and character data batching.
  {
    const std::string nul_input = std::string("a\r\nb\rc") + std::string(1, '\0') + "d";
    const auto d = tokenize(nul_input);
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].type == TokenType::Character);
      // The tokenizer passes U+0000 through; tree construction replaces it.
      EXPECT_STR(d[0].data, std::string("a\nb\nc") + std::string(1, '\0') + "d");
    }
  }

  // EOF in the middle of a tag drops the incomplete tag (eof-in-tag) and does
  // not hang. Text before it is still delivered.
  {
    const auto d = tokenize("<p class=\"x");
    CHECK(d.empty());
  }
  {
    const auto d = tokenize("<p");
    CHECK(d.empty());
  }
  {
    const auto d = tokenize("text<p class=\"x");
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].type == TokenType::Character);
      EXPECT_STR(d[0].data, "text");
    }
  }
  {
    const auto d = tokenize("<!-- unterminated");
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].type == TokenType::Comment);
      EXPECT_STR(d[0].data, " unterminated");
    }
  }
  {
    const auto d = tokenize("plain text only");
    CHECK(d.size() == 1);
    if (d.size() == 1) {
      CHECK(d[0].type == TokenType::Character);
      EXPECT_STR(d[0].data, "plain text only");
    }
  }
}

void test_tokenizer_comments_doctype() {
  {
    const auto ts = tokenize("a<!-- hello -->b<!---->c<!-- x --!>d<?php echo 1 ?>e</ bad>f");
    CHECK(ts.size() == 11);
    if (ts.size() == 11) {
      CHECK(ts[0].type == TokenType::Character);
      EXPECT_STR(ts[0].data, "a");
      CHECK(ts[1].type == TokenType::Comment);
      EXPECT_STR(ts[1].data, " hello ");
      CHECK(ts[2].type == TokenType::Character);
      EXPECT_STR(ts[2].data, "b");
      CHECK(ts[3].type == TokenType::Comment);
      EXPECT_STR(ts[3].data, "");
      CHECK(ts[4].type == TokenType::Character);
      EXPECT_STR(ts[4].data, "c");
      CHECK(ts[5].type == TokenType::Comment);
      EXPECT_STR(ts[5].data, " x ");
      CHECK(ts[6].type == TokenType::Character);
      EXPECT_STR(ts[6].data, "d");
      CHECK(ts[7].type == TokenType::Comment);
      EXPECT_STR(ts[7].data, "?php echo 1 ?");
      CHECK(ts[8].type == TokenType::Character);
      EXPECT_STR(ts[8].data, "e");
      CHECK(ts[9].type == TokenType::Comment);
      EXPECT_STR(ts[9].data, " bad");
      CHECK(ts[10].type == TokenType::Character);
      EXPECT_STR(ts[10].data, "f");
    }
  }
  {
    const auto ts = tokenize("<!DOCTYPE html><p>");
    CHECK(ts.size() == 2);
    if (ts.size() == 2) {
      CHECK(ts[0].type == TokenType::Doctype);
      EXPECT_STR(ts[0].name, "html");
      CHECK(ts[0].public_id.empty());
      CHECK(ts[0].system_id.empty());
      CHECK(!ts[0].force_quirks);
    }
  }
  {
    const auto ts = tokenize(
        "<!doctype HTML PUBLIC \"-//W3C//DTD HTML 4.01 Transitional//EN\" \"http://www.w3.org/TR/html4/loose.dtd\">");
    CHECK(ts.size() == 1);
    if (ts.size() == 1) {
      CHECK(ts[0].type == TokenType::Doctype);
      EXPECT_STR(ts[0].name, "html");
      EXPECT_STR(ts[0].public_id, "-//W3C//DTD HTML 4.01 Transitional//EN");
      EXPECT_STR(ts[0].system_id, "http://www.w3.org/TR/html4/loose.dtd");
      CHECK(!ts[0].force_quirks);
    }
  }
  {
    const auto ts = tokenize("<!doctype html system 'about:legacy-compat'>");
    CHECK(ts.size() == 1);
    if (ts.size() == 1) {
      CHECK(ts[0].type == TokenType::Doctype);
      EXPECT_STR(ts[0].system_id, "about:legacy-compat");
      CHECK(ts[0].public_id.empty());
    }
  }
  {
    const auto ts = tokenize("<!DOCTYPE>");
    CHECK(ts.size() == 1);
    if (ts.size() == 1) {
      CHECK(ts[0].type == TokenType::Doctype);
      EXPECT_STR(ts[0].name, "");
      CHECK(ts[0].force_quirks);
    }
  }
  {
    const auto ts = tokenize("<!doctype html bogus>");
    CHECK(ts.size() == 1);
    if (ts.size() == 1) {
      CHECK(ts[0].type == TokenType::Doctype);
      CHECK(ts[0].force_quirks);
    }
  }
}

void test_tokenizer_text_modes() {
  // RCDATA: entities decoded, tags are text, matching end tag closes.
  {
    Tokenizer tk("<title>A &amp; B <b>not a tag</b></title><p>x</p>");
    Token t = tk.next();
    CHECK(t.type == TokenType::StartTag);
    EXPECT_STR(t.name, "title");
    tk.set_text_mode(TextMode::Rcdata, "title");
    t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "A & B <b>not a tag</b>");
    t = tk.next();
    CHECK(t.type == TokenType::EndTag);
    EXPECT_STR(t.name, "title");
    tk.set_text_mode(TextMode::Data);
    t = tk.next();
    CHECK(t.type == TokenType::StartTag);
    EXPECT_STR(t.name, "p");
  }
  // RCDATA end tag must match the configured name; "title" inside a longer
  // name is plain text.
  {
    Tokenizer tk("<title>x</titlex><b>y</b></title>");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::Rcdata, "title");
    const Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "x</titlex><b>y</b>");
    CHECK(tk.next().type == TokenType::EndTag);
  }
  // RAWTEXT: entities are not decoded.
  {
    Tokenizer tk("<style>a { content: \"</p>&amp;\"; }</style><p>x");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::Rawtext, "style");
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "a { content: \"</p>&amp;\"; }");
    t = tk.next();
    CHECK(t.type == TokenType::EndTag);
    EXPECT_STR(t.name, "style");
    tk.set_text_mode(TextMode::Data);
    t = tk.next();
    CHECK(t.type == TokenType::StartTag);
    EXPECT_STR(t.name, "p");
  }
  // Script data: less-than signs, strings and the escaped / double-escaped
  // states; only a real </script> closes the element.
  {
    Tokenizer tk("<script><!-- <script> x </script> --></script><p>after");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::ScriptData, "script");
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "<!-- <script> x </script> -->");
    t = tk.next();
    CHECK(t.type == TokenType::EndTag);
    EXPECT_STR(t.name, "script");
    tk.set_text_mode(TextMode::Data);
    t = tk.next();
    CHECK(t.type == TokenType::StartTag);
    EXPECT_STR(t.name, "p");
  }
  {
    Tokenizer tk("<script>if (a < b) { s = \"</div>\"; }</script>x");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::ScriptData, "script");
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "if (a < b) { s = \"</div>\"; }");
    t = tk.next();
    CHECK(t.type == TokenType::EndTag);
    EXPECT_STR(t.name, "script");
    tk.set_text_mode(TextMode::Data);
    t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "x");
  }
  // Unterminated script runs to EOF.
  {
    Tokenizer tk("<script>var x = 1;");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::ScriptData, "script");
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "var x = 1;");
    CHECK(tk.next().type == TokenType::Eof);
  }
  // PLAINTEXT: everything, including tags and entities, is text.
  {
    Tokenizer tk("<plaintext><b>raw &amp; text");
    CHECK(tk.next().type == TokenType::StartTag);
    tk.set_text_mode(TextMode::Plaintext, "");
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "<b>raw &amp; text");
    CHECK(tk.next().type == TokenType::Eof);
  }
  // CDATA only when allowed (foreign content); otherwise a bogus comment.
  {
    Tokenizer tk("<![CDATA[x < y]]>z");
    tk.set_allow_cdata(true);
    const auto ts = tokenize("<![CDATA[x < y]]>z");
    (void)ts;
    Token t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "x < yz");
    CHECK(tk.next().type == TokenType::Eof);
  }
  {
    Tokenizer tk("<![CDATA[x < y]]>z");
    tk.set_allow_cdata(false);
    Token t = tk.next();
    CHECK(t.type == TokenType::Comment);
    EXPECT_STR(t.data, "[CDATA[x < y]]");
    t = tk.next();
    CHECK(t.type == TokenType::Character);
    EXPECT_STR(t.data, "z");
  }
}

// ---------------------------------------------------------------- parser

void test_parser_structure() {
  {
    ParseResult r = parse_html("<p>hello");
    CHECK(r.doc.root != nullptr);
    CHECK(r.doc.root->type == NodeType::Document);
    const Node* html = find_in(r.doc.root.get(), "html");
    CHECK(html != nullptr);
    if (html != nullptr) {
      const Node* head = child_at(html, 0);
      const Node* body = child_at(html, 1);
      CHECK(head != nullptr && head->is_html("head"));
      CHECK(body != nullptr && body->is_html("body"));
      if (body != nullptr && body->children.size() == 1) {
        EXPECT_STR(body->children[0]->name, "p");
      } else {
        CHECK(false);
      }
    }
    CHECK(r.doc.quirks);  // no doctype
  }
  {
    ParseResult r = parse_html("<!DOCTYPE html><title>T</title><meta charset=\"utf-8\"><p>hi");
    CHECK(!r.doc.quirks);
    EXPECT_STR(r.meta_charset, "utf-8");
    const Node* head = find_in(r.doc.root.get(), "head");
    CHECK(head != nullptr);
    if (head != nullptr) {
      CHECK(head->children.size() == 2);
      if (head->children.size() == 2) {
        CHECK(head->children[0]->is_html("title"));
        CHECK(head->children[1]->is_html("meta"));
      }
    }
    EXPECT_STR(find_title(r.doc), "T");
  }
  {
    ParseResult r = parse_html("<!doctype html><html lang=en><head></head><body class=x><p>hi</p></body></html>");
    const Node* html = find_in(r.doc.root.get(), "html");
    CHECK(html != nullptr);
    if (html != nullptr) {
      CHECK(html->attr("lang") != nullptr);
      if (html->attr("lang") != nullptr) EXPECT_STR(*html->attr("lang"), "en");
    }
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr && body->attr("class") != nullptr) EXPECT_STR(*body->attr("class"), "x");
  }
  {
    // Duplicate <head>/<body> tags are merged, not duplicated.
    ParseResult r = parse_html("<html><head><title>A</title></head><body><p>1</p></body></html>");
    const Node* html = find_in(r.doc.root.get(), "html");
    int heads = 0, bodies = 0;
    if (html != nullptr) {
      for (const auto& c : html->children) {
        if (c->is_html("head")) ++heads;
        if (c->is_html("body")) ++bodies;
      }
    }
    CHECK(heads == 1);
    CHECK(bodies == 1);
    EXPECT_STR(find_title(r.doc), "A");
  }
  {
    ParseResult r = parse_html("<!doctype foo><p>x");
    CHECK(r.doc.quirks);
    const Node* doctype = child_at(r.doc.root.get(), 0);
    CHECK(doctype != nullptr && doctype->type == NodeType::Doctype);
  }
  {
    ParseResult r = parse_html("<p>a<!-- comment -->b");
    CHECK(has_text("<p>a<!-- comment -->b", "ab"));
    const Node* p = find_in(r.doc.root.get(), "p");
    CHECK(p != nullptr);
    if (p != nullptr) {
      CHECK(p->children.size() == 3);
      if (p->children.size() == 3) CHECK(p->children[1]->type == NodeType::Comment);
    }
  }
}

void test_parser_implied_end_tags() {
  {
    ParseResult r = parse_html("<p>one<p>two");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      int ps = 0;
      for (const auto& c : body->children) {
        if (c->is_html("p")) ++ps;
      }
      CHECK(ps == 2);
    }
  }
  {
    // A block start tag closes an open <p>; </div> closes the inner <p>.
    ParseResult r = parse_html("<div><p>a</div><p>b");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) {
        CHECK(body->children[0]->is_html("div"));
        CHECK(body->children[1]->is_html("p"));
        if (!body->children[0]->children.empty()) {
          CHECK(body->children[0]->children[0]->is_html("p"));
          CHECK(body->children[0]->children[0]->children.size() == 1);
        }
      }
    }
    CHECK_TEXT("<div><p>a</div><p>b", "a\n\nb\n");
  }
  {
    ParseResult r = parse_html("<ul><li>a<li>b</ul>");
    const Node* ul = find_in(r.doc.root.get(), "ul");
    CHECK(ul != nullptr);
    if (ul != nullptr) CHECK(ul->children.size() == 2);
  }
  {
    ParseResult r = parse_html("<ul><li>a</ul>b");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) {
        CHECK(body->children[0]->is_html("ul"));
        CHECK(body->children[1]->type == NodeType::Text);
        if (body->children[1]->type == NodeType::Text) EXPECT_STR(body->children[1]->text, "b");
      }
    }
  }
  {
    ParseResult r = parse_html("<dl><dt>T<dd>D<dt>T2<dd>D2</dl>");
    const Node* dl = find_in(r.doc.root.get(), "dl");
    CHECK(dl != nullptr);
    if (dl != nullptr) {
      CHECK(dl->children.size() == 4);
      if (dl->children.size() == 4) {
        CHECK(dl->children[0]->is_html("dt"));
        CHECK(dl->children[1]->is_html("dd"));
        CHECK(dl->children[2]->is_html("dt"));
        CHECK(dl->children[3]->is_html("dd"));
      }
    }
  }
  {
    ParseResult r = parse_html("<h1>a<h2>b");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) CHECK(body->children.size() == 2);
  }
  {
    // A new <a> closes an open <a>.
    ParseResult r = parse_html("<a href=1>one<a href=2>two");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) {
        CHECK(body->children[0]->is_html("a"));
        CHECK(body->children[1]->is_html("a"));
        if (body->children[1]->attr("href") != nullptr) EXPECT_STR(*body->children[1]->attr("href"), "2");
      }
    }
  }
  {
    // Void elements never take children.
    ParseResult r = parse_html("<p>a<br>b<img src=x>c</p>");
    const Node* p = find_in(r.doc.root.get(), "p");
    CHECK(p != nullptr);
    if (p != nullptr) {
      CHECK(p->children.size() == 5);
      if (p->children.size() == 5) {
        CHECK(p->children[1]->is_html("br"));
        CHECK(p->children[1]->children.empty());
        CHECK(p->children[3]->is_html("img"));
        CHECK(p->children[3]->children.empty());
      }
    }
  }
  {
    ParseResult r = parse_html("<p>a<hr>b");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 3);
      if (body->children.size() == 3) CHECK(body->children[1]->is_html("hr"));
    }
  }
}

void test_parser_tables() {
  {
    ParseResult r = parse_html("<table><tr><td>a<td>b</table>");
    const Node* table = find_in(r.doc.root.get(), "table");
    CHECK(table != nullptr);
    if (table != nullptr) {
      CHECK(table->children.size() == 1);
      if (table->children.size() == 1) {
        const Node* tbody = table->children[0].get();
        CHECK(tbody->is_html("tbody"));  // implicit tbody
        CHECK(tbody->children.size() == 1);
        if (tbody->children.size() == 1) {
          const Node* tr = tbody->children[0].get();
          CHECK(tr->is_html("tr"));
          CHECK(tr->children.size() == 2);
          if (tr->children.size() == 2) {
            CHECK(tr->children[0]->is_html("td"));
            CHECK(tr->children[1]->is_html("td"));
          }
        }
      }
    }
  }
  {
    // <td> directly in a table still gets an implicit tr/tbody.
    ParseResult r = parse_html("<table><td>x</table>");
    const Node* td = find_in(r.doc.root.get(), "td");
    CHECK(td != nullptr);
    if (td != nullptr) {
      CHECK(td->parent != nullptr && td->parent->is_html("tr"));
      CHECK(td->parent != nullptr && td->parent->parent != nullptr && td->parent->parent->is_html("tbody"));
    }
  }
  {
    ParseResult r = parse_html(
        "<table><caption>C</caption><colgroup><col></colgroup><thead><tr><th>H</th></tr></thead>"
        "<tbody><tr><td>D</td></tr></tbody></table>");
    const Node* table = find_in(r.doc.root.get(), "table");
    CHECK(table != nullptr);
    if (table != nullptr) {
      std::vector<std::string> names;
      for (const auto& c : table->children) names.push_back(c->name);
      CHECK(names.size() == 4);
      if (names.size() == 4) {
        EXPECT_STR(names[0], "caption");
        EXPECT_STR(names[1], "colgroup");
        EXPECT_STR(names[2], "thead");
        EXPECT_STR(names[3], "tbody");
      }
    }
  }
  {
    // Misplaced text is foster-parented before the table.
    ParseResult r = parse_html("<table>x<tr><td>y</td></tr></table>");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) {
        CHECK(body->children[0]->type == NodeType::Text);
        CHECK(body->children[1]->is_html("table"));
        if (body->children[0]->type == NodeType::Text) EXPECT_STR(body->children[0]->text, "x");
      }
    }
  }
  {
    // Misplaced elements are foster-parented before the table too.
    ParseResult r = parse_html("<table><b>bold</b><tr><td>cell</td></tr></table>");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) {
        CHECK(body->children[0]->is_html("b"));
        CHECK(body->children[1]->is_html("table"));
      }
    }
  }
  {
    // Text after a row is fostered before the table as well.
    ParseResult r = parse_html("<table><tr><td>a</td></tr>x</table>");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) {
      CHECK(body->children.size() == 2);
      if (body->children.size() == 2) CHECK(body->children[0]->type == NodeType::Text);
    }
  }
  {
    ParseResult r = parse_html("<table><tr><td><table><tr><td>inner</td></tr></table></td></tr></table>");
    const Node* td = find_in(r.doc.root.get(), "td");
    CHECK(td != nullptr);
    if (td != nullptr) {
      CHECK(td->children.size() == 1);
      if (td->children.size() == 1) CHECK(td->children[0]->is_html("table"));
    }
    CHECK_TEXT("<table><tr><td><table><tr><td>inner</td></tr></table></td></tr></table>", "inner\n");
  }
  {
    // Select options and optgroups.
    ParseResult r = parse_html("<select><option>one<option>two</select>");
    const Node* sel = find_in(r.doc.root.get(), "select");
    CHECK(sel != nullptr);
    if (sel != nullptr) {
      CHECK(sel->children.size() == 2);
      if (sel->children.size() == 2) {
        CHECK(sel->children[0]->is_html("option"));
        CHECK(sel->children[1]->is_html("option"));
      }
    }
  }
}

void test_parser_raw_text() {
  {
    ParseResult r = parse_html("<script>var a = 1 < 2 && 3 > 2; var s = '</div>';</script><p>after");
    const Node* script = find_in(r.doc.root.get(), "script");
    CHECK(script != nullptr);
    if (script != nullptr) {
      CHECK(script->children.size() == 1);
      if (script->children.size() == 1) EXPECT_STR(script->children[0]->text, "var a = 1 < 2 && 3 > 2; var s = '</div>';");
    }
    // A script before any body content belongs to the head.
    CHECK(script != nullptr && script->parent != nullptr && script->parent->is_html("head"));
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) CHECK(body->children.size() == 1);
  }
  {
    ParseResult r = parse_html("<style>p:after { content: '</p>'; }</style><p>x");
    const Node* style = find_in(r.doc.root.get(), "style");
    CHECK(style != nullptr);
    if (style != nullptr && style->children.size() == 1) {
      EXPECT_STR(style->children[0]->text, "p:after { content: '</p>'; }");
    }
    CHECK_TEXT("<style>p:after { content: '</p>'; }</style><p>x", "x\n");
  }
  {
    ParseResult r = parse_html("<title>T &amp; X</title><p>body");
    EXPECT_STR(find_title(r.doc), "T & X");
    CHECK_TEXT("<title>T &amp; X</title><p>body", "body\n");
  }
  {
    ParseResult r = parse_html("<p>a</p><title>Late</title><p>b</p>");
    CHECK_TEXT("<p>a</p><title>Late</title><p>b</p>", "a\n\nb\n");
  }
  {
    ParseResult r = parse_html("<textarea><b>a</b> &amp; b</textarea>");
    const Node* ta = find_in(r.doc.root.get(), "textarea");
    CHECK(ta != nullptr);
    if (ta != nullptr && ta->children.size() == 1) {
      EXPECT_STR(ta->children[0]->text, "<b>a</b> & b");
    }
    CHECK_TEXT("<textarea><b>a</b> &amp; b</textarea>", "<b>a</b> & b\n");
  }
  {
    ParseResult r = parse_html("<pre>\nline1\n  line2</pre>");
    CHECK_TEXT("<pre>\nline1\n  line2</pre>", "line1\n  line2\n");
  }
  {
    ParseResult r = parse_html("<pre>\n\nline1</pre>");
    CHECK(r.doc.root != nullptr);
    CHECK_TEXT("<pre>\n\nline1</pre>", "line1\n");
  }
  {
    CHECK_TEXT("<p>a<plaintext><b>raw &amp; text", "a\n\n<b>raw &amp; text\n");
  }
  {
    ParseResult r = parse_html("<xmp><b>x</b> &amp;</xmp><p>y");
    const Node* xmp = find_in(r.doc.root.get(), "xmp");
    CHECK(xmp != nullptr);
    if (xmp != nullptr && xmp->children.size() == 1) {
      EXPECT_STR(xmp->children[0]->text, "<b>x</b> &amp;");
    }
  }
  {
    // iframe/noembed/noframes content is raw text and hidden from extraction.
    CHECK_TEXT("<p>a<iframe><p>inside</p></iframe>b", "ab\n");
    CHECK_TEXT("<p>a<noembed><p>x</p></noembed>b", "ab\n");
    CHECK_TEXT("<p>a<noframes><p>x</p></noframes>b", "ab\n");
  }
  {
    // noscript is parsed as ordinary markup (scripting is off).
    ParseResult r = parse_html("<body><noscript><p>fallback</p></noscript><p>after");
    const Node* ns = find_in(r.doc.root.get(), "noscript");
    CHECK(ns != nullptr);
    if (ns != nullptr) {
      CHECK(ns->children.size() == 1);
      if (ns->children.size() == 1) CHECK(ns->children[0]->is_html("p"));
    }
    CHECK_TEXT("<body><noscript><p>fallback</p></noscript><p>after", "fallback\n\nafter\n");
  }
  {
    ParseResult r = parse_html("<body><template><p>hidden</p></template><p>shown");
    const Node* tpl = find_in(r.doc.root.get(), "template");
    CHECK(tpl != nullptr);
    if (tpl != nullptr) {
      CHECK(tpl->content() != nullptr);
      if (tpl->content() != nullptr) {
        CHECK(tpl->content()->children.size() == 1);
        if (tpl->content()->children.size() == 1) CHECK(tpl->content()->children[0]->is_html("p"));
      }
      CHECK(tpl->parent != nullptr && tpl->parent->is_html("body"));
    }
    CHECK_TEXT("<body><template><p>hidden</p></template><p>shown", "shown\n");
  }
  {
    ParseResult r = parse_html("<body><script>x</script><style>y</style><template>z</template><p>after");
    const Node* body = find_in(r.doc.root.get(), "body");
    CHECK(body != nullptr);
    if (body != nullptr) CHECK(body->children.size() == 4);
  }
}

void test_parser_foreign() {
  {
    ParseResult r = parse_html("<svg viewBox=\"0 0 10 10\"><circle cx=\"5\"/><text>hi</text></svg><p>after");
    const Node* svg = find_any(r.doc.root.get(), "svg");
    CHECK(svg != nullptr);
    if (svg != nullptr) {
      CHECK(svg->ns == Namespace::Svg);
      CHECK(svg->attr("viewBox") != nullptr);
      CHECK(svg->children.size() == 2);
      if (svg->children.size() == 2) {
        CHECK(svg->children[0]->name == "circle");
        CHECK(svg->children[0]->ns == Namespace::Svg);
        CHECK(svg->children[0]->children.empty());  // self-closing
        CHECK(svg->children[1]->name == "text");
        CHECK(svg->children[1]->ns == Namespace::Svg);
      }
    }
    CHECK_TEXT("<svg><text>hi</text></svg><p>after", "hi\n\nafter\n");
  }
  {
    ParseResult r = parse_html("<svg><foreignObject><p>html</p></foreignObject></svg>");
    const Node* p = find_in(r.doc.root.get(), "p");
    CHECK(p != nullptr);
    if (p != nullptr) {
      CHECK(p->ns == Namespace::Html);
      CHECK(p->parent != nullptr && p->parent->ns == Namespace::Svg);
    }
  }
  {
    ParseResult r = parse_html("<math><mi>x</mi><mo>+</mo><mn>1</mn></math>");
    const Node* math = find_any(r.doc.root.get(), "math");
    CHECK(math != nullptr);
    if (math != nullptr) {
      CHECK(math->ns == Namespace::MathMl);
      CHECK(math->children.size() == 3);
      if (math->children.size() == 3) {
        CHECK(math->children[0]->ns == Namespace::MathMl);
        EXPECT_STR(math->children[0]->name, "mi");
      }
    }
    CHECK_TEXT("<math><mi>x</mi><mo>+</mo><mn>1</mn></math>", "x+1\n");
  }
  {
    // CDATA is text inside foreign content (and inline SVG contributes no
    // flattened text: it is rendered as its own block of art).
    ParseResult r = parse_html("<svg><![CDATA[x < y &amp; z]]></svg>");
    const Node* svg = find_any(r.doc.root.get(), "svg");
    CHECK(svg != nullptr);
    if (svg != nullptr) {
      CHECK(svg->children.size() == 1);
      if (svg->children.size() == 1) {
        CHECK(svg->children[0]->type == NodeType::Text);
        EXPECT_STR(svg->children[0]->text, "x < y &amp; z");
      }
    }
  }
}

void test_parser_limits() {
  // Deeply nested input must not overflow the stack, in the parser or in
  // DOM teardown / text extraction.
  {
    std::string html;
    html.reserve(40000);
    for (int i = 0; i < 5000; ++i) html += "<div>";
    html += "deep";
    for (int i = 0; i < 5000; ++i) html += "</div>";
    ParseResult r = parse_html(std::move(html));
    CHECK(r.doc.root != nullptr);
    const std::string t = extract_text(r.doc);
    CHECK(t.find("deep") != std::string::npos);
    CHECK(utf8_valid(t));
  }
  {
    std::string html;
    html.reserve(30000);
    for (int i = 0; i < 3000; ++i) html += "<span><b>";
    html += "x";
    ParseResult r = parse_html(std::move(html));
    const std::string t = extract_text(r.doc);
    CHECK(t.find('x') != std::string::npos);
    CHECK(r.doc.root != nullptr);
  }
  {
    std::string html;
    for (int i = 0; i < 200; ++i) html += "<table><tr><td>";
    html += "cell";
    ParseResult r = parse_html(html);
    CHECK(r.doc.root != nullptr);
    CHECK(text_of(html).find("cell") != std::string::npos);
  }
  // A large pile of unclosed formatting tags with end tags in odd order.
  {
    std::string html;
    for (int i = 0; i < 1000; ++i) html += "<b><i><u>";
    for (int i = 0; i < 1000; ++i) html += "</b></i></u>";
    ParseResult r = parse_html(html);
    CHECK(r.doc.root != nullptr);
    CHECK(utf8_valid(extract_text(r.doc)));
  }
  // Long unclosed tag / attribute / comment runs terminate cleanly.
  {
    CHECK(parse_html("<div " + std::string(200000, 'a')).doc.root != nullptr);
    CHECK(parse_html("<!--" + std::string(200000, '-')).doc.root != nullptr);
    CHECK(parse_html("&#" + std::string(1000, '9')).doc.root != nullptr);
    CHECK(parse_html("<" + std::string(100000, 'a')).doc.root != nullptr);
  }
}

// ---------------------------------------------------------------- text

void test_text_blocks() {
  CHECK_TEXT("Hello, world!", "Hello, world!\n");
  CHECK_TEXT("", "");
  CHECK_TEXT("   \n\t  ", "");
  CHECK_TEXT("<p>Hello <b>world</b></p><p>Second<br>line</p>", "Hello world\n\nSecond\nline\n");
  CHECK_TEXT("<p>a <span> b   c</span></p>", "a b c\n");
  CHECK_TEXT("<p>a<br><br>b</p>", "a\n\nb\n");
  CHECK_TEXT("<p>x <img alt=\"Alt text\"> y</p>", "x Alt text y\n");
  CHECK_TEXT("<p>x <img src=i.png> y</p>", "x y\n");
  CHECK_TEXT("<h2>Title</h2>para<div>block</div>tail", "Title\npara\n\nblock\ntail\n");
  CHECK_TEXT("<h1>Head</h1><hr><blockquote>quote</blockquote><p><a href=x>link</a> and <span>span</span></p>",
             "Head\n\n---\n\nquote\n\nlink and span\n");
  CHECK_TEXT("<div><span>a</div>b", "a\nb\n");
  CHECK_TEXT("<span>a<script>s</script><style>t</style><template>u</template><iframe>v</iframe>b</span>", "ab\n");
  CHECK_TEXT("<span>a<canvas>c</canvas><audio>au</audio><video>vi</video><map><area></map><datalist><option>d"
             "</datalist>b</span>",
             "ab\n");
  CHECK_TEXT("<button>Press <b>me</b></button>", "Press me\n");
  CHECK_TEXT("<a href=x>link</a><a href=y>next</a>", "linknext\n");
  CHECK_TEXT("a<wbr>b", "ab\n");
  CHECK_TEXT("<p>a &amp; b &lt; c &gt; d &quot;e&quot; &#x80; &#65 &#0;</p>",
             std::string("a & b < c > d \"e\" ") + bytes({0xE2, 0x82, 0xAC}) + " A " + bytes({0xEF, 0xBF, 0xBD}) + "\n");
  CHECK_TEXT("<p>caf\xC3\xA9</p>", "caf\xC3\xA9\n");
  CHECK_TEXT("<pre>  keep\n   indent</pre>", "  keep\n   indent\n");
  CHECK_TEXT("<p>before</p><pre>a\tb</pre><p>after</p>", "before\n\na\tb\n\nafter\n");
  CHECK_TEXT("<textarea>\nline1\nline2</textarea>", "line1\nline2\n");
  CHECK_TEXT("<select><option>one<option selected>two</select>", "two\n");
  CHECK_TEXT("<select><option>one<option>two</select>", "one\n");
  CHECK_TEXT("<p><input value=\"v\"><input type=hidden value=\"h\"></p>", "v\n");
  CHECK_TEXT("<p>&nbsp;&nbsp;spaced</p>", bytes({0xC2, 0xA0, 0xC2, 0xA0}) + "spaced\n");
}

void test_text_lists_tables() {
  CHECK_TEXT("<ul><li>one<li>two</ul>", bytes({0xE2, 0x80, 0xA2}) + " one\n" + bytes({0xE2, 0x80, 0xA2}) + " two\n");
  CHECK_TEXT("<ul><li>one<ul><li>inner</ul><li>two</ul>",
             bytes({0xE2, 0x80, 0xA2}) + " one\n  " + bytes({0xE2, 0x80, 0xA2}) + " inner\n" + bytes({0xE2, 0x80, 0xA2}) +
                 " two\n");
  CHECK_TEXT("<ul><li>a<ol><li>x<li>y</ol><li>b</ul>",
             bytes({0xE2, 0x80, 0xA2}) + " a\n  1. x\n  2. y\n" + bytes({0xE2, 0x80, 0xA2}) + " b\n");
  CHECK_TEXT("<ol><li>first<li>second</ol>", "1. first\n2. second\n");
  CHECK_TEXT("<p>before</p><ul><li>x</ul><p>after</p>", "before\n\n" + bytes({0xE2, 0x80, 0xA2}) + " x\n\nafter\n");
  CHECK_TEXT("<dl><dt>Term<dd>Def<dt>T2<dd>D2</dl>", "Term\n  Def\nT2\n  D2\n");

  CHECK_TEXT("<table><caption>Cap</caption><tr><th>A<th>B<tr><td>1<td>2</table>", "Cap\nA | B\n1 | 2\n");
  CHECK_TEXT("<table><tr><td>a<br>b<td><img alt=pic></table>", "a b | pic\n");
  CHECK_TEXT("<table><tr><td><ul><li>x<li>y</ul><td>z</table>", "x y | z\n");
  CHECK_TEXT("<table><thead><tr><th>H</th></tr></thead><tbody><tr><td>D</td></tr></tbody></table>", "H\nD\n");
  // A table without rows falls back to rendering its children normally.
  CHECK_TEXT("<table><caption>Only</caption><tbody></tbody></table>", "Only\n");

  // text_content() gives one collapsed line for a subtree.
  {
    ParseResult r = parse_html("<table><tr><td> a <b>b</b> <br> c </td></tr></table>");
    const Node* td = find_in(r.doc.root.get(), "td");
    CHECK(td != nullptr);
    if (td != nullptr) EXPECT_STR(text_content(td), "a b c");
  }
  {
    ParseResult r = parse_html("<title>  My\n  Page  </title><p>x");
    EXPECT_STR(find_title(r.doc), "My Page");
    ParseResult r2 = parse_html("<p>no title</p>");
    EXPECT_STR(find_title(r2.doc), "");
  }
}

// ---------------------------------------------------------------- pages

void test_page_sniffing() {
  CHECK(looks_like_html("<html><body>x</body></html>", "text/html"));
  CHECK(looks_like_html("just text", "text/html; charset=utf-8"));
  CHECK(looks_like_html("<p>x</p>", "application/xhtml+xml"));
  CHECK(looks_like_html("<p>hi", ""));
  CHECK(looks_like_html("  \n<div>x</div>", "application/octet-stream"));
  CHECK(looks_like_html("<!-- c --><p>x", ""));
  CHECK(looks_like_html("<!DOCTYPE html><p>", ""));
  CHECK(looks_like_html(bytes({0xEF, 0xBB, 0xBF}) + "<html>", ""));
  CHECK(!looks_like_html("hello world", ""));
  CHECK(!looks_like_html("<paragraph>x</paragraph>", ""));
  CHECK(!looks_like_html("<p>hi", "text/plain"));
  CHECK(!looks_like_html("{\"a\": 1}", "application/json"));
  CHECK(!looks_like_html("", ""));
  CHECK(!looks_like_html("<html>", "text/css"));
  CHECK(!looks_like_html("<!doctype htmlx>", ""));
}

void test_page_parse() {
  {
    // No charset anywhere: windows-1252 fallback.
    const PageContent p = parse_page(bytes({'<', 'p', '>', 'c', 'a', 'f', 0xE9, ' ', 0x93, 'q', 0x94, '<', '/', 'p', '>'}),
                                     "text/html");
    CHECK(p.is_html);
    EXPECT_STR(p.charset, "windows-1252");
    EXPECT_STR(p.text, "caf" + bytes({0xC3, 0xA9}) + " " + bytes({0xE2, 0x80, 0x9C}) + "q" + bytes({0xE2, 0x80, 0x9D}) + "\n");
    CHECK(p.doc.root != nullptr);
  }
  {
    // <meta charset> in the prescan window.
    std::string body = "<meta charset=\"windows-1251\"><title>\xCF\xF0\xE8\xE2\xE5\xF2</title><p>\xCF\xF0\xE8\xE2\xE5\xF2</p>";
    // Replace the C++ "\x" placeholders with raw bytes for the test input.
    std::string raw;
    for (size_t i = 0; i < body.size(); ++i) {
      if (body[i] == '\\' && i + 3 < body.size() && body[i + 1] == 'x') {
        raw.push_back(static_cast<char>(std::stoi(body.substr(i + 2, 2), nullptr, 16)));
        i += 3;
      } else {
        raw.push_back(body[i]);
      }
    }
    const PageContent p = parse_page(raw, "text/html");
    CHECK(p.is_html);
    EXPECT_STR(p.charset, "windows-1251");
    EXPECT_STR(p.text, bytes({0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5, 0xD1, 0x82}) + "\n");
    EXPECT_STR(p.title, bytes({0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5, 0xD1, 0x82}));
  }
  {
    // <meta> beyond the 1024-byte prescan window: tentative sniff falls back
    // to windows-1252, then the parsed <meta> triggers one re-decode.
    std::string raw = "<head><!--";
    raw.append(1100, 'x');
    raw += "--><meta charset=\"windows-1251\"></head><body><p>";
    raw += bytes({0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2});
    raw += "</p></body>";
    const PageContent p = parse_page(raw, "text/html");
    CHECK(p.is_html);
    EXPECT_STR(p.charset, "windows-1251");
    CHECK(p.text.find(bytes({0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5, 0xD1, 0x82})) != std::string::npos);
  }
  {
    // Transport charset wins over <meta> (no re-decode).
    std::string raw = "<meta charset=\"windows-1251\"><p>";
    raw += bytes({0xCF, 0xF0, 0xE8, 0xE2, 0xE5, 0xF2});
    raw += "</p>";
    const PageContent p = parse_page(raw, "text/html; charset=windows-1251");
    EXPECT_STR(p.charset, "windows-1251");
    EXPECT_STR(p.text, bytes({0xD0, 0x9F, 0xD1, 0x80, 0xD0, 0xB8, 0xD0, 0xB2, 0xD0, 0xB5, 0xD1, 0x82}) + "\n");

    const PageContent q = parse_page(raw, "text/html; charset=windows-1252");
    EXPECT_STR(q.charset, "windows-1252");
    CHECK(q.text != p.text);
  }
  {
    // UTF-8 BOM with UTF-16-style bytes... simplest: UTF-8 BOM + text.
    const PageContent p = parse_page(bytes({0xEF, 0xBB, 0xBF}) + "<p>caf" + bytes({0xC3, 0xA9}) + "</p>", "text/html");
    EXPECT_STR(p.charset, "utf-8");
    EXPECT_STR(p.text, "caf" + bytes({0xC3, 0xA9}) + "\n");
  }
  {
    // UTF-16LE with BOM.
    std::string raw = bytes({0xFF, 0xFE});
    const std::string utf16 = std::string("<p>hi</p>", 9);
    for (char c : utf16) {
      raw.push_back(c);
      raw.push_back('\0');
    }
    const PageContent p = parse_page(raw, "text/html");
    CHECK(p.is_html);
    EXPECT_STR(p.charset, "utf-16le");
    EXPECT_STR(p.text, "hi\n");
  }
  {
    // Invalid UTF-8 becomes U+FFFD.
    const PageContent p = parse_page(std::string("<p>a") + bytes({0xFF}) + "b</p>", "text/html; charset=utf-8");
    EXPECT_STR(p.text, std::string("a") + bytes({0xEF, 0xBF, 0xBD}) + "b\n");
  }
  {
    const PageContent p = parse_page("<title>  My\n  Page  </title><p>x", "application/xhtml+xml");
    CHECK(p.is_html);
    EXPECT_STR(p.title, "My Page");
    EXPECT_STR(p.text, "x\n");
  }
  {
    // Non-HTML stays raw.
    const PageContent p = parse_page("hello\nworld", "text/plain");
    CHECK(!p.is_html);
    CHECK(p.text.empty());
    CHECK(p.doc.root == nullptr);
    CHECK(p.title.empty());
  }
  {
    // Missing Content-Type: sniffed as HTML because of the leading tag.
    const PageContent p = parse_page("<h1>Title</h1><p>Body", "");
    CHECK(p.is_html);
    EXPECT_STR(p.text, "Title\n\nBody\n");
  }
}

// ---------------------------------------------------------------- fuzzing

uint32_t g_rng = 0x12345678u;

uint32_t next_rand() {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 17;
  g_rng ^= g_rng << 5;
  return g_rng;
}

size_t rand_below(size_t n) { return n == 0 ? 0 : static_cast<size_t>(next_rand()) % n; }

void check_invariants(const std::string& html, bool via_page) {
  PageContent pc;
  Document doc;
  std::string text;
  if (via_page) {
    pc = parse_page(html, "text/html");
    text = pc.text;
  } else {
    ParseResult r = parse_html(html);
    doc = std::move(r.doc);
    text = extract_text(doc);
  }
  ++g_checks;
  bool ok = true;
  if (text.find('\0') != std::string::npos) ok = false;
  if (!text.empty() && text.back() != '\n') ok = false;
  if (via_page && !utf8_valid(text)) ok = false;
  if (text.find('\r') != std::string::npos) ok = false;
  if (!ok) {
    ++g_failures;
    std::fprintf(stderr, "FAIL invariant (via_page=%d) html=[%s] text=[%s]\n", via_page ? 1 : 0,
                 visible(html.size() > 300 ? std::string_view(html).substr(0, 300) : std::string_view(html)).c_str(),
                 visible(text.size() > 300 ? std::string_view(text).substr(0, 300) : std::string_view(text)).c_str());
  }
}

void test_fuzz() {
  static const char* kPieces[] = {
      "<", ">", "&", ";", "&#", "&#x", "&amp;", "&copy", "&notit;", "&#x80;", "&#0;", "\"", "'", "=", "/", " ",
      "\n", "\t", "a", "x", "1", "!", "--", "<!--", "-->", "--!>", "<?", "?>", "<!", "<![CDATA[", "]]>",
      "<p>", "</p>", "<div>", "</div>", "<br>", "<br/>", "<img alt='pic'>", "<a href=x>", "</a>", "<b>", "</b>", "<i>",
      "</i>", "<table>", "</table>", "<tr>", "</tr>", "<td>", "</td>", "<th>", "</th>", "<caption>", "</caption>",
      "<thead>", "<tbody>", "<tfoot>", "<colgroup>", "<col>", "<ul>", "</ul>", "<ol>", "</ol>", "<li>", "</li>", "<dl>",
      "<dt>", "<dd>", "<h1>", "</h1>", "<script>", "</script>", "<style>", "</style>", "<title>", "</title>",
      "<textarea>", "</textarea>", "<pre>", "</pre>", "<select>", "<option>", "</option>", "<optgroup>", "</select>",
      "<template>", "</template>", "<svg>", "</svg>", "<math>", "</math>", "<foreignObject>", "</foreignObject>", "<mi>",
      "<![CDATA[", "<plaintext>", "<xmp>", "</xmp>", "<iframe>", "</iframe>", "<noscript>", "</noscript>", "<form>",
      "</form>", "<button>", "</button>", "<input>", "<hr>", "<nobr>", "<font color=red>", "<html>", "<head>", "<body>",
      "</body>", "</html>", "<!doctype html>", "<!DOCTYPE html PUBLIC \"x\" \"y\">", "<meta charset=utf-8>", "\xC3\xA9",
      "\xE2\x82\xAC", "\xF0\x9F\x98\x80", "\xC3", "\xE9", "\xFF", "\0", "=", "\""};
  constexpr size_t kNumPieces = sizeof(kPieces) / sizeof(kPieces[0]);

  for (int iter = 0; iter < 1200; ++iter) {
    std::string html;
    const size_t parts = 1 + rand_below(14);
    for (size_t i = 0; i < parts; ++i) html += kPieces[rand_below(kNumPieces)];
    check_invariants(html, (iter % 5) == 0);
  }

  // Mutation fuzzing from a seed document.
  const std::string seed =
      "<!doctype html><html><head><title>Seed</title><meta charset=\"utf-8\"></head><body><h1>Hello</h1>"
      "<p>a <b>b</b> <a href=\"x?a=1&amp;b=2\">link</a><ul><li>one<li>two</ul><table><tr><td>c1<td>c2</table>"
      "<pre>  pre\n  text</pre></body></html>";
  for (int iter = 0; iter < 800; ++iter) {
    std::string html = seed;
    const int edits = 1 + static_cast<int>(rand_below(5));
    for (int e = 0; e < edits; ++e) {
      const size_t pos = rand_below(html.size() + 1);
      switch (rand_below(3)) {
        case 0: {
          const std::string piece = kPieces[rand_below(kNumPieces)];
          html.insert(pos, piece);
          break;
        }
        case 1:
          if (pos < html.size()) html.erase(pos, 1 + rand_below(8));
          break;
        default:
          if (pos < html.size()) {
            const size_t len = 1 + rand_below(10);
            if (pos + len <= html.size()) html.insert(pos, html.substr(pos, len));
          }
          break;
      }
      if (html.size() > 4000) html.resize(4000);
    }
    check_invariants(html, (iter % 7) == 0);
  }
}

std::string repeat_str(std::string_view unit, size_t n) {
  std::string out;
  out.reserve(unit.size() * n);
  for (size_t i = 0; i < n; ++i) out.append(unit);
  return out;
}

bool has_braille(std::string_view s) {
  for (size_t i = 0; i + 2 < s.size(); ++i) {
    const unsigned char b0 = static_cast<unsigned char>(s[i]);
    const unsigned char b1 = static_cast<unsigned char>(s[i + 1]);
    if (b0 == 0xE2 && b1 >= 0xA0 && b1 <= 0xA3) return true;
  }
  return false;
}

void test_xml_parser() {
  using btui::xml::Document;
  using btui::xml::NodeType;
  {
    const Document doc = btui::xml::parse(
        "<?xml version=\"1.0\"?><!-- lead -->"
        "<root a=\"1\" xmlns=\"urn:x\" xmlns:p=\"urn:p\" p:b=\"2\">"
        "<child>tex&amp;t<![CDATA[<raw>]]></child><!-- c --><?pi data?>"
        "</root>");
    CHECK(doc.root != nullptr);
    if (doc.root != nullptr) {
      const btui::xml::Node* root = doc.root.get();
      CHECK(root->type == NodeType::Element);
      EXPECT_STR(root->name, "root");
      EXPECT_STR(root->ns, "urn:x");
      CHECK(root->attr("a") != nullptr && *root->attr("a") == "1");
      CHECK(root->attr("xmlns") == nullptr);  // declarations are not attributes
      CHECK(root->attr("b") != nullptr && *root->attr("b") == "2");
      CHECK(root->attrs.size() == 2);
      for (const auto& a : root->attrs) {
        if (a.name == "b") {
          EXPECT_STR(a.prefix, "p");
          EXPECT_STR(a.ns, "urn:p");
        }
      }
      CHECK(root->children.size() == 3);
      if (root->children.size() == 3) {
        const btui::xml::Node* child = root->children[0].get();
        EXPECT_STR(child->name, "child");
        EXPECT_STR(child->ns, "urn:x");
        // Adjacent character data (text + CDATA) merges into one text node.
        CHECK(child->children.size() == 1);
        if (child->children.size() == 1) {
          CHECK(child->children[0]->type == NodeType::Text);
          EXPECT_STR(child->children[0]->text, "tex&t<raw>");
        }
        CHECK(root->children[1]->type == NodeType::Comment);
        EXPECT_STR(root->children[1]->text, " c ");
        CHECK(root->children[2]->type == NodeType::ProcessingInstruction);
        EXPECT_STR(root->children[2]->name, "pi");
        EXPECT_STR(root->children[2]->text, "data");
      }
    }
  }
  {
    // Predefined and numeric entities decode in attributes and text.
    const Document doc = btui::xml::parse("<a t=\"&lt;&#65;&#x42;&quot;\">&#65;&#x42;&amp;&apos;</a>");
    CHECK(doc.root != nullptr);
    if (doc.root != nullptr) {
      CHECK(doc.root->attr("t") != nullptr && *doc.root->attr("t") == "<AB\"");
      CHECK(doc.root->children.size() == 1);
      if (doc.root->children.size() == 1) EXPECT_STR(doc.root->children[0]->text, "AB&'");
    }
  }
  {
    // DOCTYPE with an internal subset is skipped.
    const Document doc = btui::xml::parse(
        "<!DOCTYPE svg PUBLIC \"-//W3C//DTD SVG 1.1//EN\" \"x\" [<!ENTITY e \"v\">]><svg/>");
    CHECK(doc.root != nullptr);
    if (doc.root != nullptr) EXPECT_STR(doc.root->name, "svg");
  }
  {
    // Prefixed elements resolve their namespace.
    const Document doc = btui::xml::parse("<s:svg xmlns:s=\"http://www.w3.org/2000/svg\"><s:rect/></s:svg>");
    CHECK(doc.root != nullptr);
    if (doc.root != nullptr) {
      EXPECT_STR(doc.root->name, "svg");
      EXPECT_STR(doc.root->prefix, "s");
      EXPECT_STR(doc.root->ns, "http://www.w3.org/2000/svg");
      CHECK(doc.root->children.size() == 1);
      if (doc.root->children.size() == 1) EXPECT_STR(doc.root->children[0]->ns, "http://www.w3.org/2000/svg");
    }
  }
  {
    // No root element yields an empty document; malformed input keeps what
    // was built so far and stays safe for the renderer.
    CHECK(btui::xml::parse("").root == nullptr);
    CHECK(btui::xml::parse("<?xml version=\"1.0\"?>\n<!-- only a comment -->\n").root == nullptr);
    const Document bad = btui::xml::parse("<a><b>text</a>");
    CHECK(bad.root != nullptr);
    if (bad.root != nullptr) {
      CHECK(bad.root->children.size() == 1);
      if (bad.root->children.size() == 1) {
        EXPECT_STR(bad.root->children[0]->name, "b");
        CHECK(bad.root->children[0]->children.size() == 1);
      }
    }
    // A deeply nested document is bounded by the parser depth limit.
    std::string deep;
    for (int i = 0; i < 400; ++i) deep += "<a>";
    for (int i = 0; i < 400; ++i) deep += "</a>";
    const Document d = btui::xml::parse(deep);
    CHECK(d.root != nullptr);
  }
}

void test_svg_render() {
  using btui::svg::render_html;
  using btui::svg::render_xml;
  using btui::svg::render_xml_document;
  auto render = [](std::string_view s, int cols) {
    const btui::xml::Document doc = btui::xml::parse(s);
    if (doc.root == nullptr) return std::string();
    return render_xml(*doc.root, cols);
  };
  const std::string block = "\xE2\x96\x88";  // U+2588 FULL BLOCK (UTF-8)
  const std::string full40 = repeat_str(block, 40);

  {
    // A full-viewBox rectangle: 40x20 viewBox at 40 columns → 10 rows of
    // 40 full blocks, touching only Unicode text symbols.
    const std::string art = render(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 40 20\">"
        "<rect x=\"0\" y=\"0\" width=\"40\" height=\"20\" fill=\"black\"/></svg>",
        40);
    std::string want;
    for (int i = 0; i < 10; ++i) want += full40 + "\n";
    EXPECT_STR(art, want);
    CHECK(art.find("\xE2\x96\x88") != std::string::npos);
    CHECK(utf8_valid(art));
  }
  {
    // A quarter rect at 8 columns → 4 rows; empty trailing cells are trimmed
    // from each line, empty trailing rows from the whole drawing.
    EXPECT_STR(render("<svg viewBox=\"0 0 8 8\"><rect width=\"4\" height=\"4\"/></svg>", 8),
               "████\n████\n");
    // Columns are clamped to 8..120; 0 selects the default of 60, so the same
    // 8x8 viewBox gives 4 rows at 8 columns but 30 rows at 60 columns.
    EXPECT_STR(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>", 1),
               "████████\n████████\n████████\n████████\n");
    EXPECT_STR(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"4\"/></svg>", 0),
               repeat_str(repeat_str(block, 60) + "\n", 15));
  }
  {
    // Stroked circle: drawn with braille cells (2x4 dots per cell).
    const std::string art = render(
        "<svg viewBox=\"0 0 8 8\"><circle cx=\"4\" cy=\"4\" r=\"3\" fill=\"none\" stroke=\"black\"/></svg>", 8);
    CHECK(!art.empty());
    CHECK(has_braille(art));
    CHECK(art.find(block) == std::string::npos);
    CHECK(utf8_valid(art));
    // A filled circle uses full blocks in its interior.
    const std::string filled =
        render("<svg viewBox=\"0 0 8 8\"><circle cx=\"4\" cy=\"4\" r=\"3\"/></svg>", 8);
    CHECK(filled.find(block) != std::string::npos);
  }
  {
    // Paths: absolute and relative spellings of the same square match.
    const std::string abs =
        render("<svg viewBox=\"0 0 8 8\"><path d=\"M0 0 H8 V8 H0 Z\" fill=\"black\"/></svg>", 8);
    const std::string rel =
        render("<svg viewBox=\"0 0 8 8\"><path d=\"m0 0 h8 v8 h-8 z\" fill=\"black\"/></svg>", 8);
    EXPECT_STR(abs, "████████\n████████\n████████\n████████\n");
    EXPECT_STR(rel, abs);
  }
  {
    // Even-odd fill rule leaves a hole in a frame.
    const std::string art = render(
        "<svg viewBox=\"0 0 16 16\"><path fill-rule=\"evenodd\" "
        "d=\"M0 0 H16 V16 H0 Z M4 4 H12 V12 H4 Z\"/></svg>",
        16);
    EXPECT_STR(art, "████████████████\n████████████████\n████        ████\n████        ████\n"
                    "████        ████\n████        ████\n████████████████\n████████████████\n");
  }
  {
    // Transforms move geometry; style attribute and CSS properties apply.
    const std::string moved = render(
        "<svg viewBox=\"0 0 8 8\"><rect width=\"2\" height=\"2\" transform=\"translate(4 4)\"/></svg>", 8);
    EXPECT_STR(moved, "\n\n    ██\n");
    const std::string styled = render(
        "<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" style=\"fill: none; stroke: black; stroke-width: 1\"/>"
        "</svg>",
        8);
    CHECK(!styled.empty());
    CHECK(styled.find(block) == std::string::npos);
    // Gradient / paint-server fills still count as paint.
    const std::string grad = render(
        "<svg viewBox=\"0 0 8 8\"><linearGradient id=\"g\"/><rect width=\"8\" height=\"8\" fill=\"url(#g)\"/></svg>", 8);
    EXPECT_STR(grad, "████████\n████████\n████████\n████████\n");
  }
  {
    // Hidden content contributes nothing.
    CHECK(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" display=\"none\"/></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" style=\"display:none\"/></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" opacity=\"0\"/></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" visibility=\"hidden\"/></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\" fill=\"none\"/></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><g display=\"none\"><rect width=\"8\" height=\"8\"/></g></svg>", 8).empty());
    CHECK(render("<svg viewBox=\"0 0 8 8\"><defs><rect id=\"r\" width=\"8\" height=\"8\"/></defs></svg>", 8).empty());
    // A child may override inherited visibility.
    EXPECT_STR(render("<svg viewBox=\"0 0 8 8\"><g visibility=\"hidden\"><rect width=\"8\" height=\"8\" "
                      "visibility=\"visible\"/></g></svg>",
                      8),
               "████████\n████████\n████████\n████████\n");
    // <title>/<desc>/<script> text is metadata, never drawn.
    CHECK(render("<svg viewBox=\"0 0 8 8\"><title>hi</title><desc>x</desc></svg>", 8).empty());
  }
  {
    // <defs> + <use href="#id"> with x/y offset.
    const std::string art = render(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" xmlns:xlink=\"http://www.w3.org/1999/xlink\" viewBox=\"0 0 8 8\">"
        "<defs><rect id=\"r\" width=\"2\" height=\"2\"/></defs>"
        "<use xlink:href=\"#r\" x=\"4\" y=\"4\"/></svg>",
        8);
    EXPECT_STR(art, "\n\n    ██\n");
    // A missing reference draws nothing.
    CHECK(render("<svg viewBox=\"0 0 8 8\"><use href=\"#nope\"/></svg>", 8).empty());
    // A <symbol> is only drawn through <use>.
    const std::string sym = render(
        "<svg viewBox=\"0 0 8 8\"><symbol id=\"s\"><rect width=\"8\" height=\"8\"/></symbol>"
        "<use href=\"#s\"/></svg>",
        8);
    EXPECT_STR(sym, "████████\n████████\n████████\n████████\n");
  }
  {
    // <text> is overlaid as literal ASCII characters at its mapped position
    // (baseline y, font-size ascent), with text-anchor alignment.
    const std::string left = render("<svg viewBox=\"0 0 80 40\"><text x=\"8\" y=\"20\" font-size=\"10\">Hi</text></svg>", 40);
    EXPECT_STR(left, "\n\n\n    Hi\n");
    const std::string mid = render(
        "<svg viewBox=\"0 0 80 40\"><text x=\"40\" y=\"20\" font-size=\"10\" text-anchor=\"middle\">Mid</text>"
        "<text x=\"80\" y=\"36\" font-size=\"10\" text-anchor=\"end\">End</text></svg>",
        40);
    EXPECT_STR(mid, "\n\n\n                   Mid\n\n\n\n                                     End\n");
    // tspans concatenate into the same run; non-ASCII characters are skipped.
    const std::string tspan = render(
        "<svg viewBox=\"0 0 80 40\"><text x=\"0\" y=\"20\" font-size=\"10\">A<tspan>B</tspan>\xC3\xA9</text></svg>", 40);
    EXPECT_STR(tspan, "\n\n\nAB\n");
    // Invisible text draws nothing; text outside the grid is clipped.
    CHECK(render("<svg viewBox=\"0 0 80 40\"><text x=\"8\" y=\"20\" visibility=\"hidden\">Hi</text></svg>", 40).empty());
    CHECK(render("<svg viewBox=\"0 0 80 40\"><text x=\"200\" y=\"20\">off</text></svg>", 40).empty());
  }
  {
    // Root x/y do not offset a standalone SVG; nested <svg> x/y do.
    const std::string root_xy = render("<svg viewBox=\"0 0 8 8\" x=\"4\" y=\"4\"><rect width=\"8\" height=\"8\"/></svg>", 8);
    EXPECT_STR(root_xy, "████████\n████████\n████████\n████████\n");
    const std::string nested = render(
        "<svg viewBox=\"0 0 8 8\"><svg x=\"4\" y=\"4\"><rect width=\"2\" height=\"2\"/></svg></svg>", 8);
    EXPECT_STR(nested, "\n\n    ██\n");
  }
  {
    // Renderer entry points: document lookup, HTML subtrees, and non-SVG
    // roots (all return empty when there is nothing to render).
    const btui::xml::Document doc = btui::xml::parse("<root><svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg></root>");
    // The <svg> is nested inside <root>, not the document root: still found.
    EXPECT_STR(render_xml_document(doc.root.get(), 8), "████████\n████████\n████████\n████████\n");
    CHECK(render_xml_document(nullptr, 8).empty());
    CHECK(render("<root><rect width=\"8\" height=\"8\"/></root>", 8).empty());
    CHECK(render("not xml at all", 8).empty());

    ParseResult pr = parse_html("<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>");
    const Node* svg = find_any(pr.doc.root.get(), "svg");
    CHECK(svg != nullptr);
    if (svg != nullptr) {
      EXPECT_STR(render_html(*svg, 8), "████████\n████████\n████████\n████████\n");
    }
    ParseResult pr2 = parse_html("<div><p>not svg</p></div>");
    const Node* div = find_in(pr2.doc.root.get(), "div");
    CHECK(div != nullptr);
    if (div != nullptr) CHECK(render_html(*div, 8).empty());
    // Inline SVG inside HTML keeps surrounding text and becomes an art block.
    ParseResult pr3 = parse_html(
        "<p>before</p><svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"4\"/></svg><p>after</p>");
    const Node* svg3 = find_any(pr3.doc.root.get(), "svg");
    CHECK(svg3 != nullptr);
    const std::string art = svg3 != nullptr ? render_html(*svg3, 60) : std::string();
    CHECK(!art.empty());
    EXPECT_STR(extract_text(pr3.doc), "before\n\n" + art + "\nafter\n");
    // A hidden inline SVG disappears completely.
    ParseResult pr4 = parse_html("<p>a</p><svg display=\"none\"><rect width=\"8\" height=\"8\"/></svg><p>b</p>");
    EXPECT_STR(extract_text(pr4.doc), "a\n\nb\n");
    // Inline SVG text is not flattened into surrounding text.
    ParseResult pr5 = parse_html("<p>x</p><svg><text>hi</text></svg><p>y</p>");
    const Node* svg5 = find_any(pr5.doc.root.get(), "svg");
    const std::string art5 = svg5 != nullptr ? render_html(*svg5, 60) : std::string();
    EXPECT_STR(art5, "hi\n");
    EXPECT_STR(extract_text(pr5.doc), "x\n\nhi\n\ny\n");
  }
}

void test_page_svg() {
  const std::string doc =
      "<?xml version=\"1.0\"?>\n"
      "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 8 8\" width=\"8\" height=\"8\">"
      "<title>  Art &amp;  Title </title>"
      "<rect x=\"0\" y=\"0\" width=\"8\" height=\"8\" fill=\"black\"/></svg>";
  CHECK(looks_like_svg(doc, "image/svg+xml"));
  CHECK(looks_like_svg(doc, "IMAGE/SVG+XML; charset=utf-8"));
  CHECK(looks_like_svg(doc, ""));
  CHECK(looks_like_svg(doc, "application/octet-stream"));
  CHECK(!looks_like_svg("<svgfoo></svgfoo>", ""));
  CHECK(!looks_like_svg("<html><body><svg></svg></body></html>", "text/html"));
  CHECK(!looks_like_html(doc, ""));
  CHECK(looks_like_svg("<!-- c --><!DOCTYPE svg><svg></svg>", ""));

  const PageContent pc = parse_page(doc, "image/svg+xml; charset=utf-8");
  CHECK(pc.is_svg);
  CHECK(!pc.is_html);
  EXPECT_STR(pc.title, "Art & Title");
  EXPECT_STR(pc.charset, "UTF-8");
  // 60 columns, square viewBox → 30 rows of 60 full blocks.
  const std::string block = "\xE2\x96\x88";
  EXPECT_STR(pc.text, repeat_str(repeat_str(block, 60) + "\n", 30));
  CHECK(utf8_valid(pc.text));

  // Sniffed without Content-Type; there is no title.
  const PageContent sniffed =
      parse_page("<!-- x --><svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>", "");
  CHECK(sniffed.is_svg);
  CHECK(sniffed.title.empty());
  CHECK(!sniffed.text.empty());

  // A UTF-8 BOM is accepted.
  const PageContent bom = parse_page("\xEF\xBB\xBF<svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"8\"/></svg>",
                                     "image/svg+xml");
  CHECK(bom.is_svg);
  CHECK(!bom.text.empty());

  // Empty / non-drawing SVG: flagged as SVG, no art.
  const PageContent empty = parse_page("<svg xmlns=\"http://www.w3.org/2000/svg\"></svg>", "image/svg+xml");
  CHECK(empty.is_svg);
  CHECK(empty.text.empty());

  // A non-markup Content-Type keeps raw bytes.
  const PageContent raw = parse_page(doc, "text/plain");
  CHECK(!raw.is_svg && !raw.is_html && !raw.is_image && raw.text.empty());

  // SVG served as text/html goes through the HTML parser and is drawn inline.
  const PageContent served_html = parse_page(
      "<html><body><p>before</p><svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"4\"/></svg><p>after</p></body></html>",
      "text/html");
  CHECK(served_html.is_html && !served_html.is_svg);
  CHECK(served_html.text.rfind("before\n\n", 0) == 0);
  CHECK(served_html.text.find("\n\nafter\n") != std::string::npos);
  CHECK(served_html.text.find(block) != std::string::npos);
}


// ------------------------------------------------------------------ PNG images

std::string png_u32(uint32_t v) {
  std::string s;
  s.push_back(static_cast<char>((v >> 24) & 0xffu));
  s.push_back(static_cast<char>((v >> 16) & 0xffu));
  s.push_back(static_cast<char>((v >> 8) & 0xffu));
  s.push_back(static_cast<char>(v & 0xffu));
  return s;
}

std::string png_chunk(std::string_view type, std::string_view payload) {
  std::string out = png_u32(static_cast<uint32_t>(payload.size()));
  out.append(type);
  out.append(payload);
  uLong crc = crc32(0L, Z_NULL, 0);
  crc = crc32(crc, reinterpret_cast<const Bytef*>(type.data()), static_cast<uInt>(type.size()));
  if (!payload.empty()) {
    crc = crc32(crc, reinterpret_cast<const Bytef*>(payload.data()), static_cast<uInt>(payload.size()));
  }
  out += png_u32(static_cast<uint32_t>(crc));
  return out;
}

// Builds a PNG around already-filtered scanlines (raw), with optional PLTE and
// tRNS payloads, so tests can describe exact bytes.
std::string make_png(uint32_t w, uint32_t h, int color, int depth, std::string_view raw,
                     std::string_view plte = {}, std::string_view trns = {}, int interlace = 0) {
  std::string ihdr = png_u32(w) + png_u32(h);
  ihdr.push_back(static_cast<char>(depth));
  ihdr.push_back(static_cast<char>(color));
  ihdr.push_back('\0');
  ihdr.push_back('\0');
  ihdr.push_back(static_cast<char>(interlace));
  std::string idat(static_cast<size_t>(compressBound(static_cast<uLong>(raw.size()))), '\0');
  uLongf n = static_cast<uLongf>(idat.size());
  if (compress2(reinterpret_cast<Bytef*>(idat.data()), &n, reinterpret_cast<const Bytef*>(raw.data()),
                static_cast<uLong>(raw.size()), 9) != Z_OK) {
    return {};
  }
  idat.resize(static_cast<size_t>(n));
  std::string out("\x89PNG\r\n\x1a\n", 8);
  out += png_chunk("IHDR", ihdr);
  if (!plte.empty()) out += png_chunk("PLTE", plte);
  if (!trns.empty()) out += png_chunk("tRNS", trns);
  out += png_chunk("IDAT", idat);
  out += png_chunk("IEND", {});
  return out;
}

std::string hex_rgba(const image::Image& img) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(img.rgba.size() * 2);
  for (uint8_t b : img.rgba) {
    out.push_back(kHex[(b >> 4) & 0xf]);
    out.push_back(kHex[b & 0xf]);
  }
  return out;
}

std::string percent_encode(std::string_view s) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  for (char ch : s) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xf]);
      out.push_back(kHex[c & 0xf]);
    }
  }
  return out;
}

// 1x2 RGB PNG: top pixel red, bottom pixel blue.
constexpr const char* kPng1x2B64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAEAAAACCAIAAAAW4yFwAAAADUlEQVR4nGP4zwAC/wEIAAH/2ZC7NQAAAABJRU5ErkJggg==";
// 4x2 RGB PNG: the left two columns red, the right two blue.
constexpr const char* kPng4x2B64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAQAAAACCAIAAADwyuo0AAAAE0lEQVR4nGP4z8AARGDiPwMyBwBnsgf5Q2OaZwAAAABJRU5ErkJggg==";
// Adam7 interlaced, palette (1-bit) 11x5 PNG.
constexpr const char* kAdam7PalB64 =
    "iVBORw0KGgoAAAANSUhEUgAAAAsAAAAFAQMAAAHeb7SDAAAABlBMVEUKFB7w5twT3zICAAAAHklEQVR42mNwYGhgWMDAACQ3MPxgOAGkeRYwTHQAAEX2Bk53YY4zAAAAAElFTkSuQmCC";
constexpr const char* kAdam7PalHex =
    "0a141efff0e6dcff0a141efff0e6dcfff0e6dcfff0e6dcff0a141efff0e6dcfff0e6dcfff0e6dcff0a141eff0a141eff0a141eff0a141eff0a141efff0e6dcfff0e6dcff0a141eff0a141efff0e6dcff0a141efff0e6dcfff0e6dcfff0e6dcff0a141efff0e6dcfff0e6dcff0a141efff0e6dcff0a141eff0a141efff0e6dcff0a141efff0e6dcff0a141eff0a141efff0e6dcff0a141eff0a141eff0a141efff0e6dcff0a141efff0e6dcff0a141efff0e6dcfff0e6dcfff0e6dcff0a141eff0a141eff0a141eff0a141eff0a141efff0e6dcff0a141eff0a141eff";

void test_png_decode() {
  image::Image img;
  std::string err;

  // RGB8 2x1.
  {
    const std::string png = make_png(2, 1, 2, 8, bytes({0, 255, 0, 0, 10, 20, 30}));
    CHECK(!png.empty());
    CHECK(image::looks_like_png(png));
    CHECK(!image::looks_like_png("not a png"));
    CHECK(!image::looks_like_png("\x89PNG"));
    CHECK(image::decode_png(png, img, err));
    CHECK(img.width == 2 && img.height == 1);
    EXPECT_STR(hex_rgba(img), "ff0000ff0a141eff");
  }
  // RGBA8 2x2: first row unfiltered, second row Sub-filtered.
  {
    const std::string png = make_png(2, 2, 6, 8, bytes({0, 100, 150, 200, 255, 50, 60, 70, 128, 1, 0, 0, 0, 0, 255, 255,
                                                        255, 255}));
    CHECK(image::decode_png(png, img, err));
    CHECK(img.width == 2 && img.height == 2);
    EXPECT_STR(hex_rgba(img), "6496c8ff323c468000000000ffffffff");
  }
  // Palette 2-bit 4x1 with tRNS alpha for the first three entries.
  {
    const std::string plte = bytes({255, 0, 0, 0, 255, 0, 0, 0, 255, 255, 255, 255});
    const std::string png = make_png(4, 1, 3, 2, bytes({0, 0x1b}), plte, bytes({255, 128, 0}));
    CHECK(image::decode_png(png, img, err));
    EXPECT_STR(hex_rgba(img), "ff0000ff00ff00800000ff00ffffffff");
  }
  // Gray 1-bit with tRNS making sample 0 transparent.
  {
    const std::string png = make_png(8, 1, 0, 1, bytes({0, 0xb2}), {}, bytes({0, 0}));
    CHECK(image::decode_png(png, img, err));
    EXPECT_STR(hex_rgba(img), "ffffffff00000000ffffffffffffffff0000000000000000ffffffff00000000");
  }
  // RGB16 1x1 with tRNS matching the 16-bit sample values.
  {
    const std::string png = make_png(1, 1, 2, 16, bytes({0, 0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc}), {},
                                     bytes({0x12, 0x34, 0x56, 0x78, 0x9a, 0xbc}));
    CHECK(image::decode_png(png, img, err));
    EXPECT_STR(hex_rgba(img), "12569a00");
  }
  // Gray+alpha 8-bit 2x1.
  {
    const std::string png = make_png(2, 1, 4, 8, bytes({0, 100, 255, 200, 0}));
    CHECK(image::decode_png(png, img, err));
    EXPECT_STR(hex_rgba(img), "646464ffc8c8c800");
  }
  // Adam7 interlaced palette 1-bit 11x5, checked pixel-for-pixel.
  {
    std::vector<uint8_t> raw;
    CHECK(image::decode_base64(kAdam7PalB64, raw));
    const std::string png(raw.begin(), raw.end());
    CHECK(image::decode_png(png, img, err));
    CHECK(img.width == 11 && img.height == 5);
    EXPECT_STR(hex_rgba(img), kAdam7PalHex);
  }
  // Ancillary chunks (lower-case first letter) are skipped.
  {
    const std::string good = make_png(1, 1, 2, 8, bytes({0, 1, 2, 3}));
    const std::string with_aux = good.substr(0, good.size() - 12) + png_chunk("tEXt", std::string_view("k\0v", 3)) +
                                 png_chunk("IEND", {});
    CHECK(image::decode_png(with_aux, img, err));
    EXPECT_STR(hex_rgba(img), "010203ff");
  }
  // Data URIs: base64, upper-case metadata, percent-encoded payload.
  {
    const std::string b64uri = std::string("data:image/png;base64,") + kPng1x2B64;
    CHECK(image::decode_png_data_uri(b64uri, img, err));
    EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");
    CHECK(image::decode_png_data_uri("DATA:IMAGE/PNG;BASE64," + std::string(kPng1x2B64), img, err));
    EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");
    // Whitespace inside base64 payloads is ignored.
    CHECK(image::decode_png_data_uri("data:image/png;base64, " + std::string(kPng1x2B64) + "\n", img, err));
    EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");

    std::vector<uint8_t> raw;
    CHECK(image::decode_base64(kPng1x2B64, raw));
    const std::string png(raw.begin(), raw.end());
    CHECK(image::decode_png_data_uri("data:image/png," + percent_encode(png), img, err));
    EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");

    CHECK(!image::decode_png_data_uri("data:image/gif;base64," + std::string(kPng1x2B64), img, err));
    EXPECT_STR(err, "not a PNG data URI");
    CHECK(img.empty());
    CHECK(!image::decode_png_data_uri("data:image/png;base64,!!!!", img, err));
    EXPECT_STR(err, "bad base64 data");
    CHECK(!image::decode_png_data_uri("data:image/png;base64", img, err));
    EXPECT_STR(err, "malformed data URI");
    CHECK(!image::decode_png_data_uri("http://example.com/a.png", img, err));
    EXPECT_STR(err, "not a data URI");
    CHECK(!image::decode_base64("A", raw));
    CHECK(!image::decode_base64("****", raw));
    CHECK(image::decode_base64("Zm9v", raw));
    CHECK(raw.size() == 3 && raw[0] == 'f' && raw[1] == 'o' && raw[2] == 'o');
  }
  // Malformed files are rejected with a short reason and leave the image empty.
  {
    const std::string good = make_png(1, 1, 2, 8, bytes({0, 1, 2, 3}));
    image::Image bad;
    std::string e;
    CHECK(!image::decode_png("hello", bad, e));
    EXPECT_STR(e, "not a PNG file");
    CHECK(!image::decode_png(good.substr(0, good.size() - 4), bad, e));
    EXPECT_STR(e, "truncated file");
    CHECK(!image::decode_png(good.substr(0, 20), bad, e));
    EXPECT_STR(e, "truncated file");
    CHECK(!image::decode_png(good.substr(0, good.size() - 12), bad, e));  // no IEND
    EXPECT_STR(e, "truncated file");
    std::string badcrc = good;
    badcrc[29] = static_cast<char>(badcrc[29] ^ 0x01);
    CHECK(!image::decode_png(badcrc, bad, e));
    EXPECT_STR(e, "bad chunk CRC");
    CHECK(!image::decode_png(make_png(1, 1, 1, 8, bytes({0, 0})), bad, e));  // colour type 1
    EXPECT_STR(e, "unsupported header");
    CHECK(!image::decode_png(make_png(1, 1, 2, 4, bytes({0, 0})), bad, e));  // RGB depth 4
    EXPECT_STR(e, "unsupported header");
    CHECK(!image::decode_png(make_png(0, 1, 2, 8, {}), bad, e));
    EXPECT_STR(e, "image too large");
    CHECK(!image::decode_png(make_png(8193, 1, 2, 8, {}), bad, e));
    EXPECT_STR(e, "image too large");
    CHECK(!image::decode_png(make_png(8192, 8192, 2, 8, {}), bad, e));  // 64M pixels > cap
    EXPECT_STR(e, "image too large");
    const std::string unk = good.substr(0, good.size() - 12) + png_chunk("ABCD", std::string_view("x", 1)) +
                            png_chunk("IEND", {});
    CHECK(!image::decode_png(unk, bad, e));
    EXPECT_STR(e, "unknown critical chunk");
    std::string noidat("\x89PNG\r\n\x1a\n", 8);
    noidat += png_chunk("IHDR", png_u32(1) + png_u32(1) + std::string("\x08\x02\x00\x00\x00", 5));
    noidat += png_chunk("IEND", {});
    CHECK(!image::decode_png(noidat, bad, e));
    EXPECT_STR(e, "missing image data");
    CHECK(!image::decode_png(make_png(1, 1, 3, 8, bytes({0, 0})), bad, e));  // palette without PLTE
    EXPECT_STR(e, "missing palette");
    CHECK(!image::decode_png(make_png(1, 1, 2, 8, bytes({5, 0, 0, 0})), bad, e));  // filter type 5
    EXPECT_STR(e, "bad scanline filter");
    CHECK(!image::decode_png(make_png(1, 1, 2, 8, bytes({0})), bad, e));  // not enough scanline bytes
    EXPECT_STR(e, "not enough image data");
    CHECK(!image::decode_png(make_png(1, 1, 2, 8, bytes({0, 1, 2, 3, 0})), bad, e));  // one extra byte
    EXPECT_STR(e, "too much image data");
    const std::string tiny_pal = bytes({255, 0, 0});
    CHECK(!image::decode_png(make_png(4, 1, 3, 2, bytes({0, 0xc0}), tiny_pal), bad, e));  // index 3 >= 1 entry
    EXPECT_STR(e, "bad image data");
    CHECK(bad.empty() && bad.rgba.empty());
  }
}

btui::term::Color art_rgb(int r, int g, int b) { return btui::term::Color{rgb_to_xterm(r, g, b)}; }

void test_image_art() {
  const btui::term::Color red = art_rgb(255, 0, 0);
  const btui::term::Color blue = art_rgb(0, 0, 255);
  // Cells of 1x2 screen pixels keep these cases at pixel granularity.
  const auto spec = [](int max_cols, int max_rows = 0, int disp_w = 0, int disp_h = 0) {
    image::ArtSpec sp;
    sp.max_cols = max_cols;
    sp.max_rows = max_rows;
    sp.cell_w = 1;
    sp.cell_h = 2;
    sp.disp_w = disp_w;
    sp.disp_h = disp_h;
    return sp;
  };
  const auto solid = [](int w, int h, uint8_t r, uint8_t g, uint8_t bl) {
    image::Image img;
    img.width = w;
    img.height = h;
    img.rgba.assign(static_cast<size_t>(w) * static_cast<size_t>(h) * 4, 0);
    for (size_t i = 0; i + 3 < img.rgba.size(); i += 4) {
      img.rgba[i] = r;
      img.rgba[i + 1] = g;
      img.rgba[i + 2] = bl;
      img.rgba[i + 3] = 255;
    }
    return img;
  };

  // One opaque red pixel: all four quadrants are red, drawn as a full block
  // with both foreground and background set to red.
  {
    image::Image img;
    img.width = 1;
    img.height = 1;
    img.rgba = {255, 0, 0, 255};
    const image::Art art = image::render_ascii(img, spec(80));
    CHECK(art.cols == 1 && art.rows == 1);
    if (!art.empty()) {
      CHECK(art.at(0, 0).ch == U'\x2588');
      CHECK(art.at(0, 0).fg == red);
      CHECK(art.at(0, 0).bg == red);
    }
  }
  // Black and white pixels both draw full blocks in their own colours;
  // transparent pixels stay blank with the default colours.
  {
    image::Image black;
    black.width = 1;
    black.height = 1;
    black.rgba = {0, 0, 0, 255};
    const image::Art b = image::render_ascii(black, spec(80));
    CHECK(!b.empty() && b.at(0, 0).ch == U'\x2588' && b.at(0, 0).fg == art_rgb(0, 0, 0) &&
          b.at(0, 0).bg == art_rgb(0, 0, 0));
    image::Image white;
    white.width = 1;
    white.height = 1;
    white.rgba = {255, 255, 255, 255};
    const image::Art w = image::render_ascii(white, spec(80));
    CHECK(!w.empty() && w.at(0, 0).ch == U'\x2588' && w.at(0, 0).fg == art_rgb(255, 255, 255) &&
          w.at(0, 0).bg == art_rgb(255, 255, 255));
    image::Image clear;
    clear.width = 2;
    clear.height = 2;
    clear.rgba.assign(16, 0);
    const image::Art c = image::render_ascii(clear, spec(80));
    CHECK(c.cols == 2 && c.rows == 1);
    if (!c.empty()) CHECK(c.at(0, 0).ch == U' ' && c.at(0, 0).fg.v == -1 && c.at(0, 0).bg.v == -1);
  }
  // 1x2 red over blue: one cell with red top quadrants and blue bottom
  // quadrants, drawn as the upper half block with red fg and blue bg.
  {
    image::Image img;
    img.width = 1;
    img.height = 2;
    img.rgba = {255, 0, 0, 255, 0, 0, 255, 255};
    const image::Art art = image::render_ascii(img, spec(80));
    CHECK(art.cols == 1 && art.rows == 1);
    if (!art.empty()) {
      CHECK(art.at(0, 0).ch == U'\x2580');
      CHECK(art.at(0, 0).fg == red);
      CHECK(art.at(0, 0).bg == blue);
    }
  }
  // Partially transparent cells keep transparent quadrants on the default
  // background: only the top-left quadrant is red, drawn as U+2598.
  {
    image::Image img;
    img.width = 2;
    img.height = 2;
    img.rgba = {255, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    image::ArtSpec sp;
    sp.max_cols = 80;
    sp.cell_w = 2;
    sp.cell_h = 2;
    const image::Art art = image::render_ascii(img, sp);
    CHECK(art.cols == 1 && art.rows == 1);
    if (!art.empty()) {
      CHECK(art.at(0, 0).ch == U'\x2598');
      CHECK(art.at(0, 0).fg == red);
      CHECK(art.at(0, 0).bg.v == -1);
    }
  }
  // A wider glyph set recreates finer edges and patterns using both colours.
  {
    const btui::term::Color yellow = art_rgb(255, 255, 0);
    auto cell_spec = [] {
      image::ArtSpec sp;
      sp.max_cols = 80;
      sp.cell_w = 8;
      sp.cell_h = 8;
      return sp;
    };
    auto cell_img = [](uint8_t r, uint8_t g, uint8_t b, auto paint) {
      image::Image img;
      img.width = 8;
      img.height = 8;
      img.rgba.assign(8 * 8 * 4, 0);
      for (int y = 0; y < 8; ++y) {
        for (int x = 0; x < 8; ++x) {
          uint8_t c[4] = {r, g, b, 255};
          paint(x, y, c);
          std::copy(c, c + 4, img.rgba.begin() + static_cast<long>((y * 8 + x) * 4));
        }
      }
      return img;
    };
    // Left 3/8 red over blue picks the left-three-eighths block.
    const image::Image left = cell_img(0, 0, 255, [](int x, int, uint8_t* c) {
      if (x < 3) c[0] = 255, c[2] = 0;
    });
    const image::Art a = image::render_ascii(left, cell_spec());
    CHECK(!a.empty() && a.at(0, 0).ch == U'\x258D' && a.at(0, 0).fg == red && a.at(0, 0).bg == blue);
    // Bottom 3/8 yellow under blue picks the lower-three-eighths block.
    const image::Image bottom = cell_img(0, 0, 255, [](int, int y, uint8_t* c) {
      if (y >= 5) c[0] = 255, c[1] = 255, c[2] = 0;
    });
    const image::Art b = image::render_ascii(bottom, cell_spec());
    CHECK(!b.empty() && b.at(0, 0).ch == U'\x2583' && b.at(0, 0).fg == yellow && b.at(0, 0).bg == blue);
    // Top 1/8 red picks the upper-one-eighth block.
    const image::Image top = cell_img(0, 0, 255, [](int, int y, uint8_t* c) {
      if (y == 0) c[0] = 255, c[2] = 0;
    });
    const image::Art t = image::render_ascii(top, cell_spec());
    CHECK(!t.empty() && t.at(0, 0).ch == U'\x2594' && t.at(0, 0).fg == red && t.at(0, 0).bg == blue);
    // Right 1/8 red picks the right-one-eighth block.
    const image::Image right = cell_img(0, 0, 255, [](int x, int, uint8_t* c) {
      if (x == 7) c[0] = 255, c[2] = 0;
    });
    const image::Art r = image::render_ascii(right, cell_spec());
    CHECK(!r.empty() && r.at(0, 0).ch == U'\x2595' && r.at(0, 0).fg == red && r.at(0, 0).bg == blue);
    // A light shade pattern picks the 25% shade with both colours.
    const image::Image light = cell_img(0, 0, 255, [](int x, int y, uint8_t* c) {
      if (x % 2 == 0 && y % 2 == 0) c[0] = 255, c[2] = 0;
    });
    const image::Art ls = image::render_ascii(light, cell_spec());
    CHECK(!ls.empty() && ls.at(0, 0).ch == U'\x2591' && ls.at(0, 0).fg == red && ls.at(0, 0).bg == blue);
    // A red/blue checkerboard picks the 50% shade with both colours.
    const image::Image checker = cell_img(0, 0, 255, [](int x, int y, uint8_t* c) {
      if ((x + y) % 2 == 0) c[0] = 255, c[2] = 0;
    });
    const image::Art ck = image::render_ascii(checker, cell_spec());
    CHECK(!ck.empty() && ck.at(0, 0).ch == U'\x2592' && ck.at(0, 0).fg == red && ck.at(0, 0).bg == blue);
    // A uniform half-transparent red cell picks the 50% shade on the default
    // background with red ink.
    image::Image half = cell_img(255, 0, 0, [](int, int, uint8_t* c) { c[3] = 128; });
    const image::Art h = image::render_ascii(half, cell_spec());
    CHECK(!h.empty() && h.at(0, 0).ch == U'\x2592' && h.at(0, 0).fg == red && h.at(0, 0).bg.v == -1);
    // A thin anti-diagonal line red over blue picks the ASCII slash glyph with
    // fractional coverage instead of a coarse block split.
    const image::Image diagonal = cell_img(0, 0, 255, [](int x, int y, uint8_t* c) {
      if (x + y == 7) c[0] = 255, c[2] = 0;
    });
    const image::Art dg = image::render_ascii(diagonal, cell_spec());
    CHECK(!dg.empty() && dg.at(0, 0).ch == U'/' && dg.at(0, 0).fg == red && dg.at(0, 0).bg == blue);
    // A partially transparent diagonal keeps the default background and uses
    // the ASCII glyph's fractional coverage for the semi-transparent path.
    const image::Image partial = cell_img(0, 0, 0, [](int x, int y, uint8_t* c) {
      c[3] = 0;
      if (x + y == 7) c[0] = 255, c[3] = 255;
    });
    const image::Art pd = image::render_ascii(partial, cell_spec());
    CHECK(!pd.empty() && pd.at(0, 0).ch == U'/' && pd.at(0, 0).fg == red && pd.at(0, 0).bg.v == -1);
  }
  // Downscaling: 4x4 with red left half and blue right half to 2 columns.
  {
    image::Image img;
    img.width = 4;
    img.height = 4;
    for (int y = 0; y < 4; ++y) {
      for (int x = 0; x < 4; ++x) {
        const uint8_t c[4] = {static_cast<uint8_t>(x < 2 ? 255 : 0), 0, static_cast<uint8_t>(x < 2 ? 0 : 255), 255};
        img.rgba.insert(img.rgba.end(), c, c + 4);
      }
    }
    const image::Art art = image::render_ascii(img, spec(2));
    CHECK(art.cols == 2 && art.rows == 1);
    if (art.cols == 2 && art.rows == 1) {
      CHECK(art.at(0, 0).ch == U'\x2588' && art.at(0, 0).fg == red && art.at(0, 0).bg == red);
      CHECK(art.at(1, 0).ch == U'\x2588' && art.at(1, 0).fg == blue && art.at(1, 0).bg == blue);
    }
    // Never upscaled: 4x4 pixels become 4 columns x 2 rows of cells.
    const image::Art big = image::render_ascii(img, spec(80));
    CHECK(big.cols == 4 && big.rows == 2);
    // max_rows limits the height: 10x10 pixels capped at 2 rows -> 4x2 cells.
    image::Image sq = solid(10, 10, 0, 255, 0);
    const image::Art fit = image::render_ascii(sq, spec(80, 2));
    CHECK(fit.cols == 4 && fit.rows == 2);
    // Zero columns yields empty art.
    CHECK(image::render_ascii(sq, spec(0)).empty());
  }
  // Real pixel size with the default 8x18 px cell: a 174x80 image takes
  // 22 x 5 cells; 200x100 fits 80 columns as 25 x 6; 1000x500 is shrunk to
  // 80 columns and 18 rows. -dump/HTML use this path.
  {
    const image::ArtSpec def;  // 8 x 18 px cells, 80 columns
    const image::Art logo = image::render_ascii(solid(174, 80, 128, 128, 128), def);
    CHECK(logo.cols == 22 && logo.rows == 5);
    const image::Art wide = image::render_ascii(solid(200, 100, 128, 128, 128), def);
    CHECK(wide.cols == 25 && wide.rows == 6);
    const image::Art huge = image::render_ascii(solid(1000, 500, 128, 128, 128), def);
    CHECK(huge.cols == 80 && huge.rows == 18);
    // A 10x100 image is 2 x 6 cells; max_rows=3 shrinks it to 1 x 3.
    image::Image tall = solid(10, 100, 128, 128, 128);
    const image::Art t = image::render_ascii(tall, def);
    CHECK(t.cols == 2 && t.rows == 6);
    image::ArtSpec lim = def;
    lim.max_rows = 3;
    const image::Art tf = image::render_ascii(tall, lim);
    CHECK(tf.cols == 1 && tf.rows == 3);
    // Display size in screen pixels (HTML width/height attributes) sets the
    // grid: an 87x40 px display area is 11 x 3 cells of 8 x 18 px.
    image::ArtSpec small = def;
    small.disp_w = 87;
    small.disp_h = 40;
    const image::Art sdisp = image::render_ascii(solid(174, 80, 128, 128, 128), small);
    CHECK(sdisp.cols == 11 && sdisp.rows == 3);
    image::ArtSpec none = def;
    none.max_cols = 0;
    CHECK(image::render_ascii(solid(174, 80, 128, 128, 128), none).empty());
  }
  // Braille art: all dark 2x4 becomes a single full braille cell plus newline.
  {
    image::Image black;
    black.width = 2;
    black.height = 4;
    black.rgba.assign(static_cast<size_t>(2 * 4 * 4), 0);
    for (size_t i = 3; i < black.rgba.size(); i += 4) black.rgba[i] = 255;
    EXPECT_STR(image::render_braille(black, 60), "\xE2\xA3\xBF\n");
    image::Image white = black;
    for (size_t i = 0; i < white.rgba.size(); i += 4) {
      white.rgba[i] = white.rgba[i + 1] = white.rgba[i + 2] = 255;
    }
    CHECK(image::render_braille(white, 60).empty());
    image::Image clear = black;
    for (size_t i = 3; i < clear.rgba.size(); i += 4) clear.rgba[i] = 0;
    CHECK(image::render_braille(clear, 60).empty());
  }
}

void test_page_png() {
  std::vector<uint8_t> raw;
  CHECK(image::decode_base64(kPng4x2B64, raw));
  const std::string png(raw.begin(), raw.end());

  // Sniffing: explicit mime, or a missing/generic type with the signature.
  CHECK(looks_like_image(png, "image/png"));
  CHECK(looks_like_image(png, "IMAGE/PNG; charset=binary"));
  CHECK(looks_like_image(png, ""));
  CHECK(looks_like_image(png, "application/octet-stream"));
  CHECK(!looks_like_image(png, "text/plain"));
  CHECK(!looks_like_image(png, "text/html"));
  CHECK(!looks_like_image("hello", ""));
  CHECK(looks_like_image("hello", "image/png"));  // wrong bytes, but mime says PNG

  // A valid PNG parses into pixels and braille text for --dump.
  {
    const PageContent pc = parse_page(png, "image/png");
    CHECK(pc.is_image && !pc.is_html && !pc.is_svg);
    CHECK(pc.image != nullptr && !pc.image->empty());
    CHECK(pc.image_error.empty());
    if (pc.image != nullptr) {
      CHECK(pc.image->width == 4 && pc.image->height == 2);
      EXPECT_STR(hex_rgba(*pc.image), "ff0000ffff0000ff0000ffff0000ffffff0000ffff0000ff0000ffff0000ffff");
    }
    // 4x2 dark pixels → two side-by-side cells, each with top+bottom dots.
    CHECK(!pc.text.empty());
    CHECK(utf8_valid(pc.text));
  }
  {
    const PageContent sniffed = parse_page(png, "");
    CHECK(sniffed.is_image && sniffed.image != nullptr && sniffed.image_error.empty());
    const PageContent octet = parse_page(png, "application/octet-stream");
    CHECK(octet.is_image && octet.image != nullptr);
  }
  // A non-image Content-Type keeps the raw bytes.
  {
    const PageContent plain = parse_page(png, "text/plain");
    CHECK(!plain.is_image && !plain.is_html && !plain.is_svg && plain.image == nullptr);
    CHECK(plain.text.empty());
  }
  // Broken PNG bodies keep is_image, have no image and explain the failure.
  {
    const PageContent notpng = parse_page("hello", "image/png");
    CHECK(notpng.is_image && notpng.image == nullptr && notpng.text.empty());
    EXPECT_STR(notpng.image_error, "unknown image format");
    const PageContent corrupt = parse_page(png.substr(0, png.size() - 20), "image/png");
    CHECK(corrupt.is_image && corrupt.image == nullptr && corrupt.text.empty());
    CHECK(!corrupt.image_error.empty());
  }
  // A real 1x2 red/blue PNG yields two braille dots in one cell.
  {
    std::vector<uint8_t> r2;
    CHECK(image::decode_base64(kPng1x2B64, r2));
    const std::string one(r2.begin(), r2.end());
    const PageContent pc = parse_page(one, "image/png");
    CHECK(pc.is_image && pc.image != nullptr);
    EXPECT_STR(hex_rgba(*pc.image), "ff0000ff0000ffff");
    EXPECT_STR(pc.text, "\xE2\xA0\x83\n");  // U+2803
  }
}

// ------------------------------------------------------------------ CSS + layout

RenderedPage layout_html(const std::string& html, PageState& state, const std::string& base, int width) {
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  return layout_document(pc.doc, state, base, width);
}

std::string trimmed(std::string s) {
  while (!s.empty() && s.back() == ' ') s.pop_back();
  size_t a = 0;
  while (a < s.size() && s[a] == ' ') ++a;
  return s.substr(a);
}

const PageRun* find_run(const RenderedPage& rp, std::string_view needle, int line = -1) {
  for (size_t li = 0; li < rp.lines.size(); ++li) {
    if (line >= 0 && static_cast<int>(li) != line) continue;
    for (const PageRun& r : rp.lines[li].runs) {
      if (r.text.find(needle) != std::string::npos) return &r;
    }
  }
  return nullptr;
}

int control_index(const RenderedPage& rp, std::string_view name) {
  for (size_t i = 0; i < rp.controls.size(); ++i) {
    if (rp.controls[i].name == name) return static_cast<int>(i);
  }
  return -1;
}

int xterm_rgb(int r, int g, int b) { return rgb_to_xterm(r, g, b); }

void test_css_colors() {
  btui::term::Color c;
  CHECK(rgb_to_xterm(255, 0, 0) == xterm_rgb(255, 0, 0));
  CHECK(rgb_to_xterm(0, 255, 0) == xterm_rgb(0, 255, 0));
  CHECK(rgb_to_xterm(0, 0, 255) == xterm_rgb(0, 0, 255));
  CHECK(rgb_to_xterm(255, 255, 255) == 15);  // the ANSI palette is searched too
  CHECK(rgb_to_xterm(0, 0, 0) == 0);
  CHECK(parse_css_color("#ff0000", c) && c.v == xterm_rgb(255, 0, 0));
  CHECK(parse_css_color("#f00", c) && c.v == xterm_rgb(255, 0, 0));
  CHECK(parse_css_color("#00FF00", c) && c.v == xterm_rgb(0, 255, 0));
  CHECK(parse_css_color("rgb(0, 0, 255)", c) && c.v == xterm_rgb(0, 0, 255));
  CHECK(parse_css_color("rgba(255, 0, 0, 0.5)", c) && c.v == xterm_rgb(255, 0, 0));
  CHECK(parse_css_color("red", c) && c.v == xterm_rgb(255, 0, 0));
  CHECK(parse_css_color(" Blue ", c) && c.v == xterm_rgb(0, 0, 255));
  CHECK(parse_css_color("green", c) && c.v == rgb_to_xterm(0, 128, 0));
  CHECK(parse_css_color("rebeccapurple", c) && c.v == rgb_to_xterm(102, 51, 153));
  CHECK(parse_css_color("transparent", c) && c.v == -1);
  // Invalid values are reported rather than guessed.
  CHECK(!parse_css_color("notacolor", c));
  CHECK(!parse_css_color("#12", c));
  CHECK(!parse_css_color("", c));
}

void test_css_declarations() {
  StylePatch p;
  parse_declarations(
      "color: #ff0000; background-color: blue; font-weight: bold; font-style: italic; "
      "text-decoration: underline; display: none; visibility: hidden; text-align: center; "
      "white-space: pre; padding-left: 1em; margin-left: 2ch; text-indent: 1em; "
      "--custom: 3; bogus: 2; list-style: none",
      p);
  CHECK(p.fg && p.fg->v == xterm_rgb(255, 0, 0));
  CHECK(p.bg && p.bg->v == xterm_rgb(0, 0, 255));
  CHECK(p.bold && *p.bold);
  CHECK(p.italic && *p.italic);
  CHECK(p.underline && *p.underline);
  CHECK(p.display && *p.display == Display::None);
  CHECK(p.visible && !*p.visible);
  CHECK(p.align && *p.align == TextAlign::Center);
  CHECK(p.white_space && *p.white_space == 1);
  CHECK(p.padding_left && *p.padding_left == 2);
  CHECK(p.margin_left && *p.margin_left == 2);
  CHECK(p.text_indent && *p.text_indent == 2);
  CHECK(p.list_none && *p.list_none);
  CHECK(!patch_empty(p));

  ComputedStyle st = root_style();
  CHECK(st.fg.v == -1 && st.bg.v == -1);
  p.apply_to(st);
  CHECK(st.display == Display::None);
  CHECK(!st.visible);
  CHECK(st.bold && st.italic && st.underline);
  CHECK(st.fg.v == xterm_rgb(255, 0, 0) && st.bg.v == xterm_rgb(0, 0, 255));
  CHECK(st.align == TextAlign::Center);
  CHECK(st.pre_space && !st.nowrap);
  CHECK(st.indent == 4);
  CHECK(st.text_indent == 2);
  CHECK(st.list_none);

  // A later patch overrides earlier properties but keeps the rest.
  StylePatch q;
  parse_declarations("color: blue; font-weight: normal; display: inline; white-space: nowrap; margin-top: 1em", q);
  q.apply_to(st);
  CHECK(st.fg.v == xterm_rgb(0, 0, 255));
  CHECK(!st.bold && st.italic);
  CHECK(st.display == Display::Inline);
  CHECK(!st.pre_space && st.nowrap);
  CHECK(st.margin_before == 1);

  // Shorthands and defaults.
  StylePatch r;
  parse_declarations("margin: 1em 0 2em 3em; padding: 0 0 0 2ch; color: red !important", r);
  CHECK(r.margin_before && *r.margin_before == 1);
  CHECK(r.margin_after && *r.margin_after == 1);
  CHECK(r.margin_left && *r.margin_left == 6);
  CHECK(r.padding_left && *r.padding_left == 2);
  CHECK(r.fg && r.fg->v == xterm_rgb(255, 0, 0));

  StylePatch empty;
  CHECK(patch_empty(empty));
  parse_declarations("unknown: value; color: #zzzzzz", empty);
  CHECK(patch_empty(empty));
}

void test_css_selectors() {
  const PageContent pc = parse_page(
      "<!doctype html><html><body><div id=\"x\" class=\"b\"><p class=\"a\">one</p>"
      "<p>two</p><section><p>three</p></section></div><span>s</span></body></html>",
      "text/html");
  const Node* html_el = find_first(pc.doc.root.get(), "html");
  const Node* body_el = find_first(pc.doc.root.get(), "body");
  const Node* div_el = find_first(pc.doc.root.get(), "div");
  const Node* p1 = find_first(div_el, "p");
  const Node* sec_el = find_first(div_el, "section");
  const Node* p3 = find_first(sec_el, "p");
  const Node* span_el = find_first(pc.doc.root.get(), "span");
  CHECK(html_el && body_el && div_el && p1 && sec_el && p3 && span_el);
  if (!(html_el && body_el && div_el && p1 && sec_el && p3 && span_el)) return;

  StyleSheet sheet;
  sheet.add_css(
      "p { color: red; } .a { font-weight: bold; } #x { text-align: center; } "
      "div > p { text-decoration: underline; } div p { font-style: italic; } "
      "p.a, span { color: blue; } * { margin-top: 1em; } "
      "a:hover { color: green; } p::before { content: 'x'; } "
      "[class~=\"b\"] { background-color: #00ff00; } "
      "p[class=\"a\"] { text-indent: 1em; }");
  // Universal, child and descendant selectors, plus pseudo-class rules skipped.
  ComputedStyle root = root_style();
  ComputedStyle st_div = ua_style(*html_el, root);
  st_div = ua_style(*body_el, st_div);
  st_div = ua_style(*div_el, st_div);
  sheet.apply(*div_el, st_div);
  CHECK(st_div.align == TextAlign::Center);
  CHECK(st_div.margin_before == 1);
  CHECK(st_div.bg.v == xterm_rgb(0, 255, 0));  // [class~="b"]

  ComputedStyle st1 = ua_style(*p1, st_div);
  sheet.apply(*p1, st1);
  CHECK(st1.bold);             // .a
  CHECK(st1.italic);           // div p
  CHECK(st1.underline);        // div > p
  CHECK(st1.fg.v == xterm_rgb(0, 0, 255));       // p.a (class beats tag, and the later rule)
  CHECK(st1.align == TextAlign::Center);  // inherited from #x
  CHECK(st1.text_indent == 2); // p[class="a"]

  ComputedStyle st3 = ua_style(*p3, st_div);
  sheet.apply(*p3, st3);
  CHECK(!st3.bold);
  CHECK(st3.italic);           // div p matches at any depth
  CHECK(!st3.underline);       // div > p does not match a grandchild
  CHECK(st3.fg.v == xterm_rgb(255, 0, 0));      // plain p rule

  ComputedStyle st_span = ua_style(*span_el, st_div);
  sheet.apply(*span_el, st_span);
  CHECK(st_span.fg.v == xterm_rgb(0, 0, 255));   // span { color: blue }

  // Specificity: an id beats a class; equal specificity uses source order.
  StyleSheet s2;
  s2.add_css("p { color: red; } p { color: blue; } #i { color: green; } .c { color: #ff0000; }");
  ComputedStyle t = ua_style(*p1, root_style());
  s2.apply(*p1, t);
  CHECK(t.fg.v == xterm_rgb(0, 0, 255));

  // An inline style attribute patch beats any sheet rule.
  StylePatch inline_p;
  parse_declarations("color: #ff0000", inline_p);
  inline_p.apply_to(t);
  CHECK(t.fg.v == xterm_rgb(255, 0, 0));

  // Hidden attribute and head elements are display:none by UA style.
  const PageContent hd = parse_page("<style>p{color:red}</style><p hidden>x</p><p>y</p>", "text/html");
  const Node* hp = find_first(hd.doc.root.get(), "p");
  CHECK(hp != nullptr);
  if (hp != nullptr) {
    ComputedStyle hs = ua_style(*hp, root_style());
    CHECK(hs.display == Display::None);
  }

  // collect_style_sheets picks up screen/all sheets only.
  StyleSheet col;
  const PageContent sp = parse_page(
      "<style>p { color: red }</style><style media=\"print\">p { color: blue }</style>"
      "<style media=\"screen\">p { font-weight: bold }</style><p>x</p>",
      "text/html");
  collect_style_sheets(sp.doc, col);
  CHECK(col.rule_count() == 2);
}

void test_layout_styles() {
  PageState state;
  const RenderedPage rp = layout_html(
      "<!doctype html><html><head><style>.gone { display: none; } .c { color: #ff0000; } #h { display: none; }"
      " ul.none { list-style: none; }</style></head><body>"
      "<p style=\"color: blue\">plain <b>bold</b> <i>it</i> <u>un</u> <a href=\"/x\">link</a> "
      "<span class=c>red</span> <span class=gone>gone</span></p>"
      "<p id=h>hidden para</p><p hidden>attr hidden</p><ul class=none><li>nobullet</ul></body></html>",
      state, "http://example.com/dir/page.html", 80);
  EXPECT_STR(trimmed(line_text(rp.lines[0])), "plain bold it un link red");
  const std::string all = line_text(rp.lines[0]) + "\n" + trimmed(line_text(rp.lines[2]));
  CHECK(all.find("gone") == std::string::npos);
  CHECK(all.find("hidden para") == std::string::npos);
  CHECK(all.find("attr hidden") == std::string::npos);
  CHECK(all.find("nobullet") != std::string::npos);
  bool bullet = false;
  for (const PageLine& l : rp.lines) {
    if (line_text(l).find("\xE2\x80\xA2") != std::string::npos) bullet = true;
  }
  CHECK(!bullet);

  const PageRun* plain = find_run(rp, "plain", 0);
  const PageRun* bold = find_run(rp, "bold", 0);
  const PageRun* it = find_run(rp, "it", 0);
  const PageRun* un = find_run(rp, "un", 0);
  const PageRun* link = find_run(rp, "link", 0);
  const PageRun* red = find_run(rp, "red", 0);
  CHECK(plain && bold && it && un && link && red);
  if (!(plain && bold && it && un && link && red)) return;
  CHECK(plain->style.fg.v == xterm_rgb(0, 0, 255));  // inline style="color: blue"
  CHECK(!plain->style.bold);
  CHECK(plain->link == -1 && plain->control == -1);
  CHECK(bold->style.bold && bold->style.fg.v == xterm_rgb(0, 0, 255));
  CHECK(it != nullptr && !it->style.bold);
  CHECK(un->style.underline);
  CHECK(link->style.underline && link->link == 0);
  CHECK(red->style.fg.v == xterm_rgb(255, 0, 0));
  CHECK(rp.links.size() == 1 && rp.links[0].resolved == "http://example.com/x");
}

void test_layout_wrap_align() {
  PageState st;
  {
    const RenderedPage rp = layout_html(
        "<p>aaa bbb ccc ddd eee fff ggg hhh</p>", st, "http://example.com/", 21);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(rp.lines[0])), "aaa bbb ccc ddd eee");
      EXPECT_STR(trimmed(line_text(rp.lines[1])), "fff ggg hhh");
      CHECK(line_width(rp.lines[0]) <= 21 && line_width(rp.lines[1]) <= 21);
    }
  }
  {
    // Long words stay unbroken; wrapping happens at spaces.
    const RenderedPage rp = layout_html("<p>supercalifragilistic word</p>", st, "http://example.com/", 10);
    CHECK(rp.lines.size() >= 3);
    if (rp.lines.size() >= 3) {
      // A word wider than the column is broken across lines, never dropped.
      EXPECT_STR(line_text(rp.lines[0]) + line_text(rp.lines[1]), "supercalifragilistic");
      EXPECT_STR(trimmed(line_text(rp.lines[2])), "word");
      CHECK(line_width(rp.lines[0]) <= 10 && line_width(rp.lines[1]) <= 10);
    }
  }
  {
    // overflow-wrap: break-word (used by docs.python.org) must still prefer
    // breaks at spaces and only split a word when it cannot fit on its own.
    PageState ps;
    const RenderedPage rp = layout_html(
        "<!doctype html><head><style>.doc{width:12ch;overflow-wrap:break-word}</style></head>"
        "<body><div class=\"doc\">alpha beta gamma</div></body>", ps, "http://example.com/", 12);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(rp.lines[0])), "alpha beta");
      EXPECT_STR(trimmed(line_text(rp.lines[1])), "gamma");
    }
    // overflow-wrap: anywhere still breaks greedily inside words.
    const RenderedPage anywhere = layout_html(
        "<!doctype html><head><style>.doc{width:12ch;overflow-wrap:anywhere}</style></head>"
        "<body><div class=\"doc\">alpha beta gamma</div></body>", ps, "http://example.com/", 12);
    CHECK(anywhere.lines.size() >= 2);
    if (anywhere.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(anywhere.lines[0])), "alpha beta g");
      EXPECT_STR(trimmed(line_text(anywhere.lines[1])), "amma");
    }
    // word-break: break-all stays greedy when overflow-wrap: break-word is
    // also set; word-break: break-word alone prefers space wrapping.
    const RenderedPage combined = layout_html(
        "<!doctype html><head><style>.doc{width:12ch;word-break:break-all;overflow-wrap:break-word}"
        "</style></head><body><div class=\"doc\">alpha beta gamma</div></body>",
        ps, "http://example.com/", 12);
    CHECK(combined.lines.size() >= 2);
    if (combined.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(combined.lines[0])), "alpha beta g");
      EXPECT_STR(trimmed(line_text(combined.lines[1])), "amma");
    }
    const RenderedPage legacy = layout_html(
        "<!doctype html><head><style>.doc{width:12ch;word-break:break-word}</style></head>"
        "<body><div class=\"doc\">alpha beta gamma</div></body>",
        ps, "http://example.com/", 12);
    CHECK(legacy.lines.size() >= 2);
    if (legacy.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(legacy.lines[0])), "alpha beta");
      EXPECT_STR(trimmed(line_text(legacy.lines[1])), "gamma");
    }
  }
  {
    const RenderedPage rp = layout_html(
        "<p style=\"text-align:center\">mid</p><p style=\"text-align: right\">end</p>", st,
        "http://example.com/", 21);
    EXPECT_STR(line_text(rp.lines[0]), "         mid");
    EXPECT_STR(line_text(rp.lines[2]), "                  end");
  }
  {
    // white-space: nowrap must not align or size a line to the huge internal
    // wrapping width; right/centre alignment stays inside the real box.
    const RenderedPage rp = layout_html(
        "<!doctype html><head><style>"
        ".a{width:20ch;white-space:nowrap;text-align:right;background:#ff0000}"
        ".b{width:20ch;white-space:nowrap;text-align:center}"
        "</style></head><body><div class=\"a\">end</div><div class=\"b\">mid</div></body>",
        st, "http://example.com/", 20);
    CHECK(rp.content_width <= 20);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(rp.lines[0])), "end");
      EXPECT_STR(trimmed(line_text(rp.lines[1])), "mid");
      CHECK(line_width(rp.lines[0]) <= 20);
      CHECK(line_width(rp.lines[1]) <= 20);
      EXPECT_STR(line_text(rp.lines[0]), "                 end");
      EXPECT_STR(line_text(rp.lines[1]), "        mid");
    }
  }
  {
    // Presentational hint: the align attribute on old pages.
    const RenderedPage rp = layout_html(
        "<div align=\"center\">mid</div><p align=right>end</p><p align=left>left</p>", st,
        "http://example.com/", 21);
    std::vector<std::string> rows;
    for (const auto& l : rp.lines) {
      const std::string t = line_text(l);
      if (!t.empty()) rows.push_back(t);
    }
    CHECK(rows.size() == 3);
    if (rows.size() == 3) {
      EXPECT_STR(rows[0], "         mid");
      EXPECT_STR(rows[1], "                  end");
      EXPECT_STR(rows[2], "left");
    }
  }
  {
    const RenderedPage rp = layout_html(
        "<div style=\"padding-left: 1em\">indented</div><p style=\"text-indent: 2em\">first line wraps here maybe more words</p>",
        st, "http://example.com/", 21);
    EXPECT_STR(line_text(rp.lines[0]), "  indented");
    EXPECT_STR(line_text(rp.lines[1]), "    first line wraps");
    EXPECT_STR(line_text(rp.lines[2]), "here maybe more words");
  }
  {
    const RenderedPage rp = layout_html(
        "<p>line1<br>line2</p><pre>  a  b\n    c</pre><p>p1</p><p>p2</p><div>d1</div><div>d2</div>", st,
        "http://example.com/", 40);
    EXPECT_STR(line_text(rp.lines[0]), "line1");
    EXPECT_STR(line_text(rp.lines[1]), "line2");
    EXPECT_STR(line_text(rp.lines[2]), "");
    EXPECT_STR(line_text(rp.lines[3]), "  a  b");
    EXPECT_STR(line_text(rp.lines[4]), "    c");
    // Paragraphs are separated by a blank line; plain divs are not.
    EXPECT_STR(line_text(rp.lines[5]), "");
    EXPECT_STR(line_text(rp.lines[6]), "p1");
    CHECK(rp.lines.size() >= 12);
    if (rp.lines.size() >= 12) {
      EXPECT_STR(line_text(rp.lines[7]), "");
      EXPECT_STR(line_text(rp.lines[8]), "p2");
      EXPECT_STR(line_text(rp.lines[9]), "");
      EXPECT_STR(line_text(rp.lines[10]), "d1");
      EXPECT_STR(line_text(rp.lines[11]), "d2");
    }
  }
  {
    // Display widths: wide characters count as two cells, combining = zero.
    PageLine pl;
    PageRun r;
    r.text = "\xE4\xB8\xAD\xE6\x96\x87 ab";
    pl.runs.push_back(r);
    CHECK(line_text(pl) == "\xE4\xB8\xAD\xE6\x96\x87 ab");
    // Wide characters take two cells, but wcwidth depends on the locale.
    const char* prev = std::setlocale(LC_CTYPE, nullptr);
    const std::string saved = prev != nullptr ? prev : "C";
    std::setlocale(LC_CTYPE, "C.UTF-8");
    if (btui::term::char_width(0x4E2D) == 2) CHECK(line_width(pl) == 7);
    std::setlocale(LC_CTYPE, saved.c_str());
  }
}

void test_layout_lists_tables() {
  PageState st;
  {
    const RenderedPage rp = layout_html(
        "<ol start=\"3\"><li>three<li>four</ol><ul><li>one</ul>", st, "http://example.com/", 40);
    EXPECT_STR(trimmed(line_text(rp.lines[0])), "3. three");
    EXPECT_STR(trimmed(line_text(rp.lines[1])), "4. four");
    EXPECT_STR(trimmed(line_text(rp.lines[3])), "\xE2\x80\xA2 one");
    // Nested list items indent past the parent's marker column.
    const RenderedPage nested = layout_html(
        "<ul><li>outer<ul><li>inner</ul><li>next</ul>", st, "http://example.com/", 40);
    const std::string outer_raw = line_text(nested.lines[0]);
    const std::string inner_raw = line_text(nested.lines[1]);
    const std::string next_raw = line_text(nested.lines[2]);
    EXPECT_STR(trimmed(outer_raw), "\xE2\x80\xA2 outer");
    const size_t outer_pos = outer_raw.find("\xE2\x80\xA2 outer");
    // Nested unordered lists use the circle marker, then squares.
    EXPECT_STR(trimmed(inner_raw), "\xE2\x97\xA6 inner");
    const size_t inner_pos = inner_raw.find("\xE2\x97\xA6 inner");
    CHECK(outer_pos != std::string::npos && inner_pos != std::string::npos && inner_pos > outer_pos);
    // "next" is a sibling of "outer", so its marker aligns with outer's.
    CHECK(next_raw.find("\xE2\x80\xA2 next") == outer_pos);
  }
  {
    const RenderedPage rp = layout_html(
        "<table><caption>Cap</caption><tr><th>N<th>Value<tr><td>alpha<td>1<tr><td>bb<td>22</table>",
        st, "http://example.com/", 40);
    bool found_cap = false;
    int hdr = -1;
    for (size_t i = 0; i < rp.lines.size(); ++i) {
      const std::string t = line_text(rp.lines[i]);
      if (trimmed(t) == "Cap") {
        found_cap = true;
        EXPECT_STR(t, "                  Cap");
      }
      if (t.find("Value") != std::string::npos) hdr = static_cast<int>(i);
    }
    CHECK(found_cap);
    CHECK(hdr >= 0);
    if (hdr >= 0 && hdr + 2 < static_cast<int>(rp.lines.size())) {
      const std::string h = line_text(rp.lines[static_cast<size_t>(hdr)]);
      const std::string a = line_text(rp.lines[static_cast<size_t>(hdr) + 1]);
      const std::string b = line_text(rp.lines[static_cast<size_t>(hdr) + 2]);
      EXPECT_STR(h, "   N      Value");
      EXPECT_STR(a, " alpha    1");
      EXPECT_STR(b, " bb       22");
      CHECK(h.find("N") == a.find("alpha") + 2);  // th is centred over its column
      CHECK(h.find("Value") == a.find("1") && a.find("1") == b.find("22"));
    }
  }
}

void test_layout_links() {
  PageState st;
  const RenderedPage rp = layout_html(
      "<a href=\"/page2\">abs</a> <a href=\"page\">rel</a> <a href=\"https://other.test/x?q=1#f\">full</a> "
      "<a href=\"javascript:void(0)\">dead</a> <a href=\"\">empty</a> <a>no href</a>",
      st, "http://example.com/dir/page.html", 100);
  CHECK(rp.links.size() == 4);
  if (rp.links.size() == 4) {
    EXPECT_STR(rp.links[0].href, "/page2");
    EXPECT_STR(rp.links[0].resolved, "http://example.com/page2");
    EXPECT_STR(rp.links[1].href, "page");
    EXPECT_STR(rp.links[1].resolved, "http://example.com/dir/page");
    EXPECT_STR(rp.links[2].resolved, "https://other.test/x?q=1#f");
    EXPECT_STR(rp.links[3].href, "javascript:void(0)");
    EXPECT_STR(rp.links[3].resolved, "");
  }
  const PageRun* abs_run = find_run(rp, "abs");
  const PageRun* full_run = find_run(rp, "full");
  const PageRun* nohref = find_run(rp, "no href");
  const PageRun* empty = find_run(rp, "empty");
  CHECK(empty && empty->link == -1 && !empty->style.underline);  // an empty href is not a link
  CHECK(abs_run && abs_run->link == 0 && abs_run->style.underline);
  CHECK(full_run && full_run->link == 2 && full_run->style.underline);
  CHECK(nohref && nohref->link == -1 && !nohref->style.underline);
}

void test_layout_controls() {
  const std::string html =
      "<!doctype html><html><body><form action=\"/echo\" method=\"get\">"
      "<input type=\"text\" name=\"q\" value=\"hi\" placeholder=\"type\">"
      "<input type=\"password\" name=\"pw\" value=\"secret\">"
      "<input type=\"checkbox\" name=\"c\" value=\"yes\">"
      "<input type=\"radio\" name=\"r\" value=\"1\" checked>"
      "<input type=\"radio\" name=\"r\" value=\"2\">"
      "<select name=\"s\"><option value=\"one\">One</option>"
      "<option value=\"two\" selected>Two</option><option value=\"three\">Three</option></select>"
      "<textarea name=\"t\">line1\nline2</textarea>"
      "<input type=\"submit\" name=\"go\" value=\"Go\">"
      "<button type=\"reset\">Clear</button>"
      "<input type=\"hidden\" name=\"h\" value=\"7\">"
      "<input type=\"text\" name=\"d\" value=\"off\" disabled>"
      "</form><form action=\"https://other.test/save\" method=\"post\"></form></body></html>";
  PageState st;
  RenderedPage rp = layout_html(html, st, "http://example.com/dir/form.html", 100);

  CHECK(rp.forms.size() == 2);
  if (rp.forms.size() == 2) {
    EXPECT_STR(rp.forms[0].action, "/echo");
    EXPECT_STR(rp.forms[0].resolved_action, "http://example.com/echo");
    EXPECT_STR(rp.forms[0].method, "get");
    EXPECT_STR(rp.forms[1].resolved_action, "https://other.test/save");
    EXPECT_STR(rp.forms[1].method, "post");
  }
  CHECK(rp.controls.size() == 11);
  if (rp.controls.size() != 11) return;
  CHECK(st.values.size() == 11);

  const ControlInfo& q = rp.controls[0];
  CHECK(q.kind == ControlInfo::Kind::Text);
  EXPECT_STR(q.name, "q");
  EXPECT_STR(q.placeholder, "type");
  EXPECT_STR(q.default_text, "hi");
  CHECK(q.form == 0 && !q.disabled);
  CHECK(rp.controls[1].kind == ControlInfo::Kind::Password);
  EXPECT_STR(rp.controls[1].default_text, "secret");
  CHECK(rp.controls[2].kind == ControlInfo::Kind::Checkbox && rp.controls[2].value == "yes");
  CHECK(!rp.controls[2].default_checked);
  CHECK(rp.controls[3].kind == ControlInfo::Kind::Radio && rp.controls[3].default_checked);
  CHECK(rp.controls[4].kind == ControlInfo::Kind::Radio && !rp.controls[4].default_checked);
  const ControlInfo& sel = rp.controls[5];
  CHECK(sel.kind == ControlInfo::Kind::Select);
  CHECK(sel.options.size() == 3 && sel.option_values.size() == 3);
  if (sel.options.size() == 3 && sel.option_values.size() == 3) {
    EXPECT_STR(sel.options[0], "One");
    EXPECT_STR(sel.options[1], "Two");
    EXPECT_STR(sel.option_values[1], "two");
    CHECK(sel.default_selected == 1);
  }
  const ControlInfo& ta = rp.controls[6];
  CHECK(ta.kind == ControlInfo::Kind::Textarea);
  EXPECT_STR(ta.default_text, "line1\nline2");
  CHECK(rp.controls[7].kind == ControlInfo::Kind::Submit && rp.controls[7].value == "Go" && rp.controls[7].name == "go");
  CHECK(rp.controls[8].kind == ControlInfo::Kind::Reset && rp.controls[8].value == "Clear");
  CHECK(rp.controls[9].kind == ControlInfo::Kind::Hidden && rp.controls[9].name == "h");
  EXPECT_STR(rp.controls[9].default_text, "7");
  CHECK(rp.controls[10].kind == ControlInfo::Kind::Text && rp.controls[10].disabled);
  CHECK(rp.controls[10].form == 0);

  // Initial state mirrors the markup defaults.
  EXPECT_STR(st.values[0].text, "hi");
  CHECK(st.values[0].caret == 2);  // starts at the end of "hi"
  EXPECT_STR(st.values[1].text, "secret");
  CHECK(!st.values[2].checked);
  CHECK(st.values[3].checked && !st.values[4].checked);
  CHECK(st.values[5].selected == 1);
  EXPECT_STR(st.values[6].text, "line1\nline2");
  CHECK(st.focus == -1);

  // Controls render as widgets using the state values; hidden ones draw nothing.
  std::string text;
  for (const PageLine& l : rp.lines) text += line_text(l) + "\n";
  CHECK(text.find("[hi                  ]") != std::string::npos);
  CHECK(text.find("[\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2              ]") != std::string::npos);
  CHECK(text.find("secret") == std::string::npos);
  CHECK(text.find("[ ]") != std::string::npos);
  CHECK(text.find("(\xE2\x80\xA2)") != std::string::npos);  // only the checked radio
  CHECK(text.find("( )") != std::string::npos);
  CHECK(text.find("[ Two \xE2\x96\xBE ]") != std::string::npos);
  CHECK(text.find("[ line1 ") != std::string::npos);
  CHECK(text.find("[ line2 ") != std::string::npos);
  CHECK(text.find("[ Go ]") != std::string::npos);
  CHECK(text.find("[ Clear ]") != std::string::npos);
  CHECK(text.find("[off                 ]") != std::string::npos);
  CHECK(text.find(" 7 ") == std::string::npos);  // hidden input value is not drawn

  // Editing state changes what the next layout shows.
  st.values[0].text = "bye";
  st.values[2].checked = true;
  st.values[4].checked = true;
  st.values[3].checked = false;
  st.values[5].selected = 2;
  st.values[6].text = "edited";
  rp = layout_html(html, st, "http://example.com/dir/form.html", 100);
  text.clear();
  for (const PageLine& l : rp.lines) text += line_text(l) + "\n";
  CHECK(text.find("[bye                 ]") != std::string::npos);
  CHECK(text.find("[x]") != std::string::npos);
  CHECK(text.find("( )(\xE2\x80\xA2)") != std::string::npos);  // the second radio is now checked
  CHECK(text.find("[ Three \xE2\x96\xBE ]") != std::string::npos);
  CHECK(text.find("[ edited ") != std::string::npos);
  CHECK(text.find("[hi                  ]") == std::string::npos);

  // Focused text field: exactly one caret run, inside the field's box.
  const int qi = control_index(rp, "q");
  CHECK(qi == 0);
  st.focus = qi;
  st.values[0].caret = 1;
  rp = layout_html(html, st, "http://example.com/dir/form.html", 100);
  int carets = 0;
  std::string caret_text;
  for (const PageLine& l : rp.lines) {
    for (const PageRun& r : l.runs) {
      if (r.caret) {
        ++carets;
        caret_text = r.text;
        CHECK(r.control == qi && r.field_text && r.widget);
      }
    }
  }
  CHECK(carets == 1);
  EXPECT_STR(caret_text, "y");  // caret is on the second character of "bye"

  // The field keeps its width when focused and the caret sits at the end.
  st.values[0].caret = 3;
  rp = layout_html(html, st, "http://example.com/dir/form.html", 100);
  carets = 0;
  for (const PageLine& l : rp.lines) {
    for (const PageRun& r : l.runs) {
      if (r.caret) {
        ++carets;
        CHECK(r.control == qi && r.text == " ");
      }
    }
  }
  CHECK(carets == 1);
  text.clear();
  for (const PageLine& l : rp.lines) text += line_text(l) + "\n";
  CHECK(text.find("[bye                 ]") != std::string::npos);

  // Focused textarea: the caret lands on the right row and character.
  const int ti = control_index(rp, "t");
  st.focus = ti;
  st.values[6].text = "line1\nline2";
  st.values[6].caret = 8;  // 'n' of "line2"
  rp = layout_html(html, st, "http://example.com/dir/form.html", 100);
  carets = 0;
  for (const PageLine& l : rp.lines) {
    for (const PageRun& r : l.runs) {
      if (r.caret) {
        ++carets;
        CHECK(r.control == ti && r.text == "n");
      }
    }
  }
  CHECK(carets == 1);

  // A focused empty field shows a blank editable cell for the caret.
  PageState st2;
  const RenderedPage empty_rp = layout_html(
      "<form action=\"/e\"><input type=\"text\" name=\"e\" value=\"\"></form>", st2, "http://example.com/", 60);
  CHECK(!empty_rp.controls.empty() && empty_rp.controls[0].kind == ControlInfo::Kind::Text);
  st2.focus = 0;
  st2.values[0].caret = 0;
  const RenderedPage focused_empty = layout_html(
      "<form action=\"/e\"><input type=\"text\" name=\"e\" value=\"\"></form>", st2, "http://example.com/", 60);
  int empty_carets = 0;
  for (const PageLine& l : focused_empty.lines) {
    for (const PageRun& r : l.runs) {
      if (r.caret) {
        ++empty_carets;
        CHECK(r.control == 0 && r.text == " ");
      }
    }
  }
  CHECK(empty_carets == 1);
  CHECK(line_width(focused_empty.lines[0]) >= 12);
}

void test_layout_html_legacy() {
  PageState st;
  {
    // <base href> resolves relative links and form actions; the first base
    // wins, and an empty form action still submits to the document's own URL.
    const RenderedPage rp = layout_html(
        "<!doctype html><html><head><base href=\"http://example.org/sub/\"><base href=\"http://second.test/\"></head>"
        "<body><a href=\"doc.html\">link</a><form action=\"find\"></form><form></form></body></html>",
        st, "http://example.com/dir/page.html", 80);
    CHECK(rp.links.size() == 1);
    if (rp.links.size() == 1) EXPECT_STR(rp.links[0].resolved, "http://example.org/sub/doc.html");
    CHECK(rp.forms.size() == 2);
    if (rp.forms.size() == 2) {
      EXPECT_STR(rp.forms[0].resolved_action, "http://example.org/sub/find");
      EXPECT_STR(rp.forms[1].resolved_action, "http://example.com/dir/page.html");
    }
  }
  {
    // <isindex> renders its prompt and a 20-cell field in a GET form targeting
    // the document URL; the field is unnamed and submits as a raw query.
    const RenderedPage rp = layout_html(
        "<!doctype html><html><head><isindex prompt=\"Find:\"></head><body><p>after</p></body></html>",
        st, "http://example.com/search", 80);
    CHECK(rp.forms.size() == 1);
    if (rp.forms.size() == 1) {
      CHECK(rp.forms[0].raw_query);
      EXPECT_STR(rp.forms[0].resolved_action, "http://example.com/search");
      EXPECT_STR(rp.forms[0].method, "get");
    }
    CHECK(rp.controls.size() == 1);
    if (rp.controls.size() == 1) {
      CHECK(rp.controls[0].kind == ControlInfo::Kind::Text);
      EXPECT_STR(rp.controls[0].name, "");
      CHECK(rp.controls[0].form == 0);
    }
    EXPECT_STR(line_text(rp.lines[0]), "Find: [                    ]");
    CHECK(find_run(rp, "after") != nullptr);
  }
  {
    // MENU and DIR are unordered lists; OL still numbers its items.
    const RenderedPage rp = layout_html(
        "<menu><li>m1<li>m2</menu><dir><li>d1</dir><ol><li>o1</ol>", st, "http://example.com/", 40);
    EXPECT_STR(trimmed(line_text(rp.lines[0])), "\xE2\x80\xA2 m1");
    EXPECT_STR(trimmed(line_text(rp.lines[1])), "\xE2\x80\xA2 m2");
    EXPECT_STR(trimmed(line_text(rp.lines[3])), "\xE2\x80\xA2 d1");
    EXPECT_STR(trimmed(line_text(rp.lines[5])), "1. o1");
  }
  {
    // Nested unordered lists use the circle marker, then squares.
    const RenderedPage rp = layout_html(
        "<ul><li>a<ul><li>b<ul><li>c</ul></ul></ul>", st, "http://example.com/", 40);
    EXPECT_STR(trimmed(line_text(rp.lines[0])), "\xE2\x80\xA2 a");
    EXPECT_STR(trimmed(line_text(rp.lines[1])), "\xE2\x97\xA6 b");
    EXPECT_STR(trimmed(line_text(rp.lines[2])), "\xE2\x96\xAA c");
  }
  {
    // Headings are bold, not underlined.
    const RenderedPage rp = layout_html("<h1>One</h1><h2>Two</h2>", st, "http://example.com/", 40);
    const PageRun* h1 = find_run(rp, "One");
    const PageRun* h2 = find_run(rp, "Two");
    CHECK(h1 && h1->style.bold && !h1->style.underline);
    CHECK(h2 && h2->style.bold && !h2->style.underline);
  }
  {
    // size on text inputs and cols/rows on textareas set the widget box;
    // the defaults are 20 cells and 20 x 2.
    const RenderedPage rp = layout_html(
        "<input name=\"a\"><input name=\"b\" size=\"12\" value=\"x\">"
        "<textarea name=\"t\" cols=\"6\" rows=\"3\">hi</textarea>",
        st, "http://example.com/", 80);
    std::string text;
    for (const PageLine& l : rp.lines) text += line_text(l) + "\n";
    CHECK(text.find("[                    ]") != std::string::npos);
    CHECK(text.find("[x           ]") != std::string::npos);
    CHECK(text.find("[ hi     ]") != std::string::npos);
    int rows = 0;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        if (r.control == 2 && r.widget) {
          ++rows;
          break;
        }
      }
    }
    CHECK(rows == 3);
  }
}

// ------------------------------------------------------------------ GIF images

constexpr const char* kGifBasicB64 =
    "R0lGODdhBAACAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACwAAAAABAACAAAIDAABBBAwgMAAAQECAgA7";
constexpr const char* kGifBasicHex = "ff0000ff00ff00ff0000ffffffff00ff0a141effffff00ff0000ffff00ff00ff";
constexpr const char* kGifTransB64 =
    "R0lGODlhAgACAIEAAP8AAAD/AAAA////ACH5BAEAAAEALAAAAAACAAIAAAgHAAEEEDAgIAA7";
constexpr const char* kGifTransHex = "ff0000ff000000000000ffffffff00ff";
constexpr const char* kGifInterlaceB64 =
    "R0lGODdhBQAJAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACwAAAAABQAJAAAIGAABBBAwgIBAggYHFjy4UGFChAwfNkQYEAA7";
constexpr const char* kGifAnimB64 =
    "R0lGODlhBAACAIIAAP8AAAD/AAAA////AAoUHgAAAAAAAAAAACH/C05FVFNDQVBFMi4wAwEAAAAh+QQACgAAACwAAAAABAACAAAIDAABBBAwgMAAAQECAgAh+QQBCgAFACwAAAAABAACAIL/AAAA/wAAAP///wAKFB4AAAAAAAAAAAAICwAJFBgIIECBAQEBADs=";
constexpr const char* kGifAnimHex = "ff0000ff00ff00ff0000ffffffff00ff0a141effffff00ff0000ffff00ff00ff";
constexpr const char* kGifOffsetB64 =
    "R0lGODlhBAAEAIEAAP8AAAD/AAAAAAAAACwBAAEAAgACAIEAAP///wAAAAAAAAACA0igAAA7";
constexpr const char* kGifOffsetHex =
    "00000000000000000000000000000000"
    "000000000000ffffffff00ff00000000"
    "00000000ffff00ff0000ffff00000000"
    "00000000000000000000000000000000";

std::string base64_str(const char* b64) {
  std::vector<uint8_t> raw;
  CHECK(image::decode_base64(b64, raw));
  return std::string(raw.begin(), raw.end());
}

void test_gif_decode() {
  image::Image img;
  std::string err;

  // Signature sniffing.
  CHECK(image::looks_like_gif("GIF89a"));
  CHECK(image::looks_like_gif("GIF87a"));
  CHECK(!image::looks_like_gif("GIF90a"));
  CHECK(!image::looks_like_gif("GIF8"));

  // Basic 4x2 GIF87a with a global colour table.
  const std::string basic = base64_str(kGifBasicB64);
  {
    CHECK(image::decode_gif(basic, img, err));
    CHECK(err.empty());
    CHECK(img.width == 4 && img.height == 2);
    EXPECT_STR(hex_rgba(img), kGifBasicHex);
  }
  // Graphic Control Extension transparency: index 1 stays fully transparent.
  {
    CHECK(image::decode_gif(base64_str(kGifTransB64), img, err));
    CHECK(img.width == 2 && img.height == 2);
    EXPECT_STR(hex_rgba(img), kGifTransHex);
  }
  // Interlaced 5x9 GIF: deinterlaced rows must hold the 0..4 palette pattern.
  {
    CHECK(image::decode_gif(base64_str(kGifInterlaceB64), img, err));
    CHECK(img.width == 5 && img.height == 9);
    static const uint8_t kRow[5][4] = {
        {255, 0, 0, 255}, {0, 255, 0, 255}, {0, 0, 255, 255}, {255, 255, 0, 255}, {10, 20, 30, 255}};
    bool rows_ok = img.width == 5 && img.height == 9;
    for (int y = 0; rows_ok && y < img.height; ++y) {
      for (int x = 0; x < img.width; ++x) {
        const uint8_t* px = &img.rgba[(static_cast<size_t>(y) * 5 + static_cast<size_t>(x)) * 4];
        for (int k = 0; k < 4; ++k) {
          if (px[k] != kRow[x][k]) rows_ok = false;
        }
      }
    }
    CHECK(rows_ok);
  }
  // Animated GIF89a: only the first frame is decoded.
  {
    CHECK(image::decode_gif(base64_str(kGifAnimB64), img, err));
    CHECK(img.width == 4 && img.height == 2);
    EXPECT_STR(hex_rgba(img), kGifAnimHex);
  }
  // Frame smaller than the logical screen (offset 1,1 into a 4x4 canvas) with
  // its own local colour table: pixels outside the frame stay transparent.
  {
    CHECK(image::decode_gif(base64_str(kGifOffsetB64), img, err));
    CHECK(img.width == 4 && img.height == 4);
    EXPECT_STR(hex_rgba(img), kGifOffsetHex);
  }
  // Damaged files fail with a short reason and leave out empty.
  {
    CHECK(!image::decode_gif("hello", img, err));
    EXPECT_STR(err, "not a GIF file");
    CHECK(img.empty());
    CHECK(!image::decode_gif(basic.substr(0, 8), img, err));
    EXPECT_STR(err, "truncated file");
    CHECK(!image::decode_gif(basic.substr(0, basic.size() - 4), img, err));
    CHECK(!err.empty());
    CHECK(img.empty());
  }
  // Zero and oversized logical screens.
  {
    std::string zero = basic;
    zero[6] = '\0';
    zero[7] = '\0';
    CHECK(!image::decode_gif(zero, img, err));
    EXPECT_STR(err, "image too large");
    std::string huge = basic;
    huge[6] = static_cast<char>(0x28);
    huge[7] = static_cast<char>(0x23);  // 9000 wide
    CHECK(!image::decode_gif(huge, img, err));
    EXPECT_STR(err, "image too large");
    std::string many = basic;
    many[6] = static_cast<char>(0x40);
    many[7] = static_cast<char>(0x1f);  // 8000 x 8000 = 64M pixels, over the cap
    many[8] = static_cast<char>(0x40);
    many[9] = static_cast<char>(0x1f);
    CHECK(!image::decode_gif(many, img, err));
    EXPECT_STR(err, "image too large");
  }
  // No global or local colour table.
  {
    std::string gif = std::string("GIF89a", 6);
    gif += bytes({2, 0, 2, 0, 0x00, 0, 0});           // 2x2, no GCT
    gif += bytes({0x2C, 0, 0, 0, 0, 2, 0, 2, 0, 0});  // image 2x2, no LCT
    gif += bytes({2, 1, 0x00, 0, 0x3B});                // min code 2, empty block, trailer
    CHECK(!image::decode_gif(gif, img, err));
    EXPECT_STR(err, "missing palette");
  }
  // Screen descriptor followed immediately by the trailer: no image at all.
  {
    const std::string gif = std::string("GIF89a", 6) + bytes({1, 0, 1, 0, 0x00, 0, 0, 0x3B});
    CHECK(!image::decode_gif(gif, img, err));
    EXPECT_STR(err, "missing image data");
  }
  // Bad LZW stream (first code beyond the initial dictionary).
  {
    std::string gif = std::string("GIF89a", 6);
    gif += bytes({2, 0, 2, 0, 0x80, 0, 0});           // 2x2, 2-entry GCT
    gif += bytes({0, 0, 0, 255, 255, 255});            // black, white
    gif += bytes({0x2C, 0, 0, 0, 0, 2, 0, 2, 0, 0});  // image 2x2, no LCT
    gif += bytes({2, 1, 0xFF, 0, 0x3B});
    CHECK(!image::decode_gif(gif, img, err));
    EXPECT_STR(err, "corrupt image data");
  }
  // Palette index outside the colour table.
  {
    std::string gif = std::string("GIF89a", 6);
    gif += bytes({1, 0, 1, 0, 0x80, 0, 0});           // 1x1, 2-entry GCT
    gif += bytes({0, 0, 0, 255, 255, 255});            // black, white
    gif += bytes({0x2C, 0, 0, 0, 0, 1, 0, 1, 0, 0});  // image 1x1, no LCT
    gif += bytes({2, 1, 0x2B, 0, 0x3B});                // codes: literal 3, end
    CHECK(!image::decode_gif(gif, img, err));
    EXPECT_STR(err, "bad image data");
  }
  // Graphic Control Extension with a corrupt block size.
  {
    std::string gif = std::string("GIF89a", 6) + bytes({1, 0, 1, 0, 0x00, 0, 0});
    gif += bytes({0x21, 0xF9, 3, 0, 0, 0, 0});
    CHECK(!image::decode_gif(gif, img, err));
    EXPECT_STR(err, "corrupt image data");
  }
}

void test_image_decode() {
  image::Image img;
  std::string err;
  const std::string basic = base64_str(kGifBasicB64);
  const std::string png = base64_str(kPng1x2B64);

  // decode_image sniffs PNG vs GIF by signature.
  CHECK(image::decode_image(png, img, err));
  CHECK(img.width == 1 && img.height == 2);
  EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");
  CHECK(image::decode_image(basic, img, err));
  CHECK(img.width == 4 && img.height == 2);
  EXPECT_STR(hex_rgba(img), kGifBasicHex);
  CHECK(!image::decode_image("plain text", img, err));
  EXPECT_STR(err, "unknown image format");
  CHECK(img.empty());
  const std::string bad_gif = std::string("GIF89a", 6) + bytes({1, 0, 1, 0, 0x00, 0, 0});
  CHECK(!image::decode_image(bad_gif, img, err));
  EXPECT_STR(err, "truncated file");

  // data: URIs: PNG and GIF, base64 and percent-encoded payloads.
  CHECK(image::decode_image_data_uri(std::string("data:image/png;base64,") + kPng1x2B64, img, err));
  EXPECT_STR(hex_rgba(img), "ff0000ff0000ffff");
  CHECK(image::decode_image_data_uri(std::string("data:image/gif;base64,") + kGifBasicB64, img, err));
  EXPECT_STR(hex_rgba(img), kGifBasicHex);
  CHECK(image::decode_image_data_uri("DATA:IMAGE/GIF;BASE64," + std::string(kGifBasicB64), img, err));
  EXPECT_STR(hex_rgba(img), kGifBasicHex);
  CHECK(image::decode_image_data_uri("data:image/gif," + percent_encode(basic), img, err));
  EXPECT_STR(hex_rgba(img), kGifBasicHex);

  CHECK(!image::decode_image_data_uri("data:image/webp;base64,AAAA", img, err));
  EXPECT_STR(err, "not an image data URI");
  CHECK(!image::decode_image_data_uri("data:image/gif;base64,!!!!", img, err));
  EXPECT_STR(err, "bad base64 data");
  CHECK(!image::decode_image_data_uri("data:image/gif;base64", img, err));
  EXPECT_STR(err, "malformed data URI");
  CHECK(!image::decode_image_data_uri("http://example.com/a.gif", img, err));
  EXPECT_STR(err, "not a data URI");
  CHECK(!image::decode_image_data_uri("data:image/gif;base64,AAAA", img, err));
  EXPECT_STR(err, "unknown image format");
  CHECK(img.empty());
}

void test_page_gif() {
  const std::string gif = base64_str(kGifBasicB64);
  // Sniffing: explicit mime, or a missing/generic type with the signature.
  CHECK(looks_like_image(gif, "image/gif"));
  CHECK(looks_like_image(gif, "IMAGE/GIF; charset=binary"));
  CHECK(looks_like_image(gif, ""));
  CHECK(looks_like_image(gif, "application/octet-stream"));
  CHECK(!looks_like_image(gif, "text/plain"));
  CHECK(!looks_like_image("hello", ""));
  CHECK(looks_like_image("hello", "image/gif"));  // wrong bytes, but mime says GIF

  // A valid GIF parses into pixels and braille text for --dump.
  {
    const PageContent pc = parse_page(gif, "image/gif");
    CHECK(pc.is_image && !pc.is_html && !pc.is_svg);
    CHECK(pc.image != nullptr && pc.image_error.empty());
    if (pc.image != nullptr) {
      CHECK(pc.image->width == 4 && pc.image->height == 2);
      EXPECT_STR(hex_rgba(*pc.image), kGifBasicHex);
    }
    CHECK(!pc.text.empty() && utf8_valid(pc.text));
  }
  {
    const PageContent sniffed = parse_page(gif, "");
    CHECK(sniffed.is_image && sniffed.image != nullptr && sniffed.image_error.empty());
    const PageContent octet = parse_page(gif, "application/octet-stream");
    CHECK(octet.is_image && octet.image != nullptr);
  }
  // Broken GIFs keep is_image, have no image, and explain the failure.
  {
    const PageContent notgif = parse_page("hello", "image/gif");
    CHECK(notgif.is_image && notgif.image == nullptr && notgif.text.empty());
    EXPECT_STR(notgif.image_error, "unknown image format");
    const PageContent corrupt = parse_page(gif.substr(0, 20), "image/gif");
    CHECK(corrupt.is_image && corrupt.image == nullptr && corrupt.text.empty());
    CHECK(!corrupt.image_error.empty());
  }
}

void test_collect_image_urls() {
  {
    const PageContent pc = parse_page(
        "<!doctype html><body>"
        "<img src=\"a.png\"><img src=\" /b.png \"><img src=\"http://other.test/c.gif\">"
        "<img src=\"a.png\"><img src=\"data:image/png;base64,AA\"><img src=\"javascript:void(0)\">"
        "<img src=\"//cdn.test/d.png\"><img src=\"https://other.test/e.png\">"
        "<template><img src=\"inside-template.png\"></template>"
        "<img alt=\"no src\">"
        "</body>",
        "text/html");
    const std::vector<std::string> urls = collect_image_urls(pc.doc, "http://example.com/dir/page.html");
    CHECK(urls.size() == 5);
    if (urls.size() == 5) {
      EXPECT_STR(urls[0], "http://example.com/dir/a.png");
      EXPECT_STR(urls[1], "http://example.com/b.png");
      EXPECT_STR(urls[2], "http://other.test/c.gif");
      EXPECT_STR(urls[3], "http://cdn.test/d.png");
      EXPECT_STR(urls[4], "https://other.test/e.png");
    }
  }
  // <base href> changes relative resolution; only the first one counts.
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><base href=\"http://base.test/x/\"><base href=\"http://two.test/\"></head>"
        "<body><img src=\"pic.gif\"><img src=\"/root.png\"></body>",
        "text/html");
    const std::vector<std::string> urls = collect_image_urls(pc.doc, "http://example.com/dir/page.html");
    CHECK(urls.size() == 2);
    if (urls.size() == 2) {
      EXPECT_STR(urls[0], "http://base.test/x/pic.gif");
      EXPECT_STR(urls[1], "http://base.test/root.png");
    }
  }
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><base href=\"/sub/\"></head><body><img src=\"p.png\"></body>", "text/html");
    const std::vector<std::string> urls = collect_image_urls(pc.doc, "http://example.com/dir/page.html");
    CHECK(urls.size() == 1);
    if (urls.size() == 1) EXPECT_STR(urls[0], "http://example.com/sub/p.png");
  }
  // No images / only skipped schemes -> empty.
  {
    const PageContent none = parse_page(
        "<!doctype html><body><img src=\"data:image/png;base64,AA\"><p>hi</p></body>", "text/html");
    CHECK(collect_image_urls(none.doc, "http://example.com/").empty());
    const PageContent weird = parse_page(
        "<!doctype html><body><img src=\"javascript:x\"><img src=\"blob:http://x/y\"></body>", "text/html");
    CHECK(collect_image_urls(weird.doc, "http://example.com/").empty());
    Document empty_doc;
    CHECK(collect_image_urls(empty_doc, "http://example.com/").empty());
  }
}

ImageResource make_resource(std::string_view data) {
  ImageResource r;
  auto img = std::make_shared<image::Image>();
  std::string err;
  if (image::decode_image(data, *img, err)) r.image = std::move(img);
  else r.error = err;
  return r;
}

void test_layout_remote_images() {
  PageState st;
  const std::string png = base64_str(kPng4x2B64);
  const std::string gif = base64_str(kGifBasicB64);
  const auto layout_with = [&](const std::string& html_src, const std::string& base,
                               const std::map<std::string, ImageResource>& images, int width,
                               ImageCellPixels px = ImageCellPixels{1, 2}) {
    const PageContent pc = parse_page(html_src, "text/html; charset=utf-8");
    return layout_document(pc.doc, st, base, width, &images, px);
  };
  // Character art uses both foreground and background colours.
  const auto has_art = [](const RenderedPage& rp) {
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        if (r.style.bg.v != -1 || r.style.fg.v != -1) return true;
      }
    }
    return false;
  };
  {
    // Remote PNG resolved against the document URL: 4x2 pixels become one row
    // of four solid block cells (two red, two blue) with fg and bg set.
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/dir/pic.png", make_resource(png));
    const RenderedPage rp = layout_with(
        "<!doctype html><body><img src=\"pic.png\" alt=\"fallback\"></body>",
        "http://example.com/dir/page.html", images, 40);
    CHECK(find_run(rp, "fallback") == nullptr);
    int cells = 0, red = 0, blue = 0;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        size_t i = 0;
        while (i < r.text.size()) {
          const char32_t cp = btui::term::next_cp(r.text, i);
          if (cp != U'\x2588') continue;
          ++cells;
          if (r.style.fg.v == xterm_rgb(255, 0, 0) && r.style.bg.v == xterm_rgb(255, 0, 0)) ++red;
          if (r.style.fg.v == xterm_rgb(0, 0, 255) && r.style.bg.v == xterm_rgb(0, 0, 255)) ++blue;
        }
      }
    }
    CHECK(cells == 4 && red == 2 && blue == 2);
  }
  {
    // Remote GIF resolved against <base href>: the first cell has a red top
    // half (foreground) over the dark (10,20,30) bottom pixel (background).
    std::map<std::string, ImageResource> images;
    images.emplace("http://cdn.test/assets/logo.gif", make_resource(gif));
    const RenderedPage rp = layout_with(
        "<!doctype html><head><base href=\"http://cdn.test/assets/\"></head>"
        "<body><img src=\"logo.gif\" alt=\"logo\"></body>",
        "http://example.com/dir/page.html", images, 40);
    CHECK(find_run(rp, "[logo]") == nullptr);
    const PageRun* art = find_run(rp, "\xE2\x96\x80");
    CHECK(art != nullptr);
    if (art != nullptr) {
      CHECK(art->style.fg.v == xterm_rgb(255, 0, 0));
      CHECK(art->style.bg.v == xterm_rgb(10, 20, 30));
    }
  }
  {
    // A missing or failed remote image keeps the alt text and draws no art.
    const std::map<std::string, ImageResource> empty;
    const RenderedPage missing = layout_with(
        "<!doctype html><body><img src=\"/missing.png\" alt=\"no picture\"></body>", "http://example.com/", empty, 40);
    CHECK(find_run(missing, "[no picture]") != nullptr);
    CHECK(!has_art(missing));

    std::map<std::string, ImageResource> images;
    ImageResource bad;
    bad.error = "HTTP 404";
    images.emplace("http://example.com/bad.png", std::move(bad));
    const RenderedPage failed = layout_with(
        "<!doctype html><body><img src=\"bad.png\" alt=\"broken\"></body>", "http://example.com/", images, 40);
    CHECK(find_run(failed, "[broken]") != nullptr);
    CHECK(!has_art(failed));
  }
  {
    // <center> centres the art block in the available width.
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/pic.png", make_resource(png));
    const RenderedPage rp = layout_with(
        "<!doctype html><body><center><img src=\"/pic.png\"></center></body>", "http://example.com/", images, 40);
    const PageLine* art_line = nullptr;
    for (const PageLine& l : rp.lines) {
      if (line_text(l).find("\xE2\x96\x88") != std::string::npos) {
        art_line = &l;
        break;
      }
    }
    CHECK(art_line != nullptr);
    if (art_line != nullptr) {
      // 4-cell art centred in 40 columns: (40 - 4) / 2 = 18 columns of padding.
      const std::string text = line_text(*art_line);
      EXPECT_STR(text.substr(0, 18), std::string(18, ' '));
      CHECK(text.compare(18, 12, "\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88") == 0);
      CHECK(line_width(*art_line) == 22);
    }
  }
  {
    // Inline data:image/gif <img> draws art and hides the alt text.
    const std::string html_src =
        "<!doctype html><body><img src=\"data:image/gif;base64," + std::string(kGifBasicB64) +
        "\" alt=\"gif fallback\"></body>";
    const PageContent pc = parse_page(html_src, "text/html; charset=utf-8");
    const RenderedPage rp = layout_document(pc.doc, st, "http://example.com/", 40, nullptr, ImageCellPixels{1, 2});
    CHECK(find_run(rp, "gif fallback") == nullptr);
    const PageRun* art = find_run(rp, "\xE2\x96\x80");
    CHECK(art != nullptr && art->style.fg.v == xterm_rgb(255, 0, 0) && art->style.bg.v == xterm_rgb(10, 20, 30));
  }
  {
    // Real pixel size with default 8x18 px cells: the 4x2 PNG averages into
    // a single cell; width/height attributes give the display size in CSS
    // pixels (32x36 px -> 4 x 2 cells, like a browser; the 4x2 PNG has red
    // and blue halves across both rows), and width alone keeps the aspect
    // ratio (16 px wide -> 16x8 px display -> 2 x 1 cells averaging to #%).
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/pic.png", make_resource(png));
    const RenderedPage def = layout_with(
        "<!doctype html><body><img src=\"/pic.png\" alt=\"fallback\"></body>", "http://example.com/", images, 40,
        ImageCellPixels{});
    CHECK(find_run(def, "fallback") == nullptr);
    const PageRun* one = find_run(def, "\xE2\x96\x8C");
    CHECK(one != nullptr && one->style.fg.v == xterm_rgb(255, 0, 0) && one->style.bg.v == xterm_rgb(0, 0, 255));
    CHECK(find_run(def, "##") == nullptr);

    const RenderedPage sized = layout_with(
        "<!doctype html><body><img src=\"/pic.png\" width=\"32\" height=\"36\"></body>", "http://example.com/",
        images, 40, ImageCellPixels{});
    CHECK(sized.lines.size() == 2);
    if (sized.lines.size() == 2) {
      EXPECT_STR(line_text(sized.lines[0]), "\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88");
      EXPECT_STR(line_text(sized.lines[1]), "\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88");
    }

    const RenderedPage wonly = layout_with(
        "<!doctype html><body><img src=\"/pic.png\" width=\"16\"></body>", "http://example.com/", images, 40,
        ImageCellPixels{});
    CHECK(wonly.lines.size() == 1);
    if (wonly.lines.size() == 1) EXPECT_STR(line_text(wonly.lines[0]), "\xE2\x96\x88\xE2\x96\x88");
  }
}

void test_css_object_fit_position() {
  // Parsing and style copying of object-fit / object-position.
  {
    const PageContent pc = parse_page("<!doctype html><div>x</div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    CHECK(el != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (el != nullptr) sheet.apply(*el, st);
      return st;
    };
    auto fit_of = [&](const std::string& value) {
      return styled("div { object-fit: " + value + "; }").object_fit;
    };
    CHECK(fit_of("fill") == ObjectFit::Fill);
    CHECK(fit_of("contain") == ObjectFit::Contain);
    CHECK(fit_of("cover") == ObjectFit::Cover);
    CHECK(fit_of("none") == ObjectFit::None);
    CHECK(fit_of("scale-down") == ObjectFit::ScaleDown);
    CHECK(styled("div { object-fit: cover; object-fit: bogus; }").object_fit == ObjectFit::Cover);
    CHECK(fit_of("contain fill") == ObjectFit::Fill);

    const ComputedStyle def = styled("div { color: red; }");
    CHECK(def.object_fit == ObjectFit::Fill);
    CHECK(def.object_position.x.anchor == 0.5 && def.object_position.y.anchor == 0.5);
    CHECK(!def.object_position.x.has_offset && !def.object_position.y.has_offset);

    struct PosCase {
      const char* css;
      double xa, ya;
    };
    const PosCase pos_cases[] = {
        {"left top", 0.0, 0.0},       {"top left", 0.0, 0.0},
        {"right bottom", 1.0, 1.0},   {"center", 0.5, 0.5},
        {"center left", 0.0, 0.5},    {"top center", 0.5, 0.0},
        {"25% 75%", 0.25, 0.75},      {"50%", 0.5, 0.5},
        {"10px 20px", 0.0, 0.0},      {"left 15px", 0.0, 0.0},
        {"10px top", 0.0, 0.0},       {"center 10px", 0.5, 0.0},
        {"10px center", 0.0, 0.5},
    };
    for (const PosCase& c : pos_cases) {
      const ComputedStyle st = styled(std::string("div { object-position: ") + c.css + "; }");
      CHECK(st.object_position.x.anchor == c.xa && st.object_position.y.anchor == c.ya);
    }
    {
      const ComputedStyle st = styled("div { object-position: 25% 75%; }");
      CHECK(!st.object_position.x.has_offset && !st.object_position.y.has_offset);
    }
    {
      const ComputedStyle st = styled("div { object-position: 10px 20px; }");
      CHECK(st.object_position.x.anchor == 0.0 && st.object_position.x.has_offset &&
            st.object_position.x.offset == "10px" && !st.object_position.x.subtract);
      CHECK(st.object_position.y.anchor == 0.0 && st.object_position.y.has_offset &&
            st.object_position.y.offset == "20px" && !st.object_position.y.subtract);
    }
    {
      const ComputedStyle st = styled("div { object-position: left 15px; }");
      CHECK(st.object_position.x.anchor == 0.0 && !st.object_position.x.has_offset);
      CHECK(st.object_position.y.anchor == 0.0 && st.object_position.y.has_offset &&
            st.object_position.y.offset == "15px");
    }
    {
      const ComputedStyle st = styled("div { object-position: 10px top; }");
      CHECK(st.object_position.x.anchor == 0.0 && st.object_position.x.has_offset &&
            st.object_position.x.offset == "10px");
      CHECK(st.object_position.y.anchor == 0.0 && !st.object_position.y.has_offset);
    }
    {
      const ComputedStyle st = styled("div { object-position: right 10px bottom 20%; }");
      CHECK(st.object_position.x.anchor == 1.0 && st.object_position.x.has_offset &&
            st.object_position.x.offset == "10px" && st.object_position.x.subtract);
      CHECK(st.object_position.y.anchor == 1.0 && st.object_position.y.has_offset &&
            st.object_position.y.offset == "20%" && st.object_position.y.subtract);
    }
    {
      const ComputedStyle st = styled("div { object-position: bottom 20px right 10px; }");
      CHECK(st.object_position.x.anchor == 1.0 && st.object_position.x.offset == "10px");
      CHECK(st.object_position.y.anchor == 1.0 && st.object_position.y.offset == "20px");
    }
    // Three-value syntax belongs to background-position only; two-value
    // keyword/length combinations cannot be reordered.
    for (const char* bad : {"left 10px top", "top 10px", "10px left", "left right", "left 10px right 20px",
                            "center 10px top 20px", "bogus"}) {
      const ComputedStyle st = styled(std::string("div { object-position: right bottom; object-position: ") + bad + "; }");
      CHECK(st.object_position.x.anchor == 1.0 && st.object_position.y.anchor == 1.0);
    }
  }
  {
    // CSS-wide keywords and 'all' copy/reset the new fields.
    const PageContent pc = parse_page(
        "<!doctype html><div class=\"parent\"><span class=\"child\">x</span></div>", "text/html");
    const Node* outer = find_first(pc.doc.root.get(), "div");
    const Node* inner = outer != nullptr ? find_in(outer, "span") : nullptr;
    CHECK(outer != nullptr && inner != nullptr);
    if (outer != nullptr && inner != nullptr) {
      StyleSheet sheet;
      sheet.add_css(".parent { object-fit: cover; object-position: right 10px bottom 20px; }"
                    ".parent .child { object-fit: inherit; object-position: inherit; }"
                    ".parent .child.init { all: initial; }");
      ComputedStyle parent = root_style();
      sheet.apply_cascade(*outer, parent, CascadeContext{});
      ComputedStyle child = root_style();
      CascadeContext ctx;
      ctx.parent = &parent;
      sheet.apply_cascade(*inner, child, ctx);
      CHECK(child.object_fit == ObjectFit::Cover);
      CHECK(child.object_position.x.anchor == 1.0 && child.object_position.x.offset == "10px");
      CHECK(child.object_position.y.anchor == 1.0 && child.object_position.y.offset == "20px");

      StyleSheet init_sheet;
      init_sheet.add_css(".parent .child { all: initial; }");
      ComputedStyle init = root_style();
      init_sheet.apply_cascade(*inner, init, ctx);
      CHECK(init.object_fit == ObjectFit::Fill);
      CHECK(init.object_position.x.anchor == 0.5 && init.object_position.y.anchor == 0.5 &&
            !init.object_position.x.has_offset && !init.object_position.y.has_offset);
      StyleSheet inherit_sheet;
      inherit_sheet.add_css(".parent .child { all: inherit; }");
      ComputedStyle inherit_all = root_style();
      inherit_sheet.apply_cascade(*inner, inherit_all, ctx);
      CHECK(inherit_all.object_fit == ObjectFit::Cover);
      CHECK(inherit_all.object_position.x.offset == "10px" &&
            inherit_all.object_position.y.offset == "20px");
    }
  }

  // Layout rendering: the 4x2 PNG has two red columns then two blue columns.
  // With 1x2 pixel cells, box dimensions in CSS pixels map directly to cells.
  auto layout_img = [&](const std::string& css, int attr_w, int attr_h, int width = 20) {
    PageState ps;
    const std::string html = "<!doctype html><head><style>img { display: block; " + css +
                             " }</style></head><body><img src=\"data:image/png;base64," +
                             std::string(kPng4x2B64) + "\" width=\"" + std::to_string(attr_w) +
                             "\" height=\"" + std::to_string(attr_h) + "\"></body>";
    const PageContent pc = parse_page(html, "text/html; charset=utf-8");
    return layout_document(pc.doc, ps, "http://example.com/", width, nullptr, ImageCellPixels{1, 2});
  };
  using CellGrid = std::vector<std::vector<std::pair<int, int>>>;
  auto grid_of = [](const RenderedPage& rp) {
    CellGrid grid;
    for (const PageLine& line : rp.lines) {
      std::vector<std::pair<int, int>> row;
      for (const PageRun& run : line.runs) {
        size_t i = 0;
        while (i < run.text.size()) {
          (void)btui::term::next_cp(run.text, i);
          row.emplace_back(run.style.fg.v, run.style.bg.v);
        }
      }
      grid.push_back(std::move(row));
    }
    return grid;
  };
  const int red = xterm_rgb(255, 0, 0);
  const int blue = xterm_rgb(0, 0, 255);
  auto solid = [](int c) { return std::make_pair(c, c); };
  auto blank = []() { return std::make_pair(-1, -1); };
  auto row_matches = [](const std::vector<std::pair<int, int>>& row,
                        const std::vector<std::pair<int, int>>& expected) {
    return row == expected;
  };
  {
    // fill stretches the image to the whole object box.
    const CellGrid fill = grid_of(layout_img("object-fit: fill;", 8, 4));
    CHECK(fill.size() == 2);
    const std::vector<std::pair<int, int>> expected = {solid(red), solid(red), solid(red), solid(red),
                                                       solid(blue), solid(blue), solid(blue), solid(blue)};
    CHECK(fill.size() == 2 && row_matches(fill[0], expected) && row_matches(fill[1], expected));

    // contain letterboxes: 4x2 px content centred in a 4x8 px box (4x4 cells).
    const CellGrid contain = grid_of(layout_img("object-fit: contain;", 4, 8));
    CHECK(contain.size() == 4);
    if (contain.size() == 4) {
      const std::vector<std::pair<int, int>> art = {solid(red), solid(red), solid(blue), solid(blue)};
      const std::vector<std::pair<int, int>> empty(4, blank());
      CHECK(row_matches(contain[0], empty));
      CHECK(row_matches(contain[1], empty));
      CHECK(row_matches(contain[2], art));
      CHECK(row_matches(contain[3], empty));
    }
    // object-position: top / bottom moves the contained content vertically.
    const CellGrid top = grid_of(layout_img("object-fit: contain; object-position: top;", 4, 8));
    const CellGrid bottom = grid_of(layout_img("object-fit: contain; object-position: bottom;", 4, 8));
    CHECK(top.size() == 4 && bottom.size() == 4);
    if (top.size() == 4 && bottom.size() == 4) {
      const std::vector<std::pair<int, int>> art = {solid(red), solid(red), solid(blue), solid(blue)};
      const std::vector<std::pair<int, int>> empty(4, blank());
      CHECK(row_matches(top[0], art) && row_matches(top[3], empty));
      CHECK(row_matches(bottom[0], empty) && row_matches(bottom[3], art));
    }
  }
  {
    // Horizontal object-position in an 8x1-cell box containing 4x1 cells.
    auto concat = [&](std::initializer_list<std::pair<int, int>> cells) {
      return std::vector<std::pair<int, int>>(cells);
    };
    const CellGrid left = grid_of(layout_img("object-fit: contain; object-position: left;", 8, 2));
    const CellGrid center = grid_of(layout_img("object-fit: contain; object-position: center;", 8, 2));
    const CellGrid right = grid_of(layout_img("object-fit: contain; object-position: right;", 8, 2));
    const CellGrid offset = grid_of(layout_img("object-fit: contain; object-position: 2px center;", 8, 2));
    const CellGrid pct = grid_of(layout_img("object-fit: contain; object-position: 25% 50%;", 8, 2));
    const CellGrid edge_pct =
        grid_of(layout_img("object-fit: contain; object-position: right 25% top 0px;", 8, 2));
    auto expect_row = [&](const CellGrid& g, const std::vector<std::pair<int, int>>& expected) {
      return g.size() == 1 && row_matches(g[0], expected);
    };
    CHECK(expect_row(left, concat({solid(red), solid(red), solid(blue), solid(blue), blank(), blank(), blank(), blank()})));
    CHECK(expect_row(center, concat({blank(), blank(), solid(red), solid(red), solid(blue), solid(blue), blank(), blank()})));
    CHECK(expect_row(right, concat({blank(), blank(), blank(), blank(), solid(red), solid(red), solid(blue), solid(blue)})));
    CHECK(expect_row(offset, concat({blank(), blank(), solid(red), solid(red), solid(blue), solid(blue), blank(), blank()})));
    // 25% of (box - content) = 1 cell.
    CHECK(expect_row(pct, concat({blank(), solid(red), solid(red), solid(blue), solid(blue), blank(), blank(), blank()})));
    // right 25% offset from the right edge = 2 cells (25% of the 8px box).
    CHECK(expect_row(edge_pct, concat({blank(), blank(), solid(red), solid(red), solid(blue), solid(blue), blank(), blank()})));
  }
  {
    // cover scales to fill the box and crops overflow according to object-position.
    const std::vector<std::pair<int, int>> rb = {solid(red), solid(blue)};
    const std::vector<std::pair<int, int>> rr2 = {solid(red), solid(red)};
    const std::vector<std::pair<int, int>> bb2 = {solid(blue), solid(blue)};
    const CellGrid center = grid_of(layout_img("object-fit: cover;", 2, 2));
    const CellGrid left = grid_of(layout_img("object-fit: cover; object-position: left;", 2, 2));
    const CellGrid right = grid_of(layout_img("object-fit: cover; object-position: right;", 2, 2));
    CHECK(center.size() == 1 && row_matches(center[0], rb));
    CHECK(left.size() == 1 && row_matches(left[0], rr2));
    CHECK(right.size() == 1 && row_matches(right[0], bb2));

    // none uses intrinsic size (4x1 cells) in a 2x2-cell box, cropping right.
    const CellGrid none_lb = grid_of(layout_img("object-fit: none; object-position: left bottom;", 2, 4));
    const CellGrid none_rb = grid_of(layout_img("object-fit: none; object-position: right bottom;", 2, 4));
    CHECK(none_lb.size() == 2 && none_rb.size() == 2);
    if (none_lb.size() == 2 && none_rb.size() == 2) {
      CHECK(row_matches(none_lb[0], std::vector<std::pair<int, int>>{blank(), blank()}));
      CHECK(row_matches(none_lb[1], rr2));
      CHECK(row_matches(none_rb[0], std::vector<std::pair<int, int>>{blank(), blank()}));
      CHECK(row_matches(none_rb[1], bb2));
    }

    // scale-down never scales up: box 8x2 cells, intrinsic 4x1, top-left.
    const CellGrid sd = grid_of(layout_img("object-fit: scale-down; object-position: left top;", 8, 4));
    const CellGrid fill = grid_of(layout_img("object-fit: fill; object-position: left top;", 8, 4));
    CHECK(sd.size() == 2 && fill.size() == 2);
    if (sd.size() == 2 && fill.size() == 2) {
      CHECK(row_matches(sd[0], std::vector<std::pair<int, int>>{solid(red), solid(red), solid(blue), solid(blue), blank(), blank(), blank(), blank()}));
      CHECK(row_matches(sd[1], std::vector<std::pair<int, int>>(8, blank())));
      CHECK(row_matches(fill[0], std::vector<std::pair<int, int>>{solid(red), solid(red), solid(red), solid(red), solid(blue), solid(blue), solid(blue), solid(blue)}));
      CHECK(row_matches(fill[1], std::vector<std::pair<int, int>>{solid(red), solid(red), solid(red), solid(red), solid(blue), solid(blue), solid(blue), solid(blue)}));
    }
  }
}

void test_layout_png_img() {
  PageState st;
  {
    // Inline data:image/png <img> draws coloured character art, not the alt
    // text: 1x2 red/blue pixels average to one cell at (127,0,127).
    const std::string html = std::string("<!doctype html><body><img src=\"data:image/png;base64,") + kPng1x2B64 +
                             "\" alt=\"fallback\"></body>";
    const RenderedPage rp = layout_html(html, st, "http://example.com/", 40);
    const PageRun* run = find_run(rp, "\xE2\x96\x80");
    CHECK(run != nullptr);
    if (run != nullptr) {
      CHECK(run->style.fg.v == xterm_rgb(255, 0, 0));
      CHECK(run->style.bg.v == xterm_rgb(0, 0, 255));
    }
    CHECK(find_run(rp, "fallback") == nullptr);
  }
  {
    // A 4x2 PNG becomes one row of four glyph cells (two red, two blue).
    const std::string html = std::string("<!doctype html><body><img src=\"data:image/png;base64,") + kPng4x2B64 +
                             "\"></body>";
    const PageContent pc = parse_page(html, "text/html; charset=utf-8");
    const RenderedPage rp = layout_document(pc.doc, st, "http://example.com/", 40, nullptr, ImageCellPixels{1, 2});
    int cells = 0, red_cells = 0, blue_cells = 0;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        size_t i = 0;
        while (i < r.text.size()) {
          const char32_t cp = btui::term::next_cp(r.text, i);
          if (cp != U'\x2588') continue;
          ++cells;
          if (r.style.fg.v == xterm_rgb(255, 0, 0) && r.style.bg.v == xterm_rgb(255, 0, 0)) ++red_cells;
          if (r.style.fg.v == xterm_rgb(0, 0, 255) && r.style.bg.v == xterm_rgb(0, 0, 255)) ++blue_cells;
        }
      }
    }
    CHECK(cells == 4);
    CHECK(red_cells == 2 && blue_cells == 2);
  }
  {
    // An invalid data URI falls back to the alt text and draws no art.
    const RenderedPage rp = layout_html(
        "<!doctype html><body><img src=\"data:image/png;base64,AAAA\" alt=\"broken picture\"></body>", st,
        "http://example.com/", 40);
    CHECK(find_run(rp, "[broken picture]") != nullptr);
    bool art = false;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) art = art || (r.style.bg.v == -1 && r.style.fg.v != -1);
    }
    CHECK(!art);
  }
}

RenderedPage layout_css(const std::string& html, PageState& st, int width, int rows = 24,
                        const std::map<std::string, std::string>* sheets = nullptr) {
  const PageContent pc = parse_page(html, "text/html; charset=utf-8");
  return layout_document(pc.doc, st, "http://e/", width, nullptr, ImageCellPixels{}, sheets, rows);
}

int line_with(const RenderedPage& rp, std::string_view needle) {
  for (size_t i = 0; i < rp.lines.size(); ++i) {
    if (line_text(rp.lines[i]).find(needle) != std::string::npos) return static_cast<int>(i);
  }
  return -1;
}
int cell_bg_at(const RenderedPage& rp, int row, int col) {
  if (row < 0 || row >= static_cast<int>(rp.lines.size()) || col < 0) return -999;
  int c = 0;
  for (const PageRun& r : rp.lines[static_cast<size_t>(row)].runs) {
    size_t i = 0;
    while (i < r.text.size()) {
      const char32_t cp = btui::term::next_cp(r.text, i);
      const int w = std::max(1, btui::term::char_width(cp));
      if (col >= c && col < c + w) return r.style.bg.v;
      c += w;
    }
  }
  return -999;
}

void test_css_namespace() {
  const PageContent pc = parse_page(
      "<!doctype html><html><body>"
      "<p id=\"hp\">h</p>"
      "<svg><rect/><circle/><use xlink:href=\"#a\" xml:lang=\"en\"/></svg>"
      "<math><mi>m</mi><mn>n</mn></math>"
      "</body></html>",
      "text/html");
  const Node* p = find_any(pc.doc.root.get(), "p");
  const Node* rect = find_any(pc.doc.root.get(), "rect");
  const Node* circle = find_any(pc.doc.root.get(), "circle");
  const Node* mi = find_any(pc.doc.root.get(), "mi");
  const Node* mn = find_any(pc.doc.root.get(), "mn");
  const Node* use = find_any(pc.doc.root.get(), "use");
  CHECK(p && rect && circle && mi && mn && use);
  if (!(p && rect && circle && mi && mn && use)) return;
  CHECK(p->ns == Namespace::Html && rect->ns == Namespace::Svg && circle->ns == Namespace::Svg &&
        mi->ns == Namespace::MathMl && mn->ns == Namespace::MathMl && use->ns == Namespace::Svg);

  const int RED = xterm_rgb(255, 0, 0);
  const int BLUE = xterm_rgb(0, 0, 255);
  const int GREEN = xterm_rgb(0, 255, 0);
  auto fg_of = [](const Node& el, std::string_view css,
                  const std::map<std::string, std::string>* sheets = nullptr) -> int {
    StyleSheet sheet;
    MediaContext media;
    sheet.add_css(css, media, "http://e/", sheets);
    ComputedStyle st = root_style();
    sheet.apply(el, st);
    return st.fg.v;
  };

  // Declared prefixes match only elements in the mapped namespace; URI may be
  // a string or url(); prefix matching is case-sensitive.
  CHECK(fg_of(*rect, "@namespace s url(http://www.w3.org/2000/svg); s|rect { color: #ff0000 }") == RED);
  CHECK(fg_of(*circle, "@namespace s url(http://www.w3.org/2000/svg); s|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace s url(http://www.w3.org/2000/svg); s|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*circle, "@namespace s \"http://www.w3.org/2000/svg\"; s|circle { color: #0000ff }") == BLUE);
  CHECK(fg_of(*rect, "@namespace s \"http://www.w3.org/2000/svg\"; S|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace S \"http://www.w3.org/2000/svg\"; s|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "s|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*mi, "@namespace m url(\"http://www.w3.org/1998/Math/MathML\"); m|mi { color: #0000ff }") == BLUE);
  CHECK(fg_of(*mn, "@namespace m url(http://www.w3.org/1998/Math/MathML); m|mi { color: #0000ff }") == -1);

  // Default namespace applies to type and universal selectors only.
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/1999/xhtml); p { color: #ff0000 }") == RED);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/2000/svg); rect { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/2000/svg); p { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/1999/xhtml); rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/2000/svg); * { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/2000/svg); * { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/2000/svg); [id] { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace \"\"; p { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace \"\"; *|p { color: #0000ff }") == BLUE);

  // Explicit namespace wildcards: *| any namespace, | null namespace, p|* uri.
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/2000/svg); *|p { color: #0000ff }") == BLUE);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/1999/xhtml); *|rect { color: #0000ff }") == BLUE);
  CHECK(fg_of(*p, "|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/2000/svg); |rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/2000/svg); *|* { color: #00ff00 }") == GREEN);
  CHECK(fg_of(*mi, "@namespace url(http://www.w3.org/1999/xhtml); *|* { color: #00ff00 }") == GREEN);
  CHECK(fg_of(*circle, "@namespace s url(http://www.w3.org/2000/svg); s|* { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace s url(http://www.w3.org/2000/svg); s|* { color: #ff0000 }") == -1);

  // Selector arguments inherit the stylesheet namespace map.
  CHECK(fg_of(*rect, "@namespace s url(http://www.w3.org/2000/svg); :is(s|rect) { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace s url(http://www.w3.org/2000/svg); :is(s|rect) { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace s url(http://www.w3.org/2000/svg); :not(s|circle) { color: #ff0000 }") == RED);

  // Attribute selectors: unprefixed/| match no namespace, prefix| resolves
  // through @namespace, *| matches any attribute namespace; default namespace
  // does not apply to attributes.
  CHECK(fg_of(*p, "[id] { color: #ff0000 }") == RED);
  CHECK(fg_of(*use, "@namespace x url(http://www.w3.org/1999/xlink); [x|href] { color: #ff0000 }") == RED);
  CHECK(fg_of(*use, "[*|href] { color: #ff0000 }") == RED);
  CHECK(fg_of(*use, "[href] { color: #ff0000 }") == -1);
  CHECK(fg_of(*use, "[|href] { color: #ff0000 }") == -1);
  CHECK(fg_of(*use, "[xlink|href] { color: #ff0000 }") == -1);
  CHECK(fg_of(*use, "@namespace xml url(http://www.w3.org/XML/1998/namespace); [xml|lang] { color: #0000ff }") == BLUE);
  CHECK(fg_of(*use, "@namespace xml url(http://www.w3.org/XML/1998/namespace); [xml|lang=\"en\"] { color: #0000ff }") == BLUE);
  CHECK(fg_of(*use, "@namespace url(http://www.w3.org/1999/xhtml); [*|href] { color: #ff0000 }") == RED);

  // Later declarations for the same prefix/default win.
  CHECK(fg_of(*rect, "@namespace x url(http://www.w3.org/2000/svg); @namespace x url(http://www.w3.org/1998/Math/MathML); x|rect { color: #ff0000 }") == -1);
  CHECK(fg_of(*mi, "@namespace x url(http://www.w3.org/2000/svg); @namespace x url(http://www.w3.org/1998/Math/MathML); x|mi { color: #0000ff }") == BLUE);
  CHECK(fg_of(*rect, "@namespace url(http://www.w3.org/1999/xhtml); @namespace url(http://www.w3.org/2000/svg); rect { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "@namespace url(http://www.w3.org/1999/xhtml); @namespace url(http://www.w3.org/2000/svg); p { color: #ff0000 }") == -1);

  // @charset/@import may precede @namespace; any other rule/at-rule blocks it.
  CHECK(fg_of(*p, "@charset \"utf-8\"; @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }") == RED);
  CHECK(fg_of(*p, "p { color: #0000ff } @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }") == BLUE);
  CHECK(fg_of(*p, "@layer a; @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@media screen {} @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@media screen { @namespace h \"http://www.w3.org/1999/xhtml\"; } h|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*rect, "@namespace s url(http://www.w3.org/2000/svg); @media screen { s|rect { color: #ff0000 } }") == RED);
  CHECK(fg_of(*p, "@namespace h url(http://www.w3.org/1999/xhtml); @supports (display: grid) { h|p { color: #0000ff } }") == BLUE);
  CHECK(fg_of(*rect, "@namespace s url(http://www.w3.org/2000/svg); @layer x { s|rect { color: #ff0000 } }") == RED);

  // Invalid namespace declarations are ignored.
  CHECK(fg_of(*p, "@namespace 123 \"http://www.w3.org/1999/xhtml\"; p { color: #0000ff }") == BLUE);
  CHECK(fg_of(*p, "@namespace h \"http://www.w3.org/1999/xhtml\" extra; h|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace h; h|p { color: #ff0000 }") == -1);
  CHECK(fg_of(*p, "@namespace \"http://www.w3.org/2000/svg\" extra; p { color: #ff0000 }") == RED);

  // Namespace declarations are scoped to each style sheet (@import).
  {
    const std::map<std::string, std::string> external = {
        {"http://e/a.css",
         "@namespace h \"http://www.w3.org/2000/svg\"; h|p { color: #00ff00 !important }"},
        {"http://e/b.css",
         "@namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #0000ff }"},
        {"http://e/c.css",
         "@import \"d.css\"; @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }"},
        {"http://e/d.css",
         "@namespace h \"http://www.w3.org/2000/svg\"; h|p { color: #00ff00 }"},
    };
    CHECK(fg_of(*p, "@import \"a.css\"; @namespace h \"http://www.w3.org/1999/xhtml\"; h|p { color: #ff0000 }",
                &external) == RED);
    CHECK(fg_of(*p, "@import \"b.css\";", &external) == BLUE);
    CHECK(fg_of(*p, "@import \"c.css\";", &external) == RED);
  }
}

void test_css_document_rule() {
  const PageContent pc = parse_page("<!doctype html><html><body><p>x</p></body></html>", "text/html");
  const Node* p = find_any(pc.doc.root.get(), "p");
  CHECK(p != nullptr);
  if (!p) return;
  const int RED = xterm_rgb(255, 0, 0);
  const int BLUE = xterm_rgb(0, 0, 255);
  auto fg = [&](const Node& el, std::string_view css, const std::string& url) -> int {
    StyleSheet sheet;
    MediaContext media;
    media.document_url = url;
    sheet.add_css(css, media, "http://styles.test/sheet.css", nullptr);
    ComputedStyle st = root_style();
    sheet.apply(el, st);
    return st.fg.v;
  };

  // url() matches the document URL exactly; url-prefix() matches prefixes.
  CHECK(fg(*p, "@document url(\"https://example.com/page\") { p { color: #ff0000 } }", "https://example.com/page") == RED);
  CHECK(fg(*p, "@document url(\"https://example.com/other\") { p { color: #ff0000 } }", "https://example.com/page") == -1);
  CHECK(fg(*p, "@document url(\"https://example.com/\") { p { color: #ff0000 } }", "https://example.com/page") == -1);
  CHECK(fg(*p, "@document url(https://example.com/page) { p { color: #ff0000 } }", "https://example.com/page") == RED);
  CHECK(fg(*p, "@document url-prefix(\"https://example.com/\") { p { color: #ff0000 } }", "https://example.com/page") == RED);
  CHECK(fg(*p, "@document url-prefix(\"https://other.com/\") { p { color: #ff0000 } }", "https://example.com/page") == -1);

  // domain() matches the host and its subdomains, not arbitrary suffixes.
  CHECK(fg(*p, "@document domain(\"example.com\") { p { color: #ff0000 } }", "https://example.com/page") == RED);
  CHECK(fg(*p, "@document domain(\"example.com\") { p { color: #ff0000 } }", "https://www.example.com/page") == RED);
  CHECK(fg(*p, "@document domain(\"example.com\") { p { color: #ff0000 } }", "https://notexample.com/page") == -1);
  CHECK(fg(*p, "@document domain(\"other.com\") { p { color: #ff0000 } }", "https://example.com/page") == -1);

  // regexp() searches the document URL; invalid patterns never match.
  CHECK(fg(*p, "@document regexp(\"^https://[^/]+\\.example\\.com/\") { p { color: #ff0000 } }", "https://docs.example.com/x") == RED);
  CHECK(fg(*p, "@document regexp(\"^https://docs\\.example\\.com/\") { p { color: #ff0000 } }", "https://www.example.com/x") == -1);
  CHECK(fg(*p, "@document regexp(\"(\") { p { color: #ff0000 } }", "https://example.com/") == -1);

  // Predicate lists are OR-ed.
  CHECK(fg(*p, "@document url(\"https://other/\"), domain(\"example.com\") { p { color: #ff0000 } }", "https://example.com/") == RED);
  CHECK(fg(*p, "@document url(\"https://other/\"), domain(\"other.com\") { p { color: #ff0000 } }", "https://example.com/") == -1);

  // media-document() predicates, case-insensitive names, and invalid rules.
  CHECK(fg(*p, "@document media-document(all) { p { color: #ff0000 } }", "https://example.com/") == RED);
  CHECK(fg(*p, "@document media-document(print) { p { color: #ff0000 } }", "https://example.com/") == -1);
  CHECK(fg(*p, "@DOCUMENT URL(\"https://example.com/\") { p { color: #ff0000 } }", "https://example.com/") == RED);
  CHECK(fg(*p, "@document { p { color: #ff0000 } }", "https://example.com/") == -1);
  CHECK(fg(*p, "@document foo(\"x\") { p { color: #ff0000 } }", "https://example.com/") == -1);
  CHECK(fg(*p, "@document url(\"https://example.com/\") { p { color: #ff0000 } }", "") == -1);
  CHECK(fg(*p, "@document domain(\"example.com\") { @media screen { p { color: #0000ff } } }", "https://example.com/") == BLUE);

  // With no MediaContext document URL, the stylesheet base URL is used.
  {
    StyleSheet sheet;
    sheet.add_css("@document url(\"https://example.com/\") { p { color: #ff0000 } }", MediaContext{},
                  "https://example.com/", nullptr);
    ComputedStyle st = root_style();
    sheet.apply(*p, st);
    CHECK(st.fg.v == RED);
  }

  // Layout passes the actual document URL to the stylesheet parser.
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>"
        "@document domain(\"e\") { p { color: #ff0000 } }"
        "@document domain(\"other\") { p { color: #0000ff } }"
        "</style></head><body><p>x</p></body>",
        ps, 40);
    const PageRun* run = find_run(r, "x");
    CHECK(run != nullptr && run->style.fg.v == RED);
  }
}

void test_css_symbols_function() {
  const std::map<std::string, CounterStyle> no_custom;
  {
    auto def = parse_symbols_counter_style("symbols(\"a\" \"b\")");
    CHECK(def.has_value());
    if (def) {
      CHECK(def->system == CounterSystem::Symbolic);
      CHECK(def->prefix.empty() && def->suffix == " ");
      CHECK(format_inline_counter_style(*def, 1, no_custom) == "a");
      CHECK(format_inline_counter_style(*def, 2, no_custom) == "b");
      CHECK(format_inline_counter_style(*def, 3, no_custom) == "aa");
      CHECK(format_inline_counter_style(*def, 4, no_custom) == "bb");
      CHECK(format_list_marker(ListStyleType::Custom, "", 2, no_custom, &*def) == "b ");
    }
    auto cyc = parse_symbols_counter_style("symbols(cyclic \"*\" \"\\2020\")");
    CHECK(cyc.has_value());
    if (cyc) {
      CHECK(format_inline_counter_style(*cyc, 1, no_custom) == "*");
      CHECK(format_inline_counter_style(*cyc, 2, no_custom) == "\xE2\x80\xA0");
      CHECK(format_inline_counter_style(*cyc, 3, no_custom) == "*");
      CHECK(serialize_symbols_counter_style(*cyc) == "symbols(cyclic \"*\" \"\xE2\x80\xA0\")");
    }
    auto num = parse_symbols_counter_style("symbols(numeric \"0\" \"1\")");
    CHECK(num.has_value());
    if (num) {
      CHECK(format_inline_counter_style(*num, 0, no_custom) == "0");
      CHECK(format_inline_counter_style(*num, 5, no_custom) == "101");
      CHECK(format_inline_counter_style(*num, -2, no_custom) == "-10");
    }
    auto fixed = parse_symbols_counter_style("symbols(fixed \"a\" \"b\")");
    CHECK(fixed.has_value());
    if (fixed) {
      CHECK(format_inline_counter_style(*fixed, 1, no_custom) == "a");
      CHECK(format_inline_counter_style(*fixed, 2, no_custom) == "b");
      CHECK(format_inline_counter_style(*fixed, 3, no_custom) == "3");
    }
    auto spaced = parse_symbols_counter_style("symbols(cyclic \"a b\")");
    CHECK(spaced.has_value());
    if (spaced) {
      CHECK(format_inline_counter_style(*spaced, 1, no_custom) == "a b");
      CHECK(serialize_symbols_counter_style(*spaced) == "symbols(cyclic \"a b\")");
    }
    auto upper = parse_symbols_counter_style("SYMBOLS(CYCLIC \"x\")");
    CHECK(upper.has_value() && format_inline_counter_style(*upper, 1, no_custom) == "x");
    CHECK(!parse_symbols_counter_style("symbols(numeric \"0\")").has_value());
    CHECK(!parse_symbols_counter_style("symbols(symbolic a b)").has_value());
    CHECK(!parse_symbols_counter_style("symbols()").has_value());
    CHECK(!parse_symbols_counter_style("symbols(cyclic \"a\"").has_value());
    CHECK(parse_symbols_counter_style("symbols(cyclic url(x))").has_value());
    CHECK(!parse_symbols_counter_style("foo(cyclic \"a\")").has_value());
    CHECK(!parse_symbols_counter_style("symbols(cyclic \"a\") extra").has_value());
  }
  {
    // symbols() works in list-style-type, the list-style shorthand and counter().
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "ul.a { list-style-type: symbols(cyclic \"+\"); }"
        "ul.b { list-style-type: symbols(\"x\" \"y\"); }"
        "ol.c { list-style: symbols(numeric \"0\" \"1\") inside; }"
        "body { counter-reset: c 1; }"
        "p::before { counter-increment: c; content: counter(c, symbols(numeric \"0\" \"1\")) \":\"; }"
        "</style></head><body>"
        "<ul class='a'><li>one</li><li>two</li></ul>"
        "<ul class='b'><li>first</li><li>second</li></ul>"
        "<ol class='c'><li>alpha</li><li>beta</li></ol>"
        "<p>item</p></body>", ps, 40);
    auto has_line = [&](std::string_view needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) != std::string::npos) return true;
      }
      return false;
    };
    CHECK(has_line("+ one"));
    CHECK(has_line("+ two"));
    CHECK(has_line("x first"));
    CHECK(has_line("y second"));
    CHECK(has_line("1 alpha"));
    CHECK(has_line("10 beta"));
    CHECK(has_line("10:item"));
  }
}

void test_css_counter_style() {
  {
    StyleSheet sheet;
    sheet.add_css(R"CSS(
      @counter-style thumbs { system: cyclic; symbols: "x"; suffix: " "; }
      @counter-style cyc { system: cyclic; symbols: "a" "b" "c"; }
      @counter-style bin { system: numeric; symbols: "0" "1"; }
      @counter-style alpha2 { system: alphabetic; symbols: "a" "b"; }
      @counter-style sym2 { system: symbolic; symbols: "a" "b"; }
      @counter-style fixed3 { system: fixed 3; symbols: "a" "b"; }
      @counter-style add { system: additive; additive-symbols: 10 "X", 5 "V", 1 "I"; }
      @counter-style addzero { system: additive; additive-symbols: 10 "X", 0 "Z"; }
      @counter-style badadd { system: additive; additive-symbols: 1 "a", 2 "b"; }
      @counter-style parens { system: numeric; symbols: "0" "1"; negative: "(" ")"; }
      @counter-style padded { system: numeric; symbols: "0" "1"; pad: 4 "0"; prefix: "["; suffix: "]"; }
      @counter-style padrev { system: numeric; symbols: "0" "1"; pad: "0" 4; suffix: " "; }
      @counter-style badprefix { system: cyclic; symbols: "x"; prefix: a b; suffix: " "; }
      @counter-style nosym { }
      @counter-style ranged { system: cyclic; symbols: "a" "b"; range: 1 2; fallback: upper-alpha; }
      @counter-style badrange { system: cyclic; symbols: "a" "b"; range: 5 1; }
      @counter-style base { system: numeric; symbols: "0" "1"; suffix: ") "; }
      @counter-style derived { system: extends base; prefix: "("; }
      @counter-style loopa { system: cyclic; symbols: "a"; range: 1 1; fallback: loopb; }
      @counter-style loopb { system: cyclic; symbols: "b"; range: 1 1; fallback: loopa; }
      @counter-style decimal { system: cyclic; symbols: "no"; }
      @counter-style repeated { system: cyclic; symbols: "a"; symbols: 123; suffix: " "; suffix: 123; }
    )CSS");
    const auto& cs = sheet.counter_styles();
    auto fmt = [&](std::string_view name, int v) { return format_counter_name(name, v, cs); };
    auto marker = [&](ListStyleType t, std::string_view name, int v) { return format_list_marker(t, name, v, cs); };
    CHECK(fmt("thumbs", 1) == "x");
    CHECK(fmt("thumbs", 99) == "x");
    CHECK(fmt("cyc", 1) == "a" && fmt("cyc", 2) == "b" && fmt("cyc", 3) == "c");
    CHECK(fmt("cyc", 4) == "a");
    CHECK(fmt("cyc", 0) == "c");
    CHECK(fmt("cyc", -1) == "b");
    CHECK(fmt("bin", 5) == "101");
    CHECK(fmt("bin", 0) == "0");
    CHECK(fmt("bin", -2) == "-10");
    CHECK(fmt("alpha2", 1) == "a" && fmt("alpha2", 2) == "b");
    CHECK(fmt("alpha2", 3) == "aa" && fmt("alpha2", 4) == "ab" && fmt("alpha2", 5) == "ba");
    CHECK(fmt("sym2", 1) == "a" && fmt("sym2", 2) == "b");
    CHECK(fmt("sym2", 3) == "aa" && fmt("sym2", 4) == "bb" && fmt("sym2", 5) == "aaa");
    CHECK(fmt("fixed3", 3) == "a" && fmt("fixed3", 4) == "b");
    CHECK(fmt("fixed3", 2) == "2" && fmt("fixed3", 5) == "5");
    CHECK(fmt("add", 10) == "X" && fmt("add", 6) == "VI" && fmt("add", 15) == "XV" && fmt("add", 3) == "III");
    CHECK(fmt("addzero", 0) == "Z");
    CHECK(fmt("addzero", 1) == "1");
    CHECK(fmt("badadd", 1) == "1");
    CHECK(fmt("parens", -2) == "(10)");
    CHECK(fmt("padded", 1) == "0001");
    CHECK(fmt("padded", 5) == "0101");
    CHECK(fmt("padded", -1) == "-001");
    CHECK(fmt("padrev", 1) == "0001");
    CHECK(fmt("badprefix", 1) == "x");
    CHECK(marker(ListStyleType::Custom, "badprefix", 1) == "x ");
    CHECK(fmt("nosym", 2) == "2");
    CHECK(fmt("ranged", 1) == "a" && fmt("ranged", 2) == "b" && fmt("ranged", 3) == "C");
    CHECK(fmt("ranged", 28) == "AB");
    CHECK(fmt("badrange", 1) == "a" && fmt("badrange", 3) == "a");
    CHECK(fmt("derived", 2) == "10");
    CHECK(fmt("loopa", 2) == "2" && fmt("loopb", 2) == "2");
    CHECK(fmt("decimal", 3) == "3");
    CHECK(fmt("missing-style", 4) == "4");
    CHECK(fmt("repeated", 1) == "a");
    CHECK(marker(ListStyleType::Custom, "padded", 1) == "[0001]");
    CHECK(marker(ListStyleType::Custom, "derived", 2) == "(10) ");
    CHECK(marker(ListStyleType::Custom, "ranged", 3) == "C. ");
    CHECK(marker(ListStyleType::Decimal, "", 5) == "5. ");
    CHECK(marker(ListStyleType::LowerRoman, "", 4) == "iv. ");
    CHECK(marker(ListStyleType::DecimalLeadingZero, "", 3) == "03. ");
    CHECK(marker(ListStyleType::DecimalLeadingZero, "", -1) == "-1. ");
    CHECK(marker(ListStyleType::Disc, "", 1) == "\xE2\x80\xA2 ");
    CHECK(marker(ListStyleType::Custom, "missing-style", 4) == "4. ");
    CHECK(marker(ListStyleType::None, "", 1).empty());
  }
  {
    // @counter-style rules integrate with list markers, the list-style shorthand and counter().
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "@counter-style thumbs { system: cyclic; symbols: \"+\"; suffix: \" \"; }"
        "@counter-style bin { system: numeric; symbols: \"0\" \"1\"; prefix: \"(\"; suffix: \") \"; }"
        "ul.x { list-style-type: thumbs; }"
        "ol.y { list-style: bin inside; }"
        "body { counter-reset: c 1; }"
        "p::before { counter-increment: c; content: counter(c, bin) \":\"; }"
        "</style></head><body>"
        "<ul class='x'><li>one</li><li>two</li></ul>"
        "<ol class='y'><li>alpha</li></ol>"
        "<p>item</p></body>", ps, 40);
    auto has_line = [&](std::string_view needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) != std::string::npos) return true;
      }
      return false;
    };
    CHECK(has_line("+ one"));
    CHECK(has_line("+ two"));
    CHECK(has_line("(1) alpha"));
    // counter() returns the representation only (no prefix/suffix) and uses the custom style.
    CHECK(has_line("10:item"));
  }
  {
    // Custom names are case-sensitive; declaration order selects the last style.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "@counter-style Case { system: cyclic; symbols: \"A\"; suffix: \" \"; }"
        "@counter-style Case { system: cyclic; symbols: \"B\"; suffix: \" \"; }"
        "ul.one { list-style-type: Case; }"
        "ul.two { list-style-type: case; }"
        "</style></head><body>"
        "<ul class='one'><li>upper</li></ul>"
        "<ul class='two'><li>lower</li></ul>"
        "</body>", ps, 40);
    auto has_line = [&](std::string_view needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) != std::string::npos) return true;
      }
      return false;
    };
    CHECK(has_line("B upper"));
    CHECK(!has_line("A upper"));
    CHECK(has_line("1. lower"));
  }
}

void test_css_predefined_counter_styles() {
  const std::map<std::string, CounterStyle> no_custom;
  auto fmt = [&](std::string_view name, int v) { return format_counter_name(name, v, no_custom); };
  auto marker = [&](std::string_view name, int v) {
    return format_list_marker(ListStyleType::Custom, name, v, no_custom);
  };

  // Numeric scripts and aliases.
  CHECK(fmt("arabic-indic", 12) == u8({0x661, 0x662}));
  CHECK(fmt("bengali", 10) == u8({0x9E7, 0x9E6}));
  CHECK(fmt("khmer", 12) == u8({0x17E1, 0x17E2}));
  CHECK(fmt("cambodian", 12) == fmt("khmer", 12));
  CHECK(fmt("persian", 9) == u8({0x6F9}));
  CHECK(fmt("cjk-decimal", 0) == u8({0x3007}));
  CHECK(fmt("cjk-decimal", 12) == u8({0x4E00, 0x4E8C}));
  CHECK(marker("cjk-decimal", 3) == u8({0x4E09, 0x3001}));

  // Additive styles.
  CHECK(fmt("armenian", 1) == u8({0x531}));
  CHECK(fmt("armenian", 11) == u8({0x53A, 0x531}));
  CHECK(fmt("upper-armenian", 11) == fmt("armenian", 11));
  CHECK(fmt("lower-armenian", 1) == u8({0x561}));
  CHECK(fmt("armenian", 10000) == "10000");
  CHECK(fmt("georgian", 1) == u8({0x10D0}));
  CHECK(fmt("georgian", 100) == u8({0x10E0}));
  CHECK(fmt("georgian", 10000) == u8({0x10F5}));
  CHECK(fmt("georgian", 20000) == "20000");
  CHECK(fmt("hebrew", 1) == u8({0x5D0}));
  CHECK(fmt("hebrew", 15) == u8({0x5D8, 0x5D5}));
  CHECK(fmt("hebrew", 16) == u8({0x5D8, 0x5D6}));
  CHECK(fmt("hebrew", 19) == u8({0x5D9, 0x5D8}));
  CHECK(fmt("hebrew", 100) == u8({0x5E7}));
  CHECK(fmt("hebrew", 1000) == u8({0x5D0, 0x5F3}));
  CHECK(fmt("hebrew", 10000) == u8({0x5D9, 0x5F3}));

  // Alphabetic styles.
  CHECK(fmt("hiragana", 1) == u8({0x3042}));
  CHECK(fmt("hiragana", 2) == u8({0x3044}));
  CHECK(marker("hiragana", 1) == u8({0x3042, 0x3001}));
  CHECK(fmt("hiragana-iroha", 1) == u8({0x3044}));
  CHECK(fmt("hiragana-iroha", 2) == u8({0x308D}));
  CHECK(fmt("katakana", 1) == u8({0x30A2}));
  CHECK(fmt("katakana-iroha", 1) == u8({0x30A4}));
  CHECK(marker("katakana-iroha", 1) == u8({0x30A4, 0x3001}));

  // Disclosure glyphs and suffix.
  CHECK(marker("disclosure-open", 1) == u8({0x25BE, 0x20}));
  CHECK(marker("disclosure-closed", 1) == u8({0x25B8, 0x20}));

  // Fixed CJK ordinals with cjk-decimal fallback.
  CHECK(fmt("cjk-earthly-branch", 1) == u8({0x5B50}));
  CHECK(fmt("cjk-earthly-branch", 12) == u8({0x4EA5}));
  CHECK(fmt("cjk-earthly-branch", 13) == u8({0x4E00, 0x4E09}));
  CHECK(marker("cjk-earthly-branch", 1) == u8({0x5B50, 0x3001}));
  CHECK(fmt("cjk-heavenly-stem", 1) == u8({0x7532}));
  CHECK(fmt("cjk-heavenly-stem", 10) == u8({0x7678}));
  CHECK(fmt("cjk-heavenly-stem", 11) == u8({0x4E00, 0x4E00}));

  // Japanese and Korean longhand styles.
  CHECK(fmt("japanese", 0) == u8({0x3007}));
  CHECK(fmt("japanese", 10) == u8({0x5341}));
  CHECK(fmt("japanese", 11) == u8({0x5341, 0x4E00}));
  CHECK(fmt("japanese", 20) == u8({0x4E8C, 0x5341}));
  CHECK(fmt("japanese", 100) == u8({0x767E}));
  CHECK(fmt("japanese", 101) == u8({0x767E, 0x4E00}));
  CHECK(fmt("japanese", 1111) == u8({0x5343, 0x767E, 0x5341, 0x4E00}));
  CHECK(fmt("japanese", 6001) == u8({0x516D, 0x5343, 0x4E00}));
  CHECK(fmt("japanese", -1) == u8({0x30DE, 0x30A4, 0x30CA, 0x30B9, 0x4E00}));
  CHECK(marker("japanese", 1) == u8({0x4E00, 0x3001}));
  CHECK(fmt("japanese-informal", 1111) == fmt("japanese", 1111));
  CHECK(fmt("japanese-formal", 0) == u8({0x96F6}));
  CHECK(fmt("japanese-formal", 1111) ==
        u8({0x58F1, 0x9621, 0x58F1, 0x767E, 0x58F1, 0x62FE, 0x58F1}));
  CHECK(fmt("korean-hangul", 1111) ==
        u8({0xC77C, 0xCC9C, 0xC77C, 0xBC31, 0xC77C, 0xC2ED, 0xC77C}));
  CHECK(marker("korean-hangul", 1) == u8({0xC77C, 0x2C, 0x20}));
  CHECK(fmt("korean-hangul-formal", 1) == fmt("korean-hangul", 1));
  CHECK(fmt("korean-hanja", 1111) == u8({0x5343, 0x767E, 0x5341, 0x4E00}));
  CHECK(fmt("korean-hanja-informal", 1111) == fmt("korean-hanja", 1111));
  CHECK(fmt("korean-hanja-formal", 1111) ==
        u8({0x58F9, 0x4EDF, 0x58F9, 0x767E, 0x58F9, 0x62FE, 0x58F9}));

  // Chinese longhand styles.
  CHECK(fmt("simp-chinese", 0) == u8({0x96F6}));
  CHECK(fmt("simp-chinese", 1) == u8({0x4E00}));
  CHECK(fmt("simp-chinese", 9) == u8({0x4E5D}));
  CHECK(fmt("simp-chinese", 10) == u8({0x5341}));
  CHECK(fmt("simp-chinese", 11) == u8({0x5341, 0x4E00}));
  CHECK(fmt("simp-chinese", 19) == u8({0x5341, 0x4E5D}));
  CHECK(fmt("simp-chinese", 20) == u8({0x4E8C, 0x5341}));
  CHECK(fmt("simp-chinese", 21) == u8({0x4E8C, 0x5341, 0x4E00}));
  CHECK(fmt("simp-chinese", 99) == u8({0x4E5D, 0x5341, 0x4E5D}));
  CHECK(fmt("simp-chinese", 100) == u8({0x4E00, 0x767E}));
  CHECK(fmt("simp-chinese", 101) == u8({0x4E00, 0x767E, 0x96F6, 0x4E00}));
  CHECK(fmt("simp-chinese", 110) == u8({0x4E00, 0x767E, 0x4E00, 0x5341}));
  CHECK(fmt("simp-chinese", 111) == u8({0x4E00, 0x767E, 0x4E00, 0x5341, 0x4E00}));
  CHECK(fmt("simp-chinese", 1001) == u8({0x4E00, 0x5343, 0x96F6, 0x4E00}));
  CHECK(fmt("simp-chinese", 1010) == u8({0x4E00, 0x5343, 0x96F6, 0x4E00, 0x5341}));
  CHECK(fmt("simp-chinese", 6001) == u8({0x516D, 0x5343, 0x96F6, 0x4E00}));
  CHECK(fmt("simp-chinese", -1) == u8({0x8D1F, 0x4E00}));
  CHECK(fmt("simp-chinese", 10000) == u8({0x4E00, 0x3007, 0x3007, 0x3007, 0x3007}));
  CHECK(marker("simp-chinese", 101) == u8({0x4E00, 0x767E, 0x96F6, 0x4E00, 0x3001}));
  CHECK(fmt("simp-chinese-informal", 101) == fmt("simp-chinese", 101));
  CHECK(fmt("simp-chinese-formal", 2) == u8({0x8D30}));
  CHECK(fmt("simp-chinese-formal", 3) == u8({0x53C1}));
  CHECK(fmt("simp-chinese-formal", 6) == u8({0x9646}));
  CHECK(fmt("simp-chinese-formal", 10) == u8({0x58F9, 0x62FE}));
  CHECK(fmt("simp-chinese-formal", 111) ==
        u8({0x58F9, 0x4F70, 0x58F9, 0x62FE, 0x58F9}));
  CHECK(fmt("simp-chinese-formal", -1) == u8({0x8D1F, 0x58F9}));
  CHECK(fmt("trad-chinese", 111) == u8({0x4E00, 0x767E, 0x4E00, 0x5341, 0x4E00}));
  CHECK(fmt("trad-chinese", -1) == u8({0x8CA0, 0x4E00}));
  CHECK(fmt("trad-chinese-informal", 111) == fmt("trad-chinese", 111));
  CHECK(fmt("cjk-ideographic", 111) == fmt("trad-chinese", 111));
  CHECK(fmt("trad-chinese-formal", 236) ==
        u8({0x8CB3, 0x4F70, 0x53C3, 0x62FE, 0x9678}));
  CHECK(fmt("trad-chinese-formal", -1) == u8({0x8CA0, 0x58F9}));

  // Ethiopic numeric.
  CHECK(fmt("ethiopic-numeric", 1) == u8({0x1369}));
  CHECK(marker("ethiopic-numeric", 1) == u8({0x1369, 0x2F, 0x20}));
  CHECK(fmt("ethiopic-numeric", 100) == u8({0x137B}));
  CHECK(fmt("ethiopic-numeric", 78010092) ==
        u8({0x1378, 0x1370, 0x137B, 0x1369, 0x137C, 0x137A, 0x136A}));
  CHECK(fmt("ethiopic-numeric", 0) == "0");
  CHECK(fmt("ethiopic-numeric", -1) == "-1");

  // N'Ko ordinal.
  CHECK(fmt("nko-ordinal", 0) == u8({0x7C0, 0x323}));
  CHECK(fmt("nko-ordinal", 1) == u8({0x7C1, 0x307}));
  CHECK(fmt("nko-ordinal", 2) == u8({0x7C2, 0x323}));
  CHECK(fmt("nko-ordinal", 10) == u8({0x7C1, 0x7C0, 0x323}));
  CHECK(fmt("nko-ordinal", 11) == u8({0x7C1, 0x7C1, 0x307}));
  CHECK(fmt("nko-ordinal", 21) == u8({0x7C2, 0x7C1, 0x307}));
  CHECK(fmt("nko-ordinal", -1) == "-" + u8({0x7C1, 0x307}));
  CHECK(marker("nko-ordinal", 1) == u8({0x7C1, 0x307}) + " - ");

  // Custom styles can extend predefined simple and complex styles.
  {
    StyleSheet sheet;
    sheet.add_css(R"CSS(
      @counter-style myhtml { system: extends japanese-formal; suffix: ") "; }
      @counter-style myhanja { system: extends korean-hanja; suffix: ") "; }
      @counter-style mycn { system: extends simp-chinese; suffix: ") "; }
      @counter-style myeth { system: extends ethiopic-numeric; suffix: ") "; }
      @counter-style mynko { system: extends nko-ordinal; suffix: ") "; }
    )CSS");
    const auto& cs = sheet.counter_styles();
    CHECK(format_counter_name("myhtml", 1111, cs) ==
          u8({0x58F1, 0x9621, 0x58F1, 0x767E, 0x58F1, 0x62FE, 0x58F1}));
    CHECK(format_list_marker(ListStyleType::Custom, "myhtml", 1111, cs) ==
          u8({0x58F1, 0x9621, 0x58F1, 0x767E, 0x58F1, 0x62FE, 0x58F1, 0x29, 0x20}));
    CHECK(format_counter_name("myhanja", 1111, cs) == u8({0x5343, 0x767E, 0x5341, 0x4E00}));
    CHECK(format_counter_name("mycn", 101, cs) == u8({0x4E00, 0x767E, 0x96F6, 0x4E00}));
    CHECK(format_counter_name("myeth", 100, cs) == u8({0x137B}));
    CHECK(format_counter_name("mynko", 11, cs) == u8({0x7C1, 0x7C1, 0x307}));
  }

  // list-style-type routes predefined names through the builtin styles,
  // including the disclosure styles that previously mapped to square.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "ul.a { list-style-type: disclosure-open; }"
        "ol.b { list-style-type: simp-chinese; }"
        "ol.c { list-style-type: arabic-indic; }"
        "</style></head><body>"
        "<ul class='a'><li>item</li></ul>"
        "<ol class='b'><li>one</li><li>two</li></ol>"
        "<ol class='c'><li>first</li></ol>"
        "</body>", ps, 40);
    auto has_line = [&](std::string_view needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) != std::string::npos) return true;
      }
      return false;
    };
    CHECK(has_line(u8({0x25BE, 0x20}) + "item"));
    CHECK(has_line(u8({0x4E00, 0x3001}) + "one"));
    CHECK(has_line(u8({0x4E8C, 0x3001}) + "two"));
    CHECK(has_line(u8({0x661, 0x2E, 0x20}) + "first"));
  }
}

void test_css_filter_opacity() {
  // Parsing of filter and opacity.
  {
    const PageContent pc = parse_page("<!doctype html><div>x</div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    CHECK(el != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (el != nullptr) sheet.apply(*el, st);
      return st;
    };
    const ComputedStyle f = styled(
        "div { filter: brightness(50%) grayscale(20%) hue-rotate(0.25turn) sepia(0) invert(1) opacity(25%); }");
    CHECK(f.filters.size() == 6);
    if (f.filters.size() == 6) {
      CHECK(f.filters[0].kind == FilterKind::Brightness && f.filters[0].value == 0.5);
      CHECK(f.filters[1].kind == FilterKind::Grayscale && f.filters[1].value == 0.2);
      CHECK(f.filters[2].kind == FilterKind::HueRotate && f.filters[2].value == 90.0);
      CHECK(f.filters[3].kind == FilterKind::Sepia && f.filters[3].value == 0.0);
      CHECK(f.filters[4].kind == FilterKind::Invert && f.filters[4].value == 1.0);
      CHECK(f.filters[5].kind == FilterKind::Opacity && f.filters[5].value == 0.25);
    }
    CHECK(styled("div { filter: grayscale(2) saturate(-1) brightness(1.5) contrast(50%); }").filters.size() == 4);
    CHECK(styled("div { filter: grayscale(2); }").filters[0].value == 1.0);
    CHECK(styled("div { filter: saturate(-1); }").filters[0].value == 0.0);
    CHECK(styled("div { filter: none; }").filters.empty());
    // blur() and drop-shadow() are represented; invalid functions keep the previous declaration.
    const ComputedStyle blur_ds = styled("div { filter: invert(1); filter: blur(2px) drop-shadow(1px 2px red); }");
    CHECK(blur_ds.filters.size() == 2);
    if (blur_ds.filters.size() == 2) {
      CHECK(blur_ds.filters[0].kind == FilterKind::Blur && blur_ds.filters[0].value == 2.0);
      CHECK(blur_ds.filters[1].kind == FilterKind::DropShadow);
      CHECK(blur_ds.filters[1].dx == 1.0 && blur_ds.filters[1].dy == 2.0);
    }
    CHECK(styled("div { filter: invert(1); filter: bogus(2); }").filters.size() == 1);
    CHECK(styled("div { filter: invert(1); filter: brightness(abc); }").filters.size() == 1);
    CHECK(styled("div { filter: invert(1); filter: grayscale(1); filter: none; }").filters.empty());
    const ComputedStyle o = styled("div { opacity: 25%; }");
    CHECK(o.opacity == 0.25);
    CHECK(styled("div { opacity: 3; }").opacity == 1.0);
    CHECK(styled("div { opacity: -1; }").opacity == 0.0);
    const ComputedStyle bad = styled("div { opacity: 0.4; opacity: nope; }");
    CHECK(bad.opacity == 0.4);
    EXPECT_STR(filter_functions_string(f.filters),
               "brightness(0.5) grayscale(0.2) hue-rotate(90deg) sepia(0) invert(1) opacity(0.25)");
    EXPECT_STR(filter_functions_string({}), "none");
  }
  // Direct colour math.
  {
    const btui::term::Color white{15};
    const btui::term::Color red{xterm_rgb(255, 0, 0)};
    const std::vector<FilterFunction> gray = {{FilterKind::Grayscale, 1.0}};
    CHECK(apply_color_filters(red, gray, btui::term::Color{-1}, 1.0).v == xterm_rgb(54, 54, 54));
    const std::vector<FilterFunction> inv = {{FilterKind::Invert, 1.0}};
    CHECK(apply_color_filters(red, inv, btui::term::Color{-1}, 1.0).v == xterm_rgb(0, 255, 255));
    const std::vector<FilterFunction> bright = {{FilterKind::Brightness, 0.5}};
    CHECK(apply_color_filters(red, bright, btui::term::Color{-1}, 1.0).v == xterm_rgb(128, 0, 0));
    const std::vector<FilterFunction> sepia = {{FilterKind::Sepia, 1.0}};
    CHECK(apply_color_filters(red, sepia, btui::term::Color{-1}, 1.0).v == xterm_rgb(100, 89, 69));
    const std::vector<FilterFunction> desat = {{FilterKind::Saturate, 0.0}};
    CHECK(apply_color_filters(red, desat, btui::term::Color{-1}, 1.0).v == xterm_rgb(54, 54, 54));
    const std::vector<FilterFunction> contrast = {{FilterKind::Contrast, 0.0}};
    CHECK(apply_color_filters(red, contrast, btui::term::Color{-1}, 1.0).v == xterm_rgb(128, 128, 128));
    const std::vector<FilterFunction> hop = {{FilterKind::Opacity, 0.5}};
    CHECK(apply_color_filters(red, hop, white, 1.0).v == xterm_rgb(255, 128, 128));
    CHECK(apply_color_filters(red, {}, white, 0.5).v == xterm_rgb(255, 128, 128));
    CHECK(apply_color_filters(btui::term::Color{-1}, inv, white, 1.0).v == -1);
  }
  // Layout: filters and opacity transform text, backgrounds, borders and descendants.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"background-color:white\">"
        "<p style=\"color:red; opacity:0.5\">half</p>"
        "<p style=\"color:red; filter:grayscale(1)\">gray</p>"
        "<p style=\"color:red; filter:invert(1) brightness(0.5)\">order</p>"
        "<p style=\"color:red; background-color:red; opacity:0.5\">bg</p>"
        "</body>", ps, 40);
    const PageRun* half = find_run(rp, "half");
    CHECK(half && half->style.fg.v == xterm_rgb(255, 128, 128));
    CHECK(half && !half->style.dim);
    const PageRun* gray = find_run(rp, "gray");
    CHECK(gray && gray->style.fg.v == xterm_rgb(54, 54, 54));
    const PageRun* order = find_run(rp, "order");
    CHECK(order && order->style.fg.v == xterm_rgb(0, 128, 128));
    const PageRun* bg = find_run(rp, "bg");
    CHECK(bg && bg->style.fg.v == xterm_rgb(255, 128, 128));
    CHECK(bg && bg->style.bg.v == xterm_rgb(255, 128, 128));
  }
  {
    // Opacity and filters propagate from ancestors; zero opacity hides content.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"background-color:white\">"
        "<div style=\"filter:grayscale(1)\"><span style=\"color:red\">inherited</span></div>"
        "<div style=\"opacity:0.5\"><span style=\"color:red\">faded</span></div>"
        "<div style=\"filter:opacity(0)\">gone</div>"
        "</body>", ps, 40);
    const PageRun* inherited = find_run(rp, "inherited");
    CHECK(inherited && inherited->style.fg.v == xterm_rgb(54, 54, 54));
    const PageRun* faded = find_run(rp, "faded");
    CHECK(faded && faded->style.fg.v == xterm_rgb(255, 128, 128));
    CHECK(find_run(rp, "gone") == nullptr);
  }
  {
    // Border colours are filtered too.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"color:red; border:1px solid red; filter:invert(1)\">box</div></body>", ps, 20);
    const PageRun* box = find_run(rp, "box");
    CHECK(box && box->style.fg.v == xterm_rgb(0, 255, 255));
    bool border_cyan = false;
    for (const PageLine& l : rp.lines)
      for (const PageRun& r : l.runs)
        if (r.style.fg.v == xterm_rgb(0, 255, 255)) border_cyan = true;
    CHECK(border_cyan);
  }
  {
    // Image art receives filters: red/blue 4x2 PNG becomes cyan/yellow.
    PageState ps;
    const std::string html =
        "<!doctype html><head><style>img { display:block; filter: invert(1); }</style></head>"
        "<body><img src=\"data:image/png;base64," + std::string(kPng4x2B64) +
        "\" width=\"4\" height=\"2\"></body>";
    const PageContent pc = parse_page(html, "text/html; charset=utf-8");
    const RenderedPage rp = layout_document(pc.doc, ps, "http://example.com/", 20, nullptr,
                                            ImageCellPixels{1, 2});
    bool cyan = false, yellow = false;
    for (const PageLine& l : rp.lines)
      for (const PageRun& r : l.runs) {
        if (r.style.fg.v == xterm_rgb(0, 255, 255) && r.style.bg.v == xterm_rgb(0, 255, 255)) cyan = true;
        if (r.style.fg.v == xterm_rgb(255, 255, 0) && r.style.bg.v == xterm_rgb(255, 255, 0)) yellow = true;
      }
    CHECK(cyan && yellow);
  }
}

void test_css_selectors_advanced() {
  PageState ps;
  const RenderedPage rp = layout_css(R"HTML(<!doctype html><html><head><style>
    :root { --accent: #00ff00; }
    div:not(.z) { color: rgb(255,0,0); }
    [data-k="V" i] { font-weight: bold; }
    .x.y { font-style: italic; }
    p:nth-child(2n+1) { text-decoration: underline; }
    p:nth-child(1 of .x) { text-decoration: line-through; }
    p + span.adj { color: #0000ff; }
    div:has(> span.adj) p:first-child { text-indent: 2ch; }
    span { color: var(--accent); }
    :is(#p1, #p3) { color: rgb(0, 0, 255); }
  </style></head><body>
    <div class="x y" data-k="v"><p id="p1">one <span>green</span></p><p id="p2" class="x">two</p><span class="adj">adj</span></div>
  </body></html>)HTML",
                                              ps, 60);
  const int l1 = line_with(rp, "one");
  CHECK(l1 >= 0);
  if (l1 >= 0) EXPECT_STR(line_text(rp.lines[static_cast<size_t>(l1)]), "  one green");
  const PageRun* one = find_run(rp, "one");
  const PageRun* green = find_run(rp, "green");
  const PageRun* two = find_run(rp, "two");
  const PageRun* adj = find_run(rp, "adj");
  CHECK(one && green && two && adj);
  if (one && green && two && adj) {
    CHECK(one->style.fg.v == xterm_rgb(0, 0, 255));
    CHECK(one->style.underline && !one->style.strike);
    CHECK(green->style.fg.v == xterm_rgb(0, 255, 0));
    CHECK(two->style.fg.v == xterm_rgb(255, 0, 0));
    CHECK(two->style.bold);
    CHECK(!two->style.underline && two->style.strike);
    CHECK(adj->style.fg.v == xterm_rgb(0, 0, 255));
  }

  auto p_fg = [](const std::string& css, int rows = 24) -> int {
    PageState ps2;
    const RenderedPage r = layout_css("<!doctype html><head><style>" + css +
                                         "</style></head><body><p>x</p></body>",
                                     ps2, 80, rows);
    const PageRun* run = find_run(r, "x");
    return run != nullptr ? run->style.fg.v : -99;
  };
  CHECK(p_fg("p { color: #0000ff }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("@media (min-width: 100000px) { p { color: #ff0000 } }") == -1);
  CHECK(p_fg("@media (max-width: 100000px) { p { color: #0000ff } }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("@supports (display: grid) { p { color: #0000ff } }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("@supports (display: frobnicate) { p { color: #ff0000 } }") == -1);
  CHECK(p_fg("@supports not (display: frobnicate) { p { color: #00ff00 } }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("p { color: #ff0000 !important } p { color: #0000ff }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: #ff0000 } p { color: revert; }") == -1);
  CHECK(p_fg("@layer base { p { color: #00ff00 } } @layer theme { p { color: #ff0000 } }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("@layer base { p { color: #00ff00 } } @layer theme { p { color: #ff0000 } } @layer base { p { color: #0000ff } }") ==
        xterm_rgb(255, 0, 0));
  CHECK(p_fg("@layer theme { p { color: #ff0000 } } p { color: #0000ff }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("@layer theme { p { color: #ff0000 !important } } p { color: #0000ff !important }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("@layer a { p { color: #00ff00 !important } } @layer b { p { color: #ff0000 !important } }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("@layer a { p { color: #00ff00 } } @layer b { p { color: #ff0000; color: revert-layer } }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("@layer b, a; @layer a { p { color: #ff0000 } } @layer b { p { color: #0000ff } }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { --x: #0000ff; color: var(--x) }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("p { color: var(--missing, #00ff00) }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("p { color: rgb(calc(100 + 155), max(0, 0), min(255, 0)) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: rgb(calc(255 - env(safe-area-inset-left)), 0, 0) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: ButtonText }") == -1);
  CHECK(p_fg("p { color: rgb(from red r g b) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: hsl(from red h s l) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: contrast-color(white) }") == xterm_rgb(0, 0, 0));
  CHECK(p_fg("p { color: device-cmyk(0% 100% 100% 0%) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: color-mix(in srgb-linear, red, blue) }") == xterm_rgb(188, 0, 188));
  CHECK(p_fg("p { color: rgb(calc(round(4.6) * 50), calc(pow(2, 2) * 25), calc(sqrt(25) * 51)) }") ==
        xterm_rgb(255, 100, 255));
  CHECK(p_fg("p { color: hsl(120 100% 25%) }") == rgb_to_xterm(0, 128, 0));
  CHECK(p_fg("p { color: var(--bad) }") == -1);
  CHECK(p_fg("@media (min-height: 300px) { p { color: #0000ff } }", 20) == xterm_rgb(0, 0, 255));
  CHECK(p_fg("@media (min-height: 300px) { p { color: #0000ff } }", 10) == -1);
  CHECK(p_fg("@media (orientation: landscape) { p { color: #0000ff } }", 20) == xterm_rgb(0, 0, 255));

  {
    PageState ps3;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>p { color: #ff0000 !important }</style></head>"
        "<body><p style=\"color: #00ff00 !important\">x</p><p style=\"color: #0000ff\">y</p></body>",
        ps3, 40);
    const PageRun* x = find_run(r, "x");
    const PageRun* y = find_run(r, "y");
    CHECK(x && x->style.fg.v == xterm_rgb(0, 255, 0));
    CHECK(y && y->style.fg.v == xterm_rgb(255, 0, 0));
  }
}

void test_css_layout_flex_grid() {
  auto flex = [](const std::string& decl, const std::string& items, int w = 60) {
    PageState ps;
    return layout_css("<!doctype html><body><div style=\"" + decl + "\">" + items + "</div></body>", ps, w);
  };
  {
    const RenderedPage r = flex("display:flex", "<div>A</div><div>B</div><div>C</div>");
    CHECK(r.lines.size() == 1);
    if (!r.lines.empty()) EXPECT_STR(line_text(r.lines[0]), "ABC");
  }
  {
    const RenderedPage r = flex("display:flex; column-gap:2ch", "<div>A</div><div>B</div><div>C</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "A  B  C");
  }
  {
    const RenderedPage r = flex("display:flex; width:11ch; justify-content:space-between", "<div>A</div><div>B</div><div>C</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "A    B    C");
  }
  {
    const RenderedPage r = flex("display:flex; width:9ch; justify-content:center", "<div>A</div><div>B</div><div>C</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "   ABC");
  }
  {
    const RenderedPage r = flex("display:flex; width:7ch; justify-content:flex-end", "<div>A</div><div>B</div><div>C</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "    ABC");
  }
  {
    const RenderedPage r = flex("display:flex; width:11ch; justify-content:space-around", "<div>A</div><div>B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "  A     B");
  }
  {
    const RenderedPage r = flex("display:flex; width:11ch; justify-content:space-evenly", "<div>A</div><div>B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "   A   B");
  }
  {
    const RenderedPage r = flex("display:flex; width:10ch", "<div style=\"flex:1\">A</div><div style=\"flex:1\">B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "A    B");
  }
  {
    const RenderedPage r = flex("display:flex; width:12ch", "<div style=\"flex-grow:1\">A</div><div style=\"flex-grow:2\">B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "A    B");
  }
  {
    const RenderedPage r = flex("display:flex; flex-wrap:wrap; width:4ch", "<div>aa</div><div>bb</div><div>cc</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "aabb");
      EXPECT_STR(line_text(r.lines[1]), "cc");
    }
  }
  {
    const RenderedPage r = flex("display:flex; flex-wrap:wrap; width:5ch; column-gap:1ch", "<div>aa</div><div>bb</div><div>cc</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "aa bb");
      EXPECT_STR(line_text(r.lines[1]), "cc");
    }
  }
  {
    const RenderedPage r = flex("display:flex; flex-direction:row-reverse; width:10ch", "<div>A</div><div>B</div><div>C</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "       CBA");
  }
  {
    const RenderedPage r = flex("display:flex", "<div style=\"order:2\">A</div><div style=\"order:1\">B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "BA");
  }
  {
    const RenderedPage r = flex("display:flex; flex-direction:column; row-gap:1lh", "<div>A</div><div>B</div>");
    CHECK(r.lines.size() == 3);
    if (r.lines.size() == 3) {
      EXPECT_STR(line_text(r.lines[0]), "A");
      EXPECT_STR(line_text(r.lines[1]), "");
      EXPECT_STR(line_text(r.lines[2]), "B");
    }
  }
  {
    const RenderedPage r = flex("display:flex; flex-direction:column; align-items:center; width:9ch", "<div>A</div><div>B</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "    A");
      EXPECT_STR(line_text(r.lines[1]), "    B");
    }
  }
  {
    const RenderedPage r = flex("display:flex; flex-direction:column; height:3lh; width:9ch",
                                 "<div style=\"flex-grow:1\">A</div><div style=\"flex-grow:1\">B</div>");
    CHECK(r.lines.size() == 3);
    if (r.lines.size() == 3) {
      EXPECT_STR(line_text(r.lines[0]), "A");
      EXPECT_STR(line_text(r.lines[1]), "");
      EXPECT_STR(line_text(r.lines[2]), "B");
    }
  }
  {
    const RenderedPage r = flex("display:flex; align-items:flex-end",
                                 "<div style=\"width:1ch\">A</div><div style=\"width:1ch\">B<br>C</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), " B");
      EXPECT_STR(line_text(r.lines[1]), "AC");
    }
  }
  {
    const RenderedPage r = flex("display:flex; align-items:center",
                                 "<div style=\"width:1ch\">A</div><div style=\"width:1ch\">B<br>C</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "AB");
      EXPECT_STR(line_text(r.lines[1]), " C");
    }
  }

  auto grid = [](const std::string& decl, const std::string& items, int w = 60) {
    PageState ps;
    return layout_css("<!doctype html><body><div style=\"" + decl + "\">" + items + "</div></body>", ps, w);
  };
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:5ch 5ch; column-gap:1ch",
                                "<div>A</div><div>B</div><div>C</div><div>D</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "A     B");
      EXPECT_STR(line_text(r.lines[1]), "C     D");
    }
  }
  {
    const RenderedPage r = grid("display:grid; width:9ch; grid-template-columns:1fr 2fr", "<div>A</div><div>B</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "A  B");
  }
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:repeat(3, 2ch)",
                                "<div>A</div><div>B</div><div>C</div><div>D</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "A B C");
      EXPECT_STR(line_text(r.lines[1]), "D");
    }
  }
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:5ch; row-gap:1lh", "<div>A</div><div>B</div>");
    CHECK(r.lines.size() == 3);
    if (r.lines.size() == 3) {
      EXPECT_STR(line_text(r.lines[0]), "A");
      EXPECT_STR(line_text(r.lines[1]), "");
      EXPECT_STR(line_text(r.lines[2]), "B");
    }
  }
  {
    const RenderedPage r = grid(
        "display:grid; grid-template-columns:4ch 4ch; grid-template-rows:auto auto; "
        "grid-template-areas:'head head' 'side main'",
        "<div style=\"grid-area:head\">H</div><div style=\"grid-area:side\">S</div><div style=\"grid-area:main\">M</div>");
    CHECK(r.lines.size() == 2);
    if (r.lines.size() == 2) {
      EXPECT_STR(line_text(r.lines[0]), "H");
      EXPECT_STR(line_text(r.lines[1]), "S   M");
    }
  }
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:4ch 4ch 4ch",
                                "<div style=\"grid-column:2 / 4; grid-row:1\">X</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "    X");
  }
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:repeat(3, 4ch)",
                                "<div style=\"grid-column:span 2\">X</div><div>Y</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "X       Y");
  }
  {
    const RenderedPage r = grid("display:grid; grid-template-columns:10ch; justify-items:center", "<div>A</div>");
    CHECK(!r.lines.empty() && line_text(r.lines[0]) == "    A");
  }
}

void test_css_boxes_text_visual() {
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"border:1px solid #ff0000; padding:0 1ch; background-color:#0000ff\">hi</div></body>",
        ps, 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      const std::string top = line_text(rp.lines[0]);
      const std::string mid = line_text(rp.lines[1]);
      const std::string bot = line_text(rp.lines[2]);
      CHECK(line_width(rp.lines[0]) == 20 && line_width(rp.lines[1]) == 20 && line_width(rp.lines[2]) == 20);
      CHECK(top.rfind("\xE2\x94\x8C", 0) == 0 && top.size() >= 6);
      CHECK(bot.rfind("\xE2\x94\x94", 0) == 0);
      CHECK(mid.find("\xE2\x94\x82 hi") == 0);
      CHECK(rp.lines[0].runs[0].style.fg.v == xterm_rgb(255, 0, 0));
      CHECK(rp.lines[0].runs[0].style.bg.v == xterm_rgb(0, 0, 255));
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch; margin-left:auto; margin-right:auto\">hi</div></body>", ps, 80);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) EXPECT_STR(line_text(rp.lines[0]), std::string(38, ' ') + "hi");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"box-sizing:border-box; width:6ch; padding:0 1ch; border:1px solid red\">ab</div></body>",
        ps, 40);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_width(rp.lines[0]) == 6);
      EXPECT_STR(line_text(rp.lines[1]), "\xE2\x94\x82 ab \xE2\x94\x82");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css("<!doctype html><body><div style=\"height:2lh\">a<br>b<br>c</div></body>", ps, 40);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      EXPECT_STR(line_text(rp.lines[0]), "a");
      EXPECT_STR(line_text(rp.lines[1]), "b");
      EXPECT_STR(line_text(rp.lines[2]), "c");
    }
    const RenderedPage clipped = layout_css(
        "<!doctype html><body><div style=\"height:2lh; overflow:hidden\">a<br>b<br>c</div></body>", ps, 40);
    CHECK(clipped.lines.size() == 2);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css("<!doctype html><body><div style=\"min-height:3lh\">a</div></body>", ps, 40);
    CHECK(rp.lines.size() == 3);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css("<!doctype html><body><div style=\"max-height:1lh\">a<br>b</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    const RenderedPage clipped = layout_css(
        "<!doctype html><body><div style=\"max-height:1lh; overflow:hidden\">a<br>b</div></body>", ps, 40);
    CHECK(clipped.lines.size() == 1);
    if (!clipped.lines.empty()) EXPECT_STR(line_text(clipped.lines[0]), "a");
    const RenderedPage shortr = layout_css(
        "<!doctype html><body><div style=\"max-height:5lh\">x</div></body>", ps, 40);
    CHECK(shortr.lines.size() == 1);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:5ch; overflow:hidden; text-overflow:ellipsis; white-space:nowrap\">abcdefghij</div></body>",
        ps, 40);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) EXPECT_STR(line_text(rp.lines[0]), "abcd\xE2\x80\xA6");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p>a<span style=\"visibility:hidden\">secret</span>b</p></body>", ps, 40);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) EXPECT_STR(line_text(rp.lines[0]), "a      b");
    CHECK(line_with(rp, "secret") == -1);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css("<!doctype html><body><p style=\"opacity:0.3\">faded</p></body>", ps, 40);
    const PageRun* f = find_run(rp, "faded");
    CHECK(f && f->style.dim);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"position:relative; left:3ch; top:1lh\">rel</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_text(rp.lines[0]), "");
      EXPECT_STR(line_text(rp.lines[1]), "   rel");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform: translate(2ch, 1lh)\">tr</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) EXPECT_STR(line_text(rp.lines[1]), "  tr");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"text-decoration: line-through overline underline; text-transform: uppercase\">abc</p>"
        "<p style=\"text-transform: capitalize\">hello world</p>"
        "<p style=\"word-spacing: 2ch\">a b</p><p style=\"letter-spacing: 1ch\">abc</p>"
        "<p style=\"line-height: 2\">L1<br>L2</p></body>",
        ps, 40);
    const PageRun* deco = find_run(rp, "ABC");
    CHECK(deco && deco->style.strike && deco->style.overline && deco->style.underline);
    CHECK(find_run(rp, "Hello World") != nullptr);
    CHECK(find_run(rp, "a   b") != nullptr);
    CHECK(find_run(rp, "a b c") != nullptr);
    const int lh = line_with(rp, "L1");
    CHECK(lh >= 0);
    if (lh >= 0 && lh + 2 < static_cast<int>(rp.lines.size())) {
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(lh + 1)]), "");
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(lh + 2)]), "L2");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"white-space:pre-line\">a\nb   c</p>"
        "<p style=\"width:10ch; text-align:justify\">aa bb cc dd ee ff gg hh</p></body>",
        ps, 40);
    const int pl = line_with(rp, "b c");
    CHECK(pl >= 0);
    if (pl > 0) EXPECT_STR(line_text(rp.lines[static_cast<size_t>(pl - 1)]), "a");
    const int j = line_with(rp, "aa");
    CHECK(j >= 0);
    if (j >= 0 && j + 2 < static_cast<int>(rp.lines.size())) {
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(j)]), "aa  bb  cc");
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(j + 1)]), "dd  ee  ff");
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(j + 2)]), "gg hh");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"color:#00ff00; border:1px solid currentColor\">x</div></body>", ps, 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(rp.lines[0].runs[0].style.fg.v == xterm_rgb(0, 255, 0));
      const PageRun* x = find_run(rp, "x");
      CHECK(x && x->style.fg.v == xterm_rgb(0, 255, 0));
    }
  }
  {
    std::map<std::string, std::string> sheets;
    sheets["http://e/a.css"] = "@import url('/b.css'); p { color: #ff0000; }";
    sheets["http://e/b.css"] = "p { color: #0000ff; } span { color: #00ff00; }";
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><link rel=stylesheet href=/a.css><link rel=stylesheet media=print href=/print.css></head>"
        "<body><p>x <span>y</span></p></body>",
        ps, 40, 24, &sheets);
    const PageRun* x = find_run(rp, "x");
    const PageRun* y = find_run(rp, "y");
    CHECK(x && x->style.fg.v == xterm_rgb(255, 0, 0));
    CHECK(y && y->style.fg.v == xterm_rgb(0, 255, 0));
  }
  {
    std::map<std::string, std::string> sheets;
    sheets["http://e/b.css"] = "p { color: #0000ff; }";
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>@import url('/b.css'); p { color: #ff0000; }</style></head><body><p>x</p></body>",
        ps, 40, 24, &sheets);
    const PageRun* x = find_run(rp, "x");
    CHECK(x && x->style.fg.v == xterm_rgb(255, 0, 0));
  }
  {
    std::map<std::string, std::string> sheets;
    sheets["http://e/b.css"] = "p { color: #0000ff; }";
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>@import url('/b.css') print; p { color: #ff0000; }</style></head><body><p>x</p></body>",
        ps, 40, 24, &sheets);
    const PageRun* x = find_run(rp, "x");
    CHECK(x && x->style.fg.v == xterm_rgb(255, 0, 0));
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>p { color:#ff0000; & span { color:#0000ff; } "
        "@media (max-width: 100000px) { font-weight: bold; } }</style></head>"
        "<body><p>x <span>y</span></p></body>",
        ps, 40);
    const PageRun* x = find_run(rp, "x");
    const PageRun* y = find_run(rp, "y");
    CHECK(x && x->style.fg.v == xterm_rgb(255, 0, 0));
    CHECK(x && x->style.bold);
    CHECK(y && y->style.fg.v == xterm_rgb(0, 0, 255));
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:flex\"><div style=\"display:contents\">"
        "<span>A</span><span>B</span></div></div></body>",
        ps, 40);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "AB");
  }
}

void test_css_pseudo_lists_forms() {
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>p::before { content: '[' attr(data-x) '] '; } p::after { content: '!'; }</style></head>"
        "<body><p data-x=hi>body</p></body>",
        ps, 40);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "[hi] body!");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>q { quotes: '<<' '>>'; } q::before { content: open-quote; } "
        "q::after { content: close-quote; }</style></head><body><q>x</q></body>",
        ps, 40);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "<<x>>");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>div::before { content: 'B'; } div::after { content: 'A'; }</style></head>"
        "<body><div>X</div></body>",
        ps, 40);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "BXA");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>body { counter-reset: sec; } h2 { counter-increment: sec; } "
        "h2::before { content: counter(sec) '. '; }</style></head><body><h2>A</h2><h2>B</h2></body>",
        ps, 40);
    CHECK(line_with(rp, "1. A") >= 0);
    CHECK(line_with(rp, "2. B") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>body { counter-reset: item 4; } span { counter-increment: item; } "
        "span::before { content: '[' counter(item) '] '; }</style></head><body><span>x</span><span>y</span></body>",
        ps, 40);
    const int l = line_with(rp, "[5] x");
    CHECK(l >= 0);
    if (l >= 0) CHECK(line_text(rp.lines[static_cast<size_t>(l)]).find("[6] y") != std::string::npos);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><ol style=\"list-style-type: lower-alpha\"><li>a<li>b</ol></body>", ps, 40);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) {
      EXPECT_STR(trimmed(line_text(rp.lines[0])), "a. a");
      EXPECT_STR(trimmed(line_text(rp.lines[1])), "b. b");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><ol style=\"list-style-type: upper-roman\"><li>o</ol>"
        "<ul style=\"list-style-type: square\"><li>x</ul></body>", ps, 40);
    CHECK(line_with(rp, "I. o") >= 0);
    const int sq = line_with(rp, "\xE2\x96\xAA x");
    CHECK(sq >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><ol start=3><li>x</ol><ol><li value=5>x<li>y</ol></body>", ps, 40);
    CHECK(line_with(rp, "3. x") >= 0);
    CHECK(line_with(rp, "5. x") >= 0);
    CHECK(line_with(rp, "6. y") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>li::marker { color: #ff0000; }</style></head><body><ul><li>x</ul></body>", ps, 40);
    const PageRun* mk = find_run(rp, "\xE2\x80\xA2");
    const PageRun* tx = find_run(rp, "x");
    CHECK(mk && mk->style.fg.v == xterm_rgb(255, 0, 0));
    CHECK(tx && tx->style.fg.v == -1);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>li::marker { content: '* '; }</style></head><body><ul><li>x</ul></body>", ps, 40);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) EXPECT_STR(trimmed(line_text(rp.lines[0])), "* x");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>ol { list-style-type: lower-alpha; } li::marker { list-style-type: upper-alpha; }"
        "</style></head><body><ol><li>x</ol></body>",
        ps, 40);
    CHECK(line_with(rp, "A. x") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>input:checked + label { color: #ff0000; } input:placeholder-shown { color: #0000ff; }"
        "</style></head><body><input type=checkbox checked id=c><label for=c>L</label><input placeholder=p></body>",
        ps, 40);
    const PageRun* l = find_run(rp, "L");
    CHECK(l && l->style.fg.v == xterm_rgb(255, 0, 0));
    bool blue_field = false;
    for (const PageLine& line : rp.lines) {
      for (const PageRun& run : line.runs) {
        if (run.text.find('p') != std::string::npos && run.style.fg.v == xterm_rgb(0, 0, 255)) blue_field = true;
      }
    }
    CHECK(blue_field);
  }
  {
    PageState ps;
    const std::string html =
        "<!doctype html><head><style>div:focus-within { color: #ff0000; }</style></head><body><div><input name=a></div></body>";
    {
      const RenderedPage first = layout_css(html, ps, 40);
      CHECK(ps.values.size() == 1);
      (void)first;
    }
    ps.focus = 0;
    const RenderedPage rp = layout_css(html, ps, 40);
    bool red = false;
    for (const PageLine& line : rp.lines) {
      for (const PageRun& run : line.runs) {
        if (run.style.fg.v == xterm_rgb(255, 0, 0)) red = true;
      }
    }
    CHECK(red);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:table\"><div style=\"display:table-row\">"
        "<div style=\"display:table-cell\">A</div><div style=\"display:table-cell\">B</div></div></div></body>",
        ps, 40);
    const int row = line_with(rp, "A");
    CHECK(row >= 0 && line_with(rp, "B") == row);
    if (row >= 0) {
      const std::string t = line_text(rp.lines[static_cast<size_t>(row)]);
      CHECK(t.find("A") != std::string::npos && t.find("B") != std::string::npos);
      CHECK(t.find("AB") == std::string::npos);
    }
  }
}

void test_css_layout_extras() {
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>ul { padding-left:0; margin:0; } ul { list-style-position: inside; }"
        "</style></head><body><ul><li>alpha beta</li></ul></body>",
        ps, 40);
    CHECK(rp.lines.size() >= 1);
    if (!rp.lines.empty()) EXPECT_STR(trimmed(line_text(rp.lines[0])), "\xE2\x80\xA2 alpha beta");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"direction:rtl\">abc</div></body>", ps, 10);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "       abc");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:flex; direction:rtl; width:10ch\"><span>A</span><span>B</span></div></body>",
        ps, 10);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "        BA");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:grid; grid-auto-flow:column; width:6ch\">"
        "<span style=\"width:2ch\">A</span><span style=\"width:2ch\">B</span><span style=\"width:2ch\">C</span></div></body>",
        ps, 6);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) CHECK(line_text(rp.lines[0]).find("A") != std::string::npos);
    if (!rp.lines.empty()) {
      const std::string t = line_text(rp.lines[0]);
      CHECK(t.find("A") != std::string::npos && t.find("B") != std::string::npos && t.find("C") != std::string::npos);
      CHECK(t.find("A") < t.find("B") && t.find("B") < t.find("C"));
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:grid; grid-auto-flow:column; grid-template-rows:1lh 1lh; width:6ch\">"
        "<span>A</span><span>B</span><span>C</span></div></body>",
        ps, 6);
    CHECK(rp.lines.size() >= 2);
    if (rp.lines.size() >= 2) {
      const std::string r0 = line_text(rp.lines[0]);
      const std::string r1 = line_text(rp.lines[1]);
      CHECK(r0.find("A") != std::string::npos && r0.find("C") != std::string::npos);
      CHECK(r1.find("B") != std::string::npos);
      CHECK(r0.find("A") < r0.find("C"));
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:10ch; aspect-ratio:1/1; background-color:red\">x</div></body>", ps, 40);
    CHECK(rp.lines.size() == 5);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"height:4lh; aspect-ratio:2/1; background-color:red\">x</div></body>", ps, 40);
    // 4 lines * 16 px = 64 px tall -> ratio 2/1 -> 128 px wide -> 16 cells.
    CHECK(!rp.lines.empty() && line_width(rp.lines[0]) == 16);
  }
  {
    // Inline content before a following block is flushed, not dropped.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p>before</p><img src=\"/missing.png\" alt=\"alt mid\"><p>after</p></body>", ps, 40);
    CHECK(line_with(rp, "[alt mid]") >= 0);
  }
}

void test_css_and_image_regressions() {
  {
    // Resizing re-runs layout: percentage widths follow the new viewport.
    const std::string page =
        "<!doctype html><head><style>body{margin:0}.half{width:50%;background-color:#0000ff}</style></head>"
        "<body><div class=\"half\">x</div></body>";
    PageState ps;
    const RenderedPage wide = layout_css(page, ps, 80);
    const RenderedPage narrow = layout_css(page, ps, 40);
    CHECK(wide.lines.size() == 1 && line_width(wide.lines[0]) == 40);
    CHECK(narrow.lines.size() == 1 && line_width(narrow.lines[0]) == 20);
  }
  {
    // Media-qualified link stylesheets are fetched so a later viewport can
    // apply them when its width matches the query.
    const PageContent pc = parse_page(
        "<!doctype html><head><link rel=\"stylesheet\" href=\"/narrow.css\" media=\"(max-width: 600px)\">"
        "</head><body>x</body></html>",
        "text/html");
    const std::vector<std::string> links = collect_stylesheet_links(pc.doc, "http://example.test/a/page");
    CHECK(links.size() == 1 && links[0] == "http://example.test/narrow.css");
  }
  {
    // Repeated link hrefs still apply once per element in document order, so a
    // second link can override an inline <style> that followed the first.
    const PageContent pc = parse_page(
        "<!doctype html><head><link rel=\"stylesheet\" href=\"/a.css\">"
        "<style>.x { color: #00ff00 }</style>"
        "<link rel=\"stylesheet\" href=\"/a.css\"></head><body><p class=\"x\">x</p></body></html>",
        "text/html");
    StyleSheet sheet;
    const std::map<std::string, std::string> ext{{"http://example.test/a.css", ".x { color: #ff0000 }"}};
    collect_style_sheets(pc.doc, sheet, MediaContext{}, "http://example.test/", &ext);
    const Node* p = find_first(pc.doc.root.get(), "p");
    CHECK(p != nullptr && sheet.rule_count() == 3);
    if (p != nullptr) {
      ComputedStyle st = ua_style(*p, root_style());
      sheet.apply(*p, st);
      CHECK(st.fg.v == xterm_rgb(255, 0, 0));
    }
  }
  {
    // font-size emphasis: >=1.25em is bold, >=1.75em is bold; case is unchanged.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"font-size:20px\">big</p>"
        "<p style=\"font-size:32px\">huge</p><p>plain</p></body>", ps, 40);
    const PageRun* big = find_run(rp, "big");
    const PageRun* huge = find_run(rp, "huge");
    const PageRun* plain = find_run(rp, "plain");
    CHECK(big && big->style.bold);
    CHECK(huge && huge->style.bold);
    CHECK(plain && !plain->style.bold);
  }
  {
    // Single-line inline-block boxes stay in the inline flow; boxes with
    // borders stack their border rows and keep background/border styling.
    PageState ps;
    const RenderedPage inlinebox = layout_css(
        "<!doctype html><body><p>x <span style=\"display:inline-block; background-color:#0000ff; padding:0 1ch\">A</span> y</p></body>",
        ps, 40);
    CHECK(!inlinebox.lines.empty());
    if (!inlinebox.lines.empty()) {
      EXPECT_STR(line_text(inlinebox.lines[0]), "x  A  y");
      const PageRun* a = find_run(inlinebox, "A");
      CHECK(a && a->style.bg.v == xterm_rgb(0, 0, 255));
    }
    const RenderedPage bordered = layout_css(
        "<!doctype html><body><span style=\"display:inline-block; border:1px solid #ff0000; padding:0 1ch; width:5ch; background-color:#0000ff\">A</span></body>",
        ps, 40);
    CHECK(bordered.lines.size() == 3);
    if (bordered.lines.size() == 3) {
      CHECK(line_width(bordered.lines[0]) == 9);
      CHECK(bordered.lines[0].runs[0].style.fg.v == xterm_rgb(255, 0, 0));
      CHECK(bordered.lines[0].runs[0].style.bg.v == xterm_rgb(0, 0, 255));
      const std::string mid = line_text(bordered.lines[1]);
      CHECK(mid.find('A') != std::string::npos);
      const PageRun* a = find_run(bordered, "A");
      CHECK(a && a->style.bg.v == xterm_rgb(0, 0, 255));
    }
  }
  {
    // Table width, background and border wrap the table grid box.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"width:20ch; background-color:#0000ff; border:1px solid #ff0000\">"
        "<tr><td>A</td><td>B</td></tr></table></body>", ps, 40);
    CHECK(rp.lines.size() >= 3);
    if (!rp.lines.empty()) {
      CHECK(line_width(rp.lines[0]) == 22);
      CHECK(rp.lines[0].runs[0].style.fg.v == xterm_rgb(255, 0, 0));
      CHECK(rp.lines[0].runs[0].style.bg.v == xterm_rgb(0, 0, 255));
    }
    const int row = line_with(rp, "A");
    CHECK(row >= 0 && line_with(rp, "B") == row);
    const PageRun* a = find_run(rp, "A");
    CHECK(a && a->style.bg.v == xterm_rgb(0, 0, 255));
  }
  {
    // CSS border-spacing widens the gap between table columns.
    auto b_col = [](const std::string& spacing) {
      PageState ps;
      const RenderedPage rp = layout_css(
          "<!doctype html><body><table style=\"border-spacing:" + spacing + "\"><tr><td>A</td><td>B</td></tr></table></body>",
          ps, 60);
      const int l = line_with(rp, "B");
      if (l < 0) return -1;
      const std::string t = line_text(rp.lines[static_cast<size_t>(l)]);
      return static_cast<int>(t.find('B')) - static_cast<int>(t.find('A'));
    };
    const int d0 = b_col("0");
    const int d4 = b_col("4ch");
    CHECK(d0 > 0 && d4 > d0 + 2);
    PageState ps;
    const RenderedPage inherited = layout_css(
        "<!doctype html><body><div style=\"border-spacing:4ch\"><table><tr><td>A</td><td>B</td></tr></table></div></body>",
        ps, 60);
    const int li = line_with(inherited, "B");
    const int d_inherited = li < 0 ? -1 : [&]() {
      const std::string t = line_text(inherited.lines[static_cast<size_t>(li)]);
      return static_cast<int>(t.find('B')) - static_cast<int>(t.find('A'));
    }();
    CHECK(d0 > 0 && d_inherited > d0 + 2);
  }
  {
    // Static left has no effect; relative left still offsets the box.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"left:3ch\">x</div><div style=\"position:relative; left:3ch\">y</div></body>",
        ps, 40);
    const int lx = line_with(rp, "x");
    const int ly = line_with(rp, "y");
    CHECK(lx >= 0 && ly >= 0);
    if (lx >= 0 && ly >= 0) {
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(lx)]), "x");
      EXPECT_STR(line_text(rp.lines[static_cast<size_t>(ly)]), "   y");
    }
  }
  {
    // Custom property initial suppresses inheritance; revert-layer restores
    // the previous layer; an empty var() substitution behaves as unset.
    auto p_color = [](const std::string& html) {
      PageState ps;
      const RenderedPage r = layout_css(html, ps, 60);
      const PageRun* t = find_run(r, "c");
      return t != nullptr ? t->style.fg.v : -99;
    };
    CHECK(p_color("<!doctype html><body><div style=\"--x:#ff0000\"><span style=\"--x:initial; color:var(--x, #00ff00)\">c</span></div></body>") ==
          xterm_rgb(0, 255, 0));
    CHECK(p_color("<!doctype html><head><style>@layer a { p { --c:#ff0000; } } @layer b { p { --c:revert-layer; color:var(--c); } }"
                  "</style></head><body><p>c</p></body>") == xterm_rgb(255, 0, 0));
    CHECK(p_color("<!doctype html><head><style>p { color:#0000ff; }</style></head>"
                  "<body><p style=\"--x: ; color:var(--x)\">c</p></body>") == -1);
    CHECK(p_color("<!doctype html><head><style>@property --tone { syntax:'<color>'; inherits:false; initial-value:#0000ff; }"
                  "div{--tone:#ff0000}</style></head><body><div><span style='color:var(--tone)'>c</span></div></body>") ==
          xterm_rgb(0, 0, 255));
    CHECK(p_color("<!doctype html><head><style>@property --tone { syntax:'<color>'; inherits:true; initial-value:#0000ff; }"
                  "@media (min-width:1px){div{--tone:12px}}</style></head><body><div><span style='color:var(--tone)'>c</span></div></body>") ==
          xterm_rgb(0, 0, 255));
    CHECK(p_color("<!doctype html><head><style>@supports (display:block){@property --tone { syntax:'<color>'; inherits:true; initial-value:#00ff00; }}</style>"
                  "</head><body><span style='color:var(--tone)'>c</span></body>") == xterm_rgb(0, 255, 0));
    CHECK(p_color("<!doctype html><head><style>@scope (.root){span{color:red}}</style></head>"
                  "<body><span>o</span><div class='root'><span>c</span></div></body>") == xterm_rgb(255, 0, 0));
    CHECK(p_color("<!doctype html><head><style>@scope (.root) to (.limit){span{color:red}}</style></head>"
                  "<body><div class='root'><span>c</span><div class='limit'><span>l</span></div></div></body>") == xterm_rgb(255, 0, 0));
    CHECK(p_color("<!doctype html><head><style>@scope (.root){:scope > p{color:red}}</style></head>"
                  "<body><div class='root'><p>c</p><div><p>c</p></div></div></body>") == xterm_rgb(255, 0, 0));
    PageState ps_pr;
    const RenderedPage pr = layout_css(
        "<!doctype html><head><style>@layer a { p::before { content:\"A\"; color:#ff0000; } } "
        "@layer b { p::before { content:revert-layer; color:revert-layer; } }</style></head>"
        "<body><p>x</p></body>", ps_pr, 40);
    const PageRun* before = find_run(pr, "A");
    CHECK(before != nullptr && before->style.fg.v == xterm_rgb(255, 0, 0));
  }
  {
    // An empty inline-block with an explicit width still takes inline space.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body>x<span style=\"display:inline-block; width:4ch\"></span>y</body>", ps, 40);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      const std::string t = line_text(rp.lines[0]);
      CHECK(t.find('x') == 0 && t.find('y') == 5);
    }
  }
  {
    // Huge nth-child values do not overflow; deeply nested at-rules stop safely.
    PageState ps;
    const RenderedPage nth = layout_css(
        "<!doctype html><head><style>p:nth-child(99999999999999999999999999) { color:#ff0000; }</style></head>"
        "<body><p>x</p></body>", ps, 40);
    const PageRun* x = find_run(nth, "x");
    CHECK(x && x->style.fg.v == -1);
    std::string css;
    for (int i = 0; i < 100; ++i) css += "@media all {";
    css += "p { color:#ff0000; }";
    for (int i = 0; i < 100; ++i) css += "}";
    const RenderedPage deep = layout_css("<!doctype html><head><style>" + css + "</style></head><body><p>x</p></body>", ps, 40);
    CHECK(find_run(deep, "x") != nullptr);
  }
  {
    // minmax(5ch, 1fr) keeps its minimum width and shares the rest as fr.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:grid; width:8ch; grid-template-columns:minmax(5ch,1fr) 1fr\">"
        "<span>A</span><span>B</span></div></body>", ps, 8);
    CHECK(!rp.lines.empty() && line_text(rp.lines[0]) == "A    B");
  }
  {
    // Quadrant art picks two colours: blue diagonal ink over red background.
    image::Image img;
    img.width = 2;
    img.height = 2;
    img.rgba = {255, 0, 0, 255, 0, 0, 255, 255, 0, 0, 255, 255, 255, 0, 0, 255};
    image::ArtSpec sp;
    sp.max_cols = 80;
    sp.cell_w = 2;
    sp.cell_h = 2;
    const image::Art art = image::render_ascii(img, sp);
    CHECK(art.cols == 1 && art.rows == 1);
    if (!art.empty()) {
      CHECK(art.at(0, 0).ch == U'\x259E');
      CHECK(art.at(0, 0).fg == art_rgb(0, 0, 255));
      CHECK(art.at(0, 0).bg == art_rgb(255, 0, 0));
    }
  }
}


std::string line_at(const RenderedPage& rp, int i) {
  if (i < 0 || i >= static_cast<int>(rp.lines.size())) return std::string();
  return line_text(rp.lines[static_cast<size_t>(i)]);
}

int col_of(const RenderedPage& rp, int line, std::string_view needle) {
  const std::string t = line_at(rp, line);
  const size_t p = t.find(needle);
  if (p == std::string::npos) return -1;
  int cells = 0;
  size_t i = 0;
  while (i < p) {
    if (static_cast<unsigned char>(t[i]) < 0x80) {
      ++i;
      ++cells;
    } else {
      const size_t s0 = i;
      const char32_t cp = btui::term::next_cp(t, i);
      (void)cp;
      cells += (i - s0 >= 3 && i - s0 <= 4) ? 2 : 1;
    }
  }
  return cells;
}

bool line_has_bg(const RenderedPage& rp, int line, int rgb) {
  if (line < 0 || line >= static_cast<int>(rp.lines.size())) return false;
  for (const PageRun& r : rp.lines[static_cast<size_t>(line)].runs) {
    if (r.style.bg.v == rgb) return true;
  }
  return false;
}

void test_style_index_correctness() {
  PageState ps;
  std::string shared_rules;
  for (int i = 0; i < 40; ++i) {
    shared_rules += ".other" + std::to_string(i) + " .shared span { color: #00ff00; }\n";
  }
  const std::string html =
      "<!doctype html><html><head><style>"
      ".shared span { color: #00ff00; }\n"
      ".rare .shared span { color: #ff0000; }\n" +
      shared_rules +
      ".wrap #target { color: #0000ff; }\n"
      ".anc + span { text-decoration: line-through; }\n"
      "[data-m='1'] em { text-decoration: underline; }\n"
      ".no, .yes { font-weight: bold; }\n"
      ":is(.is1, #is2) i { color: #abcdef; }\n"
      ".anc .inside-sib { background-color: #123456; }\n"
      ":where(.w1, .w2) { color: #112233; }\n"
      ":where(h5, h6) { color: #445566; }\n"
      "[data-flag] { background-color: #654321; }\n"
      ":is(.deep span, .alt) b { color: #fedcba; }\n"
      "p.note::before { content: '['; } p.note::after { content: ']'; }\n"
      "</style></head><body>"
      "<div class='rare'><div class='shared'><span>RARE</span></div></div>"
      "<div class='plain'><div class='shared'><span>PLAIN</span></div></div>"
      "<div class='wrap'><div><a id='target'>TARGET</a></div></div>"
      "<div class='anc'><span class='inside-sib'>INSIDE</span></div>"
      "<p class='anc'>x</p><span>ADJ</span>"
      "<div data-m='1'><em>EM</em></div>"
      "<p class='yes'>YESONLY</p><p class='no'>NOONLY</p>"
      "<div class='is1'><i>ITAL</i></div>"
      "<p class='w2'>WHEREONLY</p><h6>WHERETAG</h6>"
      "<div data-flag>ATTRONLY</div>"
      "<div class='deep'><span><b>ISDEEP</b></span></div><div class='alt'><b>ISROOT</b></div>"
      "<p class='note'>NOTE</p>"
      "</body></html>";
  const RenderedPage rp = layout_css(html, ps, 60);
  const PageRun* rare = find_run(rp, "RARE");
  const PageRun* plain = find_run(rp, "PLAIN");
  const PageRun* target = find_run(rp, "TARGET");
  const PageRun* inside = find_run(rp, "INSIDE");
  const PageRun* adj = find_run(rp, "ADJ");
  const PageRun* em = find_run(rp, "EM");
  const PageRun* yes = find_run(rp, "YESONLY");
  const PageRun* no = find_run(rp, "NOONLY");
  const PageRun* ital = find_run(rp, "ITAL");
  const PageRun* where = find_run(rp, "WHEREONLY");
  const PageRun* wheretag = find_run(rp, "WHERETAG");
  const PageRun* attr = find_run(rp, "ATTRONLY");
  const PageRun* isdeep = find_run(rp, "ISDEEP");
  const PageRun* isroot = find_run(rp, "ISROOT");
  CHECK(rare && plain && target && inside && adj && em && yes && no && ital && where && wheretag && attr &&
        isdeep && isroot);
  if (rare && plain && target && inside && adj && em && yes && no && ital && where && wheretag && attr &&
      isdeep && isroot) {
    CHECK(rare->style.fg.v == xterm_rgb(255, 0, 0));
    CHECK(plain->style.fg.v == xterm_rgb(0, 255, 0));
    CHECK(target->style.fg.v == xterm_rgb(0, 0, 255));
    CHECK(!inside->style.strike);
    CHECK(adj->style.strike);
    CHECK(em->style.underline);
    CHECK(yes->style.bold && no->style.bold);
    CHECK(ital->style.fg.v == xterm_rgb(0xab, 0xcd, 0xef));
    CHECK(where->style.fg.v == xterm_rgb(0x11, 0x22, 0x33));
    CHECK(wheretag->style.fg.v == xterm_rgb(0x44, 0x55, 0x66));
    CHECK(attr->style.bg.v == xterm_rgb(0x65, 0x43, 0x21));
    CHECK(isdeep->style.fg.v == xterm_rgb(0xfe, 0xdc, 0xba));
    CHECK(isroot->style.fg.v == xterm_rgb(0xfe, 0xdc, 0xba));
  }
  CHECK(line_with(rp, "[NOTE]") >= 0);
  {
    // Non-ASCII table text is sized by code points, not UTF-8 bytes.
    PageState ps_plain;
    PageState ps_utf8;
    const RenderedPage ascii = layout_css(
        "<!doctype html><body><table border=1><tr><td>test</td></tr></table></body>", ps_plain, 20);
    const RenderedPage utf8 = layout_css(
        "<!doctype html><body><table border=1><tr><td>\xD1\x82\xD0\xB5\xD1\x81\xD1\x82</td></tr></table></body>",
        ps_utf8, 20);
    CHECK(ascii.lines.size() == utf8.lines.size());
    bool widths_match = ascii.lines.size() == utf8.lines.size();
    const size_t n = std::min(ascii.lines.size(), utf8.lines.size());
    for (size_t i = 0; i < n; ++i) {
      if (line_width(ascii.lines[i]) != line_width(utf8.lines[i])) widths_match = false;
    }
    CHECK(widths_match);
  }
}

void test_dom_layout_fixes() {
  // Floats: left float wraps following text, clear drops below, and right
  // floats shorten the line from the right.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:30ch\">"
        "<div style=\"float:left;width:10ch\">LEFT BR<br>BOX</div>"
        "<p style=\"margin:0\">one two three four five six seven eight nine ten eleven twelve</p>"
        "<div style=\"clear:left\">after</div></div></body>", ps, 30);
    CHECK(rp.lines.size() >= 4);
    EXPECT_STR(line_at(rp, 0), "LEFT BR   one two three four");
    EXPECT_STR(line_at(rp, 1), "BOX       five six seven eight");
    EXPECT_STR(line_at(rp, 2), "nine ten eleven twelve");
    EXPECT_STR(line_at(rp, 3), "after");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:24ch\">"
        "<div style=\"float:right;width:8ch\">RIGHT</div>"
        "<p style=\"margin:0\">alpha beta gamma delta epsilon zeta eta theta iota</p></div></body>", ps, 24);
    CHECK(rp.lines.size() >= 3);
    EXPECT_STR(line_at(rp, 0), "alpha beta gammaRIGHT");
    EXPECT_STR(line_at(rp, 1), "delta epsilon zeta eta");
    EXPECT_STR(line_at(rp, 2), "theta iota");
  }
  {
    // Two left floats sit side by side and text continues past both.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:30ch\">"
        "<div style=\"float:left;width:5ch\">AAA</div><div style=\"float:left;width:5ch\">BBB</div>"
        "<p style=\"margin:0\">one two three four five six seven eight nine ten eleven twelve</p></div></body>", ps, 30);
    CHECK(rp.lines.size() >= 1);
    EXPECT_STR(line_at(rp, 0), "AAA  BBB  one two three four");
  }
  {
    // <br clear=all> puts the following line below the float without an extra
    // blank line.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:20ch\">"
        "<div style=\"float:left;width:5ch\">A<br>B</div>xy<br clear=all>after</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 3);
    EXPECT_STR(line_at(rp, 0), "A    xy");
    EXPECT_STR(line_at(rp, 2), "after");
  }
  {
    // Floats inside a table cell and inside an inline-block stay contained in
    // those independent formatting contexts.
    PageState ps;
    const RenderedPage cell = layout_css(
        "<!doctype html><body><table><tr><td style=\"width:12ch\">"
        "<div style=\"float:left;width:4ch\">F</div>abcdefg hij</td><td>next</td></tr></table></body>", ps, 30);
    CHECK(line_with(cell, "F") >= 0);
    CHECK(line_with(cell, "next") >= 0);
    const RenderedPage ib = layout_css(
        "<!doctype html><body><div style=\"width:30ch\">x<span style=\"display:inline-block;width:12ch\">"
        "<div style=\"float:left;width:4ch\">F</div>abcdefgh</span>y</div></body>", ps, 30);
    EXPECT_STR(line_at(ib, 0), "xF   abcdefghy");
  }

  // Relative offsets stay in flow; absolute/sticky boxes do not shift normal
  // flow insets unless relative.
  {
    PageState ps;
    const RenderedPage chars = layout_css(
        "<!doctype html><body><div style='width:12ch;text-align:justify;text-justify:inter-character'>"
        "a b c d e f g h i j k l</div></body>", ps, 12);
    CHECK(col_of(chars, 0, "b") >= 3);
    const RenderedPage none = layout_css(
        "<!doctype html><body><div style='width:12ch;text-align:justify;text-justify:none'>"
        "one two three four five six</div></body>", ps, 12);
    CHECK(line_at(none, 0).find("one two") == 0);
    const RenderedPage word = layout_css(
        "<!doctype html><body><div style='width:12ch;text-align:justify;text-justify:inter-word'>"
        "one two three four five six</div></body>", ps, 12);
    CHECK(line_at(word, 0).find("one") == 0 && line_at(word, 0).find("two") > 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style='width:20ch;text-align:left;text-align-last:center'>"
        "ab<br>cd</div></body>", ps, 20);
    CHECK(col_of(rp, 1, "cd") > 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style='width:20ch;text-align-last:right'>x<br>y</div></body>", ps, 20);
    CHECK(col_of(rp, 1, "y") == 19);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style='width:20ch;text-align:center'>"
        "<p style='text-align-last:match-parent'>x</p></div></body>", ps, 20);
    CHECK(col_of(rp, 0, "x") > 0);
  }
  {
    // text-wrap: balance, pretty, stable, nowrap, and longhand modes/styles.
    PageState ps;
    const char* heading = "alpha beta gamma delta epsilon zeta";
    const RenderedPage normal = layout_css(
        std::string("<!doctype html><body><div style='width:24ch'>") + heading + "</div></body>", ps, 24);
    const RenderedPage balanced = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:balance'>") + heading + "</div></body>",
        ps, 24);
    CHECK(normal.lines.size() == 2 && balanced.lines.size() == 2);
    const int normal_diff = std::abs(static_cast<int>(line_at(normal, 0).size()) -
                                     static_cast<int>(line_at(normal, 1).size()));
    const int bal_diff = std::abs(static_cast<int>(line_at(balanced, 0).size()) -
                                  static_cast<int>(line_at(balanced, 1).size()));
    CHECK(bal_diff < normal_diff);
    EXPECT_STR(line_at(balanced, 0), "alpha beta gamma");
    EXPECT_STR(line_at(balanced, 1), "delta epsilon zeta");

    // Single-line balance is unchanged; centered balanced lines still align
    // within the full available width.
    const RenderedPage single_bal = layout_css(
        "<!doctype html><body><div style='width:24ch;text-wrap:balance'>short title</div></body>", ps, 24);
    CHECK(single_bal.lines.size() == 1);
    EXPECT_STR(line_at(single_bal, 0), "short title");
    const RenderedPage centered_bal = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-align:center;text-wrap:balance'>") +
            heading + "</div></body>",
        ps, 24);
    CHECK(centered_bal.lines.size() == 2);
    CHECK(col_of(centered_bal, 0, "alpha") == 4);
    CHECK(col_of(centered_bal, 1, "delta") == 3);

    // Balance skips blocks with more than 10 wrapped lines.
    std::string long_text;
    for (int i = 0; i < 24; ++i) {
      if (i > 0) long_text.push_back(' ');
      long_text += "word" + std::to_string(i);
    }
    const RenderedPage long_norm = layout_css(
        "<!doctype html><body><div style='width:12ch'>" + long_text + "</div></body>", ps, 12);
    const RenderedPage long_bal = layout_css(
        "<!doctype html><body><div style='width:12ch;text-wrap:balance'>" + long_text + "</div></body>",
        ps, 12);
    CHECK(long_norm.lines.size() > 10);
    CHECK(long_bal.lines.size() == long_norm.lines.size());
    for (int i = 0; i < static_cast<int>(long_norm.lines.size()); ++i) {
      EXPECT_STR(line_at(long_bal, i), line_at(long_norm, i));
    }

    // Pretty avoids a single-word last line when feasible while keeping line count.
    const char* orphan_text = "alpha beta gamma delta epsilon zeta eta theta iota";
    const RenderedPage p_norm = layout_css(
        std::string("<!doctype html><body><div style='width:24ch'>") + orphan_text + "</div></body>", ps, 24);
    const RenderedPage p_pretty = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:pretty'>") + orphan_text + "</div></body>",
        ps, 24);
    CHECK(p_norm.lines.size() == 3 && p_pretty.lines.size() == 3);
    CHECK(line_at(p_norm, 2) == "iota");
    CHECK(line_at(p_pretty, 2).find(' ') != std::string::npos);

    // text-wrap: stable matches normal wrapping.
    const RenderedPage stable = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:stable'>") + heading + "</div></body>",
        ps, 24);
    CHECK(stable.lines.size() == normal.lines.size());
    for (int i = 0; i < static_cast<int>(normal.lines.size()); ++i) {
      EXPECT_STR(line_at(stable, i), line_at(normal, i));
    }

    // text-wrap: nowrap (and text-wrap-mode / nowrap + style / invalid fallback) stay on one line.
    const RenderedPage nw = layout_css(
        std::string("<!doctype html><body><div style='width:12ch;text-wrap:nowrap'>") + heading + "</div></body>",
        ps, 12);
    CHECK(nw.lines.size() == 1);
    EXPECT_STR(line_at(nw, 0), heading);
    const RenderedPage nw_mode = layout_css(
        std::string("<!doctype html><body><div style='width:12ch;text-wrap-mode:nowrap;text-wrap-style:balance'>") +
            heading + "</div></body>",
        ps, 12);
    CHECK(nw_mode.lines.size() == 1);
    const RenderedPage nw_combo = layout_css(
        std::string("<!doctype html><body><div style='width:12ch;text-wrap:nowrap balance'>") + heading +
            "</div></body>",
        ps, 12);
    CHECK(nw_combo.lines.size() == 1);
    const RenderedPage nw_invalid = layout_css(
        std::string("<!doctype html><body><div style='width:12ch;text-wrap:nowrap;text-wrap:bogus'>") + heading +
            "</div></body>",
        ps, 12);
    CHECK(nw_invalid.lines.size() == 1);

    // Shorthand wrap + balance and longhand text-wrap-style: balance.
    const RenderedPage wrap_bal = layout_css(
        std::string("<!doctype html><body><div style='width:24ch;text-wrap:wrap balance'>") + heading +
            "</div></body>",
        ps, 24);
    CHECK(wrap_bal.lines.size() == 2);
    EXPECT_STR(line_at(wrap_bal, 0), "alpha beta gamma");

    // Balanced lines preserve inline run styles (fg color).
    const RenderedPage styled_bal = layout_css(
        "<!doctype html><body><div style='width:24ch;text-wrap:balance'>"
        "alpha beta <span style='color:#ff0000'>gamma</span> delta "
        "<span style='color:#0000ff'>epsilon</span> zeta</div></body>",
        ps, 24);
    CHECK(styled_bal.lines.size() == 2);
    EXPECT_STR(line_at(styled_bal, 0), "alpha beta gamma");
    EXPECT_STR(line_at(styled_bal, 1), "delta epsilon zeta");
    bool saw_red = false;
    bool saw_blue = false;
    for (const PageRun& r : styled_bal.lines[0].runs) {
      if (r.text.find("gamma") != std::string::npos && r.style.fg.v == xterm_rgb(255, 0, 0)) saw_red = true;
    }
    for (const PageRun& r : styled_bal.lines[1].runs) {
      if (r.text.find("epsilon") != std::string::npos && r.style.fg.v == xterm_rgb(0, 0, 255)) saw_blue = true;
    }
    CHECK(saw_red && saw_blue);
  }
  {
    // line-clamp and -webkit-line-clamp truncate excess lines with U+2026 ellipsis.
    PageState ps;
    const RenderedPage clamped = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:2'>"
        "alpha beta gamma delta epsilon zeta theta</div></body>",
        ps, 12);
    CHECK(clamped.lines.size() == 2);
    const std::string l1 = line_at(clamped, 1);
    const std::string ell = "\xE2\x80\xA6";
    CHECK(l1.size() >= ell.size() && l1.compare(l1.size() - ell.size(), ell.size(), ell) == 0);
    CHECK(line_with(clamped, "epsilon") < 0 && line_with(clamped, "zeta") < 0 && line_with(clamped, "theta") < 0);

    // Content fitting within N lines is unchanged without ellipsis.
    const RenderedPage fits = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:2'>alpha beta<br>gamma</div></body>", ps, 12);
    CHECK(fits.lines.size() == 2);
    EXPECT_STR(line_at(fits, 0), "alpha beta");
    EXPECT_STR(line_at(fits, 1), "gamma");
    CHECK(line_at(fits, 1).find(ell) == std::string::npos);

    // Forced <br> lines count toward line-clamp; full-width last line truncates to fit.
    const RenderedPage br_clamp = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:2'>"
        "first line<br>abcdefghijkl<br>third line</div></body>",
        ps, 12);
    CHECK(br_clamp.lines.size() == 2);
    EXPECT_STR(line_at(br_clamp, 1), "abcdefghijk\xE2\x80\xA6");
    CHECK(line_with(br_clamp, "third") < 0);

    // -webkit-line-clamp alias works.
    const RenderedPage wk = layout_css(
        "<!doctype html><body><div style='width:12ch;-webkit-line-clamp:1'>"
        "first line<br>second line</div></body>",
        ps, 12);
    CHECK(wk.lines.size() == 1);
    EXPECT_STR(line_at(wk, 0), "first line\xE2\x80\xA6");

    // line-clamp: none disables clamping; invalid/negative values are ignored.
    const RenderedPage none = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:1;line-clamp:none'>"
        "first line<br>second line</div></body>",
        ps, 12);
    CHECK(none.lines.size() == 2);
    EXPECT_STR(line_at(none, 1), "second line");
    const RenderedPage invalid = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:1;line-clamp:-2;line-clamp:0;line-clamp:abc'>"
        "first line<br>second line</div></body>",
        ps, 12);
    CHECK(invalid.lines.size() == 1);
    EXPECT_STR(line_at(invalid, 0), "first line\xE2\x80\xA6");

    // Ellipsis preserves fg color of the last kept styled run.
    const RenderedPage styled_clamp = layout_css(
        "<!doctype html><body><div style='width:12ch;line-clamp:2'>"
        "first line<br><span style='color:#ff0000'>second</span><br>third line</div></body>",
        ps, 12);
    CHECK(styled_clamp.lines.size() == 2);
    bool red_ell = false;
    for (const PageRun& r : styled_clamp.lines[1].runs) {
      if (r.text.find(ell) != std::string::npos && r.style.fg.v == xterm_rgb(255, 0, 0)) red_ell = true;
    }
    CHECK(red_ell);

    // Works alongside overflow: hidden without double ellipsis.
    const RenderedPage ov = layout_css(
        "<!doctype html><body><div style='width:12ch;overflow:hidden;text-overflow:ellipsis;line-clamp:1'>"
        "abcdefghijkl<br>second line</div></body>",
        ps, 12);
    CHECK(ov.lines.size() == 1);
    EXPECT_STR(line_at(ov, 0), "abcdefghijk\xE2\x80\xA6");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:20ch\">"
        "<div style=\"position:relative; left:2ch\">R</div>"
        "<div style=\"position:absolute; left:3ch\">X</div>"
        "<div style=\"position:sticky; top:2ch\">S</div>end</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 3);
    EXPECT_STR(line_at(rp, 0), "  R");
    EXPECT_STR(line_at(rp, 1), "S  X");
    EXPECT_STR(line_at(rp, 2), "end");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style='position:relative;left:32px;top:32px;width:12ch'>"
        "<div><span style='position:absolute;left:16px;top:16px'>A</span></div></div></body>", ps, 30, 12);
    CHECK(col_of(rp, 3, "A") == 6);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><span style='position:absolute;right:0;top:0'>R</span></body>", ps, 20, 8);
    CHECK(col_of(rp, 0, "R") == 19);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style='position:relative;width:12ch;height:96px'>"
        "<span style='position:absolute;bottom:0;left:0'>B</span></div></body>", ps, 20, 12);
    CHECK(col_of(rp, 5, "B") == 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:20ch\">hello<br>"
        "<span style=\"position:absolute; left:4ch; top:0\">ABS</span>world</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 2);
    EXPECT_STR(line_at(rp, 0), "hellABS");
    EXPECT_STR(line_at(rp, 1), "world");
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p>line1</p><p>line2</p>"
        "<div style=\"position:fixed; right:0; bottom:1ch\">FIX</div></body>", ps, 20, 6);
    CHECK(rp.lines.size() >= 5);
    if (rp.lines.size() >= 5) {
      const std::string l = line_at(rp, 4);
      CHECK(l.find("FIX") != std::string::npos);
      CHECK(col_of(rp, 4, "FIX") == 17);
    }
  }

  // Outline is painted around the box outside its border.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:6ch; outline:1px solid #ff0000\">hi</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 3);
    const std::string rule = "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80";
    EXPECT_STR(line_at(rp, 0), "\xE2\x94\x8C" + rule + "\xE2\x94\x90");
    EXPECT_STR(line_at(rp, 1), "\xE2\x94\x82" "hi    " "\xE2\x94\x82");
    EXPECT_STR(line_at(rp, 2), "\xE2\x94\x94" + rule + "\xE2\x94\x98");
  }

  // Multi-column layout, column-width derived columns and column-rule.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"column-count:2; column-gap:2ch; column-rule:1px solid #ff0000; width:24ch\">"
        "<p>one two three four five six seven eight nine ten eleven twelve</p></div></body>", ps, 24);
    CHECK(rp.lines.size() >= 3);
    CHECK(line_at(rp, 0).find("one two") != std::string::npos);
    CHECK(line_at(rp, 0).find("\xE2\x94\x82") != std::string::npos);
    CHECK(line_at(rp, 0).find("nine ten") != std::string::npos);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:24ch; column-width:8ch; column-gap:0ch\">"
        "<p>A one two three four five six seven eight nine ten eleven</p></div></body>", ps, 24);
    CHECK(rp.lines.size() >= 3);
    EXPECT_STR(line_at(rp, 0), "A one   four    eight");
    EXPECT_STR(line_at(rp, 1), "two     five sixnine ten");
  }

  // column-span: all splits balanced column groups around full-width spans.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"column-count:2; column-gap:2ch; width:24ch\">"
        "<div>L1<br>L2<br>L3<br>L4</div>"
        "<div style=\"column-span:all\">HEAD</div>"
        "<div>R1<br>R2</div></div></body>", ps, 24);
    CHECK(line_with(rp, "HEAD") == 2);
    CHECK(line_with(rp, "L1") == 0);
    CHECK(line_with(rp, "L3") == 0);
    CHECK(line_with(rp, "L2") == 1);
    CHECK(line_with(rp, "L4") == 1);
    CHECK(line_with(rp, "R1") == 3);
    CHECK(line_with(rp, "R2") == 3);
    CHECK(col_of(rp, 0, "L3") == 13);
    CHECK(col_of(rp, 3, "R2") == 13);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"column-count:2; column-gap:2ch; column-rule:1px solid #ff0000; width:24ch\">"
        "<div>L1<br>L2</div>"
        "<div style=\"column-span:all\">HEAD</div>"
        "<div>R1<br>R2</div></div></body>", ps, 24);
    CHECK(line_at(rp, 0).find("\xE2\x94\x82") != std::string::npos);
    CHECK(line_at(rp, 1).find("HEAD") != std::string::npos);
    CHECK(line_at(rp, 1).find("\xE2\x94\x82") == std::string::npos);
    CHECK(line_at(rp, 2).find("\xE2\x94\x82") != std::string::npos);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"column-count:2; column-gap:2ch; width:24ch\">"
        "<div style=\"column-span:all\">FULL</div></div></body>", ps, 24);
    CHECK(line_with(rp, "FULL") == 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"column-count:2; column-gap:2ch; width:24ch\">"
        "before text<div style=\"column-span:all\">SPAN</div>after text</div></body>", ps, 24);
    CHECK(line_with(rp, "before text") == 0);
    CHECK(line_with(rp, "SPAN") == 1);
    CHECK(line_with(rp, "after text") == 2);
  }

  // grid-auto-columns for implicit columns; grid-auto-rows sets row height.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"display:grid; width:20ch; grid-auto-flow:column; "
        "grid-auto-columns:4ch; grid-auto-rows:32px\"><span>A</span><span>B</span><span>C</span></div></body>", ps, 20);
    CHECK(rp.lines.size() >= 2);
    EXPECT_STR(line_at(rp, 0), "A   B   C");
    CHECK(trimmed(line_at(rp, 1)).empty());
  }

  // Table layout: colspan/rowspan, captions top/bottom, vertical-align,
  // empty-cells, spacing, fixed layout, cell backgrounds and presentational
  // hints.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"width:30ch\" border=1><caption>Cap</caption>"
        "<tr><th rowspan=2>A</th><th colspan=2>BC</th></tr>"
        "<tr><td>b</td><td>c</td></tr>"
        "<tr><td>d</td><td>e</td><td>f</td></tr></table></body>", ps, 30);
    CHECK(rp.lines.size() >= 6);
    std::string top_rule = "\xE2\x94\x8C";
    for (int i = 0; i < 30; ++i) top_rule += "\xE2\x94\x80";
    top_rule += "\xE2\x94\x90";
    EXPECT_STR(line_at(rp, 0), std::string(13, ' ') + "Cap");
    EXPECT_STR(line_at(rp, 1), top_rule);
    CHECK(line_at(rp, 1).rfind("\xE2\x94\x8C", 0) == 0);
    CHECK(line_at(rp, 5).rfind("\xE2\x94\x94", 0) == 0);
    const int la = line_with(rp, "A");
    const int lb = line_with(rp, "b");
    const int ld = line_with(rp, "d");
    CHECK(la >= 0 && lb > la && ld > lb);
    if (la >= 0 && lb > la && ld > lb) {
      CHECK(col_of(rp, la, "A") < col_of(rp, lb, "b"));
      CHECK(col_of(rp, lb, "b") == col_of(rp, ld, "e"));
      CHECK(col_of(rp, la, "BC") > col_of(rp, la, "A"));
      CHECK(line_at(rp, ld).rfind("\xE2\x94\x82 d", 0) == 0);
    }
    const RenderedPage cap_bottom = layout_css(
        "<!doctype html><body><table style=\"caption-side:bottom\"><caption>Below</caption>"
        "<tr><td>x</td></tr></table></body>", ps, 20);
    CHECK(cap_bottom.lines.size() >= 2);
    if (cap_bottom.lines.size() >= 2) {
      EXPECT_STR(line_at(cap_bottom, 0), " x");
      CHECK(line_at(cap_bottom, 1).find("Below") != std::string::npos);
      CHECK(col_of(cap_bottom, 1, "Below") == 7);
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"width:18ch\">"
        "<tr><td style=\"height:48px\">top</td><td style=\"vertical-align:bottom\">bot</td>"
        "<td style=\"vertical-align:middle\">mid</td></tr></table></body>", ps, 18);
    CHECK(rp.lines.size() >= 3);
    if (rp.lines.size() >= 3) {
      CHECK(col_of(rp, 0, "top") == 1);
      CHECK(col_of(rp, 1, "mid") == 13);
      CHECK(col_of(rp, 2, "bot") == 7);
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table cellpadding=3 cellspacing=0><tr><td>x</td><td>y</td></tr></table></body>", ps, 20);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      CHECK(col_of(rp, 0, "x") == 3);
      CHECK(col_of(rp, 0, "y") == 8);
    }
    const RenderedPage sy = layout_css(
        "<!doctype html><body><table style=\"border-spacing:0 32px\"><tr><td>x</td></tr>"
        "<tr><td>y</td></tr></table></body>", ps, 20);
    const int lx = line_with(sy, "x");
    const int ly = line_with(sy, "y");
    CHECK(lx >= 0 && ly == lx + 3);
    const RenderedPage fx = layout_css(
        "<!doctype html><body><table style=\"width:20ch; table-layout:fixed\">"
        "<tr><td style=\"width:5ch\">A</td><td>B</td></tr><tr><td>x</td><td>y</td></tr></table></body>", ps, 20);
    CHECK(!fx.lines.empty() && fx.lines.size() >= 2);
    if (fx.lines.size() >= 2) {
      CHECK(col_of(fx, 0, "A") == 1);
      CHECK(col_of(fx, 0, "B") == 9);
      CHECK(col_of(fx, 1, "x") == 1);
      CHECK(col_of(fx, 1, "y") == 9);
    }
    const RenderedPage ec = layout_css(
        "<!doctype html><body><table style=\"empty-cells:hide\"><tr><td></td>"
        "<td bgcolor=\"#00ff00\">z</td></tr></table></body>", ps, 20);
    CHECK(!ec.lines.empty());
    if (!ec.lines.empty()) {
      CHECK(!line_has_bg(ec, 0, xterm_rgb(0, 255, 0)) || line_at(ec, 0).find("z") != std::string::npos);
      const PageRun* zr = find_run(ec, "z");
      CHECK(zr != nullptr && zr->style.bg.v == xterm_rgb(0, 255, 0));
      // The empty cell (plus its spacing) before z's cell must stay unpainted;
      // z's own cell padding may carry the green background.
      const int zpos = static_cast<int>(line_at(ec, 0).find('z'));
      int cursor = 0;
      bool green_before_cell = false;
      for (const PageRun& r : ec.lines[0].runs) {
        if (r.style.bg.v == xterm_rgb(0, 255, 0) && cursor < zpos - 1) green_before_cell = true;
        cursor += static_cast<int>(r.text.size());
      }
      CHECK(!green_before_cell);
    }
  }
  {
    // Cell and row backgrounds come from bgcolor attributes; valign/nowrap
    // and body/font presentational hints apply with lower priority than CSS.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table><tr bgcolor=\"#445566\"><td valign=\"bottom\">y</td></tr></table>"
        "<table><tr><td bgcolor=\"#112233\">q</td></tr></table></body>", ps, 30);
    const PageRun* y = find_run(rp, "y");
    const PageRun* q = find_run(rp, "q");
    CHECK(y != nullptr && y->style.bg.v == xterm_rgb(0x44, 0x55, 0x66));
    CHECK(q != nullptr && q->style.bg.v == xterm_rgb(0x11, 0x22, 0x33));
    const RenderedPage h = layout_css(
        "<!doctype html><body bgcolor=\"#ff0000\" text=\"#00ff00\"><font color=\"#0000ff\" size=7>x</font>"
        "<hr width=10 align=right></body>", ps, 20);
    // <font size=7> is the legacy large-font mapping; it does not change case.
    const PageRun* xr = find_run(h, "x");
    CHECK(xr != nullptr && xr->style.fg.v == xterm_rgb(0, 0, 255));
    const PageRun* bg = find_run(h, "x");
    CHECK(bg != nullptr && bg->style.bg.v == xterm_rgb(255, 0, 0));
  }

  // DOM semantics: <details>/<summary>, <ruby>, <q>, reversed lists, dir.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><details><summary>S</summary><p>H</p></details>"
        "<details open><summary>T</summary><p>V</p></details></body>", ps, 30);
    CHECK(line_with(rp, "S") >= 0);
    CHECK(line_with(rp, "H") < 0);
    CHECK(line_with(rp, "T") >= 0);
    CHECK(line_with(rp, "V") >= 0);
    CHECK(line_with(rp, "\xE2\x96\xB8") >= 0);
    CHECK(line_with(rp, "\xE2\x96\xBE") >= 0);
    const RenderedPage q = layout_css("<p><q>hi</q></p>", ps, 20);
    EXPECT_STR(line_at(q, 0), "\xE2\x80\x9C" "hi" "\xE2\x80\x9D");
    const RenderedPage ruby = layout_css("<p><ruby>漢<rt>kan</rt><rp>(</rp></ruby></p>", ps, 20);
    EXPECT_STR(line_at(ruby, 0), "漢(kan)");
    const RenderedPage ol = layout_css(
        "<ol reversed><li>a</li><li>b</li></ol>"
        "<ol reversed start=5 type=A><li>x</li><li type=i>y</li></ol>", ps, 30);
    CHECK(line_with(ol, "2. a") >= 0);
    CHECK(line_with(ol, "1. b") >= 0);
    CHECK(line_with(ol, "E. x") >= 0);
    CHECK(line_with(ol, "iv. y") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rtl = layout_css("<p dir=\"rtl\">abc 123</p>", ps, 20);
    const int l = line_with(rtl, "abc 123");
    CHECK(l >= 0);
    if (l >= 0) CHECK(col_of(rtl, l, "abc 123") == 13);
    const RenderedPage auto_rtl = layout_css("<p dir=auto>\xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D</p>", ps, 20);
    EXPECT_STR(line_at(auto_rtl, 0), "                \xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9");
    const RenderedPage auto_ltr = layout_css("<p dir=auto>hello</p>", ps, 20);
    EXPECT_STR(line_at(auto_ltr, 0), "hello");
    const RenderedPage mixed = layout_css(
        "<p dir=\"rtl\">abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D 12</p>", ps, 20);
    CHECK(line_with(mixed, "12 \xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9 abc") >= 0);
    const RenderedPage auto_digits = layout_css("<p dir=auto>123</p>", ps, 20);
    EXPECT_STR(line_at(auto_digits, 0), "123");
  }
  {
    // Nested out-of-flow boxes keep floating/overlaying inside an out-of-flow
    // parent; floats in list items stay clear of the marker; tables avoid
    // floats and auto table borders wrap the full grid width.
    PageState ps;
    const RenderedPage nf = layout_css(
        "<!doctype html><body><div style=\"width:30ch\"><div style=\"float:left;width:12ch\">"
        "A<br><div style=\"float:left;width:4ch\">B</div>xy<br>C</div>"
        "<p style=\"margin:0\">one two three four five six seven eight</p></div></body>", ps, 30);
    CHECK(line_with(nf, "B   xy") >= 0);
    CHECK(line_with(nf, "A           one two three four") >= 0);
    const RenderedPage na = layout_css(
        "<!doctype html><body><div style=\"width:20ch\"><div style=\"float:left;width:10ch\">"
        "xy<span style=\"position:absolute; left:0; top:1\">AB</span>zw</div></div></body>", ps, 20);
    CHECK(line_at(na, 0) == "xy");
    CHECK(line_at(na, 1) == "AB");
    const RenderedPage li = layout_css(
        "<!doctype html><body><ul><li><div style=\"float:left;width:5ch\">F</div>one two three four five six seven eight</li></ul></body>",
        ps, 30);
    CHECK(li.lines.size() >= 2);
    CHECK(line_at(li, 0).find("\xE2\x80\xA2 F") != std::string::npos);
    CHECK(line_at(li, 1).find("five six seven eight") != std::string::npos);
    const RenderedPage tf = layout_css(
        "<!doctype html><body><div style=\"width:30ch\"><div style=\"float:left;width:6ch\">FL</div>"
        "<table border=1><tr><td>t</td></tr></table></div></body>", ps, 30);
    CHECK(line_at(tf, 0) == "FL");
    CHECK(line_at(tf, 1).rfind("\xE2\x94\x8C", 0) == 0);
    const RenderedPage ab = layout_css(
        "<!doctype html><body><table border=1><tr><td style=\"width:10ch\">x</td></tr></table></body>", ps, 20);
    CHECK(line_at(ab, 0).size() > 20);
    CHECK(line_at(ab, 1).find('x') != std::string::npos);
  }
  {
    // rowspan=0 spans the remaining rows; LTR paragraphs reorder embedded
    // RTL runs; nested <q> alternates quote pairs and quotes:none is silent.
    PageState ps;
    const RenderedPage rs = layout_css(
        "<!doctype html><body><table><tr><td rowspan=0>A</td><td>b</td></tr>"
        "<tr><td>c</td></tr><tr><td>d</td></tr></table></body>", ps, 20);
    CHECK(rs.lines.size() >= 3);
    if (rs.lines.size() >= 3) {
      const int cb = col_of(rs, 0, "b");
      CHECK(cb > 1);
      CHECK(col_of(rs, 1, "c") == cb);
      CHECK(col_of(rs, 2, "d") == cb);
    }
    const RenderedPage ltr = layout_css("<p>abc \xD7\xA9\xD7\x9C\xD7\x95\xD7\x9D def</p>", ps, 20);
    CHECK(line_with(ltr, "abc \xD7\x9D\xD7\x95\xD7\x9C\xD7\xA9 def") >= 0);
    const RenderedPage q = layout_css(
        "<!doctype html><head><style>.n { quotes: none; }</style></head><body>"
        "<p><q>a<q>b</q>c</q></p><p><q class=n>x</q></p></body>", ps, 20);
    CHECK(line_with(q, "\xE2\x80\x9C" "a\xE2\x80\x98" "b\xE2\x80\x99" "c\xE2\x80\x9D") >= 0);
    CHECK(line_with(q, ">x<") < 0);
    CHECK(line_with(q, "x") >= 0);
  }
  {
    // Presentational hints lose to author CSS.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>td { background-color:#0000ff !important; }"
        "table { border-spacing:0; }</style></head>"
        "<body><table cellpadding=3 cellspacing=2><tr><td bgcolor=\"#00ff00\" width=50%>x</td></tr></table>"
        "<p dir=ltr>abc</p><p dir=auto style=\"direction:rtl\">abc</p></body>", ps, 20);
    const PageRun* x = find_run(rp, "x");
    CHECK(x != nullptr && x->style.bg.v == xterm_rgb(0, 0, 255));
  }
}

void test_wikipedia_rendering_fixes() {
  // Viewport units use the layout viewport, not a fixed 80x24 default.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>body{margin:0}.box{width:50vw;height:10px;background-color:#0000ff}</style></head>"
        "<body><div class=\"box\">x</div></body>", ps, 80, 24);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) CHECK(line_width(rp.lines[0]) == 40);
    const PageRun* x = find_run(rp, "x");
    CHECK(x != nullptr && x->style.bg.v == xterm_rgb(0, 0, 255));
  }
  // @supports accepts bare selector(...) conditions: focus-visible is
  // supported so its negation is false, and an unknown pseudo-class negates
  // to true.
  {
    PageState ps;
    const RenderedPage supported = layout_css(
        "<!doctype html><head><style>@supports selector(:focus-visible){p{font-weight:bold}}</style></head>"
        "<body><p style=\"margin:0\">y</p></body>", ps, 40);
    const PageRun* y = find_run(supported, "y");
    CHECK(y != nullptr && y->style.bold);
    const RenderedPage notsup = layout_css(
        "<!doctype html><head><style>@supports not selector(:focus-visible){p{color:#ff0000}}</style></head>"
        "<body><p style=\"margin:0\">x</p></body>", ps, 40);
    const PageRun* x = find_run(notsup, "x");
    CHECK(x != nullptr && x->style.fg.v == -1);
    const RenderedPage unknown = layout_css(
        "<!doctype html><head><style>@supports not selector(p >){p{color:#00ff00}}</style></head>"
        "<body><p style=\"margin:0\">z</p></body>", ps, 40);
    const PageRun* z = find_run(unknown, "z");
    CHECK(z != nullptr && z->style.fg.v == xterm_rgb(0, 255, 0));
  }
  // CSS hex escapes in generated content decode (\\a0 is NBSP) and trailing
  // spaces in pseudo content still occupy an inline cell.
  {
    PageState ps;
    const RenderedPage esc = layout_css(
        "<!doctype html><head><style>.a::after{content:\"\\a0 · \"}</style></head>"
        "<body><p style=\"margin:0\"><span class=\"a\">A</span><span>B</span></p></body>", ps, 40);
    CHECK(line_with(esc, "A\xC2\xA0\xC2\xB7 B") >= 0);
  }
  // Inline list items (hlist navboxes) have no bullet and keep separators.
  {
    PageState ps;
    const RenderedPage hl = layout_css(
        "<!doctype html><head><style>.hlist{margin:0;padding:0;list-style:none}"
        ".hlist li{display:inline}.hlist li::after{content:\"\\a0 · \"}</style></head>"
        "<body><ul class=\"hlist\"><li>A</li><li>B</li></ul></body>", ps, 40);
    CHECK(line_with(hl, "A\xC2\xA0\xC2\xB7 B") >= 0);
    CHECK(line_with(hl, "\xE2\x80\xA2") < 0);
  }
  // Transparent borders reserve their space but paint no border glyphs.
  {
    PageState ps;
    const RenderedPage tb = layout_css(
        "<!doctype html><body><div style=\"display:inline-block;border:2px solid transparent;"
        "padding:0 1ch;background-color:#0000ff\">x</div></body>", ps, 20);
    const int l = line_with(tb, "x");
    CHECK(l >= 0);
    if (l >= 0) CHECK(col_of(tb, l, "x") > 0);
    CHECK(line_with(tb, "\xE2\x94\x8C") < 0);
    CHECK(line_with(tb, "\xE2\x94\x82") < 0);
  }
  // A one-line image stays inline between the surrounding text.
  {
    PageState st;
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/pic.png", make_resource(base64_str(kPng4x2B64)));
    const PageContent pc = parse_page(
        "<!doctype html><body><p style=\"margin:0\">before <img src=\"/pic.png\"> after</p></body>",
        "text/html; charset=utf-8");
    const RenderedPage rp = layout_document(pc.doc, st, "http://example.com/", 40, &images, ImageCellPixels{1, 2});
    const int l = line_with(rp, "before");
    CHECK(l >= 0);
    if (l >= 0) {
      CHECK(line_with(rp, "after") == l);
      const std::string t = line_at(rp, l);
      const size_t art = t.find("\xE2\x96\x88");
      CHECK(art != std::string::npos && t.find("before") < art && art < t.find("after"));
    }
  }
  // Floated list items sit side by side; inline-flex padding and list-item
  // margins are part of the float width.
  {
    PageState ps;
    const RenderedPage fl = layout_css(
        "<!doctype html><body><div style=\"width:24ch\">"
        "<ul style=\"float:right;margin:0;padding:0;list-style:none\">"
        "<li style=\"float:left;margin-left:1ch\"><span style=\"display:inline-flex;padding:0 2ch\">AA</span></li>"
        "<li style=\"float:left;margin-left:1ch\"><span style=\"display:inline-flex;padding:0 2ch\">BB</span></li>"
        "</ul></div></body>", ps, 24);
    const int l = line_with(fl, "AA");
    CHECK(l >= 0);
    if (l >= 0) {
      CHECK(line_with(fl, "BB") == l);
      CHECK(col_of(fl, l, "AA") < col_of(fl, l, "BB"));
      CHECK(line_width(fl.lines[static_cast<size_t>(l)]) == 24);
    }
    CHECK(line_with(fl, "\xE2\x80\xA6") < 0);
  }
  // Table columns keep their minimum content width so words stay intact while
  // flexible list columns wrap.
  {
    PageState ps;
    const RenderedPage t28 = layout_css(
        "<!doctype html><body><table style=\"width:28ch\"><tr><td>Web standards</td>"
        "<td>HTML CSS DOM JavaScript</td></tr></table></body>", ps, 46);
    CHECK(line_with(t28, "standards") >= 0);
    CHECK(line_with(t28, "JavaScript") >= 0);
    const RenderedPage t46 = layout_css(
        "<!doctype html><body><table style=\"width:46ch\"><tr><td>Features</td>"
        "<td>Bookmarks · Extensions · Privacy mode</td></tr></table></body>", ps, 46);
    const int bm = line_with(t46, "Bookmarks");
    CHECK(bm >= 0);
    if (bm >= 0) {
      CHECK(line_with(t46, "Privacy") == bm);
      CHECK(line_with(t46, "mode") > bm);
    }
  }
  // Wikipedia's search field, inline language selector and Search button
  // share one row: the selector is an absolute overlay painted on the
  // single-row inline-block, and the clipped control atom stays on one line
  // instead of wrapping onto another row.
  {
    PageState ps;
    const RenderedPage search = layout_css(
        "<!doctype html><head><style>"
        "html{font-size:62.5%}"
        ".search{width:540px;margin:0 auto;text-align:center}"
        ".search fieldset{margin:0;padding:0;border:0}"
        ".search .search-input{display:inline-block;position:relative;width:73%;vertical-align:top}"
        "#searchInput{display:inline-block;box-sizing:border-box;width:100%;height:4.4rem;"
        "padding:.8rem;font-size:1.6rem}"
        ".styled-select{display:block;position:absolute;top:1rem;right:1.2rem;width:9.5rem;height:2.4rem}"
        ".styled-select .hide-arrow{width:6.8rem;max-width:6.8rem;height:2.4rem;overflow:hidden;text-align:right}"
        ".pure-button{display:inline-block;box-sizing:border-box;margin:.16rem 0;min-height:1.92rem;"
        "min-width:1.6rem;padding:.8rem 1.6rem;font-size:1.6rem;vertical-align:top}"
        "</style></head><body><div class=\"search\"><form><fieldset>"
        "<div class=\"search-input\"><input id=\"searchInput\" type=\"search\">"
        "<div class=\"styled-select no-js\"><div class=\"hide-arrow\"><select>"
        "<option>Afrikaans</option><option selected>English</option></select></div></div>"
        "</div><button class=\"pure-button\" type=\"submit\">Search</button>"
        "</fieldset></form></div></body>",
        ps, 200);
    const int row = line_with(search, "Search");
    CHECK(row >= 0);
    if (row >= 0) {
      CHECK(line_with(search, "English") == row);
      const std::string text = line_text(search.lines[static_cast<size_t>(row)]);
      int opens = 0;
      for (char c : text) opens += c == '[' ? 1 : 0;
      // Input, language selector and Search button all start on this row.
      CHECK(opens >= 3);
      CHECK(text.find(']') != std::string::npos);
      CHECK(text.find("Search") != std::string::npos);
    }
    // Absolute overlays that span several rows or sit below the inline-block
    // keep painting on their own rows instead of being flattened onto row 0.
    const RenderedPage below = layout_css(
        "<!doctype html><body><div>prefix <span style=\"display:inline-block;position:relative\">N"
        "<span style=\"position:absolute;left:0;top:3ch\">X<br>Y</span></span> suffix</div></body>",
        ps, 40);
    CHECK(line_with(below, "X") >= 0);
    CHECK(line_with(below, "Y") >= 0);
    CHECK(line_with(below, "X") != line_with(below, "Y"));
  }
  // Vector 2022 search form: the absolute search icon uses top:50% inside an
  // auto-height position:relative input box.  That percentage is indefinite
  // and must behave as auto instead of resolving against the viewport height,
  // otherwise the icon drops ~half a screen down and stretches the form.
  {
    PageState ps;
    const RenderedPage search = layout_css(
        "<!doctype html><head><style>body{margin:0}"
        ".cdx-search-input{display:flex;width:60ch;border:1px solid #a2a9b1}"
        ".cdx-search-input__input-wrapper{flex-grow:1;position:relative;margin:-1px}"
        ".cdx-text-input{position:relative;overflow:hidden;min-width:20ch}"
        ".cdx-text-input__input{display:block;box-sizing:border-box;width:100%;min-height:32px;"
        "max-height:2rem;border:1px solid #a2a9b1;padding:4px 8px}"
        ".cdx-text-input__icon{position:absolute;top:50%;left:8px;width:20px;height:20px;"
        "display:inline-block;background-color:#202122}"
        ".cdx-search-input__end-button{flex-shrink:0;display:inline-flex;align-items:center;"
        "min-height:32px;border:1px solid #a2a9b1;padding:0 1ch}"
        "</style></head><body><form class=\"cdx-search-input\">"
        "<div class=\"cdx-search-input__input-wrapper\"><div class=\"cdx-text-input\">"
        "<input class=\"cdx-text-input__input\" type=\"search\" placeholder=\"Wikipedia durchsuchen\">"
        "<span class=\"cdx-text-input__icon cdx-text-input__start-icon\"></span></div></div>"
        "<button class=\"cdx-search-input__end-button\">Suchen</button></form></body>",
        ps, 120, 48);
    const int input_row = line_with(search, "Wikipedia durchsuchen");
    const int button_row = line_with(search, "Suchen");
    CHECK(input_row >= 0);
    CHECK(button_row >= 0);
    if (input_row >= 0 && button_row >= 0) {
      // The button sits beside the field, not rows down inside it.
      CHECK(input_row <= 1);
      CHECK(button_row <= 2);
      CHECK(button_row <= input_row + 1);
      CHECK(col_of(search, button_row, "Suchen") >= col_of(search, input_row, "Wikipedia") + 10);
    }
    // top:50% in an auto-height positioned box computes to auto (static
    // position) instead of half the viewport height.
    const RenderedPage overlay = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"position:relative\">before"
        "<span style=\"position:absolute;top:50%;left:0\">ICON</span></div></body>",
        ps, 40, 48);
    CHECK(line_with(overlay, "ICON") >= 0);
    CHECK(line_with(overlay, "ICON") < 3);
    // A percentage top inside a definite-height positioned box still resolves
    // against that box's height.
    const RenderedPage definite = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"position:relative;height:10lh\">"
        "<span style=\"position:absolute;top:50%;left:0\">MID</span></div></body>",
        ps, 20);
    CHECK(line_with(definite, "MID") == 5);
  }
  // display:table with width:100% and block children (Wikipedia's
  // .hauptseite-box) wraps them in anonymous table cells but still fills the
  // containing block instead of shrinking to the widest text.
  {
    PageState ps;
    const RenderedPage tbl = layout_css(
        "<!doctype html><head><style>body{margin:0}.wrap{width:40ch}"
        ".box{display:table;width:100%}.content{border:1px solid #000;padding:0 1ch}"
        "</style></head><body><div class=\"wrap\"><div class=\"box\">"
        "<h2>TITLE</h2><div class=\"content\">CONTENT</div></div></div></body>",
        ps, 60);
    const int row = line_with(tbl, "CONTENT");
    CHECK(row > 0);
    if (row > 0) CHECK(line_width(tbl.lines[static_cast<size_t>(row - 1)]) == 40);
  }
  // A wordmark image rendered as a 1-row luminance strip is unreadable; with
  // alt text the alt label is shown instead of garbled art.
  {
    image::Image logo;
    std::string lerr;
    const bool logo_ok = btui::svg::decode_image(
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"278\" height=\"40\">"
        "<rect width=\"278\" height=\"40\" fill=\"#000000\"/></svg>",
        logo, lerr);
    CHECK(logo_ok);
    if (logo_ok) {
      std::map<std::string, ImageResource> images;
      ImageResource res;
      res.image = std::make_shared<image::Image>(logo);
      images.emplace("http://e/wordmark.svg", std::move(res));
      const PageContent pc = parse_page(
          "<!doctype html><body style=\"margin:0\"><img src=\"/wordmark.svg\" alt=\"Wikipedia\" "
          "style=\"width:120px;height:18px\"></body>",
          "text/html; charset=utf-8");
      PageState ps;
      const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 80, &images, ImageCellPixels{8, 18});
      CHECK(find_run(rp, "[Wikipedia]") != nullptr);
      CHECK(find_run(rp, "\xE2\x96\x88") == nullptr);
    }
  }
  // Absolutely positioned skip links parked above the page stay offscreen
  // instead of being clamped to row 0; partially clipped boxes keep their
  // visible lower rows.
  {
    PageState ps;
    const RenderedPage skip = layout_css(
        "<!doctype html><body style=\"margin:0\"><a style=\"position:absolute;top:-9999px;left:0\">"
        "Skip to content</a><p style=\"margin:0\">MAIN</p></body>",
        ps, 40);
    CHECK(line_with(skip, "Skip to content") < 0);
    CHECK(line_with(skip, "MAIN") >= 0);
    const RenderedPage clipped = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"position:relative;height:3lh\">"
        "<span style=\"position:absolute;top:-1lh;left:0\">TOP<br>LOW</span></div></body>",
        ps, 40);
    CHECK(line_with(clipped, "TOP") < 0);
    CHECK(line_with(clipped, "LOW") == 0);
  }
  // SVG decoding is independent of the process numeric locale.
  {
    const char* prev = std::setlocale(LC_NUMERIC, nullptr);
    const std::string saved = prev != nullptr ? prev : "C";
    bool comma_locale = false;
    for (const char* loc : {"de_DE.UTF-8", "de_DE.utf8", "fr_FR.UTF-8", "fr_FR.utf8"}) {
      if (std::setlocale(LC_NUMERIC, loc) != nullptr) {
        comma_locale = true;
        break;
      }
    }
    (void)comma_locale;
    const std::string doc =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"10\" height=\"10\" viewBox=\"0 0 10 10\">"
        "<rect x=\"0.5\" y=\"0.5\" width=\"9.5\" height=\"9.5\" fill=\"#ff0000\"/></svg>";
    image::Image img;
    std::string err;
    const bool ok = btui::svg::decode_image(doc, img, err);
    std::setlocale(LC_NUMERIC, saved.c_str());
    CHECK(ok);
    if (ok) {
      CHECK(img.width == 10 && img.height == 10);
      size_t opaque = 0;
      for (size_t i = 3; i < img.rgba.size(); i += 4) {
        if (img.rgba[i] != 0) ++opaque;
      }
      CHECK(opaque > 50);
    }
    // Tall CSS sprite sheets must keep their native dimensions so negative
    // background positions can select the right region.
    const std::string sprite =
        "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"176\" height=\"811\" viewBox=\"0 0 176 811\">"
        "<rect width=\"176\" height=\"811\" fill=\"#0000ff\"/></svg>";
    image::Image sprite_img;
    const bool sprite_ok = btui::svg::decode_image(sprite, sprite_img, err);
    CHECK(sprite_ok);
    if (sprite_ok) CHECK(sprite_img.width == 176 && sprite_img.height == 811);
  }
  // Synthetic alignment and composited pads inherit the flow background so
  // centred text over a coloured body never punches transparent holes.
  {
    PageState ps;
    const int blue = xterm_rgb(0, 0, 255);
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0;background-color:#0000ff\">"
        "<div style=\"text-align:center\">hi</div></body>", ps, 20);
    const int l = line_with(rp, "hi");
    CHECK(l >= 0);
    if (l >= 0) {
      const PageLine& pl = rp.lines[static_cast<size_t>(l)];
      bool all_blue = !pl.runs.empty();
      int cells = 0;
      for (const PageRun& r : pl.runs) {
        if (r.style.bg.v != blue) all_blue = false;
        cells += static_cast<int>(r.text.size());
      }
      CHECK(all_blue);
      CHECK(col_of(rp, l, "hi") > 0);
      CHECK(cells >= 20);
    }
  }
  // Gaps synthesised around a coloured table cell keep the surrounding body
  // background instead of bleeding the cell's background outside its box.
  {
    PageState ps;
    const int blue = xterm_rgb(0, 0, 255);
    const int green = xterm_rgb(0, 255, 0);
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0;background-color:#0000ff\">"
        "<table style=\"width:10ch;margin-left:5ch;border-spacing:0\">"
        "<tr><td style=\"background-color:#00ff00\">x</td></tr></table></body>", ps, 20);
    const int l = line_with(rp, "x");
    CHECK(l >= 0);
    if (l >= 0) {
      const PageLine& pl = rp.lines[static_cast<size_t>(l)];
      CHECK(!pl.runs.empty());
      if (!pl.runs.empty()) CHECK(pl.runs.front().style.bg.v == blue);
      const PageRun* xr = find_run(rp, "x");
      CHECK(xr != nullptr && xr->style.bg.v == green);
    }
  }
  // Collapsed table borders draw continuous boxes and shared junctions.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><table style=\"border-collapse:collapse;border-spacing:0\">"
        "<tr><td style=\"border:1px solid #fff\">a</td><td style=\"border:1px solid #fff\">b</td></tr>"
        "<tr><td style=\"border:1px solid #fff\">c</td><td style=\"border:1px solid #fff\">d</td></tr>"
        "</table></body>", ps, 24);
    CHECK(line_with(rp, "\xE2\x94\x8C") >= 0);  // top-left corner
    CHECK(line_with(rp, "\xE2\x94\xAC") >= 0);  // top tee
    CHECK(line_with(rp, "\xE2\x94\xBC") >= 0);  // cross
    CHECK(line_with(rp, "\xE2\x94\x94") >= 0);  // bottom-left corner
    CHECK(line_with(rp, "\xE2\x94\x82") >= 0);  // vertical edge
    CHECK(line_with(rp, "a") >= 0 && line_with(rp, "d") >= 0);
  }
  // A table inside <center> centers the table box but leaves cell text
  // left-aligned, matching the UA table alignment reset.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><center><table style=\"width:20ch;border-spacing:0\">"
        "<tr><td>a</td></tr><tr><td>b</td></tr></table></center>", ps, 40);
    const int la = line_with(rp, "a");
    const int lb = line_with(rp, "b");
    CHECK(la >= 0);
    CHECK(lb > la);
    if (la >= 0 && lb > la) {
      CHECK(col_of(rp, la, "a") == col_of(rp, lb, "b"));
      CHECK(col_of(rp, la, "a") < 4);
    }
  }
  // Horizontal margins/padding on inline boxes reserve space in the line.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div>"
        "<span style=\"margin-left:2ch;margin-right:3ch\">x</span>y</div></body>", ps, 30);
    const int l = line_with(rp, "x");
    CHECK(l >= 0);
    if (l >= 0) {
      CHECK(col_of(rp, l, "x") == 2);
      CHECK(col_of(rp, l, "y") == 6);
    }
  }
  // Headings preserve their source letter case (no synthetic uppercase).
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><h1>Mixed Case</h1><h3>small head</h3></body>", ps, 30);
    CHECK(find_run(rp, "Mixed Case") != nullptr);
    CHECK(find_run(rp, "MIXED CASE") == nullptr);
    CHECK(find_run(rp, "small head") != nullptr);
    CHECK(find_run(rp, "SMALL HEAD") == nullptr);
  }
}


void test_css_list_style_image() {
  // Longhand parsing, none, quoted/unquoted URLs, case-insensitivity and
  // rejection of malformed values without clobbering the previous value.
  {
    const PageContent pc = parse_page("<!doctype html><div>x</div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    CHECK(el != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (el != nullptr) sheet.apply(*el, st);
      return st;
    };
    ComputedStyle st = styled("div { list-style-image: url(\"a.png\"); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
    st = styled("div { list-style-image: URL( star.png ); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "star.png");
    st = styled("div { list-style-image: url('dir/my icon.png'); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "dir/my icon.png");
    st = styled("div { list-style-image: NONE; }");
    CHECK(!st.has_list_image && st.list_image_url.empty());
    st = styled("div { list-style-image: url(a.png); list-style-image: none; }");
    CHECK(!st.has_list_image && st.list_image_url.empty());
    st = styled("div { list-style-image: url(a.png); list-style-image: bogus; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
    st = styled("div { list-style-image: url(a.png); list-style-image: url(); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
    st = styled("div { list-style-image: url(a.png); list-style-image: url(a b); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
    st = styled("div { list-style-image: url(a.png); list-style-image: url(\"unterminated); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
  }

  // list-style shorthand accepts image, position and type in any order and
  // CSS-wide keywords reset/inherit the image as an inherited longhand.
  {
    const PageContent pc = parse_page(
        "<!doctype html><div class=\"p\"><span class=\"c\" id=\"c\">x</span></div>", "text/html");
    const Node* outer = find_first(pc.doc.root.get(), "div");
    const Node* inner = outer != nullptr ? find_in(outer, "span") : nullptr;
    CHECK(outer != nullptr && inner != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle parent = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (outer != nullptr) sheet.apply_cascade(*outer, parent, CascadeContext{});
      ComputedStyle child = parent;  // inherited properties start from the parent
      CascadeContext ctx;
      ctx.parent = &parent;
      if (inner != nullptr) sheet.apply_cascade(*inner, child, ctx);
      return child;
    };
    ComputedStyle st = styled("div { list-style: url(star.png) inside square; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "star.png");
    CHECK(st.list_position_inside && st.list_type == ListStyleType::Square && !st.list_none);
    st = styled("div { list-style: upper-roman outside url('x.png'); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "x.png");
    CHECK(!st.list_position_inside && st.list_type == ListStyleType::UpperRoman);
    st = styled("div { list-style: url(a.png) lower-alpha; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "a.png");
    CHECK(!st.list_position_inside && st.list_type == ListStyleType::LowerAlpha);
    st = styled("div { list-style: inside url(b.png) circle; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "b.png");
    CHECK(st.list_position_inside && st.list_type == ListStyleType::Circle);
    st = styled("div { list-style: none; }");
    CHECK(!st.has_list_image && st.list_type == ListStyleType::None && st.list_none);
    st = styled("div { list-style: none url(c.png); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "c.png");
    CHECK(st.list_type == ListStyleType::None);
    st = styled("div { list-style: url(d.png) none; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "d.png");
    CHECK(st.list_type == ListStyleType::None);
    st = styled("div { list-style: url(bad.png) disc; list-style: url(also bad); }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "bad.png");

    // Inheritance, initial/reset, inherit/unset and CSS-wide keywords.
    st = styled("div { list-style-image: url(p.png); } span { color: red; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "p.png");
    st = styled("div { list-style-image: url(p.png); } span { list-style-image: initial; }");
    CHECK(!st.has_list_image && st.list_image_url.empty());
    st = styled("div { list-style-image: url(p.png); } span { list-style-image: inherit; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "p.png");
    st = styled("div { list-style-image: url(p.png); } span { list-style: initial; }");
    CHECK(!st.has_list_image && st.list_image_url.empty());
    st = styled("div { list-style-image: url(p.png); } span { list-style-image: revert; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "p.png");
    st = styled("div { list-style-image: url(p.png); } span { list-style-image: unset; }");
    CHECK(st.has_list_image);
    EXPECT_STR(st.list_image_url, "p.png");
  }

  // URL collection: only rules matching an element (including pseudo-element
  // rules) contribute, resolved against the stylesheet base; the standalone
  // collector also finds URLs in declarations regardless of matching.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><div class=\"used\">x</div><ul><li>item</li></ul></body>", "text/html");
    StyleSheet sheet;
    sheet.add_css(
        ".unused{list-style-image:url(u.png)}"
        ".used{list-style-image:url(img/a.png)}"
        ".used{list-style:url(s.png) inside disc}"
        "li::marker{list-style-image:url(m.png)}",
        MediaContext{}, "http://e/css/site.css", nullptr);
    std::vector<std::string> urls = sheet.used_list_image_urls(pc.doc);
    CHECK(urls.size() == 3);
    if (urls.size() == 3) {
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/a.png") != urls.end());
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/s.png") != urls.end());
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/m.png") != urls.end());
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/u.png") == urls.end());
    }
    std::vector<std::string> all = collect_list_image_urls(
        ".x{list-style-image:url(i.png)} .y{list-style:square url(j.png) inside}",
        "http://e/css/site.css");
    CHECK(all.size() == 2);
    if (all.size() == 2) {
      CHECK(all[0] == "http://e/css/i.png" && all[1] == "http://e/css/j.png");
    }
  }

  // Rendering: a fetched image becomes a compact coloured marker before the
  // item text; missing images and none fall back to the text marker, and
  // ::marker content still wins.
  {
    const std::string png = base64_str(kPng4x2B64);
    auto render = [&](const std::string& css, bool with_image, int width = 30) {
      PageState ps;
      const PageContent pc = parse_page(
          "<!doctype html><head><link rel=\"stylesheet\" href=\"/css/site.css\"></head>"
          "<body><ul class=\"img\"><li>item</li></ul></body>",
          "text/html");
      std::map<std::string, std::string> sheets;
      sheets["http://e/css/site.css"] = css;
      std::map<std::string, ImageResource> images;
      if (with_image) images.emplace("http://e/css/img/icon.png", make_resource(png));
      return layout_document(pc.doc, ps, "http://e/", width, &images, ImageCellPixels{1, 2}, &sheets, 10);
    };
    auto line_has_art = [](const RenderedPage& rp, const char* needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) == std::string::npos) continue;
        for (const PageRun& r : l.runs) {
          if (r.style.fg.v != -1 || r.style.bg.v != -1) return true;
        }
      }
      return false;
    };
    const std::string img_css =
        ".img { margin-left: 6ch; padding: 0; list-style-image: url(img/icon.png); }";
    const RenderedPage with = render(img_css, true);
    CHECK(find_run(with, "item") != nullptr);
    CHECK(line_has_art(with, "item"));
    CHECK(find_run(with, "\xE2\x80\xA2") == nullptr);
    const RenderedPage missing = render(img_css, false);
    CHECK(find_run(missing, "item") != nullptr);
    CHECK(!line_has_art(missing, "item"));
    CHECK(find_run(missing, "\xE2\x80\xA2") != nullptr);
    const RenderedPage fallback = render(
        ".img { margin-left: 6ch; padding: 0; list-style-image: url(img/icon.png); list-style-type: square; }",
        false);
    CHECK(find_run(fallback, "\xE2\x96\xAA") != nullptr);
    const RenderedPage none = render(
        ".img { margin-left: 6ch; padding: 0; list-style-image: none; }", true);
    CHECK(!line_has_art(none, "item"));
    CHECK(find_run(none, "\xE2\x80\xA2") != nullptr);
    const RenderedPage marker = render(
        ".img { margin-left: 6ch; padding: 0; list-style-image: url(img/icon.png); }"
        ".img li::marker { content: '# '; }",
        true);
    CHECK(line_with(marker, "# item") >= 0);
    CHECK(!line_has_art(marker, "item"));
  }
}

void test_css_counter_style_image_symbols() {
  const std::map<std::string, CounterStyle> no_custom;
  // symbols() accepts quoted/unquoted url() images mixed with strings and
  // rejects spec-invalid numeric/alphabetic image symbols.
  {
    auto mixed = parse_symbols_counter_style(
        "symbols(cyclic url(\"img/a.png\") \"*\" url(img/b.png))");
    CHECK(mixed.has_value());
    if (mixed) {
      CHECK(mixed->symbols.size() == 3);
      if (mixed->symbols.size() == 3) {
        CHECK(mixed->symbols[0].is_image() && mixed->symbols[0].value == "img/a.png");
        CHECK(!mixed->symbols[1].is_image() && mixed->symbols[1].value == "*");
        CHECK(mixed->symbols[2].is_image() && mixed->symbols[2].value == "img/b.png");
      }
      CHECK(serialize_symbols_counter_style(*mixed) ==
            "symbols(cyclic url(\"img/a.png\") \"*\" url(\"img/b.png\"))");
      auto info = format_inline_counter_style_info(*mixed, 1, no_custom, nullptr);
      CHECK(info.has_image && info.image_url == "img/a.png" && info.text.empty());
      // A missing image symbol falls back to the next available symbol, then
      // to the style's fallback (decimal by default).
      const std::function<bool(std::string_view)> skip_a = [](std::string_view u) {
        return u != "img/a.png";
      };
      auto next = format_inline_counter_style_info(*mixed, 1, no_custom, &skip_a);
      CHECK(!next.has_image && next.text == "*");
      const std::function<bool(std::string_view)> none = [](std::string_view) { return false; };
      auto text_only = format_inline_counter_style_info(*mixed, 1, no_custom, &none);
      CHECK(!text_only.has_image && text_only.text == "*");
    }
    auto images_only = parse_symbols_counter_style("symbols(cyclic url(a.png) url(b.png))");
    CHECK(images_only.has_value());
    if (images_only) {
      const std::function<bool(std::string_view)> only_b = [](std::string_view u) {
        return u == "b.png";
      };
      auto second = format_inline_counter_style_info(*images_only, 1, no_custom, &only_b);
      CHECK(second.has_image && second.image_url == "b.png");
      const std::function<bool(std::string_view)> none = [](std::string_view) { return false; };
      auto decimal = format_inline_counter_style_info(*images_only, 1, no_custom, &none);
      CHECK(!decimal.has_image && decimal.text == "1");
    }
    auto fixed = parse_symbols_counter_style("symbols(fixed url('x.png'))");
    CHECK(fixed.has_value());
    if (fixed) {
      CHECK(fixed->system == CounterSystem::Fixed && fixed->symbols.size() == 1);
      CHECK(fixed->symbols.size() == 1 && fixed->symbols[0].is_image() &&
            fixed->symbols[0].value == "x.png");
    }
    CHECK(!parse_symbols_counter_style("symbols(numeric url(a.png) url(b.png))").has_value());
    CHECK(!parse_symbols_counter_style("symbols(alphabetic \"a\" url(b.png))").has_value());
    CHECK(!parse_symbols_counter_style("symbols(cyclic url())").has_value());
    CHECK(!parse_symbols_counter_style("symbols(cyclic url(a b))").has_value());
    CHECK(!parse_symbols_counter_style("symbols(cyclic url(\"unterminated))").has_value());
  }

  // @counter-style descriptors resolve image URLs and reject malformed values
  // without clobbering prior valid descriptors or prior rules.
  {
    StyleSheet sheet;
    sheet.add_css(R"CSS(
      @counter-style pics { system: cyclic; symbols: url("img/a.png") "txt" url(img/b.png); suffix: " "; }
      @counter-style pics { system: cyclic; symbols: 123; suffix: 456; }
      @counter-style keep { system: cyclic; symbols: "ok"; }
      @counter-style keep { system: cyclic; symbols: url(a b); }
      @counter-style badnum { system: numeric; symbols: url(a.png) url(b.png); }
      @counter-style badalpha { system: alphabetic; symbols: "a" url(b.png); }
      @counter-style badadd { system: additive; symbols: url(a.png); additive-symbols: 1 "I"; }
    )CSS",
        MediaContext{}, "http://e/css/site.css", nullptr);
    const auto& cs = sheet.counter_styles();
    const auto pics = cs.find("pics");
    CHECK(pics != cs.end());
    if (pics != cs.end()) {
      CHECK(pics->second.symbols.size() == 3);
      if (pics->second.symbols.size() == 3) {
        CHECK(pics->second.symbols[0].is_image() &&
              pics->second.symbols[0].value == "http://e/css/img/a.png");
        CHECK(!pics->second.symbols[1].is_image() && pics->second.symbols[1].value == "txt");
        CHECK(pics->second.symbols[2].is_image() &&
              pics->second.symbols[2].value == "http://e/css/img/b.png");
      }
      auto info = format_counter_name_info("pics", 1, cs);
      CHECK(info.has_image && info.image_url == "http://e/css/img/a.png");
      EXPECT_STR(format_list_marker_info(ListStyleType::Custom, "pics", 1, cs).image_prefix, "");
    }
    const auto keep = cs.find("keep");
    CHECK(keep != cs.end());
    if (keep != cs.end()) {
      CHECK(keep->second.symbols.size() == 1 && !keep->second.symbols[0].is_image() &&
            keep->second.symbols[0].value == "ok");
    }
    CHECK(cs.find("badnum") == cs.end());
    CHECK(cs.find("badalpha") == cs.end());
    CHECK(cs.find("badadd") == cs.end());
  }

  // Availability applies to fixed and symbolic systems as well, and symbolic
  // images repeat according to the counter value.
  {
    CounterStyle fixed;
    fixed.name = "fixed";
    fixed.system = CounterSystem::Fixed;
    fixed.symbols = {CounterSymbol::image("x.png"), CounterSymbol("b")};
    fixed.suffix = " ";
    auto fi = format_inline_counter_style_info(fixed, 1, no_custom, nullptr);
    CHECK(fi.has_image && fi.image_url == "x.png" && fi.image_repeat == 1);
    const std::function<bool(std::string_view)> no_image = [](std::string_view) { return false; };
    auto ff = format_inline_counter_style_info(fixed, 1, no_custom, &no_image);
    CHECK(!ff.has_image && ff.text == "b");
    CounterStyle sym;
    sym.name = "sym";
    sym.system = CounterSystem::Symbolic;
    sym.symbols = {CounterSymbol::image("y.png")};
    sym.suffix = " ";
    auto si = format_inline_counter_style_info(sym, 2, no_custom, nullptr);
    CHECK(si.has_image && si.image_url == "y.png" && si.image_repeat == 2);
  }

  // URL collection: referenced @counter-style images and inline symbols() URLs
  // are found, unused styles are not, and the standalone collector resolves
  // all @counter-style symbol images against the base URL.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><ul class=\"a\"><li>x</li></ul>"
        "<ol class=\"b\"><li>y</li></ol><p>z</p></body>",
        "text/html");
    StyleSheet sheet;
    sheet.add_css(
        "@counter-style used { system: cyclic; symbols: url(img/u.png); }"
        "@counter-style unused { system: cyclic; symbols: url(img/n.png); }"
        "@counter-style markerstyle { system: cyclic; symbols: url(img/m.png); }"
        "@counter-style contentstyle { system: cyclic; symbols: url(img/c.png); }"
        ".a { list-style-type: used; }"
        ".b { list-style: symbols(cyclic url('img/i.png')) inside; }"
        "li::marker { list-style-type: markerstyle; }"
        "p::before { content: counter(c, contentstyle); }",
        MediaContext{}, "http://e/css/site.css", nullptr);
    std::vector<std::string> urls = sheet.used_counter_style_image_urls(pc.doc);
    CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/u.png") != urls.end());
    CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/m.png") != urls.end());
    CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/i.png") != urls.end());
    CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/c.png") != urls.end());
    CHECK(std::find(urls.begin(), urls.end(), "http://e/css/img/n.png") == urls.end());
    std::vector<std::string> inline_urls = sheet.used_list_image_urls(pc.doc);
    CHECK(std::find(inline_urls.begin(), inline_urls.end(), "http://e/css/img/i.png") !=
          inline_urls.end());
    std::vector<std::string> all = collect_counter_style_urls(
        "@counter-style a { system: cyclic; symbols: url(x.png) \"y\"; }"
        "@counter-style b { system: fixed; symbols: url('sub/z.png'); }",
        "http://e/css/site.css");
    CHECK(all.size() == 2);
    if (all.size() == 2) {
      CHECK(all[0] == "http://e/css/x.png" && all[1] == "http://e/css/sub/z.png");
    }
    std::vector<std::string> inline_all = collect_list_image_urls(
        ".x { list-style-type: symbols(cyclic url(i.png)); }", "http://e/css/site.css");
    CHECK(inline_all.size() == 1 && inline_all[0] == "http://e/css/i.png");
  }

  // Rendering: image symbols become coloured marker art; mixed text symbols
  // keep their text marker, failed fetches fall back, and list-style-image
  // still takes precedence over an image-symbol list-style-type.
  {
    const std::string png = base64_str(kPng4x2B64);
    auto render = [&](const std::string& css, bool with_image) {
      PageState ps;
      const PageContent pc = parse_page(
          "<!doctype html><head><link rel=\"stylesheet\" href=\"/css/site.css\"></head>"
          "<body><ul class=\"pics\"><li>item</li><li>second</li></ul></body>",
          "text/html");
      std::map<std::string, std::string> sheets;
      sheets["http://e/css/site.css"] = css;
      std::map<std::string, ImageResource> images;
      if (with_image) images.emplace("http://e/css/img/icon.png", make_resource(png));
      return layout_document(pc.doc, ps, "http://e/", 30, &images, ImageCellPixels{1, 2},
                             &sheets, 10);
    };
    auto has_line = [](const RenderedPage& rp, std::string_view needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) != std::string::npos) return true;
      }
      return false;
    };
    auto line_has_art = [](const RenderedPage& rp, const char* needle) {
      for (const PageLine& l : rp.lines) {
        if (line_text(l).find(needle) == std::string::npos) continue;
        for (const PageRun& r : l.runs) {
          if (r.style.fg.v != -1 || r.style.bg.v != -1) return true;
        }
      }
      return false;
    };
    const std::string mixed_css =
        "@counter-style pics { system: cyclic; symbols: url(img/icon.png) \"T\"; suffix: \" \"; }"
        ".pics { margin-left: 6ch; padding: 0; list-style-type: pics; }";
    const RenderedPage with = render(mixed_css, true);
    CHECK(find_run(with, "item") != nullptr);
    CHECK(line_has_art(with, "item"));
    CHECK(has_line(with, "T second"));
    const RenderedPage missing = render(mixed_css, false);
    CHECK(!line_has_art(missing, "item"));
    CHECK(has_line(missing, "T item"));
    CHECK(has_line(missing, "T second"));

    const std::string fallback_css =
        "@counter-style pics { system: cyclic; symbols: url(img/missing.png); "
        "fallback: lower-alpha; suffix: \" \"; }"
        ".pics { margin-left: 6ch; padding: 0; list-style-type: pics; }";
    const RenderedPage fallback = render(fallback_css, false);
    CHECK(!line_has_art(fallback, "item"));
    CHECK(has_line(fallback, "a item"));
    CHECK(has_line(fallback, "b second"));

    const std::string precedence_css =
        "@counter-style pics { system: cyclic; symbols: url(img/missing-symbol.png); suffix: \" \"; }"
        ".pics { margin-left: 6ch; padding: 0; list-style-image: url(img/icon.png); "
        "list-style-type: pics; }";
    const RenderedPage precedence = render(precedence_css, true);
    CHECK(find_run(precedence, "item") != nullptr);
    CHECK(line_has_art(precedence, "item"));
    CHECK(!has_line(precedence, "1 item"));
  }
}

void test_css_background_images_and_shorthands() {
  const std::string png = base64_str(kPng4x2B64);
  // background shorthand expands into longhands with a usable url() token,
  // relative URLs resolve against the stylesheet URL, and only URLs from rules
  // that match an element are collected.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><div class=\"logo\">About DuckDuckGo</div></body>", "text/html");
    const std::string css =
        ".unused{background-image:url(unused.png)}"
        ".logo{width:4ch;height:1ch;background:no-repeat center/100% url(img/logo.png),linear-gradient(transparent,transparent);"
        "color:rgba(0,0,0,0);font-size:0px}";
    StyleSheet sheet;
    sheet.add_css(css, MediaContext{}, "http://e/css/site.css", nullptr);
    const std::vector<std::string> urls = sheet.used_background_urls(pc.doc);
    CHECK(urls.size() == 1);
    if (urls.size() == 1) EXPECT_STR(urls[0], "http://e/css/img/logo.png");
  }
  // Background images referenced by ::before/::after rules also fetch when
  // their originating element is present; unused pseudo rules stay unfetched.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><div class=\"icon\">x</div></body>", "text/html");
    StyleSheet sheet;
    sheet.add_css(
        ".icon::before{background-image:url(before.png)} "
        ".icon::after{background:no-repeat url(after.png)} "
        ".missing::before{background-image:url(unused.png)}",
        MediaContext{}, "http://e/css/site.css", nullptr);
    const std::vector<std::string> urls = sheet.used_background_urls(pc.doc);
    CHECK(urls.size() == 2);
    if (urls.size() == 2) {
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/before.png") != urls.end());
      CHECK(std::find(urls.begin(), urls.end(), "http://e/css/after.png") != urls.end());
    }
  }
  // Background URLs referenced through CSS custom properties are collected
  // both from StyleSheet::used_background_urls and raw inline CSS scanning.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><div class=\"logo\">x</div></body>", "text/html");
    StyleSheet sheet;
    sheet.add_css(
        ":root{--bg:url(var-bg.png);--other:url(unused.png)} "
        ".logo{background-image:var(--bg)} "
        ".absent{background-image:var(--other)}",
        MediaContext{}, "http://e/css/site.css", nullptr);
    const std::vector<std::string> urls = sheet.used_background_urls(pc.doc);
    CHECK(urls.size() == 1);
    if (urls.size() == 1) EXPECT_STR(urls[0], "http://e/css/var-bg.png");
    const std::vector<std::string> raw = collect_background_urls(
        ":root{--icon:url(icon.png)} .x{background:no-repeat var(--icon)}", "http://e/css/site.css");
    CHECK(raw.size() == 1);
    if (raw.size() == 1) EXPECT_STR(raw[0], "http://e/css/icon.png");
  }
  // Transparent colour and font-size:0 reserve no painted text; transparent
  // text keeps its advance while font-size:0 collapses.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><span style=\"color:transparent\">ab</span>y"
        "<span style=\"font-size:0px\">zz</span>w</body>", ps, 30);
    CHECK(find_run(rp, "ab") == nullptr);
    CHECK(find_run(rp, "zz") == nullptr);
    const PageRun* y = find_run(rp, "y");
    const PageRun* w = find_run(rp, "w");
    CHECK(y != nullptr && w != nullptr);
    if (y != nullptr && w != nullptr) {
      CHECK(col_of(rp, 0, "y") == 2);
      CHECK(col_of(rp, 0, "w") == 3);
    }
  }
  // An explicit empty value="" on a submit input is not replaced by "Submit".
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><input type=\"submit\" value=\"\"></body>", ps, 30);
    CHECK(find_run(rp, "Submit") == nullptr);
    CHECK(find_run(rp, "[  ]") != nullptr);
  }
  // A stylesheet background-image paints coloured character art behind the box
  // and the URL resolved against the stylesheet base is looked up in images.
  {
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><head><link rel=\"stylesheet\" href=\"/css/site.css\"></head>"
        "<body><div class=\"logo\">hidden</div></body>", "text/html");
    std::map<std::string, std::string> sheets;
    sheets["http://e/css/site.css"] =
        ".logo{width:4ch;height:1ch;background:no-repeat center/100% url(img/logo.png);color:rgba(0,0,0,0);font-size:0px}";
    std::map<std::string, ImageResource> images;
    images.emplace("http://e/css/img/logo.png", make_resource(png));
    const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 20, &images, ImageCellPixels{1, 2}, &sheets, 10);
    CHECK(find_run(rp, "hidden") == nullptr);
    bool art = false;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        if (r.style.fg.v != -1 || r.style.bg.v != -1) art = true;
      }
    }
    CHECK(art);
  }
  // Single-value background geometry longhands apply to every background
  // layer, even when they precede or follow a layered background-image list.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="width:16ch;height:1lh;background-color:#00ff00;background-image:linear-gradient(#ff0000,#ff0000),linear-gradient(#0000ff,#0000ff);background-repeat:no-repeat;background-position:0 0,32px 0;background-size:32px 16px,32px 16px;"></div></body>)HTML",
        ps, 20);
    CHECK(cell_bg_at(rp, 0, 0) == rgb_to_xterm(255, 0, 0));
    CHECK(cell_bg_at(rp, 0, 4) == rgb_to_xterm(0, 0, 255));
    CHECK(cell_bg_at(rp, 0, 8) == rgb_to_xterm(0, 255, 0));
    CHECK(cell_bg_at(rp, 0, 15) == rgb_to_xterm(0, 255, 0));
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="width:8ch;height:1lh;background-color:#00ff00;background-image:linear-gradient(#ff0000,#ff0000),linear-gradient(#0000ff,#0000ff);background-repeat:no-repeat;background-position:center;background-size:16px 16px;"></div></body>)HTML",
        ps, 20);
    CHECK(cell_bg_at(rp, 0, 0) == rgb_to_xterm(0, 255, 0));
    CHECK(cell_bg_at(rp, 0, 3) == rgb_to_xterm(255, 0, 0));
    CHECK(cell_bg_at(rp, 0, 4) == rgb_to_xterm(255, 0, 0));
    CHECK(cell_bg_at(rp, 0, 7) == rgb_to_xterm(0, 255, 0));
  }
  // An empty submit label with a background image renders the image as the
  // widget instead of literal brackets.
  {
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><head><link rel=\"stylesheet\" href=\"/css/site.css\"></head>"
        "<body><input type=\"submit\" value=\"\" class=\"btn\"></body>", "text/html");
    std::map<std::string, std::string> sheets;
    sheets["http://e/css/site.css"] =
        ".btn{width:4ch;min-height:1ch;padding:0;background:no-repeat center url(img/btn.png)}";
    std::map<std::string, ImageResource> images;
    images.emplace("http://e/css/img/btn.png", make_resource(png));
    const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 20, &images, ImageCellPixels{1, 2}, &sheets, 10);
    CHECK(!rp.controls.empty());
    CHECK(find_run(rp, "[  ]") == nullptr);
    bool art = false;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        if (r.widget && (r.style.fg.v != -1 || r.style.bg.v != -1)) art = true;
      }
    }
    CHECK(art);
  }
  // A border-box fixed height that leaves no content row grows so the input
  // stays inside the border rather than spilling below it.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><form style=\"box-sizing:border-box;height:2lh;"
        "border:1px solid #fff\"><input></form></body>", ps, 40);
    int top = -1, bottom = -1, field = -1;
    for (size_t i = 0; i < rp.lines.size(); ++i) {
      const std::string t = line_text(rp.lines[i]);
      if (t.find("\xE2\x94\x8C") != std::string::npos) top = static_cast<int>(i);
      if (t.find("\xE2\x94\x94") != std::string::npos) bottom = static_cast<int>(i);
      if (t.find("[") != std::string::npos) field = static_cast<int>(i);
    }
    CHECK(top >= 0 && bottom > top && field > top && field < bottom);
  }
  // Auto margins centre an auto-width block that is capped by max-width.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"max-width:10ch;margin:0 auto\">hi</div></body>",
        ps, 40);
    const int l = line_with(rp, "hi");
    CHECK(l >= 0);
    if (l >= 0) CHECK(col_of(rp, l, "hi") == 15);
  }
}

void test_css_container_queries_and_units() {
  const int red = xterm_rgb(255, 0, 0);
  const int green = xterm_rgb(0, 255, 0);
  const int blue = xterm_rgb(0, 0, 255);

  // Stylesheet container-type + width: applies inside wide container, not
  // outside, not on container itself, not inside narrow container.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".card{container-type:inline-size;width:40ch}"
        ".narrow{container-type:inline-size;width:10ch}"
        "@container (min-width:20ch){.t{color:#ff0000}}"
        "</style><body>"
        "<div class=\"card\"><span class=\"t\">inside</span></div>"
        "<div class=\"narrow\"><span class=\"t\">narrow</span></div>"
        "<div class=\"card t\">self</div>"
        "<span class=\"t\">outside</span>"
        "</body>",
        ps, 80);
    const PageRun* r_in = find_run(rp, "inside");
    const PageRun* r_nar = find_run(rp, "narrow");
    const PageRun* r_self = find_run(rp, "self");
    const PageRun* r_out = find_run(rp, "outside");
    CHECK(r_in != nullptr && r_in->style.fg.v == red);
    CHECK(r_nar != nullptr && r_nar->style.fg.v != red);
    CHECK(r_self != nullptr && r_self->style.fg.v != red);
    CHECK(r_out != nullptr && r_out->style.fg.v != red);
  }

  // Nested unnamed containers: nearest eligible container wins.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".outer{container-type:inline-size;width:50ch}"
        ".inner{container-type:inline-size;width:12ch}"
        "@container (min-width:30ch){.t{color:#ff0000}}"
        "@container (max-width:15ch){.t{color:#00ff00}}"
        "</style><body>"
        "<div class=\"outer\"><span class=\"t\">outert</span>"
        "<div class=\"inner\"><span class=\"t\">innert</span></div></div>"
        "</body>",
        ps, 80);
    const PageRun* r_outer = find_run(rp, "outert");
    const PageRun* r_inner = find_run(rp, "innert");
    CHECK(r_outer != nullptr && r_outer->style.fg.v == red);
    CHECK(r_inner != nullptr && r_inner->style.fg.v == green);
  }

  // Named containers (longhand and shorthand): exact token match and lookup
  // across an inner container.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".outer{container-name:card;container-type:inline-size;width:45ch}"
        ".inner{container:sub / inline-size;width:10ch}"
        "@container card (min-width:30ch){.t{color:#ff0000}}"
        "@container car (min-width:1ch){.t{color:#0000ff}}"
        "@container Card (min-width:1ch){.t{color:#0000ff}}"
        "@container sub (max-width:15ch){.s{color:#00ff00}}"
        "</style><body>"
        "<div class=\"outer\"><div class=\"inner\">"
        "<span class=\"t\">named</span>"
        "<span class=\"s\">subhit</span>"
        "</div></div></body>",
        ps, 80);
    const PageRun* r_named = find_run(rp, "named");
    const PageRun* r_sub = find_run(rp, "subhit");
    CHECK(r_named != nullptr && r_named->style.fg.v == red);
    CHECK(r_sub != nullptr && r_sub->style.fg.v == green);
  }

  // Range syntax, orientation, aspect-ratio, not/and/or, nested parens.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".wide{container-type:size;width:50ch;height:10em}"
        ".tall{container-type:size;width:20ch;height:20em}"
        ".isize{container-type:inline-size;width:50ch;height:10em}"
        "@container (width >= 400px){.rng1{color:#ff0000}}"
        "@container (100px <= width <= 500px){.rng2{color:#00ff00}}"
        "@container (orientation: landscape){.land{color:#0000ff}}"
        "@container (orientation: portrait){.port{color:#ff0000}}"
        "@container (aspect-ratio >= 2/1){.ar{color:#00ff00}}"
        "@container ((inline-size >= 40ch) and (not (block-size > 15em))){.logic{color:#0000ff}}"
        "@container (not (min-height: 1em)){.nomatch{color:#ff0000}}"
        "@container (min-width: 60ch) or (max-height: 12em){.orelse{color:#00ff00}}"
        "</style><body>"
        "<div class=\"wide\">"
        "<span class=\"rng1\">r1</span>"
        "<span class=\"rng2\">r2</span>"
        "<span class=\"land\">ln</span>"
        "<span class=\"port\">pt</span>"
        "<span class=\"ar\">ar</span>"
        "<span class=\"logic\">lg</span>"
        "<span class=\"orelse\">or</span>"
        "</div>"
        "<div class=\"tall\">"
        "<span class=\"land\">tln</span>"
        "<span class=\"port\">tpt</span>"
        "</div>"
        "<div class=\"isize\">"
        "<span class=\"nomatch\">nm</span>"
        "</div>"
        "<span class=\"nomatch\">nmo</span>"
        "</body>",
        ps, 80);
    CHECK(find_run(rp, "r1") != nullptr && find_run(rp, "r1")->style.fg.v == red);
    CHECK(find_run(rp, "r2") != nullptr && find_run(rp, "r2")->style.fg.v == green);
    CHECK(find_run(rp, "ln") != nullptr && find_run(rp, "ln")->style.fg.v == blue);
    CHECK(find_run(rp, "pt") != nullptr && find_run(rp, "pt")->style.fg.v != red);
    // 50ch * 8 = 400px, 10em * 16 = 160px -> aspect-ratio = 2.5 >= 2/1.
    CHECK(find_run(rp, "ar") != nullptr && find_run(rp, "ar")->style.fg.v == green);
    CHECK(find_run(rp, "lg") != nullptr && find_run(rp, "lg")->style.fg.v == blue);
    CHECK(find_run(rp, "or") != nullptr && find_run(rp, "or")->style.fg.v == green);
    CHECK(find_run(rp, "tln") != nullptr && find_run(rp, "tln")->style.fg.v != blue);
    CHECK(find_run(rp, "tpt") != nullptr && find_run(rp, "tpt")->style.fg.v == red);
    // No size container -> (not (min-height: 1em)) is Unknown -> false.
    CHECK(find_run(rp, "nm") != nullptr && find_run(rp, "nm")->style.fg.v != red);
    CHECK(find_run(rp, "nmo") != nullptr && find_run(rp, "nmo")->style.fg.v != red);
  }

  // Container-type: inline-size inside size: height query skips inline-size
  // container and queries outer size container.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".outer{container-type:size;width:60ch;height:20em}"
        ".inner{container-type:inline-size;width:20ch}"
        "@container (min-height: 15em){.h{color:#ff0000}}"
        "@container (min-width: 40ch){.w{color:#00ff00}}"
        "</style><body>"
        "<div class=\"outer\"><div class=\"inner\">"
        "<span class=\"h\">hh</span><span class=\"w\">ww</span>"
        "</div></div></body>",
        ps, 80);
    CHECK(find_run(rp, "hh") != nullptr && find_run(rp, "hh")->style.fg.v == red);
    CHECK(find_run(rp, "ww") != nullptr && find_run(rp, "ww")->style.fg.v != green);
  }

  // Container query units: cqw/cqi/cqh/cqb/cqmin/cqmax in padding/width, with
  // viewport fallback when outside any container.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        "body{margin:0}"
        ".box{container-type:size;width:40ch;height:10em}"
        ".p1{padding-left:25cqw}"
        ".p2{padding-left:25cqi}"
        ".p3{padding-left:10cqh}"
        ".p4{padding-left:10cqmin}"
        ".p5{padding-left:10cqmax}"
        ".vp{padding-left:25cqw}"
        "</style><body>"
        "<div class=\"box\">"
        "<div class=\"p1\">cqw1</div>"
        "<div class=\"p2\">cqi2</div>"
        "<div class=\"p3\">cqh3</div>"
        "<div class=\"p4\">min4</div>"
        "<div class=\"p5\">max5</div>"
        "</div>"
        "<div class=\"vp\">vp6</div>"
        "</body>",
        ps, 80);
    // box width = 40ch = 320px, height = 10em = 160px.
    // 25cqw/cqi = 80px = 10 cells; 10cqh = 16px = 2 cells.
    // 10cqmin = 16px = 2 cells; 10cqmax = 32px = 4 cells.
    // vp (no container, 80 cols = 640px): 25cqw = 160px = 20 cells.
    const int l1 = line_with(rp, "cqw1");
    const int l2 = line_with(rp, "cqi2");
    const int l3 = line_with(rp, "cqh3");
    const int l4 = line_with(rp, "min4");
    const int l5 = line_with(rp, "max5");
    const int l6 = line_with(rp, "vp6");
    CHECK(l1 >= 0 && col_of(rp, l1, "cqw1") == 10);
    CHECK(l2 >= 0 && col_of(rp, l2, "cqi2") == 10);
    CHECK(l3 >= 0 && col_of(rp, l3, "cqh3") == 2);
    CHECK(l4 >= 0 && col_of(rp, l4, "min4") == 2);
    CHECK(l5 >= 0 && col_of(rp, l5, "max5") == 4);
    CHECK(l6 >= 0 && col_of(rp, l6, "vp6") == 20);
  }

  // Container style() queries (unnamed parent, named normal container,
  // existence check, combined with size query, negation).
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><style>"
        ".dark{--theme:dark;--flag:yes}"
        ".light{--theme:light}"
        ".themebox{container-name:panel;--theme:dark;width:40ch;container-type:inline-size}"
        "@container style(--theme: dark){.st{color:#ff0000}}"
        "@container style(--flag){.fl{color:#00ff00}}"
        "@container panel (min-width: 20ch) and style(--theme: dark){.cb{color:#0000ff}}"
        "@container style(not (--theme: dark)){.nt{color:#00ff00}}"
        "</style><body>"
        "<div class=\"dark\"><span class=\"st\">dk</span><span class=\"fl\">fg</span></div>"
        "<div class=\"light\"><span class=\"st\">lt</span><span class=\"nt\">nl</span></div>"
        "<div class=\"themebox\"><div class=\"light\"><span class=\"cb\">ncb</span></div></div>"
        "</body>",
        ps, 80);
    CHECK(find_run(rp, "dk") != nullptr && find_run(rp, "dk")->style.fg.v == red);
    CHECK(find_run(rp, "fg") != nullptr && find_run(rp, "fg")->style.fg.v == green);
    CHECK(find_run(rp, "lt") != nullptr && find_run(rp, "lt")->style.fg.v != red);
    CHECK(find_run(rp, "nl") != nullptr && find_run(rp, "nl")->style.fg.v == green);
    // Named query "panel" reads --theme:dark from .themebox even through .light!
    CHECK(find_run(rp, "ncb") != nullptr && find_run(rp, "ncb")->style.fg.v == blue);
  }
}

void test_css_animations_and_transitions() {
  // @keyframes block storage, selector normalization, !important drop, last wins.
  {
    StyleSheet sheet;
    sheet.add_css(
        "@keyframes fade { from { opacity: 0 } 50% { opacity: 0.5 } to { opacity: 1 } }"
        "@keyframes pair { 0%, 100% { color: red } 25.5% { color: blue; opacity: 0 !important } }"
        "@keyframes \"quoted-name\" { from { transform: translate(1px) } }"
        "@keyframes 123bad { from { opacity: 0 } }"
        "@keyframes dup { from { opacity: 0 } to { opacity: 1 } }"
        "@keyframes dup { 50% { opacity: 0.2 } }"
        "@keyframes invalid-sel { 50 { opacity: 0 } 120% { opacity: 1 } from { opacity: 0.4 } }"
        "@media screen { @keyframes screen-kf { from { opacity: 0 } } }"
        "@media print { @keyframes print-kf { from { opacity: 0 } } }");
    const KeyframeRuleSet* fade = sheet.find_keyframes("fade");
    CHECK(fade != nullptr);
    if (fade != nullptr) {
      CHECK(fade->name == "fade");
      CHECK(fade->blocks.size() == 3);
      if (fade->blocks.size() == 3) {
        CHECK(fade->blocks[0].offsets.size() == 1 && fade->blocks[0].offsets[0] == 0.0);
        CHECK(fade->blocks[0].selectors.size() == 1 && fade->blocks[0].selectors[0] == "0%");
        CHECK(fade->blocks[1].offsets.size() == 1 && fade->blocks[1].offsets[0] == 0.5);
        CHECK(fade->blocks[1].selectors.size() == 1 && fade->blocks[1].selectors[0] == "50%");
        CHECK(fade->blocks[2].offsets.size() == 1 && fade->blocks[2].offsets[0] == 1.0);
        CHECK(fade->blocks[0].declarations.size() == 1 && fade->blocks[0].declarations[0].name == "opacity");
      }
    }
    const KeyframeRuleSet* pair = sheet.find_keyframes("pair");
    CHECK(pair != nullptr);
    if (pair != nullptr) {
      CHECK(pair->blocks.size() == 2);
      if (pair->blocks.size() == 2) {
        CHECK(pair->blocks[0].offsets.size() == 2 && pair->blocks[0].offsets[0] == 0.0 &&
              pair->blocks[0].offsets[1] == 1.0);
        CHECK(pair->blocks[0].selectors.size() == 2 && pair->blocks[0].selectors[0] == "0%" &&
              pair->blocks[0].selectors[1] == "100%");
        CHECK(pair->blocks[1].offsets.size() == 1 && pair->blocks[1].offsets[0] == 0.255);
        // !important declaration is dropped; non-important kept.
        CHECK(pair->blocks[1].declarations.size() == 1 && pair->blocks[1].declarations[0].name == "color");
      }
    }
    const KeyframeRuleSet* quoted = sheet.find_keyframes("quoted-name");
    CHECK(quoted != nullptr && quoted->blocks.size() == 1);
    CHECK(sheet.find_keyframes("123bad") == nullptr);
    const KeyframeRuleSet* dup = sheet.find_keyframes("dup");
    CHECK(dup != nullptr && dup->blocks.size() == 1);  // last definition wins
    if (dup != nullptr && dup->blocks.size() == 1) CHECK(dup->blocks[0].offsets[0] == 0.5);
    const KeyframeRuleSet* badsel = sheet.find_keyframes("invalid-sel");
    CHECK(badsel != nullptr && badsel->blocks.size() == 1);
    if (badsel != nullptr && badsel->blocks.size() == 1) CHECK(badsel->blocks[0].offsets[0] == 0.0);
    CHECK(sheet.find_keyframes("screen-kf") != nullptr);
    CHECK(sheet.find_keyframes("print-kf") == nullptr);
  }

  auto styled = [](const std::string& css, const std::string& html) {
    const PageContent pc = parse_page(html, "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    ComputedStyle st = root_style();
    StyleSheet sheet;
    sheet.add_css(css);
    if (el != nullptr) sheet.apply(*el, st);
    return st;
  };

  // Longhands: seconds/ms conversion, lists, timing functions, enum keywords.
  {
    ComputedStyle st = styled(
        "div {"
        " animation-name: fade, slide;"
        " animation-duration: 1s, 250ms;"
        " animation-timing-function: ease-in, cubic-bezier(0.1, 0.2, 0.3, 0.4);"
        " animation-delay: -0.5s, 100ms;"
        " animation-iteration-count: infinite, 2.5;"
        " animation-direction: alternate, reverse;"
        " animation-fill-mode: both, forwards;"
        " animation-play-state: paused, running;"
        " animation-timeline: scroll(), --tl;"
        " animation-range-start: entry 20%;"
        " animation-range-end: normal;"
        "}",
        "<!doctype html><div>x</div>");
    CHECK(st.animation_names.size() == 2 && st.animation_names[0] == "fade" && st.animation_names[1] == "slide");
    CHECK(st.animation_durations.size() == 2 && st.animation_durations[0] == 1.0 &&
          std::fabs(st.animation_durations[1] - 0.25) < 1e-9);
    CHECK(st.animation_timings.size() == 2);
    if (st.animation_timings.size() == 2) {
      CHECK(st.animation_timings[0].kind == TimingFunction::Kind::EaseIn);
      CHECK(st.animation_timings[1].kind == TimingFunction::Kind::CubicBezier);
      CHECK(std::fabs(st.animation_timings[1].x1 - 0.1) < 1e-9 &&
            std::fabs(st.animation_timings[1].y2 - 0.4) < 1e-9);
    }
    CHECK(st.animation_delays.size() == 2 && st.animation_delays[0] == -0.5 &&
          std::fabs(st.animation_delays[1] - 0.1) < 1e-9);
    CHECK(st.animation_iteration_counts.size() == 2 && st.animation_iteration_counts[0] == -1.0 &&
          std::fabs(st.animation_iteration_counts[1] - 2.5) < 1e-9);
    CHECK(st.animation_directions.size() == 2 &&
          st.animation_directions[0] == AnimationDirection::Alternate &&
          st.animation_directions[1] == AnimationDirection::Reverse);
    CHECK(st.animation_fill_modes.size() == 2 &&
          st.animation_fill_modes[0] == AnimationFillMode::Both &&
          st.animation_fill_modes[1] == AnimationFillMode::Forwards);
    CHECK(st.animation_play_states.size() == 2 &&
          st.animation_play_states[0] == AnimationPlayState::Paused &&
          st.animation_play_states[1] == AnimationPlayState::Running);
    CHECK(st.animation_timelines.size() == 2 && st.animation_timelines[0] == "scroll()" &&
          st.animation_timelines[1] == "--tl");
    CHECK(st.animation_range_starts.size() == 1 && st.animation_range_starts[0] == "entry 20%");
    CHECK(st.animation_range_ends.size() == 1 && st.animation_range_ends[0] == "normal");
  }

  // Timing steps()/step-start/cubic-bezier validation and list cycling helpers.
  {
    ComputedStyle st = styled(
        "div { animation-name: a, b; animation-duration: 2s;"
        " animation-timing-function: steps(4, jump-start), step-end, cubic-bezier(0.1, 0.2, 0.3, 0.4); }",
        "<!doctype html><div>x</div>");
    CHECK(st.animation_timings.size() == 3);
    if (st.animation_timings.size() == 3) {
      CHECK(st.animation_timings[0].kind == TimingFunction::Kind::Steps && st.animation_timings[0].steps == 4 &&
            st.animation_timings[0].step_position == TimingFunction::StepPosition::JumpStart);
      CHECK(st.animation_timings[1].kind == TimingFunction::Kind::StepEnd);
    }
    CHECK(st.effective_animation_duration(1) == 2.0);  // duration list cycles
    CHECK(st.effective_animation_iteration_count(1) == 1.0);
    ComputedStyle bad = styled(
        "div { animation-duration: -1s; animation-timing-function: cubic-bezier(2, 0, 0, 1);"
        " animation-iteration-count: -2; transition-duration: -3s; }",
        "<!doctype html><div>x</div>");
    CHECK(bad.animation_durations.empty());
    CHECK(bad.animation_timings.empty());
    CHECK(bad.animation_iteration_counts.empty());
    CHECK(bad.transition_durations.empty());
  }

  // animation shorthand resets all longhands and handles layers/defaults.
  {
    ComputedStyle st = styled(
        "div { animation: slide 2s linear 1s 3 alternate both paused; }",
        "<!doctype html><div>x</div>");
    CHECK(st.animation_names.size() == 1 && st.animation_names[0] == "slide");
    CHECK(st.animation_durations.size() == 1 && st.animation_durations[0] == 2.0);
    CHECK(st.animation_delays.size() == 1 && st.animation_delays[0] == 1.0);
    CHECK(st.animation_iteration_counts.size() == 1 && st.animation_iteration_counts[0] == 3.0);
    CHECK(st.animation_directions.size() == 1 && st.animation_directions[0] == AnimationDirection::Alternate);
    CHECK(st.animation_fill_modes.size() == 1 && st.animation_fill_modes[0] == AnimationFillMode::Both);
    CHECK(st.animation_play_states.size() == 1 && st.animation_play_states[0] == AnimationPlayState::Paused);
    CHECK(st.animation_timings.size() == 1 && st.animation_timings[0].kind == TimingFunction::Kind::Linear);

    ComputedStyle two = styled(
        "div { animation: 300ms ease-in 2s fade, spin 1s; }",
        "<!doctype html><div>x</div>");
    CHECK(two.animation_names.size() == 2 && two.animation_names[0] == "fade" && two.animation_names[1] == "spin");
    CHECK(two.animation_durations.size() == 2 && std::fabs(two.animation_durations[0] - 0.3) < 1e-9 &&
          two.animation_durations[1] == 1.0);
    CHECK(two.animation_delays.size() == 2 && two.animation_delays[0] == 2.0 && two.animation_delays[1] == 0.0);
    CHECK(two.animation_timings.size() == 2 && two.animation_timings[0].kind == TimingFunction::Kind::EaseIn &&
          two.animation_timings[1].kind == TimingFunction::Kind::Ease);

    ComputedStyle only_time = styled("div { animation: 2s; }", "<!doctype html><div>x</div>");
    CHECK(only_time.animation_names.empty());
    CHECK(only_time.animation_durations.size() == 1 && only_time.animation_durations[0] == 2.0);

    ComputedStyle invalid = styled(
        "div { animation-duration: 1s; animation: 1s 2s 3s fade; }", "<!doctype html><div>x</div>");
    CHECK(invalid.animation_durations.size() == 1 && invalid.animation_durations[0] == 1.0);
    CHECK(invalid.animation_names.empty());
  }

  // transition longhands and shorthand.
  {
    ComputedStyle st = styled(
        "div { transition-property: opacity, transform; transition-duration: 1s, 200ms;"
        " transition-timing-function: ease-out, steps(4, jump-end); transition-delay: 50ms, -100ms;"
        " transition-behavior: allow-discrete, normal; }",
        "<!doctype html><div>x</div>");
    CHECK(st.transition_properties.size() == 2 && st.transition_properties[0] == "opacity" &&
          st.transition_properties[1] == "transform");
    CHECK(st.transition_durations.size() == 2 && st.transition_durations[0] == 1.0 &&
          std::fabs(st.transition_durations[1] - 0.2) < 1e-9);
    CHECK(st.transition_timings.size() == 2 && st.transition_timings[0].kind == TimingFunction::Kind::EaseOut &&
          st.transition_timings[1].kind == TimingFunction::Kind::Steps && st.transition_timings[1].steps == 4);
    CHECK(st.transition_delays.size() == 2 && std::fabs(st.transition_delays[0] - 0.05) < 1e-9 &&
          std::fabs(st.transition_delays[1] + 0.1) < 1e-9);
    CHECK(st.transition_behaviors.size() == 2 &&
          st.transition_behaviors[0] == TransitionBehavior::AllowDiscrete &&
          st.transition_behaviors[1] == TransitionBehavior::Normal);

    ComputedStyle sh = styled(
        "div { transition: opacity 200ms ease-in 50ms allow-discrete, 1s; }",
        "<!doctype html><div>x</div>");
    CHECK(sh.transition_properties.size() == 2 && sh.transition_properties[0] == "opacity" &&
          sh.transition_properties[1] == "all");
    CHECK(sh.transition_durations.size() == 2 && std::fabs(sh.transition_durations[0] - 0.2) < 1e-9 &&
          sh.transition_durations[1] == 1.0);
    CHECK(sh.transition_delays.size() == 2 && std::fabs(sh.transition_delays[0] - 0.05) < 1e-9 &&
          sh.transition_delays[1] == 0.0);
    CHECK(sh.transition_timings.size() == 2 && sh.transition_timings[0].kind == TimingFunction::Kind::EaseIn &&
          sh.transition_timings[1].kind == TimingFunction::Kind::Ease);
    CHECK(sh.transition_behaviors.size() == 2 &&
          sh.transition_behaviors[0] == TransitionBehavior::AllowDiscrete &&
          sh.transition_behaviors[1] == TransitionBehavior::Normal);

    ComputedStyle none = styled("div { transition: none 1s; }", "<!doctype html><div>x</div>");
    CHECK(none.transition_properties.empty());
    CHECK(none.transition_durations.size() == 1 && none.transition_durations[0] == 1.0);
  }

  // CSS-wide keywords and all copy/reset animation and transition fields.
  {
    const PageContent pc = parse_page(
        "<!doctype html><div class=\"parent\"><span class=\"child\">x</span></div>", "text/html");
    const Node* outer = find_first(pc.doc.root.get(), "div");
    const Node* inner = outer != nullptr ? find_in(outer, "span") : nullptr;
    CHECK(outer != nullptr && inner != nullptr);
    if (outer != nullptr && inner != nullptr) {
      StyleSheet sheet;
      sheet.add_css(
          ".parent { animation-name: fade; animation-duration: 2s; animation-delay: 1s;"
          " transition-property: opacity; transition-duration: 500ms; }"
          ".parent .child { animation-duration: inherit; }");
      ComputedStyle parent = root_style();
      sheet.apply_cascade(*outer, parent, CascadeContext{});
      ComputedStyle child = root_style();
      CascadeContext ctx;
      ctx.parent = &parent;
      sheet.apply_cascade(*inner, child, ctx);
      CHECK(child.animation_names.empty());  // non-inherited
      CHECK(child.animation_durations.size() == 1 && child.animation_durations[0] == 2.0);  // explicit inherit
      CHECK(child.animation_delays.empty());

      StyleSheet all_sheet;
      all_sheet.add_css(".parent { animation-name: fade; animation-duration: 2s; transition-property: opacity; }"
                        ".parent .child { all: inherit; }");
      ComputedStyle p2 = root_style();
      all_sheet.apply_cascade(*outer, p2, CascadeContext{});
      ComputedStyle c2 = root_style();
      CascadeContext ctx2;
      ctx2.parent = &p2;
      all_sheet.apply_cascade(*inner, c2, ctx2);
      CHECK(c2.animation_names.size() == 1 && c2.animation_names[0] == "fade");
      CHECK(c2.animation_durations.size() == 1 && c2.animation_durations[0] == 2.0);
      CHECK(c2.transition_properties.size() == 1 && c2.transition_properties[0] == "opacity");

      StyleSheet init_sheet;
      init_sheet.add_css(".parent { animation-name: fade; animation-duration: 2s; transition-property: opacity; }"
                         ".parent .child { all: initial; }");
      ComputedStyle c3 = root_style();
      init_sheet.apply_cascade(*inner, c3, CascadeContext{});
      CHECK(c3.animation_names.empty());
      CHECK(c3.animation_durations.empty());
      CHECK(c3.transition_properties.empty());
    }
  }
}

void test_css_content_url_typed_attr_alt() {
  const std::string png = base64_str(kPng4x2B64);
  const auto layout_with = [&](const std::string& html_src, const std::string& base,
                               const std::map<std::string, ImageResource>& images) {
    PageState ps;
    const PageContent pc = parse_page(html_src, "text/html; charset=utf-8");
    return layout_document(pc.doc, ps, base, 40, &images, ImageCellPixels{1, 2});
  };
  auto art_count = [](const RenderedPage& rp) {
    int n = 0;
    for (const PageLine& l : rp.lines) {
      for (const PageRun& r : l.runs) {
        if (r.style.fg.v < 0 && r.style.bg.v < 0) continue;
        size_t i = 0;
        while (i < r.text.size()) {
          const char32_t cp = btui::term::next_cp(r.text, i);
          if (cp != ' ') ++n;
        }
      }
    }
    return n;
  };
  {
    const std::map<std::string, ImageResource> none;
    const RenderedPage rp = layout_with(
        "<!doctype html><head><style>"
        "p::before { content: '[' url(missing.png) attr(data-x) '] '; }"
        "p::after { content: 'A' / 'ALT'; content: url(); }"
        "</style></head><body><p data-x=hi>body</p></body>",
        "http://example.com/dir/page.html", none);
    CHECK(line_with(rp, "[hi] bodyA") >= 0);
    CHECK(line_with(rp, "ALT") < 0);
  }
  {
    const RenderedPage rp = layout_with(
        "<!doctype html><head><style>"
        "p::before { content: 'ok'; content: wat; content: url(); }"
        "p::after { content: '!'; content: url(bad.png) url(); }"
        "</style></head><body><p>x</p></body>",
        "http://example.com/", {});
    CHECK(line_with(rp, "okx!") >= 0);
  }
  {
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/dir/pic.png", make_resource(png));
    const std::string html_src =
        "<!doctype html><head><style>"
        "p::before { content: url(  \"pic.png\"  ); }"
        "p::after { content: url(  pic.png  ); }"
        "</style></head><body><p>x</p></body>";
    const RenderedPage rp = layout_with(html_src, "http://example.com/dir/page.html", images);
    CHECK(art_count(rp) == 8);
    CHECK(line_with(rp, "x") >= 0);
  }
  {
    const std::string html_src =
        "<!doctype html><head><style>p::before { content: url('data:image/gif;base64," +
        std::string(kGifBasicB64) + "'); }</style></head><body><p>x</p></body>";
    const RenderedPage rp = layout_with(html_src, "http://example.com/", {});
    CHECK(art_count(rp) > 0);
    CHECK(line_with(rp, "x") >= 0);
  }
  {
    const RenderedPage missing = layout_with(
        "<!doctype html><head><style>p::before { content: url(missing.png) / 'ALT '; }</style></head>"
        "<body><p>x</p></body>",
        "http://example.com/", {});
    CHECK(line_with(missing, "ALT x") >= 0);
    CHECK(art_count(missing) == 0);
    const RenderedPage alt_only = layout_with(
        "<!doctype html><head><style>p::before { content: / 'ALT '; }</style></head>"
        "<body><p>x</p></body>",
        "http://example.com/", {});
    CHECK(line_with(alt_only, "x") >= 0);
    CHECK(line_with(alt_only, "ALT") < 0);
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/pic.png", make_resource(png));
    const RenderedPage avail = layout_with(
        "<!doctype html><head><style>p::before { content: url(pic.png) / 'ALT '; }</style></head>"
        "<body><p>x</p></body>",
        "http://example.com/", images);
    CHECK(art_count(avail) > 0);
    CHECK(line_with(avail, "ALT") < 0);
  }
  {
    const RenderedPage rp = layout_with(
        "<!doctype html><head><style>"
        "p::before { content: '[' attr(data-i type(<integer>), 'FB') '|' "
        "attr(data-n type(<number>), 0) '|' attr(data-s type(<string>), 'fb') '|' "
        "attr(data-m type(integer), 9) '|' attr(data-t type(<string>, 'inner')) '] '; }"
        "</style></head><body><p DATA-I=' 42 ' data-n=' 1.50 ' data-s='' data-m='7'>body</p></body>",
        "http://example.com/", {});
    CHECK(line_with(rp, "[42|1.5||7|inner] body") >= 0);
  }
  {
    const RenderedPage rp = layout_with(
        "<!doctype html><head><style>"
        "p::before { content: '[' attr(data-i type(<integer>), '0') '|' "
        "attr(data-n type(<number>), '0') '|' attr(data-s type(<string>), 'fb') ']'; }"
        "</style></head><body><p data-i='abc' data-n=''>x</p></body>",
        "http://example.com/", {});
    CHECK(line_with(rp, "[0|0|fb]x") >= 0);
  }
  {
    std::map<std::string, ImageResource> images;
    images.emplace("http://example.com/dir/pic.png", make_resource(png));
    const RenderedPage rp = layout_with(
        "<!doctype html><head><style>"
        "p::before { content: attr(data-icon type(<url>)); }"
        "p::after { content: attr(missing type(<url>), 'pic.png'); }"
        "</style></head><body><p data-icon='pic.png'>x</p></body>",
        "http://example.com/dir/page.html", images);
    CHECK(art_count(rp) == 8);
    CHECK(line_with(rp, "x") >= 0);
  }
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><style>p::before { content: url(a.png) / 'ALT'; content: bogus; }"
        "</style></head><body><p>x</p></body>",
        "text/html");
    StyleSheet sheet;
    collect_style_sheets(pc.doc, sheet);
    const Node* p = find_any(pc.doc.root.get(), "p");
    CHECK(p != nullptr);
    if (p != nullptr) {
      ComputedStyle parent = root_style();
      parent.display = Display::Block;
      MatchState state;
      CascadeContext ctx;
      ctx.parent = &parent;
      ctx.state = &state;
      ComputedStyle st = ua_style(*p, parent);
      sheet.apply_cascade(*p, st, ctx);
      ComputedStyle pst = st;
      ctx.parent = &st;
      sheet.apply_pseudo(*p, pst, PseudoElement::Before, ctx);
      CHECK(pst.has_content);
      CHECK(pst.content == "url(a.png)");
      CHECK(pst.content_alt == "ALT");
      StyleSheet init_sheet;
      init_sheet.add_css("p::before { content: url(a.png) / 'ALT'; } p::before { content: initial; }");
      ComputedStyle pist = st;
      init_sheet.apply_pseudo(*p, pist, PseudoElement::Before, ctx);
      CHECK(!pist.has_content);
      CHECK(pist.content.empty());
      CHECK(pist.content_alt.empty());
    }
  }
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><style>"
        ".yes::before { content: url('a.png') 'x'; }"
        ".no::before { content: url(b.png); }"
        "p::after { content: url(c.png) / 'alt'; }"
        "</style></head><body><p class=yes>x</p></body>",
        "text/html");
    StyleSheet sheet;
    collect_style_sheets(pc.doc, sheet, MediaContext{}, "http://e/dir/page.html", nullptr);
    const auto used = sheet.used_content_urls(pc.doc);
    CHECK(std::find(used.begin(), used.end(), "http://e/dir/a.png") != used.end());
    CHECK(std::find(used.begin(), used.end(), "http://e/dir/c.png") != used.end());
    CHECK(std::find(used.begin(), used.end(), "http://e/dir/b.png") == used.end());
    const std::string css = ".a::before { content: url('x.png') 'hi'; } p::after { content: url(y.png); }";
    const auto all = collect_content_urls(css, "http://e/css/");
    CHECK(std::find(all.begin(), all.end(), "http://e/css/x.png") != all.end());
    CHECK(std::find(all.begin(), all.end(), "http://e/css/y.png") != all.end());
  }
}

void test_css_text_decoration_longhands() {
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"color:#0000ff; text-decoration-line: underline; "
        "text-decoration-color:#ff0000; text-decoration-style:wavy; text-decoration-thickness:16px; "
        "text-underline-offset:8px; text-decoration-skip-ink:none\">deco</p></body>",
        ps, 40);
    const PageRun* r = find_run(rp, "deco");
    CHECK(r && r->style.underline);
    if (r) {
      CHECK(r->style.fg.v == xterm_rgb(0, 0, 255));
      CHECK(r->style.decoration_color.v == xterm_rgb(255, 0, 0));
      CHECK(r->style.decoration_style == btui::term::DecorationStyle::Wavy);
      CHECK(r->style.decoration_thickness == 2);
      CHECK(r->style.underline_offset == 1);
      CHECK(r->style.decoration_skip_ink == btui::term::DecorationSkipInk::None);
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"color:#0000ff; text-decoration-line: underline\">cur</p></body>", ps, 40);
    const PageRun* r = find_run(rp, "cur");
    CHECK(r && r->style.underline);
    if (r) CHECK(r->style.decoration_color.v == r->style.fg.v);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"text-decoration: dotted 4px #ff0000; text-decoration-line: underline; "
        "text-decoration-style: bogus; text-decoration-color: notacolor; text-decoration-thickness: -2px; "
        "text-underline-offset: nope; text-decoration-skip-ink: sideways\">keep</p></body>",
        ps, 40);
    const PageRun* r = find_run(rp, "keep");
    CHECK(r && r->style.underline);
    if (r) {
      CHECK(r->style.decoration_style == btui::term::DecorationStyle::Dotted);
      CHECK(r->style.decoration_color.v == xterm_rgb(255, 0, 0));
      CHECK(r->style.decoration_thickness == 1);
      CHECK(r->style.underline_offset == 0);
      CHECK(r->style.decoration_skip_ink == btui::term::DecorationSkipInk::Auto);
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body>"
        "<p style=\"text-decoration: underline red wavy 8px; text-decoration-skip-ink:none; text-decoration: overline line-through #00ff00 dashed 4px\">sh</p>"
        "<p style=\"text-decoration: dotted 9px #ff0000; text-decoration: underline\">reset</p></body>",
        ps, 40);
    const PageRun* sh = find_run(rp, "sh");
    CHECK(sh && sh->style.overline && sh->style.strike && !sh->style.underline);
    if (sh) {
      CHECK(sh->style.decoration_color.v == xterm_rgb(0, 255, 0));
      CHECK(sh->style.decoration_style == btui::term::DecorationStyle::Dashed);
      CHECK(sh->style.decoration_thickness == 1);
      CHECK(sh->style.decoration_skip_ink == btui::term::DecorationSkipInk::None);
    }
    const PageRun* rs = find_run(rp, "reset");
    CHECK(rs && rs->style.underline && !rs->style.overline && !rs->style.strike);
    if (rs) {
      CHECK(rs->style.decoration_color.v == rs->style.fg.v);
      CHECK(rs->style.decoration_style == btui::term::DecorationStyle::Solid);
      CHECK(rs->style.decoration_thickness == 1);
      CHECK(rs->style.decoration_skip_ink == btui::term::DecorationSkipInk::Auto);
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><p style=\"text-decoration: underline dashed #ff0000; text-decoration: underline bogus\">bad</p></body>",
        ps, 40);
    const PageRun* r = find_run(rp, "bad");
    CHECK(r && r->style.underline);
    if (r) {
      CHECK(r->style.decoration_style == btui::term::DecorationStyle::Dashed);
      CHECK(r->style.decoration_color.v == xterm_rgb(255, 0, 0));
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body>"
        "<div style=\"color:#0000ff; text-decoration: underline #ff0000 double 16px; text-decoration-skip-ink:all\">"
        "<span style=\"color:#00ff00\">child</span></div>"
        "<div style=\"color:#ff0000; text-decoration: underline\"><span style=\"color:#0000ff\">cur</span></div>"
        "</body>", ps, 40);
    const PageRun* child = find_run(rp, "child");
    CHECK(child && child->style.underline);
    if (child) {
      CHECK(child->style.fg.v == xterm_rgb(0, 255, 0));
      CHECK(child->style.decoration_color.v == xterm_rgb(255, 0, 0));
      CHECK(child->style.decoration_style == btui::term::DecorationStyle::Double);
      CHECK(child->style.decoration_thickness == 2);
      CHECK(child->style.decoration_skip_ink == btui::term::DecorationSkipInk::All);
    }
    const PageRun* cur = find_run(rp, "cur");
    CHECK(cur && cur->style.underline);
    if (cur) {
      CHECK(cur->style.fg.v == xterm_rgb(0, 0, 255));
      CHECK(cur->style.decoration_color.v == xterm_rgb(255, 0, 0));
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body>"
        "<div style=\"text-decoration: underline #ff0000 wavy 8px; text-decoration-skip-ink:none\">"
        "<p style=\"text-decoration-color: initial; text-decoration-style: unset; text-decoration-skip-ink: none\">init</p>"
        "<p style=\"text-decoration-color: inherit; text-decoration-style: inherit\">inh</p>"
        "<p style=\"text-decoration: underline; text-decoration: initial\">allinit</p>"
        "</div></body>", ps, 40);
    const PageRun* ini = find_run(rp, "init");
    CHECK(ini && ini->style.underline);
    if (ini) {
      CHECK(ini->style.decoration_color.v == ini->style.fg.v);
      CHECK(ini->style.decoration_style == btui::term::DecorationStyle::Solid);
      CHECK(ini->style.decoration_skip_ink == btui::term::DecorationSkipInk::None);
    }
    const PageRun* inh = find_run(rp, "inh");
    CHECK(inh && inh->style.underline);
    if (inh) {
      CHECK(inh->style.decoration_color.v == xterm_rgb(255, 0, 0));
      CHECK(inh->style.decoration_style == btui::term::DecorationStyle::Wavy);
    }
    const PageRun* ai = find_run(rp, "allinit");
    CHECK(ai && !ai->style.underline && !ai->style.strike && !ai->style.overline);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body>"
        "<p style=\"font-size:32px; text-decoration: underline; text-decoration-thickness:50%; text-underline-offset:25%\">pct</p>"
        "<p style=\"text-decoration: underline; text-decoration-color: transparent\">gone</p></body>",
        ps, 40);
    const PageRun* pct = find_run(rp, "pct");
    CHECK(pct && pct->style.underline);
    if (pct) {
      CHECK(pct->style.decoration_thickness == 2);
      CHECK(pct->style.underline_offset == 1);
    }
    const PageRun* gone = find_run(rp, "gone");
    CHECK(gone && !gone->style.underline && !gone->style.strike && !gone->style.overline);
  }
}

void test_css_content_target_leader_string() {
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "@counter-style bin { system: numeric; symbols: \"0\" \"1\"; }"
        "body { counter-reset: fig; }"
        ".fig { counter-increment: fig; }"
        "p::before { content: 'see ' target-counter(#f2, fig) ' ' "
        "target-counter(url(#f2), fig, upper-roman) ' ' "
        "target-counter(\"#f2\", fig, symbols(numeric \"0\" \"1\")) ' ' "
        "target-counter(#f2, fig, bin); }"
        "</style></head><body>"
        "<div id=f1 class=fig>one</div><div id=f2 class=fig>two</div><p>x</p></body>",
        ps, 60);
    CHECK(line_with(rp, "see 2 II 10 10x") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>body { counter-reset: c 3; }"
        "p::before { content: '[' target-counter(#missing, c) '|' target-counter(#t, nope) '|' "
        "target-counter('http://other/#t', c) ']'; }"
        "</style></head><body><div id=t></div><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "[||]x") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "p::before { content: target-counter(#a, c) ':' target-counter(#b, c) ':' target-counter(#c, c) ' '; }"
        "</style></head><body>"
        "<div id=a style='counter-reset: c 5'></div>"
        "<div id=b style='counter-set: c 9'></div>"
        "<div id=c style='counter-increment: c 2'></div><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "5:9:11 x") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "body { counter-reset: sec 1; }"
        ".a { counter-reset: sec 0; counter-increment: sec; }"
        ".b { counter-increment: sec; }"
        "p::before { content: target-counter(#t, sec) '/' target-counters(#t, sec, '.') '/' "
        "target-counters(#t, sec, '-', upper-roman); }"
        "</style></head><body>"
        "<div class=a><div id=t class=b></div></div><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "2/1.2/I-IIx") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>p::before { content: target-counter(#li2, list-item) ' '; }</style></head>"
        "<body><ol><li id=li1>one</li><li id=li2>two</li></ol><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "2 x") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "p::before { content: 'OK'; }"
        "p::before { content: leader(; }"
        "p::before { content: string(missing, bogus); }"
        "p::before { content: target-counter(#x); }"
        "</style></head><body><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "OKx") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "p::before { content: 'A' leader(solid) 'B'; }"
        "div.t::before { content: 'T' leader(dotted) ' 1'; }"
        "div.s::before { content: 'L' leader(space) 'R'; }"
        "div.c::before { content: 'X' leader('=') 'Y'; }"
        "</style></head><body><p></p><div class=t></div><div class=s></div><div class=c></div></body>",
        ps, 10);
    CHECK(line_with(rp, "A________B") >= 0);
    CHECK(line_with(rp, "T. . . . 1") >= 0);
    CHECK(line_with(rp, "L        R") >= 0);
    CHECK(line_with(rp, "X========Y") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>div::before { content: 'Title ' leader(dotted) ' 1'; }</style></head>"
        "<body><div></div></body>",
        ps, 20);
    CHECK(line_with(rp, "Title. . . . . . . 1") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "h1 { string-set: t content(); }"
        "h1::after { content: '[' string(t, start) '|' string(t, first-except) ']'; }"
        "p::before { content: string(t, first) '/' string(t) '/' string(t, start) '/' "
        "string(t, last) '/' string(t, first-except) ' '; }"
        "</style></head><body><h1>One</h1><p>a</p><h1>Two</h1><p>b</p></body>",
        ps, 60);
    CHECK(line_with(rp, "One[|]") >= 0);
    CHECK(line_with(rp, "One/One/One/One/One a") >= 0);
    CHECK(line_with(rp, "Two[One|]") >= 0);
    CHECK(line_with(rp, "One/One/Two/Two/One b") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>"
        "body { counter-reset: c; }"
        "h2 { counter-increment: c; string-set: label attr(data-label), num counter(c); }"
        "p::before { content: '[' string(label, last) ':' string(num, last) '] '; }"
        "</style></head><body>"
        "<h2 data-label=first>A</h2><p>a</p><h2 data-label=second>B</h2><p>b</p></body>",
        ps, 40);
    CHECK(line_with(rp, "[first:1] a") >= 0);
    CHECK(line_with(rp, "[second:2] b") >= 0);
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><head><style>div { string-set: t content(); } "
        "p::before { content: '<' string(t, last) '> '; }</style></head>"
        "<body><div>A<span>B</span></div><p>x</p></body>",
        ps, 40);
    CHECK(line_with(rp, "<A B> x") >= 0);
  }
}

void test_css_clip_path_basic_shapes() {
  // Parsing, copying, CSS-wide keywords and clip-rule inheritance.
  {
    const PageContent pc = parse_page(
        "<!doctype html><div class=\"parent\"><span class=\"child\">x</span></div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    const Node* child = el != nullptr ? find_in(el, "span") : nullptr;
    CHECK(el != nullptr && child != nullptr);
    if (el != nullptr && child != nullptr) {
      auto styled = [&](const std::string& css) {
        ComputedStyle st = root_style();
        StyleSheet sheet;
        sheet.add_css(css);
        sheet.apply(*el, st);
        return st;
      };
      const ComputedStyle def = styled("div { color: red; }");
      CHECK(def.clip_path.kind == ClipPathKind::None);
      CHECK(def.clip_rule == ClipFillRule::NonZero);
      {
        const ComputedStyle st = styled("div { clip-path: circle(50% at 25% 75%); }");
        CHECK(st.clip_path.kind == ClipPathKind::Circle);
        CHECK(st.clip_path.box == ClipBox::BorderBox);
        CHECK(st.clip_path.radius_x.kind == ClipRadiusKind::Length);
        CHECK(st.clip_path.radius_x.length.percent && st.clip_path.radius_x.length.value == 50.0);
        CHECK(st.clip_path.position.x.anchor == 0.25 && st.clip_path.position.y.anchor == 0.75);
        CHECK(!st.clip_path.position.x.has_offset && !st.clip_path.position.y.has_offset);
      }
      {
        const ComputedStyle st = styled("div { clip-path: ellipse(closest-side farthest-side at center); }");
        CHECK(st.clip_path.kind == ClipPathKind::Ellipse);
        CHECK(st.clip_path.radius_x.kind == ClipRadiusKind::ClosestSide);
        CHECK(st.clip_path.radius_y.kind == ClipRadiusKind::FarthestSide);
        CHECK(st.clip_path.position.x.anchor == 0.5 && st.clip_path.position.y.anchor == 0.5);
      }
      {
        const ComputedStyle st = styled("div { clip-path: polygon(evenodd, 0% 10%, 100% 20%, 50% 100%); }");
        CHECK(st.clip_path.kind == ClipPathKind::Polygon);
        CHECK(st.clip_path.has_fill_rule && st.clip_path.fill_rule == ClipFillRule::EvenOdd);
        CHECK(st.clip_path.points.size() == 3);
        if (st.clip_path.points.size() == 3) {
          CHECK(st.clip_path.points[0].x.percent && st.clip_path.points[0].x.value == 0.0);
          CHECK(st.clip_path.points[1].x.percent && st.clip_path.points[1].x.value == 100.0);
          CHECK(st.clip_path.points[2].y.percent && st.clip_path.points[2].y.value == 100.0);
        }
      }
      {
        const ComputedStyle st = styled("div { clip-path: inset(1px 2px 3px 4px round 5px); }");
        CHECK(st.clip_path.kind == ClipPathKind::Inset);
        CHECK(st.clip_path.has_round);
        CHECK(!st.clip_path.inset[0].percent && st.clip_path.inset[0].value == 1.0);
        CHECK(st.clip_path.inset[1].value == 2.0 && st.clip_path.inset[2].value == 3.0 &&
              st.clip_path.inset[3].value == 4.0);
      }
      {
        const ComputedStyle st = styled("div { clip-path: rect(10% auto 90% 20%); }");
        CHECK(st.clip_path.kind == ClipPathKind::Rect);
        CHECK(st.clip_path.rect_edges[0].percent && st.clip_path.rect_edges[0].value == 10.0);
        CHECK(st.clip_path.rect_edges[1].is_auto && st.clip_path.rect_edges[3].value == 20.0);
        const ComputedStyle legacy = styled("div { clip: rect(0px, 10px, 20px, 0px); }");
        CHECK(legacy.clip_path.kind == ClipPathKind::Rect);
        CHECK(legacy.clip_path.rect_edges[1].value == 10.0 && legacy.clip_path.rect_edges[2].value == 20.0);
      }
      {
        const ComputedStyle st = styled("div { clip-path: xywh(10% 20px 30% 40px); }");
        CHECK(st.clip_path.kind == ClipPathKind::Xywh);
        CHECK(st.clip_path.x.percent && st.clip_path.x.value == 10.0);
        CHECK(!st.clip_path.y.percent && st.clip_path.y.value == 20.0);
        CHECK(st.clip_path.w.percent && st.clip_path.w.value == 30.0);
        CHECK(!st.clip_path.h.percent && st.clip_path.h.value == 40.0);
      }
      {
        const ComputedStyle st = styled("div { clip-path: path(evenodd, \"M0 0 L10 0 Z\"); }");
        CHECK(st.clip_path.kind == ClipPathKind::Path);
        CHECK(st.clip_path.has_fill_rule && st.clip_path.fill_rule == ClipFillRule::EvenOdd);
        CHECK(st.clip_path.path_data == "M0 0 L10 0 Z");
      }
      // Box keywords alone and combined with a shape.
      {
        const ComputedStyle st = styled("div { clip-path: margin-box; }");
        CHECK(st.clip_path.kind == ClipPathKind::Box && st.clip_path.box == ClipBox::MarginBox);
        const ComputedStyle st2 = styled("div { clip-path: padding-box circle(10px); }");
        CHECK(st2.clip_path.kind == ClipPathKind::Circle && st2.clip_path.box == ClipBox::PaddingBox);
        const ComputedStyle st3 = styled("div { clip-path: content-box; }");
        CHECK(st3.clip_path.kind == ClipPathKind::Box && st3.clip_path.box == ClipBox::ContentBox);
        const ComputedStyle st4 = styled("div { clip-path: fill-box; }");
        CHECK(st4.clip_path.kind == ClipPathKind::Box && st4.clip_path.box == ClipBox::FillBox);
        const ComputedStyle st5 = styled("div { clip-path: stroke-box; }");
        CHECK(st5.clip_path.kind == ClipPathKind::Box && st5.clip_path.box == ClipBox::StrokeBox);
        const ComputedStyle st6 = styled("div { clip-path: view-box; }");
        CHECK(st6.clip_path.kind == ClipPathKind::Box && st6.clip_path.box == ClipBox::ViewBox);
        const ComputedStyle st7 = styled("div { clip-path: circle(20px); clip-path: none; }");
        CHECK(st7.clip_path.kind == ClipPathKind::None && !st7.clip_hidden);
      }
      // Invalid values are ignored and keep the previous declaration.
      {
        const ComputedStyle st = styled(
            "div { clip-path: circle(25%); clip-path: circle(10% 20%); clip-path: polygon(0 0, 10 10);"
            " clip-path: url(#x); clip-path: inset(); }");
        CHECK(st.clip_path.kind == ClipPathKind::Circle);
        CHECK(st.clip_path.radius_x.length.value == 25.0);
      }
      {
        const ComputedStyle st = styled("div { clip-rule: evenodd; clip-rule: bogus; }");
        CHECK(st.clip_rule == ClipFillRule::EvenOdd);
        const ComputedStyle st2 = styled("div { clip-rule: evenodd; clip-rule: nonzero; }");
        CHECK(st2.clip_rule == ClipFillRule::NonZero);
      }
      // clip-rule inherits; clip-path does not (unless explicitly inherited).
      {
        StyleSheet sheet;
        sheet.add_css(".parent { clip-rule: evenodd; clip-path: circle(10px); }");
        ComputedStyle parent = root_style();
        sheet.apply_cascade(*el, parent, CascadeContext{});
        ComputedStyle ch = ua_style(*child, parent);
        CascadeContext ctx;
        ctx.parent = &parent;
        sheet.apply_cascade(*child, ch, ctx);
        CHECK(ch.clip_rule == ClipFillRule::EvenOdd);
        CHECK(ch.clip_path.kind == ClipPathKind::None);
        StyleSheet inh;
        inh.add_css(".parent { clip-path: circle(10px); } .parent .child { clip-path: inherit; }");
        ComputedStyle p2 = root_style();
        inh.apply_cascade(*el, p2, CascadeContext{});
        ComputedStyle c2 = root_style();
        CascadeContext ctx2;
        ctx2.parent = &p2;
        inh.apply_cascade(*child, c2, ctx2);
        CHECK(c2.clip_path.kind == ClipPathKind::Circle && c2.clip_path.radius_x.length.value == 10.0);
        StyleSheet all_init;
        all_init.add_css(".parent .child { all: initial; }");
        ComputedStyle c4 = root_style();
        CascadeContext ctx4;
        ctx4.parent = &p2;
        all_init.apply_cascade(*child, c4, ctx4);
        CHECK(c4.clip_path.kind == ClipPathKind::None && c4.clip_rule == ClipFillRule::NonZero);
      }
    }
  }

  auto cell_style = [](const RenderedPage& page, int li, int col) {
    btui::term::Style out;
    if (li < 0 || li >= static_cast<int>(page.lines.size()) || col < 0) return out;
    int c = 0;
    for (const PageRun& r : page.lines[static_cast<size_t>(li)].runs) {
      size_t i = 0;
      while (i < r.text.size()) {
        const char32_t cp = btui::term::next_cp(r.text, i);
        const int w = std::max(1, btui::term::char_width(cp));
        if (col >= c && col < c + w) return r.style;
        c += w;
      }
    }
    return out;
  };

  const int BLUE = xterm_rgb(0, 0, 255);
  // Inset clipping hides border, background and text cells outside the shape
  // while preserving line width and layout.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:10ch; border:1px solid #ff0000; background:#0000ff;"
        " clip-path: inset(0 50% 0 0)\">abcdefghij</div></body>",
        ps, 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_width(rp.lines[0]) == 12 && line_width(rp.lines[1]) == 12 && line_width(rp.lines[2]) == 12);
      EXPECT_STR(line_text(rp.lines[0]), "\xE2\x94\x8C" "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80" + std::string(6, ' '));
      EXPECT_STR(line_text(rp.lines[1]), "\xE2\x94\x82" "abcde" + std::string(6, ' '));
      EXPECT_STR(line_text(rp.lines[2]), "\xE2\x94\x94" "\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80\xE2\x94\x80" + std::string(6, ' '));
      CHECK(cell_style(rp, 1, 1).bg.v == BLUE);
      CHECK(cell_style(rp, 1, 5).bg.v == BLUE);
      CHECK(cell_style(rp, 1, 6).bg.v == -1);
      CHECK(cell_style(rp, 0, 0).fg.v != -1 && cell_style(rp, 0, 6).fg.v == -1);
    }
  }
  // Polygon clipping, with nonzero vs evenodd fill and inherited clip-rule.
  {
    const std::string poly =
        "0 0, 100% 0, 100% 100%, 0 100%, 0 0, 100% 0, 100% 100%, 0 100%";
    auto clip_box = [&](const std::string& css) {
      PageState ps;
      return layout_css(
          "<!doctype html><body><div style=\"width:4ch; height:2lh; background:#0000ff; " + css +
              "\">AB<br>CD</div></body>",
          ps, 20);
    };
    {
      const RenderedPage rp = clip_box("clip-path: polygon(" + poly + ")");
      CHECK(rp.lines.size() == 2);
      if (rp.lines.size() == 2) {
        EXPECT_STR(trimmed(line_text(rp.lines[0])), "AB");
        EXPECT_STR(trimmed(line_text(rp.lines[1])), "CD");
      }
    }
    {
      const RenderedPage rp = clip_box("clip-path: polygon(evenodd, " + poly + ")");
      CHECK(rp.lines.size() == 2);
      if (rp.lines.size() == 2) {
        EXPECT_STR(trimmed(line_text(rp.lines[0])), "");
        EXPECT_STR(trimmed(line_text(rp.lines[1])), "");
        CHECK(line_width(rp.lines[0]) == 4 && line_width(rp.lines[1]) == 4);
      }
    }
    {
      const RenderedPage rp = clip_box("clip-rule: evenodd; clip-path: polygon(" + poly + ")");
      CHECK(rp.lines.size() == 2);
      if (rp.lines.size() == 2) {
        EXPECT_STR(trimmed(line_text(rp.lines[0])), "");
        EXPECT_STR(trimmed(line_text(rp.lines[1])), "");
      }
    }
    {
      const RenderedPage rp = clip_box("clip-rule: evenodd; clip-path: polygon(nonzero, " + poly + ")");
      CHECK(rp.lines.size() == 2);
      if (rp.lines.size() == 2) {
        EXPECT_STR(trimmed(line_text(rp.lines[0])), "AB");
        EXPECT_STR(trimmed(line_text(rp.lines[1])), "CD");
      }
    }
  }
  // Circle, ellipse and xywh shapes.
  {
    PageState ps;
    const RenderedPage circle = layout_css(
        "<!doctype html><body><div style=\"width:10ch; height:5lh; background:#0000ff;"
        " clip-path: circle(closest-side)\">X</div></body>",
        ps, 20);
    CHECK(circle.lines.size() == 5);
    if (circle.lines.size() == 5) {
      CHECK(cell_style(circle, 2, 5).bg.v == BLUE);
      CHECK(cell_style(circle, 2, 0).bg.v == -1);
      CHECK(cell_style(circle, 0, 0).bg.v == -1);
      CHECK(cell_style(circle, 4, 9).bg.v == -1);
      CHECK(line_text(circle.lines[0]).find('X') == std::string::npos);
    }
    const RenderedPage ellipse = layout_css(
        "<!doctype html><body><div style=\"width:10ch; height:5lh; background:#0000ff;"
        " clip-path: ellipse(20% 40% at center)\">X</div></body>",
        ps, 20);
    CHECK(ellipse.lines.size() == 5);
    if (ellipse.lines.size() == 5) {
      CHECK(cell_style(ellipse, 2, 5).bg.v == BLUE);
      CHECK(cell_style(ellipse, 2, 0).bg.v == -1);
      CHECK(cell_style(ellipse, 0, 5).bg.v == -1);
    }
    const RenderedPage xywh = layout_css(
        "<!doctype html><body><div style=\"width:10ch; height:2lh; background:#0000ff;"
        " clip-path: xywh(0 0 50% 100%)\">AB</div></body>",
        ps, 20);
    CHECK(xywh.lines.size() == 2);
    if (xywh.lines.size() == 2) {
      CHECK(cell_style(xywh, 0, 4).bg.v == BLUE);
      CHECK(cell_style(xywh, 0, 5).bg.v == -1);
      CHECK(line_width(xywh.lines[0]) == 10 && line_width(xywh.lines[1]) == 10);
      EXPECT_STR(trimmed(line_text(xywh.lines[0])), "AB");
    }
  }
  // Box keywords select the reference box for clipping.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch; padding:0 1ch; border:1px solid #ff0000;"
        " background:#0000ff; clip-path: content-box\">abcd</div></body>",
        ps, 20);
    CHECK(rp.lines.size() == 3);
    if (rp.lines.size() == 3) {
      CHECK(line_width(rp.lines[0]) == 8 && line_width(rp.lines[1]) == 8 && line_width(rp.lines[2]) == 8);
      EXPECT_STR(trimmed(line_text(rp.lines[0])), "");
      EXPECT_STR(line_text(rp.lines[1]), "  abcd  ");
      EXPECT_STR(trimmed(line_text(rp.lines[2])), "");
      CHECK(cell_style(rp, 1, 2).bg.v == BLUE);
      CHECK(cell_style(rp, 1, 1).bg.v == -1 && cell_style(rp, 1, 6).bg.v == -1);
    }
  }
  // Image art is clipped cell-by-cell.
  {
    PageState ps;
    const std::string html =
        "<!doctype html><head><style>img { display: block; clip-path: inset(0 50% 0 0); }</style></head>"
        "<body><img src=\"data:image/png;base64," +
        std::string(kPng4x2B64) + "\" width=\"4\" height=\"2\"></body>";
    const PageContent pc = parse_page(html, "text/html; charset=utf-8");
    const RenderedPage rp =
        layout_document(pc.doc, ps, "http://example.com/", 20, nullptr, ImageCellPixels{1, 2});
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      std::vector<std::pair<int, int>> cells;
      for (const PageRun& r : rp.lines[0].runs) {
        size_t i = 0;
        while (i < r.text.size()) {
          (void)btui::term::next_cp(r.text, i);
          cells.emplace_back(r.style.fg.v, r.style.bg.v);
        }
      }
      CHECK(cells.size() >= 4);
      if (cells.size() >= 4) {
        CHECK(cells[0].first != -1 && cells[1].first != -1);
        CHECK(cells[2].first == -1 && cells[2].second == -1);
        CHECK(cells[3].first == -1 && cells[3].second == -1);
      }
    }
  }
  // Fully collapsed inset still hides the element as before.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"clip-path: inset(100%)\">hidden</div></body>", ps, 20);
    CHECK(line_with(rp, "hidden") == -1);
  }
}

void test_css_border_radius() {
  const PageContent pc = parse_page(
      "<!doctype html><div class=\"parent\"><span class=\"child\">x</span></div>", "text/html");
  const Node* el = find_first(pc.doc.root.get(), "div");
  const Node* child = el != nullptr ? find_in(el, "span") : nullptr;
  CHECK(el != nullptr && child != nullptr);
  if (el != nullptr && child != nullptr) {
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      sheet.apply(*el, st);
      return st;
    };
    {
      const ComputedStyle st = styled(
          "div { border-top-left-radius: 10px 20px; border-top-right-radius: 4px;"
          " border-bottom-right-radius: 15%; border-bottom-left-radius: 2em 3px; }");
      CHECK(st.border_radius[0].x.value == 10.0 && !st.border_radius[0].x.percent);
      CHECK(st.border_radius[0].y.value == 20.0 && !st.border_radius[0].y.percent);
      CHECK(st.border_radius[1].x.value == 4.0 && st.border_radius[1].y.value == 4.0);
      CHECK(st.border_radius[2].x.percent && st.border_radius[2].x.value == 15.0);
      CHECK(st.border_radius[2].y.percent && st.border_radius[2].y.value == 15.0);
      CHECK(st.border_radius[3].x.value == 32.0 && st.border_radius[3].y.value == 3.0);
    }
    {
      const ComputedStyle st = styled("div { border-radius: 8px 16px 24px; }");
      CHECK(st.border_radius[0].x.value == 8.0 && st.border_radius[0].y.value == 8.0);
      CHECK(st.border_radius[1].x.value == 16.0 && st.border_radius[1].y.value == 16.0);
      CHECK(st.border_radius[2].x.value == 24.0 && st.border_radius[2].y.value == 24.0);
      CHECK(st.border_radius[3].x.value == 16.0 && st.border_radius[3].y.value == 16.0);
    }
    {
      const ComputedStyle st = styled("div { border-radius: 8px 16px / 4px 12px; }");
      CHECK(st.border_radius[0].x.value == 8.0 && st.border_radius[0].y.value == 4.0);
      CHECK(st.border_radius[1].x.value == 16.0 && st.border_radius[1].y.value == 12.0);
      CHECK(st.border_radius[2].x.value == 8.0 && st.border_radius[2].y.value == 4.0);
      CHECK(st.border_radius[3].x.value == 16.0 && st.border_radius[3].y.value == 12.0);
    }
    {
      const ComputedStyle st = styled(
          "div { border-start-start-radius: 3px; border-start-end-radius: 4px;"
          " border-end-start-radius: 5px; border-end-end-radius: 6px; }");
      CHECK(st.border_radius[0].x.value == 3.0);
      CHECK(st.border_radius[1].x.value == 4.0);
      CHECK(st.border_radius[3].x.value == 5.0);
      CHECK(st.border_radius[2].x.value == 6.0);
    }
    {
      const ComputedStyle st = styled(
          "div { border-radius: 6px; border-top-left-radius: -2px; border-radius: 9px / -4px;"
          " border-bottom-right-radius: 10px -3px; border-top-right-radius: 12foo; }");
      CHECK(st.border_radius[0].x.value == 6.0 && st.border_radius[0].y.value == 6.0);
      CHECK(st.border_radius[1].x.value == 6.0);
      CHECK(st.border_radius[2].x.value == 6.0);
      CHECK(st.border_radius[3].x.value == 6.0);
    }
    {
      ComputedStyle parent = root_style();
      parent.border_radius[0] = CornerRadius{RadiusLength{12.0, false}, RadiusLength{12.0, false}};
      detail::PropEnv env;
      env.element = el;
      ComputedStyle st = root_style();
      CHECK(detail::apply_declaration(st, "border-top-left-radius", "inherit", env, root_style(), &parent, nullptr));
      CHECK(st.border_radius[0].x.value == 12.0);
      CHECK(detail::apply_declaration(st, "border-top-right-radius", "initial", env, root_style(), &parent, nullptr));
      CHECK(st.border_radius[1].x.value == 0.0);
      ComputedStyle st2 = root_style();
      st2.border_radius[3].x = {7.0, false};
      CHECK(detail::apply_declaration(st2, "border-radius", "unset", env, root_style(), &parent, nullptr));
      CHECK(st2.border_radius[3].x.value == 0.0);
      ComputedStyle st3 = root_style();
      st3.border_radius[2].x = {7.0, false};
      CHECK(detail::apply_declaration(st3, "all", "initial", env, root_style(), &parent, nullptr));
      CHECK(st3.border_radius[2].x.value == 0.0);
    }
  }

  auto cell_style = [](const RenderedPage& page, int li, int col) {
    btui::term::Style out;
    if (li < 0 || li >= static_cast<int>(page.lines.size()) || col < 0) return out;
    int c = 0;
    for (const PageRun& r : page.lines[static_cast<size_t>(li)].runs) {
      size_t i = 0;
      while (i < r.text.size()) {
        const char32_t cp = btui::term::next_cp(r.text, i);
        const int w = std::max(1, btui::term::char_width(cp));
        if (col >= c && col < c + w) return r.style;
        c += w;
      }
    }
    return out;
  };
  const int RED = xterm_rgb(255, 0, 0);
  const int BLUE = xterm_rgb(0, 0, 255);
  // Rounded border glyphs and blanked corner cells.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"display:inline-block; width:4ch; height:2lh;"
        " border:1px solid #ff0000; border-radius:16px / 32px\">abcd</div></body>", ps, 20);
    CHECK(rp.lines.size() == 4);
    if (rp.lines.size() == 4) {
      EXPECT_STR(line_text(rp.lines[0]), " \xE2\x95\xAD\xE2\x94\x80\xE2\x94\x80\xE2\x95\xAE ");
      EXPECT_STR(line_text(rp.lines[1]), "\xE2\x94\x82" "abcd" "\xE2\x94\x82");
      EXPECT_STR(line_text(rp.lines[2]), "\xE2\x94\x82" "    " "\xE2\x94\x82");
      EXPECT_STR(line_text(rp.lines[3]), " \xE2\x95\xB0\xE2\x94\x80\xE2\x94\x80\xE2\x95\xAF ");
      CHECK(line_width(rp.lines[0]) == 6 && line_width(rp.lines[1]) == 6 && line_width(rp.lines[2]) == 6 &&
            line_width(rp.lines[3]) == 6);
      CHECK(cell_style(rp, 0, 0).fg.v == -1 && cell_style(rp, 0, 0).bg.v == -1);
      CHECK(cell_style(rp, 0, 1).fg.v == RED);
    }
  }
  // Background fill clipped by rounded corners with line widths preserved.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:10ch; height:4lh; background:#0000ff;"
        " border-radius:32px\">x</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 4);
    if (rp.lines.size() >= 4) {
      CHECK(line_width(rp.lines[0]) == 10 && line_width(rp.lines[3]) == 10);
      CHECK(cell_style(rp, 0, 0).bg.v == -1 && cell_style(rp, 0, 9).bg.v == -1);
      CHECK(cell_style(rp, 0, 5).bg.v == BLUE);
      CHECK(cell_style(rp, 3, 0).bg.v == -1 && cell_style(rp, 3, 9).bg.v == -1);
      CHECK(cell_style(rp, 3, 5).bg.v == BLUE);
    }
  }
  // Background-image art is clipped by rounded corners.
  {
    PageState ps;
    const std::string png = base64_str(kPng4x2B64);
    std::map<std::string, ImageResource> images;
    images.emplace("http://e/pic.png", make_resource(png));
    const PageContent bpc = parse_page(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:4lh;"
        " background:url(pic.png) no-repeat center/100% 100%; border-radius:16px / 32px\"></div></body>",
        "text/html");
    const RenderedPage rp =
        layout_document(bpc.doc, ps, "http://e/", 20, &images, ImageCellPixels{1, 2}, nullptr, 24);
    CHECK(rp.lines.size() >= 4);
    if (rp.lines.size() >= 4) {
      const auto corner = cell_style(rp, 0, 0);
      CHECK(corner.fg.v == -1 && corner.bg.v == -1);
      bool art = false;
      for (int li = 0; li < 4 && !art; ++li) {
        for (int c = 0; c < 8; ++c) {
          const auto cs = cell_style(rp, li, c);
          if (cs.fg.v != -1 || cs.bg.v != -1) art = true;
        }
      }
      CHECK(art);
    }
  }
  // Percentage radii resolve against the border box.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:10ch; height:4lh; background:#0000ff;"
        " border-radius:50%\">x</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 4);
    if (rp.lines.size() >= 4) {
      CHECK(cell_style(rp, 0, 0).bg.v == -1 && cell_style(rp, 0, 5).bg.v == BLUE);
      CHECK(cell_style(rp, 1, 1).bg.v == BLUE);
      CHECK(cell_style(rp, 3, 0).bg.v == -1 && cell_style(rp, 3, 5).bg.v == BLUE);
      CHECK(line_width(rp.lines[0]) == 10);
    }
  }
  // Oversized radii are clamped proportionally (pill shape).
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:6ch; height:3lh; background:#0000ff;"
        " border-radius:999px\">x</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 3);
    if (rp.lines.size() >= 3) {
      CHECK(cell_style(rp, 0, 0).bg.v == -1 && cell_style(rp, 0, 5).bg.v == -1);
      CHECK(cell_style(rp, 0, 3).bg.v == BLUE);
      CHECK(cell_style(rp, 1, 0).bg.v == BLUE);
    }
  }
  // Outer box shadow shows through cells clipped away by a rounded corner.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:6ch; height:3lh; background:#0000ff;"
        " border-radius:32px; box-shadow:0 0 0 1px #ff0000\">x</div></body>", ps, 20);
    CHECK(rp.lines.size() >= 3);
    if (rp.lines.size() >= 3) {
      CHECK(cell_style(rp, 0, 0).bg.v == RED);
      CHECK(cell_style(rp, 0, 3).bg.v == BLUE);
    }
  }
}

void test_css_transforms() {
  constexpr double kPi = 3.14159265358979323846;
  constexpr double kHalfPi = kPi / 2.0;
  constexpr double kDeg = kPi / 180.0;
  // Parsing and computed storage of transform functions, individual
  // properties, and transform-origin.
  {
    const PageContent pc = parse_page("<!doctype html><div>x</div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    CHECK(el != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (el != nullptr) sheet.apply(*el, st);
      return st;
    };
    auto check_fn = [&](const std::string& value, TransformFunctionKind kind,
                        std::initializer_list<double> args) {
      const ComputedStyle st = styled("div { transform: " + value + "; }");
      CHECK(st.transform_functions.size() == 1);
      if (st.transform_functions.size() != 1) return;
      const TransformFunction& f = st.transform_functions[0];
      CHECK(f.kind == kind);
      CHECK(f.args.size() == args.size());
      size_t i = 0;
      for (double a : args) {
        if (i < f.args.size()) CHECK(std::fabs(f.args[i] - a) < 1e-6);
        ++i;
      }
    };

    check_fn("translate(10px, 20px)", TransformFunctionKind::Translate, {10.0, 20.0});
    check_fn("translate(25%, 50%)", TransformFunctionKind::Translate, {25.0, 50.0});
    check_fn("translateX(10px)", TransformFunctionKind::TranslateX, {10.0});
    check_fn("translateY(20%)", TransformFunctionKind::TranslateY, {20.0});
    check_fn("translateZ(5px)", TransformFunctionKind::TranslateZ, {5.0});
    check_fn("translate3d(10%, 20%, 0px)", TransformFunctionKind::Translate3d, {10.0, 20.0, 0.0});
    check_fn("scale(2)", TransformFunctionKind::Scale, {2.0, 2.0});
    check_fn("scale(50%, 2)", TransformFunctionKind::Scale, {0.5, 2.0});
    check_fn("scaleX(0.5)", TransformFunctionKind::ScaleX, {0.5});
    check_fn("scaleY(2)", TransformFunctionKind::ScaleY, {2.0});
    check_fn("scaleZ(3)", TransformFunctionKind::ScaleZ, {3.0});
    check_fn("scale3d(1, 2, 3)", TransformFunctionKind::Scale3d, {1.0, 2.0, 3.0});
    check_fn("rotate(90deg)", TransformFunctionKind::Rotate, {kHalfPi});
    check_fn("rotate(0)", TransformFunctionKind::Rotate, {0.0});
    check_fn("rotateX(0.25turn)", TransformFunctionKind::RotateX, {kHalfPi});
    check_fn("rotateY(100grad)", TransformFunctionKind::RotateY, {kHalfPi});
    check_fn("rotateZ(180deg)", TransformFunctionKind::RotateZ, {kPi});
    check_fn("rotate3d(1, 0, 0, 90deg)", TransformFunctionKind::Rotate3d, {1.0, 0.0, 0.0, kHalfPi});
    check_fn("skew(10deg, 20deg)", TransformFunctionKind::Skew, {10.0 * kDeg, 20.0 * kDeg});
    check_fn("skewX(10deg)", TransformFunctionKind::SkewX, {10.0 * kDeg});
    check_fn("skewY(20deg)", TransformFunctionKind::SkewY, {20.0 * kDeg});
    check_fn("matrix(1, 2, 3, 4, 5, 6)", TransformFunctionKind::Matrix, {1.0, 2.0, 3.0, 4.0, 5.0, 6.0});
    check_fn("matrix3d(1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 5, 6, 0, 1)",
             TransformFunctionKind::Matrix3d,
             {1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0, 1.0, 0.0, 5.0, 6.0, 0.0, 1.0});
    CHECK(styled("div { transform: none; }").transform_functions.empty());
    const ComputedStyle pct = styled("div { transform: translate(25%, 15px); }");
    CHECK(pct.transform_functions.size() == 1);
    if (pct.transform_functions.size() == 1) {
      const TransformFunction& f = pct.transform_functions[0];
      CHECK(f.percent.size() == 2 && f.percent[0] == 1 && f.percent[1] == 0);
    }
    const ComputedStyle list = styled("div { transform: translateX(10px) rotate(90deg) scale(2); }");
    CHECK(list.transform_functions.size() == 3);
    if (list.transform_functions.size() == 3) {
      CHECK(list.transform_functions[0].kind == TransformFunctionKind::TranslateX);
      CHECK(list.transform_functions[1].kind == TransformFunctionKind::Rotate);
      CHECK(list.transform_functions[2].kind == TransformFunctionKind::Scale);
    }
    // Malformed declarations keep the previous value.
    const ComputedStyle bad1 = styled("div { transform: translateX(10px); transform: rotate(10deg) bogus(1); }");
    CHECK(bad1.transform_functions.size() == 1 &&
          bad1.transform_functions[0].kind == TransformFunctionKind::TranslateX);
    const ComputedStyle bad2 = styled("div { transform: translateX(10px); transform: translate(10px,) scale(); }");
    CHECK(bad2.transform_functions.size() == 1 &&
          bad2.transform_functions[0].kind == TransformFunctionKind::TranslateX);
    const ComputedStyle bad3 = styled("div { transform: translateZ(10%); }");
    CHECK(bad3.transform_functions.empty());
    const ComputedStyle bad4 = styled("div { transform: scale(2, 3, 4); }");
    CHECK(bad4.transform_functions.empty());
    const ComputedStyle bad5 = styled("div { transform: matrix(1, 2, 3); }");
    CHECK(bad5.transform_functions.empty());
    const ComputedStyle bad6 = styled("div { transform: rotate(1); }");
    CHECK(bad6.transform_functions.empty());
    const ComputedStyle bad7 = styled("div { transform: skew(10deg, 20deg) , translateX(1px); }");
    CHECK(bad7.transform_functions.empty());
    const ComputedStyle bad8 = styled("div { transform: translate(10px, 20px, 30px); }");
    CHECK(bad8.transform_functions.empty());

    // Individual properties translate / rotate / scale.
    const ComputedStyle tr = styled("div { translate: 10px 20px; }");
    CHECK(tr.has_translate_prop && tr.translate_prop.kind == TransformFunctionKind::Translate3d);
    CHECK(tr.translate_prop.args.size() == 3 && tr.translate_prop.args[0] == 10.0 &&
          tr.translate_prop.args[1] == 20.0 && tr.translate_prop.args[2] == 0.0);
    const ComputedStyle trp = styled("div { translate: 25% 15%; }");
    CHECK(trp.has_translate_prop && trp.translate_prop.percent.size() == 3 &&
          trp.translate_prop.percent[0] == 1 && trp.translate_prop.percent[1] == 1 &&
          trp.translate_prop.percent[2] == 0);
    const ComputedStyle tr3 = styled("div { translate: 10px 20px 30px; }");
    CHECK(tr3.has_translate_prop && tr3.translate_prop.args.size() == 3 &&
          tr3.translate_prop.args[0] == 10.0 && tr3.translate_prop.args[1] == 20.0 &&
          tr3.translate_prop.args[2] == 30.0);
    CHECK(!styled("div { translate: none; }").has_translate_prop);
    const ComputedStyle bad_tr = styled("div { translate: 10px; translate: 10px, 20px; }");
    CHECK(bad_tr.has_translate_prop && bad_tr.translate_prop.args[0] == 10.0);
    const ComputedStyle bad_tr3 = styled("div { translate: 10px; translate: 10px 20px 30%; }");
    CHECK(bad_tr3.has_translate_prop && bad_tr3.translate_prop.args[0] == 10.0 &&
          bad_tr3.translate_prop.args[1] == 0.0);

    const ComputedStyle rot = styled("div { rotate: 45deg; }");
    CHECK(rot.has_rotate_prop && rot.rotate_prop.kind == TransformFunctionKind::Rotate &&
          rot.rotate_prop.args.size() == 1 && std::fabs(rot.rotate_prop.args[0] - 45.0 * kDeg) < 1e-6);
    const ComputedStyle rotx = styled("div { rotate: x 90deg; }");
    CHECK(rotx.has_rotate_prop && rotx.rotate_prop.kind == TransformFunctionKind::Rotate3d &&
          rotx.rotate_prop.args.size() == 4 && rotx.rotate_prop.args[0] == 1.0 &&
          rotx.rotate_prop.args[1] == 0.0 && rotx.rotate_prop.args[2] == 0.0 &&
          std::fabs(rotx.rotate_prop.args[3] - kHalfPi) < 1e-6);
    const ComputedStyle roty = styled("div { rotate: y 0.5turn; }");
    CHECK(roty.has_rotate_prop && roty.rotate_prop.kind == TransformFunctionKind::Rotate3d &&
          roty.rotate_prop.args[1] == 1.0 && std::fabs(roty.rotate_prop.args[3] - kPi) < 1e-6);
    const ComputedStyle rotz = styled("div { rotate: z 90deg; }");
    CHECK(rotz.has_rotate_prop && rotz.rotate_prop.kind == TransformFunctionKind::Rotate3d &&
          rotz.rotate_prop.args[2] == 1.0 && std::fabs(rotz.rotate_prop.args[3] - kHalfPi) < 1e-6);
    const ComputedStyle rotvec = styled("div { rotate: 1 1 0 90deg; }");
    CHECK(rotvec.has_rotate_prop && rotvec.rotate_prop.kind == TransformFunctionKind::Rotate3d &&
          rotvec.rotate_prop.args[0] == 1.0 && rotvec.rotate_prop.args[1] == 1.0 &&
          rotvec.rotate_prop.args[2] == 0.0 && std::fabs(rotvec.rotate_prop.args[3] - kHalfPi) < 1e-6);
    CHECK(!styled("div { rotate: none; }").has_rotate_prop);
    const ComputedStyle bad_rot = styled("div { rotate: 45deg; rotate: 90; }");
    CHECK(bad_rot.has_rotate_prop && bad_rot.rotate_prop.args.size() == 1 &&
          std::fabs(bad_rot.rotate_prop.args[0] - 45.0 * kDeg) < 1e-6);
    const ComputedStyle bad_rot2 = styled("div { rotate: 45deg; rotate: x; }");
    CHECK(bad_rot2.has_rotate_prop && bad_rot2.rotate_prop.args.size() == 1);

    const ComputedStyle sc = styled("div { scale: 2; }");
    CHECK(sc.has_scale_prop && sc.scale_prop.kind == TransformFunctionKind::Scale3d &&
          sc.scale_prop.args.size() == 3 && sc.scale_prop.args[0] == 2.0 &&
          sc.scale_prop.args[1] == 2.0 && sc.scale_prop.args[2] == 1.0);
    const ComputedStyle sc2 = styled("div { scale: 2 3; }");
    CHECK(sc2.has_scale_prop && sc2.scale_prop.args[0] == 2.0 && sc2.scale_prop.args[1] == 3.0 &&
          sc2.scale_prop.args[2] == 1.0);
    const ComputedStyle sc3 = styled("div { scale: 2 3 4; }");
    CHECK(sc3.has_scale_prop && sc3.scale_prop.args[0] == 2.0 && sc3.scale_prop.args[1] == 3.0 &&
          sc3.scale_prop.args[2] == 4.0);
    const ComputedStyle scp = styled("div { scale: 50%; }");
    CHECK(scp.has_scale_prop && scp.scale_prop.args[0] == 0.5 && scp.scale_prop.args[1] == 0.5);
    CHECK(!styled("div { scale: none; }").has_scale_prop);
    const ComputedStyle bad_sc = styled("div { scale: 2; scale: 2, 3; }");
    CHECK(bad_sc.has_scale_prop && bad_sc.scale_prop.args[0] == 2.0 && bad_sc.scale_prop.args[1] == 2.0);

    // transform-origin keywords, lengths, percentages and z offset.
    auto check_origin = [&](const std::string& value, double xv, bool xp, double yv, bool yp, double zv) {
      const ComputedStyle st = styled("div { transform-origin: " + value + "; }");
      CHECK(st.transform_origin.x.percent == xp && std::fabs(st.transform_origin.x.value - xv) < 1e-6);
      CHECK(st.transform_origin.y.percent == yp && std::fabs(st.transform_origin.y.value - yv) < 1e-6);
      CHECK(!st.transform_origin.z.percent && std::fabs(st.transform_origin.z.value - zv) < 1e-6);
    };
    check_origin("left top", 0.0, true, 0.0, true, 0.0);
    check_origin("right 25% 10px", 100.0, true, 25.0, true, 10.0);
    check_origin("10px 20px", 10.0, false, 20.0, false, 0.0);
    check_origin("bottom left", 0.0, true, 100.0, true, 0.0);
    check_origin("center", 50.0, true, 50.0, true, 0.0);
    check_origin("top center 5px", 50.0, true, 0.0, true, 5.0);
    const ComputedStyle bad_origin = styled("div { transform-origin: 10px 20px; transform-origin: left right; }");
    CHECK(!bad_origin.transform_origin.x.percent && bad_origin.transform_origin.x.value == 10.0 &&
          bad_origin.transform_origin.y.value == 20.0);
    const ComputedStyle bad_origin2 = styled("div { transform-origin: 10px 20px; transform-origin: 10px 20px 30%; }");
    CHECK(bad_origin2.transform_origin.x.value == 10.0 && bad_origin2.transform_origin.y.value == 20.0 &&
          bad_origin2.transform_origin.z.value == 0.0);

    // CSS-wide keywords and the all shorthand reset transform state.
    CHECK(styled("div { transform: translateX(10px); transform: initial; }").transform_functions.empty());
    CHECK(styled("div { transform: translateX(10px); transform: unset; }").transform_functions.empty());
    const ComputedStyle all_init = styled(
        "div { translate: 10px; rotate: 45deg; scale: 2; transform-origin: 10px 20px; all: initial; }");
    CHECK(!all_init.has_translate_prop && !all_init.has_rotate_prop && !all_init.has_scale_prop);
    CHECK(all_init.transform_origin.x.percent && all_init.transform_origin.x.value == 50.0);
    CHECK(all_init.transform_origin.y.percent && all_init.transform_origin.y.value == 50.0);
  }

  // Observable cell-grid rendering.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform: translate(2ch, 1lh)\">tr</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) EXPECT_STR(line_text(rp.lines[1]), "  tr");
  }
  {
    // 90 degree rotation of a balanced even box maps cells exactly.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform: rotate(90deg)\">ab<br>cd</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_text(rp.lines[0]), "ca");
      EXPECT_STR(line_text(rp.lines[1]), "db");
    }
  }
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform: rotate(180deg)\">ab</div></body>", ps, 40);
    CHECK(rp.lines.size() == 1);
    if (rp.lines.size() == 1) EXPECT_STR(line_text(rp.lines[0]), "ba");
  }
  {
    // Scale with explicit origin; default origin keeps the box centred.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform-origin: 0 0; transform: scale(2)\">ab</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_text(rp.lines[0]), "aabb");
      EXPECT_STR(line_text(rp.lines[1]), "aabb");
    }
  }
  {
    // Percentage translation resolves against the element border box.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"width:4ch; transform: translate(50%, 0)\">ab</div></body>", ps, 40);
    CHECK(rp.lines.size() == 1);
    if (rp.lines.size() == 1) EXPECT_STR(line_text(rp.lines[0]), "  ab");
  }
  {
    // Transform list order: translate(2ch) scale(2) differs from the reverse.
    PageState ps;
    const RenderedPage r1 = layout_css(
        "<!doctype html><body><div style=\"transform-origin:0 0; transform: translate(2ch) scale(2)\">ab</div></body>",
        ps, 40);
    CHECK(r1.lines.size() == 2);
    if (r1.lines.size() == 2) {
      EXPECT_STR(line_text(r1.lines[0]), "  aabb");
      EXPECT_STR(line_text(r1.lines[1]), "  aabb");
    }
    const RenderedPage r2 = layout_css(
        "<!doctype html><body><div style=\"transform-origin:0 0; transform: scale(2) translate(2ch)\">ab</div></body>",
        ps, 40);
    CHECK(r2.lines.size() == 2);
    if (r2.lines.size() == 2) {
      EXPECT_STR(line_text(r2.lines[0]), "    aabb");
      EXPECT_STR(line_text(r2.lines[1]), "    aabb");
    }
  }
  {
    // matrix() translation and shear.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"transform: matrix(1, 0, 0, 1, 16, 16)\">ab</div></body>", ps, 40);
    CHECK(rp.lines.size() == 2);
    if (rp.lines.size() == 2) {
      EXPECT_STR(line_text(rp.lines[0]), "");
      EXPECT_STR(line_text(rp.lines[1]), "  ab");
    }
    const RenderedPage shear = layout_css(
        "<!doctype html><body><div style=\"transform-origin:0 0; transform: matrix(1, 0, 1, 1, 0, 0)\">a<br>b</div></body>",
        ps, 40);
    CHECK(shear.lines.size() == 2);
    if (shear.lines.size() == 2) {
      EXPECT_STR(line_text(shear.lines[0]), "a");
      EXPECT_STR(line_text(shear.lines[1]), " b");
    }
  }
  {
    // Default transform-origin (centre) samples around the box centre; the
    // left margin leaves room for the negative x offset.
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body><div style=\"margin-left: 2ch; transform: scale(2)\">ab</div></body>", ps, 40);
    CHECK(!rp.lines.empty());
    if (!rp.lines.empty()) {
      EXPECT_STR(line_text(rp.lines[0]), " aabb");
      EXPECT_STR(line_text(rp.lines[1]), " aabb");
    }
    // Individual rotate/scale/translate properties render as well.
    const RenderedPage ind = layout_css(
        "<!doctype html><body><div style=\"transform-origin:0 0; translate: 2ch 0; scale: 2\">ab</div></body>",
        ps, 40);
    CHECK(ind.lines.size() == 2);
    if (ind.lines.size() == 2) {
      EXPECT_STR(line_text(ind.lines[0]), "  aabb");
    }
  }
}

void test_css_core_remaining_gaps() {
  auto find_id = [](const Node* root, std::string_view id) -> const Node* {
    auto rec = [&](auto&& self, const Node* n) -> const Node* {
      if (n == nullptr) return nullptr;
      if (n->is_element()) {
        const std::string* v = n->attr("id");
        if (v != nullptr && *v == id) return n;
      }
      for (const auto& c : n->children) {
        if (const Node* r = self(self, c.get())) return r;
      }
      return nullptr;
    };
    return rec(rec, root);
  };
  auto match_sel = [](const Node* n, const char* sel, const MatchState& st = MatchState{}) -> bool {
    if (n == nullptr) return false;
    SelectorList list;
    if (!detail::parse_selector_list(sel, false, false, list)) return false;
    return detail::matches_selector_list(list, *n, st);
  };

  // :blank, :target-within, :nth-col()/:nth-last-col() and the column combinator.
  {
    const PageContent pc = parse_page(
        "<!doctype html><body><input id=b1><input id=b2 value=x><textarea id=t1></textarea>"
        "<textarea id=t2>y</textarea><input id=cb type=checkbox><div id=outer><p id=tgt>x</p></div>"
        "<div id=other><p id=u>y</p></div>"
        "<table><colgroup><col id=c1><col id=c2 class=hi><col id=c3></colgroup>"
        "<tr><td id=a>a</td><td id=b>b</td><td id=d>d</td></tr>"
        "<tr><td id=c colspan=2>c</td><td id=e>e</td></tr></table></body>",
        "text/html");
    CHECK(match_sel(find_id(pc.doc.root.get(), "b1"), ":blank"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "b2"), ":blank"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "t1"), ":blank"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "t2"), ":blank"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "cb"), ":blank"));
    MatchState target;
    target.target_id = "tgt";
    CHECK(match_sel(find_id(pc.doc.root.get(), "outer"), ":target-within", target));
    CHECK(match_sel(find_id(pc.doc.root.get(), "tgt"), ":target-within", target));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "other"), ":target-within", target));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "u"), ":target-within", target));
    CHECK(match_sel(find_id(pc.doc.root.get(), "a"), "td:nth-col(1)"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "c"), "td:nth-col(2)"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "c"), "td:nth-col(3)"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "d"), "td:nth-col(3)"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "d"), "td:nth-last-col(1)"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "c"), "td:nth-last-col(1)"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "b"), "col.hi || td"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "c"), "col.hi || td"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "a"), "col.hi || td"));
    CHECK(match_sel(find_id(pc.doc.root.get(), "e"), "col#c3 || td"));
    CHECK(!match_sel(find_id(pc.doc.root.get(), "b"), "col#c3 || td"));
    SelectorList colsel;
    CHECK(detail::parse_selector_list("col.hi || td", false, false, colsel));
    CHECK(colsel.selectors.size() == 1 && detail::specificity_of(colsel.selectors[0]) == ((1u << 10) | 2u));
    SelectorList shadow;
    CHECK(detail::parse_selector_list(":is(.x, :host, :host-context(.a), :has-slotted), :state(open), :active-view-transition",
                                     false, false, shadow));
    CHECK(detail::parse_selector_list("::part(foo), ::slotted(span)", false, false, shadow));
    const PageContent px = parse_page("<!doctype html><body><p id=x class=x>x</p></body>", "text/html");
    CHECK(match_sel(find_id(px.doc.root.get(), "x"), ":is(.x, :host)"));
    CHECK(!match_sel(find_id(px.doc.root.get(), "x"), ":host"));
    CHECK(!match_sel(find_id(px.doc.root.get(), "x"), ":host-context(.x)"));
    CHECK(!match_sel(find_id(px.doc.root.get(), "x"), ":has-slotted"));
  }

  auto p_fg = [](const std::string& css, int rows = 24) -> int {
    PageState ps;
    const RenderedPage r = layout_css("<!doctype html><head><style>" + css +
                                         "</style></head><body><p>x</p></body>",
                                     ps, 80, rows);
    const PageRun* run = find_run(r, "x");
    return run != nullptr ? run->style.fg.v : -99;
  };

  // @scope proximity ordering (after specificity, before source order).
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>@scope (.inner) { p { color: #0000ff } } @scope (.outer) { p { color: #ff0000 } }"
        "</style></head><body><div class=outer><div class=inner><p>x</p></div></div></body>",
        ps, 80);
    const PageRun* run = find_run(r, "x");
    CHECK(run && run->style.fg.v == xterm_rgb(0, 0, 255));
  }
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>@scope (.outer) { p { color: #0000ff } } p { color: #ff0000 }"
        "</style></head><body><div class=outer><p>x</p></div><p>x</p></body>",
        ps, 80);
    const PageRun* run = find_run(r, "x");
    CHECK(run && run->style.fg.v == xterm_rgb(0, 0, 255));
  }
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>@scope (.outer) { p { color: #0000ff } } #i { color: #ff0000 }"
        "</style></head><body><div class=outer><p id=i>x</p></div></body>",
        ps, 80);
    const PageRun* run = find_run(r, "x");
    CHECK(run && run->style.fg.v == xterm_rgb(255, 0, 0));
  }

  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>@scope (.outer) { @scope (.inner) { p { color: #0000ff } } }"
        "</style></head><body><div class=outer><div class=inner><p>in</p></div></div>"
        "<div class=inner><p>out</p></div></body>",
        ps, 80);
    const PageRun* in = find_run(r, "in");
    const PageRun* out = find_run(r, "out");
    CHECK(in && in->style.fg.v == xterm_rgb(0, 0, 255));
    CHECK(out && out->style.fg.v == -1);
    const RenderedPage lim = layout_css(
        "<!doctype html><head><style>@scope (.outer) to (.limit) { @scope (.inner) { p { color: #0000ff } } }"
        "</style></head><body><div class=outer><div class=inner><p>in</p></div>"
        "<div class=limit><div class=inner><p>out</p></div></div></div></body>",
        ps, 80);
    const PageRun* lin = find_run(lim, "in");
    const PageRun* lout = find_run(lim, "out");
    CHECK(lin && lin->style.fg.v == xterm_rgb(0, 0, 255));
    CHECK(lout && lout->style.fg.v == -1);
  }

  // @starting-style rules do not apply in the static rest state.
  CHECK(p_fg("@starting-style { p { color: #ff0000 } }") == -1);
  CHECK(p_fg("@starting-style { @media screen { p { color: #ff0000 } } } p { color: #0000ff }") == xterm_rgb(0, 0, 255));

  // revert-layer across layers, importance, shorthands and unlayered rules.
  CHECK(p_fg("@layer a { p { color: #00ff00 } } @layer b { p { color: #ff0000; color: revert-layer } }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("@layer a { p { color: #ff0000 } } p { color: #00ff00 } p { color: revert-layer }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("@layer a { p { color: #00ff00 !important } } @layer b { p { color: #ff0000 !important; color: revert-layer !important } }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("p { color: #00ff00 } p { color: #ff0000 !important; color: revert-layer !important }") == -1);
  CHECK(p_fg("@layer a, b; @layer a { p { color: revert-layer !important } } @layer b { p { color: #0000ff !important } }") == -1);
  CHECK(p_fg("@layer z { p { color: #00ff00 } } @layer a { p { color: revert-layer !important } } p { color: #0000ff }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("@layer a { p { color: #00ff00 } } @layer b { p { color: #ff0000; all: revert-layer } }") == xterm_rgb(0, 255, 0));
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>@layer a { div { margin-left: 4ch } } @layer b { div { margin: 8ch; margin: revert-layer } }"
        "</style></head><body><div>x</div></body>",
        ps, 40);
    CHECK(!r.lines.empty());
    if (!r.lines.empty()) EXPECT_STR(trimmed(line_text(r.lines[0])), "x");
    if (!r.lines.empty()) CHECK(line_text(r.lines[0]).find('x') == 4);
  }

  // root-relative units and real rem base from the root font-size.
  CHECK(detail::eval_length_px("1rem", 16.0, 0.0, 640, 384, 20.0).value_or(-1) == 20.0);
  CHECK(detail::eval_length_px("1rlh", 16.0, 0.0, 640, 384, 20.0).value_or(-1) == 20.0);
  CHECK(detail::eval_length_px("1ric", 16.0, 0.0, 640, 384, 20.0).value_or(-1) == 20.0);
  CHECK(std::fabs(detail::eval_length_px("1rcap", 16.0, 0.0, 640, 384, 20.0).value_or(-1) - 14.0) < 1e-6);
  CHECK(std::fabs(detail::eval_length_px("1cap", 20.0, 0.0, 640, 384, 16.0).value_or(-1) - 14.0) < 1e-6);
  CHECK(detail::eval_length_px("1ic", 20.0, 0.0, 640, 384, 16.0).value_or(-1) == 20.0);
  {
    const PageContent pc = parse_page("<!doctype html><html><body><div id=x>x</div></body></html>", "text/html");
    StyleSheet sheet;
    sheet.add_css(":root { font-size: 24px; } div { width: 2rem; }");
    const Node* html = find_any(pc.doc.root.get(), "html");
    const Node* body = find_any(pc.doc.root.get(), "body");
    const Node* div = find_any(pc.doc.root.get(), "div");
    ComputedStyle parent = root_style();
    MatchState state;
    for (const Node* el : {html, body, div}) {
      CHECK(el != nullptr);
      ComputedStyle st = ua_style(*el, parent);
      apply_presentational_hints(*el, st, 80, 24);
      CascadeContext ctx;
      ctx.parent = &parent;
      ctx.state = &state;
      sheet.apply_cascade(*el, st, ctx);
      parent = st;
    }
    CHECK(parent.width == 6);
  }

  // Math functions progress() and typed attr() inside custom properties.
  CHECK(detail::eval_length_px("calc(progress(5, 0, 10) * 100px)", 16.0, 0.0, 640, 384).value_or(-1) == 50.0);
  CHECK(detail::eval_length_px("calc(progress(no-clamp 15, 0, 10) * 100px)", 16.0, 0.0, 640, 384).value_or(-1) == 150.0);
  CHECK(detail::eval_length_px("calc(progress(15, 0, 10) * 100px)", 16.0, 0.0, 640, 384).value_or(-1) == 100.0);
  {
    PageState ps;
    const RenderedPage r = layout_css(
        "<!doctype html><head><style>p { --c: attr(data-c type(<color>), #ff0000); color: var(--c) }</style></head>"
        "<body><p data-c=\"#0000ff\">x</p><p>y</p></body>",
        ps, 40);
    const PageRun* x = find_run(r, "x");
    const PageRun* y = find_run(r, "y");
    CHECK(x && x->style.fg.v == xterm_rgb(0, 0, 255));
    CHECK(y && y->style.fg.v == xterm_rgb(255, 0, 0));
  }

  // env() values and if() conditional values.
  {
    detail::PropEnv env;
    env.viewport_w_px = 800;
    env.viewport_h_px = 480;
    std::string out;
    CHECK(detail::substitute_attr_env("env(viewport-segment-width 0 0)", env, out, true) && out == "800px");
    CHECK(detail::substitute_attr_env("env(viewport-segment-height 0 0)", env, out, true) && out == "480px");
    CHECK(detail::substitute_attr_env("env(viewport-segment-left 0 0)", env, out, true) && out == "0");
    CHECK(detail::substitute_attr_env("env(safe-area-inset-left)", env, out, true) && out == "0");
    CHECK(detail::substitute_attr_env("env(safe-area-inset-left, 10px)", env, out, true) && out == "0");
    CHECK(detail::substitute_attr_env("env(safe-area-inset-left, red)", env, out, true) && out == "red");
    CHECK(detail::substitute_attr_env("env(viewport-segment-width 1 0, 100px)", env, out, true) && out == "100px");
  }
  CHECK(p_fg("p { color: if(media(min-width: 1px): #0000ff; else: #ff0000) }") == xterm_rgb(0, 0, 255));
  CHECK(p_fg("p { color: if(media(max-width: 1px): #0000ff; else: #ff0000) }") == xterm_rgb(255, 0, 0));
  CHECK(p_fg("p { color: if(supports(display: grid): #00ff00; else: #ff0000) }") == xterm_rgb(0, 255, 0));
  CHECK(p_fg("p { --x: red; color: if(style(--x: red): #0000ff; else: #ff0000) }") == xterm_rgb(0, 0, 255));

  // color-mix() spaces, hue methods, alpha premultiplication, relative channel math.
  {
    double r = 0, g = 0, b = 0, a = 1;
    CHECK(detail::parse_color_rgb("color-mix(in hsl, hsl(0 100% 50%), hsl(120 100% 50%))", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g - 255) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in hsl longer hue, hsl(0 100% 50%), hsl(120 100% 50%))", r, g, b, a));
    CHECK(std::fabs(r) < 1 && std::fabs(g) < 1 && std::fabs(b - 255) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in hsl, red, red)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("color-mix(red, red)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in srgb, red 60%, blue 60%)", r, g, b, a));
    CHECK(std::fabs(a - 1.0) < 1e-6 && std::fabs(r - 127.5) < 1 && std::fabs(b - 127.5) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in oklab, white, white)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g - 255) < 1 && std::fabs(b - 255) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in lab, red, red)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in srgb, red 20%, blue 20%)", r, g, b, a));
    CHECK(std::fabs(a - 0.4) < 1e-6 && std::fabs(r - 127.5) < 1 && std::fabs(b - 127.5) < 1);
    CHECK(detail::parse_color_rgb("color-mix(in display-p3, white, white)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2 && std::fabs(g - 255) < 2 && std::fabs(b - 255) < 2);
    CHECK(detail::parse_color_rgb("rgb(from rgb(10 20 30) calc(r + 5) calc(g * 2) b)", r, g, b, a));
    CHECK(std::fabs(r - 15) < 1e-6 && std::fabs(g - 40) < 1e-6 && std::fabs(b - 30) < 1e-6);
    CHECK(detail::parse_color_rgb("rgb(from red calc(r - 100) calc(g + 50) b / calc(alpha / 2))", r, g, b, a));
    CHECK(std::fabs(r - 155) < 1e-6 && std::fabs(g - 50) < 1e-6 && std::fabs(b) < 1e-6 && std::fabs(a - 0.5) < 1e-6);
    CHECK(detail::parse_color_rgb("hsl(from red calc(h + 120) s l)", r, g, b, a));
    CHECK(std::fabs(r) < 1 && std::fabs(g - 255) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("hsl(from red 120deg s l)", r, g, b, a));
    CHECK(std::fabs(r) < 1 && std::fabs(g - 255) < 1 && std::fabs(b) < 1);
    CHECK(detail::parse_color_rgb("hwb(from red h w b)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1 && std::fabs(g) < 1 && std::fabs(b) < 1);
    btui::term::Color c;
    CHECK(parse_css_color("light-dark(#00ff00, #ff0000)", c) && c.v == xterm_rgb(0, 255, 0));
  }
  {
    const PageContent pc = parse_page("<!doctype html><body><p>x</p></body>", "text/html");
    const Node* p = find_any(pc.doc.root.get(), "p");
    StyleSheet sheet;
    sheet.add_css("p { color: light-dark(#00ff00, #ff0000) }");
    ComputedStyle parent = ua_style(*pc.doc.root.get(), root_style());
    ComputedStyle st = ua_style(*p, parent);
    CascadeContext ctx;
    ctx.parent = &parent;
    ctx.prefers_dark = true;
    sheet.apply_cascade(*p, st, ctx);
    CHECK(st.fg.v == xterm_rgb(255, 0, 0));
  }

  // image-set() picks the first URL candidate in image, mask and list properties.
  {
    bool is_none = false;
    std::string url;
    CHECK(detail::parse_css_url_or_none("image-set(url('a.png') 1x, url('b.png') 2x)", is_none, url) && url == "a.png");
    CHECK(detail::parse_css_url_or_none("image-set(\"a.png\" 1x, \"b.png\" 2x)", is_none, url) && url == "a.png");
    const std::string png = base64_str(kPng4x2B64);
    std::map<std::string, ImageResource> images;
    images.emplace("http://e/a.png", make_resource(png));
    PageState ps;
    const PageContent pc = parse_page(
        "<!doctype html><body><div style=\"width:8ch;height:4lh; background-image:image-set(url(a.png) 1x, url(b.png) 2x)\"></div></body>",
        "text/html");
    const RenderedPage rp = layout_document(pc.doc, ps, "http://e/", 20, &images, ImageCellPixels{1, 2});
    bool art = false;
    for (const PageLine& l : rp.lines)
      for (const PageRun& run : l.runs) art = art || run.style.fg.v != -1 || run.style.bg.v != -1;
    CHECK(art);
  }

  // @property validation and syntax checking.
  {
    StyleSheet sheet;
    sheet.add_css(
        "@property --good { syntax: '<length>+'; inherits: false; initial-value: 1px 2px; }"
        "@property --badsyntax { syntax: '<bogus>'; inherits: true; initial-value: red; }"
        "@property --badinit { syntax: '<color>'; inherits: true; initial-value: 4px; }"
        "@property --missinginit { syntax: '<color>'; inherits: true; }"
        "@property --badinherit { syntax: '<color>'; inherits: maybe; initial-value: red; }"
        "@property --universal { syntax: '*'; inherits: true; }"
        "@property bad-name { syntax: '<color>'; inherits: true; initial-value: red; }");
    const auto& regs = sheet.property_registrations();
    CHECK(regs.count("--good") == 1);
    CHECK(regs.count("--badsyntax") == 0);
    CHECK(regs.count("--badinit") == 0);
    CHECK(regs.count("--missinginit") == 0);
    CHECK(regs.count("--badinherit") == 0);
    CHECK(regs.count("--universal") == 1);
    CHECK(regs.count("bad-name") == 0);
    CHECK(detail::property_value_accepts_syntax("<length>+", "1px 2px"));
    CHECK(!detail::property_value_accepts_syntax("<length>+", "1px red"));
    CHECK(detail::property_value_accepts_syntax("<color>#", "red, blue"));
    CHECK(!detail::property_value_accepts_syntax("<color>#", "red blue"));
    CHECK(detail::property_value_accepts_syntax("<length> | auto", "auto"));
    CHECK(!detail::property_value_accepts_syntax("<bogus>", "1px"));
    CHECK(!detail::property_value_accepts_syntax("<number>", "50%"));
    CHECK(detail::property_value_accepts_syntax("<alpha-value>", "50%"));
    CHECK(!detail::property_value_accepts_syntax("<integer>", "1.5"));
    CHECK(detail::property_value_accepts_syntax("<length-percentage>", "calc(50% + 1px)"));
    CHECK(!detail::property_value_accepts_syntax("<length>", "calc(50% + 1px)"));
  }

  // Media query context fields drive each feature instead of fixed answers.
  {
    MediaContext m;
    CHECK(media_query_matches("(color-gamut: srgb)", m));
    CHECK(!media_query_matches("(color-gamut: p3)", m));
    m.color_gamut = "p3";
    CHECK(media_query_matches("(color-gamut: p3)", m));
    CHECK(media_query_matches("(color-gamut: srgb)", m));
    m.video_color_gamut = "rec2020";
    CHECK(media_query_matches("(video-color-gamut: p3)", m));
    m.pointer_fine = false;
    m.pointer_coarse = true;
    m.any_pointer_coarse = true;
    CHECK(media_query_matches("(pointer: coarse)", m));
    CHECK(!media_query_matches("(pointer: fine)", m));
    CHECK(media_query_matches("(any-pointer: coarse)", m));
    m.hover_hover = false;
    m.hover_none = true;
    CHECK(media_query_matches("(hover: none)", m));
    CHECK(!media_query_matches("(hover: hover)", m));
    m.prefers_reduced_data = true;
    CHECK(media_query_matches("(prefers-reduced-data: reduce)", m));
    CHECK(!media_query_matches("(prefers-reduced-data: no-preference)", m));
    m.prefers_reduced_transparency = true;
    CHECK(media_query_matches("(prefers-reduced-transparency: reduce)", m));
    m.forced_colors = true;
    CHECK(media_query_matches("(forced-colors: active)", m));
    m.inverted_colors = true;
    CHECK(media_query_matches("(inverted-colors: inverted)", m));
    m.scripting_enabled = false;
    CHECK(media_query_matches("(scripting: none)", m));
    CHECK(!media_query_matches("(scripting: enabled)", m));
    m.update = "slow";
    CHECK(media_query_matches("(update: slow)", m));
    m.display_mode = "standalone";
    CHECK(media_query_matches("(display-mode: standalone)", m));
    m.overflow_block = "paged";
    m.overflow_inline = "none";
    CHECK(media_query_matches("(overflow-block: paged)", m));
    CHECK(media_query_matches("(overflow-inline: none)", m));
    CHECK(!media_query_matches("(overflow-inline: scroll)", m));
    m.scan = "interlace";
    CHECK(media_query_matches("(scan: interlace)", m));
    m.light_level = "dim";
    CHECK(media_query_matches("(light-level: dim)", m));
    m.dynamic_range = "high";
    CHECK(media_query_matches("(dynamic-range: high)", m));
    m.update = "none";
    CHECK(!media_query_matches("(update)", m));
    m.grid = false;
    CHECK(media_query_matches("(grid: 0)", m));
    CHECK(!media_query_matches("(grid)", m));
  }
}

void test_css_values_atrules_selectors() {
  // ---------------------------------------------------------- :local-link
  {
    auto find_id_in = [](const Node* n, std::string_view id, auto&& self) -> const Node* {
      if (n == nullptr) return nullptr;
      if (n->is_element()) {
        const std::string* v = n->attr("id");
        if (v != nullptr && *v == id) return n;
      }
      for (const auto& ch : n->children) {
        if (const Node* f = self(ch.get(), id, self)) return f;
      }
      return nullptr;
    };
    auto match_url = [&](const char* selector, const Node* el, const std::string& doc_url) {
      SelectorList list;
      if (!detail::parse_selector_list(selector, false, false, list)) return false;
      MatchState state;
      state.document_url = doc_url;
      return detail::matches_selector_list(list, *el, state);
    };
    const PageContent pc = parse_page(
        "<!doctype html><body>"
        "<a id=here href=\"#section\">here</a>"
        "<a id=query href=\"http://user:pw@example.com/2011/03/?x=1#frag\">query</a>"
        "<a id=clean href=\"http://example.com/2011/03/?x=1#frag\">clean</a>"
        "<a id=other href=\"http://example.com/2011/03/21\">other</a>"
        "<a id=cross href=\"https://example.com/2011/03/\">cross</a>"
        "<a id=home href=\"/\">home</a>"
        "<a id=blank href=\"about:blank#frag\">blank</a>"
        "<div id=notlink href=\"#section\"></div>"
        "<a id=nohref>nohref</a></body>",
        "text/html");
    const Node* here = find_id_in(pc.doc.root.get(), "here", find_id_in);
    const Node* query = find_id_in(pc.doc.root.get(), "query", find_id_in);
    const Node* clean = find_id_in(pc.doc.root.get(), "clean", find_id_in);
    const Node* other = find_id_in(pc.doc.root.get(), "other", find_id_in);
    const Node* cross = find_id_in(pc.doc.root.get(), "cross", find_id_in);
    const Node* home = find_id_in(pc.doc.root.get(), "home", find_id_in);
    const Node* blank = find_id_in(pc.doc.root.get(), "blank", find_id_in);
    const Node* notlink = find_id_in(pc.doc.root.get(), "notlink", find_id_in);
    const Node* nohref = find_id_in(pc.doc.root.get(), "nohref", find_id_in);
    CHECK(here && query && clean && other && cross && home && blank && notlink && nohref);
    if (here && query && clean && other && cross && home && blank && notlink && nohref) {
      const std::string doc = "http://example.com/page";
      CHECK(match_url(":local-link", here, doc));
      CHECK(!match_url(":local-link", other, doc));
      CHECK(!match_url(":local-link", cross, doc));
      CHECK(!match_url(":local-link", notlink, doc));
      CHECK(!match_url(":local-link", nohref, doc));
      // Fragments are ignored; queries are significant for the non-functional form.
      CHECK(match_url(":local-link", here, "http://example.com/page#frag"));
      CHECK(!match_url(":local-link", query, doc));
      CHECK(!match_url(":local-link", query, "http://EXAMPLE.com:80/2011/03/?x=1"));
      CHECK(match_url(":local-link", clean, "http://EXAMPLE.com:80/2011/03/?x=1"));
      // Functional :local-link(n) compares origin + first n path segments.
      const std::string deep = "http://example.com/2011/03/page";
      CHECK(match_url(":local-link(0)", other, deep));
      CHECK(match_url(":local-link(1)", other, deep));
      CHECK(match_url(":local-link(2)", other, deep));
      CHECK(!match_url(":local-link(3)", other, deep));
      CHECK(!match_url(":local-link(4)", other, deep));
      CHECK(match_url(":local-link(0)", home, deep));
      CHECK(!match_url(":local-link(1)", home, deep));
      CHECK(!match_url(":local-link(2)", cross, deep));
      CHECK(match_url(":local-link(2)", query, "http://example.com/2011/03/page"));
      CHECK(match_url(":local-link", blank, "about:blank"));
      CHECK(!match_url(":local-link(0)", blank, "about:blank"));
      CHECK(!match_url(":local-link", here, ""));
      // Duplicate shots of links to the same page.
      SelectorList l1, l2;
      CHECK(detail::parse_selector_list(":local-link", false, false, l1));
      CHECK(detail::parse_selector_list(":local-link(0)", false, false, l2));
      CHECK(detail::specificity_of(l1.selectors[0]) == detail::specificity_of(l2.selectors[0]));
      SelectorList invalid;
      CHECK(!detail::parse_selector_list(":local-link(-1)", false, false, invalid));
      CHECK(!detail::parse_selector_list(":local-link(abc)", false, false, invalid));
      CHECK(!detail::parse_selector_list(":local-link(1 2)", false, false, invalid));
    }
  }

  // ----------------------------------------------- @supports font-* queries
  {
    auto p_style = [](const std::string& css) {
      const PageContent pc = parse_page("<!doctype html><body><p>x</p></body>", "text/html");
      const Node* p = find_first(pc.doc.root.get(), "p");
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (p != nullptr) sheet.apply(*p, st);
      return st;
    };
    {
      const ComputedStyle st = p_style(
          "@supports (font-tech(color-COLRv0)) { p { color: #ff0000; } }"
          "@supports not (font-tech(color-COLRv0)) { p { color: #0000ff; } }");
      CHECK(st.fg.v == xterm_rgb(0, 0, 255));
    }
    {
      const ComputedStyle st = p_style(
          "@supports (font-format(woff2)) { p { color: #ff0000; } }"
          "@supports not (font-format(woff2)) { p { text-decoration: underline; } }");
      CHECK(st.fg.v == -1 && st.underline);
    }
    {
      // Bare function forms and mixed boolean conditions in both spellings.
      const ComputedStyle st = p_style(
          "@supports font-format(woff2) and (display: grid) { p { color: #ff0000; } }"
          "@supports not font-tech(features-opentype) { p { font-style: italic; } }"
          "@supports (FONT-FORMAT(WOFF2)) { p { font-weight: bold; } }");
      CHECK(st.fg.v == -1 && st.italic && !st.bold);
    }
    {
      const ComputedStyle st = p_style(
          "@supports not (font-tech(variations) or font-format(opentype)) { p { color: #00ff00; } }");
      CHECK(st.fg.v == xterm_rgb(0, 255, 0));
    }
    {
      // Malformed query forms are not accepted as supported.
      const ComputedStyle st = p_style(
          "@supports font-format() { p { color: #ff0000; } }"
          "@supports font-tech(bogus) { p { color: #00ff00; } }");
      CHECK(st.fg.v == -1);
    }
  }

  // -------------------------------------------- descriptor at-rule storage
  {
    StyleSheet sheet;
    const MediaContext media;
    sheet.add_css(
        "@font-face { font-family: Demo; src: url(fonts/demo.woff2) format('woff2'); "
        "font-weight: 400; font-weight: bold; }"
        "@page :first, wide:left { margin: 1cm; size: A4 portrait; }"
        "@page { margin: 2cm; }"
        "@page :bogus { margin: 9cm; }"
        "@font-feature-values \"Fancy Font\", Other { "
        "  @styleset { nice: 1 2; more: 3; } @swash { swishy: 1; } @bogus { x: 1; } "
        "}"
        "@font-palette-values --brand { font-family: Fancy; base-palette: 1; "
        "override-colors: 0 #ff0000; }"
        "@font-palette-values --brand { font-family: Fancy; override-colors: 1 #00ff00; }"
        "@position-try --slide { top: 10px; bottom: auto; }"
        "@position-try --slide { top: 20px; }"
        "@position-try not-dashed { top: 0px; }"
        "@view-transition { navigation: auto; }"
        "@view-transition { types: slide; }"
        "@media print { @page { margin: 9cm; } }"
        "@media screen { @page :left { margin: 3cm; } }",
        media, "https://example.com/css/base.css");
    CHECK(sheet.font_face_rules().size() == 1);
    if (!sheet.font_face_rules().empty()) {
      const FontFaceRule& ff = sheet.font_face_rules()[0];
      CHECK(ff.descriptors.size() == 3);
      bool family = false, src = false, weight = false;
      for (const AtRuleDescriptor& d : ff.descriptors) {
        if (d.name == "font-family" && d.value == "Demo") family = true;
        if (d.name == "src" && d.value.find("https://example.com/css/fonts/demo.woff2") != std::string::npos) src = true;
        if (d.name == "font-weight" && d.value == "bold") weight = true;
      }
      CHECK(family && src && weight);
    }
    // Two page selectors from the comma list, default @page, and screen-nested
    // :left; :bogus and print-nested rules are skipped.
    CHECK(sheet.page_rules().size() == 4);
    if (sheet.page_rules().size() == 4) {
      CHECK(sheet.page_rules()[0].selector == ":first");
      CHECK(sheet.page_rules()[1].selector == "wide:left");
      CHECK(sheet.page_rules()[2].selector.empty());
      CHECK(sheet.page_rules()[3].selector == ":left");
      CHECK(sheet.page_rules()[0].descriptors.size() == 2);
      CHECK(sheet.page_rules()[0].descriptors[0].name == "margin");
      CHECK(sheet.page_rules()[0].descriptors[0].value == "1cm");
      CHECK(sheet.page_rules()[2].descriptors[0].value == "2cm");
      CHECK(sheet.page_rules()[3].descriptors[0].value == "3cm");
    }
    CHECK(sheet.font_feature_values_rules().size() == 2);
    if (sheet.font_feature_values_rules().size() == 2) {
      CHECK(sheet.font_feature_values_rules()[0].family == "\"Fancy Font\"");
      CHECK(sheet.font_feature_values_rules()[1].family == "Other");
      const FontFeatureValuesRule* fancy = sheet.find_font_feature_values("\"Fancy Font\"");
      CHECK(fancy != nullptr);
      if (fancy != nullptr) {
        CHECK(fancy->blocks.size() == 2);
        CHECK(fancy->blocks.count("styleset") == 1 && fancy->blocks.count("swash") == 1);
        if (fancy->blocks.count("styleset") == 1) {
          CHECK(fancy->blocks.at("styleset").size() == 2);
          CHECK(fancy->blocks.at("styleset")[0].name == "nice");
          CHECK(fancy->blocks.at("styleset")[0].value == "1 2");
        }
      }
    }
    CHECK(sheet.font_palette_values_rules().size() == 1);
    const FontPaletteValuesRule* pal = sheet.find_font_palette_values("--brand");
    CHECK(pal != nullptr);
    if (pal != nullptr) {
      CHECK(pal->descriptors.size() == 2);
      CHECK(pal->descriptors[1].name == "override-colors");
      CHECK(pal->descriptors[1].value == "1 #00ff00");
    }
    CHECK(sheet.position_try_rules().size() == 1);
    const PositionTryRule* pt = sheet.find_position_try("--slide");
    CHECK(pt != nullptr);
    if (pt != nullptr) {
      CHECK(pt->descriptors.size() == 1);
      CHECK(pt->descriptors[0].value == "20px");
    }
    CHECK(sheet.view_transition_rules().size() == 1);
    if (!sheet.view_transition_rules().empty()) {
      CHECK(sheet.view_transition_rules()[0].descriptors.size() == 1);
      CHECK(sheet.view_transition_rules()[0].descriptors[0].name == "types");
    }
  }

  // ------------------------------------- color() spaces and relative colors
  {
    auto col = [](const std::string& css, double& r, double& g, double& b, double& a) {
      return detail::parse_color_rgb(css, r, g, b, a);
    };
    double r = 0, g = 0, b = 0, a = 1;
    CHECK(col("color(srgb 50% 0% 0%)", r, g, b, a));
    CHECK(std::fabs(r - 127.5) < 0.5 && g == 0 && b == 0 && a == 1);
    CHECK(col("color(srgb-linear 0.5 0.5 0.5)", r, g, b, a));
    CHECK(std::fabs(r - 188.0) < 1.0 && std::fabs(g - r) < 0.01 && std::fabs(b - r) < 0.01);
    CHECK(col("color(display-p3 1 1 1)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 0.5 && std::fabs(g - 255) < 0.5 && std::fabs(b - 255) < 0.5);
    CHECK(col("color(a98-rgb 1 1 1)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.0 && std::fabs(g - 255) < 1.0 && std::fabs(b - 255) < 1.0);
    CHECK(col("color(prophoto-rgb 1 1 1)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.0 && std::fabs(g - 255) < 2.0 && std::fabs(b - 255) < 2.0);
    CHECK(col("color(rec2020 1 1 1)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.0 && std::fabs(g - 255) < 1.0 && std::fabs(b - 255) < 1.0);
    // D65/D50 white points convert to sRGB white.
    CHECK(col("color(xyz-d65 0.95047 1.0 1.08883)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.5 && std::fabs(g - 255) < 1.5 && std::fabs(b - 255) < 1.5);
    CHECK(col("color(xyz-d50 0.96422 1.0 0.82521)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.0 && std::fabs(g - 255) < 2.0 && std::fabs(b - 255) < 2.0);
    CHECK(col("color(xyz 0.95047 1.0 1.08883)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.5 && std::fabs(g - 255) < 1.5 && std::fabs(b - 255) < 1.5);
    // Non-sRGB primaries are valid and map to plausible terminal colours.
    CHECK(col("color(a98-rgb 1 0 0)", r, g, b, a));
    CHECK(r > 200 && g < 80 && b < 80);
    CHECK(col("color(prophoto-rgb 0 1 0)", r, g, b, a));
    CHECK(g > 180 && r < 120 && b < 120);
    CHECK(col("color(rec2020 0 0 1)", r, g, b, a));
    CHECK(b > 200 && r < 80 && g < 120);
    CHECK(col("color(display-p3 0.5 0.5 0.5)", r, g, b, a));
    CHECK(std::fabs(r - g) < 0.05 && std::fabs(g - b) < 0.05 && std::fabs(r - 127.5) < 1.5);
    // Invalid spaces, channels and arity are rejected.
    CHECK(!col("color(bogus 1 0 0)", r, g, b, a));
    CHECK(!col("color(hsl 1 0 0)", r, g, b, a));
    CHECK(!col("color(srgb 1 0)", r, g, b, a));
    CHECK(!col("color(srgb 1 0 0 0 0)", r, g, b, a));
    CHECK(col("color(srgb none 0 0)", r, g, b, a));
    CHECK(r == 0 && g == 0 && b == 0);

    // Relative color() channel keywords.
    CHECK(col("color(from red srgb r g b)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 0.5 && g < 0.5 && b < 0.5);
    CHECK(col("color(from red srgb b g r)", r, g, b, a));
    CHECK(r < 0.5 && g < 0.5 && std::fabs(b - 255) < 0.5);
    CHECK(col("color(from rgb(255 0 0) srgb calc(r - 0.5) g b)", r, g, b, a));
    CHECK(std::fabs(r - 127.5) < 1.0 && g < 0.5 && b < 0.5);
    CHECK(col("color(from red srgb r g b / 0.5)", r, g, b, a));
    CHECK(std::fabs(a - 0.5) < 1e-6);
    CHECK(col("color(from red xyz x y z)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.0 && g < 2.0 && b < 2.0);
    CHECK(!col("color(from red hsl h s l)", r, g, b, a));
    CHECK(!col("color(from red srgb r g bogus)", r, g, b, a));

    // Relative lab/lch/oklab/oklch channel keywords.
    CHECK(col("lab(from red l a b)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.5 && g < 2.5 && b < 2.5);
    CHECK(col("lch(from red l c h)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.5 && g < 2.5 && b < 2.5);
    CHECK(col("oklab(from #00ff00 l a b)", r, g, b, a));
    CHECK(r < 2.5 && std::fabs(g - 255) < 2.5 && b < 2.5);
    CHECK(col("oklch(from #0000ff l c h)", r, g, b, a));
    CHECK(r < 2.5 && g < 2.5 && std::fabs(b - 255) < 2.5);
    CHECK(col("oklch(from red l c calc(h + 180))", r, g, b, a));
    CHECK(r < 60 && g > 100 && b > 200);
    CHECK(col("lab(from rgb(255 0 0 / 0.5) l a b / alpha)", r, g, b, a));
    CHECK(std::fabs(a - 0.5) < 1e-6);
    CHECK(!col("lab(from red l c h)", r, g, b, a));
    CHECK(col("oklch(from red l calc(c + 0.1) h)", r, g, b, a));

    // Wide-gamut color-mix() spaces use their real conversions.
    CHECK(col("color-mix(in rec2020, white, white)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.5 && std::fabs(g - 255) < 1.5 && std::fabs(b - 255) < 1.5);
    CHECK(col("color-mix(in a98-rgb, red, red)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 1.5 && g < 1.5 && b < 1.5);
    CHECK(col("color-mix(in prophoto-rgb, white, white)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.0 && std::fabs(g - 255) < 2.0 && std::fabs(b - 255) < 2.0);
    CHECK(col("color-mix(in xyz-d50, white, white)", r, g, b, a));
    CHECK(std::fabs(r - 255) < 2.0 && std::fabs(g - 255) < 2.0 && std::fabs(b - 255) < 2.0);
  }

  // -------------------------------------- random(), calc-size(), anchor()*()
  {
    auto len = [](const char* css, double base = 0.0) {
      return detail::eval_length_px(css, 16.0, base, 640, 384, 16.0, 640, 384);
    };
    const auto r1 = len("random(10px, 20px)");
    const auto r2 = len("random(10px, 20px)");
    CHECK(r1.has_value() && r2.has_value() && r1 == r2);
    if (r1) CHECK(*r1 >= 10.0 && *r1 <= 20.0);
    const auto rq = len("random(20px, 10px)");
    CHECK(rq && *rq == 20.0);
    for (const char* expr : {"random(10px, 20px, 5px)", "random(10px, 20px, by 5px)",
                             "random(--seed, 10px, 20px, 5px)", "random(fixed 0.5, 10px, 20px, 5px)"}) {
      const auto v = len(expr);
      CHECK(v.has_value());
      if (v) {
        CHECK(*v >= 10.0 - 1e-6 && *v <= 20.0 + 1e-6);
        const double steps = (*v - 10.0) / 5.0;
        CHECK(std::fabs(steps - std::round(steps)) < 1e-6);
      }
    }
    const auto rn = len("calc(random(0, 100, 10) * 1px)");
    CHECK(rn.has_value());
    if (rn) {
      CHECK(*rn >= 0.0 && *rn <= 100.0);
      const double steps = *rn / 10.0;
      CHECK(std::fabs(steps - std::round(steps)) < 1e-6);
    }
    const auto rn2 = len("calc(random(auto, 0, 360, 30) * 1px)");
    CHECK(rn2.has_value());
    if (rn2) CHECK(*rn2 >= 0.0 && *rn2 <= 360.0);
    CHECK(!len("random(0, 10px)").has_value());
    CHECK(!len("random(0px, 10px, 0px)").has_value());
    CHECK(!len("random(0px, 10px, -1px)").has_value());
    CHECK(!len("random(0px)").has_value());
    CHECK(!len("random(0px, 10px, 1px, 2px, 3px)").has_value());

    // calc-size() substitutes the intrinsic keyword approximation.
    const auto cs1 = len("calc-size(auto, size + 16px)", 100.0);
    CHECK(cs1 && std::fabs(*cs1 - 116.0) < 1e-6);
    const auto cs2 = len("calc-size(auto, 100px)", 100.0);
    CHECK(cs2 && std::fabs(*cs2 - 100.0) < 1e-6);
    const auto cs3 = len("calc-size(min-content, size + 8px)", 100.0);
    CHECK(cs3 && std::fabs(*cs3 - 8.0) < 1e-6);
    const auto cs4 = len("calc-size(fit-content, size * 0.5)", 100.0);
    CHECK(cs4 && std::fabs(*cs4 - 50.0) < 1e-6);
    const auto cs5 = len("calc-size(stretch, size)", 120.0);
    CHECK(cs5 && std::fabs(*cs5 - 120.0) < 1e-6);
    const auto cs6 = len("calc-size(max-content, calc(size * 0.5 + 4px))", 100.0);
    CHECK(cs6 && std::fabs(*cs6 - 54.0) < 1e-6);
    CHECK(!len("calc-size(bogus, size)", 100.0).has_value());
    CHECK(!len("calc-size(auto)", 100.0).has_value());
    CHECK(!len("calc-size(auto, 1, 2)", 100.0).has_value());

    // Anchors use the explicit fallback when present and a zero length otherwise.
    const auto a1 = len("anchor(--foo top, 12px)");
    CHECK(a1 && std::fabs(*a1 - 12.0) < 1e-6);
    const auto a2 = len("calc(anchor(--foo, 10px) + 5px)");
    CHECK(a2 && std::fabs(*a2 - 15.0) < 1e-6);
    const auto a3 = len("anchor-size(--foo width, 2em)");
    CHECK(a3 && std::fabs(*a3 - 32.0) < 1e-6);
    const auto a4 = len("anchor(--foo)");
    CHECK(a4 && std::fabs(*a4) < 1e-6);
    CHECK(!len("anchor()").has_value());
    CHECK(!len("anchor(--foo, nope)").has_value());
  }

  // ------------------------------------------ extra media types and attr()
  {
    MediaContext m;
    CHECK(!media_query_matches("speech", m));
    CHECK(media_query_matches("not speech", m));
    CHECK(media_query_matches("only screen", m));
    CHECK(!media_query_matches("tv", m));
    CHECK(media_query_matches("not tv", m));
    CHECK(!media_query_matches("tv and (min-width: 1px)", m));
    CHECK(!media_query_matches("projection", m));
    CHECK(!media_query_matches("braille", m));
    CHECK(!media_query_matches("embossed", m));
    CHECK(!media_query_matches("handheld", m));
    CHECK(!media_query_matches("tty", m));
    CHECK(!media_query_matches("aural", m));
    CHECK(media_query_matches("all and (min-width: 1px)", m));
    CHECK(!media_query_matches("speech garbage", m));

    auto resolved = [](const std::string& value, const std::string& html) {
      const PageContent pc = parse_page(html, "text/html");
      const Node* el = find_first(pc.doc.root.get(), "div");
      const ComputedStyle root = root_style();
      detail::PropEnv env;
      env.element = el;
      env.parent = &root;
      std::string out;
      if (!detail::substitute_attr_env(value, env, out, true)) return std::string("#ERR");
      return out;
    };
    CHECK(resolved("attr(data-pct type(<percentage> | <length>))", "<div data-pct='50%'></div>") == "50%");
    CHECK(resolved("attr(data-len type(<percentage> | <length>))", "<div data-len='12px'></div>") == "12px");
    CHECK(resolved("attr(data-pct type(<length>|<length-percentage>))", "<div data-pct='50%'></div>") == "50%");
    CHECK(resolved("attr(data-len type(<length-percentage> | <percentage>))", "<div data-len='12px'></div>") == "12px");
    CHECK(resolved("attr(data-num type(<integer> | <number>))", "<div data-num='1.50'></div>") == "1.5");
    CHECK(resolved("attr(data-num type(<integer> | <number>))", "<div data-num='42'></div>") == "42");
    CHECK(resolved("attr(data-bad type(<color> | <length>), red)", "<div data-bad='nope'></div>") == "#ERR");
    CHECK(resolved("attr(data-bad type(<length> | <number>))", "<div data-bad='1'></div>") == "#ERR");
    CHECK(resolved("attr(data-bad type(<string> | <url>))", "<div data-bad='x'></div>") == "#ERR");
    CHECK(resolved("attr(data-bad type(<length> |))", "<div data-bad='1px'></div>") == "#ERR");
    CHECK(resolved("attr(data-s type(<string>, 'inner'))", "<div></div>") == "'inner'");
  }
}

void test_css_gradients() {
  auto parse = [](const char* css, Gradient& g) {
    detail::PropEnv env;
    const ComputedStyle st = root_style();
    return detail::parse_gradient(css, env, st, g);
  };
  // Structured parsing and canonical serialization for all gradient kinds.
  {
    Gradient g;
    CHECK(parse("linear-gradient(45deg, #ff0000 10%, #0000ff 90%)", g));
    CHECK(g.kind == GradientKind::Linear && !g.repeating);
    CHECK(std::fabs(g.angle_deg - 45.0) < 1e-6);
    CHECK(g.stops.size() == 2 && g.stops[0].has_pos && g.stops[1].has_pos);
    EXPECT_STR(detail::serialize_gradient(g),
               "linear-gradient(45deg, rgb(255, 0, 0) 10%, rgb(0, 0, 255) 90%)");
  }
  {
    Gradient g;
    CHECK(parse("linear-gradient(to top right, red, blue)", g));
    CHECK(g.kind == GradientKind::Linear && g.direction == GradientDirection::TopRight);
    EXPECT_STR(detail::serialize_gradient(g),
               "linear-gradient(to top right, rgb(255, 0, 0), rgb(0, 0, 255))");
  }
  {
    Gradient g;
    CHECK(parse("radial-gradient(circle closest-side at center, red, blue)", g));
    CHECK(g.kind == GradientKind::Radial && g.shape == GradientShape::Circle &&
          g.radial_size.kind == GradientExtent::ClosestSide);
    EXPECT_STR(detail::serialize_gradient(g),
               "radial-gradient(circle closest-side at center, rgb(255, 0, 0), rgb(0, 0, 255))");
    Gradient e;
    CHECK(parse("radial-gradient(ellipse 100px 50px at left 10px top 20px, red, blue)", e));
    CHECK(e.kind == GradientKind::Radial && e.shape == GradientShape::Ellipse &&
          e.radial_size.kind == GradientExtent::Explicit && e.radial_size.has_ry);
    CHECK(e.position.x.has_offset && e.position.y.has_offset);
  }
  {
    Gradient g;
    CHECK(parse("conic-gradient(from 45deg at center, red 0deg, blue 90deg)", g));
    CHECK(g.kind == GradientKind::Conic);
    CHECK(std::fabs(g.from_angle_deg - 45.0) < 1e-6);
    EXPECT_STR(detail::serialize_gradient(g),
               "conic-gradient(from 45deg at center, rgb(255, 0, 0) 0deg, rgb(0, 0, 255) 90deg)");
    Gradient r;
    CHECK(parse("repeating-conic-gradient(from 0deg at center, red 0deg, blue 90deg)", r));
    CHECK(r.kind == GradientKind::Conic && r.repeating);
    CHECK(detail::serialize_gradient(r).rfind("repeating-conic-gradient(from 0deg at center, ", 0) == 0);
  }
  {
    Gradient g;
    CHECK(parse("linear-gradient(red 0% 50%, blue)", g));
    CHECK(g.stops.size() == 3 && g.stops[1].has_pos);
    Gradient h;
    CHECK(parse("linear-gradient(red, 25%, blue)", h));
    CHECK(h.hints.size() == 1 && h.hints[0].stop_index == 1);
    Gradient bad;
    CHECK(!parse("linear-gradient(red)", bad));
    CHECK(!parse("linear-gradient(to nowhere, red, blue)", bad));
    CHECK(!parse("conic-gradient(from nope at center, red, blue)", bad));
  }
  auto cell_style = [](const RenderedPage& page, int li, int col) {
    btui::term::Style out;
    if (li < 0 || li >= static_cast<int>(page.lines.size()) || col < 0) return out;
    int c = 0;
    for (const PageRun& r : page.lines[static_cast<size_t>(li)].runs) {
      size_t i = 0;
      while (i < r.text.size()) {
        const char32_t cp = btui::term::next_cp(r.text, i);
        const int w = std::max(1, btui::term::char_width(cp));
        if (col >= c && col < c + w) return r.style;
        c += w;
      }
    }
    return out;
  };
  const int RED = xterm_rgb(255, 0, 0);
  const int BLUE = xterm_rgb(0, 0, 255);
  // Linear gradient paints cell-centred red/blue halves behind box content.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1ch;"
        "background-image:linear-gradient(to right, red 0%, red 50%, blue 50%, blue 100%)\">"
        "x</div></body>", ps, 20);
    CHECK(cell_style(rp, 0, 0).bg.v == RED);
    CHECK(cell_style(rp, 0, 3).bg.v == RED);
    CHECK(cell_style(rp, 0, 4).bg.v == BLUE);
    CHECK(cell_style(rp, 0, 7).bg.v == BLUE);
    CHECK(find_run(rp, "x") != nullptr);
  }
  // Radial gradient: centre cell red, far corner blue.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:10ch;height:6ch;"
        "background-image:radial-gradient(circle closest-side at center, red 40%, blue 40%)\">"
        "</div></body>", ps, 20);
    CHECK(cell_style(rp, 1, 5).bg.v == RED);
    CHECK(cell_style(rp, 0, 0).bg.v == BLUE);
  }
  // Conic gradient: upper-right cell before 90deg is red, below is blue.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:4ch;height:4ch;"
        "background-image:conic-gradient(from 0deg at center, red 0deg 90deg, blue 90deg 360deg)\">"
        "</div></body>", ps, 20);
    CHECK(cell_style(rp, 0, 3).bg.v == RED);
    CHECK(cell_style(rp, 1, 3).bg.v == BLUE);
  }
  // Repeating linear gradient repeats every 25% of the box.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1ch;"
        "background-image:repeating-linear-gradient(to right, red 0%, red 25%, blue 25%, blue 50%)\">"
        "</div></body>", ps, 20);
    CHECK(cell_style(rp, 0, 0).bg.v == RED);
    CHECK(cell_style(rp, 0, 2).bg.v == BLUE);
    CHECK(cell_style(rp, 0, 4).bg.v == RED);
    CHECK(cell_style(rp, 0, 6).bg.v == BLUE);
  }
  // currentColor resolves to the element's computed text colour.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:5ch;height:1ch;color:#ff0000;"
        "background-image:linear-gradient(to right, currentColor 0%, currentColor 100%)\">"
        "</div></body>", ps, 20);
    CHECK(cell_style(rp, 0, 0).bg.v == RED);
    CHECK(cell_style(rp, 0, 4).bg.v == RED);
  }
  // An invalid background-image declaration preserves the previous valid value.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1ch;"
        "background-image:linear-gradient(to right, red 0%, red 50%, blue 50%, blue 100%);"
        "background-image:linear-gradient(to nowhere, red, blue)\"></div></body>", ps, 20);
    CHECK(cell_style(rp, 0, 0).bg.v == RED);
    CHECK(cell_style(rp, 0, 4).bg.v == BLUE);
  }
  // A gradient mask renders monochrome braille dots where gradient alpha > 0.5.
  {
    PageState ps;
    const RenderedPage rp = layout_css(
        "<!doctype html><body style=\"margin:0\"><div style=\"width:8ch;height:1ch;color:#ff0000;"
        "mask-image:linear-gradient(to right, black 50%, transparent 50%)\">"
        "hidden</div></body>", ps, 20);
    bool braille = false;
    bool fg_only = false;
    for (const PageLine& line : rp.lines) {
      const std::string t = line_text(line);
      if (t.find("\xE2\xA3\xBF") != std::string::npos) {
        braille = true;
        for (const PageRun& run : line.runs) {
          if (run.text.find("\xE2\xA3\xBF") != std::string::npos) {
            fg_only = run.style.fg.v != -1 && run.style.bg.v == -1;
          }
        }
      }
    }
    CHECK(braille);
    CHECK(fg_only);
    CHECK(find_run(rp, "hidden") == nullptr);
  }
}

void test_css_box_and_text_shadows() {
  // Parsing, serialization, invalid values and CSS-wide keywords.
  {
    const PageContent pc = parse_page("<!doctype html><div>x</div>", "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    CHECK(el != nullptr);
    auto styled = [&](const std::string& css) {
      ComputedStyle st = root_style();
      StyleSheet sheet;
      sheet.add_css(css);
      if (el != nullptr) sheet.apply(*el, st);
      return st;
    };
    const ComputedStyle sh = styled(
        "div { color: #0000ff; box-shadow: 1px 2px 3px 4px red, inset 5px 6px #00ff00;"
        " text-shadow: 8px 16px 0, -8px -16px 4px rgba(255,0,0,0.5); }");
    CHECK(sh.box_shadows.size() == 2);
    if (sh.box_shadows.size() == 2) {
      CHECK(!sh.box_shadows[0].inset);
      CHECK(sh.box_shadows[0].x == 1.0 && sh.box_shadows[0].y == 2.0);
      CHECK(sh.box_shadows[0].blur == 3.0 && sh.box_shadows[0].spread == 4.0);
      CHECK(!sh.box_shadows[0].transparent && sh.box_shadows[0].alpha == 1.0);
      CHECK(sh.box_shadows[0].color.v == xterm_rgb(255, 0, 0));
      CHECK(sh.box_shadows[1].inset);
      CHECK(sh.box_shadows[1].x == 5.0 && sh.box_shadows[1].y == 6.0);
      CHECK(sh.box_shadows[1].blur == 0.0 && sh.box_shadows[1].spread == 0.0);
      CHECK(sh.box_shadows[1].color.v == xterm_rgb(0, 255, 0));
    }
    CHECK(sh.text_shadows.size() == 2);
    if (sh.text_shadows.size() == 2) {
      CHECK(sh.text_shadows[0].current_color);
      CHECK(sh.text_shadows[0].x == 8.0 && sh.text_shadows[0].y == 16.0);
      CHECK(sh.text_shadows[0].blur == 0.0 && sh.text_shadows[0].spread == 0.0);
      CHECK(sh.text_shadows[0].current_color && !sh.text_shadows[0].transparent);
      CHECK(sh.text_shadows[1].x == -8.0 && sh.text_shadows[1].y == -16.0);
      CHECK(sh.text_shadows[1].blur == 4.0);
      CHECK(sh.text_shadows[1].alpha == 0.5);
      CHECK(!sh.text_shadows[1].current_color);
    }
    EXPECT_STR(shadow_list_string(sh.box_shadows, false, btui::term::Color{-1}),
               "1px 2px 3px 4px rgb(255,0,0), inset 5px 6px rgb(0,255,0)");
    EXPECT_STR(shadow_list_string(sh.text_shadows, true, btui::term::Color{-1}),
               "8px 16px currentcolor, -8px -16px 4px rgba(255,0,0,0.5)");
    EXPECT_STR(shadow_list_string({}, false, btui::term::Color{-1}), "none");

    // Default colour is currentColor; none clears; 3 lengths omit spread.
    const ComputedStyle def = styled("div { color: #ff0000; box-shadow: 1px 2px 3px; text-shadow: 2px 3px; }");
    CHECK(def.box_shadows.size() == 1 && def.box_shadows[0].current_color && !def.box_shadows[0].transparent);
    CHECK(def.box_shadows[0].blur == 3.0 && def.box_shadows[0].spread == 0.0);
    CHECK(def.text_shadows.size() == 1 && def.text_shadows[0].current_color && !def.text_shadows[0].transparent);
    const ComputedStyle cleared = styled(
        "div { box-shadow: 1px 1px red; text-shadow: 1px 1px red; box-shadow: none; text-shadow: none; }");
    CHECK(cleared.box_shadows.empty() && cleared.text_shadows.empty());

    // Malformed declarations preserve the previous value.
    const ComputedStyle bad1 = styled("div { box-shadow: 1px 1px red; box-shadow: inset 1px 1px }");
    CHECK(bad1.box_shadows.size() == 1);
    const ComputedStyle bad2 = styled("div { text-shadow: 1px 1px red; text-shadow: inset 1px 1px blue; }");
    CHECK(bad2.text_shadows.size() == 1 && !bad2.text_shadows[0].inset);
    const ComputedStyle bad3 = styled("div { text-shadow: 1px 1px red; text-shadow: 1px 1px 2px 3px blue; }");
    CHECK(bad3.text_shadows.size() == 1 && bad3.text_shadows[0].blur == 0.0);
    const ComputedStyle bad4 = styled("div { box-shadow: 1px 1px red; box-shadow: 1px 1px -2px blue; }");
    CHECK(bad4.box_shadows.size() == 1);
    const ComputedStyle bad5 = styled("div { box-shadow: 1px 1px red; box-shadow: 10% 1px blue; }");
    CHECK(bad5.box_shadows.size() == 1);
    const ComputedStyle wide = styled("div { box-shadow: 1px 2px 3px 4px red; box-shadow: 1px 2px 3px 4px 5px blue; }");
    CHECK(wide.box_shadows.size() == 1 && wide.box_shadows[0].spread == 4.0);
    const ComputedStyle trans = styled("div { box-shadow: 1px 1px transparent; text-shadow: 1px 1px rgba(0,0,0,0); }");
    CHECK(trans.box_shadows.size() == 1 && trans.box_shadows[0].transparent);
    CHECK(trans.text_shadows.size() == 1 && trans.text_shadows[0].transparent);

    // CSS-wide keywords and copy_all/copy_property support.
    const ComputedStyle kw = styled("div { box-shadow: 1px 1px red; text-shadow: 2px 2px blue; box-shadow: initial; text-shadow: revert; }");
    CHECK(kw.box_shadows.empty() && kw.text_shadows.empty());
    const ComputedStyle cp = styled("div { box-shadow: 1px 1px red; text-shadow: 2px 2px blue; color: red; }");
    ComputedStyle dst = root_style();
    detail::copy_property(dst, cp, "box-shadow");
    detail::copy_property(dst, cp, "text-shadow");
    dst.own_bg = true;
    dst.bg = btui::term::Color{-1};
    ComputedStyle dst_all = root_style();
    dst_all.own_bg = true;
    dst_all.bg = btui::term::Color{-1};
    detail::apply_all(dst_all, 2, cp, nullptr);
    CHECK(dst.box_shadows.size() == 1 && dst.text_shadows.size() == 1);
    CHECK(dst_all.box_shadows.empty() && dst_all.text_shadows.empty());
  }
  auto bg_at = [](const RenderedPage& rp, int row, int col) -> int {
    if (row < 0 || row >= static_cast<int>(rp.lines.size()) || col < 0) return -999;
    int c = 0;
    for (const PageRun& r : rp.lines[static_cast<size_t>(row)].runs) {
      size_t i = 0;
      while (i < r.text.size()) {
        const char32_t cp = btui::term::next_cp(r.text, i);
        const int w = std::max(1, btui::term::char_width(cp));
        if (col >= c && col < c + w) return r.style.bg.v;
        c += w;
      }
    }
    return -1;
  };
  auto find_cell = [](const RenderedPage& rp, const std::string& needle) -> std::pair<int, int> {
    for (size_t li = 0; li < rp.lines.size(); ++li) {
      int col = 0;
      for (const PageRun& r : rp.lines[li].runs) {
        const size_t pos = r.text.find(needle);
        if (pos != std::string::npos) {
          size_t i = 0;
          int extra = 0;
          while (i < pos) {
            const char32_t cp = btui::term::next_cp(r.text, i);
            extra += std::max(1, btui::term::char_width(cp));
          }
          return {static_cast<int>(li), col + extra};
        }
        size_t i = 0;
        while (i < r.text.size()) {
          const char32_t cp = btui::term::next_cp(r.text, i);
          col += std::max(1, btui::term::char_width(cp));
        }
      }
    }
    return {-1, -1};
  };

  const int RED = xterm_rgb(255, 0, 0);
  const int BLUE = xterm_rgb(0, 0, 255);
  {
    // Text shadow offset (8px = 1 col, 16px = 1 row) and glyph preservation.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="color:#ff0000; text-shadow:8px 16px #0000ff">Z</div></body>)HTML", ps, 20);
    const auto pos = find_cell(rp, "Z");
    CHECK(pos.first >= 0);
    if (pos.first >= 0) {
      CHECK(bg_at(rp, pos.first + 1, pos.second + 1) == BLUE);
      CHECK(bg_at(rp, pos.first, pos.second) != BLUE);
      const PageRun* z = find_run(rp, "Z");
      CHECK(z && z->style.fg.v == RED);
    }
  }
  {
    // Blurred text shadow produces a softer adjacent cell; multiple shadows
    // paint with the first listed on top.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="color:#ffffff; text-shadow:0 0 8px #0000ff">B</div>"
        "<div style="color:#ffffff; text-shadow:8px 0 #ff0000, 8px 0 #0000ff">M</div></body>)HTML", ps, 20);
    const auto bpos = find_cell(rp, "B");
    CHECK(bpos.first >= 0);
    if (bpos.first >= 0) {
      const int center = bg_at(rp, bpos.first, bpos.second);
      const int edge = bg_at(rp, bpos.first, bpos.second + 1);
      CHECK(center == BLUE);
      CHECK(edge != -1 && edge != BLUE && edge != -999);
    }
    const auto mpos = find_cell(rp, "M");
    CHECK(mpos.first >= 0);
    if (mpos.first >= 0) CHECK(bg_at(rp, mpos.first, mpos.second + 1) == RED);
  }
  {
    // Box shadow offset outside the box, without obscuring box content or bg.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="display:inline-block; background:#00ff00; box-shadow:8px 16px #0000ff">X</div></body>)HTML", ps, 20);
    const auto pos = find_cell(rp, "X");
    CHECK(pos.first >= 0);
    if (pos.first >= 0) {
      CHECK(bg_at(rp, pos.first + 1, pos.second + 1) == BLUE);
      CHECK(bg_at(rp, pos.first, pos.second) == xterm_rgb(0, 255, 0));
    }
  }
  {
    // Spread expands the outer shadow; blur softens its falloff.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="display:inline-block; box-shadow:0 0 0 16px #0000ff">S</div>"
        "<div style="display:inline-block; box-shadow:0 0 16px #0000ff">R</div></body>)HTML", ps, 20);
    const auto spos = find_cell(rp, "S");
    CHECK(spos.first >= 0);
    if (spos.first >= 0) {
      CHECK(bg_at(rp, spos.first + 1, spos.second) == BLUE);
      CHECK(bg_at(rp, spos.first, spos.second + 1) == BLUE);
      CHECK(bg_at(rp, spos.first, spos.second) != BLUE);
    }
    const auto rpos = find_cell(rp, "R");
    CHECK(rpos.first >= 0);
    if (rpos.first >= 0) {
      const int edge = bg_at(rp, rpos.first + 1, rpos.second);
      CHECK(edge != -1 && edge != BLUE);
    }
  }
  {
    // Inset shadow tints the inside of the box behind glyphs; the first of
    // multiple outer shadows is on top.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0">"
        "<div style="box-shadow:inset 16px 0 0 0 #0000ff">AB<br>CD</div>"
        "<div style="display:inline-block; box-shadow:8px 0 #ff0000, 8px 0 #0000ff">Q</div></body>)HTML", ps, 20);
    const auto apos = find_cell(rp, "AB");
    CHECK(apos.first >= 0);
    if (apos.first >= 0) {
      CHECK(bg_at(rp, apos.first, apos.second) == BLUE);
      CHECK(bg_at(rp, apos.first, apos.second + 4) != BLUE);
      CHECK(find_run(rp, "AB") && find_run(rp, "CD"));
    }
    const auto qpos = find_cell(rp, "Q");
    CHECK(qpos.first >= 0);
    if (qpos.first >= 0) CHECK(bg_at(rp, qpos.first, qpos.second + 1) == RED);
  }
  {
    // Shadows are not inherited by descendants.
    PageState ps;
    const RenderedPage rp = layout_css(
        R"HTML(<!doctype html><body style="margin:0"><div style="box-shadow:8px 0 #ff0000; text-shadow:8px 0 #ff0000"><span>kid</span></div></body>)HTML", ps, 20);
    const PageRun* kid = find_run(rp, "kid");
    CHECK(kid && kid->text_shadows.empty());
    const auto kpos = find_cell(rp, "kid");
    CHECK(kpos.first >= 0 && bg_at(rp, kpos.first, kpos.second + 1) == -1);
  }
}

void test_css_typed_attr_values() {
  auto styled_div = [](const std::string& css, const std::string& html) {
    const PageContent pc = parse_page(html, "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    ComputedStyle st = root_style();
    StyleSheet sheet;
    sheet.add_css(css);
    if (el != nullptr) sheet.apply(*el, st);
    return st;
  };
  auto resolved = [](const std::string& value, const std::string& html, bool allow_attr = true) {
    const PageContent pc = parse_page(html, "text/html");
    const Node* el = find_first(pc.doc.root.get(), "div");
    const ComputedStyle root = root_style();
    detail::PropEnv env;
    env.element = el;
    env.parent = &root;
    std::string out;
    if (!detail::substitute_attr_env(value, env, out, allow_attr)) return std::string("#ERR");
    return out;
  };

  // Direct substitution across all supported attr() types and fallback forms.
  CHECK(resolved("attr(data-s type(<string>))", "<div data-s='hello'></div>") == "\"hello\"");
  CHECK(resolved("attr(data-s type(<string>))", "<div data-s='a\"b'></div>") == "\"a\\\"b\"");
  CHECK(resolved("attr(data-s)", "<div data-s='hi'></div>") == "\"hi\"");
  CHECK(resolved("attr(data-u type(<url>))", "<div data-u='img/a.png'></div>") == "url(\"img/a.png\")");
  CHECK(resolved("attr(data-u type(<url>), url(ok.png))", "<div data-u='not a url'></div>") == "url(ok.png)");
  CHECK(resolved("attr(data-c type(<color>))", "<div data-c='#ff0000'></div>") == "#ff0000");
  CHECK(resolved("attr(missing type(<color>), rgb(0, 1, 2))", "<div></div>") == "rgb(0, 1, 2)");
  CHECK(resolved("attr(missing type(<color>), rgb(0, 1, 2))", "<div data-c='red'></div>") == "rgb(0, 1, 2)");
  CHECK(resolved("attr(missing type(<string>, 'inner'))", "<div></div>") == "'inner'");
  CHECK(resolved("attr(data-c type( <color> ), #00ff00)", "<div data-c='red'></div>") == "red");
  CHECK(resolved("attr(DATA-C TYPE(<COLOR>))", "<div data-c='#00ff00'></div>") == "#00ff00");
  CHECK(resolved("ATTR(Data-C type(<color>))", "<div DATA-C='blue'></div>") == "blue");
  CHECK(resolved("attr(missing type(<color>), attr(data-fb type(<color>)))",
                 "<div data-fb='blue'></div>") == "blue");
  CHECK(resolved("attr(missing type(<color>), env(safe-area-inset-left, red))", "<div></div>") == "red");
  CHECK(resolved("attr(data-bad type(<color>))", "<div data-bad='nope'></div>") == "#ERR");
  CHECK(resolved("attr(data-bad type(<color>), red)", "<div data-bad='nope'></div>") == "red");
  CHECK(resolved("attr(data-len type(<length>))", "<div data-len='12px'></div>") == "12px");
  CHECK(resolved("attr(data-pct type(<length>))", "<div data-pct='50%'></div>") == "#ERR");
  CHECK(resolved("attr(data-pct type(<length-percentage>))", "<div data-pct='50%'></div>") == "50%");
  CHECK(resolved("attr(data-pct type(<length> | <percentage>))", "<div data-pct='50%'></div>") == "50%");
  CHECK(resolved("attr(data-pct type(<percentage>))", "<div data-pct='50%'></div>") == "50%");
  CHECK(resolved("attr(data-len type(<percentage>))", "<div data-len='12px'></div>") == "#ERR");
  CHECK(resolved("attr(data-num type(<number>))", "<div data-num=' 1.50 '></div>") == "1.5");
  CHECK(resolved("attr(data-int type(<integer>))", "<div data-int=' -42 '></div>") == "-42");
  CHECK(resolved("attr(data-num type(<integer>))", "<div data-num='1.5'></div>") == "#ERR");
  CHECK(resolved("attr(data-num type(<number> | <integer>))", "<div data-num='1.5'></div>") == "1.5");
  CHECK(resolved("attr(data-a type(<angle>))", "<div data-a='90deg'></div>") == "90deg");
  CHECK(resolved("attr(data-a type(<angle>))", "<div data-a='90'></div>") == "#ERR");
  CHECK(resolved("attr(data-t type(<time>))", "<div data-t='250ms'></div>") == "250ms");
  CHECK(resolved("attr(data-t type(<time>))", "<div data-t='2px'></div>") == "#ERR");
  CHECK(resolved("attr(data-f type(<frequency>))", "<div data-f='440Hz'></div>") == "440Hz");
  CHECK(resolved("attr(data-f type(<frequency>))", "<div data-f='440'></div>") == "#ERR");
  CHECK(resolved("attr(data-r type(<resolution>))", "<div data-r='2dppx'></div>") == "2dppx");
  CHECK(resolved("attr(data-r type(<resolution>))", "<div data-r='2'></div>") == "#ERR");

  // Declaration-level typing, fallbacks and skip-on-invalid semantics.
  CHECK(styled_div("div { color: attr(data-c type(<color>)); }",
                   "<!doctype html><div data-c='#ff0000'></div>").fg.v == xterm_rgb(255, 0, 0));
  CHECK(styled_div("div { color: #00ff00; color: attr(missing type(<color>)); }",
                   "<!doctype html><div></div>").fg.v == xterm_rgb(0, 255, 0));
  CHECK(styled_div("div { color: attr(data-c type(<color>)); }",
                   "<!doctype html><div data-c='bogus'></div>").fg.v == -1);
  CHECK(styled_div("div { color: attr(data-c type(<color>), rgb(0, 255, 0)); }",
                   "<!doctype html><div data-c='bogus'></div>").fg.v == xterm_rgb(0, 255, 0));
  CHECK(styled_div("div { color: #00ff00; color: attr(data-c type(<bogus>), red); }",
                   "<!doctype html><div data-c='red'></div>").fg.v == xterm_rgb(0, 255, 0));
  CHECK(styled_div("div { color: attr(data-c type(<color>)); }",
                   "<!doctype html><div data-c='#ff0000'></div>").fg.v == xterm_rgb(255, 0, 0));
  CHECK(styled_div("div { color: ATTR(data-c type(<color>)); }",
                   "<!doctype html><div data-c='#0000ff'></div>").fg.v == xterm_rgb(0, 0, 255));
  CHECK(styled_div("div { color: attr(DATA-C type(<color>), red); }",
                   "<!doctype html><div data-c='#0000ff'></div>").fg.v == xterm_rgb(0, 0, 255));
  CHECK(styled_div("div { color: attr(missing type(<color>), red); }",
                   "<!doctype html><div></div>").fg.v == xterm_rgb(255, 0, 0));
  CHECK(styled_div("div { margin-left: attr(data-m type(<length>)); }",
                   "<!doctype html><div data-m='16px'></div>").margin_left == 2);
  CHECK(styled_div("div { margin: 0 0 0 attr(data-m type(<length>)); }",
                   "<!doctype html><div data-m='16px'></div>").margin_left == 2);
  CHECK(styled_div("div { width: attr(data-w type(<percentage>)); }",
                   "<!doctype html><div data-w='50%'></div>").width == 40);
  CHECK(styled_div("div { width: attr(data-w type(<length>)); }",
                   "<!doctype html><div data-w='24px'></div>").width == 3);
  CHECK(styled_div("div { opacity: attr(data-o type(<number>)); }",
                   "<!doctype html><div data-o='0.5'></div>").opacity == 0.5);
  {
    const ComputedStyle zs = styled_div("div { z-index: attr(data-z type(<integer>)); }",
                                        "<!doctype html><div data-z='7'></div>");
    CHECK(zs.z_index == 7 && !zs.z_index_auto);
    const ComputedStyle zf = styled_div("div { z-index: attr(data-z type(<integer>), 3); }",
                                        "<!doctype html><div data-z='2.5'></div>");
    CHECK(zf.z_index == 3 && !zf.z_index_auto);
  }
  {
    const ComputedStyle a = styled_div("div { filter: hue-rotate(attr(data-a type(<angle>))); }",
                                       "<!doctype html><div data-a='90deg'></div>");
    CHECK(a.filters.size() == 1 && a.filters[0].kind == FilterKind::HueRotate && a.filters[0].value == 90.0);
    const ComputedStyle lit = styled_div("div { filter: hue-rotate(90deg); }", "<!doctype html><div></div>");
    CHECK(a.filters == lit.filters);
  }
  {
    const ComputedStyle t = styled_div("div { animation-duration: attr(data-t type(<time>)); }",
                                       "<!doctype html><div data-t='250ms'></div>");
    CHECK(t.animation_durations.size() == 1 && std::fabs(t.animation_durations[0] - 0.25) < 1e-9);
  }

  // attr() inside pseudo-element declarations resolves against the originating element.
  {
    const PageContent pc = parse_page(
        "<!doctype html><head><style>div::before { content: 'x'; color: attr(data-c type(<color>)); }"
        "</style></head><body><div data-c='#ff0000'>y</div></body>",
        "text/html");
    StyleSheet sheet;
    collect_style_sheets(pc.doc, sheet);
    const Node* div = find_first(pc.doc.root.get(), "div");
    const Node* body = find_first(pc.doc.root.get(), "body");
    CHECK(div != nullptr && body != nullptr);
    if (div != nullptr && body != nullptr) {
      ComputedStyle parent = root_style();
      parent.display = Display::Block;
      MatchState state;
      CascadeContext ctx;
      ctx.parent = &parent;
      ctx.state = &state;
      ComputedStyle st = ua_style(*div, parent);
      sheet.apply_cascade(*div, st, ctx);
      ComputedStyle pst = st;
      ctx.parent = &st;
      sheet.apply_pseudo(*div, pst, PseudoElement::Before, ctx);
      CHECK(pst.has_content && pst.content.find("x") != std::string::npos);
      CHECK(pst.fg.v == xterm_rgb(255, 0, 0));
    }
  }
}

}  // namespace

int main() {
  test_entities();
  test_charset_labels();
  test_charset_decode();
  test_charset_sniff();
  test_css_stylesheet_decoding();
  test_tokenizer_tags();
  test_tokenizer_comments_doctype();
  test_tokenizer_text_modes();
  test_parser_structure();
  test_parser_implied_end_tags();
  test_parser_tables();
  test_parser_raw_text();
  test_parser_foreign();
  test_parser_limits();
  test_text_blocks();
  test_text_lists_tables();
  test_page_sniffing();
  test_page_parse();
  test_xml_parser();
  test_svg_render();
  test_page_svg();
  test_png_decode();
  test_gif_decode();
  test_image_decode();
  test_image_art();
  test_page_png();
  test_page_gif();
  test_collect_image_urls();
  test_css_colors();
  test_css_declarations();
  test_css_selectors();
  test_layout_styles();
  test_layout_wrap_align();
  test_layout_lists_tables();
  test_layout_links();
  test_layout_controls();
  test_layout_html_legacy();
  test_layout_png_img();
  test_layout_remote_images();
  test_css_object_fit_position();
  test_fuzz();
  test_css_selectors_advanced();
  test_css_namespace();
  test_css_document_rule();
  test_css_symbols_function();
  test_css_counter_style();
  test_css_predefined_counter_styles();
  test_css_filter_opacity();
  test_css_layout_flex_grid();
  test_css_boxes_text_visual();
  test_css_text_decoration_longhands();
  test_css_pseudo_lists_forms();
  test_css_content_url_typed_attr_alt();
  test_css_typed_attr_values();
  test_css_layout_extras();
  test_css_and_image_regressions();
  test_dom_layout_fixes();
  test_style_index_correctness();
  test_wikipedia_rendering_fixes();
  test_css_list_style_image();
  test_css_counter_style_image_symbols();
  test_css_background_images_and_shorthands();
  test_css_container_queries_and_units();
  test_css_animations_and_transitions();
  test_css_content_target_leader_string();
  test_css_clip_path_basic_shapes();
  test_css_border_radius();
  test_css_box_and_text_shadows();
  test_css_transforms();
  test_css_gradients();
  test_css_core_remaining_gaps();
  test_css_values_atrules_selectors();

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
