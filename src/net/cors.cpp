#include "net/cors.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace btui::net {
namespace {

char ascii_lower(char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool ieq(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (ascii_lower(a[i]) != ascii_lower(b[i])) return false;
  }
  return true;
}

std::string lower(std::string_view s) {
  std::string out;
  out.reserve(s.size());
  for (char c : s) out.push_back(ascii_lower(c));
  return out;
}

std::string_view trim(std::string_view s) {
  while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' ||
                        s.front() == '\n')) {
    s.remove_prefix(1);
  }
  while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' ||
                        s.back() == '\n')) {
    s.remove_suffix(1);
  }
  return s;
}

std::vector<std::string> split_list(std::string_view value) {
  std::vector<std::string> out;
  size_t start = 0;
  while (start <= value.size()) {
    size_t comma = value.find(',', start);
    std::string_view item = comma == std::string_view::npos
                                ? value.substr(start)
                                : value.substr(start, comma - start);
    item = trim(item);
    if (!item.empty()) out.emplace_back(item);
    if (comma == std::string_view::npos) break;
    start = comma + 1;
  }
  return out;
}

std::vector<std::string> header_values(
    const std::vector<std::pair<std::string, std::string>>& headers,
    std::string_view name) {
  std::vector<std::string> out;
  for (const auto& kv : headers) {
    if (ieq(kv.first, name)) out.push_back(kv.second);
  }
  return out;
}

bool has_header_value(const std::vector<std::pair<std::string, std::string>>& headers,
                      std::string_view name, std::string_view value) {
  for (const auto& v : header_values(headers, name)) {
    if (ieq(trim(v), value)) return true;
  }
  return false;
}

// CORS-unsafe request-header bytes: C0 controls other than tab, DEL, and the
// characters "():<>?@[\]{}.
bool has_unsafe_header_byte(std::string_view value) {
  static constexpr std::string_view kUnsafe = "\"():<>?@[\\]{}";
  for (char ch : value) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if ((c < 0x20 && c != '\t') || c == 0x7F) return true;
    if (c < 0x7F && kUnsafe.find(ch) != std::string_view::npos) return true;
  }
  return false;
}

bool language_value_ok(std::string_view value) {
  for (char c : value) {
    const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
                    (c >= 'A' && c <= 'Z') || c == ' ' || c == '*' || c == ',' ||
                    c == '-' || c == '.' || c == ';' || c == '=';
    if (!ok) return false;
  }
  return true;
}

bool content_type_safelisted(std::string_view value) {
  if (has_unsafe_header_byte(value)) return false;
  const size_t semi = value.find(';');
  const std::string_view essence = trim(semi == std::string_view::npos ? value
                                                                       : value.substr(0, semi));
  return ieq(essence, "application/x-www-form-urlencoded") ||
         ieq(essence, "multipart/form-data") || ieq(essence, "text/plain");
}

bool range_safelisted(std::string_view value) {
  // A single byte range: "bytes=N-M", "bytes=N-", or "bytes=-N".
  if (value.size() < 8) return false;
  if (!ieq(value.substr(0, 6), "bytes=")) return false;
  const std::string_view r = value.substr(6);
  if (r.find(',') != std::string_view::npos) return false;
  const size_t dash = r.find('-');
  if (dash == std::string_view::npos || r.find('-', dash + 1) != std::string_view::npos) return false;
  const std::string_view a = r.substr(0, dash);
  const std::string_view b = r.substr(dash + 1);
  if (a.empty() && b.empty()) return false;
  for (char c : a) if (c < '0' || c > '9') return false;
  for (char c : b) if (c < '0' || c > '9') return false;
  return true;
}

bool origin_allowed(const std::vector<std::pair<std::string, std::string>>& headers,
                    const std::string& origin, bool credentials_include) {
  const auto values = header_values(headers, "access-control-allow-origin");
  for (const std::string& raw : values) {
    const std::string_view v = trim(raw);
    if (v == origin && !origin.empty()) return true;
    if (!credentials_include && v == "*") return true;
  }
  return false;
}

}  // namespace

std::string origin_of(const Url& url) {
  if (!url.is_http() || url.host.empty()) return "null";
  return url.origin();
}

bool same_origin(const Url& a, const Url& b) {
  if (!a.is_http() || !b.is_http()) return false;
  if (a.host.empty() || b.host.empty()) return false;
  return a.scheme == b.scheme && a.host == b.host && a.effective_port() == b.effective_port();
}

bool is_cors_safelisted_method(std::string_view method) {
  return method == "GET" || method == "HEAD" || method == "POST";
}

bool is_forbidden_request_header(std::string_view name) {
  const std::string n = lower(trim(name));
  static constexpr std::string_view kExact[] = {
      "accept-charset", "accept-encoding", "access-control-request-headers",
      "access-control-request-method", "connection", "content-length", "cookie",
      "cookie2", "date", "dnt", "expect", "host", "keep-alive", "origin",
      "referer", "te", "trailer", "transfer-encoding", "upgrade", "via"};
  for (const auto h : kExact) {
    if (n == h) return true;
  }
  return n.rfind("proxy-", 0) == 0 || n.rfind("sec-", 0) == 0;
}

bool is_cors_safelisted_request_header(std::string_view name, std::string_view value) {
  const std::string n = lower(trim(name));
  if (n == "accept") {
    if (has_unsafe_header_byte(value)) return false;
    // Accept also forbids tab.
    return value.find('\t') == std::string_view::npos;
  }
  if (n == "accept-language" || n == "content-language") return language_value_ok(value);
  if (n == "content-type") return content_type_safelisted(value);
  if (n == "range") return range_safelisted(value);
  return false;
}

bool is_cors_safelisted_response_header(std::string_view name) {
  const std::string n = lower(trim(name));
  return n == "cache-control" || n == "content-language" || n == "content-length" ||
         n == "content-type" || n == "expires" || n == "last-modified" || n == "pragma";
}

bool needs_preflight(std::string_view method,
                     const std::vector<std::pair<std::string, std::string>>& headers) {
  if (!is_cors_safelisted_method(method)) return true;
  for (const auto& kv : headers) {
    if (is_forbidden_request_header(kv.first)) continue;
    if (!is_cors_safelisted_request_header(kv.first, kv.second)) return true;
  }
  return false;
}

std::vector<std::string> non_safelisted_header_names(
    const std::vector<std::pair<std::string, std::string>>& headers) {
  std::vector<std::string> out;
  for (const auto& kv : headers) {
    if (is_forbidden_request_header(kv.first)) continue;
    if (is_cors_safelisted_request_header(kv.first, kv.second)) continue;
    const std::string n = lower(trim(kv.first));
    if (std::find(out.begin(), out.end(), n) == out.end()) out.push_back(n);
  }
  std::sort(out.begin(), out.end());
  return out;
}

std::string check_cors_response(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include) {
  if (!origin_allowed(response_headers, request_origin, credentials_include)) {
    return "No 'Access-Control-Allow-Origin' header is present on the requested resource";
  }
  if (credentials_include &&
      !has_header_value(response_headers, "access-control-allow-credentials", "true")) {
    return "Credentials mode is 'include' but 'Access-Control-Allow-Credentials' is not 'true'";
  }
  return "";
}

std::string check_cors_preflight(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include,
    const std::string& method, const std::vector<std::string>& header_names) {
  std::string reason = check_cors_response(response_headers, request_origin, credentials_include);
  if (!reason.empty()) return reason;
  bool method_ok = false;
  for (const std::string& raw : header_values(response_headers, "access-control-allow-methods")) {
    for (const std::string& m : split_list(raw)) {
      if (m == method) {
        method_ok = true;
        break;
      }
    }
    if (method_ok) break;
  }
  if (!method_ok) {
    return "Method " + method + " is not allowed by Access-Control-Allow-Methods";
  }
  if (!header_names.empty()) {
    std::vector<std::string> allowed;
    for (const std::string& raw : header_values(response_headers, "access-control-allow-headers")) {
      for (const std::string& h : split_list(raw)) allowed.push_back(lower(h));
    }
    const bool wildcard = !credentials_include &&
                          std::find(allowed.begin(), allowed.end(), "*") != allowed.end();
    if (!wildcard) {
      for (const std::string& want : header_names) {
        const std::string w = lower(want);
        if (std::find(allowed.begin(), allowed.end(), w) == allowed.end()) {
          return "Request header " + want + " is not allowed by Access-Control-Allow-Headers";
        }
      }
    }
  }
  return "";
}

std::vector<std::pair<std::string, std::string>> cors_exposed_headers(
    const std::vector<std::pair<std::string, std::string>>& response_headers,
    const std::string& request_origin, bool credentials_include) {
  (void)request_origin;
  std::vector<std::string> extra;
  bool wildcard = false;
  for (const std::string& raw : header_values(response_headers, "access-control-expose-headers")) {
    for (const std::string& h : split_list(raw)) {
      if (h == "*") {
        if (!credentials_include) wildcard = true;
      } else {
        extra.push_back(lower(h));
      }
    }
  }
  std::vector<std::pair<std::string, std::string>> out;
  for (const auto& kv : response_headers) {
    const std::string n = lower(trim(kv.first));
    if (n == "access-control-allow-origin" || n == "access-control-allow-credentials" ||
        n == "access-control-allow-methods" || n == "access-control-allow-headers" ||
        n == "access-control-expose-headers" || n == "access-control-max-age") {
      continue;
    }
    if (wildcard || is_cors_safelisted_response_header(n) ||
        std::find(extra.begin(), extra.end(), n) != extra.end()) {
      out.emplace_back(n, kv.second);
    }
  }
  return out;
}

}  // namespace btui::net
