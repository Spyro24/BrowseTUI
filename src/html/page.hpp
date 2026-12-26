#pragma once

#include <memory>
#include <string>
#include <string_view>

#include "html/charset.hpp"
#include "html/dom.hpp"
#include "image/png.hpp"

namespace btui::html {

// Result of turning an HTTP body into something a browser can display.
struct PageContent {
  bool is_html = false;
  bool is_svg = false;  // standalone image/svg+xml (or sniffed <svg> document)
  bool is_png = false;  // standalone image/png (decoded into image when valid)
  std::shared_ptr<image::Image> image;  // decoded pixels when is_png and decoding succeeded
  std::string image_error;              // why a PNG failed to decode, when is_png and !image
  Document doc;         // parsed DOM when is_html; empty otherwise
  std::string text;     // visible text (HTML) or rendered text art (SVG braille/blocks, PNG braille); empty otherwise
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

// True when Content-Type is image/png, or when it is missing/generic and the
// body starts with the PNG signature.
bool looks_like_png(std::string_view body, std::string_view content_type);

// Decodes and parses an HTML body: charset sniff (BOM, Content-Type charset,
// <meta> prescan, windows-1252 fallback), a single re-decode + reparse when a
// <meta> charset found in the document disagrees with a tentative sniff, DOM
// parse, visible-text and title extraction. SVG documents (image/svg+xml or
// sniffed) are XML-parsed and rendered to text-symbol art (braille / full
// blocks, with <text> overlaid as characters) into text/title with is_svg set.
// Both flags are false (and all other fields empty) when the body is neither;
// the caller keeps the raw bytes.
PageContent parse_page(std::string_view body, std::string_view content_type);

}  // namespace btui::html
