// Test PC de reader.h
#include <cstdio>
#include "../reader.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "ECHEC", what);
    failed += !ok;
}

int main() {
    expect(reader::title("<html><head><title>  Mon\n  titre </title></head></html>") == "Mon titre", "titre");
    expect(reader::title("<title>").empty() && reader::title("<body>").empty(), "HTML sans titre ou casse");
    expect(reader::lower("<HEAD>") == "<head>", "minuscules");
    return failed ? 1 : 0;
}
