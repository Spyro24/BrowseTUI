// Unit tests for script host integration: layout geometry, scroll metrics and
// stylesheet link events.
#include <chrono>
#include <cstdio>
#include <memory>
#include <string>
#include <thread>

#include "dom/scripting.hpp"
#include "html/parser.hpp"

using namespace btui;

namespace {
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

void pump(dom::ScriptSession& s, int ms) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
  for (;;) {
    s.tick();
    if (std::chrono::steady_clock::now() >= end) break;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
  s.tick();
}

std::unique_ptr<dom::ScriptSession> make_session(const std::string& html, const std::string& url) {
  auto parsed = html::parse_html(html, {.scripting = true});
  auto s = std::make_unique<dom::ScriptSession>(parsed.doc, url);
  s->start();
  return s;
}
}  // namespace

int main() {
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
    pump(*sp, 50);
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
    CHECK(resize && *resize == "64,18");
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
  std::printf("Runtime tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
