#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace btui::image {

// A decoded image as straight-alpha RGBA8 pixels, row-major from the top.
struct Image {
  int width = 0;
  int height = 0;
  std::vector<uint8_t> rgba;  // width * height * 4 bytes

  bool empty() const { return width <= 0 || height <= 0; }
};

// Limits enforced by the decoder so a hostile file cannot exhaust memory.
constexpr int kMaxDimension = 8192;
constexpr size_t kMaxPixels = 16u * 1024u * 1024u;

// True when data starts with the 8-byte PNG signature.
bool looks_like_png(std::string_view data);

// Decodes a complete PNG file (all colour types and bit depths, palettes,
// transparency and Adam7 interlacing). Returns true on success; on failure
// out is left empty and err holds a short reason.
bool decode_png(std::string_view data, Image& out, std::string& err);

// Decodes a "data:image/png[;base64],..." URI into out.
bool decode_png_data_uri(std::string_view uri, Image& out, std::string& err);

// Base64 decoder used for data: URIs. Whitespace is ignored; returns false on
// any character outside the alphabet or on a truncated group.
bool decode_base64(std::string_view in, std::vector<uint8_t>& out);

}  // namespace btui::image
