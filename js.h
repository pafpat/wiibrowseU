// JavaScript : moteur QuickJS + une version reduite du DOM.
// Le moteur reste en vie tant que la page est affichee : clics, minuteurs, creation d'elements.
#include <quickjs.h>
#include <algorithm>
#include <map>
#include "webstore.h"
#include "canvas.h"
#include "websocket.h"
#include "workers.h"
#include "sha.h"
#include "mse.h"
#include <malloc.h>
#include <functional>
#ifdef __WIIU__
#include <coreinit/fiber.h>
#endif
#include <cstring>
#include <set>
#include <litehtml/el_text.h>

namespace js {
static litehtml::document::ptr doc;
static std::string base;
static std::string address; // vraie adresse de la page : c'est elle qui fixe l'origine, jamais <base href>
static std::vector<litehtml::element::ptr> nodes; // id = position + 1
static Uint32 deadline;
static JSRuntime *rt = nullptr;
static JSContext *ctx = nullptr;
static void flush();
static bool dirty = false;      // la page a ete modifiee : il faut la remettre en forme
static bool verbose = false;    // banc d'essai : details des erreurs
static size_t stackLimit = 48 * 1024; // pile des scripts (le fil principal n'a que 64 Ko)
static bool bigStack = false; // page a l'essai (YouTube) : ses scripts ont leur propre pile
static bool onBig = false;
static Uint32 patience = 0; // duree minimale laissee a un script avant de le couper (cadres a l'essai)
static std::string debugPrelude; // banc d'essai : code execute avant ceux de la page
static std::string navigation;  // adresse demandee par un script
// cadres avec scripts (frames.h) : option a l'essai
static bool framesOn = false;
static int currentFrame = 0; // 0 : la page elle-meme
static std::string frameReferrer;
static void dropFrames();
static void tickFrames();
// Les lecteurs des sites : ce qu'ils demandent a la video, et ce qu'ils peuvent en savoir
struct VideoRequest { std::string op, url; bool gesture; };
static std::vector<VideoRequest> videoRequests;
struct VideoState { bool active = false, paused = true, full = false; float position = 0, duration = 0; };
static VideoState videoState;
static bool gesture = false; // le script repond a un toucher : il a le droit de lancer la video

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
// "a, b[x=',']:not(c, d)" -> les selecteurs separes par les virgules du premier niveau
static std::vector<std::string> selectors(const std::string &list) {
    std::vector<std::string> out(1);
    int depth = 0;
    char quote = 0;
    for (char ch : list) {
        if (quote) { if (ch == quote) quote = 0; }
        else if (ch == '"' || ch == '\'') quote = ch;
        else if (ch == '(' || ch == '[') depth++;
        else if (ch == ')' || ch == ']') depth--;
        else if (ch == ',' && depth <= 0) { out.push_back(""); continue; }
        out.back() += ch;
    }
    return out;
}
// __find(selecteur, parent) -> liste d'identifiants
static JSValue find(JSContext *c, JSValueConst, int, JSValueConst *a) {
    litehtml::element::ptr from = node(c, a[1]);
    if (!from) from = doc->root();
    JSValue arr = JS_NewArray(c);
    uint32_t n = 0;
    if (!from) return arr;
    // litehtml ne sait pas les listes "a, b" : chaque selecteur est cherche, puis le tout remis dans l'ordre de la page
    const std::vector<std::string> parts = selectors(str(c, a[0]));
    if (parts.size() == 1) {
        for (auto &e : from->select_all(parts[0])) JS_SetPropertyUint32(c, arr, n++, JS_NewInt32(c, idOf(e)));
        return arr;
    }
    std::set<litehtml::element *> wanted;
    for (const std::string &part : parts)
        for (auto &e : from->select_all(part)) wanted.insert(e.get());
    std::vector<litehtml::element::ptr> todo{from};
    while (!todo.empty() && n < wanted.size()) {
        const litehtml::element::ptr e = todo.back();
        todo.pop_back();
        if (wanted.count(e.get())) JS_SetPropertyUint32(c, arr, n++, JS_NewInt32(c, idOf(e)));
        std::vector<litehtml::element::ptr> kids(e->children().begin(), e->children().end());
        todo.insert(todo.end(), kids.rbegin(), kids.rend());
    }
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
    std::string url = safeUrl(str(c, a[0])), body;
    if (url.empty() || !scriptFetch(address, url, body)) return JS_NULL;
    return JS_NewStringLen(c, body.data(), body.size());
}
static JSValue getCookie(JSContext *c, JSValueConst, int, JSValueConst *) {
    return JS_NewString(c, readCookies(address).c_str());
}
static JSValue setCookie(JSContext *c, JSValueConst, int, JSValueConst *a) {
    writeCookie(address, str(c, a[0]));
    return JS_UNDEFINED;
}

// Remet une partie de la page en HTML : innerHTML et outerHTML
static void escaped(const std::string &s, std::string &out, bool attribute) {
    for (char c : s)
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '"' && attribute) out += "&quot;";
        else out += c;
}
static void write(const litehtml::element::ptr &e, std::string &out, int depth, bool raw) {
    if (!e || depth > 200 || out.size() > 1024 * 1024) return;
    const char *name = e->get_tagName();
    const std::string tag = name ? name : "";
    const auto *attributes = e->html_attributes();
    if (!attributes || tag.empty()) { // texte ou espace
        std::string content;
        if (e->children().empty()) e->get_text(content);
        if (raw) out += content; else escaped(content, out, false);
        return;
    }
    if (tag[0] == ':') return; // ::before et ::after ne font pas partie de la page
    out += "<" + tag;
    for (const auto &a : *attributes) {
        out += " " + a.first + "=\"";
        escaped(a.second, out, true);
        out += "\"";
    }
    out += ">";
    static const char *empty[] = {"br", "img", "input", "meta", "link", "hr", "area", "base", "col", "embed", "source", "track", "wbr"};
    for (const char *v : empty)
        if (tag == v) return;
    for (const auto &child : e->children()) write(child, out, depth + 1, tag == "script" || tag == "style");
    out += "</" + tag + ">";
}
static JSValue inner(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string out;
    if (auto e = node(c, a[0])) {
        const char *name = e->get_tagName();
        const std::string tag = name ? name : "";
        for (const auto &child : e->children()) write(child, out, 0, tag == "script" || tag == "style");
    }
    return JS_NewStringLen(c, out.data(), out.size());
}
static JSValue outer(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string out;
    write(node(c, a[0]), out, 0, false);
    return JS_NewStringLen(c, out.data(), out.size());
}

// localStorage (garde sur la carte SD, un fichier par site) et sessionStorage (le temps que l'application tourne)
static std::map<std::string, webstore::Store> local, session, hidden; // hidden : navigation privee, jamais ecrit
static webstore::Store &storeOf(JSContext *c, JSValueConst kind, std::string *file = nullptr) {
    int32_t persistent = 0;
    JS_ToInt32(c, &persistent, kind);
    const std::string origin = web::origin(address);
    const std::string key = origin == "null" ? "page:" + address : origin;
    const std::string path = persistent && origin != "null" && !storageDir().empty() ? storageDir() + "/" + webstore::fileName(origin) : "";
    if (privateMode) return hidden[(persistent ? "l:" : "s:") + key];
    webstore::Store &s = (persistent ? local : session)[key];
    if (!path.empty() && !s.loaded) s.load(path);
    if (file) *file = path;
    return s;
}
static void flush() {
    for (auto &entry : local)
        if (entry.second.dirty) entry.second.save(storageDir() + "/" + webstore::fileName(entry.first));
}
static void forgetPrivate() { hidden.clear(); }
// Effacer les cookies efface aussi ces donnees
static void forget() {
    local.clear();
    session.clear();
    const std::string dir = storageDir();
    if (DIR *folder = opendir(dir.c_str())) {
        while (dirent *e = readdir(folder))
            if (e->d_name[0] != '.') remove((dir + "/" + e->d_name).c_str());
        closedir(folder);
    }
}
// __store(action, genre, cle, valeur) : 0 lire, 1 ecrire, 2 retirer, 3 vider, 4 liste des cles
static JSValue storage(JSContext *c, JSValueConst, int, JSValueConst *a) {
    int32_t action = 0;
    JS_ToInt32(c, &action, a[0]);
    webstore::Store &s = storeOf(c, a[1]);
    const std::string key = str(c, a[2]);
    if (action == 0) {
        const std::string *v = s.get(key);
        return v ? JS_NewStringLen(c, v->data(), v->size()) : JS_NULL;
    }
    if (action == 1) return JS_NewBool(c, s.set(key, str(c, a[3])));
    if (action == 2) s.remove(key);
    if (action == 3) s.clear();
    if (action == 4) {
        JSValue arr = JS_NewArray(c);
        uint32_t n = 0;
        for (const auto &e : s.values) JS_SetPropertyUint32(c, arr, n++, JS_NewStringLen(c, e.first.data(), e.first.size()));
        return arr;
    }
    return JS_UNDEFINED;
}

#include "jsweb.js.h"
// __video(operation, adresse) et __videostate()
static JSValue videoCall(JSContext *c, JSValueConst, int, JSValueConst *a) {
    if (videoRequests.size() < 20) videoRequests.push_back({str(c, a[0]), str(c, a[1]), gesture});
    return JS_UNDEFINED;
}
static JSValue videoRead(JSContext *c, JSValueConst, int, JSValueConst *) {
    const double values[] = {videoState.active ? 1.0 : 0, videoState.paused ? 1.0 : 0, videoState.full ? 1.0 : 0, videoState.position, videoState.duration};
    JSValue arr = JS_NewArray(c);
    for (uint32_t i = 0; i < 5; i++) JS_SetPropertyUint32(c, arr, i, JS_NewFloat64(c, values[i]));
    return arr;
}
// __runScript(adresse ou null, code) : execute un script ajoute par la page ; false si introuvable
static JSValue runScript(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string name = base, code;
    if (JS_IsString(a[0])) {
        name = str(c, a[0]);
        if (blocked(name) || name.find("wbu.local") != std::string::npos) return JS_FALSE;
        const Uint32 from = SDL_GetTicks();
        code = resource(name);
        deadline += SDL_GetTicks() - from; // le telechargement n'est pas du temps d'execution
        if (code.empty() || code.compare(0, 13, "<p class=err>") == 0) return JS_FALSE;
    } else code = str(c, a[1]);
    deadline = std::max(deadline, SDL_GetTicks() + std::max<Uint32>(2000, patience));
    JSValue v = JS_Eval(c, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_GLOBAL);
    if (JS_IsException(v)) {
        JSValue error = JS_GetException(c);
        logLine("js " + str(c, error).substr(0, 200));
        if (verbose) {
            JSValue stack = JS_GetPropertyStr(c, error, "stack");
            logLine("   " + str(c, stack).substr(0, 600));
            JS_FreeValue(c, stack);
        }
        JS_FreeValue(c, error);
    }
    JS_FreeValue(c, v);
    return JS_TRUE;
}
static JSValue consoleLine(JSContext *c, JSValueConst, int, JSValueConst *a) { // banc d'essai : console.log de la page
    logLine("console " + str(c, a[0]));
    return JS_UNDEFINED;
}
static const char *PRELUDE = R"JS(
var window = globalThis, self = globalThis, top = globalThis, parent = globalThis;
const __cache = {};
let __queue = [], __timer = 0;
const __schedule = (f, d, every, args) => {
  if (typeof f !== 'function' || __queue.length > 200) return 0;
  d = Math.max(+d || 0, 0);
  __queue.push({id: ++__timer, f, at: Date.now() + d, every: every ? Math.max(d, 30) : 0, args: args || []});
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
  get innerHTML() { return __inner(this.i); }
  set innerHTML(v) { __html(this.i, String(v), true); }
  get outerHTML() { return __outer(this.i); }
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
var __px = 0, __py = 0; // endroit du dernier clic
// Evenement parti d'un element, qui remonte jusqu'a window
function __dispatch(i, type) {
  const target = __el(i);
  if (!target) return false;
  let stopped = false;
  const ev = {type, target, srcElement: target, bubbles: true, defaultPrevented: false, button: 0, isTrusted: true,
    clientX: __px, clientY: __py, pageX: __px, pageY: __py, x: __px, y: __py, offsetX: __px - __rect(i)[0], offsetY: __py - __rect(i)[1],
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
var requestAnimationFrame = f => __schedule(() => f(performance.now()), 30);
var cancelAnimationFrame = __clear;
var queueMicrotask = f => Promise.resolve().then(f);
var console = {log() {}, info() {}, warn() {}, error() {}, debug() {}};
var navigator = {userAgent: 'wwwiiu', language: 'fr', languages: ['fr'], cookieEnabled: true};
// localStorage (1) et sessionStorage (0) : s'utilisent aussi comme des objets (localStorage.theme = 'x')
const __storage = kind => {
  const api = {
    getItem: k => __store(0, kind, String(k)),
    setItem: (k, v) => { if (!__store(1, kind, String(k), String(v))) throw new Error('QuotaExceededError'); },
    removeItem: k => { __store(2, kind, String(k)); },
    clear: () => { __store(3, kind, ''); },
    key: n => __store(4, kind, '')[n] ?? null,
    get length() { return __store(4, kind, '').length; }
  };
  return new Proxy(api, {
    get: (o, p) => p in o || typeof p !== 'string' ? o[p] : o.getItem(p) ?? undefined,
    set: (o, p, v) => { o.setItem(p, v); return true; },
    deleteProperty: (o, p) => { o.removeItem(p); return true; },
    has: (o, p) => p in o || o.getItem(p) !== null,
    ownKeys: () => __store(4, kind, ''),
    getOwnPropertyDescriptor: (o, p) => o.getItem(p) === null ? undefined : {value: o.getItem(p), enumerable: true, configurable: true, writable: true}
  });
};
var localStorage = __storage(1), sessionStorage = __storage(0);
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
#include "jsweb.h"
#include "jslive.js.h"
#include "jslive.h"


// Le programme principal n'a que 64 Ko de pile : le lecteur de YouTube en demande plusieurs fois plus
static bool needsStack() { return bigStack && !onBig; }
static void onStack(const std::function<void()> &work) {
#ifdef __WIIU__
    static const size_t SIZE = 1024 * 1024;
    static char *block = (char *) memalign(64, SIZE);
    if (block) {
        onBig = true;
        OSSwitchFiberEx((uint32_t) &work, 0, 0, 0, [](uint32_t w, uint32_t, uint32_t, uint32_t) {
            if (rt) JS_UpdateStackTop(rt);
            (*(const std::function<void()> *) w)();
        }, block + SIZE - 64);
        onBig = false;
        return;
    }
#endif
    work();
}
// a appeler avant d'afficher une page : reglages du moteur pour elle
static void prepare(const std::string &url) {
    const bool trial = mse::trial && url.compare(0, 30, "https://www.youtube.com/embed/") == 0;
    bigStack = trial;
    stackLimit = trial ? 512 * 1024 : 48 * 1024; // sous les 64 Ko du fil principal : erreur de script plutot que plantage
    patience = trial ? 30000 : 0;
    frameReferrer = trial ? mse::APP_PAGE : "";
}

static void pending() {
    JSContext *other;
    for (int n = 0; n < 20000 && SDL_GetTicks() <= deadline && JS_ExecutePendingJob(rt, &other) > 0; n++) {}
}

// Execute du code ; renvoie true si le resultat vaut vrai
static bool eval(const std::string &code, Uint32 budget = 0) {
    if (!ctx) return false;
    if (budget) deadline = SDL_GetTicks() + std::max(budget, patience);
    JSValue v = JS_Eval(ctx, code.c_str(), code.size(), "page", JS_EVAL_TYPE_GLOBAL);
    bool result = false;
    if (JS_IsException(v)) {
        JSValue error = JS_GetException(ctx);
        logLine("js " + str(ctx, error).substr(0, 200));
        if (verbose) { // banc d'essai sur PC : ou l'erreur s'est produite
            JSValue stack = JS_GetPropertyStr(ctx, error, "stack");
            logLine("   " + str(ctx, stack).substr(0, 600));
            JS_FreeValue(ctx, stack);
        }
        JS_FreeValue(ctx, error);
    } else result = JS_ToBool(ctx, v) > 0;
    JS_FreeValue(ctx, v);
    return result;
}

static void stop() {
    if (!currentFrame) {
        dropFrames();
        mse::reset();
    }
    stopLive();
    flush();
    if (ctx) JS_FreeContext(ctx);
    if (rt) JS_FreeRuntime(rt);
    ctx = nullptr;
    rt = nullptr;
    nodes.clear();
    doc = nullptr;
    navigation.clear();
    dirty = false;
    videoRequests.clear();
}

// Execute les scripts de la page, avec des limites de temps et de memoire
static JSValue toFrame(JSContext *c, JSValueConst, int, JSValueConst *a);
static JSValue toParent(JSContext *c, JSValueConst, int, JSValueConst *a);
static void run(const litehtml::document::ptr &d, const std::string &url, const std::string &real, const std::string &page) {
    if (needsStack()) return onStack([&] { run(d, url, real, page); });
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
    if (low.find("<script") == std::string::npos && low.find(" onclick=") == std::string::npos && low.find(" onchange=") == std::string::npos && addons.empty() && !(framesOn && low.find("<iframe") != std::string::npos)) return;
    doc = d;
    base = url;
    address = real;
    rt = JS_NewRuntime();
    if (!rt) return;
    JS_SetMemoryLimit(rt, 48 * 1024 * 1024);
    JS_SetMaxStackSize(rt, stackLimit);
    deadline = SDL_GetTicks() + std::max<Uint32>(5000, patience);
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
    add("__inner", inner, 1);
    add("__outer", outer, 1);
    add("__store", storage, 4);
    add("__nodes", nodesOf, 1);
    add("__newtext", newText, 1);
    add("__insert", insert, 3);
    add("__names", namesOf, 1);
    add("__remattr", removeAttr, 2);
    add("__rect", rectOf, 1);
    add("__request", request, 5);
    add("__dialog", dialog, 2);
    add("__cvnew", canvasNew, 1);
    add("__cv", canvasCall, 8);
    add("__image", image, 1);
    add("__wsopen", socketOpen, 2);
    add("__wssend", socketSend, 3);
    add("__wsclose", socketClose, 3);
    add("__wkstart", workerStart, 3);
    add("__wkpost", workerPost, 2);
    add("__wkstop", workerStop, 1);
    add("__video", videoCall, 2);
    add("__videostate", videoRead, 0);
    add("__runScript", runScript, 2);
    add("__toFrame", toFrame, 3);
    add("__toParent", toParent, 2);
    add("__digest", digestOf, 2);
    add("__mse", mediaSource, 3);
    if (verbose) add("__hlog", consoleLine, 1);
    dialogs = 0;
    modules = 0;
    JS_SetModuleLoaderFunc(rt, moduleName, loadModule, nullptr);
    if (verbose) JS_SetHostPromiseRejectionTracker(rt, [](JSContext *c, JSValueConst, JSValueConst reason, bool handled, void *) {
        if (handled) return;
        JSValue stack = JS_GetPropertyStr(c, reason, "stack");
        logLine("promise rejetee : " + str(c, reason).substr(0, 200) + " " + str(c, stack).substr(0, 400));
        JS_FreeValue(c, stack);
    }, nullptr);
    JS_SetPropertyStr(ctx, global, "__url", JS_NewString(ctx, address.c_str()));
    JS_FreeValue(ctx, global);
    eval(PRELUDE);
    eval(PRELUDE_WEB);
    eval(PRELUDE_LIVE);
    if (!debugPrelude.empty()) eval(debugPrelude);
    if (framesOn || !frameReferrer.empty()) {
        JSValue g = JS_GetGlobalObject(ctx);
        JS_SetPropertyStr(ctx, g, "__referrer", JS_NewString(ctx, frameReferrer.c_str()));
        JS_FreeValue(ctx, g);
        eval(framesOn ? (currentFrame ? "__enframe();" : "__framed();") : "document.referrer = __referrer;");
    }
    eval("__location(__url); __hasjs();");

    struct Script { std::string url, code; bool module; int index; };
    std::vector<Script> later; // defer et modules : apres les scripts ordinaires
    auto start = [&](const Script &s) {
        const Uint32 from = SDL_GetTicks();
        const std::string code = s.url.empty() ? s.code : resource(s.url);
        deadline += SDL_GetTicks() - from; // le telechargement n'est pas du temps d'execution
        deadline = std::max(deadline, SDL_GetTicks() + std::max<Uint32>(1500, patience));
        eval("__current(" + std::to_string(s.module ? -1 : s.index) + ");");
        if (!s.module) eval(code);
        else {
            const std::string name = s.url.empty() ? base + "#module" + std::to_string(s.index) : s.url;
            JSValue done = JS_Eval(ctx, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_MODULE);
            pending();
            JSValue error = JS_IsException(done) ? JS_GetException(ctx)
                : JS_PromiseState(ctx, done) == JS_PROMISE_REJECTED ? JS_PromiseResult(ctx, done) : JS_UNDEFINED;
            if (!JS_IsUndefined(error)) logLine("js module " + str(ctx, error).substr(0, 200));
            JS_FreeValue(ctx, error);
            JS_FreeValue(ctx, done);
        }
        pending();
        // un navigateur laisse passer les taches differees (setTimeout 0) pendant qu'il recoit le script suivant
        if (!s.url.empty()) {
            deadline = std::max(deadline, SDL_GetTicks() + std::max<Uint32>(1500, patience));
            eval("__tick();");
            pending();
        }
    };
    // valeur d'un attribut de la balise ("" si absent) ; present() pour les attributs sans valeur
    auto value = [](const std::string &tag, const std::string &lowTag, const std::string &name) {
        for (size_t s = lowTag.find(name + "="); s != std::string::npos; s = lowTag.find(name + "=", s + 1)) {
            if (s == 0 || !isspace((unsigned char) lowTag[s - 1])) continue;
            size_t a = s + name.size() + 1;
            const char q = a < tag.size() ? tag[a] : 0;
            const bool quoted = q == '"' || q == '\'';
            if (quoted) a++;
            const size_t b = tag.find_first_of(quoted ? std::string(1, q) : std::string(" \t\r\n"), a);
            return tag.substr(a, b == std::string::npos ? b : b - a);
        }
        return std::string();
    };
    int index = 0;
    for (size_t i = low.find("<script"); i != std::string::npos; i = low.find("<script", i), index++) {
        size_t open = low.find('>', i);
        if (open == std::string::npos) break;
        size_t close = low.find("</script", open);
        if (close == std::string::npos) break;
        const std::string tag = page.substr(i, open - i), lowTag = low.substr(i, open - i);
        i = close;
        const std::string type = value(tag, lowTag, "type");
        const bool module = type == "module";
        // donnees, pas du code ; "nomodule" est reserve aux vieux navigateurs
        if (!module && !type.empty() && type.find("javascript") == std::string::npos) continue;
        if (lowTag.find(" nomodule") != std::string::npos) continue;
        Script s{"", "", module, index};
        const std::string src = value(tag, lowTag, "src");
        if (!src.empty()) {
            s.url = safeUrl(src);
            if (s.url.empty()) continue;
        } else s.code = page.substr(open + 1, close - open - 1);
        if (module || (!s.url.empty() && lowTag.find(" defer") != std::string::npos)) later.push_back(s);
        else start(s);
    }
    for (const Script &s : later) start(s);
    eval("__current(-1);");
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
    if (needsStack()) return onStack([] { tick(); });
    static Uint32 last = 0;
    threads::reap(); // fils des pages quittees
    // YouTube pendant la lecture : ses minuteurs moins souvent, pour ne pas faire saccader l'image
    if (!ctx || SDL_GetTicks() - last < (bigStack && videoState.active ? 500u : lively() || framesOn ? 30u : 100u)) return;
    last = SDL_GetTicks();
    static Uint32 saved = 0;
    if (SDL_GetTicks() - saved > 3000) { flush(); saved = SDL_GetTicks(); }
    deliver();
    eval("__tick();", 150);
    pending();
    tickFrames();
}

// Clic sur un element ; renvoie true si la page annule l'action normale (lien, formulaire)
static bool click(litehtml::element::ptr e) {
    if (needsStack()) {
        bool prevented = false;
        onStack([&] { prevented = click(e); });
        return prevented;
    }
    while (e && (!e->get_tagName() || !*e->get_tagName())) e = e->parent(); // texte -> element
    if (!ctx || !e) return false;
    const std::string id = std::to_string(idOf(e));
    gesture = true;
    eval("__dispatch(" + id + ", 'mousedown'); __dispatch(" + id + ", 'mouseup');", 1000);
    bool prevented = eval("__dispatch(" + id + ", 'click');", 1000);
    pending();
    gesture = false;
    return prevented;
}
// Previent les lecteurs de la page (play, pause, timeupdate, fullscreenchange...)
static void videoEvent(const char *name) {
    if (needsStack()) return onStack([&] { videoEvent(name); });
    if (!ctx) return;
    eval(std::string("__videoEvent('") + name + "');", 200);
    pending();
}

// Ou la page a ete touchee, pour les jeux et les dessins
static void pointer(int x, int y) {
    if (needsStack()) return onStack([&] { pointer(x, y); });
    if (ctx) eval("__px = " + std::to_string(x) + "; __py = " + std::to_string(y) + ";", 100);
}

// Choix fait dans une liste <select>
static void changed(const litehtml::element::ptr &e) {
    if (needsStack()) return onStack([&] { changed(e); });
    if (!ctx || !e) return;
    gesture = true;
    eval("__chosen(" + std::to_string(idOf(e)) + ");", 1000);
    pending();
    gesture = false;
}

// Texte saisi dans un champ
static void input(const litehtml::element::ptr &e, const std::string &value) {
    if (needsStack()) return onStack([&] { input(e, value); });
    if (!ctx || !e) return;
    deadline = SDL_GetTicks() + 1000;
    JSValue global = JS_GetGlobalObject(ctx);
    JS_SetPropertyStr(ctx, global, "__typed", JS_NewStringLen(ctx, value.data(), value.size()));
    JS_FreeValue(ctx, global);
    eval("__value(" + std::to_string(idOf(e)) + ", __typed);");
    pending();
}
#include "frames.h"
}
