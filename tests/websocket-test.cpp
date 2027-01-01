// Test PC de websocket.h (reseau requis : serveur d'echo public echo.websocket.org) :
//   g++ -std=c++17 -O1 -o /tmp/websocket-test tests/websocket-test.cpp -lcurl -pthread && /tmp/websocket-test
#include <cstdio>
#include "../websocket.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static std::vector<ws::Event> all;
static bool waitFor(const std::function<bool()> &done) {
    for (int i = 0; i < 1500; i++) {
        for (const ws::Event &e : ws::take()) all.push_back(e);
        if (done()) return true;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    return false;
}
static bool has(ws::Type type, const std::string &data, bool binary = false) {
    for (const ws::Event &e : all)
        if (e.type == type && e.data == data && e.binary == binary) return true;
    return false;
}

int main() {
    const int id = ws::open("wss://echo.websocket.org/", "https://exemple.test", nullptr, "", "", "wwwiiu-test");
    expect(id > 0 && waitFor([] { return !all.empty(); }) && all[0].type == ws::OPENED, "connexion ouverte");
    ws::send(id, "bonjour", false);
    expect(waitFor([] { return has(ws::MESSAGE, "bonjour"); }), "texte renvoye");
    const std::string bytes("\0\1\2\xff", 4), big(100000, 'z');
    ws::send(id, bytes, true);
    expect(waitFor([&] { return has(ws::MESSAGE, bytes, true); }), "binaire renvoye");
    ws::send(id, big, false);
    expect(waitFor([&] { return has(ws::MESSAGE, big); }), "grand message entier");
    ws::close(id, 1000, "fini");
    expect(waitFor([] { return !all.empty() && all.back().type == ws::CLOSED; }) && all.back().code == 1000, "fermeture propre");
    all.clear();
    ws::open("wss://exemple.invalid/", "", nullptr, "", "", "wwwiiu-test");
    expect(waitFor([] { return all.size() >= 2; }) && all[0].type == ws::FAILED && all[1].type == ws::CLOSED && all[1].code == 1006, "adresse introuvable");
    ws::open("wss://echo.websocket.org/", "", nullptr, "", "", "wwwiiu-test");
    ws::stopAll(); // page quittee pendant la connexion
    threads::reap(true);
    expect(threads::dying.empty(), "arret sans blocage");
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
