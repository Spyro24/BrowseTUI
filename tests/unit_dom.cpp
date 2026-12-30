// Unit tests for btui's DOM scripting session (no network).
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <cmath>
#include <string>
#include <thread>

#include "dom/scripting.hpp"
#include "html/parser.hpp"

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

bool pump_until(dom::ScriptSession& s, const std::function<bool()>& pred, int timeout_ms = 4000) {
  const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms * kSlowFactor);
  for (;;) {
    s.tick();
    if (pred()) return true;
    if (std::chrono::steady_clock::now() >= end) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
  }
}

std::unique_ptr<dom::ScriptSession> make_session(const std::string& html, const std::string& url,
                                                  int vw = 0, int vh = 0) {
  auto parsed = html::parse_html(html, {.scripting = true});
  auto s = std::make_unique<dom::ScriptSession>(parsed.doc, url);
  if (vw > 0 && vh > 0) s->set_viewport(vw, vh);
  s->start();
  return s;
}
}  // namespace

int main() {
  {
    auto sp = make_session("<!doctype html><html><head><style>"
        "@import 'inc.css' screen;"
        "@namespace svg 'http://www.w3.org/2000/svg';"
        ".x { color: red; }"
        "@media screen { .y { color: blue; } }"
        "@supports (display: flex) { .z { display: flex; } }"
        "@keyframes pulse { from { opacity: 0; } to { opacity: 1; } }"
        "@font-face { font-family: demo; src: url(demo.woff); }"
        "@property --tone { syntax: '<color>'; inherits: true; initial-value: red; }"
        "@container card (min-width: 400px) { .c { color: green; } }"
        "@scope (.root) to (.limit) { .s { color: black; } }"
        "@layer theme { .l { color: white; } }"
        "@page :first { margin: 1cm; }"
        "@counter-style thumbs { system: cyclic; symbols: 'x'; suffix: ' '; }"
        "</style></head><body><script>"
        "var sh=document.styleSheets[0], a=sh.cssRules;"
        "var im=a.item(0), ns=a.item(1), r=a.item(2), m=a.item(3), su=a.item(4), k=a.item(5), f=a.item(6), p=a.item(7), c=a.item(8), sc=a.item(9), ly=a.item(10), pg=a.item(11), cs=a.item(12);"
        "var ok=a instanceof CSSRuleList && a[2]===r && a.item(999)===null && document.styleSheets instanceof StyleSheetList && document.styleSheets.item(0)===sh && document.styleSheets.item(999)===null;"
        "ok=ok && im instanceof CSSImportRule && ns instanceof CSSNamespaceRule && r instanceof CSSStyleRule && m instanceof CSSMediaRule && su instanceof CSSSupportsRule;"
        "ok=ok && k instanceof CSSKeyframesRule && f instanceof CSSFontFaceRule && p instanceof CSSPropertyRule && c instanceof CSSContainerRule && sc instanceof CSSScopeRule && ly instanceof CSSLayerBlockRule && pg instanceof CSSPageRule && cs instanceof CSSCounterStyleRule;"
        "ok=ok && r instanceof CSSRule && m instanceof CSSRule && k instanceof CSSRule && c instanceof CSSRule;"
        "ok=ok && CSSRule.STYLE_RULE===1 && CSSRule.IMPORT_RULE===3 && CSSRule.MEDIA_RULE===4 && CSSRule.FONT_FACE_RULE===5 && CSSRule.PAGE_RULE===6 && CSSRule.KEYFRAMES_RULE===7 && CSSRule.KEYFRAME_RULE===8 && CSSRule.NAMESPACE_RULE===10 && CSSRule.COUNTER_STYLE_RULE===11 && CSSRule.SUPPORTS_RULE===12 && CSSRule.DOCUMENT_RULE===13;"
        "ok=ok && CSSRule.prototype.MEDIA_RULE===4 && r.STYLE_RULE===1 && r.type===CSSRule.STYLE_RULE;"
        "ok=ok && r.parentStyleSheet===sh && m.parentRule===null && m.cssRules[0].parentRule===m && m.cssRules[0].parentStyleSheet===sh;"
        "ok=ok && im.href==='inc.css' && im.media.mediaText==='screen' && im.styleSheet instanceof CSSStyleSheet;"
        "ok=ok && ns.prefix==='svg' && ns.namespaceURI==='http://www.w3.org/2000/svg';"
        "ok=ok && m.media.mediaText==='screen' && m.media.length===1 && m.media.item(0)==='screen' && m.conditionText==='screen';"
        "ok=ok && c.containerName==='card' && c.containerQuery==='(min-width: 400px)' && sc.start==='.root' && sc.end==='.limit' && ly.name==='theme';"
        "ok=ok && p.name==='--tone' && p.syntax==='<color>' && p.inherits===true && p.initialValue==='red' && p.cssText.indexOf('inherits: true')>=0;"
        "ok=ok && pg.selectorText===':first' && pg.style instanceof CSSStyleDeclaration && pg.style.margin==='1cm';"
        "pg.style.margin='2cm'; pg.selectorText=':left';"
        "ok=ok && cs.name==='thumbs' && cs.cssText.indexOf('system: cyclic')>=0;"
        "ok=ok && k.name==='pulse' && k.cssRules instanceof CSSRuleList;"
        "var frame=k.findRule('from'); ok=ok && frame instanceof CSSKeyframeRule && frame.keyText==='from' && frame.parentRule===k && frame.parentStyleSheet===sh && frame.style instanceof CSSStyleDeclaration;"
        "frame.style.opacity='0.25'; frame.keyText='0%';"
        "k.appendRule('50% { opacity: .5; }'); ok=ok && k.cssRules.length===3 && !!k.findRule('50%'); k.deleteRule('50%');"
        "f.style.fontFamily='other'; ok=ok && f.style instanceof CSSStyleDeclaration && f.style.getPropertyValue('font-family')==='other';"
        "var k2=document.styleSheets[0].cssRules.item(5), f0=k2.findRule('0%');"
        "ok=ok && !!f0 && f0.style.opacity==='0.25';"
        "document.body.setAttribute('data-hierarchy',String(ok)+':'+k.cssRules.length+':'+p.name+':'+m.conditionText+':'+f0.keyText);"
        "</script></body></html>", "https://example.test/");
    auto* body = find_tag(sp->document()->root.get(), "body");
    const std::string* v = body ? body->attr("data-hierarchy") : nullptr;
    CHECK(v && *v == "true:2:--tone:screen:0%");
    auto* style = find_tag(sp->document()->root.get(), "style");
    CHECK(style && text_of(style).find("font-family: other") != std::string::npos);
    CHECK(style && text_of(style).find("50%") == std::string::npos);
    CHECK(style && text_of(style).find("0% {opacity: 0.25;}") != std::string::npos);
    CHECK(style && text_of(style).find("@page :left {margin: 2cm;}") != std::string::npos);
  }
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
    // Standard URL/URLSearchParams boot APIs and document.baseURI.
    auto sp = make_session(
        "<!doctype html><html><head><base href='/assets/'></head><body><div id='out'></div><script>"
        "var out=[];"
        "var u=new URL('https://Example.TEST:443/a/b?x=1&x=2#h');"
        "out.push(u.href);"
        "out.push(u.origin);"
        "out.push(u.protocol+'|'+u.host+'|'+u.hostname+'|'+u.port+'|'+u.pathname+'|'+u.search+'|'+u.hash);"
        "out.push(u.searchParams.get('x')+':'+u.searchParams.getAll('x').join(',')+':'+u.searchParams.size+':'+String(u.searchParams.has('z')));"
        "u.searchParams.set('y','hello world'); u.searchParams.append('x','3'); u.searchParams.delete('y'); u.searchParams.set('z','a b');"
        "out.push(u.search); out.push(u.searchParams.get('z'));"
        "u.hash='new'; u.pathname='/c'; out.push(u.pathname+u.hash+'|'+u.href);"
        "out.push(new URL('../next?q=2','https://example.test/a/b/c').href);"
        "out.push(document.baseURI);"
        "out.push(String(URL.canParse('https://example.test/x'))+':'+String(URL.canParse('not a url')));"
        "var bad=false; try { new URL('::bad'); } catch(e) { bad=e.name==='TypeError'; } out.push(String(bad));"
        "var p2=new URLSearchParams('?a=1&a=2&b=x+y');"
        "out.push(p2.get('a')+':'+p2.getAll('a').join(',')+':'+p2.get('b')+':'+p2.toString());"
        "p2.sort(); out.push(p2.toString()); p2.append('c','3'); p2.delete('a'); out.push(p2.toString());"
        "out.push(u.searchParams.entries().length+':'+u.searchParams.keys().join(',')+':'+u.searchParams.values().join(','));"
        "out.push(new URLSearchParams([['q', \"don't ~\"]]).toString());"
        "document.getElementById('out').setAttribute('data-url',out.join('|'));"
        "</script></body></html>", "https://example.test/page");
    pump(*sp, 10);
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* v = out ? out->attr("data-url") : nullptr;
    CHECK(v && *v ==
        "https://example.test/a/b?x=1&x=2#h|https://example.test|https:|example.test|example.test||/a/b|?x=1&x=2|#h|"
        "1:1,2:2:false|?x=1&x=2&x=3&z=a+b|a b|/c#new|https://example.test/c?x=1&x=2&x=3&z=a+b#new|"
        "https://example.test/a/next?q=2|https://example.test/assets/|true:false|true|"
        "1:1,2:x y:a=1&a=2&b=x+y|a=1&a=2&b=x+y|b=x+y&c=3|4:x,x,x,z:1,2,3,a b|q=don%27t+%7E");
  }
  {
    // localStorage/sessionStorage boot APIs and per-session isolation.
    auto sp = make_session(
        "<!doctype html><html><body><script>"
        "localStorage.setItem('theme','dark'); localStorage.setItem('count','2');"
        "var a=localStorage.length+':'+localStorage.getItem('theme')+':'+localStorage.key(0)+':'+localStorage.key(9)+':'+String(localStorage.getItem('missing'));"
        "localStorage.removeItem('theme');"
        "var b=localStorage.length+':'+String(localStorage.getItem('theme'));"
        "localStorage.clear();"
        "var c=localStorage.length+':'+String(localStorage.getItem('count'));"
        "sessionStorage.setItem('s','1');"
        "localStorage.flash='yes';"
        "var dl=localStorage.length+':'+localStorage.key(0);"
        "var d=sessionStorage.getItem('s')+':'+String(localStorage.getItem('s'))+':'+String(localStorage.getItem('flash'))+':'+localStorage.flash;"
        "localStorage.clear();"
        "var e=localStorage.length+':'+String(localStorage.getItem('flash'))+':'+String(localStorage.flash);"
        "document.body.setAttribute('data-storage',a+'|'+b+'|'+c+'|'+d+'|'+dl+'|'+e);"
        "</script></body></html>", "https://example.test/");
    pump(*sp, 10);
    auto* body = find_tag(sp->document()->root.get(), "body");
    const std::string* v = body ? body->attr("data-storage") : nullptr;
    CHECK(v && *v == "2:dark:theme:null:null|1:null|0:null|1:null:yes:yes|1:flash|0:null:undefined");
    // A second session has its own storage objects.
    auto sp2 = make_session(
        "<!doctype html><html><body><script>document.body.setAttribute('data-storage',String(localStorage.getItem('flash')));</script></body></html>",
        "https://example.test/");
    pump(*sp2, 10);
    auto* body2 = find_tag(sp2->document()->root.get(), "body");
    const std::string* v2 = body2 ? body2->attr("data-storage") : nullptr;
    CHECK(v2 && *v2 == "null");
  }
  {
    // Select/option/radio/checkbox form semantics and click events.
    auto sp = make_session(
        "<!doctype html><html><body><form id='f'>"
        "<select id='s'><option>Alpha</option><option value='b'>Beta</option><option selected>Gamma</option></select>"
        "<input type='radio' name='g' id='r1' checked><input type='radio' name='g' id='r2'>"
        "<input type='checkbox' id='c'></form><div id='o'></div><script>"
        "var s=document.getElementById('s'), r1=document.getElementById('r1'), r2=document.getElementById('r2');"
        "var c=document.getElementById('c'), out=[];"
        "out.push(s.type+':'+s.value+':'+s.selectedIndex+':'+s.options.length+':'+s.options[0].value+':'+s.options[1].value);"
        "s.value='Alpha'; out.push(s.value+':'+s.selectedIndex+':'+String(s.options[0].selected)+':'+String(s.options[2].selected));"
        "s.selectedIndex=1; out.push(s.value+':'+s.selectedIndex+':'+String(s.options[1].selected)+':'+String(s.options[0].selected));"
        "var changes=0; c.addEventListener('change',function(){ changes++; }); c.click();"
        "out.push('c:'+String(c.checked)+':'+changes);"
        "r2.checked=true; out.push('r:'+String(r1.checked)+':'+String(r2.checked));"
        "r1.click(); out.push('r2:'+String(r1.checked)+':'+String(r2.checked));"
        "document.getElementById('o').setAttribute('data-form',out.join('|'));"
        "</script></body></html>", "https://example.test/");
    pump(*sp, 10);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-form") : nullptr;
    CHECK(v && *v == "select-one:Gamma:2:3:Alpha:b|Alpha:0:true:false|b:1:true:false|c:true:1|r:false:true|r2:true:false");
  }
  {
    // Option selectedness stays consistent for explicit none and multiple select.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <select id="s"><option>A</option><option>B</option><option selected>C</option></select>
        <select id="m" multiple><option value="a">A</option><option value="b">B</option><option value="c">C</option></select>
        <div id="o"></div><script>
        var s=document.getElementById('s'), m=document.getElementById('m'), out=[];
        out.push(String(s.options[0].selected)+':'+String(s.options[2].selected)+':'+s.selectedIndex);
        s.value='missing'; out.push(s.value+':'+s.selectedIndex+':'+s.selectedOptions.length);
        s.selectedIndex=-1; out.push(s.value+':'+s.selectedIndex+':'+String(s.options[0].selected));
        s.selectedIndex=1; out.push(s.value+':'+s.selectedIndex+':'+String(s.options[1].selected));
        s.options[1].selected=false; out.push('idx'+s.selectedIndex+':'+String(s.options[1].selected));
        m.options[0].selected=true; m.options[2].selected=true; out.push('multi:'+m.selectedOptions.length);
        m.value='b'; out.push('mv:'+m.value+':'+m.selectedOptions.length+':'+String(m.options[0].selected)+':'+String(m.options[1].selected)+':'+String(m.options[2].selected));
        document.getElementById('o').setAttribute('data-sel2', out.join('|'));
        </script></body></html>)BTUI_HTML", "https://example.test/sel2");
    pump(*sp, 10);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-sel2") : nullptr;
    CHECK(v && *v == "false:true:2|:-1:0|:-1:false|B:1:true|idx-1:false|multi:2|mv:b:1:false:true:false");
  }
  {
    // Base URL resolution for element URLs, document.currentScript and MIME params.
    auto sp = make_session(
        "<!doctype html><html><head><base href='/sub/'></head><body>"
        "<a id='a' href='next.html'>next</a><img id='img' src='pic.png'>"
        "<script id='s1' type='text/javascript; charset=utf-8'>window.cs1=document.currentScript?document.currentScript.id:'none';</script>"
        "<script id='s2'>window.cs2=document.currentScript?document.currentScript.id:'none';"
        "setTimeout(function(){ var cs3=document.currentScript?document.currentScript.id:'null';"
        "var a=document.getElementById('a'), img=document.getElementById('img');"
        "document.body.setAttribute('data-script',window.cs1+':'+window.cs2+':'+cs3+'|'+a.href+'|'+img.src+'|'+document.baseURI); },0);</script>"
        "</body></html>", "https://example.test/dir/page");
    pump(*sp, 10);
    auto* body = find_tag(sp->document()->root.get(), "body");
    const std::string* v = body ? body->attr("data-script") : nullptr;
    CHECK(v && *v == "s1:s2:null|https://example.test/sub/next.html|https://example.test/sub/pic.png|https://example.test/sub/");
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
    // Trusted mouse/pointer events carry coordinates and button state; click
    // cancellation blocks default actions, and link clicks run default_click.
    auto sp = make_session(
        "<!doctype html><html><body>"
        "<div id='outer'><button id='btn'>Go</button></div>"
        "<a id='lnk' href='/next'>Next</a>"
        "<p id='log'></p><script>"
        "var log=[];"
        "function sync(){ document.getElementById('log').setAttribute('data-log', log.join('|')); }"
        "var b=document.getElementById('btn');"
        "var types=['pointerdown','mousedown','pointerup','mouseup','click'];"
        "for (var i=0;i<types.length;i++) (function(t){ b.addEventListener(t, function(e){"
        "log.push(t+':'+e.clientX+','+e.clientY+':'+e.button+':'+e.buttons+':'+"
        "String(e instanceof PointerEvent)+':'+String(e instanceof MouseEvent)+':'+String(e.isTrusted));"
        "if (t==='click') e.preventDefault(); sync(); }); })(types[i]);"
        "var l=document.getElementById('lnk');"
        "l.addEventListener('click', function(e){ log.push('lclick:'+e.clientX+','+e.clientY+':'+"
        "e.button+':'+String(e.defaultPrevented)); sync(); });"
        "document.getElementById('outer').addEventListener('click', function(){ log.push('outer'); sync(); });"
        "</script></body></html>", "https://example.test/");
    auto& s = *sp;
    pump(s, 10);
    auto* btn = by_id(s.document()->root.get(), "btn");
    auto* log = by_id(s.document()->root.get(), "log");
    CHECK(btn != nullptr && log != nullptr);
    CHECK(s.dispatch_mouse_event(btn, "pointerdown", 24, 18, 0, 1));
    CHECK(s.dispatch_mouse_event(btn, "mousedown", 24, 18, 0, 1));
    CHECK(s.dispatch_mouse_event(btn, "pointerup", 24, 18, 0, 0));
    CHECK(s.dispatch_mouse_event(btn, "mouseup", 24, 18, 0, 0));
    CHECK(!s.dispatch_mouse_event(btn, "click", 24, 18, 0, 0));
    const std::string* v = log ? log->attr("data-log") : nullptr;
    CHECK(v && *v == "pointerdown:24,18:0:1:true:true:true|mousedown:24,18:0:1:false:true:true|"
                     "pointerup:24,18:0:0:true:true:true|mouseup:24,18:0:0:false:true:true|"
                     "click:24,18:0:0:false:true:true|outer");
    auto* lnk = by_id(s.document()->root.get(), "lnk");
    CHECK(lnk != nullptr);
    CHECK(s.click_node(lnk, 32, 36, 0, false, false, false));
    auto navs = s.take_navigations();
    CHECK(navs.size() == 1);
    if (navs.size() == 1) CHECK(navs[0].url == "https://example.test/next");
    v = log ? log->attr("data-log") : nullptr;
    CHECK(v && std::string(*v).find("lclick:32,36:0:false") != std::string::npos);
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
        "document.cookie='a=1; Path=/';"
        "var c1=document.cookie.split('; ').sort().join('|');"
        "document.cookie='b=2; Path=/';"
        "var c2=document.cookie.split('; ').sort().join('|');"
        "document.cookie='b=; Expires=Thu, 01-Jan-1970 00:00:00 GMT; Path=/';"
        "var c3=document.cookie.split('; ').sort().join('|');"
        "el.setAttribute('data-cookie',String(navigator.cookieEnabled)+'@'+c1+'@'+c2+'@'+c3);"
        "</script></body></html>",
        "https://cookie-test.example/dir/page");
    auto& s = *sp;
    pump(s, 10);
    auto* el = by_id(s.document()->root.get(), "s");
    CHECK(el != nullptr);
    const std::string* st = el ? el->attr("style") : nullptr;
    CHECK(st != nullptr && st->find("background-color: red") != std::string::npos);
    CHECK(st != nullptr && st->find("color: blue !important") != std::string::npos);
    const std::string* ck = el ? el->attr("data-cookie") : nullptr;
    CHECK(ck && *ck == "true@a=1@a=1|b=2@a=1");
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
  {
    auto sp = make_session(
        "<!doctype html><html><head>"
        "<style id='base'>#target { color: blue; }</style>"
        "<style id='toggled'>#target { color: red; }</style>"
        "<style id='off' disabled>#target { background-color: green; }</style>"
        "</head><body><div id='target'></div><script>"
        "var e=document.getElementById('target');"
        "var s1=document.styleSheets[1], s2=document.styleSheets[2];"
        "var c=getComputedStyle(e);"
        "var before=c.color+'|'+c.backgroundColor+'|'+String(s2.disabled);"
        "s1.disabled=true;"
        "var d1=s1.disabled+'|'+String(document.getElementById('toggled').hasAttribute('disabled'));"
        "var mid=getComputedStyle(e).color;"
        "s1.disabled=false;"
        "var after=getComputedStyle(e).color;"
        "CSS.registerProperty({name:'--accent', syntax:'<color>', inherits:false, initialValue:'red'});"
        "var accent=getComputedStyle(e).getPropertyValue('--accent');"
        "CSS.registerProperty({name:'--accent', syntax:'<color>', inherits:false, initialValue:'red'});"
        "var dup='ok';"
        "try { CSS.registerProperty({name:'--accent', syntax:'<number>', inherits:false, initialValue:'1'}); dup='none'; } catch (err) { dup=err.name; }"
        "var badName='ok'; try { CSS.registerProperty({name:'accent', syntax:'<color>', inherits:false, initialValue:'red'}); badName='none'; } catch (err) { badName=err.name; }"
        "var badSyntax='ok'; try { CSS.registerProperty({name:'--x', syntax:'', inherits:false, initialValue:'red'}); badSyntax='none'; } catch (err) { badSyntax=err.name; }"
        "var missingInit='ok'; try { CSS.registerProperty({name:'--x', syntax:'<color>', inherits:false}); missingInit='none'; } catch (err) { missingInit=err.name; }"
        "var badInit='ok'; try { CSS.registerProperty({name:'--x', syntax:'<color>', inherits:false, initialValue:'1px'}); badInit='none'; } catch (err) { badInit=err.name; }"
        "var badInherits='ok'; try { CSS.registerProperty({name:'--x', syntax:'<color>', inherits:1, initialValue:'red'}); badInherits='none'; } catch (err) { badInherits=err.name; }"
        "var badType='ok'; try { CSS.registerProperty({name:'--x', syntax:'<color>', inherits:false, initialValue:5}); badType='none'; } catch (err) { badType=err.name; }"
        "var star='ok'; CSS.registerProperty({name:'--free', syntax:'*', inherits:true});"
        "e.setAttribute('data-reg', before+'@'+d1+'@'+mid+'@'+after+'@'+accent+'@'+dup+'@'+badName+'@'+badSyntax+'@'+missingInit+'@'+badInit+'@'+badInherits+'@'+badType+'@'+star);"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "target");
    const std::string* v = el ? el->attr("data-reg") : nullptr;
    CHECK(v && *v == "rgb(128,0,0)|rgb(0, 0, 0)|true@true|true@rgb(0,0,128)@rgb(128,0,0)@red@InvalidModificationError@SyntaxError@SyntaxError@SyntaxError@SyntaxError@TypeError@SyntaxError@ok");
    const auto& regs = sp->registered_properties();
    CHECK(regs.size() == 2);
    const auto it = regs.find("--accent");
    CHECK(it != regs.end());
    if (it != regs.end()) {
      CHECK(it->second.syntax == "<color>");
      CHECK(it->second.inherits == false);
      CHECK(it->second.initial_value.has_value() && *it->second.initial_value == "red");
    }
  }
  {
    // getComputedStyle exposes object-fit and object-position for replaced elements.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#pic { object-fit: contain; object-position: right 10px bottom 20px; }"
        "</style></head><body><img id='pic'><script>"
        "var e=document.getElementById('pic'), c=getComputedStyle(e);"
        "e.setAttribute('data-obj', c.objectFit+'|'+c.objectPosition+'|'+c.getPropertyValue('object-fit')+'|'+c.getPropertyValue('object-position'));"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "pic");
    const std::string* v = el ? el->attr("data-obj") : nullptr;
    CHECK(v && *v == "contain|right 10px bottom 20px|contain|right 10px bottom 20px");
  }
  {
    // getComputedStyle exposes opacity and filter lists.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#fx { filter: brightness(0.5) grayscale(50%); opacity: 0.25; }"
        "#plain { }"
        "</style></head><body><div id='fx'>x</div><div id='plain'>y</div><script>"
        "var e=document.getElementById('fx'), c=getComputedStyle(e);"
        "e.setAttribute('data-fx', c.opacity+'|'+c.filter+'|'+c.getPropertyValue('opacity')+'|'+c.getPropertyValue('filter'));"
        "var p=document.getElementById('plain'), cp=getComputedStyle(p);"
        "p.setAttribute('data-plain', cp.opacity+'|'+cp.filter);"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "fx");
    const std::string* v = el ? el->attr("data-fx") : nullptr;
    CHECK(v && *v == "0.25|brightness(0.5) grayscale(0.5)|0.25|brightness(0.5) grayscale(0.5)");
    auto* el2 = by_id(sp->document()->root.get(), "plain");
    const std::string* v2 = el2 ? el2->attr("data-plain") : nullptr;
    CHECK(v2 && *v2 == "1|none");
  }
  {
    // getComputedStyle exposes content with URL and / alt serialization.
    auto sp = make_session(
        "<!doctype html><html><head><style>#c::before { content: url('a.png') / 'alt'; }</style></head>"
        "<body><div id='c'>x</div><script>"
        "var e=document.getElementById('c'), p=getComputedStyle(e,'::before');"
        "e.setAttribute('data-content', p.content+'|'+p.getPropertyValue('content')+'|'+getComputedStyle(e).content);"
        "</script></body></html>", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "c");
    const std::string* v = el ? el->attr("data-content") : nullptr;
    CHECK(v && *v == "url(\"https://example.test/a.png\") / \"alt\"|url(\"https://example.test/a.png\") / \"alt\"|none");
  }
  {
    // Typed attr() resolves in cascade, inline style, computed style and pseudo-elements.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#a { color: attr(data-c type(<color>)); background-color: attr(data-bg type(<color>)); "
        "width: attr(data-w type(<length>)); opacity: attr(data-o type(<number>)); "
        "transform: rotate(attr(data-a type(<angle>))); }"
        "#r { color: #0000ff; background-color: #ff0000; width: 24px; opacity: 0.5; transform: rotate(90deg); }"
        "#p { color: green; color: attr(missing type(<color>)); } #pr { color: green; }"
        "#spec { color: red; } #spec.hi { color: attr(data-c type(<color>)); }"
        "#inl { color: red; }"
        "#pin::before { content: 'x'; color: attr(data-c type(<color>)); }"
        "#prin::before { content: 'x'; color: #0000ff; }"
        "</style></head><body>"
        "<div id='a' data-c='#0000ff' data-bg='#ff0000' data-w='24px' data-o='0.5' data-a='90deg'></div>"
        "<div id='r'></div><div id='p'></div><div id='pr'></div>"
        "<div id='spec' class='hi' data-c='#0000ff'></div>"
        "<div id='inl' data-c='#0000ff' style='color: attr(data-c type(<color>))'></div>"
        "<div id='pin' data-c='#0000ff'></div><div id='prin'></div><div id='js' data-c='#0000ff'></div>"
        "<script>"
        "function c(id,pe){return getComputedStyle(document.getElementById(id),pe);}"
        "var a=c('a'), r=c('r');"
        "document.getElementById('a').setAttribute('data-a',"
        "[a.color,a.backgroundColor,a.width,a.opacity,a.transform].join('|')+'||'+"
        "[r.color,r.backgroundColor,r.width,r.opacity,r.transform].join('|'));"
        "document.getElementById('p').setAttribute('data-p', String(c('p').color===c('pr').color));"
        "document.getElementById('spec').setAttribute('data-spec', String(c('spec').color===r.color));"
        "document.getElementById('inl').setAttribute('data-inl', String(c('inl').color===r.color));"
        "document.getElementById('pin').setAttribute('data-pse',"
        "String(c('pin','::before').color===c('prin','::before').color));"
        "var j=document.getElementById('js'); j.style.color='attr(data-c type(<color>))';"
        "j.setAttribute('data-js', String(c('js').color===r.color));"
        "</script></body></html>", "https://example.test/");
    auto* a = by_id(sp->document()->root.get(), "a");
    const std::string* av = a ? a->attr("data-a") : nullptr;
    CHECK(av && *av == "rgb(0,0,128)|rgb(128,0,0)|24px|0.5|rotate(90deg)||rgb(0,0,128)|rgb(128,0,0)|24px|0.5|rotate(90deg)");
    auto* p = by_id(sp->document()->root.get(), "p");
    const std::string* pv = p ? p->attr("data-p") : nullptr;
    CHECK(pv && *pv == "true");
    auto* spec = by_id(sp->document()->root.get(), "spec");
    const std::string* sv = spec ? spec->attr("data-spec") : nullptr;
    CHECK(sv && *sv == "true");
    auto* inl = by_id(sp->document()->root.get(), "inl");
    const std::string* iv = inl ? inl->attr("data-inl") : nullptr;
    CHECK(iv && *iv == "true");
    auto* pin = by_id(sp->document()->root.get(), "pin");
    const std::string* psev = pin ? pin->attr("data-pse") : nullptr;
    CHECK(psev && *psev == "true");
    auto* js = by_id(sp->document()->root.get(), "js");
    const std::string* jv = js ? js->attr("data-js") : nullptr;
    CHECK(jv && *jv == "true");
  }
  {
    // getComputedStyle exposes list-style-type including custom @counter-style names and inheritance.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "@counter-style Thumbs { system: cyclic; symbols: \"x\"; }"
        "ul { list-style-type: Thumbs; }"
        "ol { list-style-type: upper-roman; }"
        "</style></head><body><ul id='u'><li id='li'>a</li></ul><ol id='o'><li>b</li></ol><script>"
        "var u=getComputedStyle(document.getElementById('u'));"
        "document.getElementById('u').setAttribute('data-u', u.listStyleType+'|'+u.getPropertyValue('list-style-type'));"
        "var li=getComputedStyle(document.getElementById('li'));"
        "document.getElementById('li').setAttribute('data-li', li.listStyleType);"
        "var o=getComputedStyle(document.getElementById('o'));"
        "document.getElementById('o').setAttribute('data-o', o.listStyleType);"
        "</script></body></html>", "https://example.test/");
    auto* u = by_id(sp->document()->root.get(), "u");
    const std::string* uv = u ? u->attr("data-u") : nullptr;
    CHECK(uv && *uv == "Thumbs|Thumbs");
    auto* li = by_id(sp->document()->root.get(), "li");
    const std::string* lv = li ? li->attr("data-li") : nullptr;
    CHECK(lv && *lv == "Thumbs");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* ov = o ? o->attr("data-o") : nullptr;
    CHECK(ov && *ov == "upper-roman");
  }
  {
    // getComputedStyle exposes list-style-image as none or url("...") and the
    // camelCase property reflects it.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "ul { list-style-image: url(\"https://example.test/a.png\"); }"
        "</style></head><body><ul id='u'><li>a</li></ul><ol id='o'><li>b</li></ol><script>"
        "var u=getComputedStyle(document.getElementById('u'));"
        "document.getElementById('u').setAttribute('data-u', u.listStyleImage+'|'+u.getPropertyValue('list-style-image'));"
        "var o=getComputedStyle(document.getElementById('o'));"
        "document.getElementById('o').setAttribute('data-o', o.listStyleImage+'|'+o.getPropertyValue('list-style-image'));"
        "</script></body></html>", "https://example.test/");
    auto* u = by_id(sp->document()->root.get(), "u");
    const std::string* uv = u ? u->attr("data-u") : nullptr;
    CHECK(uv && *uv == "url(\"https://example.test/a.png\")|url(\"https://example.test/a.png\")");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* ov = o ? o->attr("data-o") : nullptr;
    CHECK(ov && *ov == "none|none");
  }
  {
    // getComputedStyle serializes anonymous symbols() list-style-type and inherits it.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "ol { list-style-type: symbols(cyclic \"*\" \"+\"); }"
        "</style></head><body><ol id='o'><li id='li'>x</li></ol><script>"
        "var o=getComputedStyle(document.getElementById('o'));"
        "document.getElementById('o').setAttribute('data-o', o.listStyleType+'|'+o.getPropertyValue('list-style-type'));"
        "var li=getComputedStyle(document.getElementById('li'));"
        "document.getElementById('li').setAttribute('data-li', li.listStyleType);"
        "</script></body></html>", "https://example.test/");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* ov = o ? o->attr("data-o") : nullptr;
    CHECK(ov && *ov == "symbols(cyclic \"*\" \"+\")|symbols(cyclic \"*\" \"+\")");
    auto* li = by_id(sp->document()->root.get(), "li");
    const std::string* lv = li ? li->attr("data-li") : nullptr;
    CHECK(lv && *lv == "symbols(cyclic \"*\" \"+\")");
  }
  {
    // getComputedStyle exposes text-decoration longhands and inline style
    // camelCase properties accept them.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#d { color: blue; text-decoration: underline #ff0000 wavy 2px; text-underline-offset: 4px; text-decoration-skip-ink: none; }"
        "#plain { color: blue; }"
        "</style></head><body><div id='d'>x</div><div id='plain'>y</div><div id='empty'></div><script>"
        "var d=getComputedStyle(document.getElementById('d'));"
        "document.getElementById('d').setAttribute('data-d', d.textDecorationLine+'|'+d.textDecorationColor+'|'+d.textDecorationStyle+'|'+d.textDecorationThickness+'|'+d.textUnderlineOffset+'|'+d.textDecorationSkipInk+'|'+d.getPropertyValue('text-decoration-color')+'|'+d.getPropertyValue('text-decoration-thickness'));"
        "var p=getComputedStyle(document.getElementById('plain'));"
        "document.getElementById('plain').setAttribute('data-p', p.textDecorationLine+'|'+p.textDecorationColor+'|'+p.textDecorationStyle+'|'+p.textDecorationThickness+'|'+p.textUnderlineOffset+'|'+p.textDecorationSkipInk);"
        "var s=document.getElementById('empty').style;"
        "s.textDecorationColor='red'; s.textDecorationStyle='dotted'; s.textDecorationThickness='3px'; s.textUnderlineOffset='2px'; s.textDecorationSkipInk='all';"
        "document.getElementById('empty').setAttribute('data-s', s.getPropertyValue('text-decoration-color')+'|'+s.getPropertyValue('text-decoration-style')+'|'+s.getPropertyValue('text-decoration-thickness')+'|'+s.getPropertyValue('text-underline-offset')+'|'+s.getPropertyValue('text-decoration-skip-ink'));"
        "</script></body></html>", "https://example.test/");
    auto* d = by_id(sp->document()->root.get(), "d");
    const std::string* dv = d ? d->attr("data-d") : nullptr;
    CHECK(dv && *dv == "underline|rgb(128,0,0)|wavy|2px|4px|none|rgb(128,0,0)|2px");
    auto* p = by_id(sp->document()->root.get(), "plain");
    const std::string* pv = p ? p->attr("data-p") : nullptr;
    CHECK(pv && *pv == "none|rgb(0,0,128)|solid|auto|auto|auto");
    auto* e = by_id(sp->document()->root.get(), "empty");
    const std::string* ev = e ? e->attr("data-s") : nullptr;
    CHECK(ev && *ev == "red|dotted|3px|2px|all");
  }
  {
    // getComputedStyle exposes transform lists, individual transforms and
    // transform-origin; the individual properties do not inherit.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#t { transform: translate(10px, 20px) rotate(90deg) scale(2); transform-origin: left top 5px; }"
        "#p { translate: 10px 20%; rotate: x 90deg; scale: 2 3; }"
        "#u { transform: translateX(5px); transform: unset; }"
        "</style></head><body><div id='t'><span id='c'>c</span></div>"
        "<div id='p'>p</div><div id='u'>u</div><div id='d'>d</div><script>"
        "var t=getComputedStyle(document.getElementById('t'));"
        "document.getElementById('t').setAttribute('data-t', t.transform+'|'+t.transformOrigin+'|'+t.getPropertyValue('transform')+'|'+t.getPropertyValue('transform-origin'));"
        "var c=getComputedStyle(document.getElementById('c'));"
        "document.getElementById('c').setAttribute('data-c', c.transform+'|'+c.translate+'|'+c.rotate+'|'+c.scale+'|'+c.transformOrigin);"
        "var p=getComputedStyle(document.getElementById('p'));"
        "document.getElementById('p').setAttribute('data-p', p.translate+'|'+p.rotate+'|'+p.scale+'|'+p.getPropertyValue('translate')+'|'+p.getPropertyValue('rotate')+'|'+p.getPropertyValue('scale'));"
        "var u=getComputedStyle(document.getElementById('u'));"
        "document.getElementById('u').setAttribute('data-u', u.transform);"
        "var d=document.getElementById('d'), s=d.style;"
        "s.transform='translateX(10px)'; s.translate='10px 20px'; s.rotate='45deg'; s.scale='2'; s.transformOrigin='right bottom';"
        "var cd=getComputedStyle(d);"
        "d.setAttribute('data-s', s.getPropertyValue('transform')+'|'+s.getPropertyValue('translate')+'|'+s.getPropertyValue('rotate')+'|'+s.getPropertyValue('scale')+'|'+s.getPropertyValue('transform-origin')+'|'+cd.transform+'|'+cd.translate+'|'+cd.rotate+'|'+cd.scale+'|'+cd.transformOrigin);"
        "</script></body></html>", "https://example.test/");
    auto* t = by_id(sp->document()->root.get(), "t");
    const std::string* tv = t ? t->attr("data-t") : nullptr;
    CHECK(tv && *tv == "translate(10px, 20px) rotate(90deg) scale(2, 2)|0% 0% 5px|translate(10px, 20px) rotate(90deg) scale(2, 2)|0% 0% 5px");
    auto* c = by_id(sp->document()->root.get(), "c");
    const std::string* cv = c ? c->attr("data-c") : nullptr;
    CHECK(cv && *cv == "none|none|none|none|50% 50%");
    auto* p = by_id(sp->document()->root.get(), "p");
    const std::string* pv = p ? p->attr("data-p") : nullptr;
    CHECK(pv && *pv == "10px 20%|x 90deg|2 3|10px 20%|x 90deg|2 3");
    auto* u = by_id(sp->document()->root.get(), "u");
    const std::string* uv = u ? u->attr("data-u") : nullptr;
    CHECK(uv && *uv == "none");
    auto* d = by_id(sp->document()->root.get(), "d");
    const std::string* dv = d ? d->attr("data-s") : nullptr;
    CHECK(dv && *dv == "translateX(10px)|10px 20px|45deg|2|right bottom|translateX(10px)|10px 20px|45deg|2|100% 100%");
  }
  {
    // getComputedStyle exposes box-shadow/text-shadow, accepts inline
    // camelCase declarations, and rejects invalid shadow syntax.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#d { color: #0000ff; box-shadow: 1px 2px 3px 4px red, inset 0 0 0 1px rgb(0,255,0); text-shadow: 8px 16px; }"
        "#bad { box-shadow: 1px 1px red; box-shadow: 10% 1px blue; text-shadow: 8px 8px; text-shadow: 8px 8px 8px 8px red; }"
        "</style></head><body><div id='d'>x</div><div id='bad'>y</div><div id='i'></div><script>"
        "var d=getComputedStyle(document.getElementById('d'));"
        "document.getElementById('d').setAttribute('data-d', d.boxShadow+'|'+d.getPropertyValue('box-shadow')+'|'+d.textShadow+'|'+d.getPropertyValue('text-shadow'));"
        "var b=getComputedStyle(document.getElementById('bad'));"
        "document.getElementById('bad').setAttribute('data-b', b.boxShadow+'|'+b.textShadow);"
        "var s=document.getElementById('i').style;"
        "s.boxShadow='2px 3px 4px red'; s.textShadow='8px 16px rgb(0,255,0)';"
        "var c=getComputedStyle(document.getElementById('i'));"
        "document.getElementById('i').setAttribute('data-i', s.getPropertyValue('box-shadow')+'|'+s.getPropertyValue('text-shadow')+'|'+c.boxShadow+'|'+c.textShadow);"
        "</script></body></html>", "https://example.test/");
    auto* d = by_id(sp->document()->root.get(), "d");
    const std::string* dv = d ? d->attr("data-d") : nullptr;
    CHECK(dv && *dv == "1px 2px 3px 4px rgb(255,0,0), inset 0px 0px 0px 1px rgb(0,255,0)|1px 2px 3px 4px rgb(255,0,0), inset 0px 0px 0px 1px rgb(0,255,0)|8px 16px rgb(0,0,255)|8px 16px rgb(0,0,255)");
    auto* b = by_id(sp->document()->root.get(), "bad");
    const std::string* bv = b ? b->attr("data-b") : nullptr;
    CHECK(bv && *bv == "1px 1px rgb(255,0,0)|8px 8px currentcolor");
    auto* i = by_id(sp->document()->root.get(), "i");
    const std::string* iv = i ? i->attr("data-i") : nullptr;
    CHECK(iv && *iv == "2px 3px 4px red|8px 16px rgb(0,255,0)|2px 3px 4px rgb(255,0,0)|8px 16px rgb(0,255,0)");
  }
  {
    // getComputedStyle serializes gradient background-image and mask-image
    // layers, and inline style accepts gradient values.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#g { background-image: linear-gradient(to right, red, blue); "
        "mask-image: repeating-radial-gradient(circle closest-side at center, red 0%, blue 10%); }"
        "</style></head><body><div id='g'></div><div id='e'></div><script>"
        "var g=getComputedStyle(document.getElementById('g'));"
        "document.getElementById('g').setAttribute('data-g', g.backgroundImage+'|'+g.maskImage+'|'"
        "+g.getPropertyValue('background-image')+'|'+g.getPropertyValue('mask-image'));"
        "var s=document.getElementById('e').style;"
        "s.backgroundImage='linear-gradient(to right, red, blue)';"
        "s.maskImage='radial-gradient(circle, red, blue)';"
        "document.getElementById('e').setAttribute('data-e', s.getPropertyValue('background-image')+'|'"
        "+s.getPropertyValue('mask-image')+'|'+s.backgroundImage+'|'+s.maskImage);"
        "</script></body></html>", "https://example.test/");
    auto* g = by_id(sp->document()->root.get(), "g");
    const std::string* gv = g ? g->attr("data-g") : nullptr;
    const std::string lin = "linear-gradient(to right, rgb(255, 0, 0), rgb(0, 0, 255))";
    const std::string rad =
        "repeating-radial-gradient(circle closest-side at center, rgb(255, 0, 0) 0%, rgb(0, 0, 255) 10%)";
    CHECK(gv && *gv == lin + "|" + rad + "|" + lin + "|" + rad);
    auto* e = by_id(sp->document()->root.get(), "e");
    const std::string* ev = e ? e->attr("data-e") : nullptr;
    const std::string elin = "linear-gradient(to right, red, blue)";
    const std::string erad = "radial-gradient(circle, red, blue)";
    CHECK(ev && *ev == elin + "|" + erad + "|" + elin + "|" + erad);
  }
  {
    // getComputedStyle exposes border-radius shorthand and corner longhands;
    // invalid declarations are ignored while preserving earlier values.
    auto sp = make_session(
        "<!doctype html><html><head><style>"
        "#r { border-radius: 8px 16px 24px; }"
        "#e { border-radius: 50% 25%; border-bottom-left-radius: 10px 20px; }"
        "#bad { border-top-left-radius: 8px; border-top-left-radius: -4px;"
        " border-radius: 4px; border-radius: 4px / -2px; }"
        "</style></head><body><div id='r'>r</div><div id='e'>e</div><div id='bad'>b</div>"
        "<div id='i'></div><script>"
        "function v(id){var c=getComputedStyle(document.getElementById(id));"
        "return c.borderRadius+'|'+c.getPropertyValue('border-radius')+'|'+c.borderTopLeftRadius+'|'+c.borderTopRightRadius+'|'+c.borderBottomRightRadius+'|'+c.borderBottomLeftRadius+'|'+c.getPropertyValue('border-top-left-radius');}"
        "document.getElementById('r').setAttribute('data-r', v('r'));"
        "document.getElementById('e').setAttribute('data-e', v('e'));"
        "document.getElementById('bad').setAttribute('data-b', v('bad'));"
        "var s=document.getElementById('i').style;"
        "s.borderRadius='10px 20px'; s.borderTopLeftRadius='5px 15px';"
        "document.getElementById('i').setAttribute('data-i', s.getPropertyValue('border-radius')+'|'+s.getPropertyValue('border-top-left-radius')+'|'+v('i'));"
        "</script></body></html>", "https://example.test/");
    auto* r = by_id(sp->document()->root.get(), "r");
    const std::string* rv = r ? r->attr("data-r") : nullptr;
    CHECK(rv && *rv == "8px 16px 24px|8px 16px 24px|8px|16px|24px|16px|8px");
    auto* e = by_id(sp->document()->root.get(), "e");
    const std::string* ev = e ? e->attr("data-e") : nullptr;
    CHECK(ev && *ev == "50% 25% 50% 10px / 50% 25% 50% 20px|50% 25% 50% 10px / 50% 25% 50% 20px|50%|25%|50%|10px 20px|50%");
    auto* bad = by_id(sp->document()->root.get(), "bad");
    const std::string* bv = bad ? bad->attr("data-b") : nullptr;
    CHECK(bv && *bv == "4px|4px|4px|4px|4px|4px|4px");
    auto* i = by_id(sp->document()->root.get(), "i");
    const std::string* iv = i ? i->attr("data-i") : nullptr;
    CHECK(iv && *iv == "10px 20px|5px 15px|5px 20px 10px / 15px 20px 10px|5px 20px 10px / 15px 20px 10px|5px 15px|20px|10px|20px|5px 15px");
  }
  {
    // Constructable and adopted stylesheets apply to computed style and layout cascade.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head>
        <link rel="stylesheet" href="/site.css">
        <style>#target { color: red; }</style></head><body>
        <div id="target">x</div><script>
        var t = document.getElementById('target'), out = [];
        try {
          var cs = function () { return getComputedStyle(t).color; };
          out.push(cs());
          var sheet = new CSSStyleSheet();
          out.push(String(sheet instanceof CSSStyleSheet) + ':' + String(sheet.ownerNode === null) + ':' + String(sheet.href === null) + ':' + sheet.cssRules.length);
          sheet.replaceSync('#target { color: blue; }');
          out.push(String(sheet.cssRules.length) + ':' + sheet.cssRules[0].selectorText);
          document.adoptedStyleSheets = [sheet];
          out.push(cs());
          out.push(String(document.styleSheets.length));
          var dup = 'ok'; try { document.adoptedStyleSheets = [sheet, sheet]; dup = 'none'; } catch (e) { dup = e.name; }
          var doc = 'ok'; try { document.adoptedStyleSheets = [document.styleSheets[1]]; doc = 'none'; } catch (e) { doc = e.name; }
          var typ = 'ok'; try { document.adoptedStyleSheets = [{}]; typ = 'none'; } catch (e) { typ = e.name; }
          out.push(dup + ':' + doc + ':' + typ);
          sheet.insertRule('#target { background-color: yellow; }', 1);
          out.push(getComputedStyle(t).backgroundColor);
          sheet.deleteRule(0);
          out.push(cs());
          sheet.replaceSync('#target { color: green; }');
          out.push(cs());
          sheet.disabled = true; out.push(cs());
          sheet.disabled = false; out.push(cs());
          var printSheet = new CSSStyleSheet({ media: 'print' });
          printSheet.replaceSync('#target { color: black; }');
          document.adoptedStyleSheets = [sheet, printSheet];
          out.push(cs());
          var offSheet = new CSSStyleSheet({ disabled: true });
          offSheet.replaceSync('#target { color: blue; }');
          document.adoptedStyleSheets = [offSheet];
          out.push(cs());
          var redSheet = new CSSStyleSheet(); redSheet.replaceSync('#target { color: red; }');
          document.adoptedStyleSheets = [redSheet, sheet];
          out.push(cs());
          document.adoptedStyleSheets = [sheet, redSheet];
          out.push(cs());
          document.adoptedStyleSheets = [];
          out.push(cs());
          t.setAttribute('data-adopt', out.join('|'));
        } catch (err) { t.setAttribute('data-adopt', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "target");
    const std::string* v = el ? el->attr("data-adopt") : nullptr;
    CHECK(v && *v == "rgb(128,0,0)|true:true:true:0|1:#target|rgb(0,0,128)|2|NotAllowedError:NotAllowedError:TypeError|"
        "rgb(128,128,0)|rgb(128,0,0)|rgb(0,128,0)|rgb(128,0,0)|rgb(0,128,0)|rgb(0,128,0)|rgb(128,0,0)|rgb(0,128,0)|rgb(128,0,0)|rgb(128,0,0)");
  }
  {
    // Linked stylesheet rules are readable and editable through CSSOM; edits
    // become a stylesheet override used by computed style and browser layout.
    auto parsed = html::parse_html(R"BTUI_HTML(<!doctype html><html><head>
        <link rel="stylesheet" href="/site.css">
        <style>#t { background-color: yellow; }</style></head><body>
        <div id="t">x</div><script>
        var t = document.getElementById('t'), out = [];
        try {
          var sh = document.styleSheets[0];
          out.push(sh.href + ':' + sh.ownerNode.localName + ':' + sh.cssRules.length + ':' + sh.cssRules[0].selectorText + ':' + getComputedStyle(t).color);
          sh.cssRules[0].style.color = 'blue';
          out.push(sh.cssRules[0].style.color + ':' + getComputedStyle(t).color);
          sh.deleteRule(0);
          out.push(getComputedStyle(t).color + ':' + sh.cssRules.length);
          sh.insertRule('#t { color: green; }', 0);
          out.push(getComputedStyle(t).color);
          sh.disabled = true; out.push(getComputedStyle(t).color);
          sh.disabled = false; out.push(getComputedStyle(t).color);
          t.setAttribute('data-link', out.join('|'));
        } catch (err) { t.setAttribute('data-link', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", {.scripting = true});
    dom::ScriptSession sess(parsed.doc, "https://example.test/page");
    sess.set_external_css({{"https://example.test/site.css", "#t { color: red; }"}});
    sess.start();
    auto* el = by_id(sess.document()->root.get(), "t");
    const std::string* v = el ? el->attr("data-link") : nullptr;
    CHECK(v && *v == "https://example.test/site.css:link:1:#t:rgb(128,0,0)|blue:rgb(0,0,128)|rgb(0, 0, 0):0|rgb(0,128,0)|rgb(0, 0, 0)|rgb(0,128,0)");
    auto* link_node = find_tag(sess.document()->root.get(), "link");
    const auto& overrides = sess.link_css_overrides();
    const auto it = link_node ? overrides.find(link_node) : overrides.end();
    CHECK(link_node != nullptr && it != overrides.end());
    if (it != overrides.end()) CHECK(it->second.find("green") != std::string::npos);
  }
  {
    // Bracket access for custom properties on inline and computed style.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="s" style="--tone: red"></div><script>
        var el = document.getElementById('s'), st = el.style, out = [];
        try {
          out.push(st['--tone']);
          st['--tone'] = 'blue';
          out.push(st.getPropertyValue('--tone'));
          st.setProperty('--other', 'green');
          out.push(st['--other']);
          st['--other'] = 'yellow';
          out.push(st.getPropertyValue('--other'));
          st['--fresh'] = 'red';
          st.setProperty('--fresh', 'blue');
          out.push(st['--fresh'] + ':' + st.getPropertyValue('--fresh'));
          el.setAttribute('style', el.getAttribute('style') + '; --late: purple');
          out.push(el.style['--late']);
          var c = getComputedStyle(el);
          out.push(c['--tone'] + ':' + c.getPropertyValue('--tone') + ':' + c['--late']);
          el.setAttribute('data-b', out.join('|'));
        } catch (err) { el.setAttribute('data-b', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "s");
    const std::string* v = el ? el->attr("data-b") : nullptr;
    CHECK(v && *v == "red|blue|green|yellow|blue:blue|purple|blue:blue:purple");
  }
  {
    // CSS Typed OM values, unit factories, attributeStyleMap and computedStyleMap.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="t"></div><script>
        var el = document.getElementById('t'), out = [];
        try {
          var px = CSS.px(10);
          out.push(String(px instanceof CSSUnitValue) + ':' + px.value + ':' + px.unit + ':' + String(px));
          out.push(String(px.to('pt').value) + ':' + String(px.equals(new CSSUnitValue(10, 'px'))) + ':' + String(CSS.number(2).mul(3)));
          out.push(String(CSSStyleValue.parse('width', '12px') instanceof CSSUnitValue) + ':' + String(CSSStyleValue.parse('display', 'flex') instanceof CSSKeywordValue));
          out.push(String(CSSStyleValue.parseAll('x', '1px, 2px').length));
          var m = el.attributeStyleMap;
          m.set('width', CSS.px(24));
          m.set('display', new CSSKeywordValue('block'));
          out.push(el.style.width + ':' + el.style.display + ':' + String(m.has('width')) + ':' + m.size);
          var w = m.get('width');
          out.push(String(w instanceof CSSUnitValue) + ':' + w.value + ':' + w.unit);
          out.push(String(m.get('display') instanceof CSSKeywordValue) + ':' + String(m.get('missing') === undefined));
          var all = m.getAll('width'); out.push(String(all.length) + ':' + String(all[0]));
          var keys = [], vals = 0;
          m.forEach(function (v, k) { keys.push(k); vals++; });
          out.push(String(keys.indexOf('width') >= 0) + ':' + vals + ':' + String(m.entries().length === m.size) + ':' + String(m.values().length === m.size));
          m.delete('display'); out.push(String(el.style.display) + ':' + String(m.has('display')));
          m.set('height', '12px'); out.push(String(m.get('height') instanceof CSSUnitValue));
          m.clear(); out.push(String(el.style.width) + ':' + m.size);
          el.style.width = '24px'; el.style.opacity = '0.5';
          var cm = el.computedStyleMap();
          var cw = cm.get('width'), co = cm.get('opacity');
          out.push(String(cw instanceof CSSUnitValue) + ':' + cw.value + ':' + cw.unit + ':' + String(co));
          var ro = 'ok'; try { cm.set('width', CSS.px(1)); ro = 'none'; } catch (e) { ro = e.name; }
          var bad = 'ok'; try { new CSSUnitValue(1, 'bogus'); bad = 'none'; } catch (e) { bad = e.name; }
          out.push(ro + ':' + bad);
          el.setAttribute('data-typed', out.join('|'));
        } catch (err) { el.setAttribute('data-typed', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "t");
    const std::string* v = el ? el->attr("data-typed") : nullptr;
    CHECK(v && *v == "true:10:px:10px|7.5:true:6|true:true|2|24px:block:true:2|"
        "true:24:px|true:true|1:24px|true:2:true:true|:false|true|:0|"
        "true:24:px:0.5|NoModificationAllowedError:TypeError");
  }
  {
    // Web Animations: animation objects, keyframes, ticking, finish and cancel.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="a" style="opacity: 0.25"></div><div id="b"></div><div id="out"></div><script>
        window.res = {};
        var a = document.getElementById('a'), b = document.getElementById('b');
        try {
          var anim = a.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 60000, fill: 'forwards' });
          var kf = anim.effect.getKeyframes();
          res.head = String(anim instanceof Animation) + ':' + String(anim.effect instanceof KeyframeEffect) + ':' +
            a.getAnimations().length + ':' + document.getAnimations().length + ':' + kf.length + ':' + kf[0].offset + ':' + kf[1].offset + ':' + kf[1].opacity + ':' + anim.effect.getTiming().duration;
          res.initial = anim.playState + ':' + String(getComputedStyle(a).opacity < 1);
          res.finishFired = 0; res.finishPromise = 0;
          anim.onfinish = function () { res.finishFired++; };
          anim.finished.then(function () { res.finishPromise = 1; });
          var bAnim = b.animate([{ width: '8px', backgroundColor: 'red' }, { width: '24px', backgroundColor: 'blue' }], { duration: 50000, fill: 'both' });
          var cAnim = b.animate([{ opacity: 1 }, { opacity: 0 }], { duration: 100 });
          res.cancelPlay = cAnim.playState;
          res.cancelFired = 0; cAnim.oncancel = function () { res.cancelFired++; };
          cAnim.cancel();
          res.afterCancel = cAnim.playState + ':' + String(cAnim.currentTime);
          setTimeout(function () {
            var mid = document.getElementById('a');
            a.setAttribute('data-mid', anim.playState + ':' + getComputedStyle(mid).opacity);
          }, 50);
          setTimeout(function () {
            bAnim.finish(); anim.finish();
            setTimeout(function () {
              var o = document.getElementById('out');
              o.setAttribute('data-waapi', [res.head, res.initial, res.finishFired, res.finishPromise, res.cancelPlay, res.cancelFired, res.afterCancel,
                anim.playState, getComputedStyle(a).opacity, b.style.width, getComputedStyle(b).backgroundColor, b.getAnimations().length].join('|'));
            }, 20);
          }, 170);
        } catch (err) { document.getElementById('out').setAttribute('data-waapi', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump(*sp, 280);
    auto* a = by_id(sp->document()->root.get(), "a");
    const std::string* mid = a ? a->attr("data-mid") : nullptr;
    CHECK(mid && mid->find("running:") == 0);
    if (mid) {
      const size_t colon = mid->find(':');
      const double op = colon == std::string::npos ? -1 : std::stod(mid->substr(colon + 1));
      CHECK(op > 0.0 && op < 1.0);
    }
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* v = out ? out->attr("data-waapi") : nullptr;
    CHECK(v && *v == "true:true:1:1:2:0:1:1:60000|running:true|1|1|running|1|idle:null|finished|1|24px|rgb(0,0,128)|1");
  }
  {
    // Web Animations timing controls, pause/resume, computed timing and cancel rejection.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="d"></div><div id="out"></div><script>
        window.res = {};
        var d = document.getElementById('d');
        try {
          var anim = d.animate([{ opacity: 0 }, { opacity: 1 }], { duration: 60000, delay: 10, fill: 'forwards' });
          anim.effect.setKeyframes([{ opacity: 0.2 }, { opacity: 0.8 }]);
          res.kf = anim.effect.getKeyframes()[0].opacity + ':' + anim.effect.getKeyframes()[1].opacity;
          var c = d.animate([{ opacity: 1 }, { opacity: 0 }], { duration: 100 });
          c.finished.then(null, function (e) { window.cancelReject = e.name; });
          c.cancel();
          setTimeout(function () { anim.pause(); res.pausedAt = anim.currentTime; res.pauseState = anim.playState; }, 45);
          setTimeout(function () { res.pausedSame = anim.currentTime; res.stillPaused = anim.playState; window.cancelRejectNow = window.cancelReject || 'none'; anim.play(); }, 95);
          setTimeout(function () {
            var ct = anim.effect.getComputedTiming();
            anim.finish();
            document.getElementById('out').setAttribute('data-pause', [res.kf, res.pauseState, String(Math.abs(res.pausedSame - res.pausedAt) < 3), res.stillPaused,
              window.cancelRejectNow, anim.playState, String(ct.progress !== null)].join('|'));
          }, 140);
        } catch (err) { document.getElementById('out').setAttribute('data-pause', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump(*sp, 190);
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* v = out ? out->attr("data-pause") : nullptr;
    CHECK(v && *v == "0.2:0.8|paused|true|paused|AbortError|finished|true");
  }
  {
    // ResizeObserver / IntersectionObserver / CSS.highlights surfaces.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="o"></div><div id="h">hello</div><script>
        var o = document.getElementById('o'), h = document.getElementById('h'), out = [];
        try {
          var roCount = 0, ioCount = 0, roDrop = 0, ioDrop = 0;
          var ro = new ResizeObserver(function (entries) { roCount++; o.setAttribute('data-ro', String(entries.length) + ':' + String(entries[0].target === o) + ':' + entries[0].contentRect.width); });
          var io = new IntersectionObserver(function (entries) { ioCount++; o.setAttribute('data-io', String(entries.length) + ':' + String(entries[0].isIntersecting)); });
          ro.observe(o); io.observe(o);
          var ro2 = new ResizeObserver(function () { roDrop++; });
          var io2 = new IntersectionObserver(function () { ioDrop++; });
          ro2.observe(o); ro2.disconnect();
          io2.observe(o); io2.disconnect();
          var r = document.createRange();
          r.selectNodeContents(h);
          var sr = new StaticRange({ startContainer: o, startOffset: 0, endContainer: o, endOffset: 0 });
          out.push(String(r instanceof Range) + ':' + String(r instanceof AbstractRange) + ':' + r.toString() + ':' + String(r.collapsed) + ':' + String(sr.collapsed));
          var hl = new Highlight(r);
          var marker = { start: 1, end: 2 };
          hl.add(marker); hl.add(sr);
          CSS.highlights.set('search', hl);
          out.push(String(ro instanceof ResizeObserver) + ':' + String(io instanceof IntersectionObserver) + ':' + String(hl instanceof Highlight) + ':' + hl.size + ':' + String(hl.has(marker)) + ':' + String(CSS.highlights.has('search')) + ':' + String(CSS.highlights.get('search') === hl) + ':' + CSS.highlights.size);
          hl.delete(marker); out.push(String(hl.size));
          CSS.highlights.delete('search'); out.push(String(CSS.highlights.size));
          setTimeout(function () { h.setAttribute('data-obs', out.join('|') + '@' + roCount + ':' + ioCount + ':' + roDrop + ':' + ioDrop); }, 30);
        } catch (err) { h.setAttribute('data-obs', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump(*sp, 80);
    auto* h = by_id(sp->document()->root.get(), "h");
    const std::string* v = h ? h->attr("data-obs") : nullptr;
    CHECK(v && *v == "true:true:hello:false:true|true:true:true:3:true:true:true:1|2|0@1:1:0:0");
  }
  {
    // Two <link> elements to one URL keep independent CSSOM overrides, and
    // CSSStyleSheet.media stays live when the link's media attribute changes.
    auto parsed = html::parse_html(R"BTUI_HTML(<!doctype html><html><head>
        <link rel="stylesheet" href="/site.css" media="screen">
        <link rel="stylesheet" href="/site.css">
        </head><body><div id="t">x</div><script>
        var t = document.getElementById('t'), out = [];
        try {
          var s0 = document.styleSheets[0], s1 = document.styleSheets[1];
          var m = s0.media;
          out.push(s0.cssRules.length + ':' + s1.cssRules.length + ':' + m.mediaText);
          s0.cssRules[0].style.color = 'blue';
          out.push(s0.cssRules[0].style.color + ':' + s1.cssRules[0].style.color + ':' + getComputedStyle(t).color);
          s0.ownerNode.setAttribute('media', 'print');
          out.push(m.mediaText + ':' + s0.media.mediaText);
          m.mediaText = 'screen, print';
          out.push(s0.ownerNode.getAttribute('media'));
          t.setAttribute('data-reg2', out.join('|'));
        } catch (err) { t.setAttribute('data-reg2', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", {.scripting = true});
    dom::ScriptSession sess(parsed.doc, "https://example.test/page");
    sess.set_external_css({{"https://example.test/site.css", "#t { color: red; }"}});
    sess.start();
    auto* el = by_id(sess.document()->root.get(), "t");
    const std::string* v = el ? el->attr("data-reg2") : nullptr;
    CHECK(v && *v == "1:1:screen|blue:red:rgb(128,0,0)|print:print|screen, print");
  }
  {
    // Numeric WAAPI durations and cleanup of idle/cancelled animations.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="a"></div><div id="out"></div><script>
        var a = document.getElementById('a'), out = [];
        try {
          var unused = new Animation(new KeyframeEffect(a, [{ opacity: 0 }, { opacity: 1 }], 1000));
          out.push(String(document.getAnimations().length));
          var anim = a.animate([{ opacity: 0 }, { opacity: 1 }], 1234);
          out.push(String(anim.effect.getTiming().duration) + ':' + String(a.getAnimations().length));
          anim.cancel();
          out.push(String(anim.playState) + ':' + String(document.getAnimations().length));
          anim.play();
          out.push(String(anim.playState) + ':' + String(a.getAnimations().length));
          anim.cancel();
          var eff = new KeyframeEffect(a, [{ opacity: 0 }, { opacity: 1 }], 2500);
          out.push(String(eff.getTiming().duration));
          document.getElementById('out').setAttribute('data-reg3', out.join('|'));
        } catch (err) { document.getElementById('out').setAttribute('data-reg3', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* v = out ? out->attr("data-reg3") : nullptr;
    CHECK(v && *v == "0|1234:1|idle:0|running:1|2500");
  }
  {
    // CSSOM: view-transition, position-try, font-feature-values and font-palette-values rules.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head>
        <style id="sty">
        @view-transition { navigation: auto; types: slide fade; }
        @position-try --pop { top: 10px; }
        @font-feature-values Demo { @styleset { nice: 1 2; } @annotation { box: 3; } }
        @font-palette-values --pal { font-family: Demo; base-palette: 1; override-colors: 0 #fff; }
        </style>
        <link rel="stylesheet" href="/x.css">
        </head><body><script>
        var out = [];
        try {
          var sh = document.styleSheets[0], r = sh.cssRules;
          var vt = r[0], pt = r[1], ff = r[2], fp = r[3];
          out.push(String(vt instanceof CSSViewTransitionRule) + ':' + String(vt instanceof CSSRule) + ':' + vt.type + ':' + vt.navigation + ':' + vt.types.join(','));
          out.push(String(pt instanceof CSSPositionTryRule) + ':' + pt.name + ':' + pt.style.top + ':' + String(pt.style instanceof CSSStyleDeclaration));
          out.push(String(ff instanceof CSSFontFeatureValuesRule) + ':' + ff.type + ':' + ff.fontFamily + ':' + ff.styleset.get('nice').join('+') + ':' + ff.annotation.get('box')[0]);
          out.push(String(fp instanceof CSSFontPaletteValuesRule) + ':' + fp.name + ':' + fp.fontFamily + ':' + fp.basePalette + ':' + fp.overrideColors);
          pt.name = '--bar'; pt.style.top = '20px';
          fp.name = '--new'; fp.basePalette = '2';
          ff.fontFamily = 'Other'; ff.styleset.set('nice', [4, 5]); ff.annotation.delete('box');
          sh.insertRule('@view-transition { navigation: none; }', r.length);
          var txt = document.getElementById('sty').textContent;
          out.push(String(txt.indexOf('@position-try --bar') >= 0) + ':' + String(txt.indexOf('top: 20px') >= 0));
          out.push(String(txt.indexOf('@font-palette-values --new') >= 0) + ':' + String(txt.indexOf('base-palette: 2') >= 0));
          out.push(String(txt.indexOf('@font-feature-values Other') >= 0) + ':' + String(txt.indexOf('nice: 4 5') >= 0) + ':' + String(txt.indexOf('box: 3') < 0));
          var link = document.querySelector('link'), st = document.getElementById('sty');
          out.push(String(link.sheet instanceof CSSStyleSheet) + ':' + String(st.sheet instanceof CSSStyleSheet) + ':' + String(st.sheet === sh) + ':' + String(document.styleSheets.length));
          out.push(String(document.styleSheets[0].cssRules[4] instanceof CSSViewTransitionRule));
          document.body.setAttribute('data-cssom2', out.join('|'));
        } catch (err) { document.body.setAttribute('data-cssom2', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* body = find_tag(sp->document()->root.get(), "body");
    const std::string* v = body ? body->attr("data-cssom2") : nullptr;
    CHECK(v && *v == "true:true:0:auto:slide,fade|true:--pop:10px:true|true:14:Demo:1+2:3|"
                    "true:--pal:Demo:1:0 #fff|true:true|true:true|true:true:true|true:true:true:2|true");
  }
  {
    // Typed OM: CSSMathValue hierarchy, CSSNumericValue.parse, CSSUnparsedValue and variable references.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="t"></div><script>
        var el = document.getElementById('t'), out = [];
        try {
          var s = new CSSMathSum(CSS.px(1), CSS.px(2));
          out.push(String(s instanceof CSSMathSum) + ':' + String(s instanceof CSSMathValue) + ':' + String(s instanceof CSSNumericValue) + ':' + s.operator + ':' + s.values.length + ':' + s.values[0].unit + ':' + String(s));
          out.push(String(new CSSMathProduct(CSS.number(2), CSS.number(3))));
          out.push(String(new CSSMathMin(CSS.px(1), CSS.px(2))) + ':' + String(new CSSMathMax(CSS.px(1), CSS.px(2))));
          var cl = new CSSMathClamp(CSS.px(1), CSS.px(2), CSS.px(3));
          out.push(cl.operator + ':' + cl.lower.value + ':' + cl.value.value + ':' + cl.upper.value + ':' + String(cl));
          out.push(String(new CSSMathNegate(CSS.px(5))) + ':' + String(new CSSMathInvert(CSS.number(2))));
          var p1 = CSSNumericValue.parse('calc(10px + 2em)');
          out.push(String(p1 instanceof CSSMathSum) + ':' + p1.values.length + ':' + String(p1));
          out.push(String(CSSNumericValue.parse('min(1px, 2px)') instanceof CSSMathMin) + ':' + String(CSSNumericValue.parse('clamp(1px, 2px, 3px)') instanceof CSSMathClamp));
          var neg = CSSNumericValue.parse('calc(-10px)');
          out.push(String(neg instanceof CSSMathNegate) + ':' + String(neg));
          var sv = CSSStyleValue.parse('width', 'calc(10px + 5px)');
          out.push(String(sv instanceof CSSMathSum) + ':' + sv.values.length);
          var vr = CSSStyleValue.parse('--x', 'var(--tone, 1px)');
          out.push(String(vr instanceof CSSVariableReferenceValue) + ':' + vr.variable + ':' + String(vr.fallback) + ':' + String(vr));
          var up = new CSSUnparsedValue(['a', new CSSVariableReferenceValue('--x'), 'b']);
          out.push(String(up instanceof CSSUnparsedValue) + ':' + up.length + ':' + String(up) + ':' + up[1].variable);
          var all = CSSStyleValue.parseAll('x', '1px, calc(2px + 3px), var(--a)');
          out.push(String(all.length) + ':' + String(all[1] instanceof CSSMathSum) + ':' + String(all[2] instanceof CSSVariableReferenceValue));
          el.attributeStyleMap.set('width', new CSSMathSum(CSS.px(2), CSS.px(4)));
          var mw = el.attributeStyleMap.get('width');
          out.push(el.style.width + ':' + String(mw instanceof CSSMathSum) + ':' + String(mw));
          var bad = [];
          try { new CSSMathSum(); bad.push('sum'); } catch (e) { bad.push(e.name); }
          try { new CSSMathClamp(CSS.px(1), CSS.px(2)); bad.push('clamp'); } catch (e) { bad.push(e.name); }
          try { new CSSVariableReferenceValue('x'); bad.push('var'); } catch (e) { bad.push(e.name); }
          out.push(bad.join(':'));
          el.setAttribute('data-typed2', out.join('|'));
        } catch (err) { el.setAttribute('data-typed2', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "t");
    const std::string* v = el ? el->attr("data-typed2") : nullptr;
    CHECK(v && *v == "true:true:true:sum:2:px:calc(1px + 2px)|calc(2 * 3)|min(1px, 2px):max(1px, 2px)|"
                    "clamp:1:2:3:clamp(1px, 2px, 3px)|calc(-1 * 5px):calc(1 / 2)|"
                    "true:2:calc(10px + 2em)|true:true|true:calc(-1 * 10px)|true:2|true:--tone:1px:var(--tone, 1px)|"
                    "true:3:avar(--x)b:--x|3:true:true|calc(2px + 4px):true:calc(2px + 4px)|TypeError:TypeError:TypeError");
  }
  {
    // CSS @keyframes/animation runtime, events, inline transitions and View Transitions API.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @keyframes fade { from { opacity: 0; } to { opacity: 1; } }
        #a { animation: fade 30000ms linear 1 both; }
        #b { animation: fade 80ms linear 1 both; }
        #t { transition: opacity 150ms linear; opacity: 1; }
        #tm { transition: opacity 30000ms linear; opacity: 1; }
        </style></head><body><div id="a"></div><div id="b"></div><div id="t" style="opacity: 1"></div><div id="tm"></div><script>
        window.log = [];
        var a = document.getElementById('a'), b = document.getElementById('b'), t = document.getElementById('t'), tm = document.getElementById('tm');
        function record(entry) { log.push(entry); a.setAttribute('data-log', log.join('|')); }
        ['animationstart', 'animationiteration', 'animationend'].forEach(function (tp) {
          a.addEventListener(tp, function (e) { record('a:' + tp + ':' + e.animationName); });
          b.addEventListener(tp, function (e) { record('b:' + tp + ':' + e.animationName); });
        });
        t.addEventListener('transitionrun', function (e) { record('t:run:' + e.propertyName); });
        t.addEventListener('transitionend', function (e) { record('t:end:' + e.propertyName); });
        window.addEventListener('load', function () {
          var anims = a.getAnimations(), gs = getComputedStyle(a);
          a.setAttribute('data-an', String(anims.length) + ':' + anims[0].animationName + ':' + gs.animationName + ':' + gs.animationDuration + ':' + gs.animationTimingFunction);
          t.style.opacity = '0';
          tm.style.opacity = '0';
          t.setAttribute('data-tr', String(t.getAnimations().length) + ':' + t.getAnimations()[0].transitionProperty + ':' + getComputedStyle(t).transitionDuration);
          setTimeout(function () {
            b.setAttribute('data-b', getComputedStyle(b).opacity + ':' + b.style.opacity);
            t.setAttribute('data-te', getComputedStyle(t).opacity + ':' + t.style.opacity);
            tm.setAttribute('data-tm', getComputedStyle(tm).opacity + ':' + tm.style.opacity);
            a.setAttribute('data-mid', String(parseFloat(getComputedStyle(a).opacity) > 0 && parseFloat(getComputedStyle(a).opacity) < 1));
          }, 350);
        });
        var changed = document.getElementById('a');
        var vt = document.startViewTransition(function () { changed.setAttribute('data-vt-cb', 'yes'); return Promise.resolve(); });
        vt.finished.then(function () { changed.setAttribute('data-vt', String(vt instanceof ViewTransition) + ':' + (vt.ready instanceof Promise)); });
        var vt2 = document.startViewTransition(function () {});
        vt2.finished.then(function () { changed.setAttribute('data-vt-skip', 'resolved'); }, function (e) { changed.setAttribute('data-vt-skip', e.name); });
        vt2.skipTransition();
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "a");
      auto* bb = by_id(sp->document()->root.get(), "b");
      auto* tt = by_id(sp->document()->root.get(), "t");
      auto* ttm = by_id(sp->document()->root.get(), "tm");
      return ob != nullptr && bb != nullptr && tt != nullptr && ttm != nullptr &&
             ob->attr("data-an") && ob->attr("data-mid") && ob->attr("data-log") &&
             ob->attr("data-vt-cb") && ob->attr("data-vt") && ob->attr("data-vt-skip") &&
             bb->attr("data-b") && tt->attr("data-tr") && tt->attr("data-te") && ttm->attr("data-tm");
    }, 2000);
    auto* a = by_id(sp->document()->root.get(), "a");
    auto* b = by_id(sp->document()->root.get(), "b");
    auto* t = by_id(sp->document()->root.get(), "t");
    auto* tm = by_id(sp->document()->root.get(), "tm");
    const std::string* v = a ? a->attr("data-an") : nullptr;
    CHECK(v && *v == "1:fade:fade:30s:linear");
    v = a ? a->attr("data-mid") : nullptr;
    CHECK(v && *v == "true");
    v = b ? b->attr("data-b") : nullptr;
    CHECK(v && *v == "1:1");
    v = t ? t->attr("data-tr") : nullptr;
    CHECK(v && *v == "1:opacity:0.15s");
    v = t ? t->attr("data-te") : nullptr;
    CHECK(v && *v == "0:0");
    if (tm) {
      const std::string* mv = tm->attr("data-tm");
      CHECK(mv && !mv->empty());
      if (mv) {
        const size_t c1 = mv->find(':');
        const double mid = c1 == std::string::npos ? -1.0 : std::stod(mv->substr(0, c1));
        const double inline_mid = c1 == std::string::npos ? -1.0 : std::stod(mv->substr(c1 + 1));
        CHECK(mid > 0.0 && mid < 1.0);
        CHECK(inline_mid > 0.0 && inline_mid < 1.0);
      }
    }
    v = a ? a->attr("data-log") : nullptr;
    CHECK(v && v->find("a:animationstart:fade") != std::string::npos && v->find("b:animationstart:fade") != std::string::npos &&
          v->find("b:animationend:fade") != std::string::npos && v->find("t:run:opacity") != std::string::npos &&
          v->find("t:end:opacity") != std::string::npos);
    v = a ? a->attr("data-vt-cb") : nullptr;
    CHECK(v && *v == "yes");
    v = a ? a->attr("data-vt") : nullptr;
    CHECK(v && *v == "true:true");
    v = a ? a->attr("data-vt-skip") : nullptr;
    CHECK(v && *v == "AbortError");
  }
  {
    // Environment-driven media features in matchMedia and getComputedStyle.
    setenv("BTUI_COLOR_SCHEME", "dark", 1);
    setenv("BTUI_REDUCED_MOTION", "1", 1);
    setenv("BTUI_POINTER", "coarse", 1);
    setenv("BTUI_HOVER", "none", 1);
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        #m { color: red; }
        @media (prefers-color-scheme: dark) { #m { color: blue; } }
        </style></head><body><div id="m"></div><script>
        var m = document.getElementById('m'), out = [];
        out.push(String(matchMedia('(prefers-color-scheme: dark)').matches));
        out.push(String(matchMedia('(prefers-reduced-motion: reduce)').matches));
        out.push(String(matchMedia('(pointer: coarse)').matches) + ':' + String(matchMedia('(hover: none)').matches));
        out.push(getComputedStyle(m).color);
        m.setAttribute('data-env', out.join('|'));
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* m = by_id(sp->document()->root.get(), "m");
    const std::string* v = m ? m->attr("data-env") : nullptr;
    CHECK(v && *v == "true|true|true:true|rgb(0,0,128)");
    unsetenv("BTUI_COLOR_SCHEME");
    unsetenv("BTUI_REDUCED_MOTION");
    unsetenv("BTUI_POINTER");
    unsetenv("BTUI_HOVER");
  }
  {
    // ResizeObserver callbacks are rescheduled by DOM tree mutations.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="o"></div><div id="box"></div><script>
        var n = 0, o = document.getElementById('o'), box = document.getElementById('box');
        var ro = new ResizeObserver(function (entries) { n++; o.setAttribute('data-obsm', String(n)); });
        ro.observe(o);
        setTimeout(function () { box.appendChild(document.createElement('span')); }, 20);
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      const std::string* mv = ob ? ob->attr("data-obsm") : nullptr;
      return mv != nullptr && *mv == "2";
    }, 1000);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-obsm") : nullptr;
    CHECK(v && *v == "2");
  }
  {
    // Expanded CSS Typed OM values, transforms, colors, images and style-map types.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>#t { width: 12px; color: rgb(1, 2, 3); }</style></head><body>
        <div id="t"></div><script>
        var el = document.getElementById('t'), out = [];
        try {
          var s = new CSSMathSum(CSS.px(1), CSS.px(2));
          out.push(String(s.values instanceof CSSNumericArray) + ':' + s.values.length + ':' + String(s.values[1]));
          var sum2 = s.values.toSum(); out.push(String(sum2 instanceof CSSMathSum) + ':' + String(sum2));
          var prod = s.values.toProduct(); out.push(String(prod instanceof CSSMathProduct) + ':' + String(prod));
          out.push(CSS.px(2).type().length + ':' + CSS.deg(90).type().angle + ':' + String(s.type().length));
          out.push(String(CSS.px(2).toSum() instanceof CSSMathSum) + ':' + String(CSS.number(2).toProduct() instanceof CSSMathProduct));
          var tv = CSSStyleValue.parse('transform', 'translate(10px, 20px) rotate(45deg) scale(2)');
          out.push(String(tv instanceof CSSTransformValue) + ':' + tv.length + ':' + String(tv[0] instanceof CSSTranslate) + ':' + String(tv[1] instanceof CSSRotate) + ':' + String(tv[2] instanceof CSSScale) + ':' + tv.is2D + ':' + String(tv));
          var mx = tv.toMatrix(); out.push(String(mx instanceof DOMMatrixReadOnly) + ':' + Math.round(mx.e) + ':' + Math.round(mx.a) + ':' + Math.round(mx.b));
          var pa = CSSStyleValue.parseAll('transform', 'translateX(5px) rotate(90deg)'); out.push(pa.length + ':' + String(pa[0] instanceof CSSTranslate) + ':' + String(pa[1]));
          var col = CSSStyleValue.parse('color', 'rgb(1, 2, 3)'); out.push(String(col instanceof CSSColorValue) + ':' + String(col));
          var img = CSSStyleValue.parse('background-image', 'url("x.png")'); out.push(String(img instanceof CSSURLImageValue) + ':' + img.url + ':' + String(img));
          var pos = new CSSPositionValue(CSS.px(1), CSS.px(2)); out.push(String(pos) + ':' + pos.x.value + ':' + pos.y.unit);
          el.attributeStyleMap.set('transform', tv);
          var got = el.attributeStyleMap.get('transform'); out.push(el.style.transform + ':' + String(got instanceof CSSTransformValue) + ':' + String(got));
          var cm = el.computedStyleMap(); var cc = cm.get('color');
          out.push(String(cc instanceof CSSColorValue) + ':' + (cm.keys().length > 0) + ':' + String(cm.get('width') instanceof CSSUnitValue));
          out.push(String(new CSSMathClamp(CSS.px(1), CSS.px(2), CSS.px(3)).equals(CSSNumericValue.parse('clamp(1px, 2px, 3px)'))));
          el.setAttribute('data-typed3', out.join('|'));
        } catch (err) { el.setAttribute('data-typed3', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* el = by_id(sp->document()->root.get(), "t");
    const std::string* v = el ? el->attr("data-typed3") : nullptr;
    CHECK(v && *v == "true:2:2px|true:calc(1px + 2px)|true:calc(1px * 2px)|1:1:1|true:true|true:3:true:true:true:true:translate(10px, 20px) rotate(45deg) scale(2, 2)|true:10:1:1|2:true:rotate(90deg)|true:rgb(1, 2, 3)|true:x.png:url(\"x.png\")|1px 2px:1:px|translate(10px, 20px) rotate(45deg) scale(2, 2):true:translate(10px, 20px) rotate(45deg) scale(2, 2)|true:true:true|true");
  }
  {
    // Motion path runtime and scroll/view timelines with mocked host metrics.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @keyframes fade { from { opacity: 0; } to { opacity: 1; } }
        #s { animation: fade 1000ms linear 1 both; }
        </style></head><body>
        <div id="m" style="offset-path: path('M 0 0 L 100 0'); offset-distance: 50%; offset-rotate: 0deg; offset-anchor: 0 0"></div>
        <div id="m2" style="offset-path: circle(10px at 0 0); offset-distance: 25%; offset-rotate: auto; offset-anchor: auto"></div>
        <div id="s" style="animation-timeline: scroll()"></div><div id="o"></div><script>
        var out = [], mock = { y: 25, h: 2000 }, scrollEvents = 0;
        var orig = __btui_host;
        __btui_host = function (op) {
          if (op === 'scroll_metrics') return [0, mock.y, 800, 600, mock.h];
          if (op === 'layout_metrics') return [8, 16, 80, 32, 0, 4, 100, 200];
          return orig.apply(null, arguments);
        };
        try {
          window.addEventListener('scroll', function () { scrollEvents++; });
          out.push('scroll:' + window.scrollY + ':' + window.scrollX + ':' + window.innerWidth + ':' + window.innerHeight);
          var m = document.getElementById('m'), m2 = document.getElementById('m2'), s = document.getElementById('s');
          var tl = new ScrollTimeline({ axis: 'block' });
          var vt = new ViewTimeline({ subject: m });
          var round = function (n) { return Math.round(n * 1000) / 1000; };
          out.push(String(tl instanceof ScrollTimeline) + ':' + tl.currentTime + ':' + round(tl.progress));
          out.push(String(vt instanceof ViewTimeline) + ':' + round(vt.progress));
          var stage = 0;
          setTimeout(function () {
            out.push(String(m.style.transform));
            out.push(String(m2.style.transform));
            var anims = s.getAnimations();
            out.push(String(anims.length) + ':' + String(anims[0].timeline instanceof ScrollTimeline) + ':' + (parseFloat(s.style.opacity) > 0.01 && parseFloat(s.style.opacity) < 0.03));
            mock.y = 1400;
            stage = 1;
          }, 90);
          setInterval(function () {
            if (stage !== 1) return;
            var o = document.getElementById('o');
            if (o.getAttribute('data-motion') !== null) return;
            if (!(parseFloat(s.style.opacity) === 1 && scrollEvents > 0)) return;
            out.push(String(parseFloat(s.style.opacity) === 1));
            out.push(String(scrollEvents > 0));
            o.setAttribute('data-motion', out.join('|'));
          }, 5);
        } catch (err) { document.getElementById('o').setAttribute('data-motion', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-motion") != nullptr;
    }, 2000);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-motion") : nullptr;
    CHECK(v && v->find("scroll:25:0:800:600|true:25:0.018|true:0.924|") == 0);
    CHECK(v && v->find("translate(50px, 0px)|") != std::string::npos);
    CHECK(v && v->find("translate(-40px, -6px) rotate(177.5deg)|") != std::string::npos);
    CHECK(v && v->find("|1:true:true|true|true") != std::string::npos);
  }
  {
    // Observer geometry, Range geometry and CSS.highlights painting with mocked layout metrics.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>::highlight(mark) { background-color: rgb(255, 255, 0); }</style></head><body>
        <div id="g"></div><p id="h">hello</p><div id="o"></div><script>
        var out = [], orig = __btui_host;
        __btui_host = function (op) {
          if (op === 'layout_metrics') return [8, 16, 80, 32, 0, 0, 100, 200];
          if (op === 'scroll_metrics') return [0, 0, 800, 600, 1000];
          return orig.apply(null, arguments);
        };
        try {
          var g = document.getElementById('g'), h = document.getElementById('h');
          var r = g.getBoundingClientRect();
          out.push('r:' + r.x + ':' + r.y + ':' + r.width + ':' + g.offsetWidth + ':' + g.offsetHeight + ':' + g.clientWidth + ':' + g.scrollHeight);
          var roSeen = false, ioSeen = false;
          var ro = new ResizeObserver(function (entries) {
            if (roSeen) return; roSeen = true;
            out.push('ro:' + entries[0].contentRect.width + ':' + entries[0].contentRect.height + ':' + entries[0].borderBoxSize[0].inlineSize);
          });
          ro.observe(g);
          var io = new IntersectionObserver(function (entries) {
            if (ioSeen) return; ioSeen = true;
            out.push('io:' + entries[0].isIntersecting + ':' + entries[0].rootBounds.width + ':' + entries[0].rootBounds.height);
          });
          io.observe(g);
          var range = document.createRange(); range.selectNodeContents(h);
          out.push('range:' + range.getBoundingClientRect().width);
          var hl = new Highlight(range);
          CSS.highlights.set('mark', hl);
          var span = null, kids = h.childNodes;
          for (var i = 0; i < kids.length; i++) if (kids[i].getAttribute && kids[i].getAttribute('data-btui-highlight') === 'mark') span = kids[i];
          out.push('hl:' + String(span !== null) + ':' + (span ? span.getAttribute('style') : '') + ':' + h.textContent);
          CSS.highlights.clear();
          out.push('clear:' + h.querySelectorAll('[data-btui-highlight]').length + ':' + h.textContent);
          setTimeout(function () { document.getElementById('o').setAttribute('data-geom', out.join('|')); }, 50);
        } catch (err) { document.getElementById('o').setAttribute('data-geom', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-geom") != nullptr;
    }, 1000);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-geom") : nullptr;
    CHECK(v && v->find("r:8:16:80:80:32:80:200|") == 0);
    CHECK(v && v->find("ro:80:32:80|") != std::string::npos && v->find("io:true:800:600") != std::string::npos);
    CHECK(v && v->find("range:80|") != std::string::npos);
    CHECK(v && v->find("hl:true:background-color: rgb(255, 255, 0);:hello|") != std::string::npos);
    CHECK(v && v->find("clear:0:hello") != std::string::npos);
  }
  {
    // View Transitions snapshot overlay, pseudo nodes, styles, animations and cleanup.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        .card { view-transition-name: hero; }
        ::view-transition { background-color: rgb(1, 2, 3); }
        ::view-transition-group(hero) { background-color: rgb(4, 5, 6); }
        ::view-transition-old(root) { opacity: 0.25; }
        ::view-transition-old(*) { color: rgb(7, 8, 9); }
        ::view-transition-new(root) { opacity: 0.75; }
        </style></head><body><div id="card" class="card" style="view-transition-name: hero">old</div><div id="o"></div><script>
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
            document.getElementById('o').setAttribute('data-vt', out.join('|'));
          });
        } catch (err) { document.getElementById('o').setAttribute('data-vt', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-vt") != nullptr;
    }, 2000);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-vt") : nullptr;
    CHECK(v && v->find("true:true:true|") == 0 && v->find("snap:true:2:2:2:2|") != std::string::npos &&
          v->find("text:true:true|") != std::string::npos && v->find("style:true:true|") != std::string::npos &&
          v->find("wild:true|") != std::string::npos &&
          v->find("anims:2|") != std::string::npos && v->find("finished|") != std::string::npos &&
          v->find("after:true") != std::string::npos && v->find("anims0:0") != std::string::npos);
  }
  {
    // Dynamic @import CSSOM sheet and link load/error events.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head>
        <link id="lk" rel="stylesheet" href="/site.css">
        <style id="st"></style></head><body><div id="o"></div><script>
        var out = [];
        try {
          var lk = document.getElementById('lk'), got = [];
          lk.addEventListener('load', function () { got.push('load'); });
          lk.addEventListener('error', function () { got.push('error'); });
          lk.onload = function () { got.push('onload'); };
          lk.onerror = function () { got.push('onerror'); };
          window.__btui_link_loaded(lk.href, true);
          window.__btui_link_loaded(lk.href, false);
          out.push(got.join(','));
          var sh = document.getElementById('st').sheet;
          sh.insertRule('@import url("http://127.0.0.1:1/fail.css");', 0);
          var rule = sh.cssRules[0];
          var imp = rule.styleSheet;
          out.push(String(rule instanceof CSSImportRule) + ':' + String(imp instanceof CSSStyleSheet) + ':' + imp.cssRules.length);
          imp.replaceSync('#a { color: red; }'); imp.insertRule('#b { color: blue; }', 1);
          out.push(imp.cssRules.length + ':' + imp.cssRules[0].selectorText + ':' + imp.cssRules[1].selectorText);
          sh.deleteRule(0);
          out.push(sh.cssRules.length);
          document.getElementById('o').setAttribute('data-import', out.join('|'));
        } catch (err) { document.getElementById('o').setAttribute('data-import', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-import") : nullptr;
    CHECK(v && *v == "load,onload,error,onerror|true:true:0|2:#a:#b|0");
  }
  {
    // Partial text highlights keep stable Range offsets across repaint.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        ::highlight(mark) { background-color: rgb(255, 255, 0); }
        </style></head><body><p id="h">hello</p><div id="o"></div><script>
        var h = document.getElementById('h'), o = document.getElementById('o');
        var r = document.createRange();
        r.setStart(h.firstChild, 1);
        r.setEnd(h.firstChild, 4);
        CSS.highlights.set('mark', new Highlight(r));
        function spans() {
          var out = [], els = h.querySelectorAll('[data-btui-highlight]');
          for (var i = 0; i < els.length; i++) out.push(els[i].textContent);
          return out.join(',');
        }
        var first = spans();
        CSS.highlights.get('mark').priority = 5;
        var second = spans();
        CSS.highlights.clear();
        o.setAttribute('data-hlpartial', first + '|' + second + '|' + h.textContent + '|' + spans());
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-hlpartial") : nullptr;
    CHECK(v && *v == "ell|ell|hello|");
  }
  {
    // View Transition snapshots are frozen cell-grid bitmaps, not live DOM clones.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="card" style="view-transition-name: hero">old text</div>
        <input id="inp" value="orig"><div id="o"></div><script>
        var out = [], card = document.getElementById('card'), inp = document.getElementById('inp');
        try {
          var vt = document.startViewTransition(function () {
            card.textContent = 'new text';
            inp.value = 'changed';
            var extra = document.createElement('div'); extra.textContent = 'added'; document.body.appendChild(extra);
          });
          vt.ready.then(function () {
            var olds = document.querySelectorAll('[data-btui-vt-pseudo="old"]');
            var news = document.querySelectorAll('[data-btui-vt-pseudo="new"]');
            var oldRoot = olds[0], newRoot = news[0];
            var oldText = oldRoot ? String(oldRoot.textContent) : '';
            var newText = newRoot ? String(newRoot.textContent) : '';
            var bitmaps = document.querySelectorAll('[data-btui-vt-bitmap]');
            var rows = document.querySelectorAll('[data-btui-vt-bitmap-row]');
            out.push('bitmap:' + String(oldRoot !== null && oldRoot.querySelector('[data-btui-vt-bitmap]') !== null) +
                     ':' + bitmaps.length + ':' + (rows.length >= 2));
            out.push('old:' + (oldText.indexOf('old text') >= 0) + ':' + (oldText.indexOf('new text') < 0) +
                     ':' + (oldRoot ? oldRoot.querySelectorAll('#card').length : -1));
            out.push('new:' + (newText.indexOf('new text') >= 0) + ':' + (newText.indexOf('added') >= 0) +
                     ':' + (newRoot ? newRoot.querySelectorAll('input').length : -1));
            out.push('immutable:' + String(card.textContent) + ':' + String(inp.value));
          });
          vt.finished.then(function () {
            out.push('done:' + String(document.querySelector('[data-btui-vt-root]') === null));
            document.getElementById('o').setAttribute('data-vtbitmap', out.join('|'));
          });
        } catch (err) { document.getElementById('o').setAttribute('data-vtbitmap', 'ERR:' + err.name + ':' + err.message); }
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-vtbitmap") != nullptr;
    }, 2000);
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-vtbitmap") : nullptr;
    CHECK(v && v->find("bitmap:true:4:true|") == 0);
    CHECK(v && v->find("old:true:true:0|") != std::string::npos);
    CHECK(v && v->find("new:true:true:0|") != std::string::npos);
    CHECK(v && v->find("immutable:new text:changed|") != std::string::npos);
    CHECK(v && v->find("done:true") != std::string::npos);
  }
  {
    // Computed style exposes stored grid line names and named placement.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <div id="g" style="display:grid;grid-template-columns:[left] 4ch [mid] 4ch [right];grid-column:mid / right"></div>
        <div id="o"></div><script>
        var g = document.getElementById('g'), cs = getComputedStyle(g);
        var cols = String(cs.getPropertyValue('grid-template-columns') || '');
        var out = [String(cols.indexOf('[left]') >= 0), String(cols.indexOf('[mid]') >= 0),
                   String(cs.getPropertyValue('grid-column-start')), String(cs.getPropertyValue('grid-column-end'))].join('|');
        document.getElementById('o').setAttribute('data-gridcss', out);
        </script></body></html>)BTUI_HTML", "https://example.test/");
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-gridcss") : nullptr;
    CHECK(v && *v == "true|true|mid|right");
  }
  {
    // @font-face CSSOM descriptors, CSS Font Loading API, local loading and
    // loaded-face metric matching (while rendering stays on the terminal grid).
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @font-face {
          font-family: "MetricTest";
          src: local(monospace);
          font-weight: 600 800;
          font-style: italic;
          font-stretch: 75% 125%;
          unicode-range: U+0-FF, U+4??;
          font-display: swap;
          size-adjust: 200%;
          ascent-override: 50%;
          descent-override: 25%;
          line-gap-override: 0%;
        }
        #m { font-family: "MetricTest", monospace; font-size: 20px; width: 10ch; height: 1lh; }
        </style></head><body><div id="m">x</div><div id="o"></div><script>
        var rule = document.styleSheets[0].cssRules[0], out = [];
        out.push(String(rule instanceof CSSFontFaceRule) + ':' + rule.type);
        out.push(rule.style.getPropertyValue('font-family').indexOf('MetricTest') >= 0);
        out.push(rule.style.src + ':' + rule.fontWeight + ':' + rule.fontStyle + ':' + rule.fontStretch);
        out.push(rule.unicodeRange + ':' + rule.fontDisplay + ':' + rule.sizeAdjust);
        out.push(rule.ascentOverride + ':' + rule.descentOverride + ':' + rule.lineGapOverride);
        var events = [], face = new FontFace('ApiFont', 'local(serif)', { weight: 'bold', style: 'italic', stretch: '62.5%',
          unicodeRange: 'U+0-10FFFF', display: 'swap', sizeAdjust: '150%', ascentOverride: '80%',
          descentOverride: '20%', lineGapOverride: '10%' });
        document.fonts.addEventListener('loading', function (e) { events.push('loading:' + e.fontfaces.length); });
        document.fonts.onloadingdone = function (e) { events.push('done:' + e.fontfaces.length); };
        document.fonts.onloadingerror = function (e) { events.push('error:' + e.fontfaces.length); };
        document.fonts.add(face);
        out.push(face.status + ':' + String(document.fonts.has(face)) + ':' + document.fonts.size + ':' + String(document.fonts.check('16px ApiFont')));
        var loadPromise = face.load();
        var bad = new FontFace('BadFont', 'url(http://127.0.0.1:1/missing.ttf)');
        document.fonts.add(bad);
        var badResult = '';
        bad.load().then(function () { badResult = 'unexpected'; }, function (err) {
          badResult = err.name + ':' + bad.status;
          document.fonts.ready.then(function (set) {
            setTimeout(function () {
              var m = document.getElementById('m');
              var tf = null;
              for (var i = 0; i < document.fonts.size; i++) {}
              var arr = document.fonts.values();
              for (var j = 0; j < arr.length; j++) if (arr[j].family === 'MetricTest') tf = arr[j];
              out.push('api:' + String(tf !== null));
              out.push('face:' + face.family + ':' + face.weight + ':' + face.style + ':' + face.stretch + ':' + face.display + ':' + face.status);
              out.push('metrics:' + m.offsetWidth + ':' + m.offsetHeight);
              out.push('events:' + events.join(','));
              out.push('bad:' + badResult);
              document.fonts.delete(bad);
              out.push('set:' + document.fonts.size + ':' + String(document.fonts.has(bad)));
              document.fonts.clear();
              out.push('clear:' + document.fonts.size);
              document.getElementById('o').setAttribute('data-fonts', out.join('|'));
            }, 120);
          });
        });
        loadPromise.then(function () { out.push('resolved'); document.fonts.load('16px ApiFont').then(function (fl) { out.push('setload:' + fl.length + ':' + String(document.fonts.check('bold 16px ApiFont'))); }); });
        </script></body></html>)BTUI_HTML", "https://example.test/fonts", 80, 24);
    pump_until(*sp, [&] {
      auto* o = by_id(sp->document()->root.get(), "o");
      return o != nullptr && o->attr("data-fonts") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-fonts") : nullptr;
    CHECK(v && v->find("true:5|true|local(monospace):600 800:italic:75% 125%|U+0-FF, U+4??:swap:200%|50%:25%:0%|unloaded:true:2:false|resolved|setload:1:true|api:true|face:ApiFont:bold:italic:62.5%:swap:loaded|metrics:200:18|") != std::string::npos);
    CHECK(v && v->find("events:loading:1,loading:1,done:2,error:1|bad:NetworkError:error|set:2:false|clear:0") != std::string::npos);
    CHECK(v && v->find("setload:1:true") != std::string::npos);
  }
  {
    // Loaded web-font faces and URL caches belong to each session, so a second
    // tab/session does not erase the first session's font metrics.
    auto spA = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @font-face { font-family: "TabFaceA"; src: local(monospace); size-adjust: 200%; }
        #m { font-family: "TabFaceA", monospace; font-size: 20px; width: 10ch; height: 1lh; }
        </style></head><body><div id="m"></div><div id="o"></div><script>
        var m = document.getElementById('m'), o = document.getElementById('o');
        setInterval(function () { o.setAttribute('data-fontw', String(m.offsetWidth)); }, 20);
        </script></body></html>)BTUI_HTML", "https://example.test/tab-a");
    pump_until(*spA, [&] {
      auto* o = by_id(spA->document()->root.get(), "o");
      const std::string* v = o ? o->attr("data-fontw") : nullptr;
      return v != nullptr && *v == "200";
    });
    auto spB = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @font-face { font-family: "TabFaceB"; src: local(monospace); size-adjust: 400%; }
        #m { font-family: "TabFaceB", monospace; font-size: 20px; width: 10ch; height: 1lh; }
        </style></head><body><div id="m"></div><div id="o"></div><script>
        var m = document.getElementById('m'), o = document.getElementById('o');
        setInterval(function () { o.setAttribute('data-fontw', String(m.offsetWidth)); }, 20);
        </script></body></html>)BTUI_HTML", "https://example.test/tab-b");
    pump_until(*spB, [&] {
      auto* o = by_id(spB->document()->root.get(), "o");
      const std::string* v = o ? o->attr("data-fontw") : nullptr;
      return v != nullptr && *v == "400";
    });
    pump(*spA, 80);
    auto* oa = by_id(spA->document()->root.get(), "o");
    auto* ob = by_id(spB->document()->root.get(), "o");
    const std::string* va = oa ? oa->attr("data-fontw") : nullptr;
    const std::string* vb = ob ? ob->attr("data-fontw") : nullptr;
    CHECK(va && *va == "200");
    CHECK(vb && *vb == "400");
  }
  {
    // Italic and oblique faces match their own style and stay distinct from
    // normal and from each other; oblique angles survive descriptor parsing.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @font-face { font-family: "StyleFace"; src: local(monospace); font-style: normal; size-adjust: 200%; }
        @font-face { font-family: "StyleFace"; src: local(monospace); font-style: italic; size-adjust: 300%; }
        @font-face { font-family: "StyleFace"; src: local(monospace); font-style: oblique 20deg; size-adjust: 400%; }
        #n { font-family: "StyleFace", monospace; font-size: 16px; font-style: normal; width: 10ch; height: 1lh; }
        #i { font-family: "StyleFace", monospace; font-size: 16px; font-style: italic; width: 10ch; height: 1lh; }
        #o { font-family: "StyleFace", monospace; font-size: 16px; font-style: oblique 20deg; width: 10ch; height: 1lh; }
        </style></head><body><div id="n"></div><div id="i"></div><div id="o"></div><div id="out"></div><script>
        document.fonts.ready.then(function () {
          setTimeout(function () {
            var n = document.getElementById('n'), i = document.getElementById('i'), o = document.getElementById('o');
            var fs = String(getComputedStyle(o).getPropertyValue('font-style'));
            document.getElementById('out').setAttribute('data-fontstyle',
              n.offsetWidth + ':' + i.offsetWidth + ':' + o.offsetWidth + ':' + String(fs.indexOf('oblique') === 0));
          }, 40);
        });
        </script></body></html>)BTUI_HTML", "https://example.test/styles", 80, 24);
    pump_until(*sp, [&] {
      auto* o = by_id(sp->document()->root.get(), "out");
      return o != nullptr && o->attr("data-fontstyle") != nullptr;
    });
    auto* out = by_id(sp->document()->root.get(), "out");
    const std::string* v = out ? out->attr("data-fontstyle") : nullptr;
    CHECK(v && *v == "160:240:320:true");
  }
  {
    // IntersectionObserver thresholds, rootMargin, per-entry updates and
    // takeRecords semantics with real layout boxes.
    auto sp = make_session(std::string(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #t { width: 100px; height: 100px; }
        </style></head><body><div id="t"></div><div id="o"></div><script>
        var SLOW = )BTUI_HTML") + std::to_string(kSlowFactor) + R"BTUI_HTML(;
        var o = document.getElementById('o'), t = document.getElementById('t'), entries = [];
        var badMargin = false, badThreshold = false;
        try { new IntersectionObserver(function () {}, { rootMargin: '1px 2px 3px 4px 5px' }); } catch (e) { badMargin = e.name === 'SyntaxError'; }
        try { new IntersectionObserver(function () {}, { threshold: [0.5, 0.5, 1.5] }); } catch (e) { badThreshold = e.name === 'RangeError'; }
        var io = new IntersectionObserver(function (es, obs) {
          for (var i = 0; i < es.length; i++) entries.push(Math.round(es[i].intersectionRatio * 100) + ':' + (es[i].isIntersecting ? 1 : 0) + ':' +
            Math.round(es[i].rootBounds.left) + ',' + Math.round(es[i].rootBounds.top) + ',' + Math.round(es[i].rootBounds.width) + ',' + Math.round(es[i].rootBounds.height));
        }, { rootMargin: '-20px -10px', threshold: [0.5, 0.25, 0.75, 0.5] });
        var thresholds = io.thresholds.join(',');
        io.observe(t);
        setTimeout(function () { t.style.height = '30px'; }, 150 * SLOW);
        setTimeout(function () { t.style.height = '10px'; }, 300 * SLOW);
        setTimeout(function () { t.style.height = '100px'; }, 450 * SLOW);
        setTimeout(function () {
          o.setAttribute('data-obs3', badMargin + ':' + badThreshold + ':' + thresholds + ':' + entries.join('|') + ':' + String(io.takeRecords().length));
        }, 700 * SLOW);
        </script></body></html>)BTUI_HTML", "https://example.test/obs3", 40, 10);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-obs3") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-obs3") : nullptr;
    CHECK(v && *v == "true:true:0.25,0.5,0.75:74:1:10,20,300,120|40:1:10,20,300,120|0:0:10,20,300,120|74:1:10,20,300,120:0");
  }
  {
    // ViewTimeline inset, named timelines and animation-range progress.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        html, body { margin: 0; padding: 0; }
        #sub { width: 10px; height: 100px; }
        #box { width: 10px; height: 100px; view-timeline-name: --vt; view-timeline-axis: block; view-timeline-inset: 20px; }
        @keyframes slide { from { opacity: 0.2; } to { opacity: 0.8; } }
        #box { animation: slide 1s linear both; animation-timeline: --vt; animation-range-start: 25%; animation-range-end: 75%; }
        </style></head><body><div id="sub"></div><div id="box"></div><div id="o"></div><script>
        var o = document.getElementById('o');
        var tl = new ViewTimeline({ subject: document.getElementById('box'), axis: 'block', inset: '20px' });
        var box = document.getElementById('box');
        var raw = box.getAnimations ? box.getAnimations() : [];
        o.setAttribute('data-tl', String(tl instanceof ViewTimeline) + ':' + String(tl.inset) + ':' + String(window.CSS.supports('font-format(truetype)')) + ':' + String(window.CSS.supports('font-tech(variations)')) + ':' + String(raw.length));
        </script></body></html>)BTUI_HTML", "https://example.test/tl", 80, 24);
    pump_until(*sp, [&] { auto* o = by_id(sp->document()->root.get(), "o"); return o && o->attr("data-tl"); });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-tl") : nullptr;
    CHECK(v && v->find("true:20px:false:false:") == 0);
  }
  {
    // animation-range restricts scroll-driven progress.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><head><style>
        @keyframes fade { from { opacity: 0; } to { opacity: 1; } }
        #a { animation: fade 1s linear both; animation-timeline: scroll(); animation-range-start: 25%; animation-range-end: 75%; }
        </style></head><body><div id="a">x</div><div id="o"></div><script>
        setInterval(function () {
          document.getElementById('o').setAttribute('data-ar', getComputedStyle(document.getElementById('a')).opacity);
        }, 10);
        </script></body></html>)BTUI_HTML", "https://example.test/range", 80, 24);
    sp->set_scroll_state(0, 400, 800, 200, 1000);
    pump_until(*sp, [&] {
      auto* o = by_id(sp->document()->root.get(), "o");
      return o != nullptr && o->attr("data-ar") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-ar") : nullptr;
    const bool mid = v && std::abs(std::atof(v->c_str()) - 0.5) < 0.05;
    sp->set_scroll_state(0, 600, 800, 200, 1000);
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      const std::string* w = ob ? ob->attr("data-ar") : nullptr;
      return w != nullptr && std::abs(std::atof(w->c_str()) - 1.0) < 0.01;
    });
    const std::string* endv = o ? o->attr("data-ar") : nullptr;
    CHECK(mid && endv && std::abs(std::atof(endv->c_str()) - 1.0) < 0.01);
  }
  {
    // CSSOM @font-face insertion is rescanned, loads asynchronously, and keeps
    // distinct descriptors that share one family and source.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body><div id="o"></div><style id="st"></style><script>
        var sh = document.getElementById('st').sheet;
        sh.insertRule('@font-face { font-family: "DynFont"; src: local(monospace); font-weight: 700; size-adjust: 200%; }', 0);
        sh.insertRule('@font-face { font-family: "DynFont"; src: local(monospace); font-weight: 400; }', 1);
        document.fonts.ready.then(function () {
          document.getElementById('o').setAttribute('data-dynfont',
            String(document.fonts.size) + ':' + String(document.fonts.check('700 16px DynFont')));
        });
        </script></body></html>)BTUI_HTML", "https://example.test/");
    pump_until(*sp, [&] {
      auto* ob = by_id(sp->document()->root.get(), "o");
      return ob != nullptr && ob->attr("data-dynfont") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-dynfont") : nullptr;
    CHECK(v && *v == "2:true");
  }
  {
    // Template content lives in the content fragment; innerHTML reads and
    // writes that fragment, and document.importNode clones nodes safely.
    auto sp = make_session(R"BTUI_HTML(<!doctype html><html><body>
        <template id="pt"><b>Hello</b></template><div id="o"></div><script>
        var pt = document.getElementById('pt');
        var t = document.createElement('template');
        t.innerHTML = '<i>X</i>';
        var c = t.content;
        var imp = document.importNode(c.querySelector('i'), true);
        var imported = document.importNode(t, true);
        var pre = c.childNodes.length + ':' + t.innerHTML + ':' + (c === t.content) + ':' + imp.localName + ':' +
          imp.textContent + ':' + (imp !== c.querySelector('i')) + ':' + imported.innerHTML + ':' + imported.content.textContent;
        var host = document.createElement('div');
        host.appendChild(c);
        var out = pt.content.nodeType + ':|' + pt.childNodes.length + ':' + pt.innerHTML + ':' + pt.content.textContent +
          '|' + pre + '|' + (t.content ? t.content.nodeType : 'null') + ':' + t.content.childNodes.length + ':' +
          c.childNodes.length + ':' + host.innerHTML + ':' + (c === t.content);
        document.getElementById('o').setAttribute('data-template', out);
        </script></body></html>)BTUI_HTML", "https://example.test/template");
    pump_until(*sp, [&] {
      auto* o = by_id(sp->document()->root.get(), "o");
      return o != nullptr && o->attr("data-template") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* v = o ? o->attr("data-template") : nullptr;
    CHECK(v && *v == "11:|0:<b>Hello</b>:Hello|1:<i>X</i>:true:i:X:true:<i>X</i>:X|11:0:0:<i>X</i>:true");
  }
  {
    // Large stylesheets without @font-face or @keyframes must not be parsed
    // into CSSOM on every CSS sync/load event, which used to exhaust the JS
    // heap and stop timers that reveal opacity-zero portal content.
    std::string css;
    for (int i = 0; i < 400; ++i) {
      css += ".r" + std::to_string(i) +
             " .x { color: #123456; background-color: #654321; width: 40px; padding: 1px 2px 3px 4px; margin: 2px; border: 1px solid #000; font-size: 14px; line-height: 20px; }\n";
    }
    css += ".js-enabled .central-featured,.js-enabled .jsl10n { opacity: 0; }\n";
    css += ".jsl10n-visible .central-featured,.jsl10n-visible .jsl10n { opacity: 1; }\n";
    std::string page = R"BTUI_HTML(<!doctype html><html class="no-js"><head><style>@CSS@</style></head><body>
        <div id="o" class="central-featured jsl10n">Portal</div><script>
        document.documentElement.className = 'js-enabled';
        setTimeout(function () { document.body.className += ' jsl10n-visible';
          var o = document.getElementById('o');
          o.setAttribute('data-ready', getComputedStyle(o).opacity); }, 0);
        </script></body></html>)BTUI_HTML";
    page.replace(page.find("@CSS@"), 5, css);
    auto sp = make_session(page, "https://example.test/portal");
    pump_until(*sp, [&] {
      auto* o = by_id(sp->document()->root.get(), "o");
      return o != nullptr && o->attr("data-ready") != nullptr;
    });
    auto* o = by_id(sp->document()->root.get(), "o");
    const std::string* ready = o ? o->attr("data-ready") : nullptr;
    CHECK(ready && *ready == "1");
    CHECK(sp->errors().empty());
  }
  std::printf("DOM tests: %d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
