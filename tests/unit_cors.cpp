// Unit tests for the CORS policy checks (Fetch Standard).
#include <cstdio>
#include <string>
#include <utility>
#include <vector>

#include "net/cors.hpp"
#include "net/url.hpp"

using namespace btui::net;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);     \
    }                                                                            \
  } while (0)

Url url(const char* s) {
  auto u = parse_url(s);
  return u ? *u : Url{};
}

using Headers = std::vector<std::pair<std::string, std::string>>;

}  // namespace

int main() {
  // Origins.
  CHECK(origin_of(url("https://example.com/a?b")) == "https://example.com");
  CHECK(origin_of(url("https://example.com:443/a")) == "https://example.com");
  CHECK(origin_of(url("http://example.com:8080/a")) == "http://example.com:8080");
  CHECK(origin_of(url("file:///tmp/x")).find("://") == std::string::npos);
  CHECK(origin_of(url("data:text/plain,hi")) == "null");
  CHECK(same_origin(url("https://EXAMPLE.com/a"), url("https://example.com:443/b")));
  CHECK(!same_origin(url("http://example.com/"), url("https://example.com/")));
  CHECK(!same_origin(url("https://example.com:444/"), url("https://example.com/")));
  CHECK(!same_origin(url("https://a.com/"), url("https://b.com/")));
  CHECK(same_origin(url("http://127.0.0.1:9/"), url("http://127.0.0.1:9/x")));

  // Safelisted methods and request headers.
  CHECK(is_cors_safelisted_method("GET"));
  CHECK(is_cors_safelisted_method("HEAD"));
  CHECK(is_cors_safelisted_method("POST"));
  CHECK(!is_cors_safelisted_method("PUT"));
  CHECK(!is_cors_safelisted_method("get"));
  CHECK(is_cors_safelisted_request_header("Accept", "text/html, */*;q=0.8"));
  CHECK(!is_cors_safelisted_request_header("Accept", "text/(html)"));
  CHECK(is_cors_safelisted_request_header("Accept-Language", "en-US,en;q=0.9"));
  CHECK(!is_cors_safelisted_request_header("Accept-Language", "en US!"));
  CHECK(is_cors_safelisted_request_header("Content-Language", "de-DE"));
  CHECK(is_cors_safelisted_request_header("Content-Type", "text/plain"));
  CHECK(is_cors_safelisted_request_header("Content-Type", "text/plain; charset=utf-8"));
  CHECK(is_cors_safelisted_request_header("Content-Type", "APPLICATION/x-www-form-urlencoded"));
  CHECK(is_cors_safelisted_request_header("Content-Type", "multipart/form-data; boundary=x"));
  CHECK(!is_cors_safelisted_request_header("Content-Type", "application/json"));
  CHECK(!is_cors_safelisted_request_header("Content-Type", "text/plain()"));
  CHECK(is_cors_safelisted_request_header("Range", "bytes=0-99"));
  CHECK(is_cors_safelisted_request_header("Range", "bytes=-5"));
  CHECK(!is_cors_safelisted_request_header("Range", "bytes=0-1,3-4"));
  CHECK(!is_cors_safelisted_request_header("X-Token", "abc"));
  CHECK(!is_cors_safelisted_request_header("Cookie", "a=b"));

  CHECK(is_forbidden_request_header("Host"));
  CHECK(is_forbidden_request_header("cookie"));
  CHECK(is_forbidden_request_header("Sec-Fetch-Mode"));
  CHECK(is_forbidden_request_header("Proxy-Authorization"));
  CHECK(!is_forbidden_request_header("Content-Type"));
  CHECK(!is_forbidden_request_header("X-Token"));

  CHECK(is_cors_safelisted_response_header("Content-Type"));
  CHECK(is_cors_safelisted_response_header("cache-control"));
  CHECK(!is_cors_safelisted_response_header("X-Thing"));

  // Preflight triggers.
  CHECK(!needs_preflight("GET", {{"Accept", "text/html"}}));
  CHECK(needs_preflight("PUT", {}));
  CHECK(needs_preflight("GET", {{"X-Token", "1"}}));
  CHECK(needs_preflight("POST", {{"Content-Type", "application/json"}}));
  CHECK(!needs_preflight("POST", {{"Content-Type", "text/plain"}}));
  {
    const auto names = non_safelisted_header_names(
        {{"X-B", "1"}, {"x-a", "2"}, {"X-B", "3"}, {"Accept", "*/*"}});
    CHECK(names.size() == 2);
    CHECK(names[0] == "x-a");
    CHECK(names[1] == "x-b");
  }

  // Actual response checks.
  CHECK(!check_cors_response({}, "https://a.test", false).empty());
  CHECK(check_cors_response({{"access-control-allow-origin", "*"}}, "https://a.test", false).empty());
  CHECK(!check_cors_response({{"access-control-allow-origin", "*"}}, "https://a.test", true).empty());
  CHECK(check_cors_response({{"access-control-allow-origin", "https://a.test"}}, "https://a.test", false).empty());
  CHECK(!check_cors_response({{"access-control-allow-origin", "https://b.test"}}, "https://a.test", false).empty());
  CHECK(!check_cors_response({{"access-control-allow-origin", "https://a.test"}}, "https://a.test", true).empty());
  CHECK(check_cors_response({{"access-control-allow-origin", "https://a.test"},
                             {"access-control-allow-credentials", "true"}},
                            "https://a.test", true)
            .empty());
  CHECK(check_cors_response({{"access-control-allow-origin", "null"},
                             {"access-control-allow-credentials", "TRUE"}},
                            "null", true)
            .empty());
  CHECK(check_cors_response({{"access-control-allow-origin", "https://b.test"},
                             {"access-control-allow-origin", "https://a.test"}},
                            "https://a.test", false)
            .empty());

  // Preflight checks.
  CHECK(check_cors_preflight({{"access-control-allow-origin", "*"},
                              {"access-control-allow-methods", "GET, PUT"}},
                             "https://a.test", false, "PUT", {})
            .empty());
  CHECK(!check_cors_preflight({{"access-control-allow-origin", "*"},
                               {"access-control-allow-methods", "GET, POST"}},
                              "https://a.test", false, "PUT", {})
             .empty());
  CHECK(check_cors_preflight({{"access-control-allow-origin", "*"},
                              {"access-control-allow-methods", "PUT"},
                              {"access-control-allow-headers", "X-Token, Content-Type"}},
                             "https://a.test", false, "PUT", {"x-token"})
            .empty());
  CHECK(!check_cors_preflight({{"access-control-allow-origin", "*"},
                               {"access-control-allow-methods", "PUT"},
                               {"access-control-allow-headers", "X-Token"}},
                              "https://a.test", false, "PUT", {"x-other"})
             .empty());
  CHECK(check_cors_preflight({{"access-control-allow-origin", "*"},
                              {"access-control-allow-methods", "PUT"},
                              {"access-control-allow-headers", "*"}},
                             "https://a.test", false, "PUT", {"x-anything"})
            .empty());
  CHECK(!check_cors_preflight({{"access-control-allow-origin", "https://a.test"},
                               {"access-control-allow-credentials", "true"},
                               {"access-control-allow-methods", "PUT"},
                               {"access-control-allow-headers", "*"}},
                              "https://a.test", true, "PUT", {"x-anything"})
             .empty());
  CHECK(!check_cors_preflight({{"access-control-allow-origin", "*"},
                               {"access-control-allow-methods", "PUT"}},
                              "https://a.test", false, "PUT", {"x-token"})
             .empty());
  // A preflight response must not redirect (caller checks 2xx), and ACAO '*'
  // is rejected for credentialed preflights.
  CHECK(!check_cors_preflight({{"access-control-allow-origin", "*"},
                               {"access-control-allow-methods", "PUT"}},
                              "https://a.test", true, "PUT", {})
             .empty());

  // Exposed response headers.
  {
    const Headers base = {{"content-type", "text/plain"},
                          {"x-hidden", "1"},
                          {"x-shown", "2"},
                          {"access-control-allow-origin", "*"},
                          {"set-cookie", "a=b"}};
    auto visible = cors_exposed_headers(base, "https://a.test", false);
    bool has_ct = false, has_hidden = false, has_shown = false, has_acao = false;
    for (const auto& kv : visible) {
      if (kv.first == "content-type") has_ct = true;
      if (kv.first == "x-hidden") has_hidden = true;
      if (kv.first == "x-shown") has_shown = true;
      if (kv.first == "access-control-allow-origin") has_acao = true;
    }
    CHECK(has_ct && !has_hidden && !has_shown && !has_acao);

    const Headers exposed = {{"content-type", "text/plain"},
                             {"x-shown", "2"},
                             {"x-other", "3"},
                             {"access-control-allow-origin", "*"},
                             {"access-control-expose-headers", "X-Shown"}};
    visible = cors_exposed_headers(exposed, "https://a.test", false);
    has_shown = false;
    bool has_other = false;
    for (const auto& kv : visible) {
      if (kv.first == "x-shown") has_shown = true;
      if (kv.first == "x-other") has_other = true;
    }
    CHECK(has_shown && !has_other);

    visible = cors_exposed_headers(exposed, "https://a.test", false);
    visible = cors_exposed_headers({{"x-any", "1"},
                                    {"content-type", "text/plain"},
                                    {"access-control-allow-origin", "*"},
                                    {"access-control-expose-headers", "*"}},
                                   "https://a.test", false);
    has_other = false;
    for (const auto& kv : visible) {
      if (kv.first == "x-any") has_other = true;
    }
    CHECK(has_other);
    visible = cors_exposed_headers({{"x-any", "1"},
                                    {"access-control-allow-origin", "https://a.test"},
                                    {"access-control-expose-headers", "*"}},
                                   "https://a.test", true);
    has_other = false;
    for (const auto& kv : visible) {
      if (kv.first == "x-any") has_other = true;
    }
    CHECK(!has_other);
  }

  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
