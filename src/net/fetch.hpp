#pragma once

// Blocking script fetch driver: performs one Fetch API request with CORS
// enforcement (preflight, redirects, credentials checks and header filtering).
#include <cstddef>
#include <string>
#include <utility>
#include <vector>

#include "net/cors.hpp"
#include "net/url.hpp"

namespace btui::net {

struct FetchHeader {
  std::string name;
  std::string value;
};

enum class RedirectMode { Follow, Manual, Error };

struct FetchRequest {
  Url url;
  std::string method = "GET";
  std::vector<FetchHeader> headers;
  std::string body;
  bool has_body = false;
  CorsMode mode = CorsMode::Cors;
  CredentialsMode credentials = CredentialsMode::SameOrigin;
  RedirectMode redirect = RedirectMode::Follow;
  int connect_timeout_ms = 10000;
  int idle_timeout_ms = 15000;
  int total_timeout_ms = 15000;
  size_t max_body_bytes = 8u * 1024u * 1024u;
};

struct FetchResponse {
  bool ok = false;       // the fetch completed (even for HTTP error statuses)
  bool opaque = false;   // no-cors opaque response (status 0, no body/headers)
  bool opaque_redirect = false;  // redirect:'manual' opaque-redirect response
  bool redirected = false;       // at least one redirect was followed
  int status = 0;
  std::string status_text;
  Url url;
  std::vector<FetchHeader> headers;  // filtered for cross-origin responses
  std::string body;
  std::string error;     // network or CORS failure when !ok
};

// Executes req against document_url's origin. Redirects are followed up to
// 20 hops with a CORS check on each cross-origin hop.
FetchResponse perform_fetch(const FetchRequest& req, const Url& document_url);

}  // namespace btui::net
