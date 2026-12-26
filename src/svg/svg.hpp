#pragma once

#include <string>
#include <string_view>

namespace btui::xml { struct Node; }
namespace btui::image { struct Image; }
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

// Cheap sniff for an SVG document body (leading XML declaration/comments and
// a root <svg> element; byte-order mark allowed).
bool looks_like_svg(std::string_view data);

// Rasterizes an SVG document into RGBA pixels using its fill/stroke colours.
// The output size follows the root width/height attributes or viewBox (capped
// at 512px on the longest side, preserving aspect ratio). Returns false when
// data is not an SVG or draws nothing.
bool decode_image(std::string_view data, image::Image& out, std::string& err);

}  // namespace btui::svg
