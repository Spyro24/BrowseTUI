#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "html/charset.hpp"
#include "html/dom.hpp"
#include "image/decode.hpp"
#include "image/png.hpp"

namespace btui::html {

// One remote image subresource fetched for an HTML document, keyed by its
// resolved absolute URL.
struct ImageResource {
  std::shared_ptr<image::Image> image;  // decoded pixels when loading succeeded
  std::string error;                    // why it failed, when image is null
};

// Result of turning an HTTP body into something a browser can display.
struct PageContent {
  bool is_html = false;
  bool is_svg = false;    // standalone image/svg+xml (or sniffed <svg> document)
  bool is_image = false;  // standalone PNG/GIF (decoded into image when valid)
  std::shared_ptr<image::Image> image;  // decoded pixels when is_image and decoding succeeded
  std::string image_error;              // why the image failed to decode, when is_image and !image
  std::map<std::string, ImageResource> images;  // remote <img src> subresources (HTML only)
  std::map<std::string, std::string> stylesheets;  // remote CSS: absolute URL -> stylesheet text
  Document doc;         // parsed DOM when is_html; empty otherwise
  std::string text;     // visible text (HTML) or rendered text art (SVG braille/blocks, PNG/GIF braille); empty otherwise
  std::string title;    // <title> text when is_html/is_svg (may be empty)
  std::string charset;  // canonical name of the encoding used (HTML/SVG only)
};

// True when Content-Type names HTML/XHTML, or when it is missing/generic
// (empty or application/octet-stream) and the body starts like HTML markup
// (WHATWG "rules for identifying an unknown MIME type").
bool looks_like_html(std::string_view body, std::string_view content_type);

// True when Content-Type is image/svg+xml, or when it is missing/generic and
// the body starts like an SVG document (optional XML declaration, comments
// and DOCTYPE followed by an <svg> root element).
bool looks_like_svg(std::string_view body, std::string_view content_type);

// True when Content-Type is image/png or image/gif, or when it is
// missing/generic and the body starts with the PNG or GIF signature.
bool looks_like_image(std::string_view body, std::string_view content_type);

// Resolved absolute http(s) URLs of the <img src> elements in an HTML
// document, in tree order, deduplicated, resolved against document_url and
// the first <base href> when present. data:, javascript: and other non-http
// sources are skipped.
std::vector<std::string> collect_image_urls(const Document& doc, std::string_view document_url);

// Decodes and parses an HTML body: charset sniff (BOM, Content-Type charset,
// <meta> prescan, windows-1252 fallback), a single re-decode + reparse when a
// <meta> charset found in the document disagrees with a tentative sniff, DOM
// parse, visible-text and title extraction. SVG documents (image/svg+xml or
// sniffed) are XML-parsed and rendered to text-symbol art (braille / full
// blocks, with <text> overlaid as characters) into text/title with is_svg set.
// PNG/GIF bodies (image/png, image/gif or sniffed) are decoded with btui's own
// decoders into image (and braille art into text) with is_image set. Other
// bodies leave every flag false (and all other fields empty); the caller keeps
// the raw bytes. Remote images are not fetched here; see collect_image_urls.
PageContent parse_page(std::string_view body, std::string_view content_type);

}  // namespace btui::html
