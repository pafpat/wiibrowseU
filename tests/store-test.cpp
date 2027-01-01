// Test PC de webstore.h
#include <cctype>
#include <cstdio>
#include "../webstore.h"

static int bad = 0;
static void check(const char *name, bool ok) {
    printf("%s %s\n", ok ? "OK  " : "ECHEC", name);
    bad += !ok;
}
int main() {
    const char *file = "store-test.tmp";
    webstore::Store a, b;
    a.set("theme", "sombre");
    a.set("vide", "");
    a.set("lignes", std::string("a\nb 1 2\n\0c", 10));
    a.save(file);
    b.load(file);
    check("relu a l'identique", b.values == a.values && b.used == a.used);
    check("quota", !b.set("gros", std::string(webstore::QUOTA, 'x')) && b.get("gros") == nullptr);
    b.remove("theme");
    check("retrait", !b.get("theme") && b.dirty);
    b.clear();
    b.save(file);
    check("fichier efface quand vide", fopen(file, "rb") == nullptr);
    check("nom de fichier", webstore::fileName("https://a.test:443") == "https___a.test_443");
    printf("%d echec(s)\n", bad);
    return bad != 0;
}
