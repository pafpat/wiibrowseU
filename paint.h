// Calculs pour ce que SDL ne dessine pas seul : coins arrondis et degrades CSS.
// Aucune dependance a la console : teste sur PC par tests/lotb-test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace paint {

struct Rgba { uint8_t r, g, b, a; };
struct Stop { float at; Rgba color; };
// rayons horizontal et vertical de chaque coin : haut gauche, haut droit, bas droit, bas gauche
struct Radii { float tlx, tly, trx, try_, brx, bry, blx, bly; };
struct Span { float left, right; };

static bool round(const Radii &r) {
    return (r.tlx > 0 && r.tly > 0) || (r.trx > 0 && r.try_ > 0) || (r.brx > 0 && r.bry > 0) || (r.blx > 0 && r.bly > 0);
}

// Regle CSS : des rayons trop grands pour la boite sont tous reduits d'autant
static Radii fit(Radii r, float w, float h) {
    float k = 1;
    auto limit = [&](float sum, float side) { if (sum > side && sum > 0) k = std::min(k, side / sum); };
    limit(r.tlx + r.trx, w);
    limit(r.blx + r.brx, w);
    limit(r.tly + r.bly, h);
    limit(r.try_ + r.bry, h);
    for (float *v : {&r.tlx, &r.tly, &r.trx, &r.try_, &r.brx, &r.bry, &r.blx, &r.bly}) *v = std::max(0.0f, *v * k);
    return r;
}

// Retrait d'une ligne situee a "dy" du haut (ou du bas) d'un coin de rayons rx, ry
static float inset(float dy, float rx, float ry) {
    if (rx <= 0 || ry <= 0 || dy >= ry) return 0;
    const float k = 1 - dy / ry;
    return rx * (1 - std::sqrt(std::max(0.0f, 1 - k * k)));
}

// Debut et fin de la ligne "row" d'une boite w x h aux coins arrondis
static Span span(int row, float w, float h, const Radii &r) {
    const float y = row + 0.5f;
    Span s{0, w};
    if (y < r.tly) s.left = inset(y, r.tlx, r.tly);
    else if (h - y < r.bly) s.left = inset(h - y, r.blx, r.bly);
    if (y < r.try_) s.right = w - inset(y, r.trx, r.try_);
    else if (h - y < r.bry) s.right = w - inset(h - y, r.brx, r.bry);
    return s;
}

// Couleur d'un degrade a la position t ; le melange tient compte de la transparence
static Rgba colorAt(const std::vector<Stop> &stops, float t) {
    if (stops.empty()) return {0, 0, 0, 0};
    if (!(t > stops.front().at)) return stops.front().color;
    for (size_t i = 1; i < stops.size(); i++) {
        if (t > stops[i].at) continue;
        const Stop &a = stops[i - 1], &b = stops[i];
        const float k = b.at > a.at ? (t - a.at) / (b.at - a.at) : 1;
        const float alpha = a.color.a + (b.color.a - a.color.a) * k;
        auto mix = [&](uint8_t x, uint8_t y) -> uint8_t {
            if (alpha <= 0) return 0;
            const float v = (x * a.color.a * (1 - k) + y * b.color.a * k) / alpha;
            return (uint8_t) std::max(0.0f, std::min(255.0f, v + 0.5f));
        };
        return {mix(a.color.r, b.color.r), mix(a.color.g, b.color.g), mix(a.color.b, b.color.b), (uint8_t) (alpha + 0.5f)};
    }
    return stops.back().color;
}

enum Kind { LINEAR, RADIAL, CONIC };
// Coordonnees comptees depuis le coin haut gauche de la boite peinte.
// Lineaire : (x0, y0) -> (x1, y1). Radial : centre (x0, y0), rayons (x1, y1). Conique : centre (x0, y0), angle en degres x1.
struct Gradient { Kind kind; float x0, y0, x1, y1; std::vector<Stop> stops; };

// Taille de l'image qui represente une boite w x h : un degrade etant lisse, elle reste petite
static void size(const Gradient &g, int w, int h, int &tw, int &th) {
    tw = std::max(1, std::min(w, 384));
    th = std::max(1, std::min(h, 384));
    if (g.kind == LINEAR && std::fabs(g.x1 - g.x0) < 0.5f) { tw = 1; th = std::max(1, std::min(h, 720)); }
    else if (g.kind == LINEAR && std::fabs(g.y1 - g.y0) < 0.5f) { th = 1; tw = std::max(1, std::min(w, 1280)); }
}

// Remplit tw x th pixels (r, g, b, a) representant la boite w x h
static void fill(uint8_t *out, int tw, int th, int w, int h, const Gradient &g) {
    const float dx = g.x1 - g.x0, dy = g.y1 - g.y0, length = dx * dx + dy * dy;
    for (int j = 0; j < th; j++) {
        const float y = (j + 0.5f) * h / th;
        for (int i = 0; i < tw; i++) {
            const float x = (i + 0.5f) * w / tw;
            float t = 0;
            if (g.kind == LINEAR) t = length > 0 ? ((x - g.x0) * dx + (y - g.y0) * dy) / length : 1;
            else if (g.kind == RADIAL) {
                const float a = g.x1 > 0 ? (x - g.x0) / g.x1 : 1e6f, b = g.y1 > 0 ? (y - g.y0) / g.y1 : 1e6f;
                t = std::sqrt(a * a + b * b);
            } else { // 0 degre vers le haut, dans le sens des aiguilles
                t = (std::atan2(x - g.x0, g.y0 - y) * 180 / 3.14159265f - g.x1) / 360;
                t -= std::floor(t);
            }
            const Rgba c = colorAt(g.stops, t);
            *out++ = c.r;
            *out++ = c.g;
            *out++ = c.b;
            *out++ = c.a;
        }
    }
}
}
