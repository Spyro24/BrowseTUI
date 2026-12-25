#pragma once

#include <string>

#include "html/dom.hpp"

namespace btui::html {

// Visible text of a parsed document: the body's content with scripts, styles,
// embedded frames and templates dropped, whitespace collapsed (preserved inside
// <pre> and <textarea>), <br> as line breaks, block elements separated by blank
// lines, lists marked with bullets / numbers, tables as "cell | cell" rows and
// image alt text inlined. The result is UTF-8 ending with a newline unless empty.
std::string extract_text(const Document& doc);

// Visible text of a single node subtree as one collapsed line (used for table
// cells, titles and alt text). Empty when there is no text.
std::string text_content(const Node* node);

}  // namespace btui::html
