// Web Workers : chaque worker a son propre moteur QuickJS et son fil. Les messages passent d'un moteur a
// l'autre sous forme d'octets (JS_WriteObject : objets, tableaux types, Map, Set, Date...).
// Aucune dependance a la console : teste sur PC par tests/workers-test.cpp.
#pragma once
#include <quickjs.h>
#include <chrono>
#include <deque>
#include <mutex>
#include <string>
#include "threads.h"

namespace workers {

enum Type { MESSAGE, FAILED };
struct Event { int id; Type type; std::vector<uint8_t> data; std::string text; };
typedef std::function<bool(const std::string &url, std::string &out)> Loader; // importScripts() et fetch()

struct Worker : threads::Running {
    int id = 0;
    std::string code, url;
    bool module = false;
    Loader load;
    std::mutex lock; // protege les deux files
    std::deque<std::vector<uint8_t>> inbox;
    std::deque<Event> outbox;
    std::chrono::steady_clock::time_point deadline;
};

static const char *PRELUDE = R"JS(
var self = globalThis;
var __timers = [], __next = 0, __listeners = {};
var __schedule = (f, d, every, args) => {
  if (typeof f !== 'function' || __timers.length > 200) return 0;
  d = Math.max(+d || 0, 0);
  __timers.push({id: ++__next, f, at: Date.now() + d, every: every ? Math.max(d, 30) : 0, args: args || []});
  return __next;
};
var setTimeout = (f, d, ...a) => __schedule(f, d, false, a), setInterval = (f, d, ...a) => __schedule(f, d, true, a);
var clearTimeout = id => { __timers = __timers.filter(t => t.id !== id); }, clearInterval = clearTimeout;
function __tick() {
  const now = Date.now();
  for (const t of __timers.filter(t => t.at <= now).sort((a, b) => a.at - b.at).slice(0, 20)) {
    if (!__timers.includes(t)) continue;
    if (t.every) t.at = now + t.every; else clearTimeout(t.id);
    try { t.f(...t.args); } catch (e) { __error(String(e)); }
  }
}
var addEventListener = (t, f) => { (__listeners[t] || (__listeners[t] = [])).push(f); };
var removeEventListener = (t, f) => { if (__listeners[t]) __listeners[t] = __listeners[t].filter(x => x !== f); };
var onmessage = null;
function __message(data) {
  const ev = {type: 'message', data, target: self, currentTarget: self, ports: []};
  for (const f of [self.onmessage, ...(__listeners.message || [])])
    if (typeof f === 'function') try { f.call(self, ev); } catch (e) { __error(String(e)); }
}
var postMessage = data => { __post(data); };
var close = () => { __close(); };
var console = {log() {}, info() {}, warn() {}, error() {}, debug() {}};
var navigator = {userAgent: 'wwwiiu', language: 'fr', hardwareConcurrency: 3, onLine: true};
var performance = {now: () => Date.now()};
var location = {href: __url, toString() { return __url; }};
var importScripts = (...list) => {
  for (const u of list) { const code = __import(String(u)); if (code === null) throw new Error('NetworkError'); (0, eval)(code); }
};
var fetch = u => new Promise((ok, ko) => {
  const b = __import(String(u && u.url || u));
  if (b === null) return ko(new TypeError('Failed to fetch'));
  ok({ok: true, status: 200, text: () => Promise.resolve(b), json: () => new Promise(r => r(JSON.parse(b)))});
});
)JS";

static Worker *of(JSContext *c) { return (Worker *) JS_GetContextOpaque(c); }
static std::string str(JSContext *c, JSValueConst v) {
    const char *s = JS_ToCString(c, v);
    std::string out = s ? s : "";
    if (s) JS_FreeCString(c, s);
    return out;
}
static void push(Worker &w, Type type, std::vector<uint8_t> data, const std::string &text) {
    std::lock_guard<std::mutex> held(w.lock);
    if (w.outbox.size() < 1000) w.outbox.push_back({w.id, type, std::move(data), text});
}
static JSValue post(JSContext *c, JSValueConst, int, JSValueConst *a) {
    size_t size = 0;
    uint8_t *bytes = JS_WriteObject(c, &size, a[0], JS_WRITE_OBJ_REFERENCE);
    if (!bytes) return JS_EXCEPTION; // une fonction, un objet du moteur : impossible a envoyer
    if (size <= 8 * 1024 * 1024) push(*of(c), MESSAGE, std::vector<uint8_t>(bytes, bytes + size), "");
    js_free(c, bytes);
    return JS_UNDEFINED;
}
static JSValue closeSelf(JSContext *c, JSValueConst, int, JSValueConst *) {
    of(c)->stop = true;
    return JS_UNDEFINED;
}
static JSValue report(JSContext *c, JSValueConst, int, JSValueConst *a) {
    push(*of(c), FAILED, {}, str(c, a[0]).substr(0, 200));
    return JS_UNDEFINED;
}
static JSValue import(JSContext *c, JSValueConst, int, JSValueConst *a) {
    Worker &w = *of(c);
    std::string out;
    if (!w.load || w.stop || !w.load(str(c, a[0]), out)) return JS_NULL;
    w.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10); // l'attente ne compte pas
    return JS_NewStringLen(c, out.data(), out.size());
}
static int interrupt(JSContext *, void *user) {
    Worker *w = (Worker *) user;
    return w->stop || std::chrono::steady_clock::now() > w->deadline;
}
static void jobs(Worker &w, JSRuntime *rt) {
    JSContext *other;
    for (int n = 0; n < 500 && !w.stop && JS_ExecutePendingJob(rt, &other) > 0; n++) {}
}
static void check(Worker &w, JSContext *c, JSValue v) {
    if (JS_IsException(v)) {
        JSValue error = JS_GetException(c);
        if (!w.stop) push(w, FAILED, {}, str(c, error).substr(0, 200));
        JS_FreeValue(c, error);
    }
    JS_FreeValue(c, v);
}
static void evaluate(Worker &w, JSContext *c, const std::string &code, const char *name, int flags) {
    w.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    check(w, c, JS_Eval(c, code.c_str(), code.size(), name, flags));
}

static void run(Worker &w) {
    JSRuntime *rt = JS_NewRuntime(); // cree dans ce fil : la limite de pile se compte depuis ici
    if (!rt) return;
    JS_SetMemoryLimit(rt, 32 * 1024 * 1024);
    JS_SetMaxStackSize(rt, 192 * 1024);
    JS_SetInterruptHandler(rt, interrupt, &w);
    JSContext *c = JS_NewContext(rt);
    if (!c) { JS_FreeRuntime(rt); return; }
    JS_SetContextOpaque(c, &w);
    JSValue global = JS_GetGlobalObject(c);
    auto add = [&](const char *name, JSCFunction *f, int n) { JS_SetPropertyStr(c, global, name, JS_NewCFunction(c, f, name, n)); };
    add("__post", post, 1);
    add("__close", closeSelf, 0);
    add("__error", report, 1);
    add("__import", import, 1);
    JS_SetPropertyStr(c, global, "__url", JS_NewString(c, w.url.c_str()));
    evaluate(w, c, PRELUDE, "worker", JS_EVAL_TYPE_GLOBAL);
    evaluate(w, c, w.code, "worker-script", w.module ? JS_EVAL_TYPE_MODULE : JS_EVAL_TYPE_GLOBAL);
    jobs(w, rt);
    while (!w.stop) {
        std::deque<std::vector<uint8_t>> received;
        {
            std::lock_guard<std::mutex> held(w.lock);
            received.swap(w.inbox);
        }
        for (const auto &m : received) {
            if (w.stop) break;
            w.deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
            JSValue data = JS_ReadObject(c, m.data(), m.size(), JS_READ_OBJ_REFERENCE);
            if (JS_IsException(data)) { check(w, c, data); continue; }
            JSValue f = JS_GetPropertyStr(c, global, "__message");
            check(w, c, JS_Call(c, f, JS_UNDEFINED, 1, &data));
            JS_FreeValue(c, f);
            JS_FreeValue(c, data);
            jobs(w, rt);
        }
        if (w.stop) break;
        evaluate(w, c, "__tick();", "timers", JS_EVAL_TYPE_GLOBAL);
        jobs(w, rt);
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    JS_FreeValue(c, global);
    JS_FreeContext(c);
    JS_FreeRuntime(rt);
}

static std::vector<std::shared_ptr<Worker>> list;
static int lastId = 0;

// renvoie l'identifiant du worker, 0 s'il y en a deja quatre
static int start(const std::string &code, const std::string &url, bool module, const Loader &load) {
    if (list.size() >= 4 || code.size() > 4 * 1024 * 1024) return 0;
    auto w = std::make_shared<Worker>();
    w->id = ++lastId;
    w->code = code;
    w->url = url;
    w->module = module;
    w->load = load;
    list.push_back(w);
    Worker *raw = w.get(); // la liste (puis threads::dying) garde le worker tant que son fil tourne
    threads::start(w, [raw] { run(*raw); });
    return w->id;
}
// Envoie "value" (du moteur de la page) a un worker ; false : impossible a copier (une exception est levee)
static bool send(int id, JSContext *c, JSValueConst value) {
    size_t size = 0;
    uint8_t *bytes = JS_WriteObject(c, &size, value, JS_WRITE_OBJ_REFERENCE);
    if (!bytes) return false;
    for (auto &w : list)
        if (w->id == id && size <= 8 * 1024 * 1024) {
            std::lock_guard<std::mutex> held(w->lock);
            if (w->inbox.size() < 1000) w->inbox.emplace_back(bytes, bytes + size);
        }
    js_free(c, bytes);
    return true;
}
static std::vector<Event> take() {
    std::vector<Event> out;
    for (auto &w : list) {
        std::lock_guard<std::mutex> held(w->lock);
        while (!w->outbox.empty() && out.size() < 100) {
            out.push_back(std::move(w->outbox.front()));
            w->outbox.pop_front();
        }
    }
    for (size_t i = list.size(); i-- > 0;) { // un worker qui s'est ferme seul libere sa place
        bool done = false;
        if (list[i]->finished) {
            std::lock_guard<std::mutex> held(list[i]->lock);
            done = list[i]->outbox.empty();
        }
        if (done) {
            threads::drop(list[i]);
            list.erase(list.begin() + i);
        }
    }
    return out;
}
static void terminate(int id) {
    for (size_t i = 0; i < list.size(); i++)
        if (list[i]->id == id) {
            threads::drop(list[i]);
            list.erase(list.begin() + i);
            return;
        }
}
static void stopAll() {
    for (auto &w : list) threads::drop(w);
    list.clear();
}
}
