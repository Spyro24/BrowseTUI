#pragma once

#include <string>

namespace btui::xml { struct Node; }
namespace btui::html { struct Node; }

namespace btui::svg {

// Renders an SVG document (root <svg> element from the XML parser) as
// monochrome text art using Unicode braille cells (2x4 dots per cell) and
// full blocks for solid cells. Text elements are overlaid as literal
// characters. max_cols bounds the output width (default 60).
std::string render_xml(const xml::Node& root, int max_cols = 60);

// Same renderer for an <svg> subtree parsed by the HTML parser. Returns an
// empty string when the subtree has no visible drawing.
std::string render_html(const html::Node& svg_root, int max_cols = 60);

// Finds the root <svg> element in an XML document and renders it; empty when
// there is no SVG root.
std::string render_xml_document(const xml::Node* document_root, int max_cols = 60);

}  // namespace btui::svg
