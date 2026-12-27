#pragma once

// Cross-Origin Resource Sharing (Fetch Standard) checks shared by the
// script fetch driver and the unit tests.

#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/url.hpp"

namespace btui::net {

enum class CorsMode { SameOrigin, Cors, NoCors };
enum class CredentialsMode { Omit, SameOrigin, Include };

// Serialized origin for a document URL ("scheme://host[:port]"), or "null"
// when the URL has an opaque origin (non-http(s) or invalid).
std::string origin_of(const Url& url);

// True when both URLs are http(s) with the same serialized origin.
bool same_origin(const Url& a, const Url& b);

// CORS-safelisted method (GET, HEAD, POST).
bool is_cors_safelisted_method(std::string_view method);

// True when the (name, value) request header does not trigger a preflight.
bool is_cors_safelisted_request_header(std::string_view name, std::string_view value);

// Request headers the browser controls and script may not set.
bool is_forbidden_request_header(std::string_view name);

// True when the response header is exposed to script without
// Access-Control-Expose-Headers.
bool is_cors_safelisted_response_header(std::string_view name);

// True when a request with this method/headers needs a CORS preflight.
bool needs_preflight(std::string_view method,
                     const std::vector<std::pair<std::string, std::string>>& headers);

// Names (lowercased) of headers that are not CORS-safelisted.
std::vector<std::string> non_safelisted_header_names(
    const std::vector<std::pair<std::string, std::string>>& headers);

// Validates the CORS response headers for a cross-origin fetch response.
// Returns an empty string when allowed, otherwise a reason.
std::string check_cors_response(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include);

// Validates an OPTIONS preflight response (ACAO/ACAC plus ACAM/ACAH).
std::string check_cors_preflight(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include,
    const std::string& method, const std::vector<std::string>& header_names);

// Response headers visible to script for a cross-origin response.
std::vector<std::pair<std::string, std::string>> cors_exposed_headers(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include);

}  // namespace btui::net
