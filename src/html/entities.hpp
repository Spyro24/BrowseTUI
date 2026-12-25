#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace btui::html {

// Tries to decode a named character reference starting right after '&'.
// rest is the input following '&'. On success, consumed is set to the number
// of bytes of the name (including any trailing ';') and the replacement text
// is appended to out. With in_attribute, legacy names without ';' that are
// followed by [A-Za-z0-9=] are not decoded (HTML attribute-value rule).
bool decode_named_ref(std::string_view rest, bool in_attribute, size_t& consumed, std::string& out);

// Decodes a numeric character reference starting right after "&#". consumed
// counts the bytes consumed after "&#". Out-of-range values, surrogates and
// zero become U+FFFD; 0x80..0x9F use the windows-1252 replacement table.
bool decode_numeric_ref(std::string_view rest, size_t& consumed, std::string& out);

// Appends one code point as UTF-8 (surrogates and values above U+10FFFF are
// replaced by U+FFFD).
void append_code_point(std::string& out, char32_t cp);

}  // namespace btui::html
