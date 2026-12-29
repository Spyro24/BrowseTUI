#include "net/fetch.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/http1.hpp"
#include "net/text.hpp"

namespace btui::net {
namespace {

std::string normalize_method(const std::string& raw) {
  if (raw.empty()) return "GET";
  const std::string up = upper_ascii(raw);
  if (up == "DELETE" || up == "GET" || up == "HEAD" || up == "OPTIONS" || up == "POST" ||
      up == "PUT") {
    return up;
  }
  return raw;
}

bool valid_method(const std::string& m) {
  if (m.empty()) return false;
  static constexpr std::string_view kExtra = "!#$%&'*+-.^_`|~";
  for (char ch : m) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) continue;
    if (kExtra.find(ch) != std::string_view::npos) continue;
    return false;
  }
  return true;
}

bool forbidden_response_header(std::string_view name) {
  return ieq(name, "set-cookie") || ieq(name, "set-cookie2");
}

}  // namespace

FetchResponse perform_fetch(const FetchRequest& req, const Url& document_url) {
  FetchResponse out;
  out.url = req.url;

  const std::string method = normalize_method(req.method);
  if (!valid_method(method)) {
    out.error = "Invalid request method";
    return out;
  }
  if (!req.url.is_http() || req.url.host.empty()) {
    out.error = "URL scheme \"" + req.url.scheme + "\" is not supported";
    return out;
  }
  if (req.has_body && (method == "GET" || method == "HEAD")) {
    out.error = "Request with GET/HEAD method cannot have body";
    return out;
  }
  if (document_url.is_http() && req.mode == CorsMode::SameOrigin &&
      !same_origin(document_url, req.url)) {
    out.error = "Request mode is \"same-origin\" but the request URL's origin differs";
    return out;
  }
  const bool doc_is_http = document_url.is_http() && !document_url.host.empty();
  const std::string origin = origin_of(document_url);
  const bool credentials_include = req.credentials == CredentialsMode::Include;

  // Filter user headers and drop anything the browser controls.
  std::vector<FetchHeader> headers;
  for (const FetchHeader& h : req.headers) {
    if (h.name.empty()) continue;
    if (h.name.find('\r') != std::string::npos || h.name.find('\n') != std::string::npos ||
        h.value.find('\r') != std::string::npos || h.value.find('\n') != std::string::npos) {
      continue;
    }
    if (is_forbidden_request_header(h.name) || ieq(h.name, "accept-encoding")) continue;
    if (ieq(h.name, "access-control-request-method") ||
        ieq(h.name, "access-control-request-headers")) {
      continue;
    }
    headers.push_back(h);
  }
  bool has_content_type = false;
  for (const FetchHeader& h : headers) {
    if (ieq(h.name, "content-type")) has_content_type = true;
  }
  if (req.has_body && !has_content_type) {
    // Fetch's default for a string body; safelisted for CORS.
    headers.push_back(FetchHeader{"Content-Type", "text/plain;charset=UTF-8"});
    has_content_type = true;
  }

  if (req.mode == CorsMode::NoCors) {
    if (!is_cors_safelisted_method(method)) {
      out.error = "Method " + method + " is not allowed in no-cors mode";
      return out;
    }
    std::vector<FetchHeader> kept;
    for (const FetchHeader& h : headers) {
      if (is_cors_safelisted_request_header(h.name, h.value)) kept.push_back(h);
    }
    headers = std::move(kept);
  }

  Url current = req.url;
  current.fragment.clear();
  current.has_fragment = false;
  std::string cur_method = method;
  std::string cur_body = req.has_body ? req.body : std::string();
  int redirect_count = 0;
  bool redirected = false;

  for (;;) {
    const bool hop_same = doc_is_http && same_origin(document_url, current);
    const bool cross_origin = !hop_same;
    if (req.mode == CorsMode::SameOrigin && cross_origin) {
      out.error = "Request mode is \"same-origin\" but the request URL's origin differs";
      return out;
    }
    const bool cors_check = req.mode == CorsMode::Cors && cross_origin;

    // CORS preflight for non-safelisted methods or headers.
    const auto header_pairs = [&headers]() {
      std::vector<std::pair<std::string, std::string>> pairs;
      pairs.reserve(headers.size());
      for (const FetchHeader& h : headers) pairs.emplace_back(h.name, h.value);
      return pairs;
    };
    if (cors_check && needs_preflight(cur_method, header_pairs())) {
      const std::vector<std::string> unsafe_headers = non_safelisted_header_names(header_pairs());
      RequestOptions po;
      po.method = "OPTIONS";
      po.follow_redirects = false;
      po.use_cookies = false;
      po.connect_timeout_ms = req.connect_timeout_ms;
      po.idle_timeout_ms = req.idle_timeout_ms;
      po.total_timeout_ms = req.total_timeout_ms;
      po.max_body_bytes = 64u * 1024u;
      po.headers.emplace_back("Origin", origin);
      po.headers.emplace_back("Access-Control-Request-Method", cur_method);
      if (!unsafe_headers.empty()) {
        std::string list;
        for (size_t i = 0; i < unsafe_headers.size(); ++i) {
          if (i > 0) list += ", ";
          list += unsafe_headers[i];
        }
        po.headers.emplace_back("Access-Control-Request-Headers", list);
      }
      HttpClient preflight_client;
      const auto pres = preflight_client.fetch(current, po);
      if (!pres) {
        out.error = "CORS preflight network error: " +
                    (pres.error().message.empty() ? std::string("fetch failed") : pres.error().message);
        return out;
      }
      if (pres->status < 200 || pres->status >= 300) {
        out.error = "CORS preflight failed with HTTP " + std::to_string(pres->status);
        return out;
      }
      const std::string reason = check_cors_preflight(pres->headers, origin, credentials_include,
                                                      cur_method, unsafe_headers);
      if (!reason.empty()) {
        out.error = "CORS preflight failed: " + reason;
        return out;
      }
    }

    RequestOptions ro;
    ro.method = cur_method;
    ro.follow_redirects = false;
    ro.connect_timeout_ms = req.connect_timeout_ms;
    ro.idle_timeout_ms = req.idle_timeout_ms;
    ro.total_timeout_ms = req.total_timeout_ms;
    ro.max_body_bytes = req.max_body_bytes;
    ro.body = cur_body;
    ro.has_body = req.has_body || !cur_body.empty();
    ro.use_cookies = req.credentials == CredentialsMode::Include ||
                     (req.credentials == CredentialsMode::SameOrigin && doc_is_http &&
                      same_origin(document_url, current));
    for (const FetchHeader& h : headers) ro.headers.emplace_back(h.name, h.value);
    if (cross_origin) ro.headers.emplace_back("Origin", origin);

    HttpClient client;
    const auto res = client.fetch(current, ro);
    if (!res) {
      out.error = res.error().message.empty() ? std::string("Failed to fetch") : res.error().message;
      return out;
    }

    // Redirects: CORS-check the redirect response on cross-origin hops, then
    // follow with the Fetch method/body rewrite rules.
    const std::string* location = res->header("location");
    const bool is_redirect = (res->status == 301 || res->status == 302 || res->status == 303 ||
                              res->status == 307 || res->status == 308) &&
                             location != nullptr && !location->empty();
    if (is_redirect) {
      if (cors_check) {
        const std::string reason = check_cors_response(res->headers, origin, credentials_include);
        if (!reason.empty()) {
          out.error = "CORS failed: " + reason;
          return out;
        }
      }
      if (req.redirect == RedirectMode::Error) {
        out.error = "Redirect failed";
        return out;
      }
      if (req.redirect == RedirectMode::Manual) {
        out.ok = true;
        out.opaque = true;
        out.opaque_redirect = true;
        out.status = 0;
        out.status_text.clear();
        out.url = Url{};
        out.headers.clear();
        out.body.clear();
        return out;
      }
      if (redirect_count >= 20) {
        out.error = "Too many redirects";
        return out;
      }
      std::string lerr;
      const auto target = parse_url(*location, &current, &lerr);
      if (!target) {
        out.error = "Invalid redirect URL: " + lerr;
        return out;
      }
      ++redirect_count;
      redirected = true;
      const bool host_changed = !ieq(current.scheme, target->scheme) ||
                                !ieq(current.host, target->host) ||
                                current.effective_port() != target->effective_port();
      current = *target;
      current.fragment.clear();
      current.has_fragment = false;
      if (res->status == 303 ||
          ((res->status == 301 || res->status == 302) && ieq(cur_method, "POST"))) {
        if (cur_method != "GET" && cur_method != "HEAD") {
          cur_method = "GET";
          cur_body.clear();
          headers.erase(std::remove_if(headers.begin(), headers.end(),
                                       [](const FetchHeader& h) {
                                         return ieq(h.name, "content-type") ||
                                                ieq(h.name, "content-language");
                                       }),
                        headers.end());
        }
      }
      if (host_changed) {
        headers.erase(std::remove_if(headers.begin(), headers.end(),
                                     [](const FetchHeader& h) {
                                       return ieq(h.name, "authorization") ||
                                              ieq(h.name, "proxy-authorization") ||
                                              ieq(h.name, "cookie");
                                     }),
                      headers.end());
      }
      continue;
    }

    // Final response.
    if (req.mode == CorsMode::NoCors && cross_origin) {
      out.ok = true;
      out.opaque = true;
      out.status = 0;
      out.status_text.clear();
      out.url = current;
      out.redirected = redirected;
      out.headers.clear();
      out.body.clear();
      return out;
    }
    if (cors_check) {
      const std::string reason = check_cors_response(res->headers, origin, credentials_include);
      if (!reason.empty()) {
        out.error = "CORS failed: " + reason;
        return out;
      }
      for (const auto& kv : cors_exposed_headers(res->headers, origin, credentials_include)) {
        if (!forbidden_response_header(kv.first)) {
          out.headers.push_back(FetchHeader{kv.first, kv.second});
        }
      }
    } else {
      for (const auto& kv : res->headers) {
        if (!forbidden_response_header(kv.first)) {
          out.headers.push_back(FetchHeader{kv.first, kv.second});
        }
      }
    }
    out.ok = true;
    out.status = res->status;
    out.status_text = res->reason;
    out.url = current;
    out.redirected = redirected;
    out.body = res->body;
    return out;
  }
}

}  // namespace btui::net
