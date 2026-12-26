#pragma once

#include <string>
#include <string_view>

#include "image/gif.hpp"
#include "image/jpeg.hpp"
#include "image/png.hpp"

namespace btui::image {

// Decodes a PNG or GIF file chosen by its signature.
bool decode_image(std::string_view data, Image& out, std::string& err);

// Decodes a "data:image/png[;base64],..." or "data:image/gif[;base64],..."
// URI (base64 or percent-encoded payload) into out.
bool decode_image_data_uri(std::string_view uri, Image& out, std::string& err);

}  // namespace btui::image
