#include "dom/bootstrap_js.hpp"

namespace btui::dom {

const char* bootstrap_js() {
  static const char kScript[] = R"BTUIJS(
(function () {
  var G = globalThis;
  function H(op) {
    var a = [op];
    for (var i = 1; i < arguments.length; i++) a.push(arguments[i]);
    return __btui_host.apply(null, a);
  }
  function def(obj, name, value) {
    Object.defineProperty(obj, name, { value: value, writable: true, configurable: true, enumerable: false });
  }
  function defGet(obj, name, getter) {
    Object.defineProperty(obj, name, { get: getter, configurable: true, enumerable: true });
  }
  function defGetSet(obj, name, getter, setter) {
    Object.defineProperty(obj, name, { get: getter, set: setter, configurable: true, enumerable: true });
  }
  function defMethod(obj, name, fn) {
    Object.defineProperty(obj, name, { value: fn, writable: true, configurable: true, enumerable: false });
  }
  function arg(id, ndx) {
    if (arguments.length < 2) ndx = 0;
    return ndx < id.length ? id[ndx] : undefined;
  }
  function domError(name, message) {
    var e = new Error(message || name);
    e.name = name;
    return e;
  }
  function tryHost() {
    try { return __btui_host.apply(null, arguments); } catch (e) { return null; }
  }
  function rectFromMetrics(m) {
    var x = m && m[0] !== undefined ? Number(m[0]) || 0 : 0;
    var y = m && m[1] !== undefined ? Number(m[1]) || 0 : 0;
    var w = m && m[2] !== undefined ? Number(m[2]) || 0 : 0;
    var h = m && m[3] !== undefined ? Number(m[3]) || 0 : 0;
    return { x: x, y: y, top: y, left: x, right: x + w, bottom: y + h, width: w, height: h };
  }
  function layoutMetrics(id) {
    var m = tryHost('layout_metrics', id);
    if (m && typeof m.length === 'number' && m.length >= 4) return m;
    return [0, 0, 0, 0, 0, 0, 0, 0];
  }
  var scrollState = { x: 0, y: 0, vw: 0, vh: 0, contentH: 0, contentW: 0, known: false, ready: false };
  function readScrollMetrics() {
    var m = tryHost('scroll_metrics');
    if (m && typeof m.length === 'number' && m.length >= 2) {
      var x = Number(m[0]) || 0, y = Number(m[1]) || 0;
      var vw = m.length > 2 ? Number(m[2]) || 0 : 0;
      var vh = m.length > 3 ? Number(m[3]) || 0 : 0;
      var ch = m.length > 4 ? Number(m[4]) || 0 : 0;
      var cw = Number(tryHost('scroll_width')) || 0;
      if (!cw && m.length > 5) cw = Number(m[5]) || 0;
      var changed = scrollState.ready && (x !== scrollState.x || y !== scrollState.y);
      scrollState.x = x; scrollState.y = y; scrollState.vw = vw; scrollState.vh = vh;
      scrollState.contentH = ch; scrollState.contentW = cw || vw;
      scrollState.known = true;
      if (!scrollState.ready) { scrollState.ready = true; }
      else if (changed) {
        var ev = new Event('scroll'); ev.isTrusted = true;
        try { dispatchToId(0, ev); } catch (e) {}
      }
    }
    return scrollState;
  }

  // ------------------------------------------------------------ event system
  var listeners = new Map();      // target id -> Map(type -> [record])
  var handlerProps = new Map();   // target id -> Map(type -> fn)
  function eventTypeKey(type) { return String(type).toLowerCase(); }
  function addEvt(targetId, type, fn, opts) {
    if (fn === null || fn === undefined) return;
    var t = typeof fn;
    if (t !== 'function' && t !== 'object') return;
    var capture = false, once = false;
    if (typeof opts === 'boolean') capture = opts;
    else if (opts) { capture = !!opts.capture; once = !!opts.once; }
    var key = eventTypeKey(type);
    var m = listeners.get(targetId);
    if (!m) { m = new Map(); listeners.set(targetId, m); }
    var arr = m.get(key);
    if (!arr) { arr = []; m.set(key, arr); }
    for (var i = 0; i < arr.length; i++) {
      if (arr[i].fn === fn && arr[i].capture === capture && !arr[i].removed) return;
    }
    arr.push({ fn: fn, capture: capture, once: once, removed: false });
  }
  function removeEvt(targetId, type, fn, opts) {
    var capture = false;
    if (typeof opts === 'boolean') capture = opts;
    else if (opts) capture = !!opts.capture;
    var m = listeners.get(targetId);
    if (!m) return;
    var arr = m.get(eventTypeKey(type));
    if (!arr) return;
    for (var i = 0; i < arr.length; i++) {
      if (arr[i].fn === fn && arr[i].capture === capture) { arr[i].removed = true; arr.splice(i, 1); return; }
    }
  }
  function setHandlerProp(targetId, type, fn) {
    var key = eventTypeKey(type);
    var m = handlerProps.get(targetId);
    if (!m) { m = new Map(); handlerProps.set(targetId, m); }
    if (fn === null || fn === undefined) { m.delete(key); return; }
    m.set(key, fn);
  }
  function getHandlerProp(targetId, type) {
    var m = handlerProps.get(targetId);
    if (!m) return null;
    var f = m.get(eventTypeKey(type));
    return f === undefined ? null : f;
  }
  function fireOne(fn, thisObj, ev) {
    if (typeof fn === 'function') fn.call(thisObj, ev);
    else if (fn && typeof fn.handleEvent === 'function') fn.handleEvent(ev);
  }
  function invokeOn(targetId, ev, phase) {
    var key = eventTypeKey(ev.type);
    ev.currentTarget = targetId === 0 ? G : wrapRef(targetId);
    ev.eventPhase = phase === 'capture' ? 1 : (phase === 'target' ? 2 : 3);
    var m = listeners.get(targetId);
    var arr = m ? m.get(key) : null;
    if (arr) {
      var snap = arr.slice();
      for (var i = 0; i < snap.length; i++) {
        var rec = snap[i];
        if (rec.removed) continue;
        if (phase === 'capture' && !rec.capture) continue;
        if (phase === 'bubble' && rec.capture) continue;
        if (rec.once) {
          rec.removed = true;
          for (var j = 0; j < arr.length; j++) if (arr[j] === rec) { arr.splice(j, 1); break; }
        }
        fireOne(rec.fn, ev.currentTarget, ev);
        if (ev.__immediateStopped) return;
      }
    }
    if (phase !== 'capture' && !ev.__immediateStopped) {
      var hp = getHandlerProp(targetId, ev.type);
      if (hp) {
        fireOne(hp, ev.currentTarget, ev);
        if (ev.__immediateStopped) return;
      }
      if (targetId !== 0) {
        var inline = H('inline_handler', targetId, key);
        if (inline) {
          var ret = inline.call(ev.currentTarget, ev);
          if (ret === false && ev.cancelable) ev.preventDefault();
        }
      }
    }
  }
  function dispatchToId(startId, ev) {
    if (!ev || typeof ev !== 'object') throw new TypeError('dispatchEvent requires an Event');
    ev.target = startId === 0 ? G : wrapRef(startId);
    ev.__stopped = false;
    ev.__immediateStopped = false;
    if (ev.defaultPrevented === undefined) ev.defaultPrevented = false;
    var nodes = [];
    var cur = startId;
    if (startId === 0) {
      nodes.push(0);
    } else {
      while (cur) { nodes.push(cur); cur = H('parent', cur); }
      var last = nodes[nodes.length - 1];
      if (last !== undefined && H('type', last) === 9) nodes.push(0);
    }
    var i;
    for (i = nodes.length - 1; i >= 1; i--) {
      if (ev.__stopped) break;
      invokeOn(nodes[i], ev, 'capture');
    }
    if (!ev.__stopped) invokeOn(nodes[0], ev, 'target');
    if (ev.bubbles) {
      for (i = 1; i < nodes.length; i++) {
        if (ev.__stopped) break;
        invokeOn(nodes[i], ev, 'bubble');
      }
    }
    ev.currentTarget = null;
    ev.eventPhase = 0;
    return !ev.defaultPrevented;
  }
  G.__btui_fire_event = function (id, type, bubbles, cancelable) {
    var ev = new Event(type, { bubbles: bubbles !== false, cancelable: cancelable !== false });
    ev.isTrusted = true;
    return dispatchToId(id, ev);
  };
  G.__btui_fire_mouse_event = function (id, type, x, y, button, buttons, shift, ctrl, alt, bubbles, cancelable) {
    var init = { bubbles: bubbles !== false, cancelable: cancelable !== false,
      clientX: Number(x) || 0, clientY: Number(y) || 0,
      button: Number(button) || 0, buttons: Number(buttons) || 0,
      shiftKey: !!shift, ctrlKey: !!ctrl, altKey: !!alt, metaKey: false };
    var pointer = String(type).indexOf('pointer') === 0;
    var ev = pointer ? new PointerEvent(type, init) : new MouseEvent(type, init);
    ev.isTrusted = true;
    return dispatchToId(id, ev);
  };
  G.addEventListener = function (type, fn, opts) { addEvt(0, type, fn, opts); };
  G.removeEventListener = function (type, fn, opts) { removeEvt(0, type, fn, opts); };
  G.dispatchEvent = function (ev) { return dispatchToId(0, ev); };

  function Event(type, init) {
    if (!(this instanceof Event)) throw new TypeError('Failed to construct Event');
    this.type = String(type);
    this.bubbles = !!(init && init.bubbles);
    this.cancelable = !!(init && init.cancelable);
    this.defaultPrevented = false;
    this.target = null;
    this.currentTarget = null;
    this.eventPhase = 0;
    this.timeStamp = 0;
    this.isTrusted = false;
    this.__stopped = false;
    this.__immediateStopped = false;
  }
  defMethod(Event.prototype, 'preventDefault', function () { if (this.cancelable) this.defaultPrevented = true; });
  defMethod(Event.prototype, 'stopPropagation', function () { this.__stopped = true; });
  defMethod(Event.prototype, 'stopImmediatePropagation', function () { this.__stopped = true; this.__immediateStopped = true; });
  defMethod(Event.prototype, 'composedPath', function () { return []; });
  Event.NONE = 0; Event.CAPTURING_PHASE = 1; Event.AT_TARGET = 2; Event.BUBBLING_PHASE = 3;

  function CustomEvent(type, init) {
    Event.call(this, type, init);
    this.detail = init && init.detail !== undefined ? init.detail : null;
  }
  CustomEvent.prototype = Object.create(Event.prototype);
  CustomEvent.prototype.constructor = CustomEvent;

  function MouseEvent(type, init) {
    Event.call(this, type, init);
    this.clientX = init && init.clientX !== undefined ? init.clientX : 0;
    this.clientY = init && init.clientY !== undefined ? init.clientY : 0;
    this.screenX = init && init.screenX !== undefined ? init.screenX : 0;
    this.screenY = init && init.screenY !== undefined ? init.screenY : 0;
    this.button = init && init.button !== undefined ? init.button : 0;
    this.buttons = init && init.buttons !== undefined ? init.buttons : 0;
    this.ctrlKey = !!(init && init.ctrlKey);
    this.shiftKey = !!(init && init.shiftKey);
    this.altKey = !!(init && init.altKey);
    this.metaKey = !!(init && init.metaKey);
    this.relatedTarget = init && init.relatedTarget ? init.relatedTarget : null;
  }
  MouseEvent.prototype = Object.create(Event.prototype);
  MouseEvent.prototype.constructor = MouseEvent;

  function PointerEvent(type, init) {
    MouseEvent.call(this, type, init);
    this.pointerId = init && init.pointerId !== undefined ? Number(init.pointerId) : 1;
    this.pointerType = init && init.pointerType !== undefined ? String(init.pointerType) : 'mouse';
    this.isPrimary = init && init.isPrimary !== undefined ? !!init.isPrimary : true;
    this.width = init && init.width !== undefined ? Number(init.width) : 1;
    this.height = init && init.height !== undefined ? Number(init.height) : 1;
    this.pressure = init && init.pressure !== undefined ? Number(init.pressure) : 0;
  }
  PointerEvent.prototype = Object.create(MouseEvent.prototype);
  PointerEvent.prototype.constructor = PointerEvent;

  function KeyboardEvent(type, init) {
    Event.call(this, type, init);
    this.key = init && init.key !== undefined ? String(init.key) : '';
    this.code = init && init.code !== undefined ? String(init.code) : '';
    this.keyCode = init && init.keyCode !== undefined ? init.keyCode : 0;
    this.which = this.keyCode;
    this.ctrlKey = !!(init && init.ctrlKey);
    this.shiftKey = !!(init && init.shiftKey);
    this.altKey = !!(init && init.altKey);
    this.metaKey = !!(init && init.metaKey);
    this.repeat = !!(init && init.repeat);
  }
  KeyboardEvent.prototype = Object.create(Event.prototype);
  KeyboardEvent.prototype.constructor = KeyboardEvent;

  function FocusEvent(type, init) {
    Event.call(this, type, init);
    this.relatedTarget = init && init.relatedTarget ? init.relatedTarget : null;
  }
  FocusEvent.prototype = Object.create(Event.prototype);
  FocusEvent.prototype.constructor = FocusEvent;

  function InputEvent(type, init) {
    Event.call(this, type, init);
    this.data = init && init.data !== undefined ? init.data : null;
    this.inputType = init && init.inputType !== undefined ? init.inputType : '';
  }
  InputEvent.prototype = Object.create(Event.prototype);
  InputEvent.prototype.constructor = InputEvent;

  // -------------------------------------------------------- wrapper registry
  var wrappers = new Map();
  function wrapRef(id) {
    if (!id) return null;
    var w = wrappers.get(id);
    if (w) return w;
    var k = H('kind', id);
    var proto = ElementProto;
    if (k === 'element') {
      if (H('namespace', id) === 'http://www.w3.org/1999/xhtml') proto = HTMLElementProto;
    }
    else if (k === 'text') proto = TextProto;
    else if (k === 'comment') proto = CommentProto;
    else if (k === 'document') proto = DocumentProto;
    else if (k === 'fragment') proto = FragmentProto;
    else if (k === 'doctype') proto = DocumentTypeProto;
    w = Object.create(proto);
    Object.defineProperty(w, '__id', { value: id, writable: false, enumerable: false, configurable: false });
    wrappers.set(id, w);
    return w;
  }
  function makeList(ids, mapper) {
    var out = [];
    for (var i = 0; i < ids.length; i++) out.push(mapper(ids[i]));
    Object.defineProperty(out, 'item', { value: function (i) { return i >= 0 && i < this.length ? this[i] : null; }, writable: true, configurable: true, enumerable: false });
    return out;
  }
  function wrapList(ids) { return makeList(ids, wrapRef); }
  function nodeIdOf(obj) {
    if (obj && typeof obj === 'object' && typeof obj.__id === 'number') return obj.__id;
    throw new TypeError('Not a DOM node');
  }
  function asNode(x) {
    if (x && typeof x === 'object' && typeof x.__id === 'number') return x;
    return document.createTextNode(String(x));
  }

  // ------------------------------------------------------------ EventTarget
  function EventTarget() {}
  defMethod(EventTarget.prototype, 'addEventListener', function (type, fn, opts) { addEvt(this.__id, type, fn, opts); });
  defMethod(EventTarget.prototype, 'removeEventListener', function (type, fn, opts) { removeEvt(this.__id, type, fn, opts); });
  defMethod(EventTarget.prototype, 'dispatchEvent', function (ev) { return dispatchToId(this.__id, ev); });

  // -------------------------------------------------------------------- Node
  function Node() {}
  Node.prototype = Object.create(EventTarget.prototype);
  Node.prototype.constructor = Node;
  Node.ELEMENT_NODE = 1; Node.TEXT_NODE = 3; Node.COMMENT_NODE = 8;
  Node.DOCUMENT_NODE = 9; Node.DOCUMENT_TYPE_NODE = 10; Node.DOCUMENT_FRAGMENT_NODE = 11;
  var NodeProto = Node.prototype;

  defGet(NodeProto, 'nodeType', function () { return H('type', this.__id); });
  defGet(NodeProto, 'nodeName', function () { return H('node_name', this.__id); });
  defGetSet(NodeProto, 'nodeValue', function () {
    var v = H('node_value', this.__id);
    return v === null ? null : v;
  }, function (v) { H('set_node_value', this.__id, v === null || v === undefined ? '' : String(v)); });
  defGet(NodeProto, 'ownerDocument', function () {
    if (H('type', this.__id) === 9) return null;
    return wrapRef(H('root'));
  });
  defGet(NodeProto, 'parentNode', function () { return wrapRef(H('parent', this.__id)); });
  defGet(NodeProto, 'parentElement', function () {
    var p = H('parent', this.__id);
    if (!p || H('type', p) !== 1) return null;
    return wrapRef(p);
  });
  defGet(NodeProto, 'childNodes', function () { return wrapList(H('children', this.__id)); });
  defGet(NodeProto, 'firstChild', function () {
    var c = H('children', this.__id);
    return c.length ? wrapRef(c[0]) : null;
  });
  defGet(NodeProto, 'lastChild', function () {
    var c = H('children', this.__id);
    return c.length ? wrapRef(c[c.length - 1]) : null;
  });
  function siblingOf(self, dir) {
    var p = H('parent', self.__id);
    if (!p) return 0;
    var c = H('children', p);
    for (var i = 0; i < c.length; i++) if (c[i] === self.__id) return i + dir >= 0 && i + dir < c.length ? c[i + dir] : 0;
    return 0;
  }
  defGet(NodeProto, 'previousSibling', function () { return wrapRef(siblingOf(this, -1)); });
  defGet(NodeProto, 'nextSibling', function () { return wrapRef(siblingOf(this, 1)); });
  defGet(NodeProto, 'isConnected', function () { return H('is_connected', this.__id); });
  defGetSet(NodeProto, 'textContent', function () { return H('text_content', this.__id); },
    function (v) { H('set_text_content', this.__id, v === null || v === undefined ? '' : String(v)); });
  defMethod(NodeProto, 'hasChildNodes', function () { return H('children', this.__id).length > 0; });
  defMethod(NodeProto, 'contains', function (other) {
    if (!other || typeof other.__id !== 'number') return false;
    return H('contains', this.__id, other.__id);
  });
  defMethod(NodeProto, 'appendChild', function (child) {
    var id = nodeIdOf(child);
    H('append_child', this.__id, id);
    scheduleDomObservers();
    return child;
  });
  defMethod(NodeProto, 'insertBefore', function (newChild, ref) {
    var nid = nodeIdOf(newChild);
    var rid = ref ? nodeIdOf(ref) : 0;
    H('insert_before', this.__id, nid, rid);
    scheduleDomObservers();
    return newChild;
  });
  defMethod(NodeProto, 'removeChild', function (child) {
    H('remove_child', this.__id, nodeIdOf(child));
    scheduleDomObservers();
    return child;
  });
  defMethod(NodeProto, 'replaceChild', function (newChild, oldChild) {
    H('replace_child', this.__id, nodeIdOf(newChild), nodeIdOf(oldChild));
    scheduleDomObservers();
    return oldChild;
  });
  defMethod(NodeProto, 'cloneNode', function (deep) {
    return wrapRef(H('clone_node', this.__id, !!deep));
  });
  defMethod(NodeProto, 'normalize', function () {});

  // --------------------------------------------------------- CharacterData
  function CharacterData() {}
  CharacterData.prototype = Object.create(Node.prototype);
  CharacterData.prototype.constructor = CharacterData;
  var CharProto = CharacterData.prototype;
  defGetSet(CharProto, 'data', function () { return H('node_value', this.__id) || ''; },
    function (v) { H('set_node_value', this.__id, String(v)); });
  defGet(CharProto, 'length', function () { return (H('node_value', this.__id) || '').length; });
  defMethod(CharProto, 'remove', function () {
    var p = H('parent', this.__id);
    if (p) H('remove_child', p, this.__id);
  });

  function Text(data) {
    if (!(this instanceof Text)) return document.createTextNode(String(data === undefined ? '' : data));
    throw new TypeError('Illegal constructor');
  }
  Text.prototype = Object.create(CharacterData.prototype);
  Text.prototype.constructor = Text;
  var TextProto = Text.prototype;
  defGetSet(TextProto, 'wholeText', function () { return H('node_value', this.__id) || ''; },
    function (v) { H('set_node_value', this.__id, String(v)); });
  defMethod(TextProto, 'splitText', function (offset) {
    var self = this;
    var text = H('node_value', self.__id) || '';
    var i = Number(offset) || 0;
    var head = text.slice(0, i);
    var tail = text.slice(i);
    var rest = document.createTextNode(tail);
    var p = H('parent', self.__id);
    if (p) {
      var next = siblingOf(self, 1);
      H('insert_before', p, rest.__id, next);
    }
    H('set_node_value', self.__id, head);
    return rest;
  });

  function Comment(data) {
    if (!(this instanceof Comment)) return document.createComment(String(data === undefined ? '' : data));
    throw new TypeError('Illegal constructor');
  }
  Comment.prototype = Object.create(CharacterData.prototype);
  Comment.prototype.constructor = Comment;
  var CommentProto = Comment.prototype;

  function DocumentType() {}
  DocumentType.prototype = Object.create(Node.prototype);
  DocumentType.prototype.constructor = DocumentType;
  var DocumentTypeProto = DocumentType.prototype;
  defGet(DocumentTypeProto, 'name', function () { return H('node_name', this.__id); });

  // --------------------------------------------------------- DOMTokenList
  var tokenLists = new Map();
  function DOMTokenList(elId) { this.__elId = elId; }
  function tokensOf(elId) {
    var v = H('get_attr', elId, 'class');
    if (v === null || v === undefined) return [];
    var parts = String(v).split(/\s+/);
    var out = [];
    for (var i = 0; i < parts.length; i++) if (parts[i]) out.push(parts[i]);
    return out;
  }
  function saveTokens(elId, arr) {
    var el = wrapRef(elId), snap = __btui_transition_begin(el);
    H('set_attr', elId, 'class', arr.join(' '));
    __btui_transition_end(el, snap);
    scheduleDomObservers();
  }
  defGet(DOMTokenList.prototype, 'length', function () { return tokensOf(this.__elId).length; });
  defGetSet(DOMTokenList.prototype, 'value', function () { var v = H('get_attr', this.__elId, 'class'); return v === null || v === undefined ? '' : String(v); },
    function (v) { H('set_attr', this.__elId, 'class', String(v)); });
  defMethod(DOMTokenList.prototype, 'item', function (i) { var a = tokensOf(this.__elId); return i >= 0 && i < a.length ? a[i] : null; });
  defMethod(DOMTokenList.prototype, 'contains', function (t) { return tokensOf(this.__elId).indexOf(String(t)) >= 0; });
  defMethod(DOMTokenList.prototype, 'add', function () {
    var a = tokensOf(this.__elId);
    for (var i = 0; i < arguments.length; i++) { var t = String(arguments[i]); if (a.indexOf(t) < 0) a.push(t); }
    saveTokens(this.__elId, a);
  });
  defMethod(DOMTokenList.prototype, 'remove', function () {
    var a = tokensOf(this.__elId);
    for (var i = 0; i < arguments.length; i++) {
      var t = String(arguments[i]);
      var ix = a.indexOf(t);
      if (ix >= 0) a.splice(ix, 1);
    }
    saveTokens(this.__elId, a);
  });
  defMethod(DOMTokenList.prototype, 'toggle', function (t, force) {
    t = String(t);
    var a = tokensOf(this.__elId);
    var ix = a.indexOf(t);
    var has = ix >= 0;
    if (force === undefined) force = !has;
    if (force && !has) { a.push(t); saveTokens(this.__elId, a); return true; }
    if (!force && has) { a.splice(ix, 1); saveTokens(this.__elId, a); return false; }
    return !!force;
  });
  defMethod(DOMTokenList.prototype, 'replace', function (oldT, newT) {
    oldT = String(oldT); newT = String(newT);
    var a = tokensOf(this.__elId);
    var ix = a.indexOf(oldT);
    if (ix < 0) return false;
    if (a.indexOf(newT) < 0) a[ix] = newT; else a.splice(ix, 1);
    saveTokens(this.__elId, a);
    return true;
  });
  defMethod(DOMTokenList.prototype, 'toString', function () { return this.value; });
  defMethod(DOMTokenList.prototype, 'forEach', function (fn, thisArg) {
    var a = tokensOf(this.__elId);
    for (var i = 0; i < a.length; i++) fn.call(thisArg, a[i], i, this);
  });

  // ------------------------------------------------- CSSStyleDeclaration
  function defineStyleNamedAccessor(obj, name) {
    if (!name || typeof name !== 'string') return;
    var old = Object.getOwnPropertyDescriptor(obj, name);
    if (old && old.configurable === false) return;
    Object.defineProperty(obj, name, {
      configurable: true, enumerable: true,
      get: function () { return obj.getPropertyValue ? obj.getPropertyValue(name) : ''; },
      set: function (v) {
        if (obj.setProperty) obj.setProperty(name, v === null || v === undefined ? '' : String(v), '');
      }
    });
  }
  function defineExistingStyleAccessors(obj, elId) {
    var names = H('style_names', elId);
    for (var i = 0; i < names.length; i++) {
      var n = String(names[i]);
      if (n.indexOf('-') >= 0) defineStyleNamedAccessor(obj, n);
    }
  }
  function CSSStyleDeclaration(elId) {
    this.__elId = elId;
    defineExistingStyleAccessors(this, elId);
  }
  function buildComputedStyleDeclaration(values) {
    values = values || {};
    var names = Object.keys(values);
    var o = { cssText: '' };
    o.getPropertyValue = function (n) {
      var raw = String(n), lo = raw.toLowerCase();
      if (Object.prototype.hasOwnProperty.call(values, raw)) return values[raw] || '';
      return values[lo] || '';
    };
    o.getPropertyPriority = function () { return ''; };
    o.item = function (i) { return names[i] || ''; };
    o.setProperty = o.removeProperty = function () {};
    Object.defineProperty(o, 'length', { get: function () { return names.length; } });
    for (var i = 0; i < names.length; i++) (function (name) {
      var camel = name.replace(/-([a-z])/g, function (_, c) { return c.toUpperCase(); });
      Object.defineProperty(o, camel, { get: function () { return values[name]; }, enumerable: true });
      if (name.indexOf('-') >= 0) defineStyleNamedAccessor(o, name);
    })(names[i]);
    o.cssText = names.map(function (n) { return n + ': ' + values[n] + ';'; }).join(' ');
    return o;
  }
  var cssProto = CSSStyleDeclaration.prototype;
  function cssPropKey(name) {
    var s = String(name);
    return s.indexOf('--') === 0 ? s : s.toLowerCase();
  }
  function camelToCss(name) {
    if (name === 'cssFloat' || name === 'styleFloat') return 'float';
    if (/^(webkit|Webkit|Moz|moz|ms|O|o)[A-Z]/.test(name)) {
      var prefix = name.indexOf('webkit') === 0 || name.indexOf('Webkit') === 0 ? '-webkit-' :
        name.indexOf('Moz') === 0 || name.indexOf('moz') === 0 ? '-moz-' :
        name.indexOf('ms') === 0 ? '-ms-' : '-o-';
      var rest = name.replace(/^(webkit|Webkit|Moz|moz|ms|O|o)/, '');
      return prefix + rest.charAt(0).toLowerCase() + rest.slice(1).replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); });
    }
    var out = '';
    for (var i = 0; i < name.length; i++) {
      var c = name.charAt(i);
      if (c >= 'A' && c <= 'Z') out += '-' + c.toLowerCase();
      else out += c;
    }
    return out;
  }
  defGetSet(cssProto, 'cssText', function () { var v = H('style_text', this.__elId); return v || ''; },
    function (v) {
      var el = wrapRef(this.__elId), snap = __btui_transition_begin(el);
      H('set_style_text', this.__elId, String(v)); defineExistingStyleAccessors(this, this.__elId);
      __btui_transition_end(el, snap);
      scheduleDomObservers();
    });
  defMethod(cssProto, 'getPropertyValue', function (name) {
    var v = H('style_get', this.__elId, cssPropKey(name));
    return v === null || v === undefined ? '' : String(v);
  });
  defMethod(cssProto, 'getPropertyPriority', function (name) {
    var v = H('style_priority', this.__elId, cssPropKey(name));
    return v === null || v === undefined ? '' : String(v);
  });
  defMethod(cssProto, 'setProperty', function (name, value, priority) {
    var lo = cssPropKey(name), el = wrapRef(this.__elId), snap = __btui_transition_begin(el);
    H('style_set', this.__elId, lo, value === null || value === undefined ? '' : String(value), String(priority).toLowerCase() === 'important' ? 'important' : '');
    if (lo.indexOf('-') >= 0) defineStyleNamedAccessor(this, lo);
    __btui_transition_end(el, snap);
    scheduleDomObservers();
  });
  defMethod(cssProto, 'removeProperty', function (name) {
    var old = this.getPropertyValue(name), el = wrapRef(this.__elId), snap = __btui_transition_begin(el);
    H('style_set', this.__elId, cssPropKey(name), '', '');
    __btui_transition_end(el, snap);
    scheduleDomObservers();
    return old;
  });
  defMethod(cssProto, 'item', function (i) { var n = H('style_names', this.__elId); return i >= 0 && i < n.length ? n[i] : ''; });
  defGet(cssProto, 'length', function () { return H('style_names', this.__elId).length; });
  defMethod(cssProto, 'toString', function () { return this.cssText; });
  var cssProps = ['color','backgroundColor','background','backgroundImage','backgroundRepeat','backgroundSize','backgroundPosition',
    'display','visibility','opacity','position','top','left','right','bottom','zIndex','float','clear','overflow','overflowX','overflowY',
    'width','height','minWidth','minHeight','maxWidth','maxHeight','margin','marginTop','marginRight','marginBottom','marginLeft',
    'padding','paddingTop','paddingRight','paddingBottom','paddingLeft','border','borderTop','borderRight','borderBottom','borderLeft',
    'borderColor','borderWidth','borderStyle','borderRadius','borderCollapse','borderSpacing','font','fontSize','fontFamily','fontWeight',
    'fontStyle','fontVariant','lineHeight','letterSpacing','wordSpacing','textAlign','textDecoration','textTransform','textIndent',
    'whiteSpace','verticalAlign','wordBreak','wordWrap','overflowWrap','cursor','content','listStyle','listStyleType','listStyleImage','flex','flexDirection',
    'flexWrap','flexGrow','flexShrink','flexBasis','justifyContent','alignItems','alignSelf','alignContent','gap','rowGap','columnGap',
    'gridTemplateColumns','gridTemplateRows','gridColumn','gridRow','order','transform','transition','boxShadow','boxSizing','outline',
    'clip','clipPath','direction','unicodeBidi','tableLayout','captionSide','emptyCells','quotes','counterReset','counterIncrement',
    'resize','userSelect','pointerEvents','fill','stroke','strokeWidth','aspectRatio','objectFit','objectPosition',
    'animation','animationName','animationDuration','animationTimingFunction','animationDelay','animationIterationCount',
    'animationDirection','animationFillMode','animationPlayState','animationComposition','animationTimeline','animationRange',
    'transition','transitionProperty','transitionDuration','transitionTimingFunction','transitionDelay','transitionBehavior',
    'filter','backdropFilter','mask','maskImage','maskMode','maskRepeat','maskPosition','maskSize','maskClip','maskOrigin',
    'maskComposite','objectViewBox','inset','insetBlock','insetInline','insetBlockStart','insetBlockEnd','insetInlineStart','insetInlineEnd',
    'borderTopLeftRadius','borderTopRightRadius','borderBottomLeftRadius','borderBottomRightRadius','boxShadow','textShadow',
    'outlineColor','outlineStyle','outlineWidth','outlineOffset','columnCount','columnWidth','columnGap','columnFill','columnSpan',
    'columnRule','columnRuleColor','columnRuleStyle','columnRuleWidth','grid','gridTemplate','gridTemplateAreas','gridAutoColumns',
    'gridAutoRows','gridAutoFlow','gridColumnStart','gridColumnEnd','gridRowStart','gridRowEnd','gridArea','placeItems','placeContent',
    'placeSelf','justifyItems','justifySelf','flexFlow','alignContent','alignSelf','order','rowGap','columnGap','gap',
    'textOverflow','textWrap','whiteSpaceCollapse','hyphens','tabSize','fontKerning','fontFeatureSettings','fontVariationSettings',
    'fontStretch','fontSynthesis','fontOpticalSizing','textDecorationLine','textDecorationColor','textDecorationStyle','textDecorationThickness','textDecorationSkipInk',
    'textUnderlineOffset','textEmphasis','textEmphasisColor','textEmphasisStyle','writingMode','textOrientation','unicodeBidi',
    'contain','contentVisibility','willChange','zoom','scrollBehavior','scrollMargin','scrollPadding','scrollSnapType',
    'scrollSnapAlign','overscrollBehavior','clipRule','transformOrigin','transformStyle','backfaceVisibility','perspective',
    'rotate','scale','translate','accentColor','appearance','caretColor','colorScheme','forcedColorAdjust','printColorAdjust',
    'touchAction','userSelect','pointerEvents','visibility','verticalAlign','tableLayout','borderCollapse','borderSpacing',
    'captionSide','emptyCells','listStyleImage','listStylePosition','counterReset','counterIncrement','counterSet','quotes',
    'float','cssFloat','WebkitTransform','webkitTransform','MozTransform','mozTransform','msTransform','OTransform',
    'WebkitTransition','webkitTransition','WebkitAnimation','webkitAnimation','all','marginInline','marginBlock',
    'marginInlineStart','marginInlineEnd','marginBlockStart','marginBlockEnd','paddingInline','paddingBlock',
    'paddingInlineStart','paddingInlineEnd','paddingBlockStart','paddingBlockEnd','insetInline','insetBlock',
    'insetInlineStart','insetInlineEnd','insetBlockStart','insetBlockEnd','borderInline','borderBlock',
    'borderInlineWidth','borderInlineStyle','borderInlineColor','borderBlockWidth','borderBlockStyle','borderBlockColor',
    'columns','scrollbarColor','scrollbarWidth','breakBefore','breakAfter','breakInside','isolation','mixBlendMode',
    'lineClamp','boxOrient','boxFlex','boxAlign','boxPack','userDrag','tapHighlightColor','textSizeAdjust',
    'imageRendering','overflowAnchor','textRendering','opacityFilter','gridAreaName'];
  (function () {
    for (var i = 0; i < cssProps.length; i++) {
      (function (prop) {
        var cssName = camelToCss(prop);
        defGetSet(cssProto, prop, function () { return this.getPropertyValue(cssName); },
          function (v) { this.setProperty(cssName, v === null || v === undefined ? '' : String(v), ''); });
      })(cssProps[i]);
    }
  })();

  // CSSOM sheet/rule objects. The source of truth for DOM sheets is the live
  // <style> text, so edits go through the same DOM mutation path as textContent.
  function CSSRule() {}
  function CSSStyleRule() {}
  function CSSImportRule() {}
  function CSSMediaRule() {}
  function CSSSupportsRule() {}
  function CSSLayerBlockRule() {}
  function CSSContainerRule() {}
  function CSSScopeRule() {}
  function CSSKeyframesRule() {}
  function CSSKeyframeRule() {}
  function CSSFontFaceRule() {}
  function CSSPageRule() {}
  function CSSPropertyRule() {}
  function CSSCounterStyleRule() {}
  function CSSNamespaceRule() {}
  function CSSViewTransitionRule() {}
  function CSSPositionTryRule() {}
  function CSSFontFeatureValuesRule() {}
  function CSSFontPaletteValuesRule() {}
  var ruleClasses = [CSSStyleRule, CSSImportRule, CSSMediaRule, CSSFontFaceRule, CSSPageRule,
    CSSKeyframesRule, CSSKeyframeRule, CSSNamespaceRule, CSSCounterStyleRule, CSSSupportsRule,
    CSSLayerBlockRule, CSSContainerRule, CSSScopeRule, CSSPropertyRule,
    CSSViewTransitionRule, CSSPositionTryRule, CSSFontFeatureValuesRule, CSSFontPaletteValuesRule];
  for (var rc = 0; rc < ruleClasses.length; rc++) {
    ruleClasses[rc].prototype = Object.create(CSSRule.prototype);
    ruleClasses[rc].prototype.constructor = ruleClasses[rc];
  }
  function CSSRuleList() {}
  defGet(CSSRuleList.prototype, 'length', function () { return 0; });
  CSSRuleList.prototype.item = function (i) { i = Number(i); return (i >= 0 && i < this.length && Math.floor(i) === i) ? this[i] : null; };
  function StyleSheetList() {}
  defGet(StyleSheetList.prototype, 'length', function () { return 0; });
  StyleSheetList.prototype.item = function (i) { i = Number(i); return (i >= 0 && i < this.length && Math.floor(i) === i) ? this[i] : null; };
  if (typeof Symbol !== 'undefined' && Symbol.iterator) {
    CSSRuleList.prototype[Symbol.iterator] = Array.prototype[Symbol.iterator];
    StyleSheetList.prototype[Symbol.iterator] = Array.prototype[Symbol.iterator];
  }
  function listMap(list, fn) { return Array.prototype.map.call(list, fn); }
  function rulePrototype(key) {
    return ({ style: CSSStyleRule, import: CSSImportRule, media: CSSMediaRule, supports: CSSSupportsRule,
      layer: CSSLayerBlockRule, container: CSSContainerRule, scope: CSSScopeRule, keyframes: CSSKeyframesRule,
      keyframe: CSSKeyframeRule, 'font-face': CSSFontFaceRule, page: CSSPageRule, property: CSSPropertyRule,
      'counter-style': CSSCounterStyleRule, namespace: CSSNamespaceRule,
      'view-transition': CSSViewTransitionRule, 'position-try': CSSPositionTryRule,
      'font-feature-values': CSSFontFeatureValuesRule, 'font-palette-values': CSSFontPaletteValuesRule })[key] || CSSRule;
  }
  var ruleTypes = { style: 1, charset: 2, import: 3, media: 4, 'font-face': 5, page: 6, keyframes: 7,
    keyframe: 8, namespace: 10, 'counter-style': 11, supports: 12, document: 13,
    'font-feature-values': 14, property: 0, layer: 0, container: 0, scope: 0,
    'view-transition': 0, 'position-try': 0, 'font-palette-values': 0 };
  function setRuleDescriptor(rule, cssName, value) {
    var parts = splitDecls(rule.__body), kept = [];
    for (var j = 0; j < parts.length; j++) {
      var ix = parts[j].indexOf(':');
      if (ix >= 0 && parts[j].slice(0, ix).trim().toLowerCase() !== cssName) kept.push(parts[j]);
    }
    if (value !== null && value !== undefined && String(value) !== '') kept.push(cssName + ': ' + String(value));
    rule.__body = kept.map(function (p) { return p + ';'; }).join(' ');
    if (rule.style) rule.style.__body = rule.__body;
    persistRule(rule);
  }
  function parseFeatureValueBlocks(body) {
    var out = Object.create(null), s = String(body || ''), i = 0;
    while (i < s.length) {
      var at = s.indexOf('@', i);
      if (at < 0) break;
      var open = s.indexOf('{', at);
      if (open < 0) break;
      var head = s.slice(at + 1, open).trim();
      var depth = 0, close = -1, quote = '';
      for (var k = open; k < s.length; k++) {
        var c = s.charAt(k);
        if (quote) { if (c === quote && s.charAt(k - 1) !== '\\') quote = ''; continue; }
        if (c === '"' || c === "'") { quote = c; continue; }
        if (c === '{') depth++;
        else if (c === '}' && --depth === 0) { close = k; break; }
      }
      if (close < 0) break;
      var parts = head.split(/\s+/), name = parts[0].toLowerCase(), blockBody = s.slice(open + 1, close);
      if (name) {
        var entries = Object.create(null), decls = splitDecls(blockBody);
        for (var d = 0; d < decls.length; d++) {
          var ix = decls[d].indexOf(':');
          if (ix < 0) continue;
          var key = decls[d].slice(0, ix).trim(), raw = decls[d].slice(ix + 1).trim();
          var nums = raw.split(/\s+/).map(function (x) { return parseInt(x, 10); }).filter(function (x) { return isFinite(x); });
          entries[key] = nums;
        }
        out[name] = entries;
      }
      i = close + 1;
    }
    return out;
  }
  function makeFeatureValuesMap(rule, blockName, syncFn) {
    var map = { __rule: rule, __block: blockName, __entries: Object.create(null) };
    map.__sync = function () {
      var all = parseFeatureValueBlocks(rule.__body);
      map.__entries = all[blockName] || Object.create(null);
    };
    map.get = function (k) { var v = this.__entries[String(k)]; return v ? v.slice() : undefined; };
    map.has = function (k) { return Object.prototype.hasOwnProperty.call(this.__entries, String(k)); };
    map.set = function (k, values) {
      syncFn();
      var key = String(k), vals = Array.isArray(values) ? values.map(function (x) { return Number(x) >>> 0; }) : [Number(values) >>> 0];
      this.__entries[key] = vals;
      this.__commit();
      return this;
    };
    map.delete = function (k) { syncFn(); var had = this.has(k); delete this.__entries[String(k)]; if (had) this.__commit(); return had; };
    map.clear = function () { syncFn(); this.__entries = Object.create(null); this.__commit(); };
    map.__commit = function () {
      var all = parseFeatureValueBlocks(rule.__body);
      var inner = [];
      var names = Object.keys(all);
      for (var i = 0; i < names.length; i++) {
        var bn = names[i], entries = all[bn];
        if (bn === this.__block) entries = this.__entries;
        var decls = [], ks = Object.keys(entries);
        for (var j = 0; j < ks.length; j++) decls.push(ks[j] + ': ' + entries[ks[j]].join(' ') + ';');
        inner.push('@' + bn + ' { ' + decls.join(' ') + ' }');
      }
      if (names.indexOf(this.__block) < 0) {
        var decls2 = [], ks2 = Object.keys(this.__entries);
        for (var j2 = 0; j2 < ks2.length; j2++) decls2.push(ks2[j2] + ': ' + this.__entries[ks2[j2]].join(' ') + ';');
        inner.push('@' + this.__block + ' { ' + decls2.join(' ') + ' }');
      }
      rule.__body = inner.join('\n');
      persistRule(rule);
    };
    Object.defineProperty(map, 'size', { configurable: true, enumerable: true, get: function () { return Object.keys(this.__entries).length; } });
    map.keys = function () { return Object.keys(this.__entries); };
    map.values = function () { var s = this; return this.keys().map(function (k) { return s.get(k); }); };
    map.entries = function () { var s = this; return this.keys().map(function (k) { return [k, s.get(k)]; }); };
    map.forEach = function (fn, thisArg) { var e = this.entries(); for (var i = 0; i < e.length; i++) fn.call(thisArg, e[i][1], e[i][0], this); };
    if (typeof Symbol !== 'undefined' && Symbol.iterator) map[Symbol.iterator] = map.entries;
    return map;
  }
  function makeMediaList(text, onSet, getText) {
    var fallback = String(text || '').trim();
    var list = {
      item: function (i) {
        var parts = this.__text ? this.__text.split(',') : [];
        i = Number(i);
        return (i >= 0 && i < parts.length && Math.floor(i) === i) ? parts[i].trim() : null;
      }
    };
    Object.defineProperty(list, '__text', { configurable: true, enumerable: false,
      get: function () { return getText ? String(getText() || '').trim() : fallback; },
      set: function (v) { fallback = String(v || '').trim(); } });
    Object.defineProperty(list, 'mediaText', { configurable: true, enumerable: true,
      get: function () { return this.__text; },
      set: function (v) { var s = String(v).trim(); this.__text = s; if (onSet) onSet(s); } });
    Object.defineProperty(list, 'length', { configurable: true, enumerable: true,
      get: function () { return this.__text ? this.__text.split(',').length : 0; } });
    return list;
  }
  function splitDecls(body) {
    var out = [], s = String(body || ''), cur = '', quote = '', depth = 0;
    for (var i = 0; i < s.length; i++) {
      var c = s.charAt(i);
      if (quote) {
        cur += c;
        if (c === quote && s.charAt(i - 1) !== '\\') quote = '';
        continue;
      }
      if (c === '"' || c === "'") { quote = c; cur += c; continue; }
      if (c === '(') depth++;
      else if (c === ')' && depth) depth--;
      if (c === ';' && !depth) { if (cur.trim()) out.push(cur.trim()); cur = ''; continue; }
      cur += c;
    }
    if (cur.trim()) out.push(cur.trim());
    return out;
  }
  function parseDecls(body) {
    var map = Object.create(null), parts = splitDecls(body);
    for (var i = 0; i < parts.length; i++) {
      var ix = parts[i].indexOf(':');
      if (ix >= 0) map[parts[i].slice(0, ix).trim().toLowerCase()] = parts[i].slice(ix + 1).trim();
    }
    return map;
  }
  function stripQuotes(v) {
    v = String(v || '').trim();
    if (v.length >= 2 && ((v.charAt(0) === '"' && v.charAt(v.length - 1) === '"') ||
        (v.charAt(0) === "'" && v.charAt(v.length - 1) === "'"))) return v.slice(1, -1);
    return v;
  }
  var sheetMirrors = new Map();  // adopted CSSStyleSheet -> internal <style> element
  var importSheetMirrors = new Map();  // imported CSSStyleSheet -> internal <style> element
  function sheetText(sheet) {
    if (sheet.__owner) {
      var tag = sheet.__owner.localName;
      if (tag === 'link') {
        if (sheet.__linkText !== undefined) return sheet.__linkText;
        return H('link_css', sheet.__owner.__id) || '';
      }
      return sheet.__owner.textContent;
    }
    return sheet.__text;
  }
  function syncSheetMirror(sheet) {
    var m = sheetMirrors.get(sheet);
    if (!m) return;
    if (String(m.textContent || '') !== String(sheet.__text || '')) m.textContent = sheet.__text || '';
    if (sheet.__disabled) { if (!m.hasAttribute('disabled')) m.setAttribute('disabled', ''); }
    else if (m.hasAttribute('disabled')) m.removeAttribute('disabled');
    var media = sheet.__media || '';
    if (media) { if (m.getAttribute('media') !== media) m.setAttribute('media', media); }
    else if (m.hasAttribute('media')) m.removeAttribute('media');
  }
  function writeSheet(sheet, text) {
    text = String(text);
    if (sheet.__owner) {
      var tag = sheet.__owner.localName;
      if (tag === 'link') {
        sheet.__linkText = text;
        H('link_css_set', sheet.__owner.__id, text);
      } else {
        sheet.__owner.textContent = text;
      }
    } else {
      sheet.__text = text;
      syncSheetMirror(sheet);
      syncImportMirror(sheet);
    }
    pruneImportMirrors(sheet);
    if (typeof scanFontFaces === 'function') scanFontFaces();
  }
  function syncImportMirror(sheet) {
    var m = importSheetMirrors.get(sheet);
    if (!m) return;
    var text = String(sheet.__text || '');
    if (String(m.textContent || '') !== text) m.textContent = text;
  }
  function pruneImportMirrors(owner) {
    var remove = [];
    importSheetMirrors.forEach(function (m, sh) {
      if (sh.__ownerSheet !== owner) return;
      var src = sheetText(owner), href = String(sh.__importHref || '');
      if (href && src.indexOf(href) < 0) remove.push(sh);
    });
    for (var i = 0; i < remove.length; i++) {
      var m = importSheetMirrors.get(remove[i]);
      if (m && m.parentNode) m.parentNode.removeChild(m);
      importSheetMirrors.delete(remove[i]);
      if (remove[i].__ownerSheet && remove[i].__ownerSheet.__importCache) {
        remove[i].__ownerSheet.__importCache.delete(String(remove[i].__importHref || ''));
      }
    }
  }
  function resolveCssImportUrl(rule) {
    var href = String(rule.href || '');
    if (!href) return '';
    var owner = rule.parentStyleSheet;
    var base = owner && owner.__baseURL ? String(owner.__baseURL) : '';
    if (base && !/^[a-zA-Z][a-zA-Z0-9+.-]*:/.test(href) && !/^\//.test(href)) {
      if (base.charAt(base.length - 1) !== '/') base = base.slice(0, base.lastIndexOf('/') + 1);
      href = base + href;
    }
    try { var r = H('resolve_url', href); if (r) return String(r); } catch (e) {}
    return href;
  }
  function ensureImportSheet(rule) {
    if (rule.__styleSheetOverride !== undefined) return rule.__styleSheetOverride;
    if (rule.__styleSheetObj !== undefined) return rule.__styleSheetObj;
    var owner = rule.parentStyleSheet;
    var cacheKey = String(rule.href || '');
    if (owner) {
      if (!owner.__importCache) owner.__importCache = new Map();
      if (owner.__importCache.has(cacheKey)) {
        rule.__styleSheetObj = owner.__importCache.get(cacheKey);
        return rule.__styleSheetObj;
      }
    }
    var abs = resolveCssImportUrl(rule);
    if (!abs) { rule.__styleSheetObj = null; return null; }
    var imported = new CSSStyleSheet({ baseURL: abs });
    imported.__importHref = cacheKey;
    imported.__ownerSheet = owner || null;
    rule.__styleSheetObj = imported;
    if (owner) owner.__importCache.set(cacheKey, imported);
    var text = '';
    var res = tryHost('fetch_sync', abs, 'GET', [], null, 'same-origin', 'same-origin', 'follow');
    if (res && !res.error && Number(res.status) >= 200 && Number(res.status) < 300) {
      text = res.body === null || res.body === undefined ? '' : String(res.body);
    } else {
      imported.__loadFailed = true;
    }
    writeSheet(imported, text);
    if (!importSheetMirrors.has(imported)) {
      var m = document.createElement('style');
      m.setAttribute('data-btui-internal', '');
      m.setAttribute('data-btui-import', abs);
      try { (document.head || document.documentElement).appendChild(m); } catch (e) {}
      importSheetMirrors.set(imported, m);
    }
    syncImportMirror(imported);
    return imported;
  }
  function ruleText(rule) {
    if (rule.type === 1) return rule.selectorText + ' {' + rule.style.cssText + '}';
    if (rule.type === 8) return rule.keyText + ' {' + rule.style.cssText + '}';
    if (rule.style) return rule.__head + ' {' + rule.style.cssText + '}';
    if (rule.cssRules) return rule.__head + ' {' + listMap(rule.cssRules, function (r) { return ruleText(r); }).join('\n') + '}';
    return rule.__head + (rule.__body ? ' {' + rule.__body + '}' : ';');
  }
  function persistRule(rule) {
    var changed = rule;
    while (changed.parentRule) {
      var parent = changed.parentRule;
      parent.__body = listMap(parent.cssRules, function (r) { return ruleText(r); }).join('\n');
      changed = parent;
    }
    var sheet = changed.parentStyleSheet;
    if (!sheet) return;
    var source = sheetText(sheet), oldText = changed.__persistText || changed.__rawText || changed.__originalCssText;
    var nextText = ruleText(changed), at = oldText ? source.indexOf(oldText) : -1, end = at >= 0 ? at + oldText.length : -1;
    if (at < 0) {
      var head = changed.__sourceHead || changed.__head;
      at = source.indexOf(head);
      var open = at < 0 ? -1 : source.indexOf('{', at), depth = 0, quote = '', esc = false;
      if (open >= 0) for (var scan = open; scan < source.length; scan++) {
        var ch = source.charAt(scan);
        if (quote) { if (ch === quote && !esc) quote = ''; esc = ch === '\\' && !esc; continue; }
        if (ch === '"' || ch === "'") quote = ch;
        else if (ch === '{') depth++;
        else if (ch === '}' && --depth === 0) { end = scan + 1; break; }
      }
    }
    if (at >= 0 && end > at) source = source.slice(0, at) + nextText + source.slice(end);
    else source += (source ? '\n' : '') + nextText;
    changed.__persistText = nextText;
    writeSheet(sheet, source);
  }
  var ruleStyleProto = null;
  function makeRuleStyle(rule, body) {
    if (!ruleStyleProto) {
      ruleStyleProto = Object.create(cssProto);
      Object.defineProperty(ruleStyleProto, 'cssText', { enumerable: true, configurable: true,
        get: function () { return this.__body; }, set: function (v) { this.__body = String(v); persistRule(this.__rule); } });
      ruleStyleProto.getPropertyValue = function (name) { var target = String(name).toLowerCase(), value = ''; this.__body.split(';').forEach(function (part) { var ix = part.indexOf(':'); if (ix >= 0 && part.slice(0, ix).trim().toLowerCase() === target) value = part.slice(ix + 1).replace(/\s*!important\s*$/i, '').trim(); }); return value; };
      ruleStyleProto.getPropertyPriority = function (name) { var target = String(name).toLowerCase(), priority = ''; this.__body.split(';').forEach(function (part) { var ix = part.indexOf(':'); if (ix >= 0 && part.slice(0, ix).trim().toLowerCase() === target && /!important\s*$/i.test(part)) priority = 'important'; }); return priority; };
      ruleStyleProto.setProperty = function (name, value, priority) {
        name = String(name).toLowerCase(); var keep = [];
        this.__body.split(';').forEach(function (part) { var ix = part.indexOf(':'); if (ix < 0) return; if (part.slice(0, ix).trim().toLowerCase() !== name) keep.push(part.trim()); });
        if (value !== null && value !== undefined && String(value) !== '') keep.push(name + ': ' + String(value) + (String(priority).toLowerCase() === 'important' ? ' !important' : ''));
        this.__body = keep.join('; '); if (this.__body) this.__body += ';'; persistRule(this.__rule);
      };
      ruleStyleProto.removeProperty = function (name) { var old = this.getPropertyValue(name); this.setProperty(name, ''); return old; };
      ruleStyleProto.item = function (i) { var a = this.__body.split(';'), names = []; for (var j = 0; j < a.length; j++) { var ix = a[j].indexOf(':'); if (ix >= 0) names.push(a[j].slice(0, ix).trim()); } return names[i] || ''; };
      Object.defineProperty(ruleStyleProto, 'length', { get: function () { var n = 0; for (var i = 0; this.item(i); i++) n++; return n; } });
      for (var ci = 0; ci < cssProps.length; ci++) (function (prop) { var cssName = camelToCss(prop); Object.defineProperty(ruleStyleProto, prop, { configurable: true, get: function () { return this.getPropertyValue(cssName); }, set: function (v) { this.setProperty(cssName, v); } }); })(cssProps[ci]);
      var fontDescProps = ['src', 'unicodeRange', 'fontDisplay', 'sizeAdjust', 'ascentOverride', 'descentOverride', 'lineGapOverride'];
      for (var fi = 0; fi < fontDescProps.length; fi++) (function (prop) { var cssName = camelToCss(prop); Object.defineProperty(ruleStyleProto, prop, { configurable: true, get: function () { return this.getPropertyValue(cssName); }, set: function (v) { this.setProperty(cssName, v); } }); })(fontDescProps[fi]);
    }
    var style = Object.create(ruleStyleProto);
    style.__rule = rule;
    style.__body = body || '';
    /*
    */
    return style;
  }
  function parseRuleList(text, parent, sheet) {
    var out = [], s = String(text || ''), i = 0;
    var inKeyframes = !!(parent && parent.type === 7);
    while (i < s.length) {
      while (i < s.length) {
        if (/[\s;]/.test(s.charAt(i))) { i++; continue; }
        if (s.charAt(i) === '/' && s.charAt(i + 1) === '*') {
          var ce = s.indexOf('*/', i + 2);
          i = ce < 0 ? s.length : ce + 2;
          continue;
        }
        break;
      }
      if (i >= s.length) break;
      var start = i, depth = 0, quote = '', open = -1, close = -1;
      for (; i < s.length; i++) {
        var c = s.charAt(i);
        if (quote) { if (c === quote && s.charAt(i - 1) !== '\\') quote = ''; continue; }
        if (c === '"' || c === "'") { quote = c; continue; }
        if (c === '{') { if (!depth) open = i; depth++; }
        else if (c === '}' && depth && !--depth) { close = i; i++; break; }
        else if (c === ';' && !depth) { close = i; i++; break; }
      }
      if (open < 0 && close < 0) break;
      var head = s.slice(start, open < 0 ? close : open).replace(/;\s*$/, '').trim();
      var body = close < 0 || open < 0 ? '' : s.slice(open + 1, close);
      var r = { parentRule: parent || null, parentStyleSheet: sheet, __head: head, __body: body.trim(),
        __rawText: s.slice(start, close >= 0 ? close + 1 : i) };
      Object.defineProperty(r, 'cssText', { configurable: true, enumerable: true, get: function () { return ruleText(this); }, set: function (v) {
        var src = String(v).trim(), op = src.indexOf('{'), cl = src.lastIndexOf('}');
        if (op >= 0 && cl > op) {
          this.__head = src.slice(0, op).trim();
          this.__body = src.slice(op + 1, cl).trim();
          if (this.style) this.style.__body = this.__body;
          if (this.cssRules) this.cssRules = parseRuleList(this.__body, this, this.parentStyleSheet);
          if (this.__syncDecls) this.__syncDecls();
        } else {
          this.__head = src.replace(/;\s*$/, '').trim();
          this.__body = '';
        }
        persistRule(this);
      }});
      if (inKeyframes) {
        Object.setPrototypeOf(r, CSSKeyframeRule.prototype);
        r.type = 8;
        Object.defineProperty(r, 'keyText', { configurable: true, enumerable: true,
          get: function () { return this.__head; },
          set: function (v) { this.__head = String(v).trim(); persistRule(this); } });
        r.style = makeRuleStyle(r, body.trim());
      } else if (head.charAt(0) === '@') {
        var at = /^@([\w-]+)\s*(.*)$/.exec(head), key = at ? at[1].toLowerCase() : '', rest = at ? at[2].trim() : '';
        Object.setPrototypeOf(r, rulePrototype(key).prototype);
        r.type = ruleTypes[key] || 0;
        if (key === 'import') {
          var im = /^(?:url\(\s*(?:(["'])(.*?)\1|([^)]*?))\s*\)|(["'])(.*?)\4)\s*(.*)$/.exec(rest);
          r.href = im ? (im[2] !== undefined ? im[2] : (im[3] !== undefined ? im[3].trim() : (im[5] || ''))) : rest.split(/\s/)[0];
          r.media = makeMediaList(im ? (im[6] || '') : rest.slice(r.href.length));
          try { delete r.styleSheet; } catch (e) {}
          Object.defineProperty(r, 'styleSheet', {
            configurable: true, enumerable: true,
            get: function () { return ensureImportSheet(this); },
            set: function (v) { this.__styleSheetOverride = v; this.__styleSheetObj = v; }
          });
        } else if (key === 'namespace') {
          var ns = /^(?:([a-zA-Z_][\w-]*)\s+)?(?:url\(\s*(?:(["'])(.*?)\2|([^)]*?))\s*\)|(["'])(.*?)\5)$/.exec(rest);
          r.prefix = (ns && ns[1]) || '';
          r.namespaceURI = ns ? (ns[3] !== undefined ? ns[3] : (ns[4] !== undefined ? ns[4].trim() : (ns[6] || ''))) : '';
        } else if (key === 'layer') {
          r.name = rest;
        } else if (key === 'container') {
          var cm = /^(?!not\b)([a-zA-Z_][\w-]*)\s+(.+)$/.exec(rest);
          r.containerName = cm ? cm[1] : '';
          r.containerQuery = cm ? cm[2].trim() : rest;
          r.conditionText = rest;
        } else if (key === 'scope') {
          var sm = /^(?:\(([^)]*)\))?\s*(?:to\s*\(([^)]*)\))?$/.exec(rest);
          r.start = sm && sm[1] !== undefined ? sm[1].trim() : null;
          r.end = sm && sm[2] !== undefined ? sm[2].trim() : null;
        } else if (key === 'page') {
          Object.defineProperty(r, 'selectorText', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@page\s*/i, '').trim(); },
            set: function (v) { var sel = String(v).trim(); this.__head = sel ? '@page ' + sel : '@page'; persistRule(this); } });
        } else if (key === 'counter-style') {
          Object.defineProperty(r, 'name', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@counter-style\s*/i, '').trim(); },
            set: function (v) { this.__head = '@counter-style ' + String(v).trim(); persistRule(this); } });
          var csProps = [['system','system'],['symbols','symbols'],['additiveSymbols','additive-symbols'],
            ['negative','negative'],['prefix','prefix'],['suffix','suffix'],['range','range'],
            ['pad','pad'],['speakAs','speak-as'],['fallback','fallback']];
          for (var csi = 0; csi < csProps.length; csi++) (function (jsName, cssName) {
            Object.defineProperty(r, jsName, { configurable: true, enumerable: true,
              get: function () { return parseDecls(this.__body)[cssName] || ''; },
              set: function (v) {
                var parts = splitDecls(this.__body), kept = [];
                for (var j = 0; j < parts.length; j++) {
                  var ix = parts[j].indexOf(':');
                  if (ix >= 0 && parts[j].slice(0, ix).trim().toLowerCase() !== cssName) kept.push(parts[j]);
                }
                if (v !== null && v !== undefined && String(v) !== '') kept.push(cssName + ': ' + String(v));
                this.__body = kept.map(function (p) { return p + ';'; }).join(' ');
                persistRule(this);
              } });
          })(csProps[csi][0], csProps[csi][1]);
        } else if (key === 'property') {
          r.name = rest;
          r.__syncDecls = function () {
            var d = parseDecls(this.__body);
            this.syntax = d['syntax'] !== undefined ? stripQuotes(d['syntax']) : '*';
            this.inherits = (d['inherits'] || '').toLowerCase() === 'true';
            this.initialValue = d['initial-value'] !== undefined ? d['initial-value'] : null;
          };
          r.__syncDecls();
        } else if (key === 'view-transition') {
          Object.defineProperty(r, 'navigation', { configurable: true, enumerable: true,
            get: function () { return (parseDecls(this.__body)['navigation'] || 'none').trim(); },
            set: function (v) { setRuleDescriptor(this, 'navigation', v); } });
          Object.defineProperty(r, 'types', { configurable: true, enumerable: true,
            get: function () { var t = (parseDecls(this.__body)['types'] || '').trim(); var arr = t ? t.split(/\s+/) : []; return Object.freeze(arr); } });
        } else if (key === 'position-try') {
          r.name = rest;
          Object.defineProperty(r, 'name', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@position-try\s*/i, '').trim(); },
            set: function (v) { var n = String(v).trim(); this.__head = n ? '@position-try ' + n : '@position-try'; persistRule(this); } });
          r.style = makeRuleStyle(r, body.trim());
        } else if (key === 'font-palette-values') {
          r.style = makeRuleStyle(r, body.trim());
          r.name = rest;
          Object.defineProperty(r, 'name', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@font-palette-values\s*/i, '').trim(); },
            set: function (v) { var n = String(v).trim(); this.__head = n ? '@font-palette-values ' + n : '@font-palette-values'; persistRule(this); } });
          Object.defineProperty(r, 'fontFamily', { configurable: true, enumerable: true,
            get: function () { return parseDecls(this.__body)['font-family'] || ''; },
            set: function (v) { setRuleDescriptor(this, 'font-family', v); } });
          Object.defineProperty(r, 'basePalette', { configurable: true, enumerable: true,
            get: function () { return parseDecls(this.__body)['base-palette'] || ''; },
            set: function (v) { setRuleDescriptor(this, 'base-palette', v); } });
          Object.defineProperty(r, 'overrideColors', { configurable: true, enumerable: true,
            get: function () { return parseDecls(this.__body)['override-colors'] || ''; },
            set: function (v) { setRuleDescriptor(this, 'override-colors', v); } });
        } else if (key === 'font-feature-values') {
          Object.defineProperty(r, 'fontFamily', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@font-feature-values\s*/i, '').trim(); },
            set: function (v) { this.__head = '@font-feature-values ' + String(v).trim(); persistRule(this); } });
          r.__featureBlocks = {};
          var syncFeatureBlocks = function () { r.__featureBlocks = parseFeatureValueBlocks(r.__body); };
          syncFeatureBlocks();
          var mapNames = [['annotation', 'annotation'], ['ornaments', 'ornaments'], ['stylistic', 'stylistic'],
            ['swash', 'swash'], ['characterVariant', 'character-variant'], ['styleset', 'styleset']];
          for (var fmi = 0; fmi < mapNames.length; fmi++) (function (jsName, blockName) {
            var map = makeFeatureValuesMap(r, blockName, syncFeatureBlocks);
            Object.defineProperty(r, jsName, { configurable: true, enumerable: true,
              get: function () { syncFeatureBlocks(); map.__sync(); return map; } });
          })(mapNames[fmi][0], mapNames[fmi][1]);
        } else if (key === 'media') {
          r.conditionText = rest;
          r.media = makeMediaList(rest, function (v) {
            r.__head = v ? '@media ' + v : '@media';
            r.conditionText = v;
            persistRule(r);
          });
        } else if (key === 'supports') {
          r.conditionText = rest;
        } else if (key === 'keyframes') {
          Object.defineProperty(r, 'name', { configurable: true, enumerable: true,
            get: function () { return this.__head.replace(/^@keyframes\s*/i, '').trim(); },
            set: function (v) { this.__head = '@keyframes ' + String(v).trim(); persistRule(this); } });
        }
        if (key === 'keyframes') {
          r.cssRules = parseRuleList(body, r, sheet);
          r.appendRule = function (rule) {
            var added = parseRuleList(String(rule), this, this.parentStyleSheet)[0];
            if (!added) return;
            Array.prototype.push.call(this.cssRules, added);
            this.__body = listMap(this.cssRules, ruleText).join('\n');
            persistRule(this);
          };
          r.deleteRule = function (keyText) {
            var target = String(keyText).trim();
            for (var j = this.cssRules.length - 1; j >= 0; j--) {
              if (this.cssRules[j].keyText === target) { Array.prototype.splice.call(this.cssRules, j, 1); break; }
            }
            this.__body = listMap(this.cssRules, ruleText).join('\n');
            persistRule(this);
          };
          r.findRule = function (keyText) {
            var target = String(keyText).trim();
            for (var j = this.cssRules.length - 1; j >= 0; j--) {
              if (this.cssRules[j].keyText === target) return this.cssRules[j];
            }
            return null;
          };
        } else if (key === 'media' || key === 'supports' || key === 'layer' || key === 'container' || key === 'scope') {
          r.cssRules = parseRuleList(body, r, sheet);
          r.insertRule = function (x, n) {
            n = n === undefined ? this.cssRules.length : Number(n);
            var added = parseRuleList(x, this, this.parentStyleSheet)[0];
            if (!added || n < 0 || n > this.cssRules.length) throw new Error('IndexSizeError');
            Array.prototype.splice.call(this.cssRules, n, 0, added);
            this.__body = listMap(this.cssRules, ruleText).join('\n');
            persistRule(this);
            return n;
          };
          r.deleteRule = function (n) {
            n = Number(n);
            if (n < 0 || n >= this.cssRules.length) throw new Error('IndexSizeError');
            Array.prototype.splice.call(this.cssRules, n, 1);
            this.__body = listMap(this.cssRules, ruleText).join('\n');
            persistRule(this);
          };
        }
        if (key === 'font-face') {
          r.style = makeRuleStyle(r, body.trim());
          var ffaceProps = [['fontFamily', 'font-family'], ['src', 'src'], ['fontWeight', 'font-weight'], ['fontStyle', 'font-style'],
            ['fontStretch', 'font-stretch'], ['unicodeRange', 'unicode-range'], ['fontDisplay', 'font-display'],
            ['sizeAdjust', 'size-adjust'], ['ascentOverride', 'ascent-override'], ['descentOverride', 'descent-override'],
            ['lineGapOverride', 'line-gap-override']];
          for (var ffi = 0; ffi < ffaceProps.length; ffi++) (function (jsName, cssName) {
            Object.defineProperty(r, jsName, { configurable: true, enumerable: true,
              get: function () { return this.style.getPropertyValue(cssName); },
              set: function (v) { setRuleDescriptor(this, cssName, v); } });
          })(ffaceProps[ffi][0], ffaceProps[ffi][1]);
          Object.defineProperty(r, 'family', { configurable: true, enumerable: true,
            get: function () { return this.style.getPropertyValue('font-family'); },
            set: function (v) { setRuleDescriptor(this, 'font-family', v); } });
        } else if (key === 'page') r.style = makeRuleStyle(r, body.trim());
      } else {
        Object.setPrototypeOf(r, CSSStyleRule.prototype);
        r.type = 1;
        r.__sourceHead = head;
        Object.defineProperty(r, 'selectorText', { configurable: true, enumerable: true, get: function () { return this.__head; }, set: function (v) { this.__head = String(v); persistRule(this); } });
        r.style = makeRuleStyle(r, body.trim());
      }
      r.__originalCssText = ruleText(r);
      out.push(r);
    }
    Object.setPrototypeOf(out, CSSRuleList.prototype);
    return out;
  }
  function CSSStyleSheet(options, internalOwner) {
    if (internalOwner) {
      this.__owner = internalOwner;
      this.__constructed = false;
      this.__text = '';
      return;
    }
    if (!(this instanceof CSSStyleSheet)) throw new TypeError("Failed to construct 'CSSStyleSheet'");
    if (options === undefined || options === null) options = {};
    if (typeof options !== 'object' && typeof options !== 'function') throw new TypeError('CSSStyleSheet options must be an object');
    this.__owner = null;
    this.__constructed = true;
    this.__text = '';
    this.__media = options.media !== undefined ? String(options.media) : '';
    this.__baseURL = options.baseURL !== undefined ? String(options.baseURL) : '';
    this.__disabled = !!options.disabled;
    this.__linkText = undefined;
  }
  var sheetProto = CSSStyleSheet.prototype;
  defGet(sheetProto, 'ownerNode', function () { return this.__owner || null; });
  defGet(sheetProto, 'href', function () { return this.__owner && this.__owner.localName === 'link' ? (this.__owner.href || null) : null; });
  defGetSet(sheetProto, 'disabled', function () {
    if (this.__owner) return this.__owner.hasAttribute('disabled');
    return !!this.__disabled;
  }, function (v) {
    if (this.__owner) {
      if (v) this.__owner.setAttribute('disabled', '');
      else this.__owner.removeAttribute('disabled');
    } else {
      this.__disabled = !!v;
      syncSheetMirror(this);
    }
  });
  defGet(sheetProto, 'media', function () {
    if (this.__mediaList) return this.__mediaList;
    var self = this;
    var initial = this.__owner ? (this.__owner.getAttribute('media') || '') : (this.__media || '');
    this.__mediaList = makeMediaList(initial, function (v) {
      if (self.__owner) self.__owner.setAttribute('media', v);
      else { self.__media = v; syncSheetMirror(self); }
    }, function () {
      return self.__owner ? (self.__owner.getAttribute('media') || '') : (self.__media || '');
    });
    return this.__mediaList;
  });
  defGet(sheetProto, 'title', function () { return this.__owner ? (this.__owner.getAttribute('title') || '') : ''; });
  defGet(sheetProto, 'cssRules', function () { return parseRuleList(sheetText(this), null, this); });
  defGet(sheetProto, 'rules', function () { return this.cssRules; });
  defMethod(sheetProto, 'insertRule', function (rule, index) {
    var text = sheetText(this);
    var rules = parseRuleList(text, null, this), n = index === undefined ? rules.length : Number(index);
    if (!isFinite(n) || n < 0 || n > rules.length || Math.floor(n) !== n) throw domError('IndexSizeError', 'Index out of range');
    var parsed = parseRuleList(String(rule), null, this);
    if (!parsed.length) throw domError('SyntaxError', 'Invalid CSS rule');
    Array.prototype.splice.call(rules, n, 0, parsed[0]);
    var next = listMap(rules, function (r) { return r.cssText; }).join('\n');
    writeSheet(this, next);
    return n;
  });
  defMethod(sheetProto, 'deleteRule', function (index) {
    var rules = parseRuleList(sheetText(this), null, this), n = Number(index);
    if (!isFinite(n) || n < 0 || n >= rules.length || Math.floor(n) !== n) throw domError('IndexSizeError', 'Index out of range');
    Array.prototype.splice.call(rules, n, 1);
    writeSheet(this, listMap(rules, function (r) { return r.cssText; }).join('\n'));
  });
  defMethod(sheetProto, 'replaceSync', function (text) { writeSheet(this, String(text)); return this; });
  defMethod(sheetProto, 'replace', function (text) { writeSheet(this, String(text)); return Promise.resolve(this); });
  function syncAdoptedMirrors(doc) {
    var want = doc.__adoptedSheets || [];
    var remove = [];
    sheetMirrors.forEach(function (m, sh) { if (want.indexOf(sh) < 0) remove.push(sh); });
    for (var r = 0; r < remove.length; r++) {
      var old = sheetMirrors.get(remove[r]);
      if (old && old.parentNode) old.parentNode.removeChild(old);
      sheetMirrors.delete(remove[r]);
      remove[r].__mirror = null;
      remove[r].__adopted = false;
    }
    var docEl = doc.documentElement;
    for (var i = 0; i < want.length; i++) {
      var sheet = want[i];
      var m = sheetMirrors.get(sheet);
      if (!m) {
        m = doc.createElement('style');
        m.setAttribute('data-btui-internal', '');
        sheetMirrors.set(sheet, m);
        sheet.__mirror = m;
      }
      sheet.__adopted = true;
      syncSheetMirror(sheet);
      if (docEl) docEl.appendChild(m);
    }
  }
  function collectSheets() {
    var out = [], nodes = [];
    try { nodes = document.querySelectorAll('style, link'); } catch (e) { nodes = []; }
    for (var i = 0; i < nodes.length; i++) {
      var n = nodes[i];
      if (!n || (n.hasAttribute && n.hasAttribute('data-btui-internal'))) continue;
      var tag = n.localName;
      if (tag === 'style' || (tag === 'link' && String(n.getAttribute('rel') || '').toLowerCase().split(/\s+/).indexOf('stylesheet') >= 0)) {
        var sh = n.__sheetObj;
        if (!sh) { sh = new CSSStyleSheet(null, n); Object.defineProperty(n, '__sheetObj', { value: sh, configurable: true }); }
        out.push(sh);
      }
    }
    Object.setPrototypeOf(out, StyleSheetList.prototype); return out;
  }

  // ------------------------------------------------------------------ Element
  function Element() {}
  Element.prototype = Object.create(Node.prototype);
  Element.prototype.constructor = Element;
  var ElementProto = Element.prototype;
  function HTMLElement() {}
  HTMLElement.prototype = Object.create(Element.prototype);
  HTMLElement.prototype.constructor = HTMLElement;
  var HTMLElementProto = HTMLElement.prototype;

  defGet(ElementProto, 'tagName', function () { return H('node_name', this.__id); });
  defGet(ElementProto, 'localName', function () { return H('local_name', this.__id); });
  defGet(ElementProto, 'namespaceURI', function () { return H('namespace', this.__id); });
  defGet(ElementProto, 'attributes', function () {
    var self = this;
    var names = H('attr_names', self.__id);
    var out = [];
    for (var i = 0; i < names.length; i++) out.push({ name: names[i], value: self.getAttribute(names[i]) });
    out.item = function (i) { return i >= 0 && i < this.length ? this[i] : null; };
    out.getNamedItem = function (n) { for (var j = 0; j < this.length; j++) if (this[j].name === String(n)) return this[j]; return null; };
    return out;
  });
  defMethod(ElementProto, 'getAttribute', function (name) {
    var v = H('get_attr', this.__id, String(name).toLowerCase());
    return v === null || v === undefined ? null : String(v);
  });
  defMethod(ElementProto, 'hasAttribute', function (name) {
    return H('get_attr', this.__id, String(name).toLowerCase()) !== null;
  });
  defMethod(ElementProto, 'getAttributeNames', function () {
    var n = H('attr_names', this.__id);
    var out = [];
    for (var i = 0; i < n.length; i++) out.push(String(n[i]));
    return out;
  });
  defMethod(ElementProto, 'setAttribute', function (name, value) {
    var lo = String(name).toLowerCase(), snap = (lo === 'class' || lo === 'style') ? __btui_transition_begin(this) : null;
    H('set_attr', this.__id, lo, String(value));
    if (lo === 'style' && this.__styleObj) defineExistingStyleAccessors(this.__styleObj, this.__id);
    if (snap) __btui_transition_end(this, snap);
    if (lo === 'class' || lo === 'style') scheduleDomObservers();
  });
  defMethod(ElementProto, 'removeAttribute', function (name) {
    var lo = String(name).toLowerCase(), snap = (lo === 'class' || lo === 'style') ? __btui_transition_begin(this) : null;
    H('remove_attr', this.__id, lo);
    if (snap) __btui_transition_end(this, snap);
    if (lo === 'class' || lo === 'style') scheduleDomObservers();
  });
  defMethod(ElementProto, 'toggleAttribute', function (name, force) {
    name = String(name).toLowerCase();
    var has = this.hasAttribute(name);
    if (force === undefined) force = !has;
    if (force && !has) { this.setAttribute(name, ''); return true; }
    if (!force && has) { this.removeAttribute(name); return false; }
    return !!force;
  });
  defMethod(ElementProto, 'matches', function (sel) { return H('matches', this.__id, String(sel)); });
  defMethod(ElementProto, 'closest', function (sel) {
    var cur = this;
    while (cur && cur.__id) {
      if (H('type', cur.__id) === 1 && H('matches', cur.__id, String(sel))) return cur;
      cur = cur.parentElement;
    }
    return null;
  });
  defMethod(ElementProto, 'querySelector', function (sel) { return wrapRef(H('query_selector', this.__id, String(sel))); });
  defMethod(ElementProto, 'querySelectorAll', function (sel) { return wrapList(H('query_selector_all', this.__id, String(sel))); });
  defMethod(ElementProto, 'getElementsByTagName', function (tag) { return wrapList(H('get_elements_by_tag_name', this.__id, String(tag))); });
  defMethod(ElementProto, 'getElementsByClassName', function (cls) { return wrapList(H('get_elements_by_class_name', this.__id, String(cls))); });
  defMethod(ElementProto, 'getElementById', function (id) { return wrapRef(H('get_element_by_id', this.__id, String(id))); });
  defMethod(ElementProto, 'cloneNode', function (deep) { return wrapRef(H('clone_node', this.__id, !!deep)); });
  defGet(ElementProto, 'children', function () {
    var ids = H('children', this.__id);
    var out = [];
    for (var i = 0; i < ids.length; i++) if (H('type', ids[i]) === 1) out.push(ids[i]);
    return wrapList(out);
  });
  defGet(ElementProto, 'childElementCount', function () { return this.children.length; });
  defGet(ElementProto, 'firstElementChild', function () { var c = this.children; return c.length ? c[0] : null; });
  defGet(ElementProto, 'lastElementChild', function () { var c = this.children; return c.length ? c[c.length - 1] : null; });
  function elemSibling(self, dir) {
    var p = H('parent', self.__id);
    if (!p) return null;
    var c = H('children', p);
    var found = -1;
    for (var i = 0; i < c.length; i++) if (c[i] === self.__id) { found = i; break; }
    if (found < 0) return null;
    for (var j = found + dir; j >= 0 && j < c.length; j += dir) {
      if (H('type', c[j]) === 1) return wrapRef(c[j]);
    }
    return null;
  }
  defGet(ElementProto, 'previousElementSibling', function () { return elemSibling(this, -1); });
  defGet(ElementProto, 'nextElementSibling', function () { return elemSibling(this, 1); });
  defGetSet(ElementProto, 'innerHTML', function () { return H('inner_html', this.__id) || ''; },
    function (v) { H('set_inner_html', this.__id, v === null || v === undefined ? '' : String(v)); });
  defGet(HTMLElementProto, 'content', function () {
    if (H('local_name', this.__id) !== 'template') return undefined;
    return wrapRef(H('template_content', this.__id));
  });
  defGetSet(ElementProto, 'outerHTML', function () { return H('outer_html', this.__id) || ''; },
    function (v) { H('set_outer_html', this.__id, v === null || v === undefined ? '' : String(v)); });
  defGetSet(ElementProto, 'innerText', function () { return H('text_content', this.__id) || ''; },
    function (v) { H('set_text_content', this.__id, v === null || v === undefined ? '' : String(v)); });
  defMethod(ElementProto, 'insertAdjacentHTML', function (position, text) {
    H('insert_adjacent_html', this.__id, String(position).toLowerCase(), String(text));
  });
  defMethod(ElementProto, 'insertAdjacentElement', function (position, el) {
    if (!el || typeof el.__id !== 'number') throw new TypeError('Not a node');
    var pos = String(position).toLowerCase();
    if (pos === 'beforebegin') { var p = this.parentElement; if (p) p.insertBefore(el, this); }
    else if (pos === 'afterbegin') this.insertBefore(el, this.firstChild);
    else if (pos === 'beforeend') this.appendChild(el);
    else if (pos === 'afterend') { var p2 = this.parentElement; if (p2) p2.insertBefore(el, this.nextSibling); }
    return el;
  });
  defMethod(ElementProto, 'insertAdjacentText', function (position, text) {
    this.insertAdjacentElement(position, document.createTextNode(String(text)));
  });
  // ChildNode / ParentNode helpers
  function toNodes(args) {
    var out = [];
    for (var i = 0; i < args.length; i++) out.push(asNode(args[i]));
    return out;
  }
  defMethod(ElementProto, 'append', function () { var ns = toNodes(arguments); for (var i = 0; i < ns.length; i++) this.appendChild(ns[i]); });
  defMethod(ElementProto, 'prepend', function () {
    var ns = toNodes(arguments);
    var ref = this.firstChild;
    for (var i = 0; i < ns.length; i++) this.insertBefore(ns[i], ref);
  });
  defMethod(ElementProto, 'replaceChildren', function () {
    var ns = toNodes(arguments);
    var c = H('children', this.__id);
    for (var i = 0; i < c.length; i++) H('remove_child', this.__id, c[i]);
    for (var j = 0; j < ns.length; j++) this.appendChild(ns[j]);
  });
  defMethod(ElementProto, 'remove', function () { var p = H('parent', this.__id); if (p) H('remove_child', p, this.__id); });
  defMethod(ElementProto, 'before', function () {
    var p = H('parent', this.__id);
    if (!p) return;
    var ns = toNodes(arguments);
    var pw = wrapRef(p);
    for (var i = 0; i < ns.length; i++) pw.insertBefore(ns[i], this);
  });
  defMethod(ElementProto, 'after', function () {
    var p = H('parent', this.__id);
    if (!p) return;
    var ns = toNodes(arguments);
    var pw = wrapRef(p);
    var ref = this.nextSibling;
    for (var i = 0; i < ns.length; i++) pw.insertBefore(ns[i], ref);
  });
  defMethod(ElementProto, 'replaceWith', function () {
    var p = H('parent', this.__id);
    if (!p) return;
    var ns = toNodes(arguments);
    var pw = wrapRef(p);
    for (var i = 0; i < ns.length; i++) pw.insertBefore(ns[i], this);
    pw.removeChild(this);
  });
  // Attribute-reflecting properties.
  function attrStringProp(name) {
    return function () {
      var v = this.getAttribute(name);
      return v === null ? '' : v;
    };
  }
  function attrStringSet(name) {
    return function (v) { H('set_attr', this.__id, name, String(v)); };
  }
  function attrBoolProp(name) {
    return function () { return this.hasAttribute(name); };
  }
  function attrBoolSet(name) {
    return function (v) {
      if (v) this.setAttribute(name, '');
      else this.removeAttribute(name);
    };
  }
  var stringProps = [['id','id'],['className','class'],['title','title'],['name','name'],['placeholder','placeholder'],
    ['alt','alt'],['action','action'],['method','method'],['target','target'],['rel','rel'],['role','role'],['lang','lang'],
    ['dir','dir'],['slot','slot'],['htmlFor','for'],['accept','accept'],['autocomplete','autocomplete'],['enctype','enctype'],
    ['min','min'],['max','max'],['step','step'],['pattern','pattern'],['inputMode','inputmode'],['contentEditable','contenteditable']];
  (function () {
    for (var i = 0; i < stringProps.length; i++) {
      (function (jsName, attrName) {
        defGetSet(HTMLElementProto, jsName, attrStringProp(attrName), function (v) { this.setAttribute(attrName, String(v)); });
      })(stringProps[i][0], stringProps[i][1]);
    }
  })();
  var boolProps = ['hidden','disabled','checked','readOnly','required','multiple','autofocus','autoplay','controls',
    'loop','muted','open','noValidate','defer','async','novalidate'];
  (function () {
    for (var i = 0; i < boolProps.length; i++) {
      (function (jsName) {
        var attrName = jsName === 'readOnly' ? 'readonly' : (jsName === 'noValidate' || jsName === 'novalidate' ? 'novalidate' : jsName.toLowerCase());
        defGetSet(HTMLElementProto, jsName, attrBoolProp(attrName), attrBoolSet(attrName));
      })(boolProps[i]);
    }
  })();
  defGetSet(HTMLElementProto, 'type', function () {
    var v = this.getAttribute('type');
    if (v !== null) return v.toLowerCase();
    var t = H('local_name', this.__id);
    if (t === 'button') return 'submit';
    if (t === 'input') return 'text';
    if (t === 'select') return this.hasAttribute('multiple') ? 'select-multiple' : 'select-one';
    if (t === 'textarea') return 'textarea';
    return '';
  }, function (v) { this.setAttribute('type', String(v)); });
  defGetSet(HTMLElementProto, 'href', function () {
    var v = this.getAttribute('href');
    if (v === null) return '';
    var r = H('resolve_url', v);
    return r ? r : v;
  }, function (v) { this.setAttribute('href', String(v)); });
  defGetSet(HTMLElementProto, 'src', function () {
    var v = this.getAttribute('src');
    if (v === null) return '';
    var r = H('resolve_url', v);
    return r ? r : v;
  }, function (v) { this.setAttribute('src', String(v)); });
  function optionValue(opt) {
    var v = opt.getAttribute('value');
    if (v !== null) return v;
    return String(opt.textContent || '').replace(/[\t\n\f\r ]+/g, ' ').replace(/^ +| +$/g, '');
  }
  function selectOptions(sel) { return sel.querySelectorAll('option'); }
  function ownerSelect(opt) {
    var p = opt.parentElement;
    while (p) {
      if (H('local_name', p.__id) === 'select') return p;
      p = p.parentElement;
    }
    return null;
  }
  function selectChosenIndex(sel) {
    var opts = selectOptions(sel);
    for (var i = 0; i < opts.length; i++) if (opts[i].hasAttribute('selected')) return i;
    if (!opts.length || sel.hasAttribute('multiple') || sel.__noSelection) return -1;
    return 0;
  }
  function selectSetIndex(sel, index) {
    var opts = selectOptions(sel);
    for (var i = 0; i < opts.length; i++) opts[i].removeAttribute('selected');
    var n = Number(index);
    if (isFinite(n) && Math.floor(n) === n && n >= 0 && n < opts.length) {
      opts[n].setAttribute('selected', '');
      sel.__noSelection = false;
    } else {
      sel.__noSelection = true;
    }
  }
  function radioFormOwner(el) {
    var p = el.parentElement;
    while (p) {
      if (H('local_name', p.__id) === 'form') return p;
      p = p.parentElement;
    }
    return null;
  }
  defGetSet(HTMLElementProto, 'selected', function () {
    if (H('local_name', this.__id) !== 'option') return this.hasAttribute('selected');
    var sel = ownerSelect(this);
    if (!sel) return this.hasAttribute('selected');
    var opts = selectOptions(sel);
    var idx = opts.indexOf(this);
    return idx >= 0 && selectChosenIndex(sel) === idx;
  }, function (v) {
    if (H('local_name', this.__id) !== 'option') {
      if (v) this.setAttribute('selected', ''); else this.removeAttribute('selected');
      return;
    }
    var sel = ownerSelect(this);
    var on = !!v;
    if (!sel) {
      if (on) this.setAttribute('selected', ''); else this.removeAttribute('selected');
      return;
    }
    var opts = selectOptions(sel);
    if (on) {
      if (!sel.hasAttribute('multiple')) {
        for (var i = 0; i < opts.length; i++) opts[i].removeAttribute('selected');
      }
      this.setAttribute('selected', '');
      sel.__noSelection = false;
    } else {
      this.removeAttribute('selected');
      if (!sel.hasAttribute('multiple')) {
        var any = false;
        for (var j = 0; j < opts.length; j++) if (opts[j].hasAttribute('selected')) { any = true; break; }
        sel.__noSelection = !any;
      }
    }
  });
  defGetSet(HTMLElementProto, 'checked', function () { return this.hasAttribute('checked'); }, function (v) {
    var tag = H('local_name', this.__id);
    if (tag === 'input' && !!v && this.type === 'radio') {
      var name = this.getAttribute('name') || '';
      if (name) {
        var form = radioFormOwner(this);
        var inputs = document.querySelectorAll('input');
        for (var i = 0; i < inputs.length; i++) {
          var other = inputs[i];
          if (other === this || other.type !== 'radio') continue;
          if ((other.getAttribute('name') || '') !== name) continue;
          if (radioFormOwner(other) !== form) continue;
          other.removeAttribute('checked');
        }
      }
    }
    if (v) this.setAttribute('checked', '');
    else this.removeAttribute('checked');
  });
  defGetSet(HTMLElementProto, 'value', function () {
    var tag = H('local_name', this.__id);
    if (tag === 'textarea') return this.textContent;
    if (tag === 'option') return optionValue(this);
    if (tag === 'select') {
      var opts = selectOptions(this);
      var idx = selectChosenIndex(this);
      return idx >= 0 ? optionValue(opts[idx]) : '';
    }
    var v = this.getAttribute('value');
    return v === null ? '' : v;
  }, function (v) {
    var tag = H('local_name', this.__id);
    var s = String(v);
    if (tag === 'textarea') this.textContent = s;
    else if (tag === 'select') {
      var opts = selectOptions(this);
      for (var i = 0; i < opts.length; i++) opts[i].removeAttribute('selected');
      var matched = -1;
      for (var j = 0; j < opts.length; j++) if (optionValue(opts[j]) === s) { matched = j; break; }
      if (matched >= 0) {
        opts[matched].setAttribute('selected', '');
        this.__noSelection = false;
      } else {
        this.__noSelection = true;
      }
    } else this.setAttribute('value', s);
  });
  defGet(HTMLElementProto, 'options', function () { return selectOptions(this); });
  defGetSet(HTMLElementProto, 'selectedIndex', function () { return selectChosenIndex(this); },
    function (v) {
      var n = Number(v);
      if (!isFinite(n) || Math.floor(n) !== n) n = -1;
      selectSetIndex(this, n);
    });
  defGet(HTMLElementProto, 'selectedOptions', function () {
    var opts = selectOptions(this), out = [];
    for (var i = 0; i < opts.length; i++) if (opts[i].hasAttribute('selected')) out.push(opts[i]);
    if (!out.length && !this.hasAttribute('multiple') && !this.__noSelection && opts.length) out.push(opts[0]);
    out.item = function (i) { return i >= 0 && i < this.length ? this[i] : null; };
    return out;
  });
  defGetSet(HTMLElementProto, 'defaultValue', function () {
    var v = this.getAttribute('value');
    return v === null ? '' : v;
  }, function (v) { this.setAttribute('value', String(v)); });
  defGetSet(HTMLElementProto, 'style', function () {
    if (!this.__styleObj) {
      var st = new CSSStyleDeclaration(this.__id);
      Object.defineProperty(this, '__styleObj', { value: st, writable: false, enumerable: false, configurable: false });
    }
    return this.__styleObj;
  }, function (v) { this.setAttribute('style', String(v)); });
  defGet(HTMLElementProto, 'classList', function () {
    if (!this.__classListObj) {
      var cl = new DOMTokenList(this.__id);
      Object.defineProperty(this, '__classListObj', { value: cl, writable: false, enumerable: false, configurable: false });
    }
    return this.__classListObj;
  });
  defMethod(HTMLElementProto, 'focus', function () {
    if (H('type', this.__id) !== 1) return;
    var ev = new FocusEvent('focus', { bubbles: false, cancelable: false });
    dispatchToId(this.__id, ev);
  });
  defMethod(HTMLElementProto, 'blur', function () {
    var ev = new FocusEvent('blur', { bubbles: false, cancelable: false });
    dispatchToId(this.__id, ev);
  });
  defMethod(HTMLElementProto, 'click', function () {
    var ev = new MouseEvent('click', { bubbles: true, cancelable: true });
    var ok = dispatchToId(this.__id, ev);
    if (ok) H('default_click', this.__id);
  });
  defMethod(HTMLElementProto, 'getBoundingClientRect', function () {
    return rectFromMetrics(layoutMetrics(this.__id));
  });
  defMethod(HTMLElementProto, 'getClientRects', function () {
    var r = this.getBoundingClientRect();
    return (r.width || r.height) ? [r] : [];
  });
  ['offsetWidth','offsetHeight','clientWidth','clientHeight'].forEach(function (name) {
    defGet(HTMLElementProto, name, function () {
      var m = layoutMetrics(this.__id);
      return Math.max(0, Math.round(Number(m[name === 'offsetWidth' || name === 'clientWidth' ? 2 : 3]) || 0));
    });
  });
  ['offsetLeft','offsetTop'].forEach(function (name) {
    defGet(HTMLElementProto, name, function () {
      var m = layoutMetrics(this.__id);
      return Math.round(Number(m[name === 'offsetLeft' ? 0 : 1]) || 0);
    });
  });
  defGet(HTMLElementProto, 'clientLeft', function () { return 0; });
  defGet(HTMLElementProto, 'clientTop', function () { return 0; });
  function isPageScroller(el) {
    var tag = '';
    try { tag = String(H('local_name', el.__id) || '').toLowerCase(); } catch (e) {}
    return tag === 'html' || tag === 'body';
  }
  defGetSet(HTMLElementProto, 'scrollTop', function () { return Number(layoutMetrics(this.__id)[5]) || 0; },
    function (v) {
      var n = Number(v); if (!isFinite(n)) n = 0;
      try {
        var m = layoutMetrics(this.__id);
        if (isPageScroller(this)) H('set_page_scroll', Number(m[4]) || 0, n);
        else H('set_scroll_offset', this.__id, Number(m[4]) || 0, n);
      } catch (e) {}
    });
  defGetSet(HTMLElementProto, 'scrollLeft', function () { return Number(layoutMetrics(this.__id)[4]) || 0; },
    function (v) {
      var n = Number(v); if (!isFinite(n)) n = 0;
      try {
        var m = layoutMetrics(this.__id);
        if (isPageScroller(this)) H('set_page_scroll', n, Number(m[5]) || 0);
        else H('set_scroll_offset', this.__id, n, Number(m[5]) || 0);
      } catch (e) {}
    });
  defGet(HTMLElementProto, 'scrollWidth', function () { return Math.max(0, Number(layoutMetrics(this.__id)[6]) || 0); });
  defGet(HTMLElementProto, 'scrollHeight', function () { return Math.max(0, Number(layoutMetrics(this.__id)[7]) || 0); });
  defGet(HTMLElementProto, 'sheet', function () {
    var tag = H('local_name', this.__id);
    if (tag === 'style') {
      if (!this.__sheetObj) {
        var sh = new CSSStyleSheet(null, this);
        Object.defineProperty(this, '__sheetObj', { value: sh, configurable: true });
      }
      return this.__sheetObj;
    }
    if (tag === 'link') {
      var rel = String(this.getAttribute('rel') || '').toLowerCase().split(/\s+/);
      if (rel.indexOf('stylesheet') < 0) return null;
      if (!this.__sheetObj) {
        var shl = new CSSStyleSheet(null, this);
        Object.defineProperty(this, '__sheetObj', { value: shl, configurable: true });
      }
      return this.__sheetObj;
    }
    return null;
  });
  defMethod(HTMLElementProto, 'scrollIntoView', function () {});
  defGetSet(HTMLElementProto, 'tabIndex', function () {
    var v = this.getAttribute('tabindex');
    return v === null ? 0 : (Number(v) || 0);
  }, function (v) { this.setAttribute('tabindex', String(v)); });
  defGetSet(HTMLElementProto, 'dataset', function () {
    var out = {};
    var names = H('attr_names', this.__id);
    for (var i = 0; i < names.length; i++) {
      var n = String(names[i]);
      if (n.indexOf('data-') === 0) {
        var key = n.slice(5).replace(/-([a-z])/g, function (m, c) { return c.toUpperCase(); });
        out[key] = this.getAttribute(n);
      }
    }
    return out;
  }, function (v) {
    if (!v || typeof v !== 'object') return;
    var keys = Object.keys(v);
    for (var i = 0; i < keys.length; i++) {
      var attrName = 'data-' + keys[i].replace(/[A-Z]/g, function (c) { return '-' + c.toLowerCase(); });
      this.setAttribute(attrName, String(v[keys[i]]));
    }
  });
  // Event handler properties (onclick, onload, ...).
  var handlerNames = ['click','dblclick','mousedown','mouseup','mousemove','mouseover','mouseout','mouseenter','mouseleave',
    'pointerdown','pointerup','pointermove','pointerover','pointerout','pointerenter','pointerleave','pointercancel',
    'keydown','keyup','keypress','input','change','submit','reset','focus','blur','load','error','abort','select',
    'contextmenu','wheel','scroll','resize','touchstart','touchend','touchmove','drag','dragstart','dragover','drop'];
  (function () {
    var addHandler = function (proto, name) {
      var type = name.slice(2);
      defGetSet(proto, name, function () { return getHandlerProp(this.__id, type); },
        function (v) {
          if (typeof v === 'function' || (v && typeof v.handleEvent === 'function')) setHandlerProp(this.__id, type, v);
          else { setHandlerProp(this.__id, type, null); this.removeAttribute(name); }
        });
    };
    for (var i = 0; i < handlerNames.length; i++) addHandler(HTMLElementProto, 'on' + handlerNames[i]);
    G.__btui_add_doc_handlers = function () {
      addHandler(DocumentProto, 'onreadystatechange');
      addHandler(DocumentProto, 'onclick'); addHandler(DocumentProto, 'onkeydown'); addHandler(DocumentProto, 'onkeyup');
      addHandler(DocumentProto, 'oninput'); addHandler(DocumentProto, 'onsubmit'); addHandler(DocumentProto, 'onchange');
    };
    // window handlers
    defGetSet(G, 'onload', function () { return getHandlerProp(0, 'load'); },
      function (v) { if (typeof v === 'function') setHandlerProp(0, 'load', v); else setHandlerProp(0, 'load', null); });
    defGetSet(G, 'onerror', function () { return getHandlerProp(0, 'error'); },
      function (v) { if (typeof v === 'function') setHandlerProp(0, 'error', v); else setHandlerProp(0, 'error', null); });
    defGetSet(G, 'onunhandledrejection', function () { return getHandlerProp(0, 'unhandledrejection'); },
      function (v) { setHandlerProp(0, 'unhandledrejection', typeof v === 'function' ? v : null); });
  })();

  // -------------------------------------------------------- DocumentFragment
  function DocumentFragment() {}
  DocumentFragment.prototype = Object.create(Node.prototype);
  DocumentFragment.prototype.constructor = DocumentFragment;
  var FragmentProto = DocumentFragment.prototype;
  defGet(FragmentProto, 'children', function () {
    var ids = H('children', this.__id);
    var out = [];
    for (var i = 0; i < ids.length; i++) if (H('type', ids[i]) === 1) out.push(ids[i]);
    return wrapList(out);
  });
  defGet(FragmentProto, 'childElementCount', function () { return this.children.length; });
  defGet(FragmentProto, 'firstElementChild', function () { var c = this.children; return c.length ? c[0] : null; });
  defGet(FragmentProto, 'lastElementChild', function () { var c = this.children; return c.length ? c[c.length - 1] : null; });
  defMethod(FragmentProto, 'querySelector', function (sel) { return wrapRef(H('query_selector', this.__id, String(sel))); });
  defMethod(FragmentProto, 'querySelectorAll', function (sel) { return wrapList(H('query_selector_all', this.__id, String(sel))); });
  defMethod(FragmentProto, 'getElementById', function (id) { return wrapRef(H('get_element_by_id', this.__id, String(id))); });
  defMethod(FragmentProto, 'cloneNode', function (deep) { return wrapRef(H('clone_node', this.__id, !!deep)); });
  defMethod(FragmentProto, 'append', function () { var ns = toNodes(arguments); for (var i = 0; i < ns.length; i++) this.appendChild(ns[i]); });
  defMethod(FragmentProto, 'prepend', function () {
    var ns = toNodes(arguments); var ref = this.firstChild;
    for (var i = 0; i < ns.length; i++) this.insertBefore(ns[i], ref);
  });
  defGetSet(FragmentProto, 'innerHTML', function () { return H('inner_html', this.__id) || ''; },
    function (v) { H('set_inner_html', this.__id, v === null || v === undefined ? '' : String(v)); });

  // ------------------------------------------------------------ CSS Typed OM
  var typedUnits = ['px','in','cm','mm','q','pt','pc','em','rem','ex','ch','ic','cap','lh','rlh',
    'rex','rch','ric','rcap','vw','vh','vmin','vmax','vi','vb','svw','svh','lvw','lvh','dvw','dvh',
    'cqw','cqh','cqi','cqb','cqmin','cqmax','percent','number','deg','grad','rad','turn','s','ms',
    'hz','khz','dpi','dpcm','dppx','fr'];
  var typedUnitFactors = {
    length: { px: 1, 'in': 96, cm: 96 / 2.54, mm: 96 / 25.4, q: 96 / 101.6, pt: 96 / 72, pc: 16 },
    angle: { deg: 1, grad: 0.9, rad: 180 / Math.PI, turn: 360 },
    time: { s: 1, ms: 0.001 },
    frequency: { hz: 1, khz: 1000 },
    resolution: { dppx: 1, dpi: 1 / 96, dpcm: 2.54 / 96 },
    percent: { percent: 1 },
    number: { number: 1 }
  };
  function typedCanonicalUnit(u) {
    u = String(u).toLowerCase();
    if (u === '%') return 'percent';
    if (u === '') return 'number';
    return u;
  }
  function typedUnitCategory(u) {
    if (u === 'percent') return 'percent';
    if (u === 'number') return 'number';
    if (typedUnitFactors.length[u] !== undefined) return 'length';
    if (typedUnitFactors.angle[u] !== undefined) return 'angle';
    if (typedUnitFactors.time[u] !== undefined) return 'time';
    if (typedUnitFactors.frequency[u] !== undefined) return 'frequency';
    if (typedUnitFactors.resolution[u] !== undefined) return 'resolution';
    if (typedUnits.indexOf(u) >= 0) return 'other';
    return '';
  }
  function typedFormatNumber(v) { return String(v === 0 ? 0 : v); }
  function typedUnitText(value, unit) {
    if (unit === 'percent') return typedFormatNumber(value) + '%';
    if (unit === 'number') return typedFormatNumber(value);
    return typedFormatNumber(value) + unit;
  }
  function typedConversionFactor(from, to) {
    if (from === to) return 1;
    var cat = typedUnitCategory(from);
    if (!cat || cat !== typedUnitCategory(to)) return null;
    var table = typedUnitFactors[cat];
    if (!table || table[from] === undefined || table[to] === undefined) return null;
    return table[from] / table[to];
  }
  function CSSNumericValue() {}
  CSSNumericValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSNumericValue.prototype.constructor = CSSNumericValue;
  function CSSUnitValue(value, unit) {
    if (!(this instanceof CSSUnitValue)) throw new TypeError("Failed to construct 'CSSUnitValue'");
    if (arguments.length < 2) throw new TypeError('CSSUnitValue requires value and unit');
    var v = Number(value);
    if (!isFinite(v)) throw new TypeError('CSSUnitValue value must be finite');
    var u = typedCanonicalUnit(unit);
    if (typedUnits.indexOf(u) < 0) throw new TypeError('Invalid CSS unit: ' + String(unit));
    this.__value = v;
    this.__unit = u;
  }
  CSSUnitValue.prototype = Object.create(CSSNumericValue.prototype);
  CSSUnitValue.prototype.constructor = CSSUnitValue;
  defGetSet(CSSUnitValue.prototype, 'value', function () { return this.__value; },
    function (v) { var n = Number(v); if (!isFinite(n)) throw new TypeError('value must be finite'); this.__value = n; });
  defGet(CSSUnitValue.prototype, 'unit', function () { return this.__unit; });
  defMethod(CSSUnitValue.prototype, 'toString', function () { return typedUnitText(this.__value, this.__unit); });
  defMethod(CSSUnitValue.prototype, 'to', function (unit) {
    var target = typedCanonicalUnit(unit);
    if (typedUnits.indexOf(target) < 0) throw new TypeError('Unknown unit: ' + String(unit));
    var factor = typedConversionFactor(this.__unit, target);
    if (factor === null) throw new TypeError('Cannot convert ' + this.__unit + ' to ' + target);
    return new CSSUnitValue(this.__value * factor, target);
  });
  defMethod(CSSUnitValue.prototype, 'equals', function (other) {
    if (!(other instanceof CSSUnitValue)) return false;
    var factor = typedConversionFactor(other.__unit, this.__unit);
    if (factor === null) return false;
    return Math.abs(this.__value - other.__value * factor) < 1e-9;
  });
  function typedOtherNumeric(other) {
    if (other instanceof CSSUnitValue) return other;
    if (other instanceof CSSNumericValue) return other;
    throw new TypeError('Expected a CSSNumericValue');
  }
  defMethod(CSSNumericValue.prototype, 'add', function (other) {
    other = typedOtherNumeric(other);
    if (this.__unit === 'number' && other.__unit === 'number') return new CSSUnitValue(this.__value + other.__value, 'number');
    var o = other.to(this.__unit);
    return new CSSUnitValue(this.__value + o.__value, this.__unit);
  });
  defMethod(CSSNumericValue.prototype, 'sub', function (other) {
    other = typedOtherNumeric(other);
    if (this.__unit === 'number' && other.__unit === 'number') return new CSSUnitValue(this.__value - other.__value, 'number');
    var o = other.to(this.__unit);
    return new CSSUnitValue(this.__value - o.__value, this.__unit);
  });
  defMethod(CSSNumericValue.prototype, 'mul', function (other) {
    if (typeof other === 'number') return new CSSUnitValue(this.__value * other, this.__unit);
    other = typedOtherNumeric(other);
    if (other.__unit !== 'number') throw new TypeError('CSSNumericValue.mul requires a number');
    return new CSSUnitValue(this.__value * other.__value, this.__unit);
  });
  defMethod(CSSNumericValue.prototype, 'div', function (other) {
    if (typeof other === 'number') {
      if (other === 0) throw new RangeError('Division by zero');
      return new CSSUnitValue(this.__value / other, this.__unit);
    }
    other = typedOtherNumeric(other);
    if (other.__unit !== 'number') throw new TypeError('CSSNumericValue.div requires a number');
    if (other.__value === 0) throw new RangeError('Division by zero');
    return new CSSUnitValue(this.__value / other.__value, this.__unit);
  });
  defMethod(CSSNumericValue.prototype, 'to', function (unit) { return CSSUnitValue.prototype.to.call(this, unit); });
  defMethod(CSSNumericValue.prototype, 'type', function () {
    if (this instanceof CSSUnitValue) {
      var cat = typedUnitCategory(this.__unit);
      if (!cat || cat === 'number') return {};
      var t = {}; t[cat === 'other' ? 'percent' : cat] = 1; return t;
    }
    return {};
  });
  defMethod(CSSNumericValue.prototype, 'toSum', function () { return new CSSMathSum(this); });
  defMethod(CSSNumericValue.prototype, 'toProduct', function () { return new CSSMathProduct(this); });
  defMethod(CSSNumericValue.prototype, 'equals', function (other) {
    if (!(other instanceof CSSNumericValue)) return false;
    return String(this) === String(other);
  });
  function parseTypedUnitValue(text) {
    var m = /^([+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)([a-zA-Z%]*)$/i.exec(String(text).trim());
    if (!m) return null;
    var unit = typedCanonicalUnit(m[2]);
    if (typedUnits.indexOf(unit) < 0) return null;
    return new CSSUnitValue(Number(m[1]), unit);
  }
  function CSSMathValue() {}
  CSSMathValue.prototype = Object.create(CSSNumericValue.prototype);
  CSSMathValue.prototype.constructor = CSSMathValue;
  function typedMathOperand(v) {
    if (typeof v === 'number') return new CSSUnitValue(v, 'number');
    if (v instanceof CSSNumericValue) return v;
    throw new TypeError('CSSMathValue arguments must be numbers or CSSNumericValue objects');
  }
  function CSSNumericArray(values) {
    if (!(this instanceof CSSNumericArray)) throw new TypeError("Failed to construct 'CSSNumericArray'");
    this.__values = [];
    if (values) {
      for (var i = 0; i < values.length; i++) {
        if (!(values[i] instanceof CSSNumericValue)) throw new TypeError('CSSNumericArray members must be CSSNumericValue objects');
        this.__values.push(values[i]);
      }
    }
    for (var j = 0; j < this.__values.length; j++) {
      Object.defineProperty(this, String(j), { value: this.__values[j], enumerable: true, configurable: true });
    }
  }
  defGet(CSSNumericArray.prototype, 'length', function () { return this.__values.length; });
  defMethod(CSSNumericArray.prototype, 'toSum', function () { return new CSSMathSum(this); });
  defMethod(CSSNumericArray.prototype, 'toProduct', function () { return new CSSMathProduct(this); });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) CSSNumericArray.prototype[Symbol.iterator] = function () { return this.__values[Symbol.iterator](); };
  function typedMathArgs(args) {
    var list = [];
    if (args.length === 1 && (Array.isArray(args[0]) || args[0] instanceof CSSNumericArray)) args = args[0].__values || args[0];
    for (var i = 0; i < args.length; i++) list.push(typedMathOperand(args[i]));
    return list;
  }
  function typedMathValueList(values) {
    return new CSSNumericArray(values);
  }
  function typedMathTypeOf(node) {
    if (node && typeof node.type === 'function') return node.type();
    return {};
  }
  function typedMathCombineType(values, multiply) {
    var out = {};
    for (var i = 0; i < values.length; i++) {
      var t = typedMathTypeOf(values[i]);
      var ks = Object.keys(t);
      for (var j = 0; j < ks.length; j++) {
        if (multiply) out[ks[j]] = (out[ks[j]] || 0) + t[ks[j]];
        else {
          if (out[ks[j]] === undefined) out[ks[j]] = t[ks[j]];
          else if (out[ks[j]] !== t[ks[j]]) return {};
        }
      }
    }
    var ok = {};
    for (var k in out) if (out[k] !== 0) ok[k] = out[k];
    return ok;
  }
  defMethod(CSSMathValue.prototype, 'type', function () {
    var op = this.operator;
    if (op === 'sum' || op === 'min' || op === 'max' || op === 'clamp') return typedMathCombineType(this.__values, false);
    if (op === 'product') return typedMathCombineType(this.__values, true);
    if (op === 'negate') return typedMathTypeOf(this.__values[0]);
    if (op === 'invert') {
      var t = typedMathTypeOf(this.__values[0]), out = {}, ks = Object.keys(t);
      for (var i = 0; i < ks.length; i++) out[ks[i]] = -t[ks[i]];
      return out;
    }
    return {};
  });
  defMethod(CSSMathValue.prototype, 'equals', function (other) {
    if (!(other instanceof CSSMathValue)) return false;
    if (this.constructor !== other.constructor && this.operator !== other.operator) return false;
    if (this.operator !== other.operator || this.__values.length !== other.__values.length) return false;
    for (var i = 0; i < this.__values.length; i++) {
      if (!this.__values[i].equals(other.__values[i])) return false;
    }
    return true;
  });
  function CSSMathSum() {
    if (!(this instanceof CSSMathSum)) throw new TypeError("Failed to construct 'CSSMathSum'");
    var vals = typedMathArgs(Array.prototype.slice.call(arguments));
    if (!vals.length) throw new TypeError('CSSMathSum requires at least one value');
    this.__values = vals;
  }
  CSSMathSum.prototype = Object.create(CSSMathValue.prototype);
  CSSMathSum.prototype.constructor = CSSMathSum;
  defGet(CSSMathSum.prototype, 'operator', function () { return 'sum'; });
  defGet(CSSMathSum.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathSum.prototype, 'toString', function () {
    return 'calc(' + this.__values.map(function (v) { return String(v); }).join(' + ') + ')';
  });
  function CSSMathProduct() {
    if (!(this instanceof CSSMathProduct)) throw new TypeError("Failed to construct 'CSSMathProduct'");
    var vals = typedMathArgs(Array.prototype.slice.call(arguments));
    if (!vals.length) throw new TypeError('CSSMathProduct requires at least one value');
    this.__values = vals;
  }
  CSSMathProduct.prototype = Object.create(CSSMathValue.prototype);
  CSSMathProduct.prototype.constructor = CSSMathProduct;
  defGet(CSSMathProduct.prototype, 'operator', function () { return 'product'; });
  defGet(CSSMathProduct.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathProduct.prototype, 'toString', function () {
    return 'calc(' + this.__values.map(function (v) { return String(v); }).join(' * ') + ')';
  });
  function CSSMathMin() {
    if (!(this instanceof CSSMathMin)) throw new TypeError("Failed to construct 'CSSMathMin'");
    var vals = typedMathArgs(Array.prototype.slice.call(arguments));
    if (!vals.length) throw new TypeError('CSSMathMin requires at least one value');
    this.__values = vals;
  }
  CSSMathMin.prototype = Object.create(CSSMathValue.prototype);
  CSSMathMin.prototype.constructor = CSSMathMin;
  defGet(CSSMathMin.prototype, 'operator', function () { return 'min'; });
  defGet(CSSMathMin.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathMin.prototype, 'toString', function () {
    return 'min(' + this.__values.map(function (v) { return String(v); }).join(', ') + ')';
  });
  function CSSMathMax() {
    if (!(this instanceof CSSMathMax)) throw new TypeError("Failed to construct 'CSSMathMax'");
    var vals = typedMathArgs(Array.prototype.slice.call(arguments));
    if (!vals.length) throw new TypeError('CSSMathMax requires at least one value');
    this.__values = vals;
  }
  CSSMathMax.prototype = Object.create(CSSMathValue.prototype);
  CSSMathMax.prototype.constructor = CSSMathMax;
  defGet(CSSMathMax.prototype, 'operator', function () { return 'max'; });
  defGet(CSSMathMax.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathMax.prototype, 'toString', function () {
    return 'max(' + this.__values.map(function (v) { return String(v); }).join(', ') + ')';
  });
  function CSSMathClamp() {
    if (!(this instanceof CSSMathClamp)) throw new TypeError("Failed to construct 'CSSMathClamp'");
    var vals = typedMathArgs(Array.prototype.slice.call(arguments));
    if (vals.length !== 3) throw new TypeError('CSSMathClamp requires three values');
    this.__values = vals;
  }
  CSSMathClamp.prototype = Object.create(CSSMathValue.prototype);
  CSSMathClamp.prototype.constructor = CSSMathClamp;
  defGet(CSSMathClamp.prototype, 'operator', function () { return 'clamp'; });
  defGet(CSSMathClamp.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defGet(CSSMathClamp.prototype, 'lower', function () { return this.__values[0]; });
  defGet(CSSMathClamp.prototype, 'value', function () { return this.__values[1]; });
  defGet(CSSMathClamp.prototype, 'upper', function () { return this.__values[2]; });
  defMethod(CSSMathClamp.prototype, 'toString', function () {
    return 'clamp(' + this.__values.map(function (v) { return String(v); }).join(', ') + ')';
  });
  function CSSMathNegate() {
    if (!(this instanceof CSSMathNegate)) throw new TypeError("Failed to construct 'CSSMathNegate'");
    if (!arguments.length) throw new TypeError('CSSMathNegate requires one value');
    this.__values = [typedMathOperand(arguments[0])];
  }
  CSSMathNegate.prototype = Object.create(CSSMathValue.prototype);
  CSSMathNegate.prototype.constructor = CSSMathNegate;
  defGet(CSSMathNegate.prototype, 'operator', function () { return 'negate'; });
  defGet(CSSMathNegate.prototype, 'value', function () { return this.__values[0]; });
  defGet(CSSMathNegate.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathNegate.prototype, 'toString', function () { return 'calc(-1 * ' + String(this.__values[0]) + ')'; });
  function CSSMathInvert() {
    if (!(this instanceof CSSMathInvert)) throw new TypeError("Failed to construct 'CSSMathInvert'");
    if (!arguments.length) throw new TypeError('CSSMathInvert requires one value');
    this.__values = [typedMathOperand(arguments[0])];
  }
  CSSMathInvert.prototype = Object.create(CSSMathValue.prototype);
  CSSMathInvert.prototype.constructor = CSSMathInvert;
  defGet(CSSMathInvert.prototype, 'operator', function () { return 'invert'; });
  defGet(CSSMathInvert.prototype, 'value', function () { return this.__values[0]; });
  defGet(CSSMathInvert.prototype, 'values', function () { return typedMathValueList(this.__values); });
  defMethod(CSSMathInvert.prototype, 'toString', function () { return 'calc(1 / ' + String(this.__values[0]) + ')'; });
  function typedParseMathExpression(text) {
    var s = String(text), pos = 0;
    function ws() { while (pos < s.length && /\s/.test(s.charAt(pos))) pos++; }
    function parseSum() {
      var left = parseProduct();
      for (;;) {
        ws();
        var c = s.charAt(pos);
        if (c !== '+' && c !== '-') break;
        pos++;
        var right = parseProduct();
        left = c === '+' ? new CSSMathSum(left, right) : new CSSMathSum(left, new CSSMathNegate(right));
      }
      return left;
    }
    function parseProduct() {
      var left = parseUnary();
      for (;;) {
        ws();
        var c = s.charAt(pos);
        if (c !== '*' && c !== '/') break;
        pos++;
        var right = parseUnary();
        left = c === '*' ? new CSSMathProduct(left, right) : new CSSMathProduct(left, new CSSMathInvert(right));
      }
      return left;
    }
    function parseUnary() {
      ws();
      if (s.charAt(pos) === '-') { pos++; return new CSSMathNegate(parseUnary()); }
      if (s.charAt(pos) === '+') { pos++; return parseUnary(); }
      return parsePrimary();
    }
    function parseArgs(fnName) {
      var args = [];
      ws();
      if (s.charAt(pos) !== '(') throw new Error('Expected (');
      pos++;
      ws();
      if (s.charAt(pos) === ')') { pos++; return args; }
      for (;;) {
        args.push(parseSum());
        ws();
        var c = s.charAt(pos);
        if (c === ',') { pos++; continue; }
        if (c === ')') { pos++; break; }
        throw new Error('Expected , or )');
      }
      return args;
    }
    function parsePrimary() {
      ws();
      if (pos >= s.length) throw new Error('Unexpected end');
      var c = s.charAt(pos);
      if (c === '(') {
        pos++; var v = parseSum(); ws();
        if (s.charAt(pos) !== ')') throw new Error('Expected )');
        pos++; return v;
      }
      var fm = /^(calc|min|max|clamp)\(/i.exec(s.slice(pos));
      if (fm) {
        pos += fm[0].length - 1;
        var args = parseArgs(fm[1].toLowerCase());
        var fn = fm[1].toLowerCase();
        if (fn === 'calc') {
          if (args.length !== 1) throw new Error('calc requires one argument');
          return args[0];
        }
        if (fn === 'min' || fn === 'max') {
          if (!args.length) throw new Error(fn + ' requires arguments');
          return fn === 'min' ? new CSSMathMin(args) : new CSSMathMax(args);
        }
        if (args.length !== 3) throw new Error('clamp requires three arguments');
        return new CSSMathClamp(args[0], args[1], args[2]);
      }
      var rest = s.slice(pos);
      var nm = /^((?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?)([a-zA-Z%]*)/i.exec(rest);
      if (!nm) throw new Error('Expected number');
      pos += nm[0].length;
      var unit = typedCanonicalUnit(nm[2]);
      if (typedUnits.indexOf(unit) < 0) throw new Error('Unknown unit');
      return new CSSUnitValue(Number(nm[1]), unit);
    }
    pos = 0;
    var result = parseSum();
    ws();
    if (pos !== s.length) throw new Error('Unexpected token');
    return result;
  }
  function parseTypedMathValue(text) {
    var s = String(text).trim();
    if (!/^(?:calc|min|max|clamp)\s*\(/i.test(s)) return null;
    try { return typedParseMathExpression(s); } catch (e) { return null; }
  }
  CSSNumericValue.parse = function (cssText) {
    var v = parseTypedUnitValue(cssText);
    if (v) return v;
    v = parseTypedMathValue(cssText);
    if (v) return v;
    throw domError('SyntaxError', 'Invalid CSSNumericValue: ' + String(cssText));
  };
  function CSSUnparsedValue() {
    if (!(this instanceof CSSUnparsedValue)) throw new TypeError("Failed to construct 'CSSUnparsedValue'");
    var src = arguments.length ? arguments[0] : [];
    var segs = [];
    if (src instanceof CSSUnparsedValue) segs = src.__segments.slice();
    else if (typeof src === 'string') segs = [src];
    else if (src && typeof src.length === 'number') {
      for (var i = 0; i < src.length; i++) {
        var item = src[i];
        if (typeof item === 'string' || item instanceof CSSVariableReferenceValue) segs.push(item);
        else throw new TypeError('CSSUnparsedValue members must be strings or CSSVariableReferenceValue');
      }
    } else throw new TypeError('CSSUnparsedValue requires a sequence');
    this.__segments = segs;
    for (var si = 0; si < segs.length; si++) {
      Object.defineProperty(this, String(si), { value: segs[si], enumerable: true, configurable: true });
    }
  }
  CSSStyleValue.__unparsedSetUp = true;
  CSSUnparsedValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSUnparsedValue.prototype.constructor = CSSUnparsedValue;
  defGet(CSSUnparsedValue.prototype, 'length', function () { return this.__segments.length; });
  defMethod(CSSUnparsedValue.prototype, 'toString', function () {
    return this.__segments.map(function (x) { return String(x); }).join('');
  });
  defMethod(CSSUnparsedValue.prototype, 'values', function () { return this.__segments.slice(); });
  defMethod(CSSUnparsedValue.prototype, 'entries', function () {
    var out = []; for (var i = 0; i < this.__segments.length; i++) out.push([i, this.__segments[i]]); return out;
  });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) CSSUnparsedValue.prototype[Symbol.iterator] = function () { return this.__segments[Symbol.iterator](); };
  function CSSVariableReferenceValue(variable, fallback) {
    if (!(this instanceof CSSVariableReferenceValue)) throw new TypeError("Failed to construct 'CSSVariableReferenceValue'");
    if (arguments.length < 1) throw new TypeError('CSSVariableReferenceValue requires a variable name');
    var name = String(variable);
    if (name.indexOf('--') !== 0 || name.length < 3) throw new TypeError('Invalid custom property name');
    this.__variable = name;
    if (fallback !== undefined && fallback !== null) {
      this.__fallback = fallback instanceof CSSUnparsedValue ? fallback : new CSSUnparsedValue(fallback);
    } else this.__fallback = null;
  }
  CSSVariableReferenceValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSVariableReferenceValue.prototype.constructor = CSSVariableReferenceValue;
  defGet(CSSVariableReferenceValue.prototype, 'variable', function () { return this.__variable; });
  defGet(CSSVariableReferenceValue.prototype, 'fallback', function () { return this.__fallback; });
  defMethod(CSSVariableReferenceValue.prototype, 'toString', function () {
    return 'var(' + this.__variable + (this.__fallback ? ', ' + String(this.__fallback) : '') + ')';
  });
  function parseTypedVariableValue(text) {
    var s = String(text).trim();
    var m = /^var\(\s*(--[a-zA-Z0-9_-]+)\s*(?:,\s*([\s\S]*))?\)$/i.exec(s);
    if (!m) return null;
    try {
      if (m[2] !== undefined) return new CSSVariableReferenceValue(m[1], m[2].trim());
      return new CSSVariableReferenceValue(m[1]);
    } catch (e) { return null; }
  }
  function CSSStyleValue() { this.__text = ''; }
  defMethod(CSSStyleValue.prototype, 'toString', function () { return this.__text !== undefined ? String(this.__text) : ''; });
  function splitTypedCssList(text) {
    var out = [], s = String(text), cur = '', depth = 0, quote = '';
    for (var i = 0; i < s.length; i++) {
      var c = s.charAt(i);
      if (quote) { cur += c; if (c === quote && s.charAt(i - 1) !== '\\') quote = ''; continue; }
      if (c === '"' || c === "'") { quote = c; cur += c; continue; }
      if (c === '(') depth++;
      else if (c === ')' && depth) depth--;
      if (c === ',' && depth === 0) { if (cur.trim()) out.push(cur.trim()); cur = ''; continue; }
      cur += c;
    }
    if (cur.trim()) out.push(cur.trim());
    return out;
  }
  CSSStyleValue.parse = function (property, cssText) {
    var s = String(cssText).trim();
    if (!s) return null;
    var prop = property === undefined ? '' : String(property).trim().toLowerCase();
    if (property !== undefined && prop === '') throw new TypeError('CSSStyleValue.parse requires a property name');
    var num = parseTypedUnitValue(s);
    if (num) return num;
    var math = parseTypedMathValue(s);
    if (math) return math;
    var varr = parseTypedVariableValue(s);
    if (varr) return varr;
    if (prop === 'transform' || prop === '-webkit-transform' || /^(?:translate|rotate|scale|skew|matrix|perspective|translate3d|scale3d|rotate3d|matrix3d)\s*\(/i.test(s)) {
      var tv = parseTypedTransformValue(s);
      if (tv) return tv;
    }
    var imgv = parseTypedUrlValue(s);
    if (imgv) return imgv;
    var colv = parseTypedColorValue(s, prop);
    if (colv) return colv;
    if (prop === 'position' || prop === 'object-position' || prop === 'background-position' || /^[+-]?(?:\d+\.?\d*|\.\d+)(?:[a-zA-Z%]+)?\s+[+-]?(?:\d+\.?\d*|\.\d+)(?:[a-zA-Z%]+)?$/.test(s)) {
      var posv = parseTypedPositionValue(s);
      if (posv) return posv;
    }
    if (/^-?[a-zA-Z_][\w-]*$/.test(s)) return new CSSKeywordValue(s);
    var unparsed = new CSSUnparsedValue([s]);
    return unparsed;
  };
  CSSStyleValue.parseAll = function (property, cssText) {
    var prop = property === undefined ? '' : String(property).trim().toLowerCase();
    if (prop === 'transform' || prop === '-webkit-transform' || prop === 'transform-origin') {
      var fns = splitTypedTransformFunctions(String(cssText));
      if (fns.length) {
        var fout = [];
        for (var fi = 0; fi < fns.length; fi++) {
          var one = parseTypedTransformValue(fns[fi]);
          if (one) fout.push(one instanceof CSSTransformValue && one.length === 1 ? one[0] : one);
        }
        if (fout.length) return fout;
      }
    }
    var parts = splitTypedCssList(cssText), out = [];
    for (var i = 0; i < parts.length; i++) {
      var v = CSSStyleValue.parse(property, parts[i]);
      if (v) out.push(v);
    }
    return out;
  };
  function CSSKeywordValue(value) {
    if (!(this instanceof CSSKeywordValue)) throw new TypeError("Failed to construct 'CSSKeywordValue'");
    var s = String(value);
    if (!s) throw new TypeError('CSSKeywordValue value must not be empty');
    this.__text = s;
  }
  CSSKeywordValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSKeywordValue.prototype.constructor = CSSKeywordValue;
  defGetSet(CSSKeywordValue.prototype, 'value', function () { return this.__text; },
    function (v) { var s = String(v); if (!s) throw new TypeError('CSSKeywordValue value must not be empty'); this.__text = s; });
  defMethod(CSSKeywordValue.prototype, 'toString', function () { return this.__text; });
  function CSSColorValue(text) {
    if (!(this instanceof CSSColorValue)) throw new TypeError("Failed to construct 'CSSColorValue'");
    this.__text = String(text);
  }
  CSSColorValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSColorValue.prototype.constructor = CSSColorValue;
  defMethod(CSSColorValue.prototype, 'toString', function () { return this.__text; });
  function CSSImageValue(text) {
    if (!(this instanceof CSSImageValue)) throw new TypeError("Failed to construct 'CSSImageValue'");
    this.__text = String(text);
  }
  CSSImageValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSImageValue.prototype.constructor = CSSImageValue;
  defGet(CSSImageValue.prototype, 'intrinsicWidth', function () { return null; });
  defGet(CSSImageValue.prototype, 'intrinsicHeight', function () { return null; });
  defGet(CSSImageValue.prototype, 'intrinsicRatio', function () { return null; });
  defMethod(CSSImageValue.prototype, 'toString', function () { return this.__text; });
  function CSSURLImageValue(url) {
    if (!(this instanceof CSSURLImageValue)) throw new TypeError("Failed to construct 'CSSURLImageValue'");
    CSSImageValue.call(this, 'url("' + String(url) + '")');
    this.__url = String(url);
  }
  CSSURLImageValue.prototype = Object.create(CSSImageValue.prototype);
  CSSURLImageValue.prototype.constructor = CSSURLImageValue;
  defGet(CSSURLImageValue.prototype, 'url', function () { return this.__url; });
  defGet(CSSURLImageValue.prototype, 'state', function () { return 'loaded'; });
  function CSSPositionValue(x, y) {
    if (!(this instanceof CSSPositionValue)) throw new TypeError("Failed to construct 'CSSPositionValue'");
    if (!(x instanceof CSSUnitValue) || !(y instanceof CSSUnitValue)) throw new TypeError('CSSPositionValue requires CSSUnitValue coordinates');
    this.__x = x; this.__y = y;
  }
  CSSPositionValue.prototype = Object.create(CSSStyleValue.prototype);
  CSSPositionValue.prototype.constructor = CSSPositionValue;
  defGet(CSSPositionValue.prototype, 'x', function () { return this.__x; });
  defGet(CSSPositionValue.prototype, 'y', function () { return this.__y; });
  defMethod(CSSPositionValue.prototype, 'toString', function () { return String(this.__x) + ' ' + String(this.__y); });
  function typedNumberish(v) {
    if (v instanceof CSSUnitValue) return v;
    if (typeof v === 'number') return new CSSUnitValue(v, 'number');
    if (v instanceof CSSNumericValue) return v;
    throw new TypeError('Expected number or CSSUnitValue');
  }
  function typedLengthish(v, fallbackUnit) {
    if (v instanceof CSSUnitValue) return v;
    if (typeof v === 'number') return new CSSUnitValue(v, fallbackUnit || 'px');
    throw new TypeError('Expected CSSUnitValue');
  }
  function typedAngleish(v) {
    if (v instanceof CSSUnitValue) return v;
    if (typeof v === 'number') return new CSSUnitValue(v, 'deg');
    throw new TypeError('Expected angle CSSUnitValue');
  }
  function CSSTranslate(x, y, z) {
    if (!(this instanceof CSSTranslate)) throw new TypeError("Failed to construct 'CSSTranslate'");
    if (arguments.length < 1) throw new TypeError('CSSTranslate requires x');
    this.__x = typedLengthish(x, 'px');
    this.__y = y === undefined ? new CSSUnitValue(0, 'px') : typedLengthish(y, 'px');
    this.__z = z === undefined ? null : typedLengthish(z, 'px');
  }
  CSSTranslate.prototype = Object.create(CSSStyleValue.prototype);
  CSSTranslate.prototype.constructor = CSSTranslate;
  defGet(CSSTranslate.prototype, 'x', function () { return this.__x; });
  defGet(CSSTranslate.prototype, 'y', function () { return this.__y; });
  defGet(CSSTranslate.prototype, 'z', function () { return this.__z; });
  defGet(CSSTranslate.prototype, 'is2D', function () { return this.__z === null; });
  defMethod(CSSTranslate.prototype, 'toString', function () {
    return this.__z !== null ? 'translate3d(' + String(this.__x) + ', ' + String(this.__y) + ', ' + String(this.__z) + ')' : 'translate(' + String(this.__x) + ', ' + String(this.__y) + ')';
  });
  function CSSRotate(angle, x, y, z) {
    if (!(this instanceof CSSRotate)) throw new TypeError("Failed to construct 'CSSRotate'");
    if (arguments.length < 1) throw new TypeError('CSSRotate requires an angle');
    this.__angle = typedAngleish(angle);
    this.__x = x === undefined ? new CSSUnitValue(0, 'number') : typedNumberish(x);
    this.__y = y === undefined ? new CSSUnitValue(0, 'number') : typedNumberish(y);
    this.__z = z === undefined ? new CSSUnitValue(1, 'number') : typedNumberish(z);
    this.__axis = !!(x !== undefined || y !== undefined || z !== undefined);
  }
  CSSRotate.prototype = Object.create(CSSStyleValue.prototype);
  CSSRotate.prototype.constructor = CSSRotate;
  defGet(CSSRotate.prototype, 'angle', function () { return this.__angle; });
  defGet(CSSRotate.prototype, 'x', function () { return this.__x; });
  defGet(CSSRotate.prototype, 'y', function () { return this.__y; });
  defGet(CSSRotate.prototype, 'z', function () { return this.__z; });
  defGet(CSSRotate.prototype, 'is2D', function () { return Number(this.__x.value) === 0 && Number(this.__y.value) === 0; });
  defMethod(CSSRotate.prototype, 'toString', function () {
    if (!this.__axis) return 'rotate(' + String(this.__angle) + ')';
    if (Number(this.__x.value) === 0 && Number(this.__y.value) === 0 && Number(this.__z.value) === 1) return 'rotate(' + String(this.__angle) + ')';
    return 'rotate3d(' + String(this.__x.value) + ', ' + String(this.__y.value) + ', ' + String(this.__z.value) + ', ' + String(this.__angle) + ')';
  });
  function CSSScale(x, y, z) {
    if (!(this instanceof CSSScale)) throw new TypeError("Failed to construct 'CSSScale'");
    if (arguments.length < 1) throw new TypeError('CSSScale requires x');
    this.__x = typedNumberish(x);
    this.__y = y === undefined ? this.__x : typedNumberish(y);
    this.__z = z === undefined ? null : typedNumberish(z);
  }
  CSSScale.prototype = Object.create(CSSStyleValue.prototype);
  CSSScale.prototype.constructor = CSSScale;
  defGet(CSSScale.prototype, 'x', function () { return this.__x; });
  defGet(CSSScale.prototype, 'y', function () { return this.__y; });
  defGet(CSSScale.prototype, 'z', function () { return this.__z; });
  defGet(CSSScale.prototype, 'is2D', function () { return this.__z === null; });
  defMethod(CSSScale.prototype, 'toString', function () {
    return this.__z !== null ? 'scale3d(' + String(this.__x) + ', ' + String(this.__y) + ', ' + String(this.__z) + ')' : 'scale(' + String(this.__x) + ', ' + String(this.__y) + ')';
  });
  function CSSSkew(ax, ay) {
    if (!(this instanceof CSSSkew)) throw new TypeError("Failed to construct 'CSSSkew'");
    if (arguments.length < 2) throw new TypeError('CSSSkew requires ax and ay');
    this.__ax = typedAngleish(ax); this.__ay = typedAngleish(ay);
  }
  CSSSkew.prototype = Object.create(CSSStyleValue.prototype);
  CSSSkew.prototype.constructor = CSSSkew;
  defGet(CSSSkew.prototype, 'ax', function () { return this.__ax; });
  defGet(CSSSkew.prototype, 'ay', function () { return this.__ay; });
  defGet(CSSSkew.prototype, 'is2D', function () { return true; });
  defMethod(CSSSkew.prototype, 'toString', function () { return 'skew(' + String(this.__ax) + ', ' + String(this.__ay) + ')'; });
  function CSSSkewX(ax) {
    if (!(this instanceof CSSSkewX)) throw new TypeError("Failed to construct 'CSSSkewX'");
    if (arguments.length < 1) throw new TypeError('CSSSkewX requires ax');
    this.__ax = typedAngleish(ax);
  }
  CSSSkewX.prototype = Object.create(CSSStyleValue.prototype); CSSSkewX.prototype.constructor = CSSSkewX;
  defGet(CSSSkewX.prototype, 'ax', function () { return this.__ax; });
  defGet(CSSSkewX.prototype, 'is2D', function () { return true; });
  defMethod(CSSSkewX.prototype, 'toString', function () { return 'skewX(' + String(this.__ax) + ')'; });
  function CSSSkewY(ay) {
    if (!(this instanceof CSSSkewY)) throw new TypeError("Failed to construct 'CSSSkewY'");
    if (arguments.length < 1) throw new TypeError('CSSSkewY requires ay');
    this.__ay = typedAngleish(ay);
  }
  CSSSkewY.prototype = Object.create(CSSStyleValue.prototype); CSSSkewY.prototype.constructor = CSSSkewY;
  defGet(CSSSkewY.prototype, 'ay', function () { return this.__ay; });
  defGet(CSSSkewY.prototype, 'is2D', function () { return true; });
  defMethod(CSSSkewY.prototype, 'toString', function () { return 'skewY(' + String(this.__ay) + ')'; });
  function CSSPerspective(length) {
    if (!(this instanceof CSSPerspective)) throw new TypeError("Failed to construct 'CSSPerspective'");
    if (arguments.length < 1) throw new TypeError('CSSPerspective requires a length');
    this.__length = typedLengthish(length, 'px');
  }
  CSSPerspective.prototype = Object.create(CSSStyleValue.prototype); CSSPerspective.prototype.constructor = CSSPerspective;
  defGet(CSSPerspective.prototype, 'length', function () { return this.__length; });
  defGet(CSSPerspective.prototype, 'is2D', function () { return false; });
  defMethod(CSSPerspective.prototype, 'toString', function () { return 'perspective(' + String(this.__length) + ')'; });
  function DOMMatrixReadOnly(init) {
    if (!(this instanceof DOMMatrixReadOnly)) throw new TypeError("Failed to construct 'DOMMatrixReadOnly'");
    var vals = [1, 0, 0, 1, 0, 0];
    if (init && typeof init.length === 'number') {
      if (init.length === 16) vals = [init[0], init[1], init[4], init[5], init[12], init[13]];
      else if (init.length >= 6) vals = init.slice(0, 6);
    } else if (init && typeof init === 'object') {
      vals = [init.a !== undefined ? Number(init.a) : 1, init.b !== undefined ? Number(init.b) : 0,
        init.c !== undefined ? Number(init.c) : 0, init.d !== undefined ? Number(init.d) : 1,
        init.e !== undefined ? Number(init.e) : 0, init.f !== undefined ? Number(init.f) : 0];
    }
    this.a = vals[0]; this.b = vals[1]; this.c = vals[2]; this.d = vals[3]; this.e = vals[4]; this.f = vals[5];
    this.m11 = this.a; this.m12 = this.b; this.m21 = this.c; this.m22 = this.d; this.m41 = this.e; this.m42 = this.f;
  }
  defGet(DOMMatrixReadOnly.prototype, 'is2D', function () { return true; });
  defMethod(DOMMatrixReadOnly.prototype, 'toString', function () {
    return 'matrix(' + [this.a, this.b, this.c, this.d, this.e, this.f].join(', ') + ')';
  });
  function DOMMatrix(init) {
    if (!(this instanceof DOMMatrix)) throw new TypeError("Failed to construct 'DOMMatrix'");
    DOMMatrixReadOnly.call(this, init);
  }
  DOMMatrix.prototype = Object.create(DOMMatrixReadOnly.prototype); DOMMatrix.prototype.constructor = DOMMatrix;
  function CSSMatrixComponent(matrix, options) {
    if (!(this instanceof CSSMatrixComponent)) throw new TypeError("Failed to construct 'CSSMatrixComponent'");
    if (arguments.length < 1) throw new TypeError('CSSMatrixComponent requires a matrix');
    var vals = [1, 0, 0, 1, 0, 0];
    if (matrix && typeof matrix.length === 'number') {
      if (matrix.length === 16) vals = [matrix[0], matrix[1], matrix[4], matrix[5], matrix[12], matrix[13]];
      else if (matrix.length >= 6) vals = matrix.slice(0, 6);
    } else if (matrix && typeof matrix === 'object') {
      vals = [Number(matrix.a !== undefined ? matrix.a : 1) || 0, Number(matrix.b !== undefined ? matrix.b : 0) || 0,
        Number(matrix.c !== undefined ? matrix.c : 0) || 0, Number(matrix.d !== undefined ? matrix.d : 1) || 0,
        Number(matrix.e !== undefined ? matrix.e : 0) || 0, Number(matrix.f !== undefined ? matrix.f : 0) || 0];
    }
    this.__matrix = vals;
    this.__is2D = !(options && options.is2D === false);
  }
  CSSMatrixComponent.prototype = Object.create(CSSStyleValue.prototype); CSSMatrixComponent.prototype.constructor = CSSMatrixComponent;
  defGet(CSSMatrixComponent.prototype, 'matrix', function () { return new DOMMatrixReadOnly(this.__matrix); });
  defGet(CSSMatrixComponent.prototype, 'is2D', function () { return this.__is2D; });
  defMethod(CSSMatrixComponent.prototype, 'toString', function () { return 'matrix(' + this.__matrix.join(', ') + ')'; });
  function CSSTransformValue(transforms) {
    if (!(this instanceof CSSTransformValue)) throw new TypeError("Failed to construct 'CSSTransformValue'");
    var src = transforms === undefined ? [] : transforms;
    if (!src || typeof src.length !== 'number') throw new TypeError('CSSTransformValue requires a sequence');
    this.__values = [];
    for (var i = 0; i < src.length; i++) {
      if (!(src[i] instanceof CSSStyleValue)) throw new TypeError('CSSTransformValue members must be CSSStyleValue objects');
      this.__values.push(src[i]);
      Object.defineProperty(this, String(i), { value: src[i], enumerable: true, configurable: true });
    }
  }
  CSSTransformValue.prototype = Object.create(CSSStyleValue.prototype); CSSTransformValue.prototype.constructor = CSSTransformValue;
  defGet(CSSTransformValue.prototype, 'length', function () { return this.__values.length; });
  defGet(CSSTransformValue.prototype, 'is2D', function () { for (var i = 0; i < this.__values.length; i++) if (this.__values[i].is2D === false) return false; return true; });
  defMethod(CSSTransformValue.prototype, 'toString', function () {
    var out = []; for (var i = 0; i < this.__values.length; i++) out.push(String(this.__values[i])); return out.join(' ');
  });
  defMethod(CSSTransformValue.prototype, 'toMatrix', function () {
    var a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    function mul(a2, b2, c2, d2, e2, f2) {
      var na = a * a2 + c * b2, nb = b * a2 + d * b2, nc = a * c2 + c * d2;
      var nd = b * c2 + d * d2, ne = a * e2 + c * f2 + e, nf = b * e2 + d * f2 + f;
      a = na; b = nb; c = nc; d = nd; e = ne; f = nf;
    }
    for (var i = 0; i < this.__values.length; i++) {
      var v = this.__values[i];
      if (v instanceof CSSTranslate) {
        mul(1, 0, 0, 1, Number(v.x.value) || 0, Number(v.y.value) || 0);
      } else if (v instanceof CSSRotate) {
        var deg = v.angle.unit === 'deg' ? v.angle.value : (v.angle.unit === 'rad' ? v.angle.value * 180 / Math.PI : (v.angle.unit === 'turn' ? v.angle.value * 360 : v.angle.value * 0.9));
        var rad = deg * Math.PI / 180, cs = Math.cos(rad), sn = Math.sin(rad);
        mul(cs, sn, -sn, cs, 0, 0);
      } else if (v instanceof CSSScale) {
        mul(Number(v.x.value) || 0, 0, 0, Number(v.y.value) || 0, 0, 0);
      } else if (v instanceof CSSSkew) {
        mul(1, 0, Math.tan((Number(v.ax.value) || 0) * Math.PI / 180), 1, 0, 0);
      } else if (v instanceof CSSMatrixComponent) {
        var m = v.__matrix; mul(m[0], m[1], m[2], m[3], m[4], m[5]);
      }
    }
    return new DOMMatrixReadOnly([a, b, c, d, e, f]);
  });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) CSSTransformValue.prototype[Symbol.iterator] = function () { return this.__values[Symbol.iterator](); };
  function splitTypedTransformFunctions(text) {
    var out = [], s = String(text), i = 0;
    while (i < s.length) {
      while (i < s.length && /\s/.test(s.charAt(i))) i++;
      if (i >= s.length) break;
      var start = i, depth = 0, quote = '';
      while (i < s.length) {
        var c = s.charAt(i);
        if (quote) { if (c === quote && s.charAt(i - 1) !== '\\') quote = ''; i++; continue; }
        if (c === '"' || c === "'") { quote = c; i++; continue; }
        if (c === '(') depth++;
        else if (c === ')') { depth--; if (depth === 0) { i++; break; } }
        i++;
      }
      var part = s.slice(start, i).trim();
      if (part) out.push(part);
    }
    return out;
  }
  function typedAngleDeg(v) {
    var n = Number(v.value) || 0;
    if (v.unit === 'rad') return n * 180 / Math.PI;
    if (v.unit === 'turn') return n * 360;
    if (v.unit === 'grad') return n * 0.9;
    return n;
  }
  function parseTypedTransformOne(part) {
    var s = String(part).trim();
    var m = /^([a-zA-Z0-9]+)\s*\(([\s\S]*)\)$/.exec(s);
    if (!m) return null;
    var fn = m[1].toLowerCase(), args = [], cur = '', depth = 0, quote = '';
    var body = m[2];
    for (var i = 0; i < body.length; i++) {
      var c = body.charAt(i);
      if (quote) { cur += c; if (c === quote && body.charAt(i - 1) !== '\\') quote = ''; continue; }
      if (c === '"' || c === "'") { quote = c; cur += c; continue; }
      if (c === '(') depth++;
      else if (c === ')') depth--;
      if ((c === ',' || /\s/.test(c)) && depth === 0) {
        if (cur.trim()) { args.push(cur.trim()); cur = ''; }
        continue;
      }
      cur += c;
    }
    if (cur.trim() || args.length) args.push(cur.trim());
    function coord(txt, fallbackUnit, fallbackVal) {
      if (txt === undefined || txt === '') return new CSSUnitValue(fallbackVal, fallbackUnit);
      var u = parseTypedUnitValue(txt);
      if (u) return u;
      if (/^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(txt)) return new CSSUnitValue(Number(txt), fallbackUnit);
      throw new TypeError('Invalid transform argument: ' + txt);
    }
    try {
      if (fn === 'translate') return new CSSTranslate(coord(args[0], 'px', 0), coord(args[1], 'px', 0));
      if (fn === 'translatex') return new CSSTranslate(coord(args[0], 'px', 0), new CSSUnitValue(0, 'px'));
      if (fn === 'translatey') return new CSSTranslate(new CSSUnitValue(0, 'px'), coord(args[0], 'px', 0));
      if (fn === 'translatez') return new CSSTranslate(new CSSUnitValue(0, 'px'), new CSSUnitValue(0, 'px'), coord(args[0], 'px', 0));
      if (fn === 'translate3d') return new CSSTranslate(coord(args[0], 'px', 0), coord(args[1], 'px', 0), coord(args[2], 'px', 0));
      var angle = function (txt) { var v = parseTypedUnitValue(txt || '0deg'); if (!v) v = new CSSUnitValue(Number(txt || 0), 'deg'); return v; };
      if (fn === 'rotate') return new CSSRotate(angle(args[0]));
      if (fn === 'rotatez') return new CSSRotate(angle(args[0]));
      if (fn === 'rotatex') return new CSSRotate(angle(args[0]), 1, 0, 0);
      if (fn === 'rotatey') return new CSSRotate(angle(args[0]), 0, 1, 0);
      if (fn === 'rotate3d') return new CSSRotate(angle(args[3]), coord(args[0], 'number', 0), coord(args[1], 'number', 0), coord(args[2], 'number', 1));
      if (fn === 'scale') { var sx = coord(args[0], 'number', 1); return new CSSScale(sx, args[1] !== undefined ? coord(args[1], 'number', 1) : sx); }
      if (fn === 'scalex') return new CSSScale(coord(args[0], 'number', 1), new CSSUnitValue(1, 'number'));
      if (fn === 'scaley') return new CSSScale(new CSSUnitValue(1, 'number'), coord(args[0], 'number', 1));
      if (fn === 'scalez') return new CSSScale(new CSSUnitValue(1, 'number'), new CSSUnitValue(1, 'number'), coord(args[0], 'number', 1));
      if (fn === 'scale3d') return new CSSScale(coord(args[0], 'number', 1), coord(args[1], 'number', 1), coord(args[2], 'number', 1));
      if (fn === 'skew') return new CSSSkew(angle(args[0]), angle(args[1] !== undefined ? args[1] : '0deg'));
      if (fn === 'skewx') return new CSSSkewX(angle(args[0]));
      if (fn === 'skewy') return new CSSSkewY(angle(args[0]));
      if (fn === 'perspective') return new CSSPerspective(coord(args[0], 'px', 0));
      if (fn === 'matrix') {
        if (args.length !== 6) return null;
        var mv = []; for (var a = 0; a < 6; a++) mv.push(Number(args[a]));
        return new CSSMatrixComponent(mv, { is2D: true });
      }
      if (fn === 'matrix3d') {
        if (args.length !== 16) return null;
        var m3 = []; for (var b = 0; b < 16; b++) m3.push(Number(args[b]));
        return new CSSMatrixComponent(m3, { is2D: false });
      }
    } catch (e) { return null; }
    return null;
  }
  function parseTypedTransformValue(text) {
    var s = String(text).trim();
    if (s.toLowerCase() === 'none') return new CSSTransformValue([]);
    var parts = splitTypedTransformFunctions(s), vals = [];
    for (var i = 0; i < parts.length; i++) {
      var one = parseTypedTransformOne(parts[i]);
      if (!one) return null;
      vals.push(one);
    }
    return vals.length ? new CSSTransformValue(vals) : null;
  }
  function parseTypedUrlValue(text) {
    var m = /^url\(\s*(?:(["'])([\s\S]*?)\1|([^)]*?))\s*\)$/i.exec(String(text).trim());
    if (!m) return null;
    var u = m[2] !== undefined ? m[2] : m[3].trim();
    try { return new CSSURLImageValue(u); } catch (e) { return null; }
  }
  function parseTypedColorValue(text, prop) {
    var s = String(text).trim();
    var head = s.toLowerCase();
    var isFn = /^(?:#(?:[0-9a-f]{3,4}|[0-9a-f]{6}|[0-9a-f]{8})|(?:rgb|rgba|hsl|hsla|hwb|lab|lch|oklab|oklch|color|color-mix|light-dark|device-cmyk|contrast-color)\(|currentcolor$)/i.test(s);
    if (!isFn && /^(?:color|background-color|border-color|outline-color|text-decoration-color|fill|stroke)$/.test(prop || '') && /^[a-z]+$/i.test(s) && s.toLowerCase() !== 'transparent') {
      if (/^(?:inherit|initial|unset|revert|revert-layer|none|auto|currentcolor)$/i.test(s)) return null;
      try { return new CSSColorValue(s); } catch (e) { return null; }
    }
    if (!isFn) return null;
    try { return new CSSColorValue(s); } catch (e) { return null; }
  }
  function parseTypedPositionValue(text) {
    var parts = String(text).trim().split(/\s+/);
    if (parts.length !== 2 && parts.length !== 1) return null;
    function coord(t) {
      var v = parseTypedUnitValue(t);
      if (v) return v;
      if (/^[+-]?(?:\d+\.?\d*|\.\d+)$/.test(t)) return new CSSUnitValue(Number(t), 'px');
      return null;
    }
    var x = coord(parts[0]), y = parts.length === 2 ? coord(parts[1]) : new CSSUnitValue(0, 'px');
    if (!x || !y) return null;
    try { return new CSSPositionValue(x, y); } catch (e) { return null; }
  }
  function makeTypedStyleValue(text, prop) {
    text = String(text).trim();
    if (!text) return undefined;
    var num = parseTypedUnitValue(text);
    if (num) return num;
    var math = parseTypedMathValue(text);
    if (math) return math;
    var varr = parseTypedVariableValue(text);
    if (varr) return varr;
    if (prop === 'transform' || prop === '-webkit-transform' || /^(?:translate|rotate|scale|skew|matrix|perspective|translate3d|scale3d|rotate3d|matrix3d)\s*\(/i.test(text)) {
      var tv = parseTypedTransformValue(text);
      if (tv) return tv;
    }
    var imgv = parseTypedUrlValue(text);
    if (imgv) return imgv;
    var colv = parseTypedColorValue(text, prop || '');
    if (colv) return colv;
    if (prop === 'position' || prop === 'object-position' || prop === 'background-position' || /^[+-]?(?:\d+\.?\d*|\.\d+)(?:[a-zA-Z%]+)?\s+[+-]?(?:\d+\.?\d*|\.\d+)(?:[a-zA-Z%]+)?$/.test(text)) {
      var posv = parseTypedPositionValue(text);
      if (posv) return posv;
    }
    if (/^-?[a-zA-Z_][\w-]*$/.test(text)) return new CSSKeywordValue(text);
    var v = new CSSStyleValue(); v.__text = text; return v;
  }
  function StylePropertyMap(kind, decl, el) {
    this.__kind = kind;
    this.__decl = decl || null;
    this.__el = el || null;
  }
  function elementStyleDecl(el) {
    if (!el) return null;
    if (el.style) return el.style;
    if (!el.__styleObj) {
      Object.defineProperty(el, '__styleObj', { value: new CSSStyleDeclaration(el.__id), writable: false, enumerable: false, configurable: false });
    }
    return el.__styleObj;
  }
  function styleMapDecl(map) {
    if (map.__kind === 'attribute') return elementStyleDecl(map.__el) || map.__decl;
    if (map.__el) return document.getComputedStyle(map.__el);
    return map.__decl;
  }
  function styleValueText(v) {
    return (v !== null && v !== undefined && typeof v.toString === 'function') ? String(v) : String(v);
  }
  function styleMapReadOnly(map) {
    if (map.__kind !== 'attribute') throw domError('NoModificationAllowedError', 'Computed style maps are read-only');
  }
  defMethod(StylePropertyMap.prototype, 'get', function (prop) {
    var d = styleMapDecl(this);
    if (!d) return undefined;
    var name = String(prop);
    var v = d.getPropertyValue(name);
    if (v === '' || v === null || v === undefined) return undefined;
    return makeTypedStyleValue(v, name.toLowerCase());
  });
  defMethod(StylePropertyMap.prototype, 'getAll', function (prop) {
    var v = this.get(prop);
    return v === undefined ? [] : [v];
  });
  defMethod(StylePropertyMap.prototype, 'has', function (prop) { return this.get(prop) !== undefined; });
  defMethod(StylePropertyMap.prototype, 'set', function (prop, value) {
    styleMapReadOnly(this);
    var d = styleMapDecl(this);
    if (!d) return;
    d.setProperty(String(prop), value === null || value === undefined ? '' : styleValueText(value), '');
  });
  defMethod(StylePropertyMap.prototype, 'append', function (prop, value) {
    styleMapReadOnly(this);
    var d = styleMapDecl(this);
    if (!d) return;
    var name = String(prop), text = value === null || value === undefined ? '' : styleValueText(value);
    var old = d.getPropertyValue(name);
    d.setProperty(name, old ? old + ', ' + text : text, '');
  });
  defMethod(StylePropertyMap.prototype, 'delete', function (prop) {
    styleMapReadOnly(this);
    var d = styleMapDecl(this);
    if (!d) return false;
    return d.removeProperty(String(prop)) !== '';
  });
  defMethod(StylePropertyMap.prototype, 'clear', function () {
    styleMapReadOnly(this);
    var d = styleMapDecl(this);
    if (d) d.cssText = '';
  });
  defGet(StylePropertyMap.prototype, 'size', function () {
    var d = styleMapDecl(this);
    return d ? Number(d.length) || 0 : 0;
  });
  function styleMapNames(map) {
    var d = styleMapDecl(map), out = [], n = d ? Number(d.length) || 0 : 0;
    for (var i = 0; i < n; i++) {
      var name = d.item ? d.item(i) : '';
      if (name) out.push(String(name));
    }
    return out;
  }
  defMethod(StylePropertyMap.prototype, 'keys', function () { return styleMapNames(this); });
  defMethod(StylePropertyMap.prototype, 'values', function () {
    var names = styleMapNames(this), out = [];
    for (var i = 0; i < names.length; i++) {
      var v = this.get(names[i]);
      if (v !== undefined) out.push(v);
    }
    return out;
  });
  defMethod(StylePropertyMap.prototype, 'entries', function () {
    var names = styleMapNames(this), out = [];
    for (var i = 0; i < names.length; i++) {
      var v = this.get(names[i]);
      if (v !== undefined) out.push([names[i], v]);
    }
    return out;
  });
  defMethod(StylePropertyMap.prototype, 'forEach', function (fn, thisArg) {
    var e = this.entries();
    for (var i = 0; i < e.length; i++) fn.call(thisArg, e[i][1], e[i][0], this);
  });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) {
    StylePropertyMap.prototype[Symbol.iterator] = StylePropertyMap.prototype.entries;
  }
  defGet(ElementProto, 'attributeStyleMap', function () {
    if (!this.__attrStyleMap) {
      Object.defineProperty(this, '__attrStyleMap', { value: new StylePropertyMap('attribute', null, this), writable: false, enumerable: false, configurable: false });
    }
    return this.__attrStyleMap;
  });
  defMethod(ElementProto, 'computedStyleMap', function () {
    return new StylePropertyMap('computed', document.getComputedStyle(this), this);
  });

  // ---------------------------------------------------------- Web Animations
  var animationList = [];
  var animationStyleState = new Map();
  var animationTimerId = 0;
  var animationNowMs = function () { return Number(H('now_ms')) || 0; };
  var documentTimeline = {};
  defGet(documentTimeline, 'currentTime', function () { return animationNowMs(); });
  function viewportDims() {
    var m = readScrollMetrics();
    var vw = m.vw > 0 ? m.vw : (Number(H('viewport', 0)) || 0);
    var vh = m.vh > 0 ? m.vh : (Number(H('viewport', 1)) || 0);
    return { vw: vw, vh: vh, contentH: m.contentH, contentW: m.contentW || vw, scrollX: m.x, scrollY: m.y };
  }
  function timelineAxisIsHorizontal(axis) {
    var a = String(axis || 'block').toLowerCase();
    return a === 'x' || a === 'inline';
  }
  function ScrollTimeline(options) {
    if (!(this instanceof ScrollTimeline)) throw new TypeError("Failed to construct 'ScrollTimeline'");
    options = options || {};
    this.source = options.source !== undefined ? options.source : null;
    this.axis = options.axis !== undefined ? String(options.axis) : 'block';
    if (['block','inline','x','y'].indexOf(this.axis.toLowerCase()) < 0) throw new TypeError('Invalid ScrollTimeline axis');
    this.__isScrollTimeline = true;
    this.__isViewTimeline = false;
  }
  defGet(ScrollTimeline.prototype, 'currentTime', function () {
    var g = scrollTimelineGeometry(this);
    return g.offset;
  });
  defGet(ScrollTimeline.prototype, 'progress', function () {
    return scrollTimelineProgress(this);
  });
  function ViewTimeline(options) {
    if (!(this instanceof ViewTimeline)) throw new TypeError("Failed to construct 'ViewTimeline'");
    options = options || {};
    this.subject = options.subject !== undefined ? options.subject : null;
    this.axis = options.axis !== undefined ? String(options.axis) : 'block';
    if (['block','inline','x','y'].indexOf(this.axis.toLowerCase()) < 0) throw new TypeError('Invalid ViewTimeline axis');
    this.inset = options.inset !== undefined ? String(options.inset) : 'auto';
    this.__isScrollTimeline = true;
    this.__isViewTimeline = true;
  }
  defGet(ViewTimeline.prototype, 'currentTime', function () { return viewTimelineProgress(this) * 1000; });
  defGet(ViewTimeline.prototype, 'progress', function () { return viewTimelineProgress(this); });
  function scrollTimelineGeometry(tl) {
    var horiz = timelineAxisIsHorizontal(tl.axis);
    var vp = viewportDims();
    var src = tl.source;
    if (src && typeof src === 'object' && typeof src.__id === 'number' && H('type', src.__id) === 1) {
      var m = layoutMetrics(src.__id);
      var clientW = Number(m[2]) || 0, clientH = Number(m[3]) || 0;
      var maxX = Math.max(0, (Number(m[6]) || 0) - clientW);
      var maxY = Math.max(0, (Number(m[7]) || 0) - clientH);
      if (horiz) return { offset: Number(m[4]) || 0, range: maxX, viewport: vp, horizontal: true };
      return { offset: Number(m[5]) || 0, range: maxY, viewport: vp, horizontal: false };
    }
    if (horiz) {
      var hrange = vp.contentW > 0 ? Math.max(0, vp.contentW - vp.vw) : 0;
      return { offset: vp.scrollX, range: hrange, viewport: vp, horizontal: true };
    }
    var range = vp.contentH > 0 ? Math.max(0, vp.contentH - vp.vh) : 0;
    return { offset: vp.scrollY, range: range, viewport: vp, horizontal: false };
  }
  function scrollTimelineProgress(tl) {
    var g = scrollTimelineGeometry(tl);
    if (!(g.range > 0)) return 0;
    var p = g.offset / g.range;
    if (!isFinite(p)) return 0;
    return Math.max(0, Math.min(1, p));
  }
  function parseTimelineInset(tl, vw, vh) {
    var horiz = timelineAxisIsHorizontal(tl.axis);
    var dim = horiz ? vw : vh;
    var s = String(tl.inset === undefined ? 'auto' : tl.inset).trim().toLowerCase();
    if (!s || s === 'auto') return [0, 0];
    var toks = s.split(/\s+/), vals = [];
    for (var i = 0; i < toks.length && i < 2; i++) {
      if (toks[i] === 'auto') { vals.push(0); continue; }
      var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(%|px|em|rem)?$/.exec(toks[i]);
      if (!m) { vals.push(0); continue; }
      var n = Number(m[1]) || 0, u = m[2] || 'px';
      if (u === '%') vals.push(n * dim / 100);
      else if (u === 'em' || u === 'rem') vals.push(n * 16);
      else vals.push(n);
    }
    if (!vals.length) return [0, 0];
    if (vals.length === 1) return [vals[0], vals[0]];
    return [vals[0], vals[1]];
  }
  function viewTimelineGeometry(tl) {
    var subj = tl.subject;
    if (!subj || typeof subj.__id !== 'number') return null;
    var m = layoutMetrics(subj.__id);
    var vp = viewportDims();
    var horiz = timelineAxisIsHorizontal(tl.axis);
    var vw = vp.vw > 0 ? vp.vw : 1, vh = vp.vh > 0 ? vp.vh : 1;
    var dim = horiz ? vw : vh;
    var pos = horiz ? (Number(m[0]) || 0) : (Number(m[1]) || 0);
    var size = Math.max(1, horiz ? (Number(m[2]) || 0) : (Number(m[3]) || 0));
    var ins = parseTimelineInset(tl, vw, vh);
    var startInset = ins[0], endInset = ins[1];
    var usable = Math.max(1, dim - startInset - endInset);
    return { dim: dim, size: size, pos: pos, usable: usable, startInset: startInset, endInset: endInset };
  }
  function viewTimelineProgress(tl) {
    var g = viewTimelineGeometry(tl);
    if (!g) return 0;
    var p = (g.dim - g.endInset - g.pos) / (g.usable + g.size);
    if (!isFinite(p)) return 0;
    return Math.max(0, Math.min(1, p));
  }
  function parseAnimationRangeBoundary(tl, text, isEnd) {
    var s = String(text === undefined || text === null ? 'normal' : text).trim().toLowerCase();
    if (!s || s === 'normal' || s === 'auto') {
      if (tl && tl.__isViewTimeline) return isEnd ? 1 : 0;
      return isEnd ? 1 : 0;
    }
    var toks = s.split(/\s+/);
    var phase = '';
    var pct = null;
    for (var i = 0; i < toks.length; i++) {
      var t = toks[i];
      if (t === 'cover' || t === 'contain' || t === 'entry' || t === 'exit') phase = t;
      else if (t.charAt(t.length - 1) === '%') { var n = Number(t.slice(0, -1)); if (isFinite(n)) pct = n; }
      else if (/^[+-]?(?:\d+\.?\d*|\.\d+)px$/.test(t)) { var px = Number(t.slice(0, -2)); var vp = viewportDims(); var dim = timelineAxisIsHorizontal(tl ? tl.axis : 'block') ? (vp.vw || 1) : (vp.vh || 1); pct = px * 100 / Math.max(1, dim); }
    }
    if (pct === null) pct = 0;
    pct = Math.max(0, Math.min(100, pct));
    if (!tl) return pct / 100;
    if (!tl.__isViewTimeline) return pct / 100;
    var g = viewTimelineGeometry(tl);
    if (!g) return pct / 100;
    var entryEnd = Math.max(0, Math.min(1, g.size / (g.dim + g.size)));
    var containEnd = Math.max(entryEnd, Math.min(1, g.dim / (g.dim + g.size)));
    var lo = 0, hi = 1;
    if (phase === 'entry') { lo = 0; hi = entryEnd; }
    else if (phase === 'contain') { lo = entryEnd; hi = containEnd; }
    else if (phase === 'exit') { lo = containEnd; hi = 1; }
    return Math.max(0, Math.min(1, lo + (hi - lo) * pct / 100));
  }
  function applyAnimationRange(anim, progress) {
    if (progress === null || progress === undefined) return progress;
    var start = parseAnimationRangeBoundary(anim.__timeline, anim.__rangeStart, false);
    var end = parseAnimationRangeBoundary(anim.__timeline, anim.__rangeEnd, true);
    if (!(end > start)) return progress;
    return Math.max(0, Math.min(1, (progress - start) / (end - start)));
  }
  function animationTimelineProgress(anim) {
    if (!anim || !anim.__timeline) return null;
    var p = timelineProgressOf(anim.__timeline);
    if (p === null) return null;
    return applyAnimationRange(anim, p);
  }
  function timelineProgressOf(tl) {
    if (!tl || !tl.__isScrollTimeline) return null;
    return tl.__isViewTimeline ? viewTimelineProgress(tl) : scrollTimelineProgress(tl);
  }
  function findScrollAncestor(el) {
    var p = el ? el.parentElement : null;
    while (p) {
      var ov = '';
      try { ov = String(getComputedStyle(p).getPropertyValue('overflow') || getComputedStyle(p).getPropertyValue('overflow-y') || ''); } catch (e) {}
      if (!ov) { try { ov = String(p.style.getPropertyValue('overflow') || p.style.getPropertyValue('overflow-y') || ''); } catch (e) {} }
      if (/(auto|scroll|overlay)/i.test(ov)) return p;
      p = p.parentElement;
    }
    return null;
  }
  function findNamedTimeline(name) {
    if (!name || name.indexOf('--') !== 0) return null;
    var els = [];
    try { els = document.querySelectorAll('*'); } catch (e) { return null; }
    for (var i = 0; i < els.length; i++) {
      var el = els[i], cs = null;
      try { cs = getComputedStyle(el); } catch (e) { continue; }
      if (!cs) continue;
      var sn = String(cs.getPropertyValue('scroll-timeline-name') || '');
      var vn = String(cs.getPropertyValue('view-timeline-name') || '');
      var sNames = sn.split(','), vNames = vn.split(',');
      for (var si = 0; si < sNames.length; si++) {
        if (sNames[si].trim().toLowerCase() === name) {
          var axis = String(cs.getPropertyValue('scroll-timeline-axis') || 'block').split(',')[0].trim().toLowerCase() || 'block';
          return new ScrollTimeline({ source: el, axis: axis });
        }
      }
      for (var vi = 0; vi < vNames.length; vi++) {
        if (vNames[vi].trim().toLowerCase() === name) {
          var vAxis = String(cs.getPropertyValue('view-timeline-axis') || 'block').split(',')[0].trim().toLowerCase() || 'block';
          var inset = String(cs.getPropertyValue('view-timeline-inset') || 'auto');
          return new ViewTimeline({ subject: el, axis: vAxis, inset: inset });
        }
      }
    }
    return null;
  }
  function parseCssTimelineToken(token, el) {
    var s = String(token || '').trim().toLowerCase();
    if (!s || s === 'auto' || s === 'none') return null;
    if (s.indexOf('--') === 0) return findNamedTimeline(s);
    var m = /^(scroll|view)\(([^)]*)\)$/.exec(s);
    if (!m) return null;
    var kind = m[1], args = m[2].replace(/^\s+|\s+$/g, '').split(/\s+/);
    var axis = 'block';
    for (var i = 0; i < args.length; i++) {
      var a = args[i];
      if (a === 'x' || a === 'y' || a === 'block' || a === 'inline') axis = a;
    }
    if (kind === 'view') {
      return new ViewTimeline({ subject: el, axis: axis });
    }
    var source = null;
    var argsText = m[2];
    if (argsText.indexOf('self') >= 0) source = el;
    else if (argsText.indexOf('nearest') >= 0 || argsText.trim() === '') source = findScrollAncestor(el);
    return new ScrollTimeline({ source: source, axis: axis });
  }
  var animNumberRe = /([-+]?(?:\d*\.\d+|\d+)(?:[eE][-+]?\d+)?)/g;
  function animIsFinite(v) { return typeof v === 'number' ? isFinite(v) : isFinite(Number(v)); }
  function animCubicBezier(x1, y1, x2, y2, x) {
    if (x <= 0) return 0;
    if (x >= 1) return 1;
    function sample(t, a, b) {
      var mt = 1 - t;
      return 3 * mt * mt * t * a + 3 * mt * t * t * b + t * t * t;
    }
    var lo = 0, hi = 1;
    for (var i = 0; i < 28; i++) {
      var mid = (lo + hi) / 2;
      if (sample(mid, x1, x2) < x) lo = mid; else hi = mid;
    }
    return sample((lo + hi) / 2, y1, y2);
  }
  function applyAnimEasing(easing, x) {
    if (x <= 0) x = 0;
    if (x >= 1) x = 1;
    var e = String(easing || 'linear').trim().toLowerCase();
    if (e === 'linear') return x;
    if (e === 'ease') return animCubicBezier(0.25, 0.1, 0.25, 1, x);
    if (e === 'ease-in') return animCubicBezier(0.42, 0, 1, 1, x);
    if (e === 'ease-out') return animCubicBezier(0, 0, 0.58, 1, x);
    if (e === 'ease-in-out') return animCubicBezier(0.42, 0, 0.58, 1, x);
    if (e === 'step-start') return 1;
    if (e === 'step-end') return x >= 1 ? 1 : 0;
    var m = /^cubic-bezier\(([^)]+)\)$/.exec(e);
    if (m) {
      var p = m[1].split(',');
      if (p.length === 4) return animCubicBezier(Number(p[0]), Number(p[1]), Number(p[2]), Number(p[3]), x);
    }
    m = /^steps\(\s*(\d+)\s*(?:,\s*([a-z-]+)\s*)?\)$/.exec(e);
    if (m) {
      var n = Math.max(1, parseInt(m[1], 10) || 1);
      var pos = (m[2] || 'end').toLowerCase();
      if (pos === 'start') pos = 'jump-start';
      if (pos === 'end') pos = 'jump-end';
      if (pos === 'jump-start') return Math.min(1, Math.floor(x * n) + 1) / n;
      if (pos === 'jump-both') return Math.min(1, Math.floor(x * n) + 1) / (n + 1);
      if (pos === 'jump-none') { if (n === 1) return x >= 1 ? 1 : 0; return Math.min(n - 1, Math.floor(x * n)) / (n - 1); }
      return Math.floor(x * n) / n;
    }
    return x;
  }
  function parseAnimColor(text) {
    var s = String(text).trim();
    var m = /^#([0-9a-f]{3})$/i.exec(s);
    if (m) return { r: parseInt(m[1].charAt(0) + m[1].charAt(0), 16), g: parseInt(m[1].charAt(1) + m[1].charAt(1), 16), b: parseInt(m[1].charAt(2) + m[1].charAt(2), 16), a: 1 };
    m = /^#([0-9a-f]{6})$/i.exec(s);
    if (m) return { r: parseInt(m[1].slice(0, 2), 16), g: parseInt(m[1].slice(2, 4), 16), b: parseInt(m[1].slice(4, 6), 16), a: 1 };
    m = /^rgba?\(([^)]+)\)$/i.exec(s);
    if (m) {
      var parts = m[1].replace(/\//g, ' ').split(/[\s,]+/), nums = [];
      for (var i = 0; i < parts.length; i++) {
        if (!parts[i]) continue;
        if (parts[i].charAt(parts[i].length - 1) === '%') nums.push(Number(parts[i].slice(0, -1)) * 255 / 100);
        else nums.push(Number(parts[i]));
      }
      if (nums.length >= 3 && isFinite(nums[0]) && isFinite(nums[1]) && isFinite(nums[2])) {
        return { r: nums[0], g: nums[1], b: nums[2], a: nums.length > 3 && isFinite(nums[3]) ? nums[3] : 1 };
      }
    }
    return null;
  }
  function animFormatNumber(v) {
    var r = Math.round(v * 100000) / 100000;
    return String(r === 0 ? 0 : r);
  }
  function interpolateCssValue(a, b, t) {
    a = String(a); b = String(b);
    if (a === b) return a;
    var ca = parseAnimColor(a), cb = parseAnimColor(b);
    if (ca && cb) {
      var r = ca.r + (cb.r - ca.r) * t, g = ca.g + (cb.g - ca.g) * t, bl = ca.b + (cb.b - ca.b) * t;
      var al = ca.a + (cb.a - ca.a) * t;
      r = Math.round(r); g = Math.round(g); bl = Math.round(bl);
      if (al < 0.999) return 'rgba(' + r + ', ' + g + ', ' + bl + ', ' + animFormatNumber(al) + ')';
      return 'rgb(' + r + ', ' + g + ', ' + bl + ')';
    }
    var pa = a.split(animNumberRe), pb = b.split(animNumberRe);
    if (pa.length === pb.length) {
      var same = true;
      for (var i = 0; i < pa.length; i++) {
        if (i % 2 === 0 && pa[i] !== pb[i]) { same = false; break; }
      }
      if (same) {
        var out = '';
        for (var j = 0; j < pa.length; j++) {
          if (j % 2 === 1) {
            var va = Number(pa[j]), vb = Number(pb[j]);
            if (!isFinite(va) || !isFinite(vb)) return t < 0.5 ? a : b;
            out += animFormatNumber(va + (vb - va) * t);
          } else out += pa[j];
        }
        return out;
      }
    }
    return t < 0.5 ? a : b;
  }
  function normalizeAnimTiming(options) {
    var numericDuration = null;
    if (typeof options === 'number') { numericDuration = Number(options); options = {}; }
    else options = options || {};
    var t = {};
    t.delay = options.delay !== undefined ? Number(options.delay) : 0;
    t.endDelay = options.endDelay !== undefined ? Number(options.endDelay) : 0;
    t.iterations = options.iterations !== undefined ? Number(options.iterations) : 1;
    t.iterationStart = options.iterationStart !== undefined ? Number(options.iterationStart) : 0;
    t.direction = options.direction !== undefined ? String(options.direction).toLowerCase() : 'normal';
    t.easing = options.easing !== undefined ? String(options.easing) : 'linear';
    t.fill = options.fill !== undefined ? String(options.fill).toLowerCase() : 'auto';
    t.duration = options.duration !== undefined && options.duration !== 'auto' ? Number(options.duration)
      : (numericDuration !== null ? numericDuration : 0);
    if (!isFinite(t.delay)) t.delay = 0;
    if (!isFinite(t.endDelay)) t.endDelay = 0;
    if (!(t.iterations >= 0)) t.iterations = 1;
    if (!(t.iterationStart >= 0)) t.iterationStart = 0;
    if (!(t.duration >= 0)) t.duration = 0;
    var dirs = ['normal','reverse','alternate','alternate-reverse'];
    if (dirs.indexOf(t.direction) < 0) t.direction = 'normal';
    var fills = ['auto','none','forwards','backwards','both'];
    if (fills.indexOf(t.fill) < 0) t.fill = 'auto';
    return t;
  }
  function parseKeyframesList(keyframes) {
    var frames = [];
    if (keyframes === null || keyframes === undefined) return frames;
    if (Array.isArray(keyframes)) {
      var n = keyframes.length;
      for (var i = 0; i < n; i++) {
        var entry = keyframes[i];
        if (!entry || typeof entry !== 'object') continue;
        var foo = { offset: entry.offset !== undefined ? Number(entry.offset) : (n <= 1 ? 0 : i / (n - 1)),
                    easing: entry.easing !== undefined ? String(entry.easing) : 'linear',
                    composite: entry.composite !== undefined ? String(entry.composite) : 'auto',
                    props: {}, keys: {} };
        if (!isFinite(foo.offset)) foo.offset = n <= 1 ? 0 : i / (n - 1);
        if (foo.offset < 0) foo.offset = 0; if (foo.offset > 1) foo.offset = 1;
        var ks = Object.keys(entry);
        for (var k = 0; k < ks.length; k++) {
          var key = ks[k];
          if (key === 'offset' || key === 'easing' || key === 'composite') continue;
          var css = camelToCss(key);
          foo.props[css] = String(entry[key]);
          foo.keys[css] = key;
        }
        frames.push(foo);
      }
    } else if (typeof keyframes === 'object') {
      var allKeys = Object.keys(keyframes), propKeys = [], maxLen = 0;
      var offsets = Array.isArray(keyframes.offset) ? keyframes.offset : null;
      var easings = Array.isArray(keyframes.easing) ? keyframes.easing : null;
      for (var j = 0; j < allKeys.length; j++) {
        var ky = allKeys[j];
        if (ky === 'offset' || ky === 'easing' || ky === 'composite') continue;
        propKeys.push(ky);
        var val = keyframes[ky];
        var len = Array.isArray(val) ? val.length : 1;
        if (len > maxLen) maxLen = len;
      }
      for (var idx = 0; idx < maxLen; idx++) {
        var fr = { offset: offsets && offsets[idx] !== undefined ? Number(offsets[idx]) : (maxLen <= 1 ? 0 : idx / (maxLen - 1)),
                   easing: easings && easings[idx] !== undefined ? String(easings[idx]) : 'linear',
                   composite: 'auto', props: {}, keys: {} };
        if (!isFinite(fr.offset)) fr.offset = maxLen <= 1 ? 0 : idx / (maxLen - 1);
        if (fr.offset < 0) fr.offset = 0; if (fr.offset > 1) fr.offset = 1;
        for (var pk = 0; pk < propKeys.length; pk++) {
          var name = propKeys[pk], list = keyframes[name];
          var vals = Array.isArray(list) ? list : [list];
          if (idx >= vals.length) continue;
          var cssName = camelToCss(name);
          fr.props[cssName] = String(vals[idx]);
          fr.keys[cssName] = name;
        }
        if (Object.keys(fr.props).length) frames.push(fr);
      }
    }
    // Stable sort by offset (browsers order keyframes by offset while keeping source order for ties).
    for (var a = 1; a < frames.length; a++) {
      var cur = frames[a], b = a - 1;
      while (b >= 0 && frames[b].offset > cur.offset) { frames[b + 1] = frames[b]; b--; }
      frames[b + 1] = cur;
    }
    return frames;
  }
  function KeyframeEffect(target, keyframes, options) {
    if (!(this instanceof KeyframeEffect)) throw new TypeError("Failed to construct 'KeyframeEffect'");
    if (target !== null && target !== undefined) {
      if (typeof target !== 'object' || typeof target.__id !== 'number' || H('type', target.__id) !== 1)
        throw new TypeError('KeyframeEffect target must be an Element or null');
    }
    this.target = target || null;
    this.pseudoElement = null;
    this.composite = options && options.composite ? String(options.composite) : 'replace';
    this.__keyframes = parseKeyframesList(keyframes);
    this.__timing = normalizeAnimTiming(options);
    this.__animation = null;
  }
  function effectEndTime(effect) {
    var t = effect.__timing;
    if (!isFinite(t.iterations)) return Infinity;
    var active = t.duration * t.iterations;
    return Math.max(0, t.delay + active + t.endDelay);
  }
  function effectProgress(effect, localTime) {
    var t = effect.__timing;
    if (localTime === null || localTime === undefined) return null;
    var activeDur = isFinite(t.iterations) ? t.duration * t.iterations : Infinity;
    var activeTime = localTime - t.delay;
    var phase = 'active';
    if (localTime < t.delay) phase = 'before';
    else if (activeDur !== Infinity && activeTime >= activeDur) phase = 'after';
    if (phase === 'before') {
      if (t.fill === 'backwards' || t.fill === 'both') activeTime = 0;
      else return null;
    } else if (phase === 'after') {
      if (t.fill === 'forwards' || t.fill === 'both') activeTime = activeDur;
      else return null;
    }
    var overall = 0;
    if (activeDur === 0) overall = activeTime > 0 || phase === 'after' ? 1 : 0;
    else if (activeDur === Infinity && t.duration === 0) overall = 1;
    else {
      var iterPos = activeTime / t.duration + t.iterationStart;
      if (iterPos < 0) iterPos = 0;
      var iteration = Math.floor(iterPos);
      var frac = iterPos - iteration;
      if (frac <= 0 && iterPos > 0) { frac = 1; iteration -= 1; }
      if (t.direction === 'reverse') frac = 1 - frac;
      else if (t.direction === 'alternate') { if (iteration % 2 !== 0) frac = 1 - frac; }
      else if (t.direction === 'alternate-reverse') { if (iteration % 2 === 0) frac = 1 - frac; }
      overall = frac;
    }
    return { progress: applyAnimEasing(t.easing, overall), activeTime: activeTime, phase: phase };
  }
  function keyframeValueAt(effect, prop, progress) {
    var pts = [];
    for (var i = 0; i < effect.__keyframes.length; i++) {
      var fr = effect.__keyframes[i];
      if (Object.prototype.hasOwnProperty.call(fr.props, prop)) pts.push(fr);
    }
    if (!pts.length) return undefined;
    if (progress <= pts[0].offset) return pts[0].props[prop];
    if (progress >= pts[pts.length - 1].offset) return pts[pts.length - 1].props[prop];
    for (var k = 0; k < pts.length - 1; k++) {
      var a = pts[k], b = pts[k + 1];
      if (progress >= a.offset && progress <= b.offset) {
        var span = b.offset - a.offset;
        var f = span > 0 ? (progress - a.offset) / span : 1;
        f = applyAnimEasing(a.easing || 'linear', f);
        return interpolateCssValue(a.props[prop], b.props[prop], f);
      }
    }
    return pts[pts.length - 1].props[prop];
  }
  function effectProperties(effect) {
    var seen = {}, out = [];
    for (var i = 0; i < effect.__keyframes.length; i++) {
      var ps = Object.keys(effect.__keyframes[i].props);
      for (var j = 0; j < ps.length; j++) {
        if (!Object.prototype.hasOwnProperty.call(seen, ps[j])) { seen[ps[j]] = true; out.push(ps[j]); }
      }
    }
    return out;
  }
  function effectDesiredStyles(effect, progress) {
    var props = effectProperties(effect), out = {};
    for (var i = 0; i < props.length; i++) {
      var v = keyframeValueAt(effect, props[i], progress);
      if (v !== undefined) out[props[i]] = v;
    }
    return out;
  }
  defMethod(KeyframeEffect.prototype, 'getKeyframes', function () {
    var out = [];
    for (var i = 0; i < this.__keyframes.length; i++) {
      var fr = this.__keyframes[i];
      var o = { offset: fr.offset, computedOffset: fr.offset, easing: fr.easing, composite: fr.composite };
      var ps = Object.keys(fr.props);
      for (var j = 0; j < ps.length; j++) {
        var jsKey = fr.keys[ps[j]] || ps[j];
        o[jsKey] = fr.props[ps[j]];
      }
      out.push(o);
    }
    return out;
  });
  defMethod(KeyframeEffect.prototype, 'setKeyframes', function (keyframes) { this.__keyframes = parseKeyframesList(keyframes); });
  defMethod(KeyframeEffect.prototype, 'getTiming', function () {
    var t = this.__timing;
    return { delay: t.delay, endDelay: t.endDelay, fill: t.fill, iterationStart: t.iterationStart,
             iterations: t.iterations, duration: t.duration, direction: t.direction, easing: t.easing };
  });
  defMethod(KeyframeEffect.prototype, 'updateTiming', function (options) {
    var merged = this.getTiming();
    options = options || {};
    var ks = Object.keys(options);
    for (var i = 0; i < ks.length; i++) merged[ks[i]] = options[ks[i]];
    this.__timing = normalizeAnimTiming(merged);
  });
  defMethod(KeyframeEffect.prototype, 'getComputedTiming', function () {
    var t = this.__timing, end = effectEndTime(this);
    var local = null, prog = null, iteration = null;
    if (this.__animation) {
      local = this.__animation.currentTime;
      if (local !== null) {
        var p = effectProgress(this, local);
        if (p) { prog = p.progress; iteration = p.activeTime >= 0 ? Math.floor(p.activeTime / (t.duration || 1)) : null; }
      }
    }
    return { delay: t.delay, endDelay: t.endDelay, fill: t.fill, iterationStart: t.iterationStart,
             iterations: t.iterations, duration: t.duration, direction: t.direction, easing: t.easing,
             endTime: end, activeDuration: isFinite(t.iterations) ? t.duration * t.iterations : Infinity,
             localTime: local, progress: prog, currentIteration: iteration };
  });
  function resetFinishedPromise(anim) {
    anim.__finished = new Promise(function (resolve, reject) {
      anim.__finishedResolve = resolve;
      anim.__finishedReject = reject;
    });
    anim.__finished.catch(function () {});
  }
  function cssTargetEvent(anim, type, elapsed) {
    if (!anim || !anim.__cssAnimation || !anim.__cssTargetId) return;
    var ev = new Event(type, { bubbles: true, cancelable: false });
    ev.isTrusted = true;
    ev.animationName = anim.__cssName || '';
    ev.elapsedTime = typeof elapsed === 'number' ? elapsed / 1000 : 0;
    ev.pseudoElement = '';
    dispatchToId(anim.__cssTargetId, ev);
  }
  function cssTransitionEvent(anim, type, elapsed) {
    if (!anim || !anim.__transitionProperty || !anim.__effect || !anim.__effect.target) return;
    var ev = new Event(type, { bubbles: true, cancelable: false });
    ev.isTrusted = true;
    ev.propertyName = anim.__transitionProperty;
    ev.elapsedTime = typeof elapsed === 'number' ? elapsed / 1000 : 0;
    ev.pseudoElement = '';
    dispatchToId(anim.__effect.target.__id, ev);
  }
  function animationEvent(anim, type) {
    var ev = new Event(type);
    ev.target = anim; ev.currentTarget = anim; ev.isTrusted = true;
    var handler = anim['on' + type];
    if (typeof handler === 'function') handler.call(anim, ev);
    var arr = anim.__listeners.get(String(type).toLowerCase());
    if (arr) {
      var snap = arr.slice();
      for (var i = 0; i < snap.length; i++) snap[i].call(anim, ev);
    }
    if (anim.__cssAnimation) {
      if (type === 'finish') cssTargetEvent(anim, 'animationend', anim.__currentTime || 0);
      else if (type === 'cancel') cssTargetEvent(anim, 'animationcancel', 0);
    } else if (anim.__transitionProperty) {
      if (type === 'finish') cssTransitionEvent(anim, 'transitionend', anim.__currentTime || 0);
      else if (type === 'cancel') cssTransitionEvent(anim, 'transitioncancel', 0);
    }
  }
  function Animation(effect, timeline) {
    if (!(this instanceof Animation)) throw new TypeError("Failed to construct 'Animation'");
    this.__effect = effect || null;
    if (this.__effect) this.__effect.__animation = this;
    this.__timeline = timeline || (typeof document !== 'undefined' ? document.timeline : null);
    this.__playbackRate = 1;
    this.__state = 'idle';
    this.__holdTime = null;
    this.__startTime = null;
    this.__currentTime = null;
    this.__id = '';
    this.__removed = false;
    this.__listeners = new Map();
    this.__finishedResolve = null;
    this.__finishedReject = null;
    resetFinishedPromise(this);
    this.ready = Promise.resolve(this);
    this.__inList = false;
  }
  function registerAnimation(anim) {
    if (!anim || anim.__inList) return;
    anim.__inList = true;
    animationList.push(anim);
  }
  function unregisterAnimation(anim) {
    if (!anim || !anim.__inList) return;
    anim.__inList = false;
    var i = animationList.indexOf(anim);
    if (i >= 0) animationList.splice(i, 1);
  }
  var animationProto = Animation.prototype;
  defGetSet(animationProto, 'effect', function () { return this.__effect; }, function (v) {
    if (v !== null && !(v instanceof KeyframeEffect)) throw new TypeError('effect must be a KeyframeEffect or null');
    if (this.__effect) this.__effect.__animation = null;
    this.__effect = v;
    if (v) v.__animation = this;
    applyAnimationStylesNow();
  });
  defGet(animationProto, 'timeline', function () { return this.__timeline; });
  defGetSet(animationProto, 'playbackRate', function () { return this.__playbackRate; },
    function (v) {
      var n = Number(v); if (!isFinite(n)) throw new TypeError('playbackRate must be finite');
      if (this.__state === 'running') {
        var now = animationNowMs();
        var cur = this.currentTime;
        this.__playbackRate = n;
        this.__startTime = now - cur / (n || 1);
      } else this.__playbackRate = n;
    });
  defGet(animationProto, 'playState', function () { return this.__state; });
  defGet(animationProto, 'pending', function () { return false; });
  defGet(animationProto, 'finished', function () { return this.__finished; });
  defGetSet(animationProto, 'id', function () { return this.__id; }, function (v) { this.__id = String(v); });
  defGet(animationProto, 'animationName', function () { return this.__cssName || ''; });
  defGet(animationProto, 'transitionProperty', function () { return this.__transitionProperty || ''; });
  defGetSet(animationProto, 'startTime', function () { return this.__startTime; }, function (v) {
    if (v === null || v === undefined) { this.__startTime = null; return; }
    this.__startTime = Number(v);
    if (this.__state === 'idle' || this.__state === 'paused') { this.__state = 'running'; this.__holdTime = null; registerAnimation(this); scheduleAnimationTick(); }
  });
  defGetSet(animationProto, 'currentTime', function () {
    if (this.__state === 'idle') return null;
    if (this.__timeline && this.__timeline.__isScrollTimeline) {
      var eend = this.__effect ? effectEndTime(this.__effect) : 0;
      var tp = animationTimelineProgress(this);
      if (tp !== null) return tp * (isFinite(eend) ? eend : 0);
    }
    if (this.__state === 'running' && this.__startTime !== null) return (animationNowMs() - this.__startTime) * this.__playbackRate;
    return this.__holdTime === null ? 0 : this.__holdTime;
  }, function (v) {
    if (v === null || v === undefined) { this.__holdTime = null; return; }
    var t = Number(v); if (!isFinite(t)) t = 0;
    if (this.__state === 'idle') { this.__state = 'paused'; }
    registerAnimation(this);
    if (this.__state === 'running') this.__startTime = animationNowMs() - t / (this.__playbackRate || 1);
    else this.__holdTime = t;
    this.__currentTime = t;
    applyAnimationStylesNow();
    if (this.__state === 'running') scheduleAnimationTick();
  });
  defMethod(animationProto, 'play', function () {
    if (this.__state === 'finished') { this.__holdTime = 0; resetFinishedPromise(this); }
    if (this.__state === 'idle') { this.__holdTime = 0; resetFinishedPromise(this); }
    var ct = this.__holdTime === null ? 0 : this.__holdTime;
    this.__playbackRate = this.__playbackRate || 1;
    this.__startTime = animationNowMs() - ct / this.__playbackRate;
    this.__state = 'running';
    registerAnimation(this);
    scheduleAnimationTick();
    applyAnimationStylesNow();
  });
  defMethod(animationProto, 'pause', function () {
    if (this.__state === 'idle') { this.__holdTime = 0; this.__state = 'paused'; registerAnimation(this); return; }
    if (this.__state === 'running') {
      this.__holdTime = (animationNowMs() - this.__startTime) * this.__playbackRate;
      this.__startTime = null;
      this.__state = 'paused';
    }
    applyAnimationStylesNow();
    stopAnimationTimerIfIdle();
  });
  defMethod(animationProto, 'finish', function () {
    if (this.__state === 'idle') {
      var end0 = this.__effect ? effectEndTime(this.__effect) : 0;
      this.__holdTime = this.__playbackRate < 0 ? 0 : end0;
    } else {
      var end = this.__effect ? effectEndTime(this.__effect) : 0;
      if (!isFinite(end)) throw domError('InvalidStateError', 'Cannot finish an infinite animation');
      this.__holdTime = this.__playbackRate < 0 ? 0 : end;
    }
    this.__startTime = null;
    this.__state = 'finished';
    registerAnimation(this);
    applyAnimationStylesNow();
    if (this.__finishedResolve) { var res = this.__finishedResolve; this.__finishedResolve = null; this.__finishedReject = null; res(this); }
    animationEvent(this, 'finish');
    stopAnimationTimerIfIdle();
    scheduleAnimationTick();
  });
  defMethod(animationProto, 'cancel', function () {
    if (this.__state === 'idle') return;
    this.__state = 'idle';
    this.__holdTime = null;
    this.__startTime = null;
    this.__currentTime = null;
    if (this.__finishedReject) {
      var rej = this.__finishedReject;
      this.__finishedReject = null; this.__finishedResolve = null;
      rej(domError('AbortError', 'The animation was cancelled'));
    }
    resetFinishedPromise(this);
    unregisterAnimation(this);
    applyAnimationStylesNow();
    stopAnimationTimerIfIdle();
    animationEvent(this, 'cancel');
  });
  defMethod(animationProto, 'reverse', function () {
    this.__playbackRate = -(this.__playbackRate || 1);
    this.play();
  });
  defMethod(animationProto, 'updatePlaybackRate', function (rate) {
    this.playbackRate = rate;
    return Promise.resolve(this);
  });
  defMethod(animationProto, 'addEventListener', function (type, fn) {
    if (typeof fn !== 'function') return;
    var key = String(type).toLowerCase(), arr = this.__listeners.get(key);
    if (!arr) { arr = []; this.__listeners.set(key, arr); }
    if (arr.indexOf(fn) < 0) arr.push(fn);
  });
  defMethod(animationProto, 'removeEventListener', function (type, fn) {
    var key = String(type).toLowerCase(), arr = this.__listeners.get(key);
    if (!arr) return;
    var i = arr.indexOf(fn);
    if (i >= 0) arr.splice(i, 1);
  });
  defMethod(animationProto, 'dispatchEvent', function (ev) {
    if (!ev || !ev.type) return true;
    animationEvent(this, ev.type);
    return !ev.defaultPrevented;
  });
  ['finish','cancel','remove'].forEach(function (type) {
    defGetSet(animationProto, 'on' + type, function () { return this['__on' + type] || null; },
      function (v) { this['__on' + type] = (typeof v === 'function' || (v && typeof v.handleEvent === 'function')) ? v : null; });
  });
  function restoreElementAnimationState(elId, state) {
    var el = null;
    var keys = [];
    state.applied.forEach(function (v, k) { keys.push(k); });
    for (var i = 0; i < keys.length; i++) {
      var prop = keys[i], last = state.applied.get(prop), base = state.base.get(prop);
      if (!el) el = elForAnimationId(elId);
      if (!el) break;
      var cur = el.style.getPropertyValue(prop);
      if (cur === last) {
        if (base && base.value !== '') el.style.setProperty(prop, base.value, base.priority || '');
        else el.style.removeProperty(prop);
      }
      state.applied.delete(prop);
      state.base.delete(prop);
    }
  }
  var animElById = new Map();
  function elForAnimationId(id) { return animElById.get(id) || null; }
  function applyAnimationStylesNow() {
    var now = animationNowMs();
    var byEl = new Map();
    for (var i = 0; i < animationList.length; i++) {
      var anim = animationList[i];
      if (anim.__state === 'idle' || anim.__removed) continue;
      if (!anim.__effect || !anim.__effect.target) continue;
      var target = anim.__effect.target, id = target.__id;
      animElById.set(id, target);
      var entry = byEl.get(id);
      if (!entry) { entry = { el: target, desired: {}, props: [] }; byEl.set(id, entry); }
      var local = anim.__state === 'running' && anim.__startTime !== null ? (now - anim.__startTime) * anim.__playbackRate : (anim.__holdTime === null ? 0 : anim.__holdTime);
      if (anim.__timeline && anim.__timeline.__isScrollTimeline) {
        var tprog = animationTimelineProgress(anim);
        if (tprog !== null) {
          var teend = effectEndTime(anim.__effect);
          local = tprog * (isFinite(teend) ? teend : 0);
        }
      }
      var prog = effectProgress(anim.__effect, local);
      if (!prog) continue;
      var desired = effectDesiredStyles(anim.__effect, prog.progress);
      var ds = Object.keys(desired);
      for (var j = 0; j < ds.length; j++) {
        if (!Object.prototype.hasOwnProperty.call(entry.desired, ds[j])) entry.props.push(ds[j]);
        entry.desired[ds[j]] = desired[ds[j]];
      }
    }
    suppressTransitions = true;
    byEl.forEach(function (entry, id) {
      var state = animationStyleState.get(id);
      if (!state) { state = { base: new Map(), applied: new Map() }; animationStyleState.set(id, state); }
      var el = entry.el;
      for (var k = 0; k < entry.props.length; k++) {
        var prop = entry.props[k];
        if (!state.base.has(prop) && !state.applied.has(prop)) {
          state.base.set(prop, { value: el.style.getPropertyValue(prop), priority: el.style.getPropertyPriority(prop) });
        }
        var val = entry.desired[prop];
        var cur = el.style.getPropertyValue(prop);
        if (cur !== val) el.style.setProperty(prop, val, '');
        state.applied.set(prop, val);
      }
      var appliedKeys = [];
      state.applied.forEach(function (v, p) { appliedKeys.push(p); });
      for (var m = 0; m < appliedKeys.length; m++) {
        var p2 = appliedKeys[m];
        if (Object.prototype.hasOwnProperty.call(entry.desired, p2)) continue;
        var last = state.applied.get(p2), base = state.base.get(p2);
        if (el.style.getPropertyValue(p2) === last) {
          if (base && base.value !== '') el.style.setProperty(p2, base.value, base.priority || '');
          else el.style.removeProperty(p2);
        }
        state.applied.delete(p2);
        state.base.delete(p2);
      }
    });
    var dead = [];
    animationStyleState.forEach(function (state, id) { if (!byEl.has(id)) dead.push(id); });
    for (var d = 0; d < dead.length; d++) {
      var st = animationStyleState.get(dead[d]);
      if (st) restoreElementAnimationState(dead[d], st);
      animationStyleState.delete(dead[d]);
      animElById.delete(dead[d]);
    }
    suppressTransitions = false;
  }
  function hasRunningAnimations() {
    for (var i = 0; i < animationList.length; i++) {
      if (!animationList[i].__removed && animationList[i].__state === 'running') return true;
    }
    return false;
  }
  function hasTimerAnimations() {
    for (var i = 0; i < animationList.length; i++) {
      var a = animationList[i];
      if (!a || a.__removed || a.__state !== 'running') continue;
      if (a.__timeline && a.__timeline.__isScrollTimeline) continue;
      return true;
    }
    return false;
  }
  function stopAnimationTimerIfIdle() {
    if (!hasTimerAnimations() && animationTimerId) {
      G.clearTimeout(animationTimerId);
      animationTimerId = 0;
    }
  }
  function scheduleAnimationTick() {
    if (animationTimerId) return;
    if (!hasTimerAnimations()) return;
    animationTimerId = G.setTimeout(function () { animationTimerId = 0; animationStep(); }, 16);
  }
  function animationStep() {
    var now = animationNowMs(), done = [];
    for (var i = 0; i < animationList.length; i++) {
      var anim = animationList[i];
      if (anim.__state !== 'running' || anim.__removed) continue;
      if (anim.__timeline && anim.__timeline.__isScrollTimeline) {
        var stp = animationTimelineProgress(anim);
        var send = anim.__effect ? effectEndTime(anim.__effect) : 0;
        var sct = (stp === null ? 0 : stp) * (isFinite(send) ? send : 0);
        anim.__currentTime = sct;
        anim.__holdTime = sct;
        continue;
      }
      var ct = (now - anim.__startTime) * anim.__playbackRate;
      var end = anim.__effect ? effectEndTime(anim.__effect) : 0;
      if (anim.__playbackRate >= 0 && isFinite(end) && ct >= end) {
        anim.__holdTime = end; anim.__startTime = null; anim.__state = 'finished'; anim.__currentTime = end;
        done.push(anim);
      } else if (anim.__playbackRate < 0 && ct <= 0) {
        anim.__holdTime = 0; anim.__startTime = null; anim.__state = 'finished'; anim.__currentTime = 0;
        done.push(anim);
      } else {
        anim.__currentTime = ct;
        if (anim.__cssAnimation && anim.__effect) {
          var et = anim.__effect.__timing;
          if (isFinite(et.duration) && et.duration > 0) {
            var active = ct - et.delay;
            if (active >= 0) {
              var iter = Math.floor(active / et.duration);
              if (anim.__lastCssIteration === undefined) anim.__lastCssIteration = iter;
              else if (iter > anim.__lastCssIteration) {
                anim.__lastCssIteration = iter;
                cssTargetEvent(anim, 'animationiteration', ct);
              }
            }
          }
        }
      }
    }
    applyAnimationStylesNow();
    for (var j = 0; j < done.length; j++) {
      var a = done[j];
      if (a.__finishedResolve) { var res = a.__finishedResolve; a.__finishedResolve = null; a.__finishedReject = null; res(a); }
      animationEvent(a, 'finish');
    }
    if (hasTimerAnimations()) scheduleAnimationTick();
  }
  // ---------------------------------------------- CSS animations / transitions
  var cssAnimRecords = [];
  function cssParseTimeList(value, fallback, isIterations) {
    var parts = String(value || '').split(/\s*,\s*/), out = [];
    for (var i = 0; i < parts.length; i++) {
      var p = parts[i].trim().toLowerCase();
      if (!p) continue;
      if (isIterations) {
        if (p === 'infinite') out.push(Infinity);
        else { var n = Number(p); out.push(isFinite(n) && n >= 0 ? n : fallback); }
      } else {
        var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(ms|s)?$/.exec(p), ms = fallback;
        if (m) ms = Number(m[1]) * (m[2] === 's' ? 1000 : 1);
        out.push(isFinite(ms) ? ms : fallback);
      }
    }
    return out.length ? out : [fallback];
  }
  function cssSplitList(value, fallback) {
    var parts = String(value || '').split(/\s*,\s*/), out = [];
    for (var i = 0; i < parts.length; i++) { var t = parts[i].trim(); if (t) out.push(t); }
    return out.length ? out : [fallback];
  }
  function cssSheetRawText(sh) {
    try { return String(sheetText(sh) || ''); } catch (e) { return null; }
  }
  function cssPageMayUseProperty(prop) {
    var needle = String(prop).toLowerCase();
    function sheetUses(sh, seen) {
      if (!sh || seen.indexOf(sh) >= 0) return false;
      seen.push(sh);
      var text = cssSheetRawText(sh);
      if (text === null) return true;
      var low = text.toLowerCase();
      if (low.indexOf(needle) >= 0) return true;
      if (low.indexOf('@import') < 0) return false;
      var rules = [];
      try { rules = sh.cssRules || []; } catch (e) { return true; }
      for (var ri = 0; ri < rules.length; ri++) {
        var r = rules[ri];
        if (!r) continue;
        if (r.type === 3 || r.styleSheet) {
          var imported = null;
          try { imported = r.styleSheet || null; } catch (e) { imported = null; }
          if (!imported) return true;
          if (sheetUses(imported, seen)) return true;
        }
      }
      return false;
    }
    var sheets = [];
    try { sheets = collectSheets(); } catch (e) { sheets = []; }
    for (var i = 0; i < sheets.length; i++) {
      if (sheetUses(sheets[i], [])) return true;
    }
    var styled = [];
    try { styled = document.querySelectorAll('[style]'); } catch (e) { return true; }
    for (var j = 0; j < styled.length; j++) {
      var attr = '';
      try { attr = String(styled[j].getAttribute('style') || ''); } catch (e) {}
      if (attr.toLowerCase().indexOf(needle) >= 0) return true;
    }
    return false;
  }
  function cssCollectKeyframes() {
    var map = Object.create(null);
    function addRules(rules, target) {
      if (!rules) return;
      for (var i = 0; i < rules.length; i++) {
        var r = rules[i];
        if (!r) continue;
        if (r.type === 7) {
          var name = String(r.name || '').trim();
          if (!name) continue;
          var frames = [], kids = r.cssRules || [];
          for (var j = 0; j < kids.length; j++) {
            var fr = kids[j];
            if (!fr) continue;
            var decls = parseDecls(fr.style ? fr.style.cssText : '');
            var easing = decls['animation-timing-function']; delete decls['animation-timing-function'];
            var sels = String(fr.keyText || '').split(/\s*,\s*/), offsets = [];
            for (var k = 0; k < sels.length; k++) {
              var sel = sels[k].trim().toLowerCase();
              if (sel === 'from') offsets.push(0);
              else if (sel === 'to') offsets.push(1);
              else if (sel.charAt(sel.length - 1) === '%') {
                var p = Number(sel.slice(0, -1));
                if (isFinite(p)) offsets.push(p / 100);
              }
            }
            var ps = Object.keys(decls);
            for (var oi = 0; oi < offsets.length; oi++) {
              var frame = { offset: offsets[oi] };
              if (easing) frame.easing = easing;
              for (var pi = 0; pi < ps.length; pi++) frame[ps[pi]] = decls[ps[pi]];
              frames.push(frame);
            }
          }
          target[name] = frames;
        } else if (r.cssRules && r.type !== 7 && r.type !== 8 && (r.cssRules.length !== undefined)) {
          addRules(r.cssRules, target);
        }
      }
    }
    function collectSheet(sh) {
      if (!sh) return null;
      var text = cssSheetRawText(sh);
      if (text !== null) {
        if (sh.__keyframeScanText === text && sh.__keyframeScanResult) return sh.__keyframeScanResult;
        var low = text.toLowerCase();
        if (low.indexOf('@keyframes') < 0 && low.indexOf('@-webkit-keyframes') < 0) {
          var empty = Object.create(null);
          sh.__keyframeScanText = text;
          sh.__keyframeScanResult = empty;
          return empty;
        }
      }
      var local = Object.create(null);
      try { addRules(sh.cssRules, local); } catch (e) {}
      if (text !== null) {
        sh.__keyframeScanText = text;
        sh.__keyframeScanResult = local;
      }
      return local;
    }
    var sheets = [];
    try { sheets = collectSheets(); } catch (e) { return map; }
    for (var si = 0; si < sheets.length; si++) {
      var local = collectSheet(sheets[si]);
      if (!local) continue;
      for (var kf in local) {
        if (Object.prototype.hasOwnProperty.call(local, kf)) map[kf] = local[kf];
      }
    }
    return map;
  }
  function cssAnimationKey(elId, name, occurrence, spec) {
    return elId + '|' + name + '|' + occurrence + '|' + spec;
  }
  function startCssAnimation(el, name, occurrence, timing, frames, spec, baseStyle) {
    if (!frames || !frames.length) return null;
    // Complete implicit 0%/100% keyframes from the element's computed style.
    var props = {};
    for (var i = 0; i < frames.length; i++) {
      var ps = Object.keys(frames[i]);
      for (var j = 0; j < ps.length; j++) {
        if (ps[j] !== 'offset' && ps[j] !== 'easing' && ps[j] !== 'composite') props[ps[j]] = true;
      }
    }
    var have0 = {}, have1 = {};
    for (var k = 0; k < frames.length; k++) {
      if (frames[k].offset <= 0) { var k0 = Object.keys(frames[k]); for (var a = 0; a < k0.length; a++) have0[k0[a]] = true; }
      if (frames[k].offset >= 1) { var k1 = Object.keys(frames[k]); for (var b = 0; b < k1.length; b++) have1[k1[b]] = true; }
    }
    var pkeys = Object.keys(props);
    for (var pi = 0; pi < pkeys.length; pi++) {
      var prop = pkeys[pi];
      if (!have0[prop]) {
        var v0 = baseStyle ? baseStyle.getPropertyValue(prop) : '';
        if (v0) { var f0 = { offset: 0 }; f0[prop] = v0; frames.push(f0); }
      }
      if (!have1[prop]) {
        var v1 = baseStyle ? baseStyle.getPropertyValue(prop) : '';
        if (v1) { var f1 = { offset: 1 }; f1[prop] = v1; frames.push(f1); }
      }
    }
    var effect = new KeyframeEffect(el, frames, timing);
    var anim = new Animation(effect, document.timeline);
    anim.__cssAnimation = true;
    anim.__cssName = name;
    anim.__cssTargetId = el.__id;
    anim.__cssSpec = spec;
    anim.__cssOccurrence = occurrence;
    anim.__rangeStart = timing.rangeStart || 'normal';
    anim.__rangeEnd = timing.rangeEnd || 'normal';
    anim.__lastCssIteration = 0;
    if (timing.timeline && timing.timeline !== 'auto' && timing.timeline !== 'none') {
      var parsedTimeline = parseCssTimelineToken(timing.timeline, el);
      if (parsedTimeline) anim.__timeline = parsedTimeline;
    }
    if (timing.playState === 'paused') {
      anim.__state = 'paused';
      anim.__holdTime = timing.delay || 0;
      registerAnimation(anim);
      applyAnimationStylesNow();
    } else {
      // Start the animation clock directly so CSS animations begin at page load.
      anim.__state = 'running';
      anim.__startTime = animationNowMs();
      anim.__holdTime = null;
      registerAnimation(anim);
      scheduleAnimationTick();
      applyAnimationStylesNow();
    }
    cssTargetEvent(anim, 'animationstart', 0);
    return anim;
  }
  function cssRuntimeRawValue(el, name) {
    var v = '';
    try { v = String(getComputedStyle(el).getPropertyValue(name) || ''); } catch (e) {}
    var raw = '';
    try { raw = String(el.style.getPropertyValue(name) || ''); } catch (e) {}
    if ((!v || /^(none|auto|normal)$/i.test(v)) && raw) v = raw;
    return v;
  }
  function parseCssLengthValue(text, base) {
    var s = String(text || '').trim().toLowerCase();
    if (!s) return 0;
    var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(px|%|em|rem)?$/.exec(s);
    if (!m) return 0;
    var n = Number(m[1]) || 0, u = m[2] || 'px';
    if (u === '%') return n * (base || 0) / 100;
    if (u === 'em') return n * 16;
    if (u === 'rem') return n * 16;
    return n;
  }
  function parseCssAngleDeg(text) {
    var s = String(text || '').trim().toLowerCase();
    if (!s) return 0;
    var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(deg|rad|grad|turn)?$/.exec(s);
    if (!m) return 0;
    var n = Number(m[1]) || 0, u = m[2] || 'deg';
    if (u === 'rad') return n * 180 / Math.PI;
    if (u === 'grad') return n * 0.9;
    if (u === 'turn') return n * 360;
    return n;
  }
  function motionPathNums(text) {
    var out = [], re = /[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?/ig, m;
    while ((m = re.exec(String(text))) !== null) out.push(Number(m[0]));
    return out;
  }
  function flattenPathData(data) {
    var s = String(data || '').trim(); if (!s) return [];
    var tokRe = /[a-zA-Z]|[+-]?(?:\d+\.?\d*|\.\d+)(?:e[+-]?\d+)?/ig, tokens = [], m;
    while ((m = tokRe.exec(s)) !== null) tokens.push(m[0]);
    var pts = [], i = 0, cmd = 'M', cx = 0, cy = 0, sx = 0, sy = 0;
    function num() { return i < tokens.length ? Number(tokens[i++]) : 0; }
    function push(x, y) { if (isFinite(x) && isFinite(y)) pts.push({ x: x, y: y }); cx = x; cy = y; }
    function addCubic(x1,y1,x2,y2,x3,y3) {
      for (var t = 1; t <= 16; t++) {
        var u = t / 16, mu = 1 - u;
        var px = mu*mu*mu*cx + 3*mu*mu*u*x1 + 3*mu*u*u*x2 + u*u*u*x3;
        var py = mu*mu*mu*cy + 3*mu*mu*u*y1 + 3*mu*u*u*y2 + u*u*u*y3;
        push(px, py);
      }
    }
    function addQuad(x1,y1,x2,y2) {
      var ox = cx, oy = cy;
      for (var t = 1; t <= 12; t++) {
        var u = t / 12, mu = 1 - u;
        push(mu*mu*ox + 2*mu*u*x1 + u*u*x2, mu*mu*oy + 2*mu*u*y1 + u*u*y2);
      }
    }
    while (i < tokens.length) {
      if (/^[a-zA-Z]$/.test(tokens[i])) cmd = tokens[i++];
      var rel = cmd === cmd.toLowerCase(), C = cmd.toUpperCase();
      if (C === 'M') {
        var mx = num(), my = num(); if (rel) { mx += cx; my += cy; }
        push(mx, my); sx = cx; sy = cy; cmd = rel ? 'l' : 'L';
      } else if (C === 'L') {
        var lx = num(), ly = num(); if (rel) { lx += cx; ly += cy; }
        push(lx, ly);
      } else if (C === 'H') {
        var hx = num(); if (rel) hx += cx; push(hx, cy);
      } else if (C === 'V') {
        var vy = num(); if (rel) vy += cy; push(cx, vy);
      } else if (C === 'C') {
        var c1x = num(), c1y = num(), c2x = num(), c2y = num(), cex = num(), cey = num();
        if (rel) { c1x += cx; c1y += cy; c2x += cx; c2y += cy; cex += cx; cey += cy; }
        addCubic(c1x, c1y, c2x, c2y, cex, cey);
      } else if (C === 'S') {
        var s2x = num(), s2y = num(), sex = num(), sey = num();
        if (rel) { s2x += cx; s2y += cy; sex += cx; sey += cy; }
        addCubic(cx, cy, s2x, s2y, sex, sey);
      } else if (C === 'Q') {
        var q1x = num(), q1y = num(), qex = num(), qey = num();
        if (rel) { q1x += cx; q1y += cy; qex += cx; qey += cy; }
        addQuad(q1x, q1y, qex, qey);
      } else if (C === 'T') {
        var tex = num(), tey = num(); if (rel) { tex += cx; tey += cy; }
        addQuad(cx, cy, tex, tey);
      } else if (C === 'A') {
        var rx = num(), ry = num(), rot = num(), large = num(), sweep = num(), aex = num(), aey = num();
        if (rel) { aex += cx; aey += cy; }
        addQuad(cx, cy, aex, aey);
      } else if (C === 'Z') {
        push(sx, sy);
      } else {
        i++;
      }
    }
    return pts;
  }
  function motionPolylineLength(pts) {
    var total = 0;
    for (var i = 1; i < pts.length; i++) total += Math.sqrt((pts[i].x-pts[i-1].x)*(pts[i].x-pts[i-1].x) + (pts[i].y-pts[i-1].y)*(pts[i].y-pts[i-1].y));
    return total;
  }
  function motionPointOnPolyline(pts, dist) {
    if (!pts || !pts.length) return { x: 0, y: 0, angle: 0 };
    if (pts.length === 1) return { x: pts[0].x, y: pts[0].y, angle: 0 };
    var total = motionPolylineLength(pts);
    if (!(total > 0)) return { x: pts[0].x, y: pts[0].y, angle: 0 };
    dist = Math.max(0, Math.min(total, dist));
    var walked = 0;
    for (var i = 1; i < pts.length; i++) {
      var dx = pts[i].x - pts[i-1].x, dy = pts[i].y - pts[i-1].y;
      var seg = Math.sqrt(dx*dx + dy*dy);
      if (walked + seg >= dist && seg > 0) {
        var t = (dist - walked) / seg;
        return { x: pts[i-1].x + dx*t, y: pts[i-1].y + dy*t, angle: Math.atan2(dy, dx) * 180 / Math.PI };
      }
      walked += seg;
    }
    var n = pts.length;
    return { x: pts[n-1].x, y: pts[n-1].y, angle: Math.atan2(pts[n-1].y - pts[n-2].y, pts[n-1].x - pts[n-2].x) * 180 / Math.PI };
  }
  function motionCirclePoints(rx, ry, cx, cy) {
    var out = [];
    rx = Math.abs(rx); ry = Math.abs(ry);
    if (!(rx > 0)) rx = 1; if (!(ry > 0)) ry = 1;
    for (var i = 0; i <= 72; i++) { var a = i / 72 * Math.PI * 2; out.push({ x: cx + rx * Math.cos(a), y: cy + ry * Math.sin(a) }); }
    return out;
  }
  function parseMotionPathPolyline(text, el) {
    var s = String(text || '').trim();
    var low = s.toLowerCase();
    var vp = viewportDims();
    var vw = vp.vw > 0 ? vp.vw : 800, vh = vp.vh > 0 ? vp.vh : 600;
    if (low.indexOf('path(') === 0) {
      var pm = /^path\(\s*(?:(["'])([\s\S]*?)\1|([^)]*?))\s*\)/i.exec(s);
      if (!pm) return null;
      return flattenPathData(pm[2] !== undefined ? pm[2] : pm[3]);
    }
    if (low.indexOf('circle(') === 0) {
      var cm = /\(([^)]*)\)/.exec(s); if (!cm) return null;
      var body = cm[1], at = /\bat\b/i.exec(body), rtext = at ? body.slice(0, at.index) : body, ctext = at ? body.slice(at.index + 2) : '';
      var rn = motionPathNums(rtext), cn = motionPathNums(ctext);
      var r = rn.length ? rn[0] : 50, ccx = cn.length ? cn[0] : 0, ccy = cn.length > 1 ? cn[1] : 0;
      return motionCirclePoints(r, r, ccx, ccy);
    }
    if (low.indexOf('ellipse(') === 0) {
      var em = /\(([^)]*)\)/.exec(s); if (!em) return null;
      var ebody = em[1], eat = /\bat\b/i.exec(ebody), ertext = eat ? ebody.slice(0, eat.index) : ebody, ectext = eat ? ebody.slice(eat.index + 2) : '';
      var ern = motionPathNums(ertext), ecn = motionPathNums(ectext);
      var erx = ern.length ? ern[0] : 50, ery = ern.length > 1 ? ern[1] : erx;
      return motionCirclePoints(erx, ery, ecn.length ? ecn[0] : 0, ecn.length > 1 ? ecn[1] : 0);
    }
    if (low.indexOf('polygon(') === 0 || low.indexOf('inset(') === 0 || low.indexOf('rect(') === 0 || low.indexOf('xywh(') === 0) {
      var gm = /\(([^)]*)\)/.exec(s); if (!gm) return null;
      var nums = motionPathNums(gm[1]);
      var pts = [];
      if (low.indexOf('polygon(') === 0) {
        if (nums.length < 4) return null;
        for (var pi = 0; pi + 1 < nums.length; pi += 2) pts.push({ x: gm[1].indexOf('%') >= 0 ? nums[pi] * vw / 100 : nums[pi], y: gm[1].indexOf('%') >= 0 ? nums[pi+1] * vh / 100 : nums[pi+1] });
      } else if (low.indexOf('inset(') === 0) {
        if (nums.length < 4) return null;
        var top = nums[0], right = nums[1], bottom = nums[2], left = nums[3];
        pts = [{ x: left, y: top }, { x: vw - right, y: top }, { x: vw - right, y: vh - bottom }, { x: left, y: vh - bottom }, { x: left, y: top }];
      } else if (low.indexOf('xywh(') === 0) {
        if (nums.length < 4) return null;
        var x0 = nums[0], y0 = nums[1], w0 = nums[2], h0 = nums[3];
        pts = [{ x: x0, y: y0 }, { x: x0 + w0, y: y0 }, { x: x0 + w0, y: y0 + h0 }, { x: x0, y: y0 + h0 }, { x: x0, y: y0 }];
      } else {
        if (nums.length < 4) return null;
        var t0 = nums[0], r0 = nums[1], b0 = nums[2], l0 = nums[3];
        pts = [{ x: l0, y: t0 }, { x: vw - r0, y: t0 }, { x: vw - r0, y: vh - b0 }, { x: l0, y: vh - b0 }, { x: l0, y: t0 }];
      }
      return pts;
    }
    if (low.indexOf('ray(') === 0) {
      var rm = /\(([^)]*)\)/.exec(s); if (!rm) return null;
      var rnums = motionPathNums(rm[1]);
      var angText = /^\s*([+-]?(?:\d+\.?\d*|\.\d+)(?:deg|rad|grad|turn)?)/i.exec(rm[1]);
      var ang = angText ? parseCssAngleDeg(angText[1]) : 0;
      var len = rnums.length > 1 ? rnums[rnums.length - 1] : Math.max(vw, vh);
      var ar = ang * Math.PI / 180;
      return [{ x: 0, y: 0 }, { x: len * Math.cos(ar), y: len * Math.sin(ar) }];
    }
    return null;
  }
  function parseOffsetRotateDeg(text, tangentDeg) {
    var s = String(text || 'auto').trim().toLowerCase();
    if (!s || s === 'auto') return tangentDeg;
    if (s === 'reverse') return tangentDeg + 180;
    var auto = /^auto\s+(.+)$/.exec(s);
    if (auto) return tangentDeg + parseCssAngleDeg(auto[1]);
    var rev = /^reverse\s+(.+)$/.exec(s);
    if (rev) return tangentDeg + 180 + parseCssAngleDeg(rev[1]);
    return parseCssAngleDeg(s);
  }
  function parseOffsetAnchorXY(text, m) {
    var s = String(text || 'auto').trim().toLowerCase();
    var w = Number(m[2]) || 0, h = Number(m[3]) || 0;
    if (!s || s === 'auto') return { x: w * 0.5, y: h * 0.5 };
    var parts = s.split(/\s+/);
    function coord(t, base) {
      if (t === 'left' || t === 'top') return 0;
      if (t === 'center') return base * 0.5;
      if (t === 'right' || t === 'bottom') return base;
      return parseCssLengthValue(t, base);
    }
    var x = coord(parts[0], w), y = parts.length > 1 ? coord(parts[1], h) : h * 0.5;
    return { x: x, y: y };
  }
  var motionPathEls = new Map();
  function motionStyleRaw(el, cs, name) {
    var v = '';
    try { if (cs) v = String(cs.getPropertyValue(name) || ''); } catch (e) {}
    var raw = '';
    try { raw = String(el.style.getPropertyValue(name) || ''); } catch (e) {}
    if ((!v || /^(none|auto|normal)$/i.test(v)) && raw) v = raw;
    return v;
  }
  function motionTransformFor(el, cs) {
    var path = motionStyleRaw(el, cs, 'offset-path');
    if (!path || /^(none|normal)$/i.test(path.trim())) return null;
    var pts = parseMotionPathPolyline(path, el);
    if (!pts || pts.length < 2) return null;
    var total = motionPolylineLength(pts);
    var distText = motionStyleRaw(el, cs, 'offset-distance') || '0%';
    var dist = parseCssLengthValue(distText, total);
    var p = motionPointOnPolyline(pts, dist);
    var rotText = motionStyleRaw(el, cs, 'offset-rotate') || 'auto';
    var angle = parseOffsetRotateDeg(rotText, p.angle);
    var m = layoutMetrics(el.__id);
    var anchor = parseOffsetAnchorXY(motionStyleRaw(el, cs, 'offset-anchor') || 'auto', m);
    var tx = p.x - anchor.x, ty = p.y - anchor.y;
    var motionTransform = 'translate(' + animFormatNumber(tx) + 'px, ' + animFormatNumber(ty) + 'px)';
    if (isFinite(angle) && Math.abs(angle) > 1e-6) motionTransform += ' rotate(' + animFormatNumber(angle) + 'deg)';
    return motionTransform;
  }
  function applyMotionPaths(knownOnly) {
    var els = [];
    if (knownOnly) {
      motionPathEls.forEach(function (rec) { if (rec && rec.el) els.push(rec.el); });
    } else {
      try { els = document.querySelectorAll('*'); } catch (e) { return; }
      if (els.length > 2000) els = Array.prototype.slice.call(els, 0, 2000);
    }
    var seen = Object.create(null);
    for (var e = 0; e < els.length; e++) {
      var el = els[e];
      if (!el || typeof el.__id !== 'number') continue;
      var rec = motionPathEls.get(el.__id);
      var cs = knownOnly && rec && rec.cs ? rec.cs : null;
      if (cs === null) {
        try { cs = getComputedStyle(el); } catch (err) { cs = null; }
      }
      if (cs === null) continue;
      var motionTransform = motionTransformFor(el, cs);
      if (motionTransform === null) continue;
      if (!rec) { rec = { el: el, base: el.style.getPropertyValue('transform'), applied: null, cs: cs }; motionPathEls.set(el.__id, rec); }
      rec.el = el;
      rec.cs = cs;
      var cur = el.style.getPropertyValue('transform');
      if (cur !== rec.applied) rec.base = cur;
      var composed = rec.base && rec.base !== 'none' ? rec.base + ' ' + motionTransform : motionTransform;
      if (cur !== composed) {
        suppressTransitions = true;
        try { el.style.setProperty('transform', composed, ''); } catch (err) {}
        suppressTransitions = false;
      }
      rec.applied = composed;
      seen[el.__id] = true;
    }
    if (knownOnly) return;
    var dead = [];
    motionPathEls.forEach(function (rec, id) { if (!seen[id]) dead.push(id); });
    for (var d = 0; d < dead.length; d++) {
      var rr = motionPathEls.get(dead[d]);
      if (rr && rr.el) {
        if (rr.el.style.getPropertyValue('transform') === rr.applied) {
          suppressTransitions = true;
          try {
            if (rr.base && rr.base !== '' && rr.base !== 'none') rr.el.style.setProperty('transform', rr.base, '');
            else rr.el.style.removeProperty('transform');
          } catch (err) {}
          suppressTransitions = false;
        }
      }
      motionPathEls.delete(dead[d]);
    }
  }
  function applyScrollLinkedAnimations() {
    var any = false;
    for (var i = 0; i < animationList.length; i++) {
      var a = animationList[i];
      if (!a || a.__removed || a.__state !== 'running') continue;
      if (!a.__timeline || !a.__timeline.__isScrollTimeline) continue;
      var p = animationTimelineProgress(a);
      var end = a.__effect ? effectEndTime(a.__effect) : 0;
      var ct = (p === null ? 0 : p) * (isFinite(end) ? end : 0);
      a.__currentTime = ct; a.__holdTime = ct; any = true;
    }
    if (any) applyAnimationStylesNow();
  }
  function hasScrollSyncWork() {
    for (var i = 0; i < animationList.length; i++) {
      var a = animationList[i];
      if (!a || a.__removed || a.__state !== 'running') continue;
      if (a.__timeline && a.__timeline.__isScrollTimeline) return true;
    }
    if (motionPathEls.size > 0) return true;
    return intersectionObservers.length > 0;
  }
  function syncScrollAnimations() {
    if (typeof document === 'undefined' || !document.documentElement) return false;
    readScrollMetrics();
    applyScrollLinkedAnimations();
    applyMotionPaths(true);
    for (var si = 0; si < intersectionObservers.length; si++) scheduleIntersectionObserver(intersectionObservers[si]);
    return hasScrollSyncWork();
  }
  function syncCssAnimations() {
    if (typeof document === 'undefined' || !document.documentElement) return false;
    scanFontFaces();
    readScrollMetrics();
    if (cssPageMayUseProperty('offset-path')) applyMotionPaths(false);
    applyScrollLinkedAnimations();
    for (var oi = 0; oi < intersectionObservers.length; oi++) scheduleIntersectionObserver(intersectionObservers[oi]);
    var keyframes = cssCollectKeyframes();
    var hasKeyframes = false;
    for (var kfName in keyframes) { if (Object.prototype.hasOwnProperty.call(keyframes, kfName)) { hasKeyframes = true; break; } }
    if (!hasKeyframes && cssAnimRecords.length === 0) return hasScrollSyncWork();
    var elements = [];
    try { elements = document.querySelectorAll('*'); } catch (e) { return hasScrollSyncWork(); }
    if (elements.length > 4000) elements = Array.prototype.slice.call(elements, 0, 4000);
    var wanted = Object.create(null);
    for (var ei = 0; ei < elements.length; ei++) {
      var el = elements[ei];
      if (!el || typeof el.__id !== 'number') continue;
      if (H('is_connected', el.__id) === false) continue;
      var cs = null;
      try { cs = getComputedStyle(el); } catch (e) { continue; }
      if (!cs) continue;
      var names = cssSplitList(cs.getPropertyValue('animation-name'), 'none');
      var durs = cssParseTimeList(cs.getPropertyValue('animation-duration'), 0, false);
      var timings = cssSplitList(cs.getPropertyValue('animation-timing-function'), 'ease');
      var delays = cssParseTimeList(cs.getPropertyValue('animation-delay'), 0, false);
      var iters = cssParseTimeList(cs.getPropertyValue('animation-iteration-count'), 1, true);
      var dirs = cssSplitList(cs.getPropertyValue('animation-direction'), 'normal');
      var fills = cssSplitList(cs.getPropertyValue('animation-fill-mode'), 'none');
      var states = cssSplitList(cs.getPropertyValue('animation-play-state'), 'running');
      var timelines = cssSplitList(cs.getPropertyValue('animation-timeline'), 'auto');
      var rangeStarts = cssSplitList(cs.getPropertyValue('animation-range-start'), 'normal');
      var rangeEnds = cssSplitList(cs.getPropertyValue('animation-range-end'), 'normal');
      try {
        if (timelines.length === 1 && timelines[0] === 'auto') {
          var rawTl = el.style.getPropertyValue('animation-timeline');
          if (rawTl) timelines = cssSplitList(rawTl, 'auto');
        }
      } catch (e) {}
      var seenNames = Object.create(null);
      for (var i = 0; i < names.length; i++) {
        var name = names[i].trim();
        if (!name || name === 'none') continue;
        var occ = seenNames[name] || 0; seenNames[name] = occ + 1;
        var frames = keyframes[name];
        if (!frames) continue;
        var timing = {
          duration: durs[i % durs.length], delay: delays[i % delays.length],
          iterations: iters[i % iters.length], direction: dirs[i % dirs.length],
          fill: fills[i % fills.length], easing: timings[i % timings.length],
          endDelay: 0, iterationStart: 0, playState: states[i % states.length],
          timeline: timelines[i % timelines.length] || 'auto',
          rangeStart: rangeStarts[i % rangeStarts.length] || 'normal',
          rangeEnd: rangeEnds[i % rangeEnds.length] || 'normal'
        };
        var spec = [timing.duration, timing.delay, timing.iterations, timing.direction, timing.fill, timing.easing, timing.playState, timing.timeline, timing.rangeStart, timing.rangeEnd].join('/');
        var key = cssAnimationKey(el.__id, name, occ, spec);
        wanted[key] = true;
        var existing = null;
        for (var ci = 0; ci < cssAnimRecords.length; ci++) if (cssAnimRecords[ci].key === key) { existing = cssAnimRecords[ci]; break; }
        if (existing) { existing.anim.__cssStale = false; continue; }
        var anim = startCssAnimation(el, name, occ, timing, frames.map(function (f) { return Object.assign({}, f); }), spec, cs);
        if (anim) cssAnimRecords.push({ key: key, anim: anim });
      }
    }
    for (var ri = cssAnimRecords.length - 1; ri >= 0; ri--) {
      var rec = cssAnimRecords[ri];
      if (wanted[rec.key]) continue;
      cssAnimRecords.splice(ri, 1);
      try { rec.anim.cancel(); } catch (e) {}
      unregisterAnimation(rec.anim);
    }
    applyScrollLinkedAnimations();
    return hasScrollSyncWork();
  }
  G.__btui_sync_css_animations = syncCssAnimations;
  G.__btui_sync_scroll_animations = syncScrollAnimations;

  // Transition support for inline style and class changes.
  var transitionTrackedProps = ['color', 'background-color', 'opacity', 'width', 'height', 'transform', 'filter', 'border-color', 'font-size'];
  var suppressTransitions = false;
  function transitionSnapshot(el) {
    if (suppressTransitions) return null;
    if (!el || typeof el.__id !== 'number' || H('is_connected', el.__id) === false) return null;
    if (String(H('ready_state') || '') === 'loading') return null;
    var cs;
    try { cs = getComputedStyle(el); } catch (e) { return null; }
    var snap = { __cs: cs, __values: {} };
    for (var i = 0; i < transitionTrackedProps.length; i++) {
      snap.__values[transitionTrackedProps[i]] = cs.getPropertyValue(transitionTrackedProps[i]);
    }
    return snap;
  }
  function cssTimeMsSimple(text, fallback) {
    var p = String(text || '').trim().toLowerCase();
    var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(ms|s)?$/.exec(p);
    if (!m) return fallback;
    return Number(m[1]) * (m[2] === 's' ? 1000 : 1);
  }
  function applyTransitionsFromSnapshot(el, snap) {
    if (!el || !snap) return;
    var after;
    try { after = getComputedStyle(el); } catch (e) { return; }
    var propList = cssSplitList(snap.__cs.getPropertyValue('transition-property'), 'all');
    var durList = cssSplitList(snap.__cs.getPropertyValue('transition-duration'), '0s');
    var delayList = cssSplitList(snap.__cs.getPropertyValue('transition-delay'), '0s');
    var timingList = cssSplitList(snap.__cs.getPropertyValue('transition-timing-function'), 'ease');
    for (var i = 0; i < transitionTrackedProps.length; i++) {
      var prop = transitionTrackedProps[i];
      var oldV = snap.__values[prop], newV = after.getPropertyValue(prop);
      if (oldV === newV) continue;
      var idx = -1;
      for (var j = 0; j < propList.length; j++) {
        var tp = propList[j].trim().toLowerCase();
        if (tp === prop || tp === 'all') { idx = j; break; }
      }
      if (idx < 0) continue;
      var dur = cssTimeMsSimple(durList[idx % durList.length], 0);
      if (!(dur > 0)) continue;
      var delay = cssTimeMsSimple(delayList[idx % delayList.length], 0);
      var easing = timingList[idx % timingList.length] || 'ease';
      var fromFrame = { offset: 0 }; fromFrame[prop] = oldV;
      var toFrame = { offset: 1 }; toFrame[prop] = newV;
      var effect = new KeyframeEffect(el, [fromFrame, toFrame],
        { duration: dur, delay: delay, easing: easing, fill: 'backwards' });
      var anim = new Animation(effect, document.timeline);
      anim.__transitionProperty = prop;
      anim.play();
      cssTransitionEvent(anim, 'transitionrun', 0);
      cssTransitionEvent(anim, 'transitionstart', 0);
    }
  }
  function __btui_transition_begin(el) { return transitionSnapshot(el); }
  function __btui_transition_end(el, snap) { if (snap) applyTransitionsFromSnapshot(el, snap); }
  defMethod(ElementProto, 'animate', function (keyframes, options) {
    var effect = new KeyframeEffect(this, keyframes, options);
    var anim = new Animation(effect, document.timeline);
    anim.play();
    return anim;
  });
  defMethod(ElementProto, 'getAnimations', function () {
    var out = [];
    for (var i = 0; i < animationList.length; i++) {
      var a = animationList[i];
      if (!a.__removed && a.__state !== 'idle' && a.__effect && a.__effect.target === this) out.push(a);
    }
    return out;
  });

  // -------------------------------------------------- observers / highlights
  var resizeObservers = [];
  var intersectionObservers = [];
  function isElementTarget(t) { return t && typeof t === 'object' && typeof t.__id === 'number' && H('type', t.__id) === 1; }
  function targetRect(el) {
    if (el && typeof el.getBoundingClientRect === 'function') {
      var r = el.getBoundingClientRect();
      return { x: Number(r.x) || 0, y: Number(r.y) || 0, width: Number(r.width) || 0, height: Number(r.height) || 0,
               top: Number(r.top) || 0, left: Number(r.left) || 0, right: Number(r.right) || 0, bottom: Number(r.bottom) || 0 };
    }
    return { x: 0, y: 0, width: 0, height: 0, top: 0, left: 0, right: 0, bottom: 0 };
  }
  var domObserverScheduled = false;
  function scheduleDomObservers() {
    if (domObserverScheduled) return;
    domObserverScheduled = true;
    G.setTimeout(function () {
      domObserverScheduled = false;
      for (var i = 0; i < resizeObservers.length; i++) scheduleResizeObserver(resizeObservers[i]);
      for (var j = 0; j < intersectionObservers.length; j++) scheduleIntersectionObserver(intersectionObservers[j]);
    }, 0);
  }
  function ResizeObserver(callback) {
    if (!(this instanceof ResizeObserver)) throw new TypeError("Failed to construct 'ResizeObserver'");
    if (typeof callback !== 'function') throw new TypeError('ResizeObserver callback must be a function');
    this.__callback = callback;
    this.__targets = [];
    this.__scheduled = false;
    this.__connected = false;
  }
  function scheduleResizeObserver(ro) {
    if (!ro || ro.__scheduled || !ro.__connected) return;
    ro.__scheduled = true;
    G.setTimeout(function () {
      ro.__scheduled = false;
      if (!ro.__connected || !ro.__targets.length) return;
      var entries = [];
      for (var i = 0; i < ro.__targets.length; i++) {
        var el = ro.__targets[i];
        if (!el || !el.isConnected) continue;
        var rect = targetRect(el);
        var pl = 0, pr = 0, pt = 0, pb = 0, bl = 0, br = 0, bt = 0, bb = 0;
        try {
          var cs = getComputedStyle(el);
          pl = parseFloat(cs.getPropertyValue('padding-left')) || 0;
          pr = parseFloat(cs.getPropertyValue('padding-right')) || 0;
          pt = parseFloat(cs.getPropertyValue('padding-top')) || 0;
          pb = parseFloat(cs.getPropertyValue('padding-bottom')) || 0;
          bl = cs.getPropertyValue('border-left-style') === 'none' ? 0 : (parseFloat(cs.getPropertyValue('border-left-width')) || 0);
          br = cs.getPropertyValue('border-right-style') === 'none' ? 0 : (parseFloat(cs.getPropertyValue('border-right-width')) || 0);
          bt = cs.getPropertyValue('border-top-style') === 'none' ? 0 : (parseFloat(cs.getPropertyValue('border-top-width')) || 0);
          bb = cs.getPropertyValue('border-bottom-style') === 'none' ? 0 : (parseFloat(cs.getPropertyValue('border-bottom-width')) || 0);
        } catch (e) {}
        var cw = Math.max(0, rect.width - pl - pr - bl - br);
        var ch = Math.max(0, rect.height - pt - pb - bt - bb);
        var contentRect = { x: rect.x + pl + bl, y: rect.y + pt + bt, width: cw, height: ch,
          top: rect.top + pt + bt, left: rect.left + pl + bl, right: rect.left + pl + bl + cw, bottom: rect.top + pt + bt + ch };
        entries.push({
          target: el, contentRect: contentRect,
          borderBoxSize: [{ inlineSize: rect.width, blockSize: rect.height }],
          contentBoxSize: [{ inlineSize: cw, blockSize: ch }],
          devicePixelContentBoxSize: [{ inlineSize: rect.width, blockSize: rect.height }]
        });
      }
      if (entries.length) ro.__callback.call(ro, entries, ro);
    }, 0);
  }
  ResizeObserver.prototype.observe = function (target) {
    if (!isElementTarget(target)) throw new TypeError('ResizeObserver.observe requires an Element');
    this.__connected = true;
    if (resizeObservers.indexOf(this) < 0) resizeObservers.push(this);
    if (this.__targets.indexOf(target) < 0) this.__targets.push(target);
    scheduleResizeObserver(this);
  };
  ResizeObserver.prototype.unobserve = function (target) {
    var i = this.__targets.indexOf(target);
    if (i >= 0) this.__targets.splice(i, 1);
  };
  ResizeObserver.prototype.disconnect = function () {
    this.__targets = [];
    this.__connected = false;
    var i = resizeObservers.indexOf(this);
    if (i >= 0) resizeObservers.splice(i, 1);
  };
  function parseRootMargin(text) {
    var s = String(text === undefined ? '0px' : text).trim();
    var parts = s ? s.split(/\s+/) : [];
    if (parts.length < 1 || parts.length > 4) throw new SyntaxError('rootMargin must have 1 to 4 values');
    var vals = [];
    for (var i = 0; i < parts.length; i++) {
      var m = /^([+-]?(?:\d+\.?\d*|\.\d+))(px|%)$/.exec(parts[i]);
      if (!m) throw new SyntaxError('Invalid rootMargin value: ' + parts[i]);
      vals.push({ value: Number(m[1]), percent: m[2] === '%' });
    }
    if (vals.length === 1) vals = [vals[0], vals[0], vals[0], vals[0]];
    else if (vals.length === 2) vals = [vals[0], vals[1], vals[0], vals[1]];
    else if (vals.length === 3) vals = [vals[0], vals[1], vals[2], vals[1]];
    return vals; // top, right, bottom, left
  }
  function rootMarginPx(margin, w, h) {
    return [margin[0].percent ? margin[0].value * h / 100 : margin[0].value,
            margin[1].percent ? margin[1].value * w / 100 : margin[1].value,
            margin[2].percent ? margin[2].value * h / 100 : margin[2].value,
            margin[3].percent ? margin[3].value * w / 100 : margin[3].value];
  }
  function IntersectionObserver(callback, options) {
    if (!(this instanceof IntersectionObserver)) throw new TypeError("Failed to construct 'IntersectionObserver'");
    if (typeof callback !== 'function') throw new TypeError('IntersectionObserver callback must be a function');
    options = options || {};
    this.__callback = callback;
    this.__targets = [];
    this.__scheduled = false;
    this.__connected = false;
    this.__prev = Object.create(null);
    this.__records = [];
    this.root = options.root || null;
    this.__margin = parseRootMargin(options.rootMargin);
    this.__marginText = options.rootMargin !== undefined ? String(options.rootMargin) : '0px';
    var th = options.threshold !== undefined ? (Array.isArray(options.threshold) ? options.threshold.slice() : [options.threshold]) : [0];
    this.thresholds = [];
    for (var i = 0; i < th.length; i++) {
      var n = Number(th[i]);
      if (!(n >= 0 && n <= 1) || n !== n) throw new RangeError('threshold must be between 0 and 1');
      var dup = false;
      for (var j = 0; j < this.thresholds.length; j++) if (this.thresholds[j] === n) { dup = true; break; }
      if (!dup) this.thresholds.push(n);
    }
    if (!this.thresholds.length) this.thresholds = [0];
    this.thresholds.sort(function (a, b) { return a - b; });
  }
  defGet(IntersectionObserver.prototype, 'rootMargin', function () { return this.__marginText || '0px'; });
  function intersectionThresholdIndex(io, ratio, isIntersecting) {
    if (!isIntersecting && ratio === 0) return 0;
    var idx = io.thresholds.length;
    for (var i = 0; i < io.thresholds.length; i++) {
      if (ratio < io.thresholds[i]) { idx = i; break; }
    }
    return idx;
  }
  function computeIntersection(io, el, vw, vh) {
    var base = { x: 0, y: 0, width: vw, height: vh, top: 0, left: 0, right: vw, bottom: vh };
    if (io.root && typeof io.root.getBoundingClientRect === 'function') base = targetRect(io.root);
    var m = rootMarginPx(io.__margin, base.width, base.height);
    var rootBounds = { x: base.left - m[3], y: base.top - m[0], width: Math.max(0, base.width + m[3] + m[1]),
      height: Math.max(0, base.height + m[0] + m[2]), top: base.top - m[0], left: base.left - m[3],
      right: base.right + m[1], bottom: base.bottom + m[2] };
    var r = targetRect(el);
    var il = Math.max(r.left, rootBounds.left), it = Math.max(r.top, rootBounds.top);
    var ir = Math.min(r.right, rootBounds.right), ib = Math.min(r.bottom, rootBounds.bottom);
    var iw = Math.max(0, ir - il), ih = Math.max(0, ib - it);
    var visible = iw > 0 && ih > 0;
    var onEdge = r.left <= rootBounds.right && r.right >= rootBounds.left &&
                r.top <= rootBounds.bottom && r.bottom >= rootBounds.top;
    var isIntersecting = visible || (onEdge && io.thresholds[0] === 0);
    var rectArea = r.width * r.height;
    var ratio = visible ? (rectArea > 0 ? Math.min(1, iw * ih / rectArea) : 1) : 0;
    return {
      entry: { target: el, boundingClientRect: r,
        intersectionRect: visible ? { x: il, y: it, top: it, left: il, right: ir, bottom: ib, width: iw, height: ih } : targetRect(null),
        rootBounds: rootBounds, time: Number(H('now_ms')) || 0,
        isIntersecting: isIntersecting, intersectionRatio: ratio, isVisible: visible },
      thresholdIndex: intersectionThresholdIndex(io, ratio, isIntersecting),
      isIntersecting: isIntersecting
    };
  }
  function scheduleIntersectionObserver(io) {
    if (!io || io.__scheduled || !io.__connected) return;
    io.__scheduled = true;
    G.setTimeout(function () {
      io.__scheduled = false;
      if (!io.__connected || !io.__targets.length) return;
      var vpd = viewportDims();
      var vw = vpd.vw || 0, vh = vpd.vh || 0;
      var entries = [];
      for (var i = 0; i < io.__targets.length; i++) {
        var el = io.__targets[i];
        if (!el || !el.isConnected) continue;
        var cur = computeIntersection(io, el, vw, vh);
        var id = String(el.__id);
        var prev = io.__prev[id];
        var changed = !prev || prev.isIntersecting !== cur.isIntersecting || prev.thresholdIndex !== cur.thresholdIndex;
        io.__prev[id] = { isIntersecting: cur.isIntersecting, thresholdIndex: cur.thresholdIndex, ratio: cur.entry.intersectionRatio };
        if (!changed) continue;
        entries.push(cur.entry);
        io.__records.push(cur.entry);
      }
      if (entries.length) {
        io.__records = [];
        io.__callback.call(io, entries, io);
      }
    }, 0);
  }
  IntersectionObserver.prototype.observe = function (target) {
    if (!isElementTarget(target)) throw new TypeError('IntersectionObserver.observe requires an Element');
    this.__connected = true;
    if (intersectionObservers.indexOf(this) < 0) intersectionObservers.push(this);
    if (this.__targets.indexOf(target) < 0) {
      this.__targets.push(target);
      delete this.__prev[String(target.__id)];
    }
    scheduleIntersectionObserver(this);
  };
  IntersectionObserver.prototype.unobserve = function (target) {
    var i = this.__targets.indexOf(target);
    if (i >= 0) { this.__targets.splice(i, 1); if (target) delete this.__prev[String(target.__id)]; }
  };
  IntersectionObserver.prototype.disconnect = function () {
    this.__targets = [];
    this.__prev = Object.create(null);
    this.__records = [];
    this.__connected = false;
    var i = intersectionObservers.indexOf(this);
    if (i >= 0) intersectionObservers.splice(i, 1);
  };
  IntersectionObserver.prototype.takeRecords = function () {
    var out = this.__records;
    this.__records = [];
    return out;
  };
  G.__btui_notify_observers = function () {
    for (var i = 0; i < resizeObservers.length; i++) scheduleResizeObserver(resizeObservers[i]);
    for (var j = 0; j < intersectionObservers.length; j++) scheduleIntersectionObserver(intersectionObservers[j]);
  };
  function AbstractRange() {}
  defGet(AbstractRange.prototype, 'startContainer', function () { return this.__startContainer || null; });
  defGet(AbstractRange.prototype, 'startOffset', function () { return this.__startOffset || 0; });
  defGet(AbstractRange.prototype, 'endContainer', function () { return this.__endContainer || null; });
  defGet(AbstractRange.prototype, 'endOffset', function () { return this.__endOffset || 0; });
  defGet(AbstractRange.prototype, 'collapsed', function () {
    return this.__startContainer === this.__endContainer && this.__startOffset === this.__endOffset;
  });
  function rangeNode(n) {
    if (!n || typeof n !== 'object' || typeof n.__id !== 'number') throw new TypeError('Range boundary requires a Node');
    return n;
  }
  function rangeOffset(n, offset) {
    var v = Number(offset);
    if (!(v >= 0) || Math.floor(v) !== v) throw domError('IndexSizeError', 'Offset must be a non-negative integer');
    return v;
  }
  function StaticRange(init) {
    if (!(this instanceof StaticRange)) throw new TypeError("Failed to construct 'StaticRange'");
    if (!init || typeof init !== 'object') throw new TypeError('StaticRange requires an init object');
    this.__startContainer = rangeNode(init.startContainer);
    this.__endContainer = rangeNode(init.endContainer);
    this.__startOffset = rangeOffset(this.__startContainer, init.startOffset);
    this.__endOffset = rangeOffset(this.__endContainer, init.endOffset);
  }
  StaticRange.prototype = Object.create(AbstractRange.prototype);
  StaticRange.prototype.constructor = StaticRange;
  function Range() {
    if (!(this instanceof Range)) throw new TypeError("Failed to construct 'Range'");
    this.__startContainer = document;
    this.__startOffset = 0;
    this.__endContainer = document;
    this.__endOffset = 0;
  }
  Range.prototype = Object.create(AbstractRange.prototype);
  Range.prototype.constructor = Range;
  defMethod(Range.prototype, 'setStart', function (node, offset) {
    rangeNode(node); this.__startContainer = node; this.__startOffset = rangeOffset(node, offset);
  });
  defMethod(Range.prototype, 'setEnd', function (node, offset) {
    rangeNode(node); this.__endContainer = node; this.__endOffset = rangeOffset(node, offset);
  });
  defMethod(Range.prototype, 'setStartBefore', function (node) {
    rangeNode(node); var p = node.parentNode; if (!p) throw domError('InvalidNodeTypeError', 'Node has no parent');
    var kids = H('children', p.__id), idx = kids.indexOf(node.__id);
    this.__startContainer = p; this.__startOffset = idx < 0 ? 0 : idx;
  });
  defMethod(Range.prototype, 'setStartAfter', function (node) {
    rangeNode(node); var p = node.parentNode; if (!p) throw domError('InvalidNodeTypeError', 'Node has no parent');
    var kids = H('children', p.__id), idx = kids.indexOf(node.__id);
    this.__startContainer = p; this.__startOffset = idx < 0 ? 0 : idx + 1;
  });
  defMethod(Range.prototype, 'setEndBefore', function (node) {
    rangeNode(node); var p = node.parentNode; if (!p) throw domError('InvalidNodeTypeError', 'Node has no parent');
    var kids = H('children', p.__id), idx = kids.indexOf(node.__id);
    this.__endContainer = p; this.__endOffset = idx < 0 ? 0 : idx;
  });
  defMethod(Range.prototype, 'setEndAfter', function (node) {
    rangeNode(node); var p = node.parentNode; if (!p) throw domError('InvalidNodeTypeError', 'Node has no parent');
    var kids = H('children', p.__id), idx = kids.indexOf(node.__id);
    this.__endContainer = p; this.__endOffset = idx < 0 ? 0 : idx + 1;
  });
  defMethod(Range.prototype, 'selectNode', function (node) {
    rangeNode(node); var p = node.parentNode; if (!p) throw domError('InvalidNodeTypeError', 'Node has no parent');
    var kids = H('children', p.__id), idx = kids.indexOf(node.__id);
    this.__startContainer = p; this.__startOffset = idx < 0 ? 0 : idx;
    this.__endContainer = p; this.__endOffset = idx < 0 ? 0 : idx + 1;
  });
  defMethod(Range.prototype, 'selectNodeContents', function (node) {
    rangeNode(node);
    var type = H('type', node.__id);
    var len = (type === 3 || type === 8) ? String(H('node_value', node.__id) || '').length : H('children', node.__id).length;
    this.__startContainer = node; this.__startOffset = 0;
    this.__endContainer = node; this.__endOffset = len;
  });
  defMethod(Range.prototype, 'collapse', function (toStart) {
    if (toStart) { this.__endContainer = this.__startContainer; this.__endOffset = this.__startOffset; }
    else { this.__startContainer = this.__endContainer; this.__startOffset = this.__endOffset; }
  });
  defMethod(Range.prototype, 'cloneRange', function () {
    var r = new Range();
    r.__startContainer = this.__startContainer; r.__startOffset = this.__startOffset;
    r.__endContainer = this.__endContainer; r.__endOffset = this.__endOffset;
    return r;
  });
  defMethod(Range.prototype, 'toString', function () {
    var sc = this.__startContainer, ec = this.__endContainer;
    if (!sc || !ec) return '';
    if (sc === ec) {
      var type = H('type', sc.__id);
      if (type === 3 || type === 8) return String(H('node_value', sc.__id) || '').slice(this.__startOffset, this.__endOffset);
      var kids = sc.childNodes, out = '';
      for (var i = this.__startOffset; i < this.__endOffset && i < kids.length; i++) out += kids[i].textContent || '';
      return out;
    }
    var t1 = H('type', sc.__id), t2 = H('type', ec.__id);
    if ((t1 === 3 || t1 === 8) && (t2 === 3 || t2 === 8)) {
      var p1 = sc.parentNode, p2 = ec.parentNode;
      if (p1 && p1 === p2) {
        var list = p1.childNodes, i1 = list.indexOf(sc), i2 = list.indexOf(ec), s = '';
        if (i1 >= 0 && i2 >= i1) {
          s += String(H('node_value', sc.__id) || '').slice(this.__startOffset);
          for (var j = i1 + 1; j < i2; j++) s += list[j].textContent || '';
          s += String(H('node_value', ec.__id) || '').slice(0, this.__endOffset);
          return s;
        }
      }
    }
    return String(H('text_content', sc.__id) || '') + String(H('text_content', ec.__id) || '');
  });
  defMethod(Range.prototype, 'getBoundingClientRect', function () {
    var c = this.__startContainer || this.__endContainer;
    if (!c) return targetRect(null);
    var el = null;
    if (c && typeof c.__id === 'number') {
      if (H('type', c.__id) === 1) el = c;
      else if (c.parentElement) el = c.parentElement;
    }
    if (!el) return targetRect(null);
    var r = targetRect(el);
    if ((this.__startContainer === this.__endContainer) && H('type', c.__id) === 3) {
      var data = String(H('node_value', c.__id) || '');
      var total = Math.max(1, data.length);
      var a = Math.max(0, Math.min(total, Number(this.__startOffset) || 0));
      var b = Math.max(a, Math.min(total, Number(this.__endOffset) || 0));
      r.x = r.x + r.width * a / total;
      r.width = r.width * (b - a) / total;
      r.left = r.x; r.right = r.x + r.width;
    }
    return r;
  });
  defMethod(Range.prototype, 'getClientRects', function () {
    var r = this.getBoundingClientRect();
    return (r.width || r.height) ? [r] : [];
  });

  var highlightsChanging = false;
  function highlightStyleFor(name) {
    var text = '';
    function scan(rules) {
      if (!rules) return;
      for (var i = 0; i < rules.length; i++) {
        var r = rules[i];
        if (!r) continue;
        if (r.type === 1 || r.selectorText !== undefined) {
          var sel = String(r.selectorText || '');
          var hi = sel.indexOf('::highlight');
          if (hi >= 0) {
            var open = sel.indexOf('(', hi), close = open >= 0 ? sel.indexOf(')', open + 1) : -1;
            var selName = open >= 0 && close > open ? sel.slice(open + 1, close).trim() : '';
            selName = selName.replace(/^["']|["']$/g, '');
            if (selName === name && r.style && r.style.cssText) {
              text += (text ? '; ' : '') + String(r.style.cssText);
            }
          }
        }
        if (r.cssRules && r.cssRules.length !== undefined) scan(r.cssRules);
      }
    }
    try { scan(document.styleSheets); } catch (e) {}
    return text;
  }
  function wrapHighlightSpan(parent, node, name, styleText) {
    if (!parent || !node) return;
    var span = document.createElement('span');
    try {
      H('set_attr', span.__id, 'data-btui-highlight', name);
      H('set_attr', span.__id, 'style', styleText);
    } catch (e) {}
    parent.insertBefore(span, node);
    span.appendChild(node);
  }
  function cleanupHighlightSpans() {
    var spans = [];
    try { spans = document.querySelectorAll('[data-btui-highlight]'); } catch (e) { return false; }
    var changed = spans.length > 0;
    for (var i = spans.length - 1; i >= 0; i--) {
      var sp = spans[i], p = sp.parentNode;
      if (!p) continue;
      while (sp.firstChild) p.insertBefore(sp.firstChild, sp);
      p.removeChild(sp);
    }
    return changed;
  }
  function wrapHighlightRange(range, name, styleText) {
    if (!range || typeof range !== 'object' || typeof range.__startContainer !== 'object') return;
    var sc = range.__startContainer, ec = range.__endContainer;
    if (!sc || !ec || typeof sc.__id !== 'number') return;
    var st = Number(range.__startOffset) || 0, en = Number(range.__endOffset) || 0;
    if (sc.__id === ec.__id && typeof ec.__id === 'number') {
      var typ = H('type', sc.__id);
      if (typ === 3) {
        var data = String(H('node_value', sc.__id) || '');
        st = Math.max(0, Math.min(data.length, st)); en = Math.max(st, Math.min(data.length, en));
        if (en <= st) return;
        var parent = sc.parentNode;
        if (!parent) return;
        if (st === 0 && en === data.length) { wrapHighlightSpan(parent, sc, name, styleText); return; }
        if (en < data.length) sc.splitText(en);
        var mid = st > 0 ? sc.splitText(st) : sc;
        range.__startContainer = mid;
        range.__startOffset = 0;
        range.__endContainer = mid;
        range.__endOffset = String(H('node_value', mid.__id) || '').length;
        wrapHighlightSpan(parent, mid, name, styleText);
        return;
      }
      if (typ === 1) {
        var kids = sc.childNodes;
        st = Math.max(0, Math.min(kids.length, st)); en = Math.max(st, Math.min(kids.length, en));
        for (var i = st; i < en; i++) {
          var k = kids[i];
          if (k && k.parentNode === sc) wrapHighlightSpan(sc, k, name, styleText);
        }
      }
    }
  }
  function repaintHighlights() {
    if (highlightsChanging) return;
    highlightsChanging = true;
    try {
      var didChange = cleanupHighlightSpans();
      var reg = G.CSS && G.CSS.highlights;
      if (!reg || !reg.__map) return;
      var entries = [];
      reg.__map.forEach(function (hl, name) {
        var styleText = highlightStyleFor(name);
        if (styleText) entries.push({ name: name, hl: hl, style: styleText });
      });
      for (var ei = 0; ei < entries.length; ei++) {
        var e = entries[ei], ranges = [];
        e.hl.__set.forEach(function (r) { ranges.push(r); });
        for (var ri = 0; ri < ranges.length; ri++) { if (ranges[ri] && typeof ranges[ri] === 'object' && typeof ranges[ri].__startContainer === 'object') didChange = true; wrapHighlightRange(ranges[ri], e.name, e.style); }
      }
      if (didChange) { try { scheduleDomObservers(); } catch (err) {} }
    } finally { highlightsChanging = false; }
  }
  function highlightMutated() { repaintHighlights(); }
  function Highlight() {
    if (!(this instanceof Highlight)) throw new TypeError("Failed to construct 'Highlight'");
    this.__set = new Set();
    this.__priority = 0;
    this.__type = 'highlight';
    for (var i = 0; i < arguments.length; i++) {
      var list = arguments[i];
      if (list && typeof list !== 'string' && typeof list.length === 'number' && typeof list !== 'function' && list !== this) {
        for (var j = 0; j < list.length; j++) this.__set.add(list[j]);
      } else if (list !== undefined) this.__set.add(list);
    }
  }
  var highlightProto = Highlight.prototype;
  defGetSet(highlightProto, 'priority', function () { return this.__priority; },
    function (v) { var n = Number(v); this.__priority = isFinite(n) ? n : 0; highlightMutated(); });
  defGetSet(highlightProto, 'type', function () { return this.__type; },
    function (v) { this.__type = String(v); highlightMutated(); });
  defGet(highlightProto, 'size', function () { return this.__set.size; });
  defMethod(highlightProto, 'add', function (v) { this.__set.add(v); highlightMutated(); return this; });
  defMethod(highlightProto, 'delete', function (v) { var had = this.__set.delete(v); if (had) highlightMutated(); return had; });
  defMethod(highlightProto, 'clear', function () { this.__set.clear(); highlightMutated(); });
  defMethod(highlightProto, 'has', function (v) { return this.__set.has(v); });
  defMethod(highlightProto, 'forEach', function (fn, thisArg) { var self = this; this.__set.forEach(function (v, k) { fn.call(thisArg, v, k, self); }); });
  defMethod(highlightProto, 'keys', function () { var out = []; this.__set.forEach(function (v) { out.push(v); }); return out; });
  defMethod(highlightProto, 'values', function () { return this.keys(); });
  defMethod(highlightProto, 'entries', function () { var out = []; this.__set.forEach(function (v) { out.push([v, v]); }); return out; });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) highlightProto[Symbol.iterator] = highlightProto.values;
  function HighlightRegistry() {
    if (!(this instanceof HighlightRegistry)) throw new TypeError("Failed to construct 'HighlightRegistry'");
    this.__map = new Map();
  }
  var highlightRegistryProto = HighlightRegistry.prototype;
  defGet(highlightRegistryProto, 'size', function () { return this.__map.size; });
  defMethod(highlightRegistryProto, 'get', function (name) { var v = this.__map.get(String(name)); return v === undefined ? undefined : v; });
  defMethod(highlightRegistryProto, 'has', function (name) { return this.__map.has(String(name)); });
  defMethod(highlightRegistryProto, 'set', function (name, value) {
    var key = String(name);
    if (!/^-?[_a-zA-Z][\w-]*$/.test(key)) throw domError('SyntaxError', 'Invalid highlight name: ' + key);
    if (!(value instanceof Highlight)) throw new TypeError('CSS.highlights value must be a Highlight');
    this.__map.set(key, value);
    highlightMutated();
    return this;
  });
  defMethod(highlightRegistryProto, 'delete', function (name) { var had = this.__map.delete(String(name)); if (had) highlightMutated(); return had; });
  defMethod(highlightRegistryProto, 'clear', function () { this.__map.clear(); highlightMutated(); });
  defMethod(highlightRegistryProto, 'forEach', function (fn, thisArg) { var self = this; this.__map.forEach(function (v, k) { fn.call(thisArg, v, k, self); }); });
  defMethod(highlightRegistryProto, 'keys', function () { var out = []; this.__map.forEach(function (v, k) { out.push(k); }); return out; });
  defMethod(highlightRegistryProto, 'values', function () { var out = []; this.__map.forEach(function (v) { out.push(v); }); return out; });
  defMethod(highlightRegistryProto, 'entries', function () { var out = []; this.__map.forEach(function (v, k) { out.push([k, v]); }); return out; });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) highlightRegistryProto[Symbol.iterator] = highlightRegistryProto.entries;

  // ----------------------------------------------------------- View Transitions
  // Practical TUI bitmap snapshot: freeze the old/new page as static painted
  // text cells positioned from the current layout geometry instead of keeping
  // live DOM clones. This keeps an immutable old image even when the update
  // callback mutates or replaces nodes, excludes scripts/styles/form inputs,
  // and is still cell-grid text art rather than a true pixel framebuffer.
  function vtEscapeHtml(s) {
    return String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
                    .replace(/"/g, '&quot;');
  }
  function vtElementRect(el) {
    try {
      if (el && typeof el.getBoundingClientRect === 'function') {
        var r = el.getBoundingClientRect();
        return { left: Number(r.left) || 0, top: Number(r.top) || 0,
                 width: Number(r.width) || 0, height: Number(r.height) || 0 };
      }
    } catch (e) {}
    return { left: 0, top: 0, width: 0, height: 0 };
  }
  function vtBitmapMarkup(rootEl, relativeToRoot) {
    if (!rootEl) return '';
    var origin = relativeToRoot ? vtElementRect(rootEl) : { left: 0, top: 0 };
    var rows = [];
    var synth_y = 0;
    function addRow(text, el, cs) {
      var t = String(text === undefined || text === null ? '' : text);
      t = t.replace(/\r/g, '').replace(/\t/g, '    ').replace(/^\s+|\s+$/g, '');
      if (!t) return;
      var r = vtElementRect(el);
      var x = r.width > 0 || r.height > 0 ? r.left - origin.left : 0;
      var y = r.width > 0 || r.height > 0 ? r.top - origin.top : synth_y;
      var w = r.width > 0 ? r.width : Math.max(1, t.length) * 8;
      var h = r.height > 0 ? r.height : 16;
      if (!(r.width > 0 || r.height > 0)) synth_y += 16;
      var color = '', bg = '', weight = '', style = '', deco = '';
      if (cs) {
        try { color = String(cs.getPropertyValue('color') || ''); } catch (e) {}
        try { bg = String(cs.getPropertyValue('background-color') || ''); } catch (e) {}
        try { weight = String(cs.getPropertyValue('font-weight') || ''); } catch (e) {}
        try { style = String(cs.getPropertyValue('font-style') || ''); } catch (e) {}
        try { deco = String(cs.getPropertyValue('text-decoration-line') || ''); } catch (e) {}
      }
      var st = 'position:absolute;left:' + Math.round(x) + 'px;top:' + Math.round(y) +
               'px;width:' + Math.round(w) + 'px;height:' + Math.round(h) + 'px;white-space:pre;overflow:hidden;';
      if (color) st += 'color:' + color + ';';
      if (bg && bg !== 'transparent' && bg !== 'rgba(0, 0, 0, 0)') st += 'background-color:' + bg + ';';
      if (weight) st += 'font-weight:' + weight + ';';
      if (style) st += 'font-style:' + style + ';';
      if (deco && deco !== 'none') st += 'text-decoration-line:' + deco + ';';
      rows.push('<div data-btui-vt-bitmap-row="1" data-btui-vt-cell="' + Math.round(x) + ',' + Math.round(y) +
                '" style="' + vtEscapeHtml(st) + '">' + vtEscapeHtml(t) + '</div>');
    }
    function walk(el) {
      if (!el || el.nodeType !== 1) return;
      try {
        if (el.hasAttribute && (el.hasAttribute('data-btui-vt-root') || el.hasAttribute('data-btui-vt-bitmap'))) return;
      } catch (e) {}
      var tag = '';
      try { tag = String(el.tagName || '').toLowerCase(); } catch (e) {}
      if (tag === 'script' || tag === 'style' || tag === 'noscript' || tag === 'template') return;
      var cs = null;
      try { cs = getComputedStyle(el); } catch (e) {}
      if (cs) {
        try { if (String(cs.getPropertyValue('display') || '') === 'none') return; } catch (e) {}
        try { if (String(cs.getPropertyValue('visibility') || '') === 'hidden') return; } catch (e) {}
      }
      var direct = '', kids = [];
      try { kids = el.childNodes || []; } catch (e) { kids = []; }
      for (var i = 0; i < kids.length; i++) {
        var k = kids[i];
        if (!k) continue;
        try {
          if (k.nodeType === 3) direct += String(k.textContent || k.nodeValue || '');
        } catch (e) {}
      }
      if (direct) addRow(direct, el, cs);
      else if (tag === 'input' || tag === 'textarea' || tag === 'select' || tag === 'button') {
        var v = '';
        try { v = el.value !== undefined ? String(el.value) : ''; } catch (e) { v = ''; }
        if (!v) { try { v = String(el.getAttribute('value') || el.textContent || ''); } catch (e) {} }
        if (v) addRow(v, el, cs);
      } else if (tag === 'img') {
        var alt = '';
        try { alt = String(el.getAttribute('alt') || ''); } catch (e) {}
        if (alt) addRow(alt, el, cs);
      }
      for (var j = 0; j < kids.length; j++) {
        if (kids[j] && kids[j].nodeType === 1) walk(kids[j]);
      }
    }
    walk(rootEl);
    if (!rows.length) {
      var fallback = '';
      try { fallback = String(rootEl.textContent || '').replace(/^\s+|\s+$/g, ''); } catch (e) {}
      if (fallback) addRow(fallback, rootEl, null);
    }
    return '<div data-btui-vt-bitmap="1" style="position:absolute;top:0;left:0;width:100%;height:100%;">' +
           rows.join('') + '</div>';
  }
  function vtSnapshotMarkup() {
    return vtBitmapMarkup(document.body, false);
  }
  function vtNamedSnapshots() {
    var out = [];
    var els = [];
    try { els = document.querySelectorAll('*'); } catch (e) { return out; }
    for (var i = 0; i < els.length; i++) {
      var el = els[i], name = '';
      try { name = String(getComputedStyle(el).getPropertyValue('view-transition-name') || ''); } catch (e) {}
      if (!name) { try { name = String(el.style.getPropertyValue('view-transition-name') || ''); } catch (e) {} }
      name = name.trim();
      if (!name || name === 'none' || name === 'auto') continue;
      var html = vtBitmapMarkup(el, true);
      out.push({ name: name, html: html });
    }
    return out;
  }
  function vtFindNamed(list, name) {
    for (var i = 0; i < list.length; i++) if (list[i].name === name) return list[i].html;
    return '';
  }
  function vtApplyStyles(nodes) {
    function declFor(sel) {
      var out = '';
      function scan(rules) {
        if (!rules) return;
        for (var i = 0; i < rules.length; i++) {
          var r = rules[i];
          if (!r) continue;
          if ((r.type === 1 || r.selectorText !== undefined) && r.style && r.style.cssText) {
            var st = String(r.selectorText || '');
            if (st.indexOf('::view-transition') >= 0) {
              var parts = st.split(',');
              for (var p = 0; p < parts.length; p++) {
                if (parts[p].trim() === sel) out += (out ? '; ' : '') + String(r.style.cssText);
              }
            }
          }
          if (r.cssRules && r.cssRules.length !== undefined) scan(r.cssRules);
        }
      }
      try { scan(document.styleSheets); } catch (e) {}
      return out;
    }
    function apply(node, sel) {
      if (!node) return;
      var d = declFor(sel);
      if (!d) return;
      var cur = '';
      try { cur = String(node.getAttribute('style') || ''); } catch (e) {}
      try { H('set_attr', node.__id, 'style', (cur ? cur + '; ' : '') + d); } catch (e) {}
    }
    function applyForRole(role, name) {
      var arr = nodes[role] || [];
      var suffix = name ? '(' + name + ')' : '';
      var sel = role === 'view-transition' ? '::view-transition' : '::view-transition-' + role + suffix;
      for (var i = 0; i < arr.length; i++) {
        if (!name || name === '*' || arr[i].name === name) apply(arr[i].node, sel);
      }
      if (name && name !== '*' && role !== 'view-transition') applyForRole(role, '*');
    }
    applyForRole('view-transition', '');
    var names = ['root'];
    for (var i = 0; i < (nodes.__names || []).length; i++) if (names.indexOf(nodes.__names[i]) < 0) names.push(nodes.__names[i]);
    var roles = ['group', 'image-pair', 'old', 'new'];
    for (var ri = 0; ri < roles.length; ri++) for (var ni = 0; ni < names.length; ni++) applyForRole(roles[ri], names[ni]);
  }
  function vtRemoveOverlay(vt) {
    if (vt.__overlay && vt.__overlay.parentNode) {
      try { vt.__overlay.parentNode.removeChild(vt.__overlay); } catch (e) {}
    }
    vt.__overlay = null;
  }
  function ViewTransition(updateCallback) {
    this.__updateCallback = updateCallback || null;
    this.__skipped = false;
    this.__finishedDone = false;
    this.__overlay = null;
    this.__animations = [];
    this.__oldSnapshot = vtSnapshotMarkup();
    this.__oldNamed = vtNamedSnapshots();
    var self = this;
    this.updateCallbackDone = new Promise(function (resolve, reject) { self.__updateResolve = resolve; self.__updateReject = reject; });
    this.ready = new Promise(function (resolve, reject) { self.__readyResolve = resolve; self.__readyReject = reject; });
    this.finished = new Promise(function (resolve, reject) { self.__finishResolve = resolve; self.__finishReject = reject; });
    this.updateCallbackDone.catch(function () {});
    this.ready.catch(function () {});
    this.finished.catch(function () {});
    function abort(cause) {
      var err = cause || domError('AbortError', 'View transition was skipped');
      if (!self.__finishedDone) {
        self.__finishedDone = true;
        if (self.__finishReject) { var r1 = self.__finishReject; self.__finishReject = null; self.__finishResolve = null; r1(err); }
      }
      if (self.__readyReject) { var r2 = self.__readyReject; self.__readyReject = null; self.__readyResolve = null; r2(err); }
      for (var i = 0; i < self.__animations.length; i++) { try { self.__animations[i].cancel(); } catch (e) {} }
      self.__animations = [];
      vtRemoveOverlay(self);
    }
    self.__abort = abort;
    var run = function () {
      if (self.__skipped) { abort(); return; }
      var ret;
      try { ret = typeof updateCallback === 'function' ? updateCallback() : undefined; }
      catch (e) { self.__error = e; if (self.__updateReject) { var ur3 = self.__updateReject; self.__updateReject = null; self.__updateResolve = null; ur3(e); } abort(e); return; }
      Promise.resolve(ret).then(function () {
        if (self.__skipped) { abort(); return; }
        if (self.__updateResolve) { var ur = self.__updateResolve; self.__updateResolve = null; self.__updateReject = null; ur(self); }
        try { self.__finishAfterUpdate(); } catch (e) { if (self.__finishReject) { var fr = self.__finishReject; self.__finishReject = null; self.__finishResolve = null; fr(e); } }
      }, function (e) {
        self.__error = e;
        if (self.__updateReject) { var ur2 = self.__updateReject; self.__updateReject = null; self.__updateResolve = null; ur2(e); }
        abort(e);
      });
    };
    if (typeof Promise.resolve === 'function') Promise.resolve().then(run); else run();
  }
  ViewTransition.prototype.__finishAfterUpdate = function () {
    var self = this;
    if (this.__skipped) { this.__abort(); return; }
    var newSnapshot = vtSnapshotMarkup();
    var newNamed = vtNamedSnapshots();
    var root = document.createElement('div');
    try {
      H('set_attr', root.__id, 'data-btui-vt-root', '');
      H('set_attr', root.__id, 'data-btui-vt-pseudo', 'view-transition');
      H('set_attr', root.__id, 'style', 'position:fixed;top:0;left:0;width:100%;height:100%;z-index:2147483647;pointer-events:none;overflow:hidden;');
    } catch (e) {}
    var nodes = { 'view-transition': [{ node: root, name: '' }], group: [], 'image-pair': [], old: [], 'new': [], __names: [] };
    function makeNode(role, name, text, html) {
      var n = document.createElement('div');
      try {
        H('set_attr', n.__id, 'data-btui-vt-pseudo', role);
        H('set_attr', n.__id, 'data-btui-vt-name', name);
        H('set_attr', n.__id, 'style', 'position:absolute;top:0;left:0;width:100%;height:100%;');
      } catch (e) {}
      if (html) { try { n.innerHTML = html; } catch (e) { try { n.textContent = html; } catch (e2) {} } }
      else if (text) { try { n.textContent = text; } catch (e) {} }
      nodes[role].push({ node: n, name: name });
      return n;
    }
    function addGroup(name, oldHtml, newHtml) {
      if (nodes.__names.indexOf(name) < 0) nodes.__names.push(name);
      var g = makeNode('group', name, '', '');
      var pair = makeNode('image-pair', name, '', '');
      var oldN = makeNode('old', name, '', oldHtml);
      var newN = makeNode('new', name, '', newHtml);
      root.appendChild(g); g.appendChild(pair); pair.appendChild(oldN); pair.appendChild(newN);
    }
    addGroup('root', this.__oldSnapshot, newSnapshot);
    var names = [];
    for (var i = 0; i < this.__oldNamed.length; i++) if (names.indexOf(this.__oldNamed[i].name) < 0) names.push(this.__oldNamed[i].name);
    for (var j = 0; j < newNamed.length; j++) if (names.indexOf(newNamed[j].name) < 0) names.push(newNamed[j].name);
    for (var k = 0; k < names.length; k++) addGroup(names[k], vtFindNamed(this.__oldNamed, names[k]), vtFindNamed(newNamed, names[k]));
    try { (document.body || document.documentElement).appendChild(root); } catch (e) {}
    this.__overlay = root;
    vtApplyStyles(nodes);
    var oldRoot = nodes.old[0].node, newRoot = nodes['new'][0].node;
    var self = this;
    function animate(node, from, to) {
      if (!node) return;
      try {
        var effect = new KeyframeEffect(node, [{ offset: 0, opacity: from }, { offset: 1, opacity: to }], { duration: 120, fill: 'forwards' });
        var anim = new Animation(effect, document.timeline);
        anim.play();
        self.__animations.push(anim);
      } catch (e) {}
    }
    animate(oldRoot, 1, 0);
    animate(newRoot, 0, 1);
    if (this.__readyResolve) { var rr = this.__readyResolve; this.__readyResolve = null; this.__readyReject = null; rr(this); }
    var pending = this.__animations.length;
    if (!pending) {
      vtRemoveOverlay(this);
      if (!this.__finishedDone) { this.__finishedDone = true; if (this.__finishResolve) { var fr0 = this.__finishResolve; this.__finishResolve = null; this.__finishReject = null; fr0(this); } }
      return;
    }
    function oneDone() {
      if (self.__skipped) return;
      pending--;
      if (pending > 0) return;
      vtRemoveOverlay(self);
      var doneAnims = self.__animations;
      self.__animations = [];
      for (var di = 0; di < doneAnims.length; di++) { try { doneAnims[di].cancel(); } catch (e) {} }
      if (!self.__finishedDone) {
        self.__finishedDone = true;
        if (self.__finishResolve) { var fr = self.__finishResolve; self.__finishResolve = null; self.__finishReject = null; fr(self); }
      }
    }
    for (var ai = 0; ai < this.__animations.length; ai++) {
      try { this.__animations[ai].finished.then(oneDone, function () {}); } catch (e) { oneDone(); }
    }
  };
  defMethod(ViewTransition.prototype, 'skipTransition', function () {
    if (this.__skipped) return;
    this.__skipped = true;
    if (this.__abort) this.__abort();
    else {
      if (!this.__finishedDone) {
        this.__finishedDone = true;
        if (this.__finishReject) { var rej = this.__finishReject; this.__finishReject = null; rej(domError('AbortError', 'View transition was skipped')); }
      }
      vtRemoveOverlay(this);
    }
  });

  // ---------------------------------------------------------------- Document
  function Document() {}
  Document.prototype = Object.create(Node.prototype);
  Document.prototype.constructor = Document;
  var DocumentProto = Document.prototype;
  defGet(DocumentProto, 'timeline', function () { return documentTimeline; });
  defMethod(DocumentProto, 'getAnimations', function () {
    var out = [];
    for (var i = 0; i < animationList.length; i++) {
      var a = animationList[i];
      if (!a.__removed && a.__state !== 'idle') out.push(a);
    }
    return out;
  });
  defMethod(DocumentProto, 'startViewTransition', function (updateCallback) {
    if (updateCallback !== undefined && updateCallback !== null && typeof updateCallback !== 'function')
      throw new TypeError('startViewTransition callback must be a function');
    var vt = new ViewTransition(typeof updateCallback === 'function' ? updateCallback : null);
    G.__btui_last_view_transition = vt;
    return vt;
  });
  defGet(DocumentProto, 'styleSheets', collectSheets);
  defGet(DocumentProto, 'fonts', function () { return documentFonts; });
  defGetSet(DocumentProto, 'adoptedStyleSheets', function () { return (this.__adoptedSheets || []).slice(); }, function (v) {
    var list = Array.prototype.slice.call(v || []);
    for (var i = 0; i < list.length; i++) {
      var sh = list[i];
      if (!(sh instanceof CSSStyleSheet)) throw new TypeError('adoptedStyleSheets must contain only CSSStyleSheet objects');
      if (sh.__owner) throw domError('NotAllowedError', 'A document stylesheet cannot be adopted');
      for (var j = 0; j < i; j++) if (list[j] === sh) throw domError('NotAllowedError', 'A stylesheet cannot be adopted more than once');
    }
    this.__adoptedSheets = list;
    syncAdoptedMirrors(this);
  });
  G.__btui_add_doc_handlers();
  delete G.__btui_add_doc_handlers;
  function firstElementChildOf(id) {
    var ids = H('children', id);
    for (var i = 0; i < ids.length; i++) if (H('type', ids[i]) === 1) return ids[i];
    return 0;
  }
  defGet(DocumentProto, 'documentElement', function () { return wrapRef(firstElementChildOf(this.__id)); });
  defGet(DocumentProto, 'head', function () {
    var html = this.documentElement;
    if (!html) return null;
    var kids = html.children;
    for (var i = 0; i < kids.length; i++) if (H('local_name', kids[i].__id) === 'head') return kids[i];
    return null;
  });
  defGet(DocumentProto, 'body', function () {
    var html = this.documentElement;
    if (!html) return null;
    var kids = html.children;
    for (var i = 0; i < kids.length; i++) {
      var n = H('local_name', kids[i].__id);
      if (n === 'body' || n === 'frameset') return kids[i];
    }
    return null;
  });
  defGet(DocumentProto, 'doctype', function () {
    var ids = H('children', this.__id);
    for (var i = 0; i < ids.length; i++) if (H('type', ids[i]) === 10) return wrapRef(ids[i]);
    return null;
  });
  defGetSet(DocumentProto, 'title', function () { return H('document_title', this.__id) || ''; },
    function (v) { H('set_document_title', this.__id, String(v)); });
  defGet(DocumentProto, 'URL', function () { return H('doc_url'); });
  defGet(DocumentProto, 'documentURI', function () { return H('doc_url'); });
  defGet(DocumentProto, 'baseURI', function () { return H('base_url'); });
  defGet(DocumentProto, 'currentScript', function () { return wrapRef(H('current_script')); });
  defGet(DocumentProto, 'readyState', function () { return H('ready_state'); });
  defGet(DocumentProto, 'location', function () { return G.location; });
  defGet(DocumentProto, 'defaultView', function () { return G; });
  defGetSet(DocumentProto, 'cookie', function () { return H('cookie_get'); }, function (v) { H('cookie_set', String(v)); });
  defGet(DocumentProto, 'compatMode', function () { return 'CSS1Compat'; });
  defGet(DocumentProto, 'characterSet', function () { return 'UTF-8'; });
  defGet(DocumentProto, 'charset', function () { return 'UTF-8'; });
  defGet(DocumentProto, 'contentType', function () { return 'text/html'; });
  defMethod(DocumentProto, 'createElement', function (tag) { return wrapRef(H('create_element', String(tag))); });
  defMethod(DocumentProto, 'importNode', function (node, deep) {
    if (!node || typeof node !== 'object' || typeof node.__id !== 'number') throw new TypeError('importNode requires a Node');
    if (H('type', node.__id) === 9) throw domError('NotSupportedError', 'Cannot import a document');
    return wrapRef(H('clone_node', node.__id, !!deep));
  });
  defMethod(DocumentProto, 'createElementNS', function (ns, tag) { return wrapRef(H('create_element_ns', String(ns), String(tag))); });
  defMethod(DocumentProto, 'createTextNode', function (text) { return wrapRef(H('create_text', String(text))); });
  defMethod(DocumentProto, 'createComment', function (text) { return wrapRef(H('create_comment', String(text))); });
  defMethod(DocumentProto, 'createDocumentFragment', function () { return wrapRef(H('create_fragment')); });
  defMethod(DocumentProto, 'createRange', function () { return new Range(); });
  defMethod(DocumentProto, 'createEvent', function (iface) {
    var i = String(iface).toLowerCase();
    if (i === 'customevent') return new CustomEvent('');
    if (i === 'mouseevent' || i === 'mouseevents') return new MouseEvent('');
    if (i === 'keyboardevent') return new KeyboardEvent('');
    return new Event('');
  });
  defMethod(DocumentProto, 'getElementById', function (id) { return wrapRef(H('get_element_by_id', this.__id, String(id))); });
  defMethod(DocumentProto, 'querySelector', function (sel) { return wrapRef(H('query_selector', this.__id, String(sel))); });
  defMethod(DocumentProto, 'querySelectorAll', function (sel) { return wrapList(H('query_selector_all', this.__id, String(sel))); });
  defMethod(DocumentProto, 'getElementsByTagName', function (tag) { return wrapList(H('get_elements_by_tag_name', this.__id, String(tag))); });
  defMethod(DocumentProto, 'getElementsByClassName', function (cls) { return wrapList(H('get_elements_by_class_name', this.__id, String(cls))); });
  defMethod(DocumentProto, 'getElementsByName', function (name) { return wrapList(H('get_elements_by_name', this.__id, String(name))); });
  defMethod(DocumentProto, 'getComputedStyle', function (el, pseudo) {
    if (!el || !el.__id) throw new TypeError('getComputedStyle requires an Element');
    return buildComputedStyleDeclaration(H('computed_style', el.__id, pseudo == null ? '' : String(pseudo)));
  });
  G.getComputedStyle = function (el, pseudo) { return document.getComputedStyle(el, pseudo); };
  defGet(DocumentProto, 'forms', function () { return wrapList(H('get_elements_by_tag_name', this.__id, 'form')); });
  defGet(DocumentProto, 'images', function () { return wrapList(H('get_elements_by_tag_name', this.__id, 'img')); });
  defGet(DocumentProto, 'links', function () { return wrapList(H('get_elements_by_tag_name', this.__id, 'a')); });
  defGet(DocumentProto, 'scripts', function () { return wrapList(H('get_elements_by_tag_name', this.__id, 'script')); });
  defMethod(DocumentProto, 'write', function () {
    var b = document.body;
    if (!b) return;
    for (var i = 0; i < arguments.length; i++) {
      var h = H('parse_fragment_html', String(arguments[i]));
      if (h) b.appendChild(h);
    }
  });
  defMethod(DocumentProto, 'writeln', function () { this.write.apply(this, arguments); var b = document.body; if (b) b.appendChild(document.createTextNode('\n')); });
  defMethod(DocumentProto, 'hasFocus', function () { return true; });

  // ------------------------------------------------------- location/history
  function Location() {}
  var locationProto = Location.prototype;
  defGetSet(locationProto, 'href', function () { return H('doc_url'); },
    function (v) { H('navigate', String(v), false); });
  ['protocol','host','hostname','port','pathname','search','hash','origin'].forEach(function (part) {
    defGetSet(locationProto, part, function () { return H('location_part', part); },
      function (v) { H('location_set', part, String(v)); });
  });
  defMethod(locationProto, 'assign', function (u) { H('navigate', String(u), false); });
  defMethod(locationProto, 'replace', function (u) { H('navigate', String(u), true); });
  defMethod(locationProto, 'reload', function () { H('reload'); });
  defMethod(locationProto, 'toString', function () { return H('doc_url'); });
  var locationObj = new Location();
  Object.defineProperty(G, 'location', { value: locationObj, writable: false, configurable: false, enumerable: true });

  function History() {}
  var historyProto = History.prototype;
  defGet(historyProto, 'length', function () { return 1; });
  defGet(historyProto, 'state', function () { return null; });
  defMethod(historyProto, 'pushState', function (state, title, url) {
    if (url === undefined || url === null) url = H('doc_url');
    H('push_state', String(url), false);
  });
  defMethod(historyProto, 'replaceState', function (state, title, url) {
    if (url === undefined || url === null) url = H('doc_url');
    H('push_state', String(url), true);
  });
  defMethod(historyProto, 'back', function () { H('history_go', -1); });
  defMethod(historyProto, 'forward', function () { H('history_go', 1); });
  defMethod(historyProto, 'go', function (delta) { H('history_go', Number(delta) || 0); });
  Object.defineProperty(G, 'history', { value: new History(), writable: false, configurable: false, enumerable: true });

  var nav = {
    userAgent: 'Mozilla/5.0 (X11; Linux) btui/0.1',
    appName: 'Netscape', appVersion: '5.0 (X11; Linux) btui/0.1',
    platform: 'Linux x86_64', language: 'en-US', languages: ['en-US'],
    onLine: true, cookieEnabled: true, hardwareConcurrency: 1, maxTouchPoints: 0
  };
  Object.defineProperty(G, 'navigator', { value: nav, writable: false, configurable: false, enumerable: true });

  Object.defineProperty(G, 'screen', {
    value: { width: 800, height: 600, availWidth: 800, availHeight: 600, colorDepth: 24, pixelDepth: 24 },
    writable: true, configurable: true, enumerable: true
  });
  defGetSet(G, 'innerWidth', function () { return H('viewport', 0); }, function () {});
  defGetSet(G, 'innerHeight', function () { return H('viewport', 1); }, function () {});
  defGetSet(G, 'outerWidth', function () { return H('viewport', 0); }, function () {});
  defGetSet(G, 'outerHeight', function () { return H('viewport', 1); }, function () {});
  G.devicePixelRatio = 1;
  defGet(G, 'scrollX', function () { return readScrollMetrics().x; });
  defGet(G, 'scrollY', function () { return readScrollMetrics().y; });
  defGet(G, 'pageXOffset', function () { return readScrollMetrics().x; });
  defGet(G, 'pageYOffset', function () { return readScrollMetrics().y; });
  function pageScrollTo(x, y) {
    var s = readScrollMetrics();
    var nx = x === undefined || x === null ? s.x : Number(x);
    var ny = y === undefined || y === null ? s.y : Number(y);
    if (!isFinite(nx)) nx = s.x;
    if (!isFinite(ny)) ny = s.y;
    H('set_page_scroll', nx, ny);
    readScrollMetrics();
  }
  G.scrollTo = function (x, y) {
    if (x && typeof x === 'object') pageScrollTo(x.left, x.top);
    else pageScrollTo(x, y);
  };
  G.scroll = G.scrollTo;
  G.scrollBy = function (x, y) {
    var s = readScrollMetrics();
    if (x && typeof x === 'object') pageScrollTo(s.x + (Number(x.left) || 0), s.y + (Number(x.top) || 0));
    else pageScrollTo(s.x + (Number(x) || 0), s.y + (Number(y) || 0));
  };
  defGet(G, 'innerWidth', function () { var s = readScrollMetrics(); return s.vw || (Number(H('viewport', 0)) || 0); });
  defGet(G, 'innerHeight', function () { var s = readScrollMetrics(); return s.vh || (Number(H('viewport', 1)) || 0); });
  G.self = G; G.top = G; G.parent = G; G.frames = G; G.window = G;

  // ------------------------------------------------------------------ timers
  G.setTimeout = function (fn, delay) {
    var extra = [];
    for (var i = 2; i < arguments.length; i++) extra.push(arguments[i]);
    return H('set_timer', fn, Number(delay) || 0, false, extra);
  };
  G.setInterval = function (fn, delay) {
    var extra = [];
    for (var i = 2; i < arguments.length; i++) extra.push(arguments[i]);
    return H('set_timer', fn, Number(delay) || 0, true, extra);
  };
  G.clearTimeout = function (id) { H('clear_timer', Number(id) || 0); };
  G.clearInterval = G.clearTimeout;
  G.queueMicrotask = function (fn) {
    if (typeof fn !== 'function') throw new TypeError('queueMicrotask callback must be a function');
    Promise.resolve().then(fn);
  };
  G.requestAnimationFrame = function (fn) {
    return G.setTimeout(function () { if (typeof fn === 'function') fn(H('now_ms')); }, 16);
  };
  G.cancelAnimationFrame = function (id) { G.clearTimeout(id); };
  G.alert = function (m) { if (G.console && G.console.log) G.console.log('[alert] ' + String(m)); };
  G.confirm = function () { return false; };
  G.prompt = function (m, d) { return d === undefined ? null : String(d); };
  G.performance = { now: function () { return H('now_ms'); } };

  // --------------------------------------------------------------- Web Storage
  var storageReserved = ['getItem','setItem','removeItem','clear','key','length'];
  function storageKeyReserved(k) {
    for (var i = 0; i < storageReserved.length; i++) if (storageReserved[i] === k) return true;
    return false;
  }
  function Storage(kind) {
    Object.defineProperty(this, '__kind', { value: kind, writable: false, enumerable: false, configurable: false });
    Object.defineProperty(this, '__data', { value: Object.create(null), writable: true, enumerable: false, configurable: true });
    Object.defineProperty(this, '__keys', { value: [], writable: true, enumerable: false, configurable: true });
    var flat = H('storage_get', kind);
    for (var i = 0; i + 1 < flat.length; i += 2) {
      var k = String(flat[i]), v = String(flat[i + 1]);
      this.__data[k] = v;
      this.__keys.push(k);
      this.__defineKey(k);
    }
  }
  Storage.prototype.__defineKey = function (key) {
    if (storageKeyReserved(key)) return;
    var self = this;
    try {
      Object.defineProperty(this, key, {
        configurable: true, enumerable: true,
        get: function () { return Object.prototype.hasOwnProperty.call(self.__data, key) ? self.__data[key] : undefined; },
        set: function (v) {
          self.__data[key] = String(v);
          if (self.__keys.indexOf(key) < 0) self.__keys.push(key);
          self.__persist();
        }
      });
    } catch (e) {}
  };
  Storage.prototype.__sync = function () {
    var names = Object.keys(this), seen = [];
    for (var i = 0; i < names.length; i++) {
      var k = names[i];
      if (storageKeyReserved(k)) continue;
      seen.push(k);
      if (this.__keys.indexOf(k) < 0) this.__keys.push(k);
      this.__data[k] = String(this[k]);
    }
    var kept = [];
    for (var j = 0; j < this.__keys.length; j++) {
      var key = this.__keys[j];
      if (seen.indexOf(key) >= 0) kept.push(key);
      else delete this.__data[key];
    }
    this.__keys = kept;
  };
  Storage.prototype.__persist = function () {
    this.__sync();
    var flat = [];
    for (var i = 0; i < this.__keys.length; i++) {
      var k = this.__keys[i];
      flat.push(k);
      flat.push(this.__data[k]);
    }
    H('storage_sync', this.__kind, flat);
  };
  defMethod(Storage.prototype, 'getItem', function (key) {
    this.__sync();
    key = String(key);
    if (Object.prototype.hasOwnProperty.call(this.__data, key)) return this.__data[key];
    return null;
  });
  defMethod(Storage.prototype, 'setItem', function (key, value) {
    this.__sync();
    key = String(key);
    value = String(value);
    if (this.__keys.indexOf(key) < 0) this.__keys.push(key);
    this.__data[key] = value;
    this.__defineKey(key);
    this.__persist();
  });
  defMethod(Storage.prototype, 'removeItem', function (key) {
    this.__sync();
    key = String(key);
    delete this.__data[key];
    var ix = this.__keys.indexOf(key);
    if (ix >= 0) this.__keys.splice(ix, 1);
    if (!storageKeyReserved(key) && Object.prototype.hasOwnProperty.call(this, key)) {
      try { delete this[key]; } catch (e) {}
    }
    this.__persist();
  });
  defMethod(Storage.prototype, 'clear', function () {
    this.__sync();
    var names = Object.keys(this);
    for (var i = 0; i < names.length; i++) {
      if (!storageKeyReserved(names[i])) {
        try { delete this[names[i]]; } catch (e) {}
      }
    }
    this.__data = Object.create(null);
    this.__keys = [];
    this.__persist();
  });
  defMethod(Storage.prototype, 'key', function (index) {
    this.__sync();
    var i = Number(index);
    if (!isFinite(i) || Math.floor(i) !== i || i < 0 || i >= this.__keys.length) return null;
    return this.__keys[i];
  });
  defGet(Storage.prototype, 'length', function () { this.__sync(); return this.__keys.length; });
  G.localStorage = new Storage('local');
  G.sessionStorage = new Storage('session');

  // ---------------------------------------------------------------- URL API
  function urlDecodePart(s) {
    s = String(s).replace(/\+/g, ' ');
    try { return decodeURIComponent(s); } catch (e) { return s; }
  }
  function urlEncodePart(v) {
    return encodeURIComponent(String(v)).replace(/[!'()~]/g, function (c) {
      return '%' + c.charCodeAt(0).toString(16).toUpperCase();
    }).replace(/%20/g, '+');
  }
  function URLSearchParams(init) {
    this.__pairs = [];
    this.__onChange = null;
    this.__parseInit(init);
  }
  URLSearchParams.prototype.__parseInit = function (init) {
    this.__pairs = [];
    if (init === undefined || init === null) return;
    if (init instanceof URLSearchParams) {
      for (var i = 0; i < init.__pairs.length; i++) this.__pairs.push([init.__pairs[i][0], init.__pairs[i][1]]);
      return;
    }
    if (typeof init === 'object') {
      if (Array.isArray(init)) {
        for (var j = 0; j < init.length; j++) {
          var pair = init[j];
          if (!pair || pair.length < 2) throw new TypeError('URLSearchParams sequence entries must have two items');
          this.__pairs.push([String(pair[0]), String(pair[1])]);
        }
      } else {
        var keys = Object.keys(init);
        for (var k = 0; k < keys.length; k++) this.__pairs.push([String(keys[k]), String(init[keys[k]])]);
      }
      return;
    }
    var s = String(init);
    if (s.charAt(0) === '?') s = s.slice(1);
    var parts = s.split('&');
    for (var p = 0; p < parts.length; p++) {
      if (!parts[p]) continue;
      var eq = parts[p].indexOf('=');
      var name = eq < 0 ? parts[p] : parts[p].slice(0, eq);
      var value = eq < 0 ? '' : parts[p].slice(eq + 1);
      this.__pairs.push([urlDecodePart(name), urlDecodePart(value)]);
    }
  };
  URLSearchParams.prototype.__reset = function (query) {
    var cb = this.__onChange;
    this.__onChange = null;
    this.__parseInit(query);
    this.__onChange = cb;
  };
  URLSearchParams.prototype.__notify = function () {
    if (this.__onChange) this.__onChange(this.toString());
  };
  defMethod(URLSearchParams.prototype, 'append', function (name, value) {
    this.__pairs.push([String(name), String(value)]);
    this.__notify();
  });
  defMethod(URLSearchParams.prototype, 'delete', function (name) {
    name = String(name);
    var kept = [];
    for (var i = 0; i < this.__pairs.length; i++) if (this.__pairs[i][0] !== name) kept.push(this.__pairs[i]);
    this.__pairs = kept;
    this.__notify();
  });
  defMethod(URLSearchParams.prototype, 'get', function (name) {
    name = String(name);
    for (var i = 0; i < this.__pairs.length; i++) if (this.__pairs[i][0] === name) return this.__pairs[i][1];
    return null;
  });
  defMethod(URLSearchParams.prototype, 'getAll', function (name) {
    name = String(name);
    var out = [];
    for (var i = 0; i < this.__pairs.length; i++) if (this.__pairs[i][0] === name) out.push(this.__pairs[i][1]);
    return out;
  });
  defMethod(URLSearchParams.prototype, 'has', function (name) {
    name = String(name);
    for (var i = 0; i < this.__pairs.length; i++) if (this.__pairs[i][0] === name) return true;
    return false;
  });
  defMethod(URLSearchParams.prototype, 'set', function (name, value) {
    name = String(name);
    var kept = [], added = false;
    for (var i = 0; i < this.__pairs.length; i++) {
      if (this.__pairs[i][0] === name) {
        if (!added) { kept.push([name, String(value)]); added = true; }
      } else kept.push(this.__pairs[i]);
    }
    if (!added) kept.push([name, String(value)]);
    this.__pairs = kept;
    this.__notify();
  });
  defMethod(URLSearchParams.prototype, 'sort', function () {
    for (var i = 1; i < this.__pairs.length; i++) {
      var cur = this.__pairs[i];
      var j = i - 1;
      while (j >= 0 && this.__pairs[j][0] > cur[0]) { this.__pairs[j + 1] = this.__pairs[j]; j--; }
      this.__pairs[j + 1] = cur;
    }
    this.__notify();
  });
  defMethod(URLSearchParams.prototype, 'toString', function () {
    var out = [];
    for (var i = 0; i < this.__pairs.length; i++)
      out.push(urlEncodePart(this.__pairs[i][0]) + '=' + urlEncodePart(this.__pairs[i][1]));
    return out.join('&');
  });
  defMethod(URLSearchParams.prototype, 'forEach', function (fn, thisArg) {
    if (typeof fn !== 'function') throw new TypeError('URLSearchParams.forEach requires a function');
    for (var i = 0; i < this.__pairs.length; i++) fn.call(thisArg, this.__pairs[i][1], this.__pairs[i][0], this);
  });
  defMethod(URLSearchParams.prototype, 'entries', function () {
    var out = [];
    for (var i = 0; i < this.__pairs.length; i++) out.push([this.__pairs[i][0], this.__pairs[i][1]]);
    return out;
  });
  defMethod(URLSearchParams.prototype, 'keys', function () {
    var out = [];
    for (var i = 0; i < this.__pairs.length; i++) out.push(this.__pairs[i][0]);
    return out;
  });
  defMethod(URLSearchParams.prototype, 'values', function () {
    var out = [];
    for (var i = 0; i < this.__pairs.length; i++) out.push(this.__pairs[i][1]);
    return out;
  });
  defGet(URLSearchParams.prototype, 'size', function () { return this.__pairs.length; });
  if (typeof Symbol !== 'undefined' && Symbol.iterator) {
    URLSearchParams.prototype[Symbol.iterator] = URLSearchParams.prototype.entries;
  }

  function URL(input, base) {
    if (!(this instanceof URL)) throw new TypeError("Failed to construct 'URL'");
    if (arguments.length < 1) throw new TypeError("Failed to construct 'URL': 1 argument required");
    var parts = H('url_parse', String(input), base === undefined ? null : String(base));
    if (!parts) throw new TypeError('Invalid URL');
    this.__parts = parts;
    this.__href = parts[0];
    this.__params = null;
  }
  function urlSetParts(u, parts) {
    u.__parts = parts;
    u.__href = parts[0];
    if (u.__params) u.__params.__reset(parts[8]);
  }
  function urlSetHref(u, value, base) {
    var p = H('url_parse', String(value), base === undefined ? null : base);
    if (!p) throw new TypeError('Invalid URL');
    urlSetParts(u, p);
  }
  function urlAuthPrefix(p) {
    if (!p[2] && !p[3]) return '';
    return p[2] + (p[3] ? ':' + p[3] : '') + '@';
  }
  function urlRepack(u, scheme, host, path, search, hash) {
    var next = scheme + '//' + host + path + search + hash;
    urlSetHref(u, next, null);
  }
  defGetSet(URL.prototype, 'href', function () { return this.__href; },
    function (v) { urlSetHref(this, String(v), this.__href); });
  defGetSet(URL.prototype, 'protocol', function () { return this.__parts[1]; }, function (v) {
    var s = String(v).toLowerCase();
    if (s.charAt(s.length - 1) !== ':') s += ':';
    if (!/^[a-z][a-z0-9+.-]*:$/.test(s)) throw new TypeError('Invalid URL protocol');
    var idx = this.__href.indexOf(':');
    urlSetHref(this, s + this.__href.slice(idx + 1), null);
  });
  defGetSet(URL.prototype, 'username', function () { return this.__parts[2]; }, function (v) {
    var p = this.__parts, user = String(v), pass = p[3];
    var auth = (user || pass) ? user + (pass ? ':' + pass : '') + '@' : '';
    urlRepack(this, p[1], auth + p[4], p[7], p[8], p[9]);
  });
  defGetSet(URL.prototype, 'password', function () { return this.__parts[3]; }, function (v) {
    var p = this.__parts, user = p[2], pass = String(v);
    var auth = (user || pass) ? user + (pass ? ':' + pass : '') + '@' : '';
    urlRepack(this, p[1], auth + p[4], p[7], p[8], p[9]);
  });
  defGetSet(URL.prototype, 'host', function () { return this.__parts[4]; }, function (v) {
    var p = this.__parts;
    urlRepack(this, p[1], urlAuthPrefix(p) + String(v), p[7], p[8], p[9]);
  });
  defGetSet(URL.prototype, 'hostname', function () { return this.__parts[5]; }, function (v) {
    var p = this.__parts;
    urlRepack(this, p[1], urlAuthPrefix(p) + String(v) + (p[6] ? ':' + p[6] : ''), p[7], p[8], p[9]);
  });
  defGetSet(URL.prototype, 'port', function () { return this.__parts[6]; }, function (v) {
    var p = this.__parts;
    var s = String(v);
    urlRepack(this, p[1], urlAuthPrefix(p) + p[5] + (s ? ':' + s : ''), p[7], p[8], p[9]);
  });
  defGetSet(URL.prototype, 'pathname', function () { return this.__parts[7]; }, function (v) {
    var p = this.__parts;
    var s = String(v);
    if (s.charAt(0) !== '/') s = '/' + s;
    urlRepack(this, p[1], urlAuthPrefix(p) + p[4], s, p[8], p[9]);
  });
  defGetSet(URL.prototype, 'search', function () { return this.__parts[8]; }, function (v) {
    var p = this.__parts;
    var s = String(v);
    if (s === '?') s = '';
    else if (s && s.charAt(0) !== '?') s = '?' + s;
    urlRepack(this, p[1], urlAuthPrefix(p) + p[4], p[7], s, p[9]);
  });
  defGetSet(URL.prototype, 'hash', function () { return this.__parts[9]; }, function (v) {
    var p = this.__parts;
    var s = String(v);
    if (s === '#') s = '';
    else if (s && s.charAt(0) !== '#') s = '#' + s;
    urlRepack(this, p[1], urlAuthPrefix(p) + p[4], p[7], p[8], s);
  });
  defGet(URL.prototype, 'origin', function () { return this.__parts[10]; });
  defGet(URL.prototype, 'searchParams', function () {
    if (!this.__params) {
      var self = this;
      this.__params = new URLSearchParams(this.__parts[8]);
      this.__params.__onChange = function (query) {
        var p = self.__parts;
        urlSetHref(self, p[1] + '//' + urlAuthPrefix(p) + p[4] + p[7] + (query ? '?' + query : '') + p[9], null);
      };
    }
    return this.__params;
  });
  defMethod(URL.prototype, 'toString', function () { return this.__href; });
  defMethod(URL.prototype, 'toJSON', function () { return this.__href; });
  URL.canParse = function (input, base) {
    return H('url_parse', String(input), base === undefined ? null : String(base)) !== null;
  };
  URL.parse = function (input, base) {
    try { return new URL(input, base); } catch (e) { return null; }
  };
  G.URL = URL;
  G.URLSearchParams = URLSearchParams;

  // ------------------------------------------------------- fetch / Response
  function Headers(init) {
    this.__map = new Map();
    if (init) {
      if (init instanceof Headers) {
        var self = this;
        init.forEach(function (v, k) { self.append(k, v); });
      } else if (Array.isArray(init)) {
        for (var i = 0; i < init.length; i++) this.append(init[i][0], init[i][1]);
      } else if (typeof init === 'object') {
        var keys = Object.keys(init);
        for (var j = 0; j < keys.length; j++) this.append(keys[j], init[keys[j]]);
      }
    }
  }
  defMethod(Headers.prototype, 'append', function (name, value) {
    name = String(name).toLowerCase();
    value = String(value).replace(/^\s+|\s+$/g, '');
    var cur = this.__map.get(name);
    if (cur === undefined) this.__map.set(name, value);
    else this.__map.set(name, cur + ', ' + value);
  });
  defMethod(Headers.prototype, 'set', function (name, value) {
    name = String(name).toLowerCase();
    this.__map.set(name, String(value).replace(/^\s+|\s+$/g, ''));
  });
  defMethod(Headers.prototype, 'get', function (name) {
    var v = this.__map.get(String(name).toLowerCase());
    return v === undefined ? null : v;
  });
  defMethod(Headers.prototype, 'has', function (name) { return this.__map.has(String(name).toLowerCase()); });
  defMethod(Headers.prototype, 'delete', function (name) { this.__map.delete(String(name).toLowerCase()); });
  defMethod(Headers.prototype, 'forEach', function (fn, thisArg) {
    var self = this;
    this.__map.forEach(function (v, k) { fn.call(thisArg, v, k, self); });
  });
  defMethod(Headers.prototype, 'entries', function () {
    var out = [];
    this.__map.forEach(function (v, k) { out.push([k, v]); });
    return out;
  });
  defMethod(Headers.prototype, 'keys', function () {
    var out = [];
    this.__map.forEach(function (v, k) { out.push(k); });
    return out;
  });
  defMethod(Headers.prototype, 'values', function () {
    var out = [];
    this.__map.forEach(function (v, k) { out.push(v); });
    return out;
  });

  function Response(body, init) {
    if (!(this instanceof Response)) return new Response(body, init);
    this.__body = body === undefined || body === null ? '' : String(body);
    this.__used = false;
    var status = init && init.status !== undefined ? Number(init.status) : 200;
    this.status = status;
    this.statusText = init && init.statusText !== undefined ? String(init.statusText) : '';
    this.headers = init && init.headers instanceof Headers ? init.headers : new Headers(init && init.headers);
    this.url = '';
    this.type = 'default';
    this.redirected = false;
  }
  defGet(Response.prototype, 'ok', function () { return this.status >= 200 && this.status < 300; });
  defGetSet(Response.prototype, 'bodyUsed', function () { return this.__used; }, function () {});
  defMethod(Response.prototype, 'text', function () {
    this.__used = true;
    return Promise.resolve(this.__body);
  });
  defMethod(Response.prototype, 'json', function () {
    this.__used = true;
    var body = this.__body;
    return new Promise(function (resolve, reject) {
      try { resolve(JSON.parse(body)); } catch (e) { reject(e); }
    });
  });
  defMethod(Response.prototype, 'arrayBuffer', function () {
    this.__used = true;
    var body = this.__body;
    return Promise.resolve(body);
  });
  defMethod(Response.prototype, 'blob', function () {
    this.__used = true;
    var body = this.__body;
    return Promise.resolve({ size: body.length, type: this.headers.get('content-type') || '', text: function () { return Promise.resolve(body); } });
  });
  defMethod(Response.prototype, 'clone', function () {
    var r = new Response(this.__body, { status: this.status, statusText: this.statusText, headers: this.headers });
    r.url = this.url; r.type = this.type; r.redirected = this.redirected;
    return r;
  });
  Response.error = function () { var r = new Response('', { status: 0 }); r.type = 'error'; return r; };
  Response.redirect = function (url, status) {
    var r = new Response('', { status: status || 302 });
    r.headers.set('location', String(url));
    return r;
  };

  function Request(input, init) {
    if (!(this instanceof Request)) return new Request(input, init);
    init = init || {};
    var base = (input && typeof input === 'object' && input.url) ? input : null;
    var url0 = base ? base.url : String(input);
    var resolved = H('resolve_url', url0);
    this.url = resolved || url0;
    var m = init.method !== undefined ? init.method : (base ? base.method : 'GET');
    this.method = String(m).toUpperCase();
    this.headers = init.headers !== undefined ? new Headers(init.headers) : (base ? new Headers(base.headers) : new Headers());
    var b = init.body !== undefined ? init.body : (base ? base.__body : null);
    this.__body = b === null || b === undefined ? null : String(b);
    this.body = this.__body;
    this.mode = init.mode !== undefined ? String(init.mode) : (base ? base.mode : 'cors');
    this.credentials = init.credentials !== undefined ? String(init.credentials) : (base ? base.credentials : 'same-origin');
    this.redirect = init.redirect !== undefined ? String(init.redirect) : (base ? base.redirect : 'follow');
  }
  defMethod(Request.prototype, 'text', function () { return Promise.resolve(this.__body === null ? '' : this.__body); });
  defMethod(Request.prototype, 'json', function () {
    var b = this.__body || '';
    return new Promise(function (res, rej) { try { res(JSON.parse(b)); } catch (e) { rej(e); } });
  });

  var requestPending = new Map();
  var nextXhrId = 1;
  function startRequest(kind, url, method, headers, body, mode, credentials, redirect) {
    var pairs = [];
    if (headers && headers.entries) {
      var es = headers.entries();
      for (var i = 0; i < es.length; i++) pairs.push([es[i][0], es[i][1]]);
    } else if (Array.isArray(headers)) {
      pairs = headers;
    }
    return H('fetch_start', String(url), String(method), pairs, body === null || body === undefined ? null : String(body),
             String(mode), String(credentials), String(redirect));
  }
  function fetch(input, init) {
    return new Promise(function (resolve, reject) {
      try {
        var req = new Request(input, init);
        var body = req.__body;
        if (req.method === 'GET' || req.method === 'HEAD') body = null;
        var id = startRequest('fetch', req.url, req.method, req.headers, body, req.mode, req.credentials, req.redirect);
        requestPending.set(id, { kind: 'fetch', resolve: resolve, reject: reject });
      } catch (e) { reject(new TypeError(String(e && e.message ? e.message : e) || 'Failed to fetch')); }
    });
  }
  G.fetch = fetch;
  G.Headers = Headers;
  G.Request = Request;
  G.Response = Response;

  G.__btui_request_done = function (id, result) {
    var p = requestPending.get(id);
    if (!p) return;
    requestPending.delete(id);
    if (p.kind === 'fetch') {
      if (result.error !== null && result.error !== undefined) {
        p.reject(new TypeError(String(result.error) || 'Failed to fetch'));
        return;
      }
      var headers = new Headers();
      if (!result.opaque && result.headers) {
        for (var i = 0; i < result.headers.length; i++) {
          try { headers.append(result.headers[i][0], result.headers[i][1]); } catch (e) {}
        }
      }
      var resp = new Response(result.body === null || result.body === undefined ? '' : result.body,
        { status: Number(result.status) || 0, statusText: result.statusText || '', headers: headers });
      resp.url = result.url || '';
      resp.type = result.opaqueRedirect ? 'opaqueredirect' : (result.opaque ? 'opaque' : 'cors');
      resp.redirected = !!result.redirected;
      p.resolve(resp);
    } else if (p.kind === 'xhr') {
      finishXhr(p.xhr, result);
    }
  };

  // -------------------------------------------------------- XMLHttpRequest
  function XHR() {
    this.readyState = 0;
    this.status = 0;
    this.statusText = '';
    this.responseText = '';
    this.response = '';
    this.responseURL = '';
    this.responseType = '';
    this.responseXML = null;
    this.withCredentials = false;
    this.timeout = 0;
    this.onreadystatechange = null;
    this.onloadstart = null;
    this.onprogress = null;
    this.onload = null;
    this.onerror = null;
    this.onabort = null;
    this.ontimeout = null;
    this.onloadend = null;
    this.__reqId = 0;
    this.__method = 'GET';
    this.__url = '';
    this.__async = true;
    this.__sent = false;
    this.__aborted = false;
    this.__reqHeaders = [];
    this.__respHeaders = [];
    this.__listeners = new Map();
    this.upload = { addEventListener: function () {}, removeEventListener: function () {} };
  }
  var XHRProto = XHR.prototype;
  XHRProto.addEventListener = function (type, fn) {
    if (typeof fn !== 'function') return;
    var key = String(type).toLowerCase();
    var arr = this.__listeners.get(key);
    if (!arr) { arr = []; this.__listeners.set(key, arr); }
    if (arr.indexOf(fn) < 0) arr.push(fn);
  };
  XHRProto.removeEventListener = function (type, fn) {
    var key = String(type).toLowerCase();
    var arr = this.__listeners.get(key);
    if (!arr) return;
    var i = arr.indexOf(fn);
    if (i >= 0) arr.splice(i, 1);
  };
  XHRProto.dispatchEvent = function (ev) { fireXhrEvent(this, ev.type, ev); return true; };
  function fireXhrEvent(xhr, type, existing) {
    var ev = existing || new Event(type, { bubbles: false, cancelable: false });
    ev.target = xhr;
    ev.currentTarget = xhr;
    var prop = xhr['on' + String(type).toLowerCase()];
    if (typeof prop === 'function') prop.call(xhr, ev);
    var arr = xhr.__listeners.get(String(type).toLowerCase());
    if (arr) {
      var snap = arr.slice();
      for (var i = 0; i < snap.length; i++) snap[i].call(xhr, ev);
    }
  }
  XHRProto.open = function (method, url, async, user, password) {
    this.__method = String(method).toUpperCase();
    var resolved = H('resolve_url', String(url));
    this.__url = resolved || String(url);
    this.__async = async === undefined ? true : !!async;
    this.__sent = false;
    this.__aborted = false;
    this.__reqId = 0;
    this.__reqHeaders = [];
    this.__respHeaders = [];
    this.status = 0;
    this.statusText = '';
    this.responseText = '';
    this.response = '';
    this.responseURL = '';
    this.readyState = 1;
    fireXhrEvent(this, 'readystatechange');
  };
  XHRProto.setRequestHeader = function (name, value) {
    if (this.readyState !== 1) throw new Error('InvalidStateError: XMLHttpRequest is not opened');
    name = String(name);
    value = String(value).replace(/^\s+|\s+$/g, '');
    for (var i = 0; i < this.__reqHeaders.length; i++) {
      if (this.__reqHeaders[i][0].toLowerCase() === name.toLowerCase()) {
        this.__reqHeaders[i][1] += ', ' + value;
        return;
      }
    }
    this.__reqHeaders.push([name, value]);
  };
  function xhrResponseValue(xhr) {
    if (xhr.responseType === 'json') {
      if (!xhr.responseText) return null;
      try { return JSON.parse(xhr.responseText); } catch (e) { return null; }
    }
    return xhr.responseText;
  }
  function finishXhr(xhr, res) {
    if (!xhr.__sent || xhr.__aborted) return;
    xhr.__reqId = 0;
    if (res.error !== null && res.error !== undefined) {
      xhr.status = 0;
      xhr.statusText = '';
      xhr.responseText = '';
      xhr.response = xhr.responseType === 'json' ? null : '';
      xhr.readyState = 4;
      fireXhrEvent(xhr, 'readystatechange');
      fireXhrEvent(xhr, 'error');
      fireXhrEvent(xhr, 'loadend');
      return;
    }
    xhr.status = Number(res.status) || 0;
    xhr.statusText = res.statusText || '';
    xhr.responseURL = res.url || '';
    xhr.__respHeaders = res.headers || [];
    xhr.readyState = 2;
    fireXhrEvent(xhr, 'readystatechange');
    xhr.readyState = 3;
    fireXhrEvent(xhr, 'readystatechange');
    xhr.responseText = res.body === null || res.body === undefined ? '' : String(res.body);
    xhr.response = xhrResponseValue(xhr);
    xhr.readyState = 4;
    xhr.response = xhrResponseValue(xhr);
    fireXhrEvent(xhr, 'readystatechange');
    fireXhrEvent(xhr, 'load');
    fireXhrEvent(xhr, 'loadend');
  }
  XHRProto.send = function (body) {
    if (this.readyState !== 1) throw new Error('InvalidStateError: XMLHttpRequest is not opened');
    if (this.__sent) throw new Error('InvalidStateError: XMLHttpRequest already sent');
    this.__sent = true;
    var b = body === undefined || body === null ? null : String(body);
    if (this.__method === 'GET' || this.__method === 'HEAD') b = null;
    fireXhrEvent(this, 'loadstart');
    var creds = this.withCredentials ? 'include' : 'same-origin';
    var hdrs = [];
    for (var i = 0; i < this.__reqHeaders.length; i++) hdrs.push([this.__reqHeaders[i][0], this.__reqHeaders[i][1]]);
    if (this.__async) {
      try {
        var id = H('fetch_start', this.__url, this.__method, hdrs, b, 'cors', creds, 'follow');
        this.__reqId = id;
        requestPending.set(id, { kind: 'xhr', xhr: this });
      } catch (e) {
        var self = this;
        G.setTimeout(function () { finishXhr(self, { error: String(e && e.message ? e.message : e) }); }, 0);
      }
    } else {
      var result = null;
      try {
        result = H('fetch_sync', this.__url, this.__method, hdrs, b, 'cors', creds, 'follow');
      } catch (e) {
        result = { error: String(e && e.message ? e.message : e) };
      }
      finishXhr(this, result);
    }
  };
  XHRProto.abort = function () {
    if (this.__reqId) {
      requestPending.delete(this.__reqId);
      this.__reqId = 0;
      this.__aborted = true;
      this.readyState = 4;
      this.status = 0;
      fireXhrEvent(this, 'readystatechange');
      fireXhrEvent(this, 'abort');
      fireXhrEvent(this, 'loadend');
      this.readyState = 0;
    }
  };
  XHRProto.getResponseHeader = function (name) {
    if (this.readyState < 2) return null;
    name = String(name).toLowerCase();
    for (var i = 0; i < this.__respHeaders.length; i++) {
      if (String(this.__respHeaders[i][0]).toLowerCase() === name) return String(this.__respHeaders[i][1]);
    }
    return null;
  };
  XHRProto.getAllResponseHeaders = function () {
    if (this.readyState < 2) return '';
    var out = '';
    for (var i = 0; i < this.__respHeaders.length; i++) out += this.__respHeaders[i][0] + ': ' + this.__respHeaders[i][1] + '\r\n';
    return out;
  };
  XHRProto.overrideMimeType = function () {};
  XHR.UNSENT = 0; XHR.OPENED = 1; XHR.HEADERS_RECEIVED = 2; XHR.LOADING = 3; XHR.DONE = 4;
  XHRProto.UNSENT = 0; XHRProto.OPENED = 1; XHRProto.HEADERS_RECEIVED = 2; XHRProto.LOADING = 3; XHRProto.DONE = 4;
  G.XMLHttpRequest = XHR;

  // ------------------------------------------------------------ FontFace API
  function ffaceStr(v, def) { return v === undefined || v === null ? def : String(v); }
  function ffaceStrip(v) {
    v = String(v === undefined || v === null ? '' : v).trim();
    if (v.length >= 2 && ((v.charAt(0) === '"' && v.charAt(v.length - 1) === '"') ||
        (v.charAt(0) === "'" && v.charAt(v.length - 1) === "'"))) {
      var out = '';
      for (var i = 1; i < v.length - 1; i++) {
        if (v.charAt(i) === '\\' && i + 1 < v.length - 1) { out += v.charAt(++i); continue; }
        out += v.charAt(i);
      }
      return out;
    }
    return v;
  }
  function FontFace(family, source, descriptors) {
    if (!(this instanceof FontFace)) throw new TypeError("Failed to construct 'FontFace'");
    if (arguments.length < 2) throw new TypeError('FontFace requires family and source');
    descriptors = descriptors || {};
    this.family = ffaceStrip(family);
    this.__source = String(source);
    this.style = ffaceStr(descriptors.style, 'normal');
    this.weight = ffaceStr(descriptors.weight, 'normal');
    this.stretch = ffaceStr(descriptors.stretch, 'normal');
    this.unicodeRange = ffaceStr(descriptors.unicodeRange, 'U+0-10FFFF');
    this.display = ffaceStr(descriptors.display, 'auto');
    this.sizeAdjust = ffaceStr(descriptors.sizeAdjust, '100%');
    this.ascentOverride = ffaceStr(descriptors.ascentOverride, 'normal');
    this.descentOverride = ffaceStr(descriptors.descentOverride, 'normal');
    this.lineGapOverride = ffaceStr(descriptors.lineGapOverride, 'normal');
    this.status = 'unloaded';
    this.__set = null;
    this.__baseURL = '';
    this.__resolve = null;
    this.__reject = null;
    this.__rejectedResolve = null;
    this.__rejectedReject = null;
    this.__loadScheduled = false;
    var self = this;
    this.loaded = new Promise(function (resolve, reject) { self.__resolve = resolve; self.__reject = reject; });
    this.rejected = new Promise(function (resolve, reject) { self.__rejectedResolve = resolve; self.__rejectedReject = reject; });
    this.loaded.catch(function () {});
    this.rejected.catch(function () {});
  }
  FontFace.prototype.__performLoad = function () {
    var self = this;
    var res = null;
    try {
      res = H('font_load_face', this.family, this.__source, this.weight, this.style, this.stretch,
        this.unicodeRange, this.display, this.sizeAdjust, this.ascentOverride, this.descentOverride, this.lineGapOverride,
        this.__baseURL || '');
    } catch (e) { res = [0, String(e && e.message ? e.message : e)]; }
    if (res && Number(res[0]) === 1) {
      this.status = 'loaded';
      this.__url = String(res[1] || '');
      if (this.__resolve) { var okResolve = this.__resolve; this.__resolve = null; this.__reject = null; okResolve(this); }
      if (this.__rejectedResolve) { var okRejected = this.__rejectedResolve; this.__rejectedResolve = null; this.__rejectedReject = null; okRejected(this); }
      if (this.__set) this.__set.__settleLoad(this, true);
      return this.loaded;
    }
    var msg = res && res[1] ? String(res[1]) : 'NetworkError: Failed to load font';
    var err = new Error(msg);
    err.name = msg.indexOf('SyntaxError') === 0 ? 'SyntaxError' : 'NetworkError';
    this.status = 'error';
    if (this.__reject) { var rej = this.__reject; this.__resolve = null; this.__reject = null; rej(err); }
    if (this.__rejectedReject) { var rejRejected = this.__rejectedReject; this.__rejectedResolve = null; this.__rejectedReject = null; rejRejected(err); }
    if (this.__set) this.__set.__settleLoad(this, false);
    return this.loaded;
  };
  FontFace.prototype.__startLoad = function () {
    if (this.__loadScheduled || this.status === 'loaded' || this.status === 'error') return;
    this.__loadScheduled = true;
    var self = this;
    G.setTimeout(function () { self.__loadScheduled = false; self.__performLoad(); }, 0);
  };
  FontFace.prototype.load = function () {
    if (this.status === 'loaded') return Promise.resolve(this);
    if (this.status === 'loading') return this.loaded;
    this.status = 'loading';
    if (this.__set) this.__set.__beginLoad(this);
    this.__startLoad();
    return this.loaded;
  };
  function FontFaceSet() {
    this.__faces = [];
    this.__listeners = Object.create(null);
    this.__pending = 0;
    this.__doneBatch = [];
    this.__errorBatch = [];
    this.__readyResolve = null;
    this.__readyPromise = Promise.resolve(this);
    this.onloading = null;
    this.onloadingdone = null;
    this.onloadingerror = null;
  }
  defGet(FontFaceSet.prototype, 'size', function () { return this.__faces.length; });
  defGet(FontFaceSet.prototype, 'status', function () { return this.__pending > 0 ? 'loading' : 'loaded'; });
  defGet(FontFaceSet.prototype, 'ready', function () { return this.__readyPromise; });
  FontFaceSet.prototype.__notify = function (type, faces) {
    var ev = new Event(type);
    ev.fontfaces = faces ? faces.slice() : [];
    var arr = this.__listeners[type];
    if (arr) { var snap = arr.slice(); for (var i = 0; i < snap.length; i++) snap[i].call(this, ev); }
    var prop = this['on' + type];
    if (typeof prop === 'function') prop.call(this, ev);
  };
  FontFaceSet.prototype.addEventListener = function (type, fn) {
    type = String(type).toLowerCase();
    if (typeof fn !== 'function') return;
    if (!this.__listeners[type]) this.__listeners[type] = [];
    if (this.__listeners[type].indexOf(fn) < 0) this.__listeners[type].push(fn);
  };
  FontFaceSet.prototype.removeEventListener = function (type, fn) {
    var arr = this.__listeners[String(type).toLowerCase()];
    if (!arr) return;
    for (var i = arr.length - 1; i >= 0; i--) if (arr[i] === fn) arr.splice(i, 1);
  };
  FontFaceSet.prototype.__beginLoad = function (face) {
    if (this.__pending === 0) {
      var self = this;
      this.__readyPromise = new Promise(function (resolve) { self.__readyResolve = resolve; });
      this.__doneBatch = [];
      this.__errorBatch = [];
    }
    this.__pending++;
    this.__notify('loading', [face]);
  };
  FontFaceSet.prototype.__settleLoad = function (face, ok) {
    if (ok) this.__doneBatch.push(face); else this.__errorBatch.push(face);
    if (this.__pending > 0) this.__pending--;
    if (this.__pending === 0) {
      if (this.__doneBatch.length) this.__notify('loadingdone', this.__doneBatch);
      if (this.__errorBatch.length) this.__notify('loadingerror', this.__errorBatch);
      this.__doneBatch = [];
      this.__errorBatch = [];
      if (this.__readyResolve) { var res = this.__readyResolve; this.__readyResolve = null; res(this); }
    }
  };
  FontFaceSet.prototype.__addInternal = function (face) {
    if (this.__faces.indexOf(face) >= 0) return false;
    this.__faces.push(face);
    face.__set = this;
    return true;
  };
  FontFaceSet.prototype.add = function (face) {
    if (!(face instanceof FontFace)) throw new TypeError('FontFaceSet.add requires a FontFace');
    this.__addInternal(face);
    return this;
  };
  FontFaceSet.prototype.delete = function (face) {
    var i = this.__faces.indexOf(face);
    if (i < 0) return false;
    this.__faces.splice(i, 1);
    if (face.__set === this) face.__set = null;
    return true;
  };
  FontFaceSet.prototype.clear = function () {
    for (var i = 0; i < this.__faces.length; i++) if (this.__faces[i].__set === this) this.__faces[i].__set = null;
    this.__faces = [];
  };
  FontFaceSet.prototype.has = function (face) { return this.__faces.indexOf(face) >= 0; };
  FontFaceSet.prototype.forEach = function (fn, thisArg) {
    var snap = this.__faces.slice();
    for (var i = 0; i < snap.length; i++) fn.call(thisArg, snap[i], snap[i], this);
  };
  FontFaceSet.prototype.values = function () { return this.__faces.slice(); };
  FontFaceSet.prototype.keys = function () { return this.__faces.slice(); };
  FontFaceSet.prototype.entries = function () {
    var out = []; for (var i = 0; i < this.__faces.length; i++) out.push([this.__faces[i], this.__faces[i]]);
    return out;
  };
  if (typeof Symbol !== 'undefined' && Symbol.iterator) {
    FontFaceSet.prototype[Symbol.iterator] = function () { return this.__faces.slice(); };
  }
  function ffaceFontFamilies(font) {
    var s = String(font || '').trim(), rest = s, i = 0, quote = '', depth = 0;
    var tokens = [], cur = '';
    for (; i < s.length; i++) {
      var c = s.charAt(i);
      if (quote) { cur += c; if (c === quote && s.charAt(i - 1) !== '\\') quote = ''; continue; }
      if (c === '"' || c === "'") { quote = c; cur += c; continue; }
      if (c === '(') depth++;
      else if (c === ')' && depth) depth--;
      if (/\s/.test(c) && depth === 0) { if (cur) { tokens.push(cur); cur = ''; } continue; }
      cur += c;
    }
    if (cur) tokens.push(cur);
    var sizeRe = /^(?:\d*\.?\d+)(?:px|em|rem|pt|pc|in|cm|mm|q|ch|ex|cap|ic|lh|rlh|vw|vh|vmin|vmax|%)$/i;
    var start = 0;
    for (var ti = 0; ti < tokens.length; ti++) {
      var base = tokens[ti].split('/')[0];
      if (sizeRe.test(base)) { start = ti + 1; break; }
    }
    rest = tokens.slice(start).join(' ');
    if (!rest) rest = s;
    var out = [], seg = '', q = '', d = 0;
    for (var j = 0; j < rest.length; j++) {
      var ch = rest.charAt(j);
      if (q) { seg += ch; if (ch === q && rest.charAt(j - 1) !== '\\') q = ''; continue; }
      if (ch === '"' || ch === "'") { q = ch; seg += ch; continue; }
      if (ch === '(') d++;
      else if (ch === ')' && d) d--;
      if (ch === ',' && d === 0) { if (seg.trim()) out.push(ffaceStrip(seg).toLowerCase()); seg = ''; continue; }
      seg += ch;
    }
    if (seg.trim()) out.push(ffaceStrip(seg).toLowerCase());
    return out;
  }
  function ffaceMatchingFamilies(font) {
    var fams = ffaceFontFamilies(font), out = [];
    for (var i = 0; i < documentFonts.__faces.length; i++) {
      var f = documentFonts.__faces[i];
      if (fams.indexOf(ffaceStrip(f.family).toLowerCase()) >= 0) out.push(f);
    }
    return out;
  }
  FontFaceSet.prototype.load = function (font, text) {
    var faces = ffaceMatchingFamilies(font);
    var jobs = [];
    for (var i = 0; i < faces.length; i++) {
      if (faces[i].status === 'unloaded') jobs.push(faces[i].load());
      else if (faces[i].status === 'loading') jobs.push(faces[i].loaded);
      else if (faces[i].status === 'loaded') jobs.push(Promise.resolve(faces[i]));
    }
    var p = Promise.resolve([]);
    for (var ji = 0; ji < jobs.length; ji++) {
      p = p.then((function (job) {
        return function (arr) {
          return job.then(function (face) { arr.push(face); return arr; });
        };
      })(jobs[ji]));
    }
    return p.then(function (arr) {
      var out = [];
      for (var j = 0; j < arr.length; j++) if (arr[j] && arr[j].status === 'loaded') out.push(arr[j]);
      return out;
    });
  };
  FontFaceSet.prototype.check = function (font, text) {
    var faces = ffaceMatchingFamilies(font);
    if (!faces.length) return true;
    for (var i = 0; i < faces.length; i++) if (faces[i].status !== 'loaded') return false;
    return true;
  };
  var documentFonts = new FontFaceSet();
  var ffaceSeen = Object.create(null);
  function scanFontFaces() {
    if (typeof document === 'undefined' || !document.styleSheets) return;
    var sheets = [];
    try { sheets = collectSheets(); } catch (e) { return; }
    function walk(rules, baseURL) {
      if (!rules) return;
      for (var i = 0; i < rules.length; i++) {
        var r = rules[i];
        if (!r) continue;
        if (r.type === 5 || (r instanceof CSSFontFaceRule)) {
          var family = '', src = '';
          try {
            family = r.style ? r.style.getPropertyValue('font-family') : '';
            src = r.style ? r.style.getPropertyValue('src') : '';
          } catch (e) {}
          family = ffaceStrip(family);
          if (!family || !src) continue;
          var weight = ffaceStr(r.style.getPropertyValue('font-weight'), 'normal');
          var style = ffaceStr(r.style.getPropertyValue('font-style'), 'normal');
          var stretch = ffaceStr(r.style.getPropertyValue('font-stretch'), 'normal');
          var ur = ffaceStr(r.style.getPropertyValue('unicode-range'), 'U+0-10FFFF');
          var key = [baseURL || '', family.toLowerCase(), src, weight, style, stretch, ur].join('|');
          if (ffaceSeen[key]) continue;
          ffaceSeen[key] = true;
          var face = new FontFace(family, src, {
            style: style, weight: weight, stretch: stretch, unicodeRange: ur,
            display: ffaceStr(r.style.getPropertyValue('font-display'), 'auto'),
            sizeAdjust: ffaceStr(r.style.getPropertyValue('size-adjust'), '100%'),
            ascentOverride: ffaceStr(r.style.getPropertyValue('ascent-override'), 'normal'),
            descentOverride: ffaceStr(r.style.getPropertyValue('descent-override'), 'normal'),
            lineGapOverride: ffaceStr(r.style.getPropertyValue('line-gap-override'), 'normal')
          });
          face.__baseURL = baseURL || '';
          documentFonts.__addInternal(face);
          face.load();
        }
        if (r.cssRules) walk(r.cssRules, baseURL);
        try {
          if (r.styleSheet && r.styleSheet.cssRules) {
            var impBase = r.styleSheet.href || r.styleSheet.__baseURL || baseURL || '';
            walk(r.styleSheet.cssRules, impBase);
          }
        } catch (e) {}
      }
    }
    for (var si = 0; si < sheets.length; si++) {
      var sheet = sheets[si];
      var text = cssSheetRawText(sheet);
      if (text !== null) {
        if (sheet.__fontScanText === text) continue;
        var low = text.toLowerCase();
        if (low.indexOf('@font-face') < 0 && low.indexOf('@import') < 0) {
          sheet.__fontScanText = text;
          continue;
        }
      }
      var rules = null, baseURL = '';
      try { rules = sheet.cssRules; } catch (e) {}
      try {
        if (sheet.href) baseURL = String(sheet.href);
        else if (sheet.__baseURL) baseURL = String(sheet.__baseURL);
      } catch (e) {}
      if (rules) walk(rules, baseURL);
      if (text !== null) sheet.__fontScanText = text;
    }
  }
  // ---------------------------------------------------------------- document
  var documentObj = wrapRef(H('root'));
  Object.defineProperty(G, 'document', { value: documentObj, writable: false, configurable: false, enumerable: true });
  function Image(w, h) {
    var img = document.createElement('img');
    if (w !== undefined) img.setAttribute('width', String(w));
    if (h !== undefined) img.setAttribute('height', String(h));
    return img;
  }
  G.Image = Image;

  G.Event = Event;
  G.CustomEvent = CustomEvent;
  G.MouseEvent = MouseEvent;
  G.PointerEvent = PointerEvent;
  G.KeyboardEvent = KeyboardEvent;
  G.FocusEvent = FocusEvent;
  G.InputEvent = InputEvent;
  G.EventTarget = EventTarget;
  G.Node = Node;
  G.CharacterData = CharacterData;
  G.Text = Text;
  G.Comment = Comment;
  G.DocumentType = DocumentType;
  G.Element = Element;
  G.HTMLElement = HTMLElement;
  G.Document = Document;
  G.DocumentFragment = DocumentFragment;
  G.DOMTokenList = DOMTokenList;
  G.CSSStyleDeclaration = CSSStyleDeclaration;
  G.CSSStyleSheet = CSSStyleSheet;
  G.StylePropertyMap = StylePropertyMap;
  G.StylePropertyMapReadOnly = StylePropertyMap;
  G.CSSStyleValue = CSSStyleValue;
  G.CSSKeywordValue = CSSKeywordValue;
  G.CSSColorValue = CSSColorValue;
  G.CSSImageValue = CSSImageValue;
  G.CSSURLImageValue = CSSURLImageValue;
  G.CSSPositionValue = CSSPositionValue;
  G.CSSNumericValue = CSSNumericValue;
  G.CSSNumericArray = CSSNumericArray;
  G.CSSUnitValue = CSSUnitValue;
  G.CSSMathValue = CSSMathValue;
  G.CSSMathFunction = CSSMathValue;
  G.CSSMathSum = CSSMathSum;
  G.CSSMathProduct = CSSMathProduct;
  G.CSSMathMin = CSSMathMin;
  G.CSSMathMax = CSSMathMax;
  G.CSSMathClamp = CSSMathClamp;
  G.CSSMathNegate = CSSMathNegate;
  G.CSSMathInvert = CSSMathInvert;
  G.CSSTransformValue = CSSTransformValue;
  G.CSSTranslate = CSSTranslate;
  G.CSSRotate = CSSRotate;
  G.CSSScale = CSSScale;
  G.CSSSkew = CSSSkew;
  G.CSSSkewX = CSSSkewX;
  G.CSSSkewY = CSSSkewY;
  G.CSSPerspective = CSSPerspective;
  G.CSSMatrixComponent = CSSMatrixComponent;
  G.DOMMatrixReadOnly = DOMMatrixReadOnly;
  G.DOMMatrix = DOMMatrix;
  G.CSSUnparsedValue = CSSUnparsedValue;
  G.CSSVariableReferenceValue = CSSVariableReferenceValue;
  G.ScrollTimeline = ScrollTimeline;
  G.ViewTimeline = ViewTimeline;
  G.Animation = Animation;
  G.KeyframeEffect = KeyframeEffect;
  G.ViewTransition = ViewTransition;
  G.FontFace = FontFace;
  G.FontFaceSet = FontFaceSet;
  G.ResizeObserver = ResizeObserver;
  G.IntersectionObserver = IntersectionObserver;
  G.AbstractRange = AbstractRange;
  G.Range = Range;
  G.StaticRange = StaticRange;
  G.Highlight = Highlight;
  G.HighlightRegistry = HighlightRegistry;
  G.CSSRule = CSSRule;
  var ruleConsts = { UNKNOWN_RULE: 0, STYLE_RULE: 1, CHARSET_RULE: 2, IMPORT_RULE: 3, MEDIA_RULE: 4,
    FONT_FACE_RULE: 5, PAGE_RULE: 6, KEYFRAMES_RULE: 7, KEYFRAME_RULE: 8, MARGIN_RULE: 9,
    NAMESPACE_RULE: 10, COUNTER_STYLE_RULE: 11, SUPPORTS_RULE: 12, DOCUMENT_RULE: 13,
    FONT_FEATURE_VALUES_RULE: 14, VIEWPORT_RULE: 15, REGION_STYLE_RULE: 16, LAYER_BLOCK_RULE: 0 };
  for (var rck in ruleConsts) { CSSRule[rck] = ruleConsts[rck]; CSSRule.prototype[rck] = ruleConsts[rck]; }
  G.CSSStyleRule = CSSStyleRule; G.CSSImportRule = CSSImportRule; G.CSSMediaRule = CSSMediaRule;
  G.CSSSupportsRule = CSSSupportsRule; G.CSSLayerBlockRule = CSSLayerBlockRule; G.CSSContainerRule = CSSContainerRule;
  G.CSSScopeRule = CSSScopeRule; G.CSSKeyframesRule = CSSKeyframesRule; G.CSSKeyframeRule = CSSKeyframeRule;
  G.CSSFontFaceRule = CSSFontFaceRule; G.CSSPageRule = CSSPageRule; G.CSSPropertyRule = CSSPropertyRule;
  G.CSSCounterStyleRule = CSSCounterStyleRule; G.CSSNamespaceRule = CSSNamespaceRule;
  G.CSSViewTransitionRule = CSSViewTransitionRule; G.CSSPositionTryRule = CSSPositionTryRule;
  G.CSSFontFeatureValuesRule = CSSFontFeatureValuesRule; G.CSSFontPaletteValuesRule = CSSFontPaletteValuesRule;
  G.CSSRuleList = CSSRuleList; G.StyleSheetList = StyleSheetList;
  function cssUnitFactory(unit) {
    return function (v) { return new CSSUnitValue(Number(v), unit); };
  }
  G.CSS = {
    highlights: new HighlightRegistry(),
    px: cssUnitFactory('px'), cm: cssUnitFactory('cm'), mm: cssUnitFactory('mm'), 'in': cssUnitFactory('in'),
    pt: cssUnitFactory('pt'), pc: cssUnitFactory('pc'), q: cssUnitFactory('q'),
    em: cssUnitFactory('em'), rem: cssUnitFactory('rem'), ex: cssUnitFactory('ex'), ch: cssUnitFactory('ch'),
    ic: cssUnitFactory('ic'), cap: cssUnitFactory('cap'), lh: cssUnitFactory('lh'), rlh: cssUnitFactory('rlh'),
    rex: cssUnitFactory('rex'), rch: cssUnitFactory('rch'), ric: cssUnitFactory('ric'), rcap: cssUnitFactory('rcap'),
    vw: cssUnitFactory('vw'), vh: cssUnitFactory('vh'), vmin: cssUnitFactory('vmin'), vmax: cssUnitFactory('vmax'),
    vi: cssUnitFactory('vi'), vb: cssUnitFactory('vb'), svw: cssUnitFactory('svw'), svh: cssUnitFactory('svh'),
    lvw: cssUnitFactory('lvw'), lvh: cssUnitFactory('lvh'), dvw: cssUnitFactory('dvw'), dvh: cssUnitFactory('dvh'),
    cqw: cssUnitFactory('cqw'), cqh: cssUnitFactory('cqh'), cqi: cssUnitFactory('cqi'), cqb: cssUnitFactory('cqb'),
    cqmin: cssUnitFactory('cqmin'), cqmax: cssUnitFactory('cqmax'),
    percent: cssUnitFactory('percent'), number: cssUnitFactory('number'), fr: cssUnitFactory('fr'),
    deg: cssUnitFactory('deg'), rad: cssUnitFactory('rad'), grad: cssUnitFactory('grad'), turn: cssUnitFactory('turn'),
    s: cssUnitFactory('s'), ms: cssUnitFactory('ms'), hz: cssUnitFactory('hz'), khz: cssUnitFactory('khz'),
    dpi: cssUnitFactory('dpi'), dpcm: cssUnitFactory('dpcm'), dppx: cssUnitFactory('dppx'),
    escape: function (v) {
      var s = String(v), out = '';
      for (var i = 0; i < s.length; i++) {
        var c = s.charAt(i), code = s.charCodeAt(i);
        if (code === 0) out += '\\fffd ';
        else if ((code >= 1 && code <= 31) || code === 127 || (i === 0 && code >= 48 && code <= 57) ||
          (i === 1 && code >= 48 && code <= 57 && s.charAt(0) === '-')) out += '\\' + code.toString(16) + ' ';
        else if (i === 0 && c === '-' && s.length === 1) out += '\\-';
        else if (code >= 128 || c === '-' || c === '_' || /[a-zA-Z0-9]/.test(c)) out += c;
        else out += '\\' + c;
      }
      return out;
    },
    supports: function (a, b) {
      if (b !== undefined) {
        var prop = String(a).trim(), val = String(b).trim();
        if (prop.indexOf('--') === 0) return !!val && !/[{};]/.test(val);
        return H('css_supports', '(' + prop + ': ' + val + ')');
      }
      return H('css_supports', String(a));
    },
    registerProperty: function (descriptor) {
      if (descriptor === null || (typeof descriptor !== 'object' && typeof descriptor !== 'function'))
        throw new TypeError('CSS.registerProperty requires a descriptor object');
      var name = descriptor.name, syntax = descriptor.syntax, inherits = descriptor.inherits;
      if (typeof name !== 'string' || typeof syntax !== 'string' || typeof inherits !== 'boolean')
        throw new TypeError('CSS.registerProperty descriptor is missing required fields');
      if (name.length < 3 || name.indexOf('--') !== 0)
        throw new SyntaxError('Invalid custom property name');
      if (syntax.trim() === '')
        throw new SyntaxError('Invalid property syntax');
      var hasInitial = descriptor.initialValue !== undefined && descriptor.initialValue !== null;
      var initialValue = null;
      if (hasInitial) {
        if (typeof descriptor.initialValue !== 'string')
          throw new SyntaxError('Invalid initial value');
        initialValue = descriptor.initialValue;
      } else if (syntax.trim() !== '*') {
        throw new SyntaxError('initialValue is required when syntax is not "*"');
      }
      var status = H('register_property', name, syntax, inherits, initialValue);
      if (status === 'invalid') throw new SyntaxError('Invalid property registration');
      if (status === 'conflict') {
        var err = new Error('The property "' + name + '" is already registered');
        err.name = 'InvalidModificationError';
        throw err;
      }
    }
  };
  G.matchMedia = function (query) {
    var media = String(query), mql = new EventTarget();
    var handlers = Object.create(null);
    function evaluate() { return !!H('media_query', media); }
    mql.__last = evaluate(); mql.onchange = null;
    mql.addEventListener = function (type, fn) { (handlers[type] || (handlers[type] = [])).push(fn); };
    mql.removeEventListener = function (type, fn) { var a = handlers[type] || []; for (var i = a.length - 1; i >= 0; i--) if (a[i] === fn) a.splice(i, 1); };
    mql.dispatchEvent = function (ev) { var a = (handlers[ev.type] || []).slice(); ev.target = mql; for (var i = 0; i < a.length; i++) a[i].call(mql, ev); return !ev.defaultPrevented; };
    Object.defineProperty(mql, 'media', { get: function () { return media; }, enumerable: true });
    Object.defineProperty(mql, 'matches', { get: evaluate, enumerable: true });
    mql.addListener = function (fn) { this.addEventListener('change', fn); };
    mql.removeListener = function (fn) { this.removeEventListener('change', fn); };
    if (!G.__btui_mqls) G.__btui_mqls = [];
    G.__btui_mqls.push(mql);
    return mql;
  };
  G.addEventListener('DOMContentLoaded', function () { scanFontFaces(); });
  G.addEventListener('load', function () { scanFontFaces(); });
  G.__btui_link_loaded = function (href, ok) {
    var target = String(href || '');
    if (!target) return;
    var links = [];
    try { links = document.querySelectorAll('link'); } catch (e) { return; }
    for (var i = 0; i < links.length; i++) {
      var link = links[i];
      var raw = link.getAttribute('href');
      if (raw === null) continue;
      var resolved = raw;
      try { var r = H('resolve_url', raw); if (r) resolved = String(r); } catch (e) {}
      if (resolved === target || raw === target) {
        var ev = new Event(ok ? 'load' : 'error');
        ev.isTrusted = true;
        try { dispatchToId(link.__id, ev); } catch (e) {}
      }
    }
    try { scanFontFaces(); } catch (e) {}
  };
  G.__btui_viewport_changed = function () {
    var list = G.__btui_mqls || [];
    for (var i = 0; i < list.length; i++) {
      var mql = list[i], now = mql.matches;
      if (now !== mql.__last) {
        mql.__last = now;
        var change = new Event('change'); change.isTrusted = true; change.matches = now; change.media = mql.media;
        mql.dispatchEvent(change);
        if (typeof mql.onchange === 'function') mql.onchange.call(mql, change);
      }
    }
    var resize = new Event('resize'); resize.isTrusted = true; G.dispatchEvent(resize);
    if (typeof G.__btui_notify_observers === 'function') G.__btui_notify_observers();
  };
  scanFontFaces();
})();
)BTUIJS";
  return kScript;
}

}  // namespace btui::dom
