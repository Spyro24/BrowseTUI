// Unit tests for btui's JavaScript engine (language, built-ins, sandbox).
// Built as btui_js_test and run via CTest.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "js/ast.hpp"
#include "js/js.hpp"

using namespace btui::js;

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

bool eval_ok(Runtime& rt, std::string_view src, Value& out) {
  std::string err;
  const bool ok = rt.eval(src, out, err);
  if (!ok) {
    std::fprintf(stderr, "eval failed: %s\n--- source ---\n%.*s\n", err.c_str(),
                 static_cast<int>(src.size()), src.data());
  }
  return ok;
}

double eval_num(Runtime& rt, std::string_view src) {
  Value v;
  if (!eval_ok(rt, src, v)) return std::nan("");
  if (!v.is_number()) {
    std::fprintf(stderr, "expected number, got type %d\n", static_cast<int>(v.type()));
    return std::nan("");
  }
  return v.number();
}

std::string eval_str(Runtime& rt, std::string_view src) {
  Value v;
  if (!eval_ok(rt, src, v)) return "<eval-failed>";
  if (!v.is_string()) {
    std::fprintf(stderr, "expected string, got type %d\n", static_cast<int>(v.type()));
    return "<not-string>";
  }
  return v.to_utf8();
}

[[maybe_unused]] bool eval_bool(Runtime& rt, std::string_view src) {
  Value v;
  if (!eval_ok(rt, src, v)) return false;
  return v.is_boolean() && v.boolean();
}

void expect_num(Runtime& rt, std::string_view src, double expected) {
  const double got = eval_num(rt, src);
  ++g_checks;
  if (std::isnan(got) ? !std::isnan(expected) : got != expected) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s: expected %.17g got %.17g\n", std::string(src).c_str(),
                 expected, got);
  }
}

void expect_str(Runtime& rt, std::string_view src, std::string_view expected) {
  const std::string got = eval_str(rt, src);
  ++g_checks;
  if (got != expected) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s: expected '%s' got '%s'\n", std::string(src).c_str(),
                 std::string(expected).c_str(), got.c_str());
  }
}

void expect_fail(Runtime& rt, std::string_view src, std::string_view needle) {
  Value v;
  std::string err;
  const bool ok = rt.eval(src, v, err);
  ++g_checks;
  if (ok || err.find(needle) == std::string::npos) {
    ++g_failures;
    std::fprintf(stderr, "FAIL %s: expected failure containing '%s', ok=%d err='%s'\n",
                 std::string(src).c_str(), std::string(needle).c_str(), ok ? 1 : 0,
                 err.c_str());
  }
}

void test_language_basics() {
  Runtime rt;
  expect_num(rt, "1 + 2 * 3", 7);
  expect_num(rt, "2 ** 10", 1024);
  expect_num(rt, "7 % 3 + (5 << 1) + (16 >> 2)", 15);
  expect_num(rt, "0.1 + 0.2 > 0.3 && 0.1 + 0.2 < 0.31 ? 1 : 0", 1);
  expect_num(rt, "(function(a, b) { return a + b; })(3, 4)", 7);
  expect_num(rt, "(function f(n) { return n <= 1 ? 1 : n * f(n - 1); })(6)", 720);
  expect_num(rt, "(x => x * x)(9)", 81);
  expect_num(rt, "let a = 1; { let a = 2; } a", 1);
  expect_num(rt, "var b = 5; b += 2; b", 7);
  expect_num(rt, "const c = [1,2,3]; c.length", 3);
  expect_num(rt, "let s = 0; for (let i = 0; i < 10; i++) s += i; s", 45);
  expect_num(rt, "let s = 0; for (const x of [1,2,3,4]) s += x; s", 10);
  expect_num(rt, "let n = 0; for (const k in {a:1,b:2,c:3}) n++; n", 3);
  expect_num(rt, "let i = 0; while (i < 5) i++; i", 5);
  expect_num(rt, "let d = 0; do { d++ } while (d < 3); d", 3);
  expect_num(rt, "((a, b = 10) => a + b)(5)", 15);
  expect_num(rt, "function f(...xs) { return xs.length; } f(1,2,3,4)", 4);
  expect_num(rt, "((...xs) => xs.reduce((a,b) => a+b, 0))(1,2,3)", 6);
  expect_num(rt, "(() => { try { throw new Error('x'); } catch (e) { return 1; } finally { } })()", 1);
  expect_num(rt, "(() => { let n = 0; try { return 1; } finally { n = 2; } })()", 1);
  expect_num(rt, "((x) => x ?? 5)(null)", 5);
  expect_num(rt, "((x) => x ?? 5)(0)", 0);
  expect_num(rt, "((o) => o?.a?.b ?? 7)({a:null})", 7);
  expect_num(rt, "((o) => o?.a?.b)(null) === undefined ? 1 : 0", 1);
  expect_num(rt, "let x = 0; for (let i = 0; i < 5; i++) { if (i === 2) continue; if (i === 4) break; x += i; } x", 4);
  expect_num(rt, "switch (2) { case 1: 10; break; case 2: 20; break; default: 30; }", 20);
  expect_str(rt, R"JS(`hello 3 world`)JS", "hello 3 world");
  expect_str(rt, "typeof null === 'object' ? 'ok' : 'bad'", "ok");
  expect_num(rt, "('0' == false) ? 1 : 0", 1);
  expect_num(rt, "('0' === false) ? 1 : 0", 0);
  expect_num(rt, "void 0 === undefined ? 1 : 0", 1);
  expect_num(rt, R"JS(let log = [];
for (let i = 0; i < 3; i++) log.push(() => i);
log.map(f => f()).join(',') === '0,1,2' ? 1 : 0)JS", 1);
  expect_num(rt, "Number('42') + Number.parseInt('10', 2)", 44);
}

void test_objects_arrays() {
  Runtime rt;
  expect_num(rt, "const o = {a: 1, b: 2}; Object.keys(o).length", 2);
  expect_num(rt, "const o = {a: 1}; o.b = 2; o['c'] = 3; Object.values(o).reduce((a,b)=>a+b,0)", 6);
  expect_num(rt, "const {a, b: x = 9} = {a: 4}; a + x", 13);
  expect_num(rt, "const [p, , q = 3] = [1, 2]; p + q", 4);
  expect_num(rt, "const o = {a: 1, b: 2}; const c = {...o, b: 9}; c.a + c.b", 10);
  expect_num(rt, "const arr = [...[1,2], ...new Set([3,4])]; arr.length", 4);
  expect_num(rt, "const o = {get x() { return 7; }, set x(v) { this._v = v; }}; o.x + (o.x = 3, o._v)", 10);
  expect_num(rt, "const o = {a: {b: 5}}; o.a.b", 5);
  expect_num(rt, "const o = {a: 1}; delete o.a; 'a' in o ? 1 : 0", 0);
  expect_num(rt, "const o = {a: 1}; o.hasOwnProperty('a') ? 1 : 0", 1);
  expect_num(rt, "const a = [1,2,3]; a.push(4,5); a.pop(); a.join('-') === '1-2-3-4' ? 1 : 0", 1);
  expect_num(rt, "const a = [1,2,3,4,5]; a.map(x => x*2).filter(x => x > 4).reduce((s,x)=>s+x,0)", 24);
  expect_num(rt, "[1,2,3].some(x => x === 2) ? 1 : 0", 1);
  expect_num(rt, "[1,2,3].every(x => x > 0) ? 1 : 0", 1);
  expect_num(rt, "[[1,2],[3,[4]]].flat(2).reduce((a,b)=>a+b,0)", 10);
  expect_num(rt, "[1,2,3].flatMap(x => [x, x]).length", 6);
  expect_num(rt, "[3,1,2].sort().join('') === '123' ? 1 : 0", 1);
  expect_num(rt, "[10,9,1].sort((a,b) => a-b).join(',') === '1,9,10' ? 1 : 0", 1);
  expect_num(rt, "const a = [1,2,3]; a.splice(1,1,9,8); a.join(',') === '1,9,8,3' ? 1 : 0", 1);
  expect_num(rt, "const a = [1,2,3]; a.slice(1).join(',') === '2,3' ? 1 : 0", 1);
  expect_num(rt, "const a = [1,2,3]; a.reverse(); a[0]", 3);
  expect_num(rt, "[1,2,3].reduceRight((a,b)=>a-b)", 0);
  expect_num(rt, "[1,2,3].find(x => x > 1) + [1,2,3].findIndex(x => x > 1)", 3);
  expect_num(rt, "Array.of(1,2,3).length + Array.from('abc').length", 6);
  expect_num(rt, "[1,2,3].includes(2) ? 1 : 0", 1);
  expect_num(rt, "[1,2,3].indexOf(3) + [1,2,3].lastIndexOf(1)", 2);
  expect_num(rt, "[,1,,2].filter(() => true).length", 2);
  expect_num(rt, "Array.isArray([]) && !Array.isArray({}) ? 1 : 0", 1);
  expect_num(rt, "const o = Object.create({x: 3}); o.x + Object.getPrototypeOf(o).x", 6);
  expect_num(rt, "const o = Object.freeze({a: 1}); o.a = 5; o.a", 1);
  expect_num(rt, "Object.isFrozen(Object.freeze({a:1})) ? 1 : 0", 1);
  expect_num(rt, "Object.isFrozen(Object.freeze([1,2])) ? 1 : 0", 1);
  expect_num(rt, "Object.isSealed(Object.seal({a:1})) ? 1 : 0", 1);
  expect_num(rt, "const o = {}; Object.defineProperty(o, 'x', {value: 3, writable: false}); o.x = 9; o.x", 3);
  expect_num(rt, "Object.getOwnPropertyDescriptor({x: 1}, 'x').value", 1);
  expect_num(rt, "Object.entries({a:1,b:2}).length", 2);
  expect_num(rt, "Object.fromEntries([['a',1],['b',2]]).b", 2);
  expect_num(rt, "Object.assign({}, {a:1}, {b:2}).a + Object.assign({}, {a:1}, {b:2}).b", 3);
  expect_num(rt, "Object.is(NaN, NaN) && !Object.is(0, -0) ? 1 : 0", 1);
  expect_num(rt, "const o = {a:1}; Object.setPrototypeOf(o, {z: 9}); o.z", 9);
  expect_num(rt, "JSON.stringify({a: [1, null, 'x']}) === '{\"a\":[1,null,\"x\"]}' ? 1 : 0", 1);
  expect_num(rt, "JSON.parse('{\"a\":[1,2]}').a[1]", 2);
  expect_num(rt, "JSON.stringify({a:1}, null, 2).length > 5 ? 1 : 0", 1);
  expect_num(rt, "JSON.stringify([1, undefined, function(){}, Symbol()]) === '[1,null,null,null]' ? 1 : 0", 1);
}

void test_strings_regex() {
  Runtime rt;
  expect_num(rt, "'hello'.length", 5);
  expect_num(rt, "'hello'[1] === 'e' ? 1 : 0", 1);
  expect_num(rt, "'hello'.at(-1) === 'o' ? 1 : 0", 1);
  expect_num(rt, "'hello'.charAt(1) === 'e' && 'hello'.charCodeAt(0) === 104 ? 1 : 0", 1);
  expect_num(rt, "'abc'.startsWith('ab') && 'abc'.endsWith('bc') && 'abc'.includes('b') ? 1 : 0", 1);
  expect_num(rt, "'abcabc'.indexOf('bc') + 'abcabc'.lastIndexOf('bc')", 5);
  expect_num(rt, "'  hi '.trim() === 'hi' ? 1 : 0", 1);
  expect_num(rt, "'abc'.toUpperCase() + 'ABC'.toLowerCase() === 'ABCabc' ? 1 : 0", 1);
  expect_num(rt, "'x'.repeat(5).length", 5);
  expect_num(rt, "'5'.padStart(3, '0') === '005' && '5'.padEnd(2, '!') === '5!' ? 1 : 0", 1);
  expect_num(rt, "'abcdef'.slice(1, 3) === 'bc' && 'abcdef'.substring(1, 3) === 'bc' ? 1 : 0", 1);
  expect_num(rt, "'a-b-c'.split('-').join('+') === 'a+b+c' ? 1 : 0", 1);
  expect_num(rt, "''.split('-').length", 1);
  expect_num(rt, "'a,b,c'.split(',', 2).length", 2);
  expect_num(rt, "'Hello World'.replace('World', 'JS') === 'Hello JS' ? 1 : 0", 1);
  expect_num(rt, "'aaa'.replace(/a/g, 'b') === 'bbb' ? 1 : 0", 1);
  expect_num(rt, "'abc'.replace(/b/, m => m.toUpperCase()) === 'aBc' ? 1 : 0", 1);
  expect_num(rt, "'abc'.replace(/(b)(c)/, '$2$1') === 'acb' ? 1 : 0", 1);
  expect_num(rt, "'a1b2'.replace(/\\d/g, (m) => Number(m) + 1) === 'a2b3' ? 1 : 0", 1);
  expect_num(rt, "'x-y'.replaceAll('-', '_') === 'x_y' ? 1 : 0", 1);
  expect_num(rt, "'abc'.search(/b/)", 1);
  expect_num(rt, "'abc'.match(/b/)[0] === 'b' ? 1 : 0", 1);
  expect_num(rt, "'ab ab'.match(/ab/g).length", 2);
  expect_num(rt, "Array.from('a1b2'.matchAll(/[a-z](\\d)/g)).map(m => m[1]).join(',') === '1,2' ? 1 : 0", 1);
  expect_num(rt, "String.fromCharCode(65, 66) === 'AB' ? 1 : 0", 1);
  expect_num(rt, "String.fromCodePoint(0x1F600).codePointAt(0) === 0x1F600 ? 1 : 0", 1);
  expect_num(rt, "'abc' + 123 === 'abc123' ? 1 : 0", 1);
  expect_num(rt, R"JS(String.raw`a\nb1c` === 'a\\nb1c' ? 1 : 0)JS", 1);
  expect_num(rt, "String.prototype[Symbol.iterator] !== undefined ? 1 : 0", 1);
  expect_num(rt, "encodeURIComponent('a b&c') === 'a%20b%26c' ? 1 : 0", 1);
  expect_num(rt, "decodeURIComponent('a%20b') === 'a b' ? 1 : 0", 1);
  expect_num(rt, "encodeURI('http://a.b/c d') === 'http://a.b/c%20d' ? 1 : 0", 1);
  expect_num(rt, "parseInt('0x10') + parseFloat('1.5e2')", 166);
  expect_num(rt, "Number.isInteger(2.0) && !Number.isInteger(2.5) && Number.isFinite(1) && isNaN(NaN) ? 1 : 0", 1);
  expect_num(rt, "(255).toString(16) === 'ff' ? 1 : 0", 1);
  expect_num(rt, "(1.234).toFixed(2) === '1.23' ? 1 : 0", 1);
  expect_num(rt, "(1234.5).toPrecision(3) === '1.23e+3' ? 1 : 0", 1);
}

void test_regex_engine() {
  Runtime rt;
  expect_num(rt, "/a+/.test('caaab') ? 1 : 0", 1);
  expect_num(rt, "/^a.c$/s.test('a\\nc') ? 1 : 0", 1);
  expect_num(rt, "/^A$/i.test('a') ? 1 : 0", 1);
  expect_num(rt, "/^b/m.test('a\\nb') ? 1 : 0", 1);
  expect_num(rt, "/a/.exec('xay')[0] === 'a' ? 1 : 0", 1);
  expect_num(rt, "/a/g.exec('a').index + /a/y.exec('a').index", 0);
  expect_num(rt, "const r = /(a)(b)?/; const m = r.exec('a'); m.length === 3 && m[1] === 'a' && m[2] === undefined ? 1 : 0", 1);
  expect_num(rt, "/(?:ab)+/.exec('ababab')[0].length", 6);
  expect_num(rt, "/\\bword\\b/.test('a word!') ? 1 : 0", 1);
  expect_num(rt, "/(?<name>foo)/.exec('foo').groups.name === 'foo' ? 1 : 0", 1);
  expect_num(rt, "/(?=b)/.exec('ab').index", 1);
  expect_num(rt, "new RegExp('a+', 'g').flags === 'g' ? 1 : 0", 1);
  expect_num(rt, "const r = /a/gy; r.lastIndex = 0; r.exec('a'); r.lastIndex", 1);
  expect_num(rt, "'a1b2c3'.split(/\\d/).join('') === 'abc' ? 1 : 0", 1);
  expect_num(rt, "'abc'.split(/(b)/).join('|') === 'a|b|c' ? 1 : 0", 1);
  expect_num(rt, "/x/d.test('x') && /x/d.exec('x').indices.length === 1 ? 1 : 0", 1);
}

void test_functions_classes() {
  Runtime rt;
  expect_num(rt, "function add(a,b){return a+b;} add.call(null, 2, 3)", 5);
  expect_num(rt, "function add(a,b){return a+b;} add.apply(null, [4, 5])", 9);
  expect_num(rt, "function f(a,b){return a+b;} const g = f.bind(null, 10); g(5)", 15);
  expect_num(rt, "function f(a,b){} f.length + f.name.length", 3);
  expect_num(rt, R"JS(class A { constructor(x){this.x=x;} get double(){return this.x*2;} m(){return this.x+1;} static s(){return 3;} }
const a = new A(4); a.double + a.m() + A.s())JS", 16);
  expect_num(rt, "class A { m(){return 1;} } class B extends A { m(){return super.m() + 1;} } new B().m()", 2);
  expect_num(rt, "class A { constructor(x){this.x=x;} } class B extends A { constructor(){super(9); this.y=1;} } const b = new B(); b.x + b.y", 10);
  expect_num(rt, "class A { static who(){return 'A';} } class B extends A {} B.who() === 'A' ? 1 : 0", 1);
  expect_num(rt, "new (class { constructor(){ this.v = 5; } })() instanceof Object ? 1 : 0", 1);
  expect_num(rt, "function F(){this.a=1;} F.prototype.b=2; const o = new F(); o.a + o.b", 3);
  expect_num(rt, "const o = { m(){ return this.x; }, x: 4 }; o.m()", 4);
  expect_num(rt, "const f = () => this; f() === globalThis ? 1 : 0", 1);
  expect_num(rt, "const o = { x: 1, f() { const g = () => this.x; return g(); } }; o.f()", 1);
  expect_fail(rt, "new Function('a', 'b', 'return a+b')(2, 3)", "disabled");
}

void test_collections_symbols_iter() {
  Runtime rt;
  expect_num(rt, "const m = new Map(); m.set('a', 1).set('b', 2); m.size", 2);
  expect_num(rt, "const m = new Map([[1,'a']]); m.get(1) === 'a' && m.has(1) ? 1 : 0", 1);
  expect_num(rt, "const m = new Map([[1,2]]); m.delete(1); m.size", 0);
  expect_num(rt, "const m = new Map([[1,1],[2,2]]); let s=0; for (const [k,v] of m) s += k+v; s", 6);
  expect_num(rt, "const s = new Set([1,2,2,3]); s.size + (s.has(2)?1:0)", 4);
  expect_num(rt, "const s = new Set([1,2,3]); s.delete(2); Array.from(s).join('') === '13' ? 1 : 0", 1);
  expect_num(rt, "const o = {}; const wm = new WeakMap(); wm.set(o, 7); wm.get(o)", 7);
  expect_num(rt, "const o = {}; const ws = new WeakSet(); ws.add(o); ws.has(o) ? 1 : 0", 1);
  expect_num(rt, "const sym = Symbol('x'); typeof sym === 'symbol' && sym.description === 'x' ? 1 : 0", 1);
  expect_num(rt, "Symbol.for('k') === Symbol.for('k') && Symbol.keyFor(Symbol.for('k')) === 'k' ? 1 : 0", 1);
  expect_num(rt, "const o = {[Symbol.iterator]() { let i=0; return { next: () => i < 3 ? {value: i++, done: false} : {done: true} }; }}; [...o].join(',') === '0,1,2' ? 1 : 0", 1);
  expect_num(rt, "function* g() { yield 1; } typeof g === 'function' ? 1 : 0", 1);
  expect_num(rt, "const it = [1,2,3].values(); it.next().value + it.next().value", 3);
  expect_num(rt, "Array.from({length: 3}, (_, i) => i * 2).join(',') === '0,2,4' ? 1 : 0", 1);
  expect_num(rt, "Math.max(1, 5, 3) + Math.min(1, 5, 3)", 6);
  expect_num(rt, "Math.round(2.5) === 3 && Math.trunc(-2.7) === -2 && Math.sign(-3) === -1 ? 1 : 0", 1);
  expect_num(rt, "Math.imul(2, 3) === 6 && Math.clz32(1) === 31 ? 1 : 0", 1);
  expect_num(rt, "Math.hypot(3, 4)", 5);
  expect_num(rt, "Math.PI > 3.14 && Math.E > 2.71 ? 1 : 0", 1);
  expect_num(rt, "((() => { try { null.x; return 0; } catch (e) { return e instanceof TypeError ? 1 : 2; } })())", 1);
  expect_num(rt, "new RangeError('x').toString() === 'RangeError: x' ? 1 : 0", 1);
  expect_num(rt, "Object.prototype.toString.call([]) === '[object Array]' ? 1 : 0", 1);
  expect_num(rt, "Object.prototype.toString.call(null) === '[object Null]' ? 1 : 0", 1);
}

void expect_after(Runtime& rt, std::string_view first, std::string_view second,
                  std::string_view expected) {
  Value v;
  if (!eval_ok(rt, first, v)) {
    ++g_checks;
    ++g_failures;
    return;
  }
  expect_str(rt, second, expected);
}

void test_promises() {
  Runtime rt;
  expect_num(rt, "(async () => 7)().then === undefined ? 1 : 0", 0);
  expect_str(rt, R"JS(let out = [];
Promise.resolve(1).then(v => out.push(v));
Promise.resolve(2).then(v => out.push(v));
out.length === 0 ? 'sync' : 'eager')JS", "sync");
  expect_after(rt, R"JS(let out = [];
Promise.resolve(1).then(v => out.push(v));
Promise.resolve(2).then(v => out.push(v));
globalThis.__p1 = () => out.join(',');)JS",
               "__p1()", "1,2");
  expect_after(rt, R"JS(let out = '';
new Promise(res => setTimeoutLite(res)).then(v => out = v);
function setTimeoutLite(r){ r('done'); }
globalThis.__p2 = () => out;)JS",
               "__p2()", "done");
  expect_after(rt, R"JS(let out = [];
Promise.resolve(1).then(v => { out.push(v); return v + 1; }).then(v => out.push(v));
globalThis.__p3 = () => out.join(',');)JS",
               "__p3()", "1,2");
  expect_after(rt, R"JS(Promise.all([Promise.resolve(1), Promise.resolve(2)]).then(a => globalThis.__all = a.join(','));)JS",
               "String(__all)", "1,2");
  expect_after(rt, R"JS(Promise.race([Promise.resolve('fast'), Promise.resolve('slow')]).then(v => globalThis.__race = v);)JS",
               "__race", "fast");
  expect_after(rt, R"JS(Promise.reject(new Error('bad')).catch(e => globalThis.__c = e.message);)JS",
               "__c", "bad");
  expect_after(rt, R"JS(Promise.resolve(1).finally(() => globalThis.__f = 1);)JS",
               "String(__f)", "1");
  expect_after(rt, R"JS(let out = [];
Promise.resolve().then(() => out.push('a'));
Promise.resolve().then(() => out.push('b'));
Promise.resolve().then(() => out.push('c'));
globalThis.__p4 = () => out.join('');)JS",
               "__p4()", "abc");
  expect_after(rt, R"JS(new Promise((res, rej) => rej('nope'))
  .then(() => globalThis.__chain = 'wrong', e => { globalThis.__chain = 'caught ' + e; return 'recovered'; })
  .then(v => { globalThis.__chain2 = v; });)JS",
               "__chain + '|' + __chain2", "caught nope|recovered");
}

void test_console_host_and_eval_gate() {
  Runtime rt;
  Value dummy;
  std::string g_err;
  rt.eval("console.log('hi', 1, true); console.warn('w'); console.error('e');", dummy, g_err);
  const auto& out = rt.console_output();
  CHECK(out.size() == 3);
  CHECK(out.size() > 0 && out[0].text == "hi 1 true" && out[0].level == ConsoleLevel::Log);
  CHECK(out.size() > 1 && out[1].text == "w" && out[1].level == ConsoleLevel::Warn);
  CHECK(out.size() > 2 && out[2].text == "e" && out[2].level == ConsoleLevel::Error);

  int callbacks = 0;
  rt.set_console_callback([&](const ConsoleEntry&) { ++callbacks; });
  rt.eval("console.log('cb');", dummy, g_err);
  CHECK(callbacks == 1);
  rt.clear_console_output();
  CHECK(rt.console_output().empty());

  std::string err;
  bool ok = rt.define_global_function("hostAdd", 2, [](const std::vector<Value>& args, Value& result, std::string&) {
    if (args.size() < 2 || !args[0].is_number() || !args[1].is_number()) return false;
    result = Value::number(args[0].number() + args[1].number());
    return true;
  }, &err);
  CHECK(ok);
  CHECK(rt.define_global_value("HOST_NAME", Value::string_utf8("btui"), &err));
  expect_num(rt, "hostAdd(20, 22)", 42);
  expect_str(rt, "HOST_NAME + '!'", "btui!");
  CHECK(!rt.define_global_function("", 0, nullptr, &err));
  CHECK(!rt.define_global_function("x", 0, nullptr, &err));
  expect_fail(rt, "hostAdd('a', 1)", "host function failed");

  // Host error propagation.
  CHECK(rt.define_global_function("boom", 0, [](const std::vector<Value>&, Value&, std::string& e) {
    e = "host exploded";
    return false;
  }, &err));
  expect_fail(rt, "boom()", "host exploded");

  // eval() and Function constructor are disabled by default.
  expect_fail(rt, "eval('1 + 1')", "disabled");
  expect_fail(rt, "new Function('return 1')", "disabled");

  Config cfg;
  cfg.allow_eval = true;
  Runtime rt2(cfg);
  expect_num(rt2, "eval('1 + 2')", 3);
  expect_num(rt2, "new Function('a', 'return a * 3')(4)", 12);
  expect_num(rt2, "globalThis.__x = 5; eval('__x + 1')", 6);

  // Indirect eval.
  expect_num(rt2, "const ev = eval; ev('40 + 2')", 42);
}

void test_host_bindings() {
  Runtime rt;
  // Host method receives this and arguments.
  CHECK(rt.define_global_method("who", 0, [](const Value& self, const std::vector<Value>& args,
                                            Value& result, std::string&) {
    (void)self;
    (void)args;
    result = Value::string_utf8("method");
    return true;
  }));
  expect_str(rt, "who()", "method");
  CHECK(rt.define_global_method("selfX", 0, [](const Value& self, const std::vector<Value>&,
                                              Value& result, std::string&) {
    result = self.is_object() ? Value::number(1) : Value::number(0);
    return true;
  }));
  CHECK(rt.define_global_value("selfObj", rt.make_object()));
  expect_num(rt, "selfObj.m = selfX; selfObj.m()", 1);

  // Objects, properties, accessors, arrays.
  Value obj = rt.make_object();
  CHECK(rt.define_property(obj, "a", Value::number(2)));
  CHECK(rt.set_property(obj, "b", Value::string_utf8("x")));
  CHECK(rt.define_global_value("hostObj", obj));
  expect_num(rt, "hostObj.a + 1", 3);
  expect_str(rt, "hostObj.b", "x");
  expect_num(rt, "hostObj.a = 9; hostObj.a", 9);
  CHECK(rt.define_accessor(obj, "seven", rt.make_function("get", 0, [](const Value&,
                            const std::vector<Value>&, Value& result, std::string&) {
    result = Value::number(7);
    return true;
  }), Value::undefined()));
  expect_num(rt, "hostObj.seven", 7);

  Value arr = rt.make_array({Value::number(1), Value::number(2)});
  CHECK(rt.define_element(arr, 2, Value::number(3)));
  CHECK(rt.set_element(arr, 1, Value::number(20)));
  CHECK(rt.define_global_value("hostArr", arr));
  expect_num(rt, "hostArr[0] + hostArr[1] + hostArr[2]", 24);
  expect_num(rt, "hostArr.length", 3);
  Value el;
  CHECK(rt.get_element(arr, 2, el));
  CHECK(el.is_number() && el.number() == 3);
  Value got;
  CHECK(rt.get_property(obj, "a", got));
  CHECK(got.is_number() && got.number() == 9);
  CHECK(rt.has_property(obj, "a"));
  CHECK(rt.delete_property(obj, "b"));
  expect_num(rt, "'b' in hostObj ? 0 : 1", 1);

  // Calling a JS function with a custom this and draining microtasks.
  Value unused;
  std::string err;
  CHECK(rt.eval("var side = 0; function f(x) { side = x + this.base; Promise.resolve().then(function(){ side += 10; }); return side; }", unused, err));
  Value fn;
  CHECK(rt.get_property(rt.global_object(), "f", fn));
  CHECK(rt.is_callable_value(fn));
  Value self = rt.make_object();
  CHECK(rt.set_property(self, "base", Value::number(5)));
  Value res;
  CHECK(rt.invoke(fn, self, {Value::number(1)}, res, err));
  CHECK(res.is_number() && res.number() == 6);
  expect_num(rt, "side", 16);
  // Errors from invoked JS are caught.
  CHECK(rt.eval("function bad() { throw new Error('nope'); }", unused, err));
  Value bad;
  CHECK(rt.get_property(rt.global_object(), "bad", bad));
  CHECK(!rt.invoke(bad, self, {}, res, err));
  CHECK(err.find("nope") != std::string::npos);

  // Conversion helpers and Error factory.
  Value sval = Value::number(12.5);
  std::string sout;
  CHECK(rt.to_string(sval, sout, err) && sout == "12.5");
  double dval = 0;
  CHECK(rt.to_number(Value::string_utf8("42"), dval, err) && dval == 42);
  bool bval = false;
  CHECK(rt.to_boolean(Value::string_utf8(""), bval) && !bval);
  Value terr = rt.make_error("TypeError", "bad thing");
  CHECK(rt.define_global_value("hostTypeError", terr));
  expect_num(rt, "hostTypeError instanceof TypeError && hostTypeError.message === 'bad thing' ? 1 : 0", 1);
}

void test_sandbox_limits() {
  {
    Config cfg;
    cfg.step_limit = 20000;
    Runtime rt(cfg);
    expect_fail(rt, "while (true) {}", "step limit");
    expect_num(rt, "let s = 0; for (let i = 0; i < 100; i++) s += i; s", 4950);
  }
  {
    Config cfg;
    cfg.max_call_depth = 20;
    Runtime rt(cfg);
    expect_fail(rt, "function f() { return f(); } f();", "call stack");
    expect_num(rt, "function f(n) { return n ? f(n - 1) + 1 : 0; } f(10)", 10);
  }
  {
    Config cfg;
    cfg.max_string_length = 64;
    Runtime rt(cfg);
    expect_fail(rt, "'x'.repeat(1000)", "maximum string length");
    expect_str(rt, "'x'.repeat(10)", "xxxxxxxxxx");
  }
  {
    Config cfg;
    cfg.regex_step_limit = 5000;
    Runtime rt(cfg);
    expect_fail(rt, "/(a+)+$/.test('aaaaaaaaaaaaaaaaaaaaaaaaaaaaX')", "regex step limit");
    expect_num(rt, "/a+/.test('aaa') ? 1 : 0", 1);
  }
  {
    Config cfg;
    cfg.max_heap_bytes = 2ull * 1024ull * 1024ull;
    Runtime rt(cfg);
    expect_fail(rt, "let a = []; for (let i = 0; i < 1000000; i++) a.push({i});", "heap limit");
  }
  {
    Config cfg;
    cfg.time_limit_ms = 50;
    cfg.step_limit = 0;  // disable step budget to exercise the wall clock
    Runtime rt(cfg);
    expect_fail(rt, "while (true) {}", "time limit");
  }
  {
    // Sandbox aborts are not catchable by JS.
    Config cfg;
    cfg.step_limit = 5000;
    Runtime rt(cfg);
    expect_fail(rt, "try { while (true) {} } catch (e) { console.log('caught'); }", "step limit");
  }
  {
    // Stack overflow RangeError is catchable.
    Config cfg;
    cfg.max_call_depth = 16;
    Runtime rt(cfg);
    expect_num(rt, "function f() { try { return f(); } catch (e) { return e instanceof RangeError ? 7 : 0; } } f()", 7);
  }
}

void test_eval_parsed_reuse() {
  std::u16string src = u"var parsedA = 40; parsedA + 2";
  std::u16string filename = u"<cached-program>";
  std::shared_ptr<ast::Program> program;
  std::string perr;
  CHECK(ast::parse_program(src, filename, program, perr));
  CHECK(program != nullptr);
  if (!program) return;
  Runtime a, b;
  Value out;
  std::string err;
  CHECK(a.eval_parsed(program, out, err));
  CHECK(out.is_number() && out.number() == 42);
  CHECK(a.eval_parsed(program, out, err));
  CHECK(out.is_number() && out.number() == 42);
  CHECK(b.eval_parsed(program, out, err));
  CHECK(out.is_number() && out.number() == 42);
  CHECK(a.eval("parsedA = 7; parsedA", out, err));
  CHECK(out.is_number() && out.number() == 7);
  CHECK(b.eval("parsedA", out, err));
  CHECK(out.is_number() && out.number() == 40);
  // Syntax errors from normal eval still report cleanly.
  Value bad;
  CHECK(!b.eval("function (", bad, err));
  CHECK(err.find("SyntaxError") != std::string::npos);
  // eval_parsed rejects an empty program instead of crashing.
  std::shared_ptr<ast::Program> empty;
  CHECK(!b.eval_parsed(empty, out, err));
}

void test_syntax_errors_and_stats() {
  Runtime rt;
  expect_fail(rt, "function (", "SyntaxError");
  expect_fail(rt, "let x = ;", "SyntaxError");
  expect_fail(rt, "const a = 1; a = 2;", "TypeError");
  expect_fail(rt, "let x = 1; let x = 2;", "SyntaxError");
  expect_fail(rt, "with ({}) {}", "SyntaxError");
  expect_fail(rt, "throw new Error('boom')", "boom");
  expect_num(rt, "1", 1);
  expect_fail(rt, "undefinedVariable + 1", "ReferenceError");
}

}  // namespace

int main() {
  test_language_basics();
  test_objects_arrays();
  test_strings_regex();
  test_regex_engine();
  test_functions_classes();
  test_collections_symbols_iter();
  test_promises();
  test_console_host_and_eval_gate();
  test_host_bindings();
  test_sandbox_limits();
  test_eval_parsed_reuse();
  test_syntax_errors_and_stats();
  std::printf("%d checks, %d failures\n", g_checks, g_failures);
  return g_failures == 0 ? 0 : 1;
}
