#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/error.hpp"
#include "net/url.hpp"

namespace btui::net {

struct RequestOptions {
  int connect_timeout_ms = 10000;
  int idle_timeout_ms = 15000;   // longest wait for any single read/write
  int total_timeout_ms = 30000;  // the whole fetch, redirects included
  size_t max_header_bytes = 64 * 1024;
  size_t max_body_bytes = 8 * 1024 * 1024;  // applies to wire and decoded body
  int max_redirects = 10;
  bool follow_redirects = true;
  // Send matching cookies from the process cookie jar and store Set-Cookie
  // headers from each response (including redirects).
  bool use_cookies = true;
  std::string user_agent = "btui/0.0.1";
  std::string accept_language = "en-US,en;q=0.9";
  // Request method (default "GET"), request body and its Content-Type.
  // Any method token is sent as given; GET/HEAD requests never carry a body,
  // POST/PUT/PATCH carry one even when empty, and OPTIONS/DELETE carry one
  // when has_body is set or body is non-empty.
  // Redirects: 303 always becomes a bodyless GET; 301/302 become GET for
  // POST as browsers do; 307/308 resend the method and body.
  std::string method = "GET";
  std::string body;
  bool has_body = false;
  std::string content_type = "application/x-www-form-urlencoded";
  // Extra request headers in addition to the defaults. Names that would
  // conflict with framing or the Host header are ignored; Content-Type,
  // Accept, Accept-Language and User-Agent override the defaults of the
  // same name (an empty Accept-Language omits the header).
  std::vector<std::pair<std::string, std::string>> headers;
};

struct Response {
  int status = 0;
  std::string reason;
  std::string http_version;
  std::vector<std::pair<std::string, std::string>> headers;  // names lowercased
  std::string body;       // decoded (chunked + content decoding)
  size_t wire_bytes = 0;  // raw body bytes after chunk decoding, before decompression
  Url url;                // final URL after redirects
  std::vector<std::pair<int, std::string>> redirects;  // (status, absolute target)

  // First header with this name (case-insensitive; name should be lowercase).
  const std::string* header(std::string_view name) const;
  std::string header_or(std::string_view name, std::string_view fallback) const;
};

// Blocking HTTP/1.1 client: GET over TCP or TLS, redirects, chunked transfer,
// gzip/deflate content decoding, timeouts, size caps and an error taxonomy.
class HttpClient {
 public:
  // Parses url (must be absolute) and fetches it.
  Result<Response> get(std::string_view url, const RequestOptions& opts = {});
  // POSTs body (application/x-www-form-urlencoded unless content_type is set).
  Result<Response> post(std::string_view url, std::string body, std::string_view content_type = "application/x-www-form-urlencoded",
                        RequestOptions opts = {});
  Result<Response> fetch(const Url& url, const RequestOptions& opts = {});
};

// Process cookie jar helpers shared by HTTP loading, Fetch and document.cookie.
std::string cookie_header_for_url(const Url& req);
void store_cookie_string(std::string_view raw, const Url& req);
void clear_cookie_jar();

}  // namespace btui::net
