#include "html/page.hpp"

#include <string>
#include <string_view>

#include "html/parser.hpp"
#include "html/text.hpp"

namespace btui::html {

namespace {

bool is_ascii_space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

char ascii_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

std::string lower_trim(std::string_view s) {
  while (!s.empty() && is_ascii_space(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ascii_space(s.back())) s.remove_suffix(1);
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(ascii_lower(c));
  return out;
}

bool starts_with_ci(std::string_view s, size_t pos, std::string_view prefix) {
  if (pos + prefix.size() > s.size()) return false;
  for (size_t i = 0; i < prefix.size(); ++i) {
    if (ascii_lower(s[pos + i]) != ascii_lower(prefix[i])) return false;
  }
  return true;
}

bool tag_boundary(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '>' || c == '/';
}

}  // namespace

bool looks_like_html(std::string_view body, std::string_view content_type) {
  std::string_view ct = content_type;
  const size_t semi = ct.find(';');
  if (semi != std::string_view::npos) ct = ct.substr(0, semi);
  const std::string mime = lower_trim(ct);
  if (mime == "text/html" || mime == "application/xhtml+xml") return true;
  if (!mime.empty() && mime != "application/octet-stream") return false;

  // WHATWG sniff: skip a UTF-8 BOM and leading whitespace, then look for a
  // telling start tag or comment. Comments are recognized after whitespace;
  // tags need a boundary after the tag name so "<paragraph>" does not match.
  size_t i = 0;
  if (body.size() >= 3 && static_cast<unsigned char>(body[0]) == 0xEF &&
      static_cast<unsigned char>(body[1]) == 0xBB && static_cast<unsigned char>(body[2]) == 0xBF) {
    i = 3;
  }
  while (i < body.size() && is_ascii_space(body[i])) ++i;
  const std::string_view s = body.substr(i);
  if (s.rfind("<!--", 0) == 0) return true;
  static constexpr std::string_view kTags[] = {
      "<!doctype html", "<html", "<head", "<script", "<iframe", "<h1", "<div", "<font",
      "<table",         "<a",    "<style", "<title", "<b",    "<body", "<br", "<p"};
  for (const std::string_view tag : kTags) {
    if (s.size() < tag.size()) continue;
    if (!starts_with_ci(s, 0, tag)) continue;
    if (s.size() == tag.size() || tag_boundary(s[tag.size()])) return true;
  }
  return false;
}

PageContent parse_page(std::string_view body, std::string_view content_type) {
  PageContent out;
  if (!looks_like_html(body, content_type)) return out;
  out.is_html = true;

  const SniffResult sn = sniff_encoding(body, content_type);
  Encoding used = sn.encoding;
  std::string utf8 = decode_bytes(body, used, sn.bom_len);

  ParseOptions popts;
  ParseResult pr = parse_html(std::move(utf8));

  // HTML "change the encoding" rule: when the encoding was only tentatively
  // sniffed (no BOM, no Content-Type charset) and the parsed document carries
  // a <meta> charset naming a different encoding we can decode, re-decode and
  // reparse once. A <meta> claiming UTF-16 is ignored (document bytes are
  // already known not to be UTF-16 here).
  if (!sn.from_transport && sn.bom_len == 0 && !pr.meta_charset.empty()) {
    const std::optional<Encoding> meta_enc = encoding_from_label(pr.meta_charset);
    if (meta_enc.has_value() && *meta_enc != used && *meta_enc != Encoding::Utf16Le &&
        *meta_enc != Encoding::Utf16Be) {
      used = *meta_enc;
      std::string utf8b = decode_bytes(body, used, 0);
      pr = parse_html(std::move(utf8b));
    }
  }

  out.charset = std::string(encoding_name(used));
  pr.doc.charset = out.charset;
  out.title = find_title(pr.doc);
  out.text = extract_text(pr.doc);
  out.doc = std::move(pr.doc);
  return out;
}

}  // namespace btui::html
