#pragma once

#include <string>
#include <string_view>

#include "image/png.hpp"

namespace btui::image {

// True when data starts with a JPEG SOI marker (FF D8).
bool looks_like_jpeg(std::string_view data);

// Decodes an 8-bit baseline sequential JPEG (SOF0) with 1 or 3 components
// (grayscale or YCbCr), arbitrary 4:2:0/4:2:2/4:4:4 sampling and restart
// markers. Progressive and arithmetic-coded JPEGs are rejected with a short
// error. Returns true on success; on failure out is left empty.
bool decode_jpeg(std::string_view data, Image& out, std::string& err);

}  // namespace btui::image
