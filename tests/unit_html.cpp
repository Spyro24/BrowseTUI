// Unit tests for the HTML module (entities, charset, tokenizer, tree builder,
// text extraction, page sniffing). Built as btui_html_test, run via CTest.
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "html/charset.hpp"
#include "html/dom.hpp"
#include "html/entities.hpp"
#include "html/page.hpp"
#include "html/parser.hpp"
#include "html/text.hpp"
#include "html/tokenizer.hpp"
#include "svg/svg.hpp"
#include "xml/xml.hpp"

using namespace btui::html;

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
  const PageContent png = parse_page(doc, "image/png");
  CHECK(!png.is_svg && !png.is_html && png.text.empty());

  // SVG served as text/html goes through the HTML parser and is drawn inline.
  const PageContent served_html = parse_page(
      "<html><body><p>before</p><svg viewBox=\"0 0 8 8\"><rect width=\"8\" height=\"4\"/></svg><p>after</p></body></html>",
      "text/html");
  CHECK(served_html.is_html && !served_html.is_svg);
  CHECK(served_html.text.rfind("before\n\n", 0) == 0);
  CHECK(served_html.text.find("\n\nafter\n") != std::string::npos);
  CHECK(served_html.text.find(block) != std::string::npos);
}

}  // namespace

int main() {
  test_entities();
  test_charset_labels();
  test_charset_decode();
  test_charset_sniff();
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
  test_fuzz();

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
