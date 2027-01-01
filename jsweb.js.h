// Deuxieme partie du DOM : ce que les sites attendent d'un navigateur en plus de la base de js.h.
// Teste sur PC avec le vrai moteur : sh tests/make-qjs-test.sh
static const char *PRELUDE_WEB = R"JS(
const __def = (o, props) => { for (const k of Object.keys(props)) Object.defineProperty(o, k, {configurable: true, ...props[k]}); };
const __g = get => ({get});
const __gs = (get, set) => ({get, set});
const __m = value => ({value, writable: true});
const E = El.prototype;
const __node = i => i ? __el(i) : null;
const __all = i => __nodes(i).map(__el);
const __sib = (n, step, elements) => {
  const p = __parent(n.i); if (!p) return null;
  const list = elements ? __children(p) : __nodes(p), at = list.indexOf(n.i);
  return at < 0 ? null : __node(list[at + step]);
};
const __adopt = (parent, child, before) => {
  if (!child) return child;
  if (child.__fragment) { for (const c of child.childNodes) __adopt(parent, c, before); return child; }
  if (child.__t !== undefined) child = document.createTextNode(child.__t);
  if (child.i) __insert(child.i, parent.i, before ? before.i || 0 : 0);
  return child;
};
const __asNode = x => x && x.i !== undefined ? x : document.createTextNode(String(x));
__def(E, {
  nodeType: __g(function () { return this.__fragment ? 11 : __tag(this.i) ? 1 : 3; }),
  nodeName: __g(function () { return __tag(this.i) ? __tag(this.i).toUpperCase() : '#text'; }),
  nodeValue: __gs(function () { return __tag(this.i) ? null : __text(this.i); }, function (v) { if (!__tag(this.i)) this.__retext(v); }),
  data: __gs(function () { return __tag(this.i) ? this.getAttribute('data') : __text(this.i); }, function (v) { if (!__tag(this.i)) this.__retext(v); else this.setAttribute('data', v); }),
  __retext: __m(function (v) { // un texte ne se modifie pas en place : on le remplace
    const p = this.parentElement; if (!p) return;
    const fresh = document.createTextNode(v); __insert(fresh.i, p.i, this.i); __move(this.i, 0); this.i = fresh.i; __cache[fresh.i] = this;
  }),
  childNodes: __g(function () { return __all(this.i); }),
  firstChild: __g(function () { return __node(__nodes(this.i)[0]); }),
  lastChild: __g(function () { const l = __nodes(this.i); return __node(l[l.length - 1]); }),
  firstElementChild: __g(function () { return __node(__children(this.i)[0]); }),
  lastElementChild: __g(function () { const l = __children(this.i); return __node(l[l.length - 1]); }),
  childElementCount: __g(function () { return __children(this.i).length; }),
  nextSibling: __g(function () { return __sib(this, 1, false); }),
  previousSibling: __g(function () { return __sib(this, -1, false); }),
  nextElementSibling: __g(function () { return __sib(this, 1, true); }),
  previousElementSibling: __g(function () { return __sib(this, -1, true); }),
  ownerDocument: __g(() => document),
  isConnected: __g(function () { for (let e = this; e; e = e.parentElement) if (e.tagName === 'HTML') return true; return false; }),
  localName: __g(function () { return __tag(this.i); }),
  namespaceURI: __g(() => 'http://www.w3.org/1999/xhtml'),
  appendChild: __m(function (c) { return __adopt(this, c, null); }),
  append: __m(function (...l) { for (const c of l) __adopt(this, __asNode(c), null); }),
  prepend: __m(function (...l) { const first = this.firstChild; for (const c of l) __adopt(this, __asNode(c), first); }),
  insertBefore: __m(function (c, ref) { return __adopt(this, c, ref || null); }),
  replaceChild: __m(function (c, old) { __adopt(this, c, old); old.remove(); return old; }),
  before: __m(function (...l) { const p = this.parentElement; if (p) for (const c of l) __adopt(p, __asNode(c), this); }),
  after: __m(function (...l) { const p = this.parentElement, next = this.nextSibling; if (p) for (const c of l) __adopt(p, __asNode(c), next); }),
  replaceWith: __m(function (...l) { this.before(...l); this.remove(); }),
  replaceChildren: __m(function (...l) { for (const c of this.childNodes) c.remove(); this.append(...l); }),
  hasChildNodes: __m(function () { return __nodes(this.i).length > 0; }),
  cloneNode: __m(function (deep) {
    if (!__tag(this.i)) return document.createTextNode(__text(this.i));
    const n = document.createElement(__tag(this.i));
    for (const [k, v] of this.__attributes()) n.setAttribute(k, v);
    if (deep) for (const c of this.childNodes) n.appendChild(c.cloneNode(true));
    return n;
  }),
  __attributes: __m(function () { return __names(this.i).map(k => [k, __attr(this.i, k)]); }),
  attributes: __g(function () { return this.__attributes().map(([name, value]) => ({name, value, nodeName: name, nodeValue: value})); }),
  getAttributeNames: __m(function () { return __names(this.i); }),
  removeAttribute: __m(function (n) { __remattr(this.i, String(n).toLowerCase()); }),
  toggleAttribute: __m(function (n, force) {
    const want = force === undefined ? !this.hasAttribute(n) : !!force;
    if (want) this.setAttribute(n, ''); else this.removeAttribute(n);
    return want;
  }),
  getAttributeNS: __m(function (_, n) { return this.getAttribute(n); }),
  setAttributeNS: __m(function (_, n, v) { this.setAttribute(n, v); }),
  dataset: __gs(function () {
    const el = this, attr = p => 'data-' + __kebab(String(p));
    return this.__ds || (this.__ds = new Proxy({}, {
      get: (_, p) => typeof p === 'string' ? el.getAttribute(attr(p)) ?? undefined : undefined,
      set: (_, p, v) => { el.setAttribute(attr(p), v); return true; },
      has: (_, p) => el.hasAttribute(attr(p)),
      deleteProperty: (_, p) => { el.removeAttribute(attr(p)); return true; },
      ownKeys: () => __names(el.i).filter(n => n.startsWith('data-')).map(n => n.slice(5).replace(/-([a-z])/g, (m, c) => c.toUpperCase())),
      getOwnPropertyDescriptor: (_, p) => ({value: el.getAttribute(attr(p)), enumerable: true, configurable: true, writable: true})
    }));
  }, function () {}),
  classList: __g(function () {
    const el = this, get = () => el.className.split(/\s+/).filter(x => x), put = l => { el.className = l.join(' '); };
    const list = {
      contains: n => get().includes(n),
      add: (...n) => put([...new Set([...get(), ...n])]),
      remove: (...n) => put(get().filter(x => !n.includes(x))),
      toggle: (n, force) => { const want = force === undefined ? !get().includes(n) : !!force; if (want) list.add(n); else list.remove(n); return want; },
      replace: (a, b) => { if (!get().includes(a)) return false; put([...new Set(get().map(x => x === a ? b : x))]); return true; },
      item: i => get()[i] ?? null, forEach: f => get().forEach(f),
      get length() { return get().length; }, get value() { return el.className; }, toString: () => el.className,
      [Symbol.iterator]: () => get()[Symbol.iterator]()
    };
    return list;
  }),
  offsetWidth: __g(function () { return __rect(this.i)[2]; }), offsetHeight: __g(function () { return __rect(this.i)[3]; }),
  offsetLeft: __g(function () { return __rect(this.i)[0]; }), offsetTop: __g(function () { return __rect(this.i)[1]; }),
  offsetParent: __g(function () { return this.parentElement; }),
  clientWidth: __g(function () { return this.tagName === 'HTML' ? innerWidth : __rect(this.i)[2]; }),
  clientHeight: __g(function () { return this.tagName === 'HTML' ? innerHeight : __rect(this.i)[3]; }),
  scrollWidth: __g(function () { return __rect(this.i)[2]; }), scrollHeight: __g(function () { return __rect(this.i)[3]; }),
  scrollTop: __gs(() => 0, () => {}), scrollLeft: __gs(() => 0, () => {}),
  getBoundingClientRect: __m(function () {
    const [x, y, width, height] = __rect(this.i);
    return {x, y, width, height, left: x, top: y, right: x + width, bottom: y + height};
  }),
  getClientRects: __m(function () { return [this.getBoundingClientRect()]; }),
  name: __gs(function () { return this.getAttribute('name') || ''; }, function (v) { this.setAttribute('name', v); }),
  type: __gs(function () { return this.getAttribute('type') || (this.tagName === 'BUTTON' ? 'submit' : this.tagName === 'INPUT' ? 'text' : ''); }, function (v) { this.setAttribute('type', v); }),
  title: __gs(function () { return this.getAttribute('title') || ''; }, function (v) { this.setAttribute('title', v); }),
  alt: __gs(function () { return this.getAttribute('alt') || ''; }, function (v) { this.setAttribute('alt', v); }),
  placeholder: __gs(function () { return this.getAttribute('placeholder') || ''; }, function (v) { this.setAttribute('placeholder', v); }),
  checked: __gs(function () { return this.__c !== undefined ? this.__c : this.hasAttribute('checked'); }, function (v) { this.__c = !!v; }),
  disabled: __gs(function () { return this.hasAttribute('disabled'); }, function (v) { this.toggleAttribute('disabled', !!v); }),
  content: __g(function () { return this.tagName === 'TEMPLATE' ? this : this.getAttribute('content'); }),
  form: __g(function () { return this.closest('form'); }),
  elements: __g(function () { return this.querySelectorAll('input, select, textarea, button'); }),
  options: __g(function () { return this.querySelectorAll('option'); }),
  submit: __m(function () {
    const data = new FormData(this), q = new URLSearchParams([...data]).toString();
    const url = new URL(this.getAttribute('action') || location.href, location.href);
    if ((this.getAttribute('method') || 'get').toLowerCase() === 'get') url.search = q;
    __go(url.href);
  }),
  requestSubmit: __m(function () { const ev = new Event('submit', {bubbles: true, cancelable: true}); if (this.dispatchEvent(ev)) this.submit(); }),
  reset: __m(function () { for (const e of this.elements) { e.__v = undefined; e.__c = undefined; } }),
  play: __m(() => Promise.resolve()), pause: __m(() => {}), load: __m(() => {}), canPlayType: __m(() => ''),
  animate: __m(() => ({finished: Promise.resolve(), cancel() {}, finish() {}, play() {}, pause() {}})),
  attachShadow: __m(function (o) { this.__shadowRoot = o && o.mode === "closed" ? "closed" : "open"; return this; }), // pas de DOM cache : le contenu va dans l'element
  shadowRoot: __g(function () { return this.__shadowRoot === "open" ? this : null; }),
  host: __g(function () { return this.__shadowRoot ? this : undefined; })
});
// document
__def(document, {
  nodeType: __m(9), defaultView: __m(globalThis), visibilityState: __m('visible'), hidden: __m(false), characterSet: __m('UTF-8'),
  compatMode: __m('CSS1Compat'), activeElement: __g(() => document.body),
  title: __gs(() => { const t = document.querySelector('title'); return t ? t.textContent : ''; }, v => { const t = document.querySelector('title'); if (t) t.textContent = v; }),
  URL: __g(() => location.href), documentURI: __g(() => location.href), domain: __g(() => location.hostname), referrer: __m(''),
  forms: __g(() => __q('form')), images: __g(() => __q('img')), links: __g(() => __q('a[href]')), scripts: __g(() => __q('script')),
  createElementNS: __m((_, t) => document.createElement(t)),
  createTextNode: __m(t => __el(__newtext(String(t)))),
  createComment: __m(() => document.createTextNode('')),
  createDocumentFragment: __m(() => { const f = __el(__create('div')); f.__fragment = true; return f; }),
  createEvent: __m(() => { const e = new Event(''); e.initEvent = (t, b) => { e.type = t; e.bubbles = !!b; }; e.initCustomEvent = (t, b, c, d) => { e.type = t; e.bubbles = !!b; e.detail = d; }; return e; }),
  getElementsByName: __m(n => __q('[name="' + n + '"]')),
  importNode: __m((n, deep) => n.cloneNode(deep)), adoptNode: __m(n => n), contains: __m(n => !!n && n.isConnected),
  hasFocus: __m(() => true), dispatchEvent: __m(ev => !__fire(document, ev.type, ev)),
  write: __m((...a) => { if (document.body) document.body.insertAdjacentHTML('beforeend', a.join('')); }),
  writeln: __m((...a) => document.write(...a, '\n'))
});
window.dispatchEvent = ev => !__fire(window, ev.type, ev);
// les types d'elements : "x instanceof HTMLScriptElement" regarde la balise
const __kind = (...tags) => { const C = function () { throw new TypeError("Illegal constructor"); }; C.prototype = El.prototype; Object.defineProperty(C, Symbol.hasInstance, {value: x => x instanceof El && (!tags.length || tags.includes(__tag(x.i)))}); return C; };
var HTMLScriptElement = __kind("script"), HTMLIFrameElement = __kind("iframe"), HTMLStyleElement = __kind("style"), HTMLLinkElement = __kind("link"),
  HTMLMetaElement = __kind("meta"), HTMLSpanElement = __kind("span"), HTMLParagraphElement = __kind("p"), HTMLHeadElement = __kind("head"), HTMLBodyElement = __kind("body"),
  HTMLHtmlElement = __kind("html"), HTMLLabelElement = __kind("label"), HTMLSelectElement = __kind("select"), HTMLTextAreaElement = __kind("textarea"),
  HTMLOptionElement = __kind("option"), HTMLUListElement = __kind("ul"), HTMLLIElement = __kind("li"), HTMLTableElement = __kind("table"), SVGElement = __kind("svg", "path", "g"),
  HTMLMediaElement = __kind("video", "audio"), HTMLAudioElement = __kind("audio"), HTMLTemplateElement = __kind("template"), HTMLCanvasElement = __kind("canvas"),
  HTMLVideoElement = __kind("video"), HTMLButtonElement = __kind("button"), HTMLDivElement = __kind("div"), HTMLUnknownElement = __kind("wwwiiu-unknown"),
  ShadowRoot = (() => { const C = function () {}; C.prototype = El.prototype; Object.defineProperty(C, Symbol.hasInstance, {value: x => !!x && !!x.__shadowRoot}); return C; })();
var Node = El, Element = El, HTMLElement = El, HTMLInputElement = El, HTMLAnchorElement = El, HTMLImageElement = El, HTMLFormElement = El, DocumentFragment = El, Text = El;
__def(El, {ELEMENT_NODE: __m(1), TEXT_NODE: __m(3), COMMENT_NODE: __m(8), DOCUMENT_NODE: __m(9)});
var customElements = {define() {}, get() {}, upgrade() {}, whenDefined: () => Promise.resolve()};

// Evenements : objet complet, "once", envoi des formulaires, touche Entree
Event = class {
  constructor(t, o) { this.type = String(t); this.bubbles = !!(o && o.bubbles); this.cancelable = !!(o && o.cancelable); this.defaultPrevented = false; this.isTrusted = false; this.timeStamp = Date.now(); }
  preventDefault() { this.defaultPrevented = true; } stopPropagation() { this.__stop = true; } stopImmediatePropagation() { this.__stop = true; }
  composedPath() { const path = []; for (let e = this.target; e; e = e.parentElement) path.push(e); return path.concat(document, window); }
};
CustomEvent = class extends Event { constructor(t, o) { super(t, o); this.detail = o && o.detail; } };
var MouseEvent = Event, PointerEvent = Event, TouchEvent = Event, KeyboardEvent = class extends Event { constructor(t, o) { super(t, o); this.key = (o && o.key) || ''; this.code = this.key; this.keyCode = this.which = this.key === 'Enter' ? 13 : 0; } };
var InputEvent = Event, FocusEvent = Event, SubmitEvent = Event, ErrorEvent = Event, ProgressEvent = Event, PopStateEvent = Event, MessageEvent = Event;
const __plainListen = __listen;
const __options = (o, t, f, options) => {
  if (!f) return;
  if (options && options.once) { const once = ev => { __unlisten(o, t, once); typeof f === 'function' ? f.call(o, ev) : f.handleEvent(ev); }; __plainListen(o, t, once); }
  else if (!(o.__l && o.__l[t] && o.__l[t].includes(f))) __plainListen(o, t, f);
  if (options && options.signal) options.signal.addEventListener('abort', () => __unlisten(o, t, f));
};
E.addEventListener = function (t, f, o) { __options(this, t, f, o); };
E.dispatchEvent = function (ev) {
  if (!ev.target) ev.target = this;
  for (let e = this; e && !ev.__stop; e = e.parentElement) { __fire(e, ev.type, ev); if (!ev.bubbles) break; }
  if (ev.bubbles && !ev.__stop) { __fire(document, ev.type, ev); __fire(window, ev.type, ev); }
  return !ev.defaultPrevented;
};
const __plainDispatch = __dispatch;
__dispatch = (i, type) => {
  let prevented = __plainDispatch(i, type);
  const t = __el(i);
  if (type === 'click' && t) {
    const button = t.closest('button, input'), form = button && button.closest('form');
    if (form && !prevented && (button.type === 'submit' || button.type === 'image')) {
      const ev = new Event('submit', {bubbles: true, cancelable: true});
      ev.submitter = button;
      if (!form.dispatchEvent(ev)) prevented = true;
    }
  }
  return prevented;
};
const __plainValue = __value;
__value = (i, v) => {
  __plainValue(i, v);
  const e = __el(i);
  if (e) for (const t of ['keydown', 'keypress', 'keyup']) e.dispatchEvent(new KeyboardEvent(t, {key: 'Enter', bubbles: true}));
};

// <select> : le choix est porte par l'attribut "selected" des options, que la mise en page lit et que
// la liste deroulante de l'application tient a jour
const __opts = s => s.querySelectorAll('option');
const __optValue = o => o.getAttribute('value') ?? o.textContent.trim();
const __pick = (s, i) => __opts(s).forEach((o, n) => { if (n === i) o.setAttribute('selected', ''); else o.removeAttribute('selected'); });
const __chosenAt = s => { const all = __opts(s), i = all.findIndex(o => o.getAttribute('selected') !== null); return i >= 0 ? i : all.length ? 0 : -1; };
const __plainProp = Object.getOwnPropertyDescriptor(El.prototype, 'value');
Object.defineProperty(El.prototype, 'value', {configurable: true,
  get() {
    const t = this.tagName;
    if (t === 'SELECT') { const o = __opts(this)[__chosenAt(this)]; return o ? __optValue(o) : ''; }
    if (t === 'OPTION') return __optValue(this);
    return __plainProp.get.call(this);
  },
  set(v) {
    if (this.tagName === 'SELECT') __pick(this, __opts(this).findIndex(o => __optValue(o) === String(v)));
    else __plainProp.set.call(this, v);
  }});
Object.defineProperty(El.prototype, 'selectedIndex', {configurable: true,
  get() { return this.tagName === 'SELECT' ? __chosenAt(this) : -1; }, set(i) { if (this.tagName === 'SELECT') __pick(this, Number(i)); }});
Object.defineProperty(El.prototype, 'selected', {configurable: true,
  get() { return this.tagName === 'OPTION' ? this.getAttribute('selected') !== null : this.__sel; },
  set(v) {
    if (this.tagName !== 'OPTION') { this.__sel = v; return; }
    const s = this.closest('select');
    if (v && s) __pick(s, __opts(s).findIndex(o => o.i === this.i));
    else if (v) this.setAttribute('selected', '');
    else this.removeAttribute('selected');
  }});
var __chosen = i => { const e = __el(i); if (e) { __dispatch(i, 'input'); __dispatch(i, 'change'); } };

// Adresses
var URL = class {
  constructor(u, base) {
    u = String(u).trim();
    if (!/^[a-zA-Z][\w+.-]*:/.test(u)) {
      if (base === undefined) throw new TypeError('Invalid URL');
      const b = base instanceof URL ? base : new URL(base);
      if (u.startsWith('//')) u = b.protocol + u;
      else if (u.startsWith('/')) u = b.origin + u;
      else if (u.startsWith('?')) u = b.origin + b.pathname + u;
      else if (u.startsWith('#')) u = b.origin + b.pathname + b.search + u;
      else if (u === '') u = b.origin + b.pathname + b.search;
      else u = b.origin + b.pathname.replace(/[^\/]*$/, '') + u;
    }
    const m = /^([\w+.-]+:)(?:\/\/([^\/?#]*))?([^?#]*)(\?[^#]*)?(#.*)?$/.exec(u);
    if (!m) throw new TypeError('Invalid URL');
    this.protocol = m[1].toLowerCase();
    let host = m[2] || '';
    const at = host.lastIndexOf('@');
    this.username = ''; this.password = '';
    if (at >= 0) { [this.username, this.password = ''] = host.slice(0, at).split(':'); host = host.slice(at + 1); }
    const p = /^(.*?)(?::(\d*))?$/.exec(host.toLowerCase());
    this.hostname = p[1]; this.port = p[2] || '';
    if ((this.protocol === 'http:' && this.port === '80') || (this.protocol === 'https:' && this.port === '443')) this.port = '';
    let path = m[3] || '';
    if (m[2] !== undefined) {
      const out = [];
      for (const s of path.split('/').slice(1)) { if (s === '..') out.pop(); else if (s !== '.') out.push(s); }
      path = '/' + out.join('/') + (/\/\.\.?$/.test(path) && out.length ? '/' : '');
    }
    this.pathname = path;
    this.__p = new URLSearchParams(m[4] || '');
    this.__q = m[4] === '?' ? '' : m[4] || '';
    this.hash = m[5] === '#' ? '' : m[5] || '';
  }
  get search() { return this.__q; }
  set search(v) { v = String(v).replace(/^\?/, ''); this.__q = v ? '?' + v : ''; this.__p = new URLSearchParams(v); }
  get searchParams() {
    const u = this, p = this.__p;
    for (const k of ['set', 'append', 'delete', 'sort']) if (!p.hasOwnProperty(k)) p[k] = (...a) => { URLSearchParams.prototype[k].apply(p, a); const s = p.toString(); u.__q = s ? '?' + s : ''; };
    return p;
  }
  get host() { return this.hostname + (this.port ? ':' + this.port : ''); }
  get origin() { return this.protocol === 'http:' || this.protocol === 'https:' ? this.protocol + '//' + this.host : 'null'; }
  get href() { return this.protocol + (this.hostname || this.protocol === 'file:' ? '//' : '') + (this.username ? this.username + (this.password ? ':' + this.password : '') + '@' : '') + this.host + this.pathname + this.__q + this.hash; }
  toString() { return this.href; } toJSON() { return this.href; }
  static canParse(u, b) { try { new URL(u, b); return true; } catch (e) { return false; } }
  static createObjectURL() { return ''; } static revokeObjectURL() {}
};
URLSearchParams = class {
  constructor(q) {
    if (Array.isArray(q) || q instanceof Map) this.l = [...q].map(([k, v]) => [String(k), String(v)]);
    else if (q && typeof q === 'object' && !(q instanceof URLSearchParams)) this.l = Object.entries(q).map(([k, v]) => [k, String(v)]);
    else this.l = String(q || '').replace(/^\?/, '').split('&').filter(x => x).map(x => {
      const k = x.indexOf('='), d = v => { try { return decodeURIComponent(v.replace(/\+/g, ' ')); } catch (e) { return v; } };
      return k < 0 ? [d(x), ''] : [d(x.slice(0, k)), d(x.slice(k + 1))];
    });
  }
  get(n) { const f = this.l.find(p => p[0] === n); return f ? f[1] : null; }
  getAll(n) { return this.l.filter(p => p[0] === n).map(p => p[1]); }
  has(n) { return this.get(n) !== null; }
  set(n, v) { const i = this.l.findIndex(p => p[0] === n); if (i < 0) this.l.push([String(n), String(v)]); else { this.l[i][1] = String(v); this.l = this.l.filter((p, k) => k <= i || p[0] !== n); } }
  append(n, v) { this.l.push([String(n), String(v)]); }
  delete(n) { this.l = this.l.filter(p => p[0] !== n); }
  sort() { this.l.sort((a, b) => a[0] < b[0] ? -1 : a[0] > b[0] ? 1 : 0); }
  forEach(f) { for (const [k, v] of this.l) f(v, k, this); }
  *entries() { for (const p of this.l) yield [p[0], p[1]]; } *keys() { for (const p of this.l) yield p[0]; } *values() { for (const p of this.l) yield p[1]; }
  [Symbol.iterator]() { return this.entries(); }
  get size() { return this.l.length; }
  toString() { return this.l.map(p => encodeURIComponent(p[0]).replace(/%20/g, '+') + '=' + encodeURIComponent(p[1]).replace(/%20/g, '+')).join('&'); }
};
var FormData = class extends URLSearchParams {
  constructor(form) {
    super();
    if (form) for (const e of form.querySelectorAll('input, select, textarea')) {
      const n = e.getAttribute('name'), t = (e.getAttribute('type') || '').toLowerCase();
      if (!n || e.disabled || ((t === 'checkbox' || t === 'radio') && !e.checked) || t === 'submit' || t === 'button' || t === 'file') continue;
      if (e.tagName === 'SELECT') { if (__opts(e).length) this.append(n, e.value); }
      else this.append(n, e.tagName === 'TEXTAREA' && e.__v === undefined ? e.textContent : (t === 'checkbox' || t === 'radio') && !e.hasAttribute('value') ? 'on' : e.value);
    }
  }
};

// fetch et XMLHttpRequest : vraie reponse (code, type), et POST vers le site de la page
var Headers = class {
  constructor(h) { this.m = {}; if (h) for (const [k, v] of h instanceof Headers ? Object.entries(h.m) : Array.isArray(h) ? h : Object.entries(h)) this.set(k, v); }
  get(n) { return this.m[String(n).toLowerCase()] ?? null; } has(n) { return this.get(n) !== null; }
  set(n, v) { this.m[String(n).toLowerCase()] = String(v); } append(n, v) { const o = this.get(n); this.set(n, o === null ? v : o + ', ' + v); }
  delete(n) { delete this.m[String(n).toLowerCase()]; }
  forEach(f) { for (const k in this.m) f(this.m[k], k, this); }
  entries() { return Object.entries(this.m)[Symbol.iterator](); } [Symbol.iterator]() { return this.entries(); }
};
var Response = class {
  constructor(body, o = {}) { const bytes = body instanceof ArrayBuffer || ArrayBuffer.isView(body);
    if (bytes) this.__raw = body instanceof ArrayBuffer ? body : body.buffer.slice(body.byteOffset, body.byteOffset + body.byteLength);
    this.__b = body == null ? '' : bytes ? new TextDecoder().decode(this.__raw) : String(body); this.status = o.status ?? 200; this.statusText = o.statusText || ''; this.headers = new Headers(o.headers); this.url = o.url || ''; this.bodyUsed = false; this.redirected = false; this.type = 'basic'; }
  get ok() { return this.status >= 200 && this.status < 300; }
  text() { this.bodyUsed = true; return Promise.resolve(this.__b); }
  json() { return new Promise(r => r(JSON.parse(this.__b))); }
  arrayBuffer() { return Promise.resolve(this.__raw || new TextEncoder().encode(this.__b).buffer); }
  // lecture "en flux" (lecteurs video) : la reponse est deja entiere, elle est rendue en une fois
  get body() {
    if (this.__stream) return this.__stream;
    let sent = false;
    const next = () => {
      if (sent) return Promise.resolve({value: undefined, done: true});
      sent = true; this.bodyUsed = true;
      const bytes = new Uint8Array(this.__raw || new TextEncoder().encode(this.__b).buffer);
      return Promise.resolve(bytes.length ? {value: bytes, done: false} : {value: undefined, done: true});
    };
    return this.__stream = {locked: false, getReader: () => ({read: next, releaseLock() {}, cancel: () => Promise.resolve(), closed: Promise.resolve()}), cancel: () => Promise.resolve()};
  }
  blob() { return Promise.resolve(new Blob([this.__raw || this.__b], {type: this.headers.get('content-type') || ''})); }
  formData() { return Promise.resolve(new URLSearchParams(this.__b)); }
  clone() { const c = new Response(this.__b, {status: this.status, headers: this.headers, url: this.url}); c.__raw = this.__raw; return c; }
};
var Request = class { constructor(u, o = {}) { this.url = new URL(typeof u === 'object' && u.url ? u.url : u, location.href).href; this.method = (o.method || 'GET').toUpperCase(); this.headers = new Headers(o.headers); this.body = o.body; this.signal = o.signal; } };
const __send = (url, method, body, headers) => {
  let type = headers.get('content-type') || '';
  if (body instanceof URLSearchParams) { body = body.toString(); if (!type) type = 'application/x-www-form-urlencoded;charset=UTF-8'; }
  else if (body instanceof ArrayBuffer || ArrayBuffer.isView(body)) { /* des octets : tels quels */ }
  else if (body != null) { body = String(body); if (!type) type = 'text/plain;charset=UTF-8'; }
  const extra = [];
  headers.forEach((v, k) => { if (k !== 'content-type') extra.push(k + ': ' + v); });
  return __request(method, url, body ?? '', type, extra.join('\n'));
};
var fetch = (input, o = {}) => new Promise((ok, ko) => {
  const request = new Request(input, {method: input.method, headers: input.headers, body: input.body, ...o});
  const abort = () => ko(Object.assign(new Error('aborted'), {name: 'AbortError'}));
  if (request.signal && request.signal.aborted) return abort();
  __schedule(() => {
    if (request.signal && request.signal.aborted) return abort();
    const r = __send(request.url, request.method, request.body, request.headers);
    if (r === null) return ko(new TypeError('Failed to fetch'));
    const answer = new Response(r[2], {status: r[0], headers: {'content-type': r[1]}, url: request.url});
    answer.__raw = r[3];
    ok(answer);
  }, 0);
});
XMLHttpRequest = class {
  constructor() { this.readyState = 0; this.status = 0; this.statusText = ''; this.responseText = ''; this.response = ''; this.responseType = ''; this.__h = new Headers(); this.__type = ''; this.upload = {addEventListener() {}}; }
  open(method, url) { this.method = String(method).toUpperCase(); this.url = new URL(url, location.href).href; this.responseURL = this.url; this.readyState = 1; this.aborted = false; __fire(this, 'readystatechange', new Event('readystatechange')); }
  setRequestHeader(n, v) { this.__h.append(n, v); } overrideMimeType() {} abort() { this.aborted = true; }
  getResponseHeader(n) { return String(n).toLowerCase() === 'content-type' && this.__type ? this.__type : null; }
  getAllResponseHeaders() { return this.__type ? 'content-type: ' + this.__type + '\r\n' : ''; }
  addEventListener(t, f) { __listen(this, t, f); } removeEventListener(t, f) { __unlisten(this, t, f); }
  send(body) {
    __schedule(() => {
      if (this.aborted) return;
      const r = __send(this.url, this.method, body, this.__h);
      this.readyState = 4;
      if (r) { this.status = r[0]; this.__type = r[1]; this.responseText = r[2]; }
      this.response = this.responseText;
      if (this.responseType === 'json') try { this.response = JSON.parse(this.responseText); } catch (e) { this.response = null; }
      if (this.responseType === 'arraybuffer') this.response = r ? r[3] : null;
      for (const t of ['readystatechange', r ? 'load' : 'error', 'loadend']) { const ev = new Event(t); ev.target = this; __fire(this, t, ev); }
    }, 0);
  }
};
XMLHttpRequest.DONE = 4;
var AbortController = class {
  constructor() { this.signal = {aborted: false, addEventListener(t, f) { __listen(this, t, f); }, removeEventListener(t, f) { __unlisten(this, t, f); }, throwIfAborted() { if (this.aborted) throw new Error('aborted'); }}; }
  abort() { if (this.signal.aborted) return; this.signal.aborted = true; __fire(this.signal, 'abort', new Event('abort')); }
};

// Divers
var TextEncoder = class { encode(s = '') {
  const out = [];
  for (const c of String(s)) { const n = c.codePointAt(0);
    if (n < 128) out.push(n); else if (n < 2048) out.push(192 | n >> 6, 128 | n & 63);
    else if (n < 65536) out.push(224 | n >> 12, 128 | n >> 6 & 63, 128 | n & 63);
    else out.push(240 | n >> 18, 128 | n >> 12 & 63, 128 | n >> 6 & 63, 128 | n & 63); }
  return new Uint8Array(out);
} };
var TextDecoder = class { decode(b) {
  if (!b) return '';
  const a = b instanceof Uint8Array ? b : ArrayBuffer.isView(b) ? new Uint8Array(b.buffer, b.byteOffset, b.byteLength) : new Uint8Array(b);
  let o = '';
  for (let i = 0; i < a.length;) {
    const c = a[i++], extra = c < 128 ? 0 : c >= 194 && c < 224 ? 1 : c >= 224 && c < 240 ? 2 : c >= 240 && c < 245 ? 3 : -1;
    let n = extra > 0 ? c & (63 >> extra) : c, ok = extra >= 0;
    for (let k = 0; ok && k < extra; k++) { if ((a[i] & 192) === 128) n = n << 6 | a[i++] & 63; else ok = false; }
    o += ok && n <= 0x10FFFF ? String.fromCodePoint(n) : '\uFFFD'; // octets qui ne sont pas du texte : comme un navigateur
  }
  return o;
} };
var crypto = {
  getRandomValues(a) { const b = new Uint8Array(a.buffer, a.byteOffset, a.byteLength); for (let i = 0; i < b.length; i++) b[i] = Math.random() * 256 | 0; return a; },
  randomUUID: () => 'xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx'.replace(/[xy]/g, c => { const r = Math.random() * 16 | 0; return (c === 'x' ? r : r & 3 | 8).toString(16); })
}; // hasard simple : aucun usage cryptographique
var structuredClone = (value, seen = new Map()) => {
  if (value === null || typeof value !== 'object') { if (typeof value === 'function') throw new Error('DataCloneError'); return value; }
  if (seen.has(value)) return seen.get(value);
  if (value instanceof Date) return new Date(value.getTime());
  const out = Array.isArray(value) ? [] : value instanceof Map ? new Map() : value instanceof Set ? new Set() : {};
  seen.set(value, out);
  if (value instanceof Map) for (const [k, v] of value) out.set(structuredClone(k, seen), structuredClone(v, seen));
  else if (value instanceof Set) for (const v of value) out.add(structuredClone(v, seen));
  else for (const k of Object.keys(value)) out[k] = structuredClone(value[k], seen);
  return out;
};
// Le moteur n'a pas Intl : une version simple evite que les sites s'arretent
var Intl = globalThis.Intl || (() => {
  const pad = n => String(n).padStart(2, '0');
  const group = (n, d) => { const [i, f] = Math.abs(n).toFixed(d).split('.'); return (n < 0 ? '-' : '') + i.replace(/\B(?=(\d{3})+(?!\d))/g, ' ') + (f ? ',' + f : ''); };
  class NumberFormat {
    constructor(l, o = {}) { this.o = o; }
    format(n) {
      n = Number(n); const o = this.o;
      if (!isFinite(n)) return String(n);
      if (o.style === 'percent') return group(n * 100, o.maximumFractionDigits ?? 0) + ' %';
      const d = o.style === 'currency' ? 2 : Math.min(o.maximumFractionDigits ?? 3, Math.max(o.minimumFractionDigits ?? 0, (String(n).split('.')[1] || '').length));
      return group(n, d) + (o.style === 'currency' ? ' ' + ({EUR: '€', USD: '$', GBP: '£', JPY: '¥'}[o.currency] || o.currency) : '');
    }
    resolvedOptions() { return this.o; }
  }
  class DateTimeFormat {
    constructor(l, o = {}) { this.o = o; }
    format(d = new Date()) { d = new Date(d); return this.o.hour && !this.o.day ? pad(d.getHours()) + ':' + pad(d.getMinutes()) : pad(d.getDate()) + '/' + pad(d.getMonth() + 1) + '/' + d.getFullYear(); }
    formatToParts(d) { return [{type: 'literal', value: this.format(d)}]; }
    resolvedOptions() { return {locale: 'fr-FR', timeZone: 'Europe/Paris', ...this.o}; }
  }
  class Collator { compare(a, b) { return String(a).localeCompare(String(b)); } }
  class PluralRules { select(n) { return Math.abs(n) < 2 ? 'one' : 'other'; } }
  class RelativeTimeFormat { format(n, u) { return (n < 0 ? 'il y a ' : 'dans ') + Math.abs(n) + ' ' + u; } }
  return {NumberFormat, DateTimeFormat, Collator, PluralRules, RelativeTimeFormat};
})();
matchMedia = q => {
  q = String(q);
  let matches = !/print|speech/.test(q);
  for (const [, kind, px] of q.matchAll(/(min|max)-width\s*:\s*(\d+)px/g)) matches = matches && (kind === 'min' ? innerWidth >= +px : innerWidth <= +px);
  if (/prefers-color-scheme\s*:\s*dark|prefers-reduced-motion\s*:\s*reduce|hover\s*:\s*hover|pointer\s*:\s*fine/.test(q)) matches = false;
  return {matches, media: q, addEventListener() {}, removeEventListener() {}, addListener() {}, removeListener() {}};
};
getComputedStyle = e => new Proxy({}, { get: (_, p) => {
  const read = n => (e && e.style && e.style[n]) || (n === 'display' ? 'block' : n === 'visibility' ? 'visible' : n === 'opacity' ? '1' : n === 'width' && e ? e.offsetWidth + 'px' : n === 'height' && e ? e.offsetHeight + 'px' : '');
  return p === 'getPropertyValue' ? n => read(n.replace(/-([a-z])/g, (m, c) => c.toUpperCase())) : typeof p === 'string' ? read(p) : undefined;
} });
const __moveTo = u => { if (u === undefined || u === null) return; const next = new URL(u, location.href); if (next.origin === location.origin) __location(next.href); };
history = {
  length: 1, state: null, scrollRestoration: 'auto',
  pushState(s, _, u) { this.state = s; this.length++; __moveTo(u); }, replaceState(s, _, u) { this.state = s; __moveTo(u); },
  back() {}, forward() {}, go() {}
};
navigator.onLine = true; navigator.platform = 'WiiU'; navigator.vendor = ''; navigator.maxTouchPoints = 1; navigator.hardwareConcurrency = 3;
navigator.sendBeacon = () => true; navigator.clipboard = {writeText: () => Promise.resolve(), readText: () => Promise.resolve('')};
alert = m => { __dialog(false, String(m === undefined ? "" : m)); };
confirm = m => __dialog(true, String(m === undefined ? "" : m));
var reportError = __report;
var getSelection = () => ({toString: () => '', removeAllRanges() {}, addRange() {}, rangeCount: 0});
var open = u => { if (u) __go(String(u)); return null; }, close = () => {}, print = () => {}, focus = () => {}, blur = () => {};
var postMessage = data => __schedule(() => { const ev = new Event('message'); ev.data = data; ev.origin = location.origin; ev.source = window; __fire(window, 'message', ev); }, 0);
var MessageChannel = class { constructor() {
  const port = () => ({onmessage: null, postMessage(d) { const o = this.other; __schedule(() => o.onmessage && o.onmessage({data: d}), 0); }, start() {}, close() {}, addEventListener(t, f) { if (t === 'message') this.onmessage = f; }});
  this.port1 = port(); this.port2 = port(); this.port1.other = this.port2; this.port2.other = this.port1;
} };
var PerformanceObserver = IntersectionObserver;
performance.timing = {navigationStart: Date.now()}; performance.timeOrigin = Date.now(); performance.getEntriesByType = () => []; performance.getEntriesByName = () => [];
// liens et images : adresse complete, comme dans un navigateur
for (const attribute of ['href', 'src']) Object.defineProperty(E, attribute, {configurable: true,
  get() { const v = __attr(this.i, attribute); if (v === null || v === '') return ''; try { return new URL(v, location.href).href; } catch (e) { return v; } },
  set(v) { __attr(this.i, attribute, String(v)); }});
__def(E, { action: __gs(function () { return new URL(this.getAttribute('action') || location.href, location.href).href; }, function (v) { this.setAttribute('action', v); }) });
var __current = n => { document.currentScript = n < 0 ? null : __q('script')[n] || null; };
)JS";
