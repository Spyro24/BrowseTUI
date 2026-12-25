#pragma once

#include <string>
#include <string_view>

#include "html/charset.hpp"
#include "html/dom.hpp"

namespace btui::html {

// Result of turning an HTTP body into something a browser can display.
struct PageContent {
  bool is_html = false;
  Document doc;         // parsed DOM when is_html; empty otherwise
  std::string text;     // visible text when is_html; empty otherwise
  std::string title;    // <title> text when is_html (may be empty)
  std::string charset;  // canonical name of the encoding used (HTML only)
};

// True when Content-Type names HTML/XHTML, or when it is missing/generic
// (empty or application/octet-stream) and the body starts like HTML markup
// (WHATWG "rules for identifying an unknown MIME type").
bool looks_like_html(std::string_view body, std::string_view content_type);

// Decodes and parses an HTML body: charset sniff (BOM, Content-Type charset,
// <meta> prescan, windows-1252 fallback), a single re-decode + reparse when a
// <meta> charset found in the document disagrees with a tentative sniff, DOM
// parse, visible-text and title extraction. is_html is false (and all other
// fields empty) when the body is not HTML; the caller keeps the raw bytes.
PageContent parse_page(std::string_view body, std::string_view content_type);

}  // namespace btui::html
