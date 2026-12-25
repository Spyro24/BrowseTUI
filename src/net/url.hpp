#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace btui::net {

// A parsed absolute URL (WHATWG-style for the parts btui needs).
struct Url {
  std::string scheme;    // lowercase
  std::string username;  // percent-encoded as in the input
  std::string password;
  std::string host;      // lowercase ASCII / IPv4 / IPv6 literal without brackets
  bool ipv6 = false;
  bool has_port = false;
  uint16_t port = 0;
  std::string path;      // starts with '/' for special schemes; "" for opaque paths
  std::string query;
  bool has_query = false;
  std::string fragment;
  bool has_fragment = false;

  bool valid() const { return !scheme.empty(); }
  bool is_special() const;  // http, https, ws, wss, ftp, file
  bool is_http() const;     // http or https
  uint16_t default_port() const;
  uint16_t effective_port() const;      // explicit port or the scheme default
  std::string host_serialized() const;  // host, bracketed when IPv6
  std::string host_header() const;      // host[:port] with the default port omitted
  std::string authority() const;        // [userinfo@]host[:port]
  std::string origin() const;           // scheme://host[:port]
  std::string path_query() const;       // /path[?query]
  std::string serialize(bool with_fragment = true) const;  // href
};

// Parses input, resolving relative references against base when given.
// Returns std::nullopt and fills err (when not null) on failure.
std::optional<Url> parse_url(std::string_view input, const Url* base = nullptr, std::string* err = nullptr);

// True for hosts that are IP literals (IPv4 like 127.0.0.1, IPv6 like ::1).
bool host_is_ip(std::string_view host);

// Punycode/IDNA-lite conversion of a host name ("bücher.example" ->
// "xn--bcher-kva.example"). UTS #46 mapping is deliberately minimal for now
// (ASCII + Latin-1 lowercasing); returns false on invalid labels.
bool idna_to_ascii(std::string_view host, std::string& out);

// Percent-encoding helpers. percent_encode escapes C0 controls, non-ASCII
// bytes and the characters in extra_chars; percent_decode decodes %XX.
std::string percent_encode(std::string_view s, std::string_view extra_chars);
std::string percent_decode(std::string_view s);

}  // namespace btui::net
