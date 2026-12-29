// JavaScript : moteur QuickJS + une version reduite du DOM.
// Le moteur reste en vie tant que la page est affichee : clics, minuteurs, creation d'elements.
#include <quickjs.h>
#include <algorithm>

namespace js {
static litehtml::document::ptr doc;
static std::string base;
static std::vector<litehtml::element::ptr> nodes; // id = position + 1
static Uint32 deadline;
static JSRuntime *rt = nullptr;
static JSContext *ctx = nullptr;
static bool dirty = false;      // la page a ete modifiee : il faut la remettre en forme
static std::string navigation;  // adresse demandee par un script

static std::string str(JSContext *c, JSValueConst v) {
    const char *s = JS_ToCString(c, v);
    std::string o = s ? s : "";
    if (s) JS_FreeCString(c, s);
    return o;
}
static litehtml::element::ptr node(JSContext *c, JSValueConst v) {
    int32_t id = 0;
    JS_ToInt32(c, &id, v);
    return id > 0 && id <= (int) nodes.size() ? nodes[id - 1] : nullptr;
}
static int idOf(const litehtml::element::ptr &e) {
    if (!e) return 0;
    for (size_t i = 0; i < nodes.size(); i++)
        if (nodes[i] == e) return i + 1;
    nodes.push_back(e);
    return nodes.size();
}
// __find(selecteur, parent) -> liste d'identifiants
static JSValue find(JSContext *c, JSValueConst, int, JSValueConst *a) {
    litehtml::element::ptr from = node(c, a[1]);
    if (!from) from = doc->root();
    JSValue arr = JS_NewArray(c);
    uint32_t n = 0;
    if (from)
        for (auto &e : from->select_all(str(c, a[0]))) JS_SetPropertyUint32(c, arr, n++, JS_NewInt32(c, idOf(e)));
    return arr;
}
static JSValue text(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string out;
    if (auto e = node(c, a[0])) e->get_text(out);
    return JS_NewString(c, out.c_str());
}
static JSValue html(JSContext *c, JSValueConst, int, JSValueConst *a) {
    if (auto e = node(c, a[0])) {
        doc->append_children_from_string(*e, str(c, a[1]).c_str(), JS_ToBool(c, a[2]) > 0);
        dirty = true;
    }
    return JS_UNDEFINED;
}
static JSValue attr(JSContext *c, JSValueConst, int argc, JSValueConst *a) {
    auto e = node(c, a[0]);
    if (!e) return JS_NULL;
    std::string name = str(c, a[1]);
    const char *v = e->get_attr(name.c_str());
    if (argc > 2) {
        std::string value = str(c, a[2]);
        if (!v || value != v) {
            e->set_attr(name.c_str(), value.c_str());
            dirty = true;
        }
        return JS_UNDEFINED;
    }
    return v ? JS_NewString(c, v) : JS_NULL;
}
static JSValue create(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string tag = str(c, a[0]);
    for (char &ch : tag) ch = tolower((unsigned char) ch);
    return JS_NewInt32(c, nodes.size() < 5000 ? idOf(doc->create_element(tag.c_str(), {})) : 0);
}
// __move(enfant, nouveauParent) : parent 0 = retirer l'element
static JSValue move(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto child = node(c, a[0]), parent = node(c, a[1]);
    if (!child) return JS_UNDEFINED;
    for (auto p = parent; p; p = p->parent())
        if (p == child) return JS_UNDEFINED; // pas de boucle
    if (auto old = child->parent()) old->removeChild(child);
    if (parent) parent->appendChild(child);
    dirty = true;
    return JS_UNDEFINED;
}
static JSValue parentOf(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto e = node(c, a[0]);
    return JS_NewInt32(c, e ? idOf(e->parent()) : 0);
}
static JSValue childrenOf(JSContext *c, JSValueConst, int, JSValueConst *a) {
    JSValue arr = JS_NewArray(c);
    uint32_t n = 0;
    if (auto e = node(c, a[0]))
        for (auto &child : e->children()) {
            const char *tag = child->get_tagName();
            if (tag && *tag) JS_SetPropertyUint32(c, arr, n++, JS_NewInt32(c, idOf(child)));
        }
    return arr;
}
static JSValue tagOf(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto e = node(c, a[0]);
    const char *tag = e ? e->get_tagName() : nullptr;
    return JS_NewString(c, tag ? tag : "");
}
// Les liens wbu.local installent des addons : jamais depuis un script
static std::string safeUrl(const std::string &ref) {
    std::string url = resolve(base, ref);
    return url.find("wbu.local") == std::string::npos ? url : "";
}
static JSValue go(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string url = safeUrl(str(c, a[0]));
    if (!url.empty()) navigation = url;
    return JS_UNDEFINED;
}
static JSValue download(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string url = safeUrl(str(c, a[0]));
    if (url.empty()) return JS_NULL;
    std::string body = load(url).html;
    if (body.compare(0, 13, "<p class=err>") == 0) return JS_NULL;
    return JS_NewStringLen(c, body.data(), body.size());
}
static JSValue getCookie(JSContext *c, JSValueConst, int, JSValueConst *) {
    return JS_NewString(c, readCookies(base).c_str());
}
static JSValue setCookie(JSContext *c, JSValueConst, int, JSValueConst *a) {
    writeCookie(base, str(c, a[0]));
    return JS_UNDEFINED;
}

static const char *PRELUDE = R"JS(
var window = globalThis, self = globalThis, top = globalThis, parent = globalThis;
const __cache = {};
let __queue = [], __timer = 0;
const __schedule = (f, d, every, args) => {
  if (typeof f !== 'function' || __queue.length > 200) return 0;
  d = Math.max(+d || 0, 0);
  __queue.push({id: ++__timer, f, at: Date.now() + d, every: every ? Math.max(d, 100) : 0, args: args || []});
  return __timer;
};
const __clear = id => { __queue = __queue.filter(t => t.id !== id); };
const __report = e => console.error(e);
const __esc = s => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;');
const __kebab = p => p.replace(/[A-Z]/g, c => '-' + c.toLowerCase());
const __listen = (o, t, f) => { const l = o.__l || (o.__l = {}); (l[t] || (l[t] = [])).push(f); };
const __unlisten = (o, t, f) => { if (o.__l && o.__l[t]) o.__l[t] = o.__l[t].filter(x => x !== f); };
function __style(el) {
  const read = () => {
    const m = {};
    for (const part of (__attr(el.i, 'style') || '').split(';')) {
      const k = part.indexOf(':');
      if (k > 0) m[part.slice(0, k).trim()] = part.slice(k + 1).trim();
    }
    return m;
  };
  const write = (name, v) => {
    const m = read();
    if (v === '' || v === null || v === undefined) delete m[name]; else m[name] = String(v);
    __attr(el.i, 'style', Object.keys(m).map(k => k + ': ' + m[k]).join('; '));
  };
  return new Proxy({}, {
    get(_, p) {
      if (p === 'setProperty') return write;
      if (p === 'removeProperty') return n => write(n, '');
      if (p === 'getPropertyValue') return n => read()[n] || '';
      if (p === 'cssText') return __attr(el.i, 'style') || '';
      return typeof p === 'string' ? read()[__kebab(p)] || '' : undefined;
    },
    set(_, p, v) {
      if (p === 'cssText') __attr(el.i, 'style', String(v)); else write(__kebab(p), v);
      return true;
    }
  });
}
class El {
  constructor(i) { this.i = i; this.dataset = {}; }
  get style() { return this.__s || (this.__s = __style(this)); }
  set style(v) { __attr(this.i, 'style', String(v)); }
  get tagName() { return __tag(this.i).toUpperCase(); }
  get nodeName() { return this.tagName; }
  get nodeType() { return 1; }
  get textContent() { return __text(this.i); }
  set textContent(v) { __html(this.i, __esc(v), true); }
  get innerText() { return __text(this.i); }
  set innerText(v) { this.textContent = v; }
  get innerHTML() { return __esc(__text(this.i)); }
  set innerHTML(v) { __html(this.i, String(v), true); }
  insertAdjacentHTML(where, v) { __html(this.i, String(v), false); }
  getAttribute(n) { return __attr(this.i, n); }
  setAttribute(n, v) { __attr(this.i, n, String(v)); }
  hasAttribute(n) { return __attr(this.i, n) !== null; }
  removeAttribute(n) { if (this.hasAttribute(n)) __attr(this.i, n, ''); }
  get id() { return __attr(this.i, 'id') || ''; }
  set id(v) { __attr(this.i, 'id', String(v)); }
  get className() { return __attr(this.i, 'class') || ''; }
  set className(v) { __attr(this.i, 'class', String(v)); }
  get value() { return this.__v !== undefined ? this.__v : __attr(this.i, 'value') || ''; }
  set value(v) { this.__v = String(v); __attr(this.i, 'value', this.__v); }
  get href() { return __attr(this.i, 'href') || ''; }
  set href(v) { __attr(this.i, 'href', String(v)); }
  get src() { return __attr(this.i, 'src') || ''; }
  set src(v) { __attr(this.i, 'src', String(v)); }
  get hidden() { return this.style.display === 'none'; }
  set hidden(v) { this.style.display = v ? 'none' : ''; }
  get classList() {
    const get = () => this.className.split(/\s+/).filter(x => x);
    const put = l => { this.className = l.join(' '); };
    return {
      contains: n => get().includes(n),
      add: (...n) => put([...new Set([...get(), ...n])]),
      remove: (...n) => put(get().filter(x => !n.includes(x))),
      toggle: (n, force) => {
        const want = force === undefined ? !get().includes(n) : !!force;
        put(want ? [...new Set([...get(), n])] : get().filter(x => x !== n));
        return want;
      }
    };
  }
  get parentElement() { return __el(__parent(this.i)); }
  get parentNode() { return this.parentElement; }
  get children() { return __children(this.i).map(__el); }
  get childNodes() { return this.children; }
  get firstChild() { return this.children[0] || null; }
  get firstElementChild() { return this.firstChild; }
  querySelectorAll(s) { return __find(String(s), this.i).map(__el); }
  querySelector(s) { return this.querySelectorAll(s)[0] || null; }
  getElementsByTagName(n) { return this.querySelectorAll(n); }
  getElementsByClassName(n) { return this.querySelectorAll('.' + n); }
  matches(s) { return __find(String(s), 0).includes(this.i); }
  closest(s) { const all = __find(String(s), 0); for (let e = this; e; e = e.parentElement) if (all.includes(e.i)) return e; return null; }
  contains(o) { for (; o; o = o.parentElement) if (o === this) return true; return false; }
  appendChild(e) { if (e && e.i) __move(e.i, this.i); else if (e && e.__t !== undefined) __html(this.i, __esc(e.__t), false); return e; }
  append(...list) { for (const e of list) this.appendChild(typeof e === 'string' ? {__t: e} : e); }
  prepend(...list) { this.append(...list); }
  insertBefore(e) { return this.appendChild(e); }
  replaceChildren(...list) { for (const c of this.children) c.remove(); this.append(...list); }
  removeChild(e) { if (e && e.i) __move(e.i, 0); return e; }
  remove() { __move(this.i, 0); }
  addEventListener(t, f) { __listen(this, t, f); }
  removeEventListener(t, f) { __unlisten(this, t, f); }
  dispatchEvent(ev) { return !__fire(this, ev.type, ev); }
  click() { __dispatch(this.i, 'click'); }
  focus() {} blur() {} scrollIntoView() {}
  getContext() { return null; }
  getBoundingClientRect() { return {top: 0, left: 0, right: 0, bottom: 0, width: 0, height: 0, x: 0, y: 0}; }
}
const __el = i => i ? __cache[i] || (__cache[i] = new El(i)) : null;
const __q = s => __find(String(s), 0).map(__el);
var document = {
  readyState: 'loading',
  get cookie() { return __getcookie(); }, set cookie(v) { __setcookie(String(v)); },
  querySelectorAll: __q,
  querySelector: s => __q(s)[0] || null,
  getElementById: n => __q('[id="' + n + '"]')[0] || null,
  getElementsByClassName: n => __q('.' + n),
  getElementsByTagName: n => __q(n),
  get body() { return this.querySelector('body'); },
  get head() { return this.querySelector('head'); },
  get documentElement() { return this.querySelector('html'); },
  createElement: t => __el(__create(String(t))) || new El(0),
  createTextNode: t => ({__t: String(t)}),
  createDocumentFragment: () => __el(__create('div')),
  addEventListener(t, f) { if (t === 'DOMContentLoaded') __schedule(() => f({type: t}), 0); else __listen(document, t, f); },
  removeEventListener(t, f) { __unlisten(document, t, f); }
};
window.addEventListener = (t, f) => {
  if (t === 'DOMContentLoaded' || t === 'load') __schedule(() => f({type: t}), 0); else __listen(window, t, f);
};
window.removeEventListener = (t, f) => __unlisten(window, t, f);
// Appelle les ecouteurs d'un objet ; renvoie true si preventDefault() a ete demande
function __fire(o, type, ev) {
  const run = f => {
    try {
      const r = typeof f === 'function' ? f.call(o, ev) : f && f.handleEvent ? f.handleEvent(ev) : undefined;
      if (r === false) ev.preventDefault();
    } catch (e) { __report(e); }
  };
  ev.currentTarget = o;
  for (const f of (o.__l && o.__l[type] || []).slice()) run(f);
  if (typeof o['on' + type] === 'function') run(o['on' + type]);
  else if (o instanceof El) {
    const code = __attr(o.i, 'on' + type);
    if (code) try { run(new Function('event', code)); } catch (e) { __report(e); }
  }
  return ev.defaultPrevented;
}
// Evenement parti d'un element, qui remonte jusqu'a window
function __dispatch(i, type) {
  const target = __el(i);
  if (!target) return false;
  let stopped = false;
  const ev = {type, target, srcElement: target, bubbles: true, defaultPrevented: false, button: 0,
    preventDefault() { this.defaultPrevented = true; },
    stopPropagation() { stopped = true; }, stopImmediatePropagation() { stopped = true; }};
  for (let e = target; e && !stopped; e = e.parentElement) __fire(e, type, ev);
  if (!stopped) __fire(document, type, ev);
  if (!stopped) __fire(window, type, ev);
  return ev.defaultPrevented;
}
function __value(i, v) { const e = __el(i); if (e) { e.value = v; __dispatch(i, 'input'); __dispatch(i, 'change'); } }
// Lance les minuteurs arrives a echeance
function __tick() {
  const now = Date.now(), due = __queue.filter(t => t.at <= now).sort((a, b) => a.at - b.at).slice(0, 20);
  for (const t of due) {
    if (!__queue.includes(t)) continue;
    if (t.every) t.at = now + t.every; else __clear(t.id);
    try { t.f(...t.args); } catch (e) { __report(e); }
  }
}
var setTimeout = (f, d, ...a) => __schedule(f, d, false, a);
var setInterval = (f, d, ...a) => __schedule(f, d, true, a);
var clearTimeout = __clear, clearInterval = __clear;
var requestAnimationFrame = f => __schedule(() => f(Date.now()), 100);
var cancelAnimationFrame = __clear;
var queueMicrotask = f => Promise.resolve().then(f);
var console = {log() {}, info() {}, warn() {}, error() {}, debug() {}};
var navigator = {userAgent: 'wwwiiu', language: 'fr', languages: ['fr'], cookieEnabled: true};
var __storage = () => ({m: {}, getItem(k) { return k in this.m ? this.m[k] : null; },
  setItem(k, v) { this.m[k] = String(v); }, removeItem(k) { delete this.m[k]; }, clear() { this.m = {}; }});
var localStorage = __storage(), sessionStorage = __storage();
var matchMedia = () => ({matches: false, addEventListener() {}, addListener() {}});
var IntersectionObserver = class { observe() {} unobserve() {} disconnect() {} };
var MutationObserver = IntersectionObserver, ResizeObserver = IntersectionObserver;
var fetch = u => new Promise((ok, ko) => {
  const b = __fetch(String(u));
  if (b === null) return ko(new Error('fetch'));
  ok({ok: true, status: 200, text: () => Promise.resolve(b), json: () => new Promise(r => r(JSON.parse(b)))});
});
var innerWidth = 1280, innerHeight = 640, outerWidth = 1280, outerHeight = 720, devicePixelRatio = 1;
var scrollX = 0, scrollY = 0, pageXOffset = 0, pageYOffset = 0;
var screen = {width: 1280, height: 720, availWidth: 1280, availHeight: 720, colorDepth: 24};
var scrollTo = () => {}, scrollBy = () => {}, scroll = () => {}, alert = () => {}, confirm = () => false, prompt = () => null;
var history = {length: 1, state: null, pushState(s) { this.state = s; }, replaceState(s) { this.state = s; }, back() {}, forward() {}, go() {}};
var performance = {now: () => Date.now(), mark() {}, measure() {}};
var getComputedStyle = e => (e && e.style) || {getPropertyValue: () => ''};
var requestIdleCallback = f => __schedule(() => f({didTimeout: false, timeRemaining: () => 10}), 1);
var Event = class { constructor(t, o) { this.type = t; this.bubbles = !!(o && o.bubbles); this.defaultPrevented = false; }
  preventDefault() { this.defaultPrevented = true; } stopPropagation() {} stopImmediatePropagation() {} };
var CustomEvent = class extends Event { constructor(t, o) { super(t, o); this.detail = o && o.detail; } };
var Image = class { constructor() { this.src = ''; } addEventListener() {} };
const __abc = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/';
var btoa = s => { s = String(s); let o = '';
  for (let i = 0; i < s.length; i += 3) {
    const n = (s.charCodeAt(i) << 16) | ((s.charCodeAt(i + 1) || 0) << 8) | (s.charCodeAt(i + 2) || 0), left = s.length - i;
    o += __abc[n >> 18 & 63] + __abc[n >> 12 & 63] + (left > 1 ? __abc[n >> 6 & 63] : '=') + (left > 2 ? __abc[n & 63] : '=');
  }
  return o; };
var atob = s => { let o = '', bits = 0, n = 0;
  for (const c of String(s).replace(/[=\s]/g, '')) {
    n = (n << 6) | __abc.indexOf(c); bits += 6;
    if (bits >= 8) { bits -= 8; o += String.fromCharCode(n >> bits & 255); }
  }
  return o; };
var URLSearchParams = class {
  constructor(q) { this.l = String(q || '').replace(/^\?/, '').split('&').filter(x => x).map(x => {
    const k = x.indexOf('='), d = v => { try { return decodeURIComponent(v.replace(/\+/g, ' ')); } catch (e) { return v; } };
    return k < 0 ? [d(x), ''] : [d(x.slice(0, k)), d(x.slice(k + 1))]; }); }
  get(n) { const f = this.l.find(p => p[0] === n); return f ? f[1] : null; }
  has(n) { return this.get(n) !== null; }
  set(n, v) { this.l = this.l.filter(p => p[0] !== n); this.l.push([n, String(v)]); }
  append(n, v) { this.l.push([n, String(v)]); }
  toString() { return this.l.map(p => encodeURIComponent(p[0]) + '=' + encodeURIComponent(p[1])).join('&'); }
};
// XMLHttpRequest : lecture seule (GET), la reponse arrive juste apres send()
var XMLHttpRequest = class {
  constructor() { this.readyState = 0; this.status = 0; this.responseText = ''; this.response = ''; this.responseType = ''; }
  open(method, url) { this.method = String(method).toUpperCase(); this.url = String(url); this.readyState = 1; }
  setRequestHeader() {} overrideMimeType() {} abort() { this.aborted = true; }
  getResponseHeader() { return null; } getAllResponseHeaders() { return ''; }
  addEventListener(t, f) { __listen(this, t, f); } removeEventListener(t, f) { __unlisten(this, t, f); }
  send() {
    __schedule(() => {
      if (this.aborted) return;
      const b = this.method === 'GET' ? __fetch(this.url) : null;
      this.readyState = 4; this.status = b === null ? 0 : 200; this.responseText = b || '';
      this.response = this.responseText;
      if (this.responseType === 'json') try { this.response = JSON.parse(this.responseText); } catch (e) { this.response = null; }
      const ev = new Event(b === null ? 'error' : 'load'); ev.target = this;
      __fire(this, 'readystatechange', ev); __fire(this, ev.type, ev); __fire(this, 'loadend', ev);
    }, 0);
  }
};
// les sites marques "no-js" passent en mode JavaScript
function __hasjs() { const h = document.documentElement; if (h && h.classList.contains('no-js')) { h.classList.remove('no-js'); h.classList.add('js'); } }
function __location(href) {
  const m = /^(\w+:)\/\/([^\/?#]*)([^?#]*)(\?[^#]*)?(#.*)?$/.exec(href) || [];
  const loc = {protocol: m[1] || '', host: m[2] || '', hostname: (m[2] || '').split(':')[0], pathname: m[3] || '/',
    search: m[4] || '', hash: m[5] || '', origin: (m[1] || '') + '//' + (m[2] || ''),
    get href() { return href; }, set href(v) { __go(String(v)); },
    assign(v) { __go(String(v)); }, replace(v) { __go(String(v)); }, reload() {}, toString() { return href; }};
  Object.defineProperty(globalThis, 'location', {configurable: true, get: () => loc, set: v => __go(String(v))});
  document.location = loc;
}
function __ready() {
  document.readyState = 'complete';
  __tick();
}
)JS";

static void pending() {
    JSContext *other;
    for (int n = 0; n < 200 && JS_ExecutePendingJob(rt, &other) > 0; n++) {}
}

// Execute du code ; renvoie true si le resultat vaut vrai
static bool eval(const std::string &code, Uint32 budget = 0) {
    if (!ctx) return false;
    if (budget) deadline = SDL_GetTicks() + budget;
    JSValue v = JS_Eval(ctx, code.c_str(), code.size(), "page", JS_EVAL_TYPE_GLOBAL);
    bool result = false;
    if (JS_IsException(v)) {
        JSValue error = JS_GetException(ctx);
        logLine("js " + str(ctx, error).substr(0, 200));
        JS_FreeValue(ctx, error);
    } else result = JS_ToBool(ctx, v) > 0;
    JS_FreeValue(ctx, v);
    return result;
}

static void stop() {
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
    ctx = nullptr;
    rt = nullptr;
    nodes.clear();
    doc = nullptr;
    navigation.clear();
    dirty = false;
}

// Execute les scripts de la page, avec des limites de temps et de memoire
static void run(const litehtml::document::ptr &d, const std::string &url, const std::string &page) {
    stop();
    std::string low = page;
    for (char &ch : low) ch = tolower((unsigned char) ch);
    std::vector<std::string> addons;
    std::string dir = addonDir();
    if (DIR *folder = opendir(dir.c_str())) {
        while (dirent *e = readdir(folder))
            if (validAddon(e->d_name)) addons.push_back(dir + "/" + e->d_name);
        closedir(folder);
    }
    if (low.find("<script") == std::string::npos && low.find(" onclick=") == std::string::npos && addons.empty()) return;
    doc = d;
    base = url;
    rt = JS_NewRuntime();
    if (!rt) return;
    JS_SetMemoryLimit(rt, 48 * 1024 * 1024);
    JS_SetMaxStackSize(rt, 128 * 1024);
    deadline = SDL_GetTicks() + 5000;
    JS_SetInterruptHandler(rt, [](JSContext *, void *) -> int { return SDL_GetTicks() > deadline; }, nullptr);
    ctx = JS_NewContext(rt);
    if (!ctx) { stop(); return; }
    JSValue global = JS_GetGlobalObject(ctx);
    auto add = [&](const char *name, JSCFunction *f, int n) {
        JS_SetPropertyStr(ctx, global, name, JS_NewCFunction(ctx, f, name, n));
    };
    add("__find", find, 2);
    add("__text", text, 1);
    add("__html", html, 3);
    add("__attr", attr, 2);
    add("__create", create, 1);
    add("__move", move, 2);
    add("__parent", parentOf, 1);
    add("__children", childrenOf, 1);
    add("__tag", tagOf, 1);
    add("__go", go, 1);
    add("__fetch", download, 1);
    add("__getcookie", getCookie, 0);
    add("__setcookie", setCookie, 1);
    JS_SetPropertyStr(ctx, global, "__url", JS_NewString(ctx, base.c_str()));
    JS_FreeValue(ctx, global);
    eval(PRELUDE);
    eval("__location(__url); __hasjs();");

    for (size_t i = low.find("<script"); i != std::string::npos; i = low.find("<script", i)) {
        size_t open = low.find('>', i);
        if (open == std::string::npos) break;
        size_t close = low.find("</script", open);
        if (close == std::string::npos) break;
        std::string tag = page.substr(i, open - i);
        i = close;
        if (tag.find("json") != std::string::npos || tag.find("template") != std::string::npos) continue; // donnees, pas du code
        size_t s = tag.find("src=");
        if (s != std::string::npos && s + 5 < tag.size()) {
            char q = tag[s + 4];
            bool quoted = q == '"' || q == '\'';
            size_t a = s + (quoted ? 5 : 4), b = tag.find(quoted ? q : ' ', a);
            std::string full = safeUrl(tag.substr(a, b == std::string::npos ? b : b - a));
            if (!full.empty()) eval(resource(full));
        } else {
            eval(page.substr(open + 1, close - open - 1));
        }
        pending();
    }
    for (const std::string &file : addons) {
        FILE *f = fopen(file.c_str(), "r");
        std::string code;
        char buf[1024];
        size_t n;
        while (f && (n = fread(buf, 1, sizeof buf, f)) > 0) code.append(buf, n);
        if (f) fclose(f);
        eval(code);
    }
    eval("__ready();");
    pending();
}

// A appeler a chaque image : fait avancer les minuteurs
static void tick() {
    static Uint32 last = 0;
    if (!ctx || SDL_GetTicks() - last < 100) return;
    last = SDL_GetTicks();
    eval("__tick();", 150);
    pending();
}

// Clic sur un element ; renvoie true si la page annule l'action normale (lien, formulaire)
static bool click(litehtml::element::ptr e) {
    while (e && (!e->get_tagName() || !*e->get_tagName())) e = e->parent(); // texte -> element
    if (!ctx || !e) return false;
    bool prevented = eval("__dispatch(" + std::to_string(idOf(e)) + ", 'click');", 1000);
    pending();
    return prevented;
}

// Texte saisi dans un champ
static void input(const litehtml::element::ptr &e, const std::string &value) {
    if (!ctx || !e) return;
    deadline = SDL_GetTicks() + 1000;
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__typed", JS_NewStringLen(ctx, value.data(), value.size()));
    JS_FreeValue(ctx, global);
    eval("__value(" + std::to_string(idOf(e)) + ", __typed);");
    pending();
}
}
