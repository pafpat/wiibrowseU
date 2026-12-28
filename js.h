// JavaScript : moteur QuickJS + une version reduite du DOM
#include <quickjs.h>
#include <algorithm>

namespace js {
static litehtml::document::ptr doc;
static std::string base;
static std::vector<litehtml::element::ptr> nodes; // id = position + 1
static Uint32 deadline;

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
    if (auto e = node(c, a[0])) doc->append_children_from_string(*e, str(c, a[1]).c_str(), JS_ToBool(c, a[2]) > 0);
    return JS_UNDEFINED;
}
static JSValue attr(JSContext *c, JSValueConst, int argc, JSValueConst *a) {
    auto e = node(c, a[0]);
    if (!e) return JS_NULL;
    std::string name = str(c, a[1]);
    if (argc > 2) {
        e->set_attr(name.c_str(), str(c, a[2]).c_str());
        return JS_UNDEFINED;
    }
    const char *v = e->get_attr(name.c_str());
    return v ? JS_NewString(c, v) : JS_NULL;
}
static JSValue download(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string url = resolve(base, str(c, a[0]));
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
var window = globalThis, self = globalThis;
const __queue = [], __cache = {};
const __later = (f, d) => { if (typeof f === 'function') __queue.push({f, d: d || 0}); return __queue.length; };
const __esc = s => String(s).replace(/&/g, '&amp;').replace(/</g, '&lt;');
const __on = (t, f) => { if (t === 'DOMContentLoaded' || t === 'load') __later(f, 0); };
class El {
  constructor(i) { this.i = i; this.style = {setProperty() {}}; this.dataset = {}; }
  get textContent() { return __text(this.i); }
  set textContent(v) { __html(this.i, __esc(v), true); }
  get innerText() { return __text(this.i); }
  set innerText(v) { this.textContent = v; }
  get innerHTML() { return __esc(__text(this.i)); }
  set innerHTML(v) { __html(this.i, String(v), true); }
  insertAdjacentHTML(where, v) { __html(this.i, String(v), false); }
  getAttribute(n) { return __attr(this.i, n); }
  setAttribute(n, v) { __attr(this.i, n, v); }
  get id() { return __attr(this.i, 'id') || ''; }
  get className() { return __attr(this.i, 'class') || ''; }
  set className(v) { __attr(this.i, 'class', v); }
  get classList() {
    const get = () => this.className.split(/\s+/).filter(x => x);
    const put = l => { this.className = l.join(' '); };
    return {
      contains: n => get().includes(n),
      add: (...n) => put([...new Set([...get(), ...n])]),
      remove: (...n) => put(get().filter(x => !n.includes(x))),
      toggle: n => { const h = get().includes(n); put(h ? get().filter(x => x !== n) : [...get(), n]); return !h; }
    };
  }
  querySelectorAll(s) { return __find(s, this.i).map(__el); }
  querySelector(s) { return this.querySelectorAll(s)[0] || null; }
  appendChild(e) { return e; }
  addEventListener() {}
  removeEventListener() {}
}
const __el = i => __cache[i] || (__cache[i] = new El(i));
const __q = s => __find(s, 0).map(__el);
var document = {
  readyState: 'loading',
  get cookie() { return __getcookie(); }, set cookie(v) { __setcookie(String(v)); },
  querySelectorAll: __q,
  querySelector: s => __q(s)[0] || null,
  getElementById: n => __q('[id="' + n + '"]')[0] || null,
  getElementsByClassName: n => __q('.' + n),
  getElementsByTagName: n => __q(n),
  get body() { return this.querySelector('body'); },
  get documentElement() { return this.querySelector('html'); },
  createElement: () => ({style: {}, dataset: {}, classList: {add() {}, remove() {}},
    setAttribute() {}, appendChild() {}, addEventListener() {}, getContext: () => null}),
  addEventListener: __on
};
window.addEventListener = __on;
window.removeEventListener = () => {};
var setTimeout = __later, setInterval = __later, clearTimeout = () => {}, clearInterval = () => {};
var requestAnimationFrame = () => 0;
var console = {log() {}, info() {}, warn() {}, error() {}, debug() {}};
var navigator = {userAgent: 'wiibrowseU', language: 'fr', languages: ['fr']};
var localStorage = {m: {}, getItem(k) { return k in this.m ? this.m[k] : null; },
  setItem(k, v) { this.m[k] = String(v); }, removeItem(k) { delete this.m[k]; }};
var sessionStorage = localStorage;
var matchMedia = () => ({matches: false, addEventListener() {}, addListener() {}});
var IntersectionObserver = class { observe() {} unobserve() {} disconnect() {} };
var MutationObserver = IntersectionObserver, ResizeObserver = IntersectionObserver;
var fetch = u => new Promise((ok, ko) => {
  const b = __fetch(String(u));
  if (b === null) return ko(new Error('fetch'));
  ok({ok: true, status: 200, text: () => Promise.resolve(b), json: () => new Promise(r => r(JSON.parse(b)))});
});
function __runQueue() {
  document.readyState = 'complete';
  __queue.sort((a, b) => a.d - b.d);
  for (let n = 0; __queue.length && n < 50; n++) { try { __queue.shift().f({}); } catch (e) {} }
}
)JS";

static void eval(JSContext *c, const std::string &code) {
    JSValue v = JS_Eval(c, code.c_str(), code.size(), "page", JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue error = JS_GetException(c);
        logLine("js " + str(c, error).substr(0, 200));
        JS_FreeValue(c, error);
    }
    JS_FreeValue(c, v);
}

// Execute les scripts de la page, avec des limites de temps et de memoire
static void run(const litehtml::document::ptr &d, const std::string &url, const std::string &page) {
    std::string low = page;
    for (char &ch : low) ch = tolower((unsigned char) ch);
    std::vector<std::string> addons;
    std::string dir = addonDir();
    if (DIR *folder = opendir(dir.c_str())) {
        while (dirent *e = readdir(folder))
            if (validAddon(e->d_name)) addons.push_back(dir + "/" + e->d_name);
        closedir(folder);
    }
    if (low.find("<script") == std::string::npos && addons.empty()) return;
    doc = d;
    base = url;
    nodes.clear();
    JSRuntime *rt = JS_NewRuntime();
    if (!rt) return;
    JS_SetMemoryLimit(rt, 48 * 1024 * 1024);
    JS_SetMaxStackSize(rt, 128 * 1024);
    deadline = SDL_GetTicks() + 5000;
    JS_SetInterruptHandler(rt, [](JSContext *, void *) -> int { return SDL_GetTicks() > deadline; }, nullptr);
    JSContext *c = JS_NewContext(rt);
    JSValue global = JS_GetGlobalObject(c);
    auto add = [&](const char *name, JSCFunction *f, int n) {
        JS_SetPropertyStr(c, global, name, JS_NewCFunction(c, f, name, n));
    };
    add("__find", find, 2);
    add("__text", text, 1);
    add("__html", html, 3);
    add("__attr", attr, 2);
    add("__fetch", download, 1);
    add("__getcookie", getCookie, 0);
    add("__setcookie", setCookie, 1);
    JS_FreeValue(c, global);
    eval(c, PRELUDE);
    eval(c, "var location = {href: '', reload() {}};");

    for (size_t i = low.find("<script"); i != std::string::npos; i = low.find("<script", i)) {
        size_t open = low.find('>', i);
        if (open == std::string::npos) break;
        size_t close = low.find("</script", open);
        if (close == std::string::npos) break;
        std::string tag = page.substr(i, open - i);
        i = close;
        if (tag.find("json") != std::string::npos) continue; // donnees, pas du code
        size_t s = tag.find("src=");
        if (s != std::string::npos && s + 5 < tag.size()) {
            char q = tag[s + 4];
            bool quoted = q == '"' || q == '\'';
            size_t a = s + (quoted ? 5 : 4), b = tag.find(quoted ? q : ' ', a);
            std::string full = resolve(base, tag.substr(a, b == std::string::npos ? b : b - a));
            if (!full.empty()) eval(c, load(full).html);
        } else {
            eval(c, page.substr(open + 1, close - open - 1));
        }
    }
    for (const std::string &file : addons) {
        FILE *f = fopen(file.c_str(), "r");
        std::string code;
        char buf[1024];
        size_t n;
        while (f && (n = fread(buf, 1, sizeof buf, f)) > 0) code.append(buf, n);
        if (f) fclose(f);
        eval(c, code);
    }
    eval(c, "__runQueue();");
    JSContext *other;
    for (int n = 0; n < 1000 && JS_ExecutePendingJob(rt, &other) > 0; n++) {}
    JS_FreeContext(c);
    JS_FreeRuntime(rt);
    nodes.clear();
    doc = nullptr;
}
}
