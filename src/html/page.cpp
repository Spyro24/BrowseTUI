#include "html/page.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "html/parser.hpp"
#include "html/text.hpp"
#include "image/art.hpp"
#include "image/decode.hpp"
#include "net/url.hpp"
#include "svg/svg.hpp"
#include "xml/xml.hpp"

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

std::string_view trim_view(std::string_view s) {
  while (!s.empty() && is_ascii_space(s.front())) s.remove_prefix(1);
  while (!s.empty() && is_ascii_space(s.back())) s.remove_suffix(1);
  return s;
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

bool has_utf8_bom(std::string_view s) {
  return s.size() >= 3 && static_cast<unsigned char>(s[0]) == 0xEF && static_cast<unsigned char>(s[1]) == 0xBB &&
         static_cast<unsigned char>(s[2]) == 0xBF;
}

void append_collapsed_text(std::string_view s, std::string& out) {
  size_t i = 0;
  while (i < s.size()) {
    if (is_ascii_space(s[i])) {
      ++i;
      continue;
    }
    size_t j = i;
    while (j < s.size() && !is_ascii_space(s[j])) ++j;
    if (!out.empty()) out.push_back(' ');
    out.append(s.substr(i, j - i));
    i = j;
  }
}

void append_xml_text(const xml::Node* n, std::string& out) {
  if (n == nullptr) return;
  if (n->type == xml::NodeType::Text) {
    append_collapsed_text(n->text, out);
    return;
  }
  if (n->type != xml::NodeType::Element) return;
  for (const auto& c : n->children) append_xml_text(c.get(), out);
}

const xml::Node* find_xml_title(const xml::Node* n) {
  if (n == nullptr || n->type != xml::NodeType::Element) return nullptr;
  if (n->name == "title") return n;
  for (const auto& c : n->children) {
    if (const xml::Node* t = find_xml_title(c.get())) return t;
  }
  return nullptr;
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

bool looks_like_svg(std::string_view body, std::string_view content_type) {
  std::string_view ct = content_type;
  const size_t semi = ct.find(';');
  if (semi != std::string_view::npos) ct = ct.substr(0, semi);
  const std::string mime = lower_trim(ct);
  if (mime == "image/svg+xml") return true;
  if (!mime.empty() && mime != "application/octet-stream") return false;

  size_t i = 0;
  if (has_utf8_bom(body)) i = 3;
  for (;;) {
    while (i < body.size() && is_ascii_space(body[i])) ++i;
    if (starts_with_ci(body, i, "<?xml")) {
      const size_t end = body.find("?>", i + 2);
      if (end == std::string_view::npos) return false;
      i = end + 2;
    } else if (body.compare(i, 4, "<!--") == 0) {
      const size_t end = body.find("-->", i + 4);
      if (end == std::string_view::npos) return false;
      i = end + 3;
    } else if (starts_with_ci(body, i, "<!doctype")) {
      // Skip the doctype, including an optional internal subset in [...].
      size_t j = i + 2;
      int bracket = 0;
      while (j < body.size()) {
        const char c = body[j];
        if (c == '[') ++bracket;
        else if (c == ']' && bracket > 0) --bracket;
        else if (c == '>' && bracket == 0) break;
        ++j;
      }
      if (j >= body.size()) return false;
      i = j + 1;
    } else {
      break;
    }
  }
  if (!starts_with_ci(body, i, "<svg")) return false;
  const size_t after = i + 4;
  return after == body.size() || tag_boundary(body[after]);
}

bool looks_like_image(std::string_view body, std::string_view content_type) {
  std::string_view ct = content_type;
  const size_t semi = ct.find(';');
  if (semi != std::string_view::npos) ct = ct.substr(0, semi);
  const std::string mime = lower_trim(ct);
  if (mime == "image/png" || mime == "image/gif" || mime == "image/jpeg" || mime == "image/jpg") return true;
  if (!mime.empty() && mime != "application/octet-stream") return false;
  return image::looks_like_png(body) || image::looks_like_gif(body) || image::looks_like_jpeg(body);
}

std::vector<std::string> collect_image_urls(const Document& doc, std::string_view document_url) {
  std::vector<std::string> out;
  if (doc.root == nullptr) return out;
  constexpr size_t kMaxImages = 256;
  constexpr size_t kMaxVisited = 200000;

  net::Url base;
  bool base_ok = false;
  if (const auto u = net::parse_url(document_url)) {
    base = *u;
    base_ok = true;
  }

  // The first <base href> in tree order sets the document base URL.
  std::vector<const Node*> stack;
  stack.push_back(doc.root.get());
  const Node* base_el = nullptr;
  size_t visited = 0;
  while (!stack.empty() && base_el == nullptr && visited < kMaxVisited) {
    const Node* n = stack.back();
    stack.pop_back();
    ++visited;
    if (n->type == NodeType::Fragment) continue;
    if (n->is_html("base") && n->attr("href") != nullptr) {
      base_el = n;
      break;
    }
    for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
      if (*it != nullptr) stack.push_back(it->get());
    }
  }
  if (base_el != nullptr) {
    std::string_view href = trim_view(*base_el->attr("href"));
    if (!href.empty()) {
      if (const auto u = net::parse_url(href, base_ok ? &base : nullptr)) {
        base = *u;
        base_ok = true;
      }
    }
  }

  stack.clear();
  stack.push_back(doc.root.get());
  visited = 0;
  while (!stack.empty() && out.size() < kMaxImages && visited < kMaxVisited) {
    const Node* n = stack.back();
    stack.pop_back();
    ++visited;
    // Template contents (a Fragment child) are not rendered; skip them.
    if (n->type == NodeType::Fragment) continue;
    const std::string* media_ref = nullptr;
    if (n->is_html("img")) media_ref = n->attr("src");
    else if (n->is_html("video")) media_ref = n->attr("poster");
    if (media_ref != nullptr) {
      const std::string_view sv = trim_view(*media_ref);
      if (!sv.empty() && !starts_with_ci(sv, 0, "data:") && !starts_with_ci(sv, 0, "javascript:") &&
          !starts_with_ci(sv, 0, "blob:")) {
        if (const auto u = net::parse_url(sv, base_ok ? &base : nullptr); u && u->is_http()) {
          std::string resolved = u->serialize();
          if (std::find(out.begin(), out.end(), resolved) == out.end()) out.push_back(std::move(resolved));
        }
      }
    }
    for (auto it = n->children.rbegin(); it != n->children.rend(); ++it) {
      if (*it != nullptr) stack.push_back(it->get());
    }
  }
  return out;
}

PageContent parse_page(std::string_view body, std::string_view content_type) {
  PageContent out;
  if (looks_like_image(body, content_type)) {
    out.is_image = true;
    auto img = std::make_shared<image::Image>();
    std::string err;
    if (image::decode_image(body, *img, err)) {
      out.text = image::render_braille(*img, 60);
      out.image = std::move(img);
    } else {
      out.image_error = err;
    }
    return out;
  }
  if (looks_like_svg(body, content_type)) {
    out.is_svg = true;
    out.charset = "UTF-8";
    std::string_view data = body;
    if (has_utf8_bom(data)) data.remove_prefix(3);
    const xml::Document xdoc = xml::parse(data);
    if (xdoc.root != nullptr) {
      out.title.clear();
      if (const xml::Node* title_el = find_xml_title(xdoc.root.get()); title_el != nullptr) {
        std::string t;
        append_xml_text(title_el, t);
        out.title = std::move(t);
      }
      out.text = svg::render_xml_document(xdoc.root.get(), 60);
    }
    return out;
  }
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
