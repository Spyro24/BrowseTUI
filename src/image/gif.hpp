#pragma once

#include <string>
#include <string_view>

#include "image/png.hpp"

namespace btui::image {

// True when data starts with the GIF87a or GIF89a signature.
bool looks_like_gif(std::string_view data);

// Decodes the first frame of a GIF87a/GIF89a file (global or local colour
// table, LZW, transparency, interlacing) onto the logical screen as straight
// RGBA8; untouched pixels stay fully transparent. Later frames are ignored.
// Returns true on success; on failure out is left empty and err holds a short
// reason.
bool decode_gif(std::string_view data, Image& out, std::string& err);

}  // namespace btui::image
