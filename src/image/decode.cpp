#include "image/decode.hpp"

#include <cstdint>
#include <vector>

#include "image/jpeg.hpp"

namespace btui::image {

namespace {

bool fail(std::string& err, const char* msg) {
  err = msg;
  return false;
}

char ascii_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

std::string lower_trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r')) {
    s.remove_suffix(1);
  }
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(ascii_lower(c));
  return out;
}

int hex_val(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

}  // namespace

bool decode_image(std::string_view data, Image& out, std::string& err) {
  if (looks_like_png(data)) return decode_png(data, out, err);
  if (looks_like_gif(data)) return decode_gif(data, out, err);
  if (looks_like_jpeg(data)) return decode_jpeg(data, out, err);
  out = Image{};
  return fail(err, "unknown image format");
}

bool decode_image_data_uri(std::string_view uri, Image& out, std::string& err) {
  out = Image{};
  err.clear();
  if (uri.size() < 5 || lower_trim(uri.substr(0, 5)) != "data:") return fail(err, "not a data URI");
  const size_t comma = uri.find(',');
  if (comma == std::string_view::npos) return fail(err, "malformed data URI");
  const std::string_view meta = uri.substr(5, comma - 5);
  const size_t semi = meta.find(';');
  const std::string type = lower_trim(meta.substr(0, semi == std::string_view::npos ? meta.size() : semi));
  if (type != "image/png" && type != "image/gif" && type != "image/jpeg" && type != "image/jpg")
    return fail(err, "not an image data URI");
  const bool base64 = lower_trim(meta).find("base64") != std::string::npos;
  const std::string_view payload = uri.substr(comma + 1);
  std::string bytes;
  if (base64) {
    std::vector<uint8_t> dec;
    if (!decode_base64(payload, dec)) return fail(err, "bad base64 data");
    bytes.assign(dec.begin(), dec.end());
  } else {
    bytes.reserve(payload.size());
    for (size_t i = 0; i < payload.size(); ++i) {
      const char c = payload[i];
      if (c == '%' && i + 2 < payload.size() && hex_val(payload[i + 1]) >= 0 && hex_val(payload[i + 2]) >= 0) {
        bytes.push_back(static_cast<char>((hex_val(payload[i + 1]) << 4) | hex_val(payload[i + 2])));
        i += 2;
      } else {
        bytes.push_back(c);
      }
    }
  }
  return decode_image(bytes, out, err);
}

}  // namespace btui::image
