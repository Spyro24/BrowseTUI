#pragma once

#include <string>
#include <string_view>

#include "html/dom.hpp"

namespace btui::html {

struct ParseOptions {
  // Scripting flag. With false (the default), <noscript> content is parsed as
  // ordinary markup and <script> is still tokenized as raw text either way.
  bool scripting = false;
};

struct ParseResult {
  Document doc;
  // First valid charset label advertised by a <meta charset> or
  // <meta http-equiv="content-type"> in the head ("" if none). The caller can
  // compare it with the encoding it decoded with and reparse once when it
  // differs (HTML "change the encoding" rule for tentatively sniffed input).
  std::string meta_charset;
};

// Parses an HTML document from decoded UTF-8 text. Simplified WHATWG tree
// construction: implicit html/head/body, void elements, implied end tags,
// table structure with implicit tbody, foster parenting for misplaced table
// content, RCDATA/RAWTEXT/script/plaintext elements, basic SVG/MathML foreign
// content, character references, comments and DOCTYPE (quirks flag).
// Never throws; always returns a document whose root exists.
ParseResult parse_html(std::string utf8, const ParseOptions& opts = {});

}  // namespace btui::html
