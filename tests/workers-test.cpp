// Test PC de workers.h, avec le vrai moteur : sh tests/make-workers-test.sh
#include <cstdio>
#include <cstring>
#include "../workers.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static JSContext *page;
static std::vector<std::string> got, errors;
static std::string text(JSValueConst v) {
    JSValue json = JS_JSONStringify(page, v, JS_UNDEFINED, JS_UNDEFINED);
    const std::string out = workers::str(page, json);
    JS_FreeValue(page, json);
    return out;
}
static bool waitFor(const std::function<bool()> &done) {
    for (int i = 0; i < 800; i++) {
        for (const workers::Event &e : workers::take()) {
            if (e.type == workers::FAILED) { errors.push_back(e.text); continue; }
            JSValue v = JS_ReadObject(page, e.data.data(), e.data.size(), JS_READ_OBJ_REFERENCE);
            got.push_back(text(v));
            JS_FreeValue(page, v);
        }
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
static void send(int id, const char *js) {
    JSValue v = JS_Eval(page, js, strlen(js), "page", JS_EVAL_TYPE_GLOBAL);
    workers::send(id, page, v);
    JS_FreeValue(page, v);
}

int main() {
    JSRuntime *rt = JS_NewRuntime();
    page = JS_NewContext(rt);
    const workers::Loader load = [](const std::string &url, std::string &out) {
        if (url != "lib.js") return false;
        out = "var triple = x => x * 3;";
        return true;
    };
    const int id = workers::start("importScripts('lib.js'); onmessage = e => postMessage({n: triple(e.data.n), list: e.data.list, big: e.data.list instanceof Uint8Array});",
                                  "https://site.test/w.js", false, load);
    send(id, "({n: 14, list: new Uint8Array([1,2,3])})");
    expect(id > 0 && waitFor([] { return got.size() == 1; }) && got[0] == "{\"n\":42,\"list\":{\"0\":1,\"1\":2,\"2\":3},\"big\":true}", "message aller et retour, importScripts, tableau type");
    got.clear();
    const int timer = workers::start("let n = 0; const t = setInterval(() => { postMessage(++n); if (n === 3) { clearInterval(t); Promise.resolve().then(() => postMessage('fin')); } }, 30);", "x", false, load);
    expect(waitFor([] { return got.size() == 4; }) && got[0] == "1" && got[3] == "\"fin\"", "minuteurs et promesses");
    got.clear();
    workers::start("addEventListener('message', () => postMessage(() => 1)); postMessage(location.href);", "https://site.test/a.js", false, load);
    expect(waitFor([] { return got.size() == 1; }) && got[0] == "\"https://site.test/a.js\"", "location");
    workers::start("pas du javascript (", "x", false, load);
    expect(waitFor([] { return !errors.empty(); }), "erreur signalee");
    expect(workers::start("1", "x", false, load) == 0, "quatre au plus");
    workers::terminate(id);
    workers::terminate(timer);
    const int busy = workers::start("postMessage('pret'); for (;;) {}", "x", false, load);
    got.clear();
    expect(busy > 0 && waitFor([] { return !got.empty(); }), "boucle sans fin lancee");
    const auto before = std::chrono::steady_clock::now();
    workers::stopAll();
    threads::reap(true);
    expect(threads::dying.empty() && std::chrono::steady_clock::now() - before < std::chrono::seconds(3), "boucle sans fin arretee");
    JS_FreeContext(page);
    JS_FreeRuntime(rt);
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
