// Unit tests for btui's DOM scripting session (no network).
#include <chrono>
#include <cstdio>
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
      std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
    }                                                                        \
  } while (0)

std::string text_of(const html::Node* n) {
  if (!n) return "";
  if (n->type == html::NodeType::Text) return n->text;
  std::string out;
  for (const auto& c : n->children) out += text_of(c.get());
  return out;
}

html::Node* find_tag(html::Node* n, const std::string& tag) {
  if (!n) return nullptr;
  if (n->type == html::NodeType::Element && n->name == tag) return n;
  for (auto& c : n->children) {
    if (auto* f = find_tag(c.get(), tag)) return f;
  }
  return nullptr;
}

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
    auto sp = make_session("<!doctype html><html><head><style>.target { color: black; } @media (min-width: 700px) { .inside { color: black; } }</style></head><body><div class='target' id='live'></div><div class='inside' id='inside'></div><script>"
        "var sh=document.styleSheets[0], r=sh.cssRules[0], s=r.style; s.backgroundColor='red'; s.setProperty('color','blue','important');"
        "var a=String(s instanceof CSSStyleDeclaration)+':'+s.getPropertyPriority('color')+':'+s.length+':'+r.cssText;"
        "s.removeProperty('color'); s.cssText='color: green;'; r.selectorText='.changed';"
        "var m=sh.cssRules[1], child=m.cssRules[0]; child.style.color='blue'; m.insertRule('.added { color: red; }', 1); m.deleteRule(1);"
        "var live=document.getElementById('live'); live.className='changed'; live.setAttribute('data-rule',a+'|'+r.cssText+'|'+sh.cssRules[1].cssText); live.setAttribute('data-computed',getComputedStyle(live).color);"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "live");
    const std::string* v = el ? el->attr("data-rule") : nullptr;
    CHECK(v && v->find("true:important:2:.target {background-color: red; color: blue !important;}") == 0);
    CHECK(v && v->find(".changed {color: green;}") != std::string::npos);
    CHECK(v && v->find("@media (min-width: 700px) {.inside {color: blue;}}") != std::string::npos);
    CHECK(v && v->find(".added") == std::string::npos);
    el = by_id(sp->document()->root.get(), "live");
    const std::string* computed = el ? el->attr("data-computed") : nullptr;
    CHECK(computed && *computed == "rgb(0,128,0)");
    auto* inside = by_id(sp->document()->root.get(), "inside");
    CHECK(inside != nullptr);
    sp->set_viewport(100, 30);
  }
  {
    auto sp = make_session("<!doctype html><html><body><div id='sty'></div><script>"
        "var s=document.getElementById('sty').style; s.backgroundColor='red'; s.columnCount='2'; s.gridTemplateColumns='1fr 2fr';"
        "s.maskImage='url(x)'; s.outlineOffset='3px'; s.animationName='pulse'; s.transitionDuration='2s'; s.zIndex='7';"
        "s.cssFloat='left'; s.webkitTransform='translateX(1px)'; s.setProperty('--tone','blue','important');"
        "var e=document.getElementById('sty'); e.setAttribute('data-style',s.getPropertyValue('background-color')+'|'+s.getPropertyValue('column-count')+'|'+s.getPropertyValue('grid-template-columns')+'|'+s.getPropertyValue('mask-image')+'|'+s.getPropertyValue('outline-offset')+'|'+s.getPropertyValue('animation-name')+'|'+s.getPropertyValue('transition-duration')+'|'+s.getPropertyValue('z-index')+'|'+s.getPropertyValue('float')+'|'+s.getPropertyValue('-webkit-transform')+'|'+s.getPropertyValue('--tone')+'|'+s.getPropertyPriority('--tone'));"
        "e.setAttribute('data-list',String(s.length)+':'+s.item(0)+':'+s.item(s.length-1)+':'+String(s.cssText.indexOf('background-color')>=0));"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "sty");
    const std::string* v = el ? el->attr("data-style") : nullptr;
    CHECK(v && v->find("red|2|1fr 2fr|url(x)|3px|pulse|2s|7|left|translateX(1px)|blue|important") == 0);
    v = el ? el->attr("data-list") : nullptr;
    CHECK(v && v->find("11:background-color:--tone:true") == 0);
  }
  {
    auto sp = make_session("<!doctype html><html><body><div id='mq'></div><script>"
        "var e=document.getElementById('mq'), q=matchMedia('(min-width: 700px) and (orientation: landscape)');"
        "e.setAttribute('data-mm',String(q.matches)+':'+innerWidth+':'+innerHeight+':'+matchMedia('(color)').matches+':'+matchMedia('invalid query').matches);"
        "var changes=0, sizes=0; q.addEventListener('change',function(ev){changes++;e.setAttribute('data-trusted',String(ev.isTrusted));});"
        "q.onchange=function(){changes++;e.setAttribute('data-change-count',String(changes));}; window.addEventListener('resize',function(){sizes++;e.setAttribute('data-size-count',String(sizes));});"
        "e.setAttribute('data-cs',String(CSS.supports('(display: flex)'))+':'+String(CSS.supports('(display: definitely-not-a-display)'))+':'+String(CSS.supports('(unknown-prop: 1px)'))+':'+String(CSS.supports('selector(div > p)'))+':'+String(CSS.supports('selector(div >)')));"
        "e.setAttribute('data-esc',CSS.escape('1x')+'|'+CSS.escape('-1x')+'|'+CSS.escape('a\\n')+'|'+CSS.escape('é'));"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "mq");
    const std::string* v = el ? el->attr("data-mm") : nullptr;
    CHECK(v && *v == "false:640:384:true:false");
    v = el ? el->attr("data-cs") : nullptr;
    CHECK(v && *v == "true:false:false:true:false");
    v = el ? el->attr("data-esc") : nullptr;
    CHECK(v && v->find("\\31 x|-\\31 x|a\\a ") == 0 && v->find("é") != std::string::npos);
    sp->set_viewport(100, 30);
    v = el ? el->attr("data-trusted") : nullptr; CHECK(v && *v == "true");
    v = el ? el->attr("data-change-count") : nullptr; CHECK(v && *v == "2");
    v = el ? el->attr("data-size-count") : nullptr; CHECK(v && *v == "1");
  }
  {
    auto sp = make_session("<!doctype html><html><head><style>.parent { color: red; --tone: blue; } .child { background-color: yellow; font-weight: bold; } @media (min-width: 700px) { .child { color: green; } } .child::before { content: 'x'; color: blue; }</style></head><body><div class='parent'><span id='computed' class='child' style='color: red'></span></div><script>"
        "var e=document.getElementById('computed'), c=getComputedStyle(e); e.setAttribute('data-c',c.color+'|'+c.backgroundColor+'|'+c.fontWeight+'|'+c.getPropertyValue('--tone'));"
        "var p=getComputedStyle(e,'::before'); e.setAttribute('data-p',p.color); var u=getComputedStyle(e,'::unknown'); e.setAttribute('data-u',String(u.length));"
        "c.setProperty('color','blue'); e.setAttribute('data-ro',getComputedStyle(e).color);"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "computed");
    const std::string* v = el ? el->attr("data-c") : nullptr;
    CHECK(v && v->find("rgb(128,0,0)|rgb(128,128,0)|bold|blue") != std::string::npos);
    v = el ? el->attr("data-p") : nullptr; CHECK(v && *v == "rgb(0,0,128)");
    v = el ? el->attr("data-u") : nullptr; CHECK(v && *v == "0");
    v = el ? el->attr("data-ro") : nullptr; CHECK(v && *v == "rgb(128,0,0)");
  }
  {
    auto sp = make_session("<!doctype html><html><head><style>.x { color: red; }</style></head><body><div class='x' id='css'></div><script>"
        "var sh=document.styleSheets[0]; var n=sh.cssRules.length; sh.insertRule('#css { color: blue; }', n);"
        "document.getElementById('css').setAttribute('data-cssom', String(document.styleSheets.length)+':'+sh.cssRules.length+':'+sh.cssRules.item(1).selectorText);"
        "var m=window.matchMedia('screen'); document.getElementById('css').setAttribute('data-mq', String(m.matches));"
        "document.getElementById('css').setAttribute('data-supports', String(CSS.supports('color','red'))+':'+CSS.escape('a b'));"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "css");
    const std::string* value = el ? el->attr("data-cssom") : nullptr;
    CHECK(value && *value == "1:2:#css");
    value = el ? el->attr("data-mq") : nullptr;
    CHECK(value && *value == "true");
    value = el ? el->attr("data-supports") : nullptr;
    CHECK(value && value->find("true:") == 0);
  }
  {
    // Basic DOM manipulation, title, attributes, querySelector, innerHTML.
    auto sp = make_session(
        "<!doctype html><html><head><title>Old</title></head><body>"
        "<div id='a'>first</div>"
        "<script>"
        "document.title='New';"
        "var d=document.getElementById('a');"
        "d.textContent='changed';"
        "d.setAttribute('data-x','1');"
        "var p=document.createElement('p'); p.id='p2'; p.textContent='para';"
        "document.body.appendChild(p);"
        "var b=document.createElement('b'); b.textContent='bold';"
        "document.querySelector('p').appendChild(b);"
        "document.getElementById('p2').innerHTML += '<i>it</i>';"
        "if(document.documentElement.tagName!=='HTML') throw new Error('tag');"
        "if(!d.classList.contains('x')) d.classList.add('x');"
        "if(document.querySelectorAll('body *').length!==5) throw new Error('count ' + document.querySelectorAll('body *').length);"
        "</script></body></html>",
        "https://example.test/page");
    auto& s = *sp;
    pump(s, 10);
    auto* d = by_id(s.document()->root.get(), "a");
    CHECK(s.title() == "New");
    CHECK(d != nullptr);
    CHECK(d && text_of(d) == "changed");
    CHECK(d && d->has_attr("data-x"));
    auto* p2 = by_id(s.document()->root.get(), "p2");
    CHECK(p2 != nullptr);
    CHECK(p2 && text_of(p2) == "paraboldit");
    CHECK(d && d->has_attr("class"));
    CHECK(s.take_navigations().empty());
  }
  {
    // Event dispatch, bubbling, preventDefault, inline handlers.
    auto sp = make_session(
        "<!doctype html><html><body>"
        "<div id='outer'><button id='btn'>Go</button></div>"
        "<a id='lnk' href='https://example.test/next'>Next</a>"
        "<script>"
        "window.log=[];"
        "var o=document.getElementById('outer');"
        "var b=document.getElementById('btn');"
        "o.addEventListener('click', function(e){ log.push('outer'); });"
        "b.addEventListener('click', function(e){ log.push('btn'); e.preventDefault(); });"
        "var a2=document.createElement('a'); a2.setAttribute('href','/auto'); document.body.appendChild(a2); a2.click();"
        "</script></body></html>",
        "https://example.test/");
    auto& s = *sp;
    pump(s, 10);
    auto* btn = by_id(s.document()->root.get(), "btn");
    CHECK(btn != nullptr);
    CHECK(!s.dispatch_event(btn, "click", true, true));
    // Link default action not triggered by dispatch_event itself; listener cancel works.
    auto* lnk = by_id(s.document()->root.get(), "lnk");
    CHECK(s.dispatch_event(lnk, "click", true, true));
    auto navs = s.take_navigations();
    CHECK(navs.size() == 1);
    if (navs.size() == 1) {
      CHECK(navs[0].kind == dom::NavKind::Navigate);
      CHECK(navs[0].url == "https://example.test/auto");
    }
  }
  {
    // Timers, clearTimeout, microtasks / promises.
    auto sp = make_session(
        "<!doctype html><html><body><div id='o'></div><script>"
        "window.n=0;"
        "setTimeout(function(){ document.getElementById('o').textContent += 'A'; }, 0);"
        "var id=setTimeout(function(){ document.getElementById('o').textContent += 'X'; }, 5);"
        "clearTimeout(id);"
        "var count=0; var iv=setInterval(function(){ count++; if(count===2){ clearInterval(iv); } }, 2);"
        "Promise.resolve().then(function(){ document.getElementById('o').textContent += 'P'; });"
        "document.addEventListener('DOMContentLoaded', function(){ document.getElementById('o').textContent += 'D'; });"
        "</script></body></html>",
        "https://example.test/");
    auto& s = *sp;
    pump(s, 80);
    auto* o = by_id(s.document()->root.get(), "o");
    CHECK(o != nullptr);
    CHECK(o && text_of(o) == "PDA");
    CHECK(!s.has_pending_work());
  }
  {
    // history / location navigations.
    auto sp = make_session(
        "<!doctype html><html><body><script>"
        "history.pushState({}, '', '/two?x=1');"
        "location.href='/three';"
        "</script></body></html>",
        "https://example.test/one");
    auto& s = *sp;
    pump(s, 10);
    auto navs = s.take_navigations();
    CHECK(navs.size() == 2);
    if (navs.size() == 2) {
      CHECK(navs[0].kind == dom::NavKind::PushState);
      CHECK(navs[0].url == "https://example.test/two?x=1");
      CHECK(navs[1].kind == dom::NavKind::Navigate);
      CHECK(navs[1].url == "https://example.test/three");
    }
    CHECK(s.url() == "https://example.test/two?x=1");
  }
  {
    // Style API and cookie.
    auto sp = make_session(
        "<!doctype html><html><body><div id='s'></div><script>"
        "var el=document.getElementById('s');"
        "el.style.backgroundColor='red';"
        "el.style.setProperty('color','blue','important');"
        "document.cookie='a=1';"
        "</script></body></html>",
        "https://example.test/");
    auto& s = *sp;
    pump(s, 10);
    auto* el = by_id(s.document()->root.get(), "s");
    CHECK(el != nullptr);
    const std::string* st = el ? el->attr("style") : nullptr;
    CHECK(st != nullptr && st->find("background-color: red") != std::string::npos);
    CHECK(st != nullptr && st->find("color: blue !important") != std::string::npos);
  }
  {
    // Syntax/runtime errors in scripts do not abort the session.
    auto sp = make_session(
        "<!doctype html><html><body><div id='x'></div><script>"
        "throw new Error('boom');"
        "</script><script>document.getElementById('x').textContent='ok';</script>"
        "</body></html>",
        "https://example.test/");
    auto& s = *sp;
    pump(s, 10);
    auto* x = by_id(s.document()->root.get(), "x");
    CHECK(x && text_of(x) == "ok");
  }
  {
    // location.hash updates the document URL same-document; selectors.
    auto sp = make_session(
        "<!doctype html><html><body>"
        "<div id='a' class='x y'>a</div><div class='x'>b</div>"
        "<script>"
        "location.hash='sec';"
        "window.gotUrl=document.URL;"
        "window.nClass=document.getElementsByClassName('x y').length;"
        "window.nTag=document.getElementsByTagName('DIV').length;"
        "</script></body></html>",
        "https://example.test/page");
    auto& s = *sp;
    pump(s, 10);
    CHECK(s.url() == "https://example.test/page#sec");
    auto navs = s.take_navigations();
    CHECK(navs.size() == 1);
    if (navs.size() == 1) {
      CHECK(navs[0].kind == dom::NavKind::PushState);
      CHECK(navs[0].url == "https://example.test/page#sec");
    }
  }
  {
    // getElementsByClassName requires every requested class token.
    auto sp = make_session(
        "<!doctype html><html><body>"
        "<div id='a' class='x y'>a</div><div id='b' class='x'>b</div>"
        "<div id='c' class='  y	x  z '>c</div>"
        "<script>"
        "if(document.getElementsByClassName('x y').length!==2) throw new Error('class');"
        "if(document.getElementsByClassName('y').length!==2) throw new Error('y');"
        "if(document.getElementsByTagName('DIV').length!==3) throw new Error('tag');"
        "document.getElementById('a').textContent='ok';"
        "</script></body></html>",
        "https://example.test/");
    auto& s = *sp;
    pump(s, 10);
    auto* a = by_id(s.document()->root.get(), "a");
    CHECK(a != nullptr && text_of(a) == "ok");
  }
  std::printf("DOM tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
