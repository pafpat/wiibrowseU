// Test PC de canvas.h :
//   g++ -std=c++17 -O1 -Wall -o /tmp/canvas-test tests/canvas-test.cpp && /tmp/canvas-test
#include <cstdio>
#include "../canvas.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static paint::Rgba at(const canvas::Canvas &c, int x, int y) {
    const uint8_t *p = &c.pixels[((size_t) y * c.w + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}
static bool is(paint::Rgba c, int r, int g, int b, int a) {
    return std::abs(c.r - r) <= 3 && std::abs(c.g - g) <= 3 && std::abs(c.b - b) <= 3 && std::abs(c.a - a) <= 3;
}
static void color(canvas::Style &s, const char *css) { s.kind = 0; canvas::parseColor(css, s.color); }

int main() {
    paint::Rgba v;
    expect(canvas::parseColor("#f00", v) && is(v, 255, 0, 0, 255) && canvas::parseColor("#00ff0080", v) && is(v, 0, 255, 0, 128), "couleurs #");
    expect(canvas::parseColor("rgb(9,8,7)", v) && is(v, 9, 8, 7, 255) && canvas::parseColor("rgba(1, 2, 3, .5)", v) && is(v, 1, 2, 3, 128) && canvas::parseColor("hsl(120, 100%, 50%)", v) && is(v, 0, 255, 0, 255), "rgba et hsl");
    expect(canvas::parseColor(" Orange ", v) && is(v, 255, 165, 0, 255) && !canvas::parseColor("url(x)", v), "noms");

    canvas::Canvas c(100, 80);
    expect(is(at(c, 5, 5), 0, 0, 0, 0), "vide au depart");
    color(c.state.fill, "red");
    c.fillRect(10, 10, 20, 20);
    expect(is(at(c, 15, 15), 255, 0, 0, 255) && is(at(c, 31, 15), 0, 0, 0, 0), "fillRect");
    c.clearRect(12, 12, 4, 4);
    expect(at(c, 13, 13).a == 0 && at(c, 20, 20).a == 255, "clearRect");
    color(c.state.fill, "blue");
    c.beginPath();
    c.arc(60, 40, 20, 0, 6.2831853f, false);
    c.fill(false);
    expect(is(at(c, 60, 40), 0, 0, 255, 255) && at(c, 45, 25).a < 40 && at(c, 40, 40).a > 200 && at(c, 75, 55).a == 0, "disque");
    c.resize(100, 80);
    c.beginPath();
    c.moveTo(10, 40);
    c.lineTo(90, 40);
    c.state.lineWidth = 6;
    c.stroke();
    expect(at(c, 50, 40).a == 255 && at(c, 50, 38).a == 255 && at(c, 50, 30).a == 0 && at(c, 5, 40).a == 0, "trait epais");
    c.resize(100, 80);
    c.state.alpha = 0.5f;
    c.beginPath();
    c.moveTo(10, 10); c.lineTo(60, 10); c.lineTo(60, 60);
    c.state.lineWidth = 10;
    c.stroke();
    expect(is(at(c, 60, 10), 0, 0, 0, 128), "jointure : pas de double epaisseur");
    c.resize(100, 80);
    c.state.m = c.state.m.then({1, 0, 0, 1, 50, 40});
    c.state.m = c.state.m.then({0, 1, -1, 0, 0, 0}); // quart de tour
    color(c.state.fill, "#0f0");
    c.fillRect(0, 0, 20, 10);
    expect(at(c, 45, 50).a == 255 && at(c, 60, 45).a == 0, "translation et rotation");
    c.resize(100, 80);
    c.state.fill.kind = 1;
    c.state.fill.g[0] = 0; c.state.fill.g[2] = 100;
    c.state.fill.stops = {{0, {255, 0, 0, 255}}, {1, {0, 0, 255, 255}}};
    c.fillRect(0, 0, 100, 80);
    expect(at(c, 2, 5).r > 240 && at(c, 97, 5).b > 240 && at(c, 50, 70).r > 100 && at(c, 50, 70).b > 100, "degrade lineaire");
    c.resize(100, 80);
    c.save();
    c.beginPath();
    c.rect(0, 0, 10, 10);
    c.clip(false);
    color(c.state.fill, "red");
    c.fillRect(0, 0, 100, 80);
    expect(at(c, 5, 5).a == 255 && at(c, 50, 50).a == 0, "decoupe");
    c.restore();
    c.fillRect(40, 40, 5, 5);
    expect(at(c, 42, 42).a == 255, "restore enleve la decoupe");
    c.resize(100, 80);
    const uint8_t img[] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
    c.drawImage({2, 2, img}, 0, 0, 2, 2, 10, 10, 2, 2);
    expect(is(at(c, 10, 10), 255, 0, 0, 255) && is(at(c, 11, 11), 255, 255, 255, 255), "drawImage a l'echelle 1");
    c.drawImage({2, 2, img}, 1, 0, 1, 1, 30, 30, 10, 10);
    expect(is(at(c, 35, 35), 0, 255, 0, 255), "drawImage d'une partie, agrandie");
    uint8_t out[16];
    c.getPixels(10, 10, 2, 2, out);
    expect(memcmp(out, img, 16) == 0, "getImageData");
    c.putPixels(img, 2, 2, 99, 79);
    expect(is(at(c, 99, 79), 255, 0, 0, 255), "putImageData au bord");
    canvas::Mask mask;
    mask.w = 4; mask.h = 4; mask.ascent = 3; mask.alpha.assign(16, 255);
    c.resize(100, 80);
    color(c.state.fill, "black");
    c.state.align = 1;
    c.text(mask, 50, 40, c.state.fill, 0);
    expect(at(c, 49, 39).a == 255 && at(c, 53, 39).a == 0 && at(c, 49, 42).a == 0, "texte centre sur la ligne de base");
    float size = 10; bool bold, italic;
    canvas::parseFont("italic bold 24px Arial", size, bold, italic);
    expect(size == 24 && bold && italic, "police");
    c.resize(100, 80);
    c.beginPath();
    c.roundRect(10, 10, 60, 40, 12);
    color(c.state.fill, "red");
    c.fill(false);
    expect(at(c, 40, 30).a == 255 && at(c, 10, 10).a < 40 && at(c, 68, 12).a < 200 && at(c, 40, 11).a == 255, "rectangle arrondi");
    // valeurs absurdes : rien ne doit planter
    c.beginPath(); c.moveTo(1e30f, 0); c.lineTo(NAN, 5); c.arc(0, 0, INFINITY, 0, NAN, false); c.fill(false); c.stroke();
    c.fillRect(-1e9f, -1e9f, 2e9f, 2e9f);
    expect(true, "valeurs absurdes");
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
