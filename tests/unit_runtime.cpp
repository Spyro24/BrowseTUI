// Unit tests for script host integration: layout geometry, scroll metrics and
// stylesheet link events.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <thread>

#include "dom/scripting.hpp"
#include "html/parser.hpp"
#include "net/fetch.hpp"
#include "net/http1.hpp"

using namespace btui;

namespace {
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define BTUI_TEST_SLOW 30
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define BTUI_TEST_SLOW 30
#else
#define BTUI_TEST_SLOW 1
#endif
#else
#define BTUI_TEST_SLOW 1
#endif
constexpr int kSlowFactor = BTUI_TEST_SLOW;
int g_checks = 0;
int g_failures = 0;
#define CHECK(cond)                                                          \
  do {                                                                       \
    ++g_checks;                                                              \
    if (!(cond)) {                                                           \
      ++g_failures;                                                          \
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);   \
    }                                                                        \
  } while (0)

html::Node* by_id(html::Node* n, const std::string& id) {
  if (!n) return nullptr;
  if (n->type == html::NodeType::Element) {
    const std::string* v = n->attr("id");
    if (v && *v == id) return n;
  }
  for (auto& c : n->children) {
    if (auto* f = by_id(c.get(), id)) return f;
  }
  return nullptr;
}

std::unique_ptr<dom::ScriptSession> make_session(const std::string& html, const std::string& url,
                                                  int vw = 0, int vh = 0, int scroll_y = 0,
                                                  int scroll_vw = 0, int scroll_vh = 0, int scroll_ch = 0) {
  auto parsed = html::parse_html(html, {.scripting = true});
  auto s = std::make_unique<dom::ScriptSession>(parsed.doc, url);
  if (vw > 0 && vh > 0) s->set_viewport(vw, vh);
  if (scroll_vw > 0 && scroll_vh > 0) s->set_scroll_state(0, scroll_y, scroll_vw, scroll_vh, scroll_ch);
  s->start();
  return s;
}

bool pump_until(dom::ScriptSession& s, const std::function<bool()>& pred, int timeout_ms = 4000) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms * kSlowFactor);
  for (;;) {
    s.tick();
    if (pred()) return true;
    if (std::chrono::steady_clock::now() >= end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
}

// One-connection local HTTP server for exercising the network client directly.
class OneShotServer {
 public:
  explicit OneShotServer(std::string response) : response_(std::move(response)) {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(listen_fd_, 1) != 0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    socklen_t len = sizeof addr;
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return;
    port_ = ntohs(addr.sin_port);
    worker_ = std::thread([this] { serve(); });
  }
  ~OneShotServer() { join(); }
  OneShotServer(const OneShotServer&) = delete;
  OneShotServer& operator=(const OneShotServer&) = delete;

  bool ok() const { return listen_fd_ >= 0; }
  std::string url(const std::string& path = "/") const {
    return "http://127.0.0.1:" + std::to_string(port_) + path;
  }
  void join() {
    if (worker_.joinable()) worker_.join();
  }
  const std::string& request() const { return request_; }

 private:
  void serve() {
    const int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) return;
    std::string req;
    char buf[4096];
    while (req.find("\r\n\r\n") == std::string::npos) {
      const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
      if (n <= 0) break;
      req.append(buf, static_cast<size_t>(n));
      if (req.size() > 65536) break;
    }
    const size_t head_end = req.find("\r\n\r\n");
    if (head_end != std::string::npos) {
      const std::string head = req.substr(0, head_end);
      size_t cl = 0;
      std::string low = head;
      for (char& c : low) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
      const size_t clpos = low.find("\r\ncontent-length:");
      if (clpos != std::string::npos) {
        size_t p = clpos + 16;
        while (p < low.size() && (low[p] == ' ' || low[p] == '\t')) ++p;
        while (p < low.size() && low[p] >= '0' && low[p] <= '9') {
          cl = cl * 10 + static_cast<size_t>(low[p] - '0');
          ++p;
        }
      }
      const size_t body_start = head_end + 4;
      while (req.size() - body_start < cl) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
      }
    }
    request_ = req;
    size_t off = 0;
    while (off < response_.size()) {
      const ssize_t n = ::send(fd, response_.data() + off, response_.size() - off, MSG_NOSIGNAL);
      if (n <= 0) break;
      off += static_cast<size_t>(n);
    }
    ::shutdown(fd, SHUT_WR);
    ::close(fd);
  }

  int listen_fd_ = -1;
  uint16_t port_ = 0;
  std::string response_;
  std::string request_;
  std::thread worker_;
};

// Serves two sequential responses on one accepted connection and records how
// many connections were accepted, to verify HTTP keep-alive reuse.
class KeepAliveServer {
 public:
  KeepAliveServer() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(listen_fd_, 1) != 0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    socklen_t len = sizeof addr;
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return;
    port_ = ntohs(addr.sin_port);
    worker_ = std::thread([this] { serve(); });
  }
  ~KeepAliveServer() {
    join();
    if (listen_fd_ >= 0) ::close(listen_fd_);
  }
  KeepAliveServer(const KeepAliveServer&) = delete;
  KeepAliveServer& operator=(const KeepAliveServer&) = delete;

  bool ok() const { return listen_fd_ >= 0; }
  std::string url(const std::string& path = "/") const {
    return "http://127.0.0.1:" + std::to_string(port_) + path;
  }
  void join() {
    if (worker_.joinable()) worker_.join();
  }
  int connections() const { return connections_; }
  const std::vector<std::string>& requests() const { return requests_; }

 private:
  void serve() {
    const int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) return;
    ++connections_;
    timeval tv{2, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    for (int i = 0; i < 2; ++i) {
      std::string req;
      char buf[4096];
      while (req.find("\r\n\r\n") == std::string::npos) {
        const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
        if (n <= 0) break;
        req.append(buf, static_cast<size_t>(n));
        if (req.size() > 65536) break;
      }
      if (req.find("\r\n\r\n") == std::string::npos) break;
      requests_.push_back(req);
      const std::string resp = "HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok";
      size_t off = 0;
      while (off < resp.size()) {
        const ssize_t n = ::send(fd, resp.data() + off, resp.size() - off, MSG_NOSIGNAL);
        if (n <= 0) break;
        off += static_cast<size_t>(n);
      }
    }
    ::close(fd);
  }

  int listen_fd_ = -1;
  uint16_t port_ = 0;
  int connections_ = 0;
  std::vector<std::string> requests_;
  std::thread worker_;
};

// Keeps the first connection alive for one reuse, then closes it without a
// response when the second request arrives, to test stale-pool retry.
class StaleKeepAliveServer {
 public:
  StaleKeepAliveServer() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (listen_fd_ < 0) return;
    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0;
    if (::bind(listen_fd_, reinterpret_cast<sockaddr*>(&addr), sizeof addr) != 0 || ::listen(listen_fd_, 2) != 0) {
      ::close(listen_fd_);
      listen_fd_ = -1;
      return;
    }
    socklen_t len = sizeof addr;
    if (::getsockname(listen_fd_, reinterpret_cast<sockaddr*>(&addr), &len) != 0) return;
    port_ = ntohs(addr.sin_port);
    worker_ = std::thread([this] { serve(); });
  }
  ~StaleKeepAliveServer() {
    join();
    if (listen_fd_ >= 0) ::close(listen_fd_);
  }
  StaleKeepAliveServer(const StaleKeepAliveServer&) = delete;
  StaleKeepAliveServer& operator=(const StaleKeepAliveServer&) = delete;

  bool ok() const { return listen_fd_ >= 0; }
  std::string url(const std::string& path = "/") const {
    return "http://127.0.0.1:" + std::to_string(port_) + path;
  }
  void join() {
    if (worker_.joinable()) worker_.join();
  }
  int connections() const { return connections_; }
  const std::vector<std::string>& requests() const { return requests_; }

 private:
  static bool read_request(int fd, std::string& req) {
    req.clear();
    char buf[4096];
    while (req.find("\r\n\r\n") == std::string::npos) {
      const ssize_t n = ::recv(fd, buf, sizeof buf, 0);
      if (n <= 0) return false;
      req.append(buf, static_cast<size_t>(n));
      if (req.size() > 65536) return false;
    }
    return true;
  }
  static void send_response(int fd, const char* status_body, size_t body_len) {
    const std::string resp = std::string("HTTP/1.1 200 OK\r\nContent-Length: ") +
                             std::to_string(body_len) + "\r\n\r\n" + status_body;
    size_t off = 0;
    while (off < resp.size()) {
      const ssize_t n = ::send(fd, resp.data() + off, resp.size() - off, MSG_NOSIGNAL);
      if (n <= 0) break;
      off += static_cast<size_t>(n);
    }
  }
  void serve() {
    const int fd = ::accept(listen_fd_, nullptr, nullptr);
    if (fd < 0) return;
    ++connections_;
    timeval tv{2, 0};
    ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    std::string req;
    if (!read_request(fd, req)) {
      ::close(fd);
      return;
    }
    requests_.push_back(req);
    send_response(fd, "first", 5);
    // Drop the reused connection without replying to its second request.
    if (read_request(fd, req)) requests_.push_back(req);
    ::close(fd);
    pollfd p{listen_fd_, POLLIN, 0};
    if (::poll(&p, 1, 3000) <= 0) return;
    const int fd2 = ::accept(listen_fd_, nullptr, nullptr);
    if (fd2 < 0) return;
    ++connections_;
    ::setsockopt(fd2, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    if (!read_request(fd2, req)) {
      ::close(fd2);
      return;
    }
    requests_.push_back(req);
    send_response(fd2, "second", 6);
    ::close(fd2);
  }

  int listen_fd_ = -1;
  uint16_t port_ = 0;
  int connections_ = 0;
  std::vector<std::string> requests_;
  std::thread worker_;
};
}  // namespace

int main() {
  dom::prewarm_script_runtime();
  {
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        #b { width: 40px; }
        #h { display: none; }
        #s { height: 80px; }
        </style></head><body>
        <div id="a">hello world</div><div id="b"></div><div id="h"></div><div id="s"></div>
        <div id="out"></div>
        <script>
        var a = document.getElementById('a'), b = document.getElementById('b');
        var h = document.getElementById('h'), s = document.getElementById('s');
        var out = document.getElementById('out');
        function metrics(el) { return __btui_host('layout_metrics', el.__id); }
        var am = metrics(a), bm = metrics(b), hm = metrics(h), sm = metrics(s);
        out.setAttribute('data-boxes',
          [am.length, bm.length, hm.length, sm.length,
           am[2], am[3], bm[2], bm[3], hm[2], hm[3], sm[3],
           bm[1] >= am[1] ? 1 : 0, bm[0] >= am[0] ? 1 : 0].join(','));
        var sm0 = __btui_host('scroll_metrics');
        out.setAttribute('data-sm0',
          [sm0.length, sm0[0], sm0[1], sm0[2], sm0[3], sm0[4] >= sm0[3] ? 1 : 0].join(','));
        setInterval(function () {
          var m = __btui_host('scroll_metrics');
          out.setAttribute('data-sm1',
            [m[0], m[1], m[2], m[3], m[4]].join(','));
          a.setAttribute('style', 'width: 64px');
          var am2 = metrics(a);
          out.setAttribute('data-resize', am2[2] + ',' + am2[3]);
          __btui_host('set_scroll_offset', b.__id, 0, 25);
          var bm2 = metrics(b);
          out.setAttribute('data-scroll', bm2[5] + ',' + bm2[6] + ',' + bm2[7]);
        }, 10);
        </script></body></html>)BTUI_HTML",
                         "https://example.test/geometry");
    CHECK(by_id(sp->document()->root.get(), "a") != nullptr);
    sp->set_scroll_state(12, 34, 640, 360, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "out");
      return ob != nullptr && ob->attr("data-scroll") != nullptr;
    });
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* boxes = out ? out->attr("data-boxes") : nullptr;
    // lengths 8,8,8,8; a width > path width >= 0; a height > 0; b width 40;
    // b height > 0; hidden width/height 0; s height > 0; b follows a; b.x >= a.x.
    CHECK(boxes && *boxes == "8,8,8,8,640,18,40,18,0,0,90,1,1");
    const std::string* sm0 = out ? out->attr("data-sm0") : nullptr;
    CHECK(sm0 && *sm0 == "5,0,0,640,384,1");
    const std::string* sm1 = out ? out->attr("data-sm1") : nullptr;
    CHECK(sm1 && *sm1 == "12,34,640,360,1200");
    const std::string* resize = out ? out->attr("data-resize") : nullptr;
    CHECK(resize && *resize == "64,36");
    const std::string* scrolled = out ? out->attr("data-scroll") : nullptr;
    CHECK(scrolled && *scrolled == "25,40,18");
  }
  {
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <link rel="stylesheet" id="l1" href="/a.css">
        <link rel="stylesheet" id="l2" href="/b.css">
        <div id="out"></div>
        <script>
        window.__loaded = [];
        window.__btui_link_loaded = function (href, ok) {
          window.__loaded.push(String(href) + ':' + (ok ? 'load' : 'error'));
          document.getElementById('out').setAttribute('data-links', window.__loaded.join('|'));
        };
        </script></body></html>)BTUI_HTML",
                         "https://example.test/links");
    auto* out = by_id(sp->document()->root.get(), "out");
    sp->set_external_css({{"https://example.test/a.css", "body { color: red; }"}});
    const std::string* links = out ? out->attr("data-links") : nullptr;
    CHECK(links && links->find("https://example.test/a.css:load") != std::string::npos);
    sp->notify_stylesheet_loaded("https://example.test/b.css", false);
    links = out ? out->attr("data-links") : nullptr;
    CHECK(links && links->find("https://example.test/b.css:error") != std::string::npos);
    sp->set_external_css({});
    links = out ? out->attr("data-links") : nullptr;
    CHECK(links && links->find("https://example.test/a.css:error") != std::string::npos);
  }
  {
    // Real layout boxes: sizes, positions, a nested scroll container and
    // viewport resize invalidation through the host layout metrics operation.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #a { width: 4ch; height: 2lh; }
        #sc { width: 6ch; height: 2lh; overflow: auto; }
        #w { width: 50%; height: 1lh; }
        #fixed { position: fixed; top: 1lh; left: 2ch; width: 3ch; height: 1lh; }
        </style></head><body>
        <div id="a">A</div><div id="sc">A<br>B<br>C<br>D</div>
        <div id="w">W</div><div id="fixed">F</div><div id="o"></div>
        <script>
        var o = document.getElementById('o');
        var a = document.getElementById('a'), sc = document.getElementById('sc');
        var w = document.getElementById('w'), fx = document.getElementById('fixed');
        function geo() {
          var ra = a.getBoundingClientRect(), rf = fx.getBoundingClientRect();
          var ms = __btui_host('layout_metrics', sc.__id);
          return [ra.x, ra.y, ra.width, ra.height, a.offsetWidth, a.clientHeight,
                  rf.x, rf.y, rf.width, rf.height, ms[0], ms[1], ms[2], ms[3],
                  ms[4], ms[5], ms[6], ms[7]].join(',');
        }
        setTimeout(function () { o.setAttribute('data-geo2', geo()); }, 20);
        setTimeout(function () {
          sc.scrollLeft = 5;
          sc.scrollTop = 18;
          var sm = __btui_host('layout_metrics', sc.__id);
          o.setAttribute('data-scroll2', [sc.scrollLeft, sc.scrollTop, sc.scrollHeight, sc.clientHeight,
            sm[4], sm[5], sm[3], sm[6], sm[7]].join(','));
        }, 40);
        var firstW = null;
        setInterval(function () {
          var cw = String(w.getBoundingClientRect().width);
          if (firstW === null) { firstW = cw; o.setAttribute('data-w1', cw); }
          else if (cw !== firstW) o.setAttribute('data-w2', cw);
        }, 5);
        </script></body></html>)BTUI_HTML", "https://example.test/geometry2", 40, 10, 0, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-geo2") != nullptr && ob->attr("data-scroll2") != nullptr &&
             ob->attr("data-w1") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* geo = o ? o->attr("data-geo2") : nullptr;
    CHECK(geo && *geo == "0,0,32,36,32,36,16,18,24,18,0,36,48,36,0,0,48,72");
    const std::string* scr = o ? o->attr("data-scroll2") : nullptr;
    CHECK(scr && *scr == "5,18,72,36,5,18,36,48,72");
    const std::string* w1 = o ? o->attr("data-w1") : nullptr;
    CHECK(w1 && *w1 == "160");
    sp->set_viewport(20, 5);
    pump_until(*sp, [&] { return o != nullptr && o->attr("data-w2") != nullptr; });
    const std::string* w2 = o ? o->attr("data-w2") : nullptr;
    CHECK(w2 && *w2 == "80");
  }
  {
    // Descendant boxes shift with an ancestor scroll container offset.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #sc { width: 10ch; height: 2lh; overflow: auto; }
        #in { width: 5ch; height: 1lh; }
        </style></head><body><div id="sc"><div style="height:1lh"></div><div id="in"></div></div>
        <div id="o"></div><script>
        var o = document.getElementById('o'), sc = document.getElementById('sc'), inn = document.getElementById('in');
        sc.scrollTop = 18;
        setTimeout(function () {
          var r = inn.getBoundingClientRect();
          o.setAttribute('data-childscroll', [r.x, r.y, r.width, r.height].join(','));
        }, 10);
        </script></body></html>)BTUI_HTML", "https://example.test/childscroll");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-childscroll") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-childscroll") : nullptr;
    CHECK(v && *v == "0,0,40,18");
  }
  {
    // LINK elements receive load/error events from external CSS updates and
    // explicit stylesheet failure notifications.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head>
        <link id="l1" rel="stylesheet" href="/a.css">
        <link id="l2" rel="stylesheet" href="/b.css">
        </head><body><div id="o"></div><script>
        var got = [], out = document.getElementById('o');
        function rec(v) { got.push(v); out.setAttribute('data-domlinks', got.join(',')); }
        var l1 = document.getElementById('l1'), l2 = document.getElementById('l2');
        l1.addEventListener('load', function () { rec('a:load'); });
        l1.addEventListener('error', function () { rec('a:error'); });
        l2.addEventListener('load', function () { rec('b:load'); });
        l2.addEventListener('error', function () { rec('b:error'); });
        </script></body></html>)BTUI_HTML", "https://example.test/links2");
    auto* o = by_id(sp->document()->root.get(), "o");
    sp->set_external_css({{"https://example.test/a.css", "body { color: red; }"}});
    const std::string* v = o ? o->attr("data-domlinks") : nullptr;
    CHECK(v && *v == "a:load");
    sp->notify_stylesheet_loaded("https://example.test/b.css", false);
    v = o ? o->attr("data-domlinks") : nullptr;
    CHECK(v && *v == "a:load,b:error");
    sp->set_external_css({});
    v = o ? o->attr("data-domlinks") : nullptr;
    CHECK(v && *v == "a:load,b:error,a:error");
  }
  {
    // Dynamic @import succeeds through the synchronous fetch host operation
    // and the imported rules feed computed style through the internal mirror.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head>
        <style id="st"></style></head><body><div id="target">x</div><div id="o"></div><script>
        var out = [], orig = __btui_host;
        __btui_host = function (op) {
          if (op === 'fetch_sync' && String(arguments[1]).indexOf('imported.css') >= 0) {
            return { error: false, status: 200, ok: true, body: '#target { color: red; }' };
          }
          return orig.apply(null, arguments);
        };
        try {
          var target = document.getElementById('target');
          var sh = document.getElementById('st').sheet;
          sh.insertRule('@import url("https://example.test/imported.css");', 0);
          var rule = sh.cssRules[0];
          var imp = rule.styleSheet;
          out.push(String(rule instanceof CSSImportRule) + ':' + String(imp instanceof CSSStyleSheet) + ':' +
                   imp.cssRules.length + ':' + imp.cssRules[0].selectorText);
          out.push(getComputedStyle(target).color);
          sh.deleteRule(0);
          out.push(getComputedStyle(target).color + ':' + sh.cssRules.length);
          document.getElementById('o').setAttribute('data-import2', out.join('|'));
        } catch (err) {
          document.getElementById('o').setAttribute('data-import2', 'ERR:' + err.name + ':' + err.message);
        }
        </script></body></html>)BTUI_HTML", "https://example.test/import2");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-import2") : nullptr;
    CHECK(v && *v == "true:true:1:#target|rgb(128,0,0)|rgb(0, 0, 0):0");
  }
  {
    // Observer geometry and ::highlight painting use real layout boxes.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #g { width: 10ch; height: 2lh; }
        ::highlight(mark) { background-color: rgb(255, 255, 0); }
        </style></head><body><div id="g"></div><p id="h" style="margin:0">hello</p><div id="o"></div><script>
        var g = document.getElementById('g'), h = document.getElementById('h'), o = document.getElementById('o');
        var r = g.getBoundingClientRect();
        o.setAttribute('data-rect2', [r.x, r.y, r.width, r.height, g.offsetWidth, g.clientHeight].join(':'));
        var ro = new ResizeObserver(function (entries) {
          var e = entries[0];
          o.setAttribute('data-ro2', e.contentRect.width + ':' + e.contentRect.height + ':' + e.borderBoxSize[0].inlineSize);
        });
        var io = new IntersectionObserver(function (entries) {
          var e = entries[0];
          o.setAttribute('data-io2', String(e.isIntersecting) + ':' + e.boundingClientRect.width + ':' + e.rootBounds.width);
        });
        ro.observe(g);
        io.observe(g);
        var range = document.createRange();
        range.selectNodeContents(h);
        var hl = new Highlight(range);
        CSS.highlights.set('mark', hl);
        var span = null, kids = h.childNodes;
        for (var i = 0; i < kids.length; i++) {
          if (kids[i].getAttribute && kids[i].getAttribute('data-btui-highlight') === 'mark') span = kids[i];
        }
        o.setAttribute('data-hl2', String(span !== null) + ':' + (span ? span.getAttribute('style') : '') + ':' + h.textContent);
        CSS.highlights.clear();
        o.setAttribute('data-hlclear2', h.querySelectorAll('[data-btui-highlight]').length + ':' + h.textContent);
        </script></body></html>)BTUI_HTML", "https://example.test/obs2", 40, 10, 0, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-ro2") != nullptr && ob->attr("data-io2") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* rect = o ? o->attr("data-rect2") : nullptr;
    CHECK(rect && *rect == "0:0:80:36:80:36");
    const std::string* ro = o ? o->attr("data-ro2") : nullptr;
    CHECK(ro && *ro == "80:36:80");
    const std::string* io = o ? o->attr("data-io2") : nullptr;
    CHECK(io && *io == "true:80:320");
    const std::string* hl = o ? o->attr("data-hl2") : nullptr;
    CHECK(hl && *hl == "true:background-color: rgb(255, 255, 0);:hello");
    const std::string* cl = o ? o->attr("data-hlclear2") : nullptr;
    CHECK(cl && *cl == "0:hello");
  }
  {
    // Motion path, scroll/view timelines and a scroll-driven CSS animation
    // with real viewport/scroll metrics and real layout boxes.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        @keyframes fade { from { opacity: 0; } to { opacity: 1; } }
        #m { width: 4ch; height: 1lh; offset-path: path('M 0 0 L 100 0'); offset-distance: 50%;
             offset-rotate: 0deg; offset-anchor: 0 0; }
        #s { animation: fade 1000ms linear 1 both; }
        </style></head><body><div id="m"></div><div id="s" style="animation-timeline: scroll()"></div>
        <div id="o"></div><script>
        var o = document.getElementById('o'), m = document.getElementById('m'), s = document.getElementById('s');
        var out = [], scrollEvents = 0;
        function round(n) { return Math.round(n * 1000) / 1000; }
        var tl = new ScrollTimeline({ axis: 'block' });
        var vt = new ViewTimeline({ subject: m });
        window.addEventListener('scroll', function () { scrollEvents++; });
        setInterval(function () {
          var sy = Number(__btui_host('scroll_metrics')[1]) || 0;
          if (sy === 0 && o.getAttribute('data-motion1') === null) {
            out.push('init:' + round(tl.progress) + ':' + round(vt.progress));
            out.push('m:' + String(m.style.transform));
            out.push('s0:' + String(parseFloat(s.style.opacity) === 0));
            var anims = s.getAnimations();
            out.push('anims:' + anims.length + ':' + String(anims.length ? anims[0].timeline instanceof ScrollTimeline : false));
            o.setAttribute('data-motion1', out.join('|'));
          } else if (sy > 0 && o.getAttribute('data-motion1') !== null && o.getAttribute('data-motion2') === null) {
            var op = parseFloat(s.style.opacity);
            out.push('s1:' + String(op > 0.5 && op < 0.56));
            out.push('scrolled:' + String(scrollEvents > 0));
            o.setAttribute('data-motion2', out.join('|'));
          }
        }, 5);
        </script></body></html>)BTUI_HTML", "https://example.test/motion2", 40, 10, 0, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-motion1") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* m1 = o ? o->attr("data-motion1") : nullptr;
    CHECK(m1 && *m1 == "init:0:0.909|m:translate(50px, 0px)|s0:true|anims:1:true");
    sp->set_scroll_state(0, 540, 320, 180, 1200);
    pump_until(*sp, [&] { return o != nullptr && o->attr("data-motion2") != nullptr; });
    const std::string* m2 = o ? o->attr("data-motion2") : nullptr;
    CHECK(m2 && m2->find("|s1:true|scrolled:true") != std::string::npos);
  }
  {
    // A scroll-only sync must not clear a pending DOM/style revision, and a
    // full sync must recompute cached motion-path computed styles.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        #m { width: 4ch; height: 1lh; offset-path: path('M 0 0 L 100 0');
             offset-distance: 0%; offset-rotate: 0deg; offset-anchor: 0 0; }
        </style></head><body><div id="m"></div><div id="o"></div><script>
        var m = document.getElementById('m'), o = document.getElementById('o');
        setTimeout(function () { m.style.setProperty('offset-distance', '50%'); o.setAttribute('data-stage', '1'); }, 20);
        setInterval(function () {
          if (o.getAttribute('data-stage') === '1' && String(m.style.transform).indexOf('50px') >= 0) {
            o.setAttribute('data-dyn', String(m.style.transform));
          }
        }, 5);
        </script></body></html>)BTUI_HTML", "https://example.test/motion3", 40, 10, 0, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-stage") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    sp->set_scroll_state(0, 540, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-dyn") != nullptr;
    });
    const std::string* v = o ? o->attr("data-dyn") : nullptr;
    CHECK(v && v->find("translate(50px, 0px)") != std::string::npos);
  }
  {
    // View Transition snapshot overlay with real layout and cleanup.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        .card { view-transition-name: hero; width: 4ch; height: 1lh; }
        ::view-transition { background-color: rgb(1, 2, 3); }
        ::view-transition-group(hero) { background-color: rgb(4, 5, 6); }
        ::view-transition-old(root) { opacity: 0.25; }
        ::view-transition-old(*) { color: rgb(7, 8, 9); }
        ::view-transition-new(root) { opacity: 0.75; }
        </style></head><body><div id="card" class="card">old</div><div id="o"></div><script>
        var out = [], card = document.getElementById('card');
        try {
          var vt = document.startViewTransition(function () { card.textContent = 'new'; out.push('cb'); });
          out.push(String(vt instanceof ViewTransition) + ':' + String(vt.ready instanceof Promise) + ':' + String(vt.updateCallbackDone instanceof Promise));
          vt.ready.then(function () {
            var root = document.querySelector('[data-btui-vt-pseudo="view-transition"]');
            var groups = document.querySelectorAll('[data-btui-vt-pseudo="group"]');
            var pairs = document.querySelectorAll('[data-btui-vt-pseudo="image-pair"]');
            var olds = document.querySelectorAll('[data-btui-vt-pseudo="old"]');
            var news = document.querySelectorAll('[data-btui-vt-pseudo="new"]');
            var hero = null;
            for (var i = 0; i < groups.length; i++) if (groups[i].getAttribute('data-btui-vt-name') === 'hero') hero = groups[i];
            out.push('snap:' + String(root !== null) + ':' + groups.length + ':' + pairs.length + ':' + olds.length + ':' + news.length);
            out.push('text:' + (olds[0] ? olds[0].textContent.indexOf('old') >= 0 : false) + ':' + (news[0] ? news[0].textContent.indexOf('new') >= 0 : false));
            out.push('style:' + (root ? String(root.getAttribute('style')).indexOf('position:fixed') >= 0 : false) + ':' + (hero ? String(hero.getAttribute('style')).indexOf('rgb(4, 5, 6)') >= 0 : false));
            out.push('wild:' + (olds[0] ? String(olds[0].getAttribute('style')).indexOf('rgb(7, 8, 9)') >= 0 : false));
            out.push('anims:' + document.getAnimations().length);
          });
          vt.finished.then(function () {
            out.push('finished');
            out.push('after:' + String(document.querySelector('[data-btui-vt-root]') === null));
            out.push('anims0:' + document.getAnimations().length);
            document.getElementById('o').setAttribute('data-vt2', out.join('|'));
          });
        } catch (err) { document.getElementById('o').setAttribute('data-vt2', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/vt2", 40, 10, 0, 320, 180, 1200);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-vt2") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-vt2") : nullptr;
    CHECK(v && v->find("true:true:true|") == 0 && v->find("cb") != std::string::npos);
    CHECK(v && v->find("snap:true:2:2:2:2|") != std::string::npos);
    CHECK(v && v->find("text:true:true|") != std::string::npos);
    CHECK(v && v->find("style:true:true|") != std::string::npos);
    CHECK(v && v->find("wild:true|") != std::string::npos);
    CHECK(v && v->find("anims:2|") != std::string::npos && v->find("finished|") != std::string::npos && v->find("after:true") != std::string::npos);
    CHECK(v && v->find("anims0:0") != std::string::npos);
  }
  {
    // Horizontal page scrolling, page horizontal ScrollTimeline range and
    // computed scroll-snap/overscroll/scrollbar styles.
    auto parsed = html::parse_html(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #snap { width: 10ch; scroll-snap-type: x mandatory; scroll-snap-align: end start;
                scroll-snap-stop: always; overscroll-behavior: contain none;
                scrollbar-width: thin; scrollbar-color: #ff0000 #0000ff;
                scrollbar-gutter: stable both-edges; scroll-behavior: smooth;
                scroll-padding: 1ch 2ch; scroll-margin: 2ch 1ch; }
        </style></head><body><div id="snap"></div><div id="o"></div><script>
        var o = document.getElementById('o'), snap = document.getElementById('snap');
        var tl = new ScrollTimeline({ axis: 'x' });
        var de = document.documentElement, ev = 0;
        window.addEventListener('scroll', function () { ev++; });
        var cs = getComputedStyle(snap);
        o.setAttribute('data-css', [
          cs.getPropertyValue('scroll-snap-type'), cs.getPropertyValue('scroll-snap-align'),
          cs.getPropertyValue('scroll-snap-stop'), cs.getPropertyValue('overscroll-behavior'),
          cs.getPropertyValue('scrollbar-width'), cs.getPropertyValue('scrollbar-gutter'),
          cs.getPropertyValue('scroll-behavior'), cs.getPropertyValue('overflow-x')
        ].join('|'));
        window.scrollTo({ left: 120, top: 0 });
        setTimeout(function () {
          o.setAttribute('data-h1', [window.scrollX, round3(tl.progress), de.scrollLeft, de.scrollWidth, de.clientWidth, ev > 0].join(','));
          window.scrollBy(40, 0);
          setTimeout(function () {
            o.setAttribute('data-h2', window.scrollX + ',' + round3(tl.progress));
            de.scrollLeft = 200;
            setTimeout(function () { o.setAttribute('data-h3', String(window.scrollX)); }, 15);
          }, 15);
        }, 15);
        function round3(n) { return Math.round(n * 1000) / 1000; }
        </script></body></html>)BTUI_HTML", {.scripting = true});
    auto sp = std::make_unique<dom::ScriptSession>(parsed.doc, "https://example.test/hscroll");
    sp->set_viewport(40, 10);
    sp->set_scroll_state(0, 0, 320, 180, 1200, 800);
    sp->start();
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-h3") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* css = o ? o->attr("data-css") : nullptr;
    CHECK(css && *css == "x mandatory|end start|always|contain none|thin|stable both-edges|smooth|visible");
    const std::string* h1 = o ? o->attr("data-h1") : nullptr;
    CHECK(h1 && *h1 == "120,0.25,120,800,320,true");
    const std::string* h2 = o ? o->attr("data-h2") : nullptr;
    CHECK(h2 && *h2 == "160,0.333");
    const std::string* h3 = o ? o->attr("data-h3") : nullptr;
    CHECK(h3 && *h3 == "200");
  }
  {
    // Fetch DELETE may carry a request body; the HTTP client must send it.
    OneShotServer srv("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
    CHECK(srv.ok());
    const auto url = net::parse_url(srv.url("/del"));
    CHECK(url.has_value());
    if (url) {
      net::FetchRequest req;
      req.url = *url;
      req.method = "DELETE";
      req.has_body = true;
      req.body = "a=1";
      req.headers.push_back({"Content-Type", "application/x-www-form-urlencoded"});
      const net::FetchResponse resp = net::perform_fetch(req, *url);
      srv.join();
      CHECK(resp.ok);
      CHECK(resp.status == 200);
      CHECK(resp.body == "ok");
      const std::string& raw = srv.request();
      CHECK(raw.rfind("DELETE /del HTTP/1.1\r\n", 0) == 0);
      CHECK(raw.find("\r\nContent-Length: 3\r\n") != std::string::npos);
      CHECK(raw.find("\r\n\r\na=1") != std::string::npos);
    }
  }
  {
    // Fetch credentials mode controls cookie sending: omit sends none, include
    // sends cookies stored by earlier responses.
    OneShotServer set_srv("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nSet-Cookie: cmode=yes; Path=/\r\n\r\nok");
    CHECK(set_srv.ok());
    net::HttpClient client;
    const auto stored = client.get(set_srv.url("/set"));
    set_srv.join();
    CHECK(stored.ok());
    OneShotServer omit_srv("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
    const auto omit_url = net::parse_url(omit_srv.url("/omit"));
    CHECK(omit_url.has_value());
    if (omit_url) {
      net::FetchRequest req;
      req.url = *omit_url;
      req.credentials = net::CredentialsMode::Omit;
      const net::FetchResponse resp = net::perform_fetch(req, *omit_url);
      omit_srv.join();
      CHECK(resp.ok);
      CHECK(omit_srv.request().find("Cookie:") == std::string::npos);
    }
    OneShotServer include_srv("HTTP/1.1 200 OK\r\nContent-Length: 2\r\n\r\nok");
    const auto include_url = net::parse_url(include_srv.url("/include"));
    CHECK(include_url.has_value());
    if (include_url) {
      net::FetchRequest req;
      req.url = *include_url;
      req.credentials = net::CredentialsMode::Include;
      const net::FetchResponse resp = net::perform_fetch(req, *include_url);
      include_srv.join();
      CHECK(resp.ok);
      CHECK(include_srv.request().find("Cookie: cmode=yes\r\n") != std::string::npos);
    }
  }
  {
    // A HEAD response carries headers such as Content-Length but no body.
    OneShotServer srv("HTTP/1.1 200 OK\r\nContent-Length: 1234\r\nContent-Type: text/plain\r\n\r\n");
    CHECK(srv.ok());
    net::RequestOptions ro;
    ro.method = "HEAD";
    ro.connect_timeout_ms = 800;
    ro.idle_timeout_ms = 800;
    ro.total_timeout_ms = 800;
    net::HttpClient client;
    const auto res = client.get(srv.url("/head"), ro);
    srv.join();
    CHECK(res.ok());
    if (res) {
      CHECK(res->status == 200);
      CHECK(res->body.empty());
    }
    CHECK(srv.request().rfind("HEAD /head HTTP/1.1\r\n", 0) == 0);
  }
  {
    // Two requests to the same origin reuse one keep-alive connection.
    KeepAliveServer srv;
    CHECK(srv.ok());
    net::RequestOptions ro;
    ro.connect_timeout_ms = 1500;
    ro.idle_timeout_ms = 1500;
    ro.total_timeout_ms = 1500;
    net::HttpClient client;
    const auto r1 = client.get(srv.url("/one"), ro);
    const auto r2 = client.get(srv.url("/two"), ro);
    srv.join();
    CHECK(r1.ok() && r1->status == 200 && r1->body == "ok");
    CHECK(r2.ok() && r2->status == 200 && r2->body == "ok");
    CHECK(srv.connections() == 1);
    CHECK(srv.requests().size() == 2);
    if (srv.requests().size() == 2) {
      CHECK(srv.requests()[0].rfind("GET /one HTTP/1.1\r\n", 0) == 0);
      CHECK(srv.requests()[1].rfind("GET /two HTTP/1.1\r\n", 0) == 0);
    }
  }
  {
    // A reused keep-alive connection that the server closed just before the
    // next request is retried once on a fresh connection.
    StaleKeepAliveServer srv;
    CHECK(srv.ok());
    net::RequestOptions ro;
    ro.connect_timeout_ms = 1500;
    ro.idle_timeout_ms = 1500;
    ro.total_timeout_ms = 1500;
    net::HttpClient client;
    const auto r1 = client.get(srv.url("/first"), ro);
    CHECK(r1.ok() && r1->status == 200 && r1->body == "first");
    const auto r2 = client.get(srv.url("/second"), ro);
    srv.join();
    CHECK(r2.ok() && r2->status == 200 && r2->body == "second");
    CHECK(srv.connections() == 2);
    CHECK(srv.requests().size() == 3);
    if (!srv.requests().empty()) {
      CHECK(srv.requests().back().rfind("GET /second HTTP/1.1\r\n", 0) == 0);
    }
  }
  std::printf("Runtime tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
