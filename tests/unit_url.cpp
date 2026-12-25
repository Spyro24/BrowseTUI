// Unit tests for the URL parser. Built as btui_url_test and run via CTest.
#include <cstdio>
#include <string>
#include <string_view>

#include "net/url.hpp"

using btui::net::Url;
using btui::net::parse_url;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                              \
  do {                                                                           \
    ++g_checks;                                                                  \
    if (!(cond)) {                                                               \
      ++g_failures;                                                              \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
    }                                                                            \
  } while (0)

void expect_href(std::string_view in, std::string_view want, const Url* base = nullptr) {
  ++g_checks;
  std::string err;
  const auto u = parse_url(in, base, &err);
  if (!u) {
    ++g_failures;
    std::fprintf(stderr, "FAIL href(%.*s): unexpected error: %s\n", static_cast<int>(in.size()), in.data(), err.c_str());
    return;
  }
  if (u->serialize() != want) {
    ++g_failures;
    std::fprintf(stderr, "FAIL href(%.*s) = %s, want %s\n", static_cast<int>(in.size()), in.data(), u->serialize().c_str(),
                 std::string(want).c_str());
  }
}

void expect_bad(std::string_view in, const Url* base = nullptr) {
  ++g_checks;
  const auto u = parse_url(in, base);
  if (u) {
    ++g_failures;
    std::fprintf(stderr, "FAIL parse(%.*s) should fail, got %s\n", static_cast<int>(in.size()), in.data(), u->serialize().c_str());
  }
}

void test_basic() {
  const auto u = parse_url("https://Example.COM:8443/a/b?x=1#frag");
  CHECK(u.has_value());
  if (!u) return;
  CHECK(u->scheme == "https");
  CHECK(u->host == "example.com");
  CHECK(u->has_port && u->port == 8443);
  CHECK(u->path == "/a/b");
  CHECK(u->has_query && u->query == "x=1");
  CHECK(u->has_fragment && u->fragment == "frag");
  CHECK(u->host_header() == "example.com:8443");
  CHECK(u->origin() == "https://example.com:8443");
  CHECK(u->path_query() == "/a/b?x=1");
  CHECK(u->serialize() == "https://example.com:8443/a/b?x=1#frag");

  expect_href("https://example.com", "https://example.com/");
  expect_href("http://example.com:80/", "http://example.com/");
  expect_href("https://example.com:443/x", "https://example.com/x");
  expect_href("https://example.com:/x", "https://example.com/x");
  expect_href("http://example.com/", "http://example.com/");
  expect_href("  https://example.com/a  ", "https://example.com/a");
  expect_href("ht\ttps://exa\nmple.com/a", "https://example.com/a");

  CHECK(parse_url("https://example.com/")->effective_port() == 443);
  CHECK(parse_url("http://example.com/")->effective_port() == 80);
  expect_href("https://example.com/?", "https://example.com/?");
  CHECK(parse_url("https://example.com/?")->has_query);
  expect_href("https://example.com/#", "https://example.com/#");
  CHECK(parse_url("https://example.com/#")->has_fragment);
  expect_href("https://example.com/?#", "https://example.com/?#");
}

void test_encoding() {
  expect_href("https://example.com/a b", "https://example.com/a%20b");
  expect_href("https://example.com/\u00fc", "https://example.com/%C3%BC");
  expect_href("https://example.com/?q=a b", "https://example.com/?q=a%20b");
  expect_href("https://example.com/?q=a+b&r=%26", "https://example.com/?q=a+b&r=%26");
  expect_href("https://example.com/#a b", "https://example.com/#a%20b");
  expect_href("https://example.com/a%20b", "https://example.com/a%20b");
  expect_href("https://example.com/?a='x'", "https://example.com/?a=%27x%27");
}

void test_dots() {
  expect_href("https://example.com/a/b/../c/./d", "https://example.com/a/c/d");
  expect_href("https://example.com/a/b/..", "https://example.com/a/");
  expect_href("https://example.com/a/..", "https://example.com/");
  expect_href("https://example.com/..", "https://example.com/");
  expect_href("https://example.com/../x", "https://example.com/x");
  expect_href("https://example.com/a/.", "https://example.com/a/");
  expect_href("https://example.com/a/%2e%2e/b", "https://example.com/b");
  expect_href("https://example.com/a/%2E/b", "https://example.com/a/b");
  expect_href("https://example.com/a/b/.%2e/c", "https://example.com/a/c");
  expect_href("https://example.com/a/.../b", "https://example.com/a/.../b");
}

void test_hosts() {
  expect_href("http://127.1/", "http://127.0.0.1/");
  expect_href("http://0x7f.1/", "http://127.0.0.1/");
  expect_href("http://2130706433/", "http://127.0.0.1/");
  expect_href("http://192.168.0.1/", "http://192.168.0.1/");
  expect_bad("http://256.1.1.1/");
  expect_bad("http://1.2.3.4.5/");
  expect_bad("http://example.123/");
  expect_bad("http://example..com/");

  const auto v6 = parse_url("http://[::1]:8080/x");
  CHECK(v6.has_value());
  if (v6) {
    CHECK(v6->host == "::1" && v6->ipv6 && v6->port == 8080);
    CHECK(v6->host_header() == "[::1]:8080");
    CHECK(v6->serialize() == "http://[::1]:8080/x");
    CHECK(btui::net::host_is_ip(v6->host));
  }
  expect_href("http://[::1]/", "http://[::1]/");
  expect_bad("http://[::1/");
  expect_bad("http://[zz::1]/");

  const auto ui = parse_url("http://user:pw@example.com/x");
  CHECK(ui.has_value());
  if (ui) {
    CHECK(ui->username == "user" && ui->password == "pw");
    CHECK(ui->host == "example.com");
    CHECK(ui->host_header() == "example.com");
    CHECK(ui->serialize() == "http://user:pw@example.com/x");
  }
  expect_href("http://example.com/a@b", "http://example.com/a@b");
  expect_href("http://@example.com/", "http://example.com/");
}

void test_idna() {
  expect_href("https://b\u00fccher.example/", "https://xn--bcher-kva.example/");
  expect_href("https://m\u00fcnchen.de/", "https://xn--mnchen-3ya.de/");
  expect_href("https://B\u00dcCHER.example/", "https://xn--bcher-kva.example/");
  expect_href("https://example.com./", "https://example.com./");
  expect_bad("https://exa mple.com/");
  expect_bad("https://exa%20mple.com/");
  expect_href("https://exa#mple.com/", "https://exa/#mple.com/");  // '#' starts the fragment
  expect_href("https:///path", "https://path/");                  // extra slashes before the host are ignored
  expect_bad("https://exa%zzmple.com/");
  expect_bad("https://");
}

void test_relative() {
  const auto base = parse_url("https://example.com/dir/page?q=1#f");
  CHECK(base.has_value());
  if (!base) return;
  expect_href("other", "https://example.com/dir/other", &*base);
  expect_href("../up", "https://example.com/up", &*base);
  expect_href("../../a", "https://example.com/a", &*base);
  expect_href("./x", "https://example.com/dir/x", &*base);
  expect_href("/root", "https://example.com/root", &*base);
  expect_href("?z=2", "https://example.com/dir/page?z=2", &*base);
  expect_href("#top", "https://example.com/dir/page?q=1#top", &*base);
  expect_href("", "https://example.com/dir/page?q=1", &*base);
  expect_href("//cdn.example.com/x", "https://cdn.example.com/x", &*base);
  expect_href("http://other/", "http://other/", &*base);
  expect_href("\\\\cdn.example.com\\x", "https://cdn.example.com/x", &*base);
  expect_href("a b", "https://example.com/dir/a%20b", &*base);
  expect_href("..", "https://example.com/", &*base);
  expect_href("?x#y", "https://example.com/dir/page?x#y", &*base);

  const auto http_base = parse_url("http://example.com/a/b");
  CHECK(http_base.has_value());
  if (http_base) expect_href("c", "http://example.com/a/c", &*http_base);
}

void test_schemes_and_errors() {
  const auto data = parse_url("data:text/plain,hi");
  CHECK(data.has_value());
  if (data) {
    CHECK(data->scheme == "data" && data->host.empty() && data->path == "text/plain,hi");
    CHECK(data->serialize() == "data:text/plain,hi");
    CHECK(!data->is_http() && !data->is_special());
  }
  expect_href("about:blank", "about:blank");
  expect_href("mailto:a@b.example", "mailto:a@b.example");
  expect_href("btui://capture", "btui://capture");
  expect_href("btui://capture/x y", "btui://capture/x%20y");
  expect_href("HTTP://EXAMPLE.COM/", "http://example.com/");
  expect_href("https:\\\\example.com\\a\\b", "https://example.com/a/b");
  expect_href("https:/example.com/x", "https://example.com/x");
  expect_href("https://example.com?x=1", "https://example.com/?x=1");

  expect_bad("");
  expect_bad("example.com");
  expect_bad("://x");
  expect_bad("1http://x/");
  expect_bad("http://");
  expect_bad("http://exa mple.com/");
  expect_bad("http://x:99999/");
  expect_bad("http://x:80a/");
  expect_bad("http://x:80:90/");
  expect_bad("http://[::1]x/");
  expect_bad("   ");

  std::string err;
  CHECK(!parse_url("http://", nullptr, &err).has_value() && !err.empty());
}

void test_percent_helpers() {
  CHECK(btui::net::percent_encode("a b/\u00fc&", " &") == "a%20b/%C3%BC%26");
  CHECK(btui::net::percent_decode("a%20b%2F%zz%4") == "a b/%zz%4");
}

}  // namespace

int main() {
  test_basic();
  test_encoding();
  test_dots();
  test_hosts();
  test_idna();
  test_relative();
  test_schemes_and_errors();
  test_percent_helpers();
  if (g_failures != 0) {
    std::fprintf(stderr, "%d of %d URL checks failed\n", g_failures, g_checks);
    return 1;
  }
  std::printf("url unit: %d checks passed\n", g_checks);
  return 0;
}
