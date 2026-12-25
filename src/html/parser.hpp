#pragma once

#include <string>
#include <string_view>

#include "html/dom.hpp"

namespace btui::html {

struct ParseOptions {
  // Scripting flag. With false (the default), <noscript> content is parsed as
  // ordinary markup; with true it is raw text (as in a script-enabled browser).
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

// Parses an HTML document from decoded UTF-8 text using the WHATWG tree
// construction rules: every insertion mode, the list of active formatting
// elements with reconstruction and the adoption agency algorithm, templates
// with their contents fragment and template insertion modes, tables with foster
// parenting and pending table text, framesets, quirks/limited-quirks doctype
// rules, and MathML/SVG foreign content with the case and attribute
// adjustments. Never throws; always returns a document whose root exists.
ParseResult parse_html(std::string utf8, const ParseOptions& opts = {});

// Parses an HTML fragment (innerHTML) with context element context_tag in
// namespace context_ns. The returned document has a synthetic <html> root;
// its children are the parsed fragment nodes.
ParseResult parse_fragment(std::string utf8, std::string_view context_tag, Namespace context_ns,
                           const ParseOptions& opts = {});

}  // namespace btui::html
