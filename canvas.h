// Canvas 2D : dessin logiciel dans une image RGBA (chemins, traits, degrades, images, texte).
// Aucune dependance a la console : teste sur PC par tests/canvas-test.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "paint.h"

namespace canvas {

struct Point { float x, y; };
struct Matrix {
    float a = 1, b = 0, c = 0, d = 1, e = 0, f = 0;
    Point apply(float x, float y) const { return {a * x + c * y + e, b * x + d * y + f}; }
    Matrix then(const Matrix &m) const { // m applique avant celle-ci
        return {a * m.a + c * m.b, b * m.a + d * m.b, a * m.c + c * m.d, b * m.c + d * m.d, a * m.e + c * m.f + e, b * m.e + d * m.f + f};
    }
    bool invert(Matrix &out) const {
        const float det = a * d - b * c;
        if (std::fabs(det) < 1e-9f) return false;
        out = {d / det, -b / det, -c / det, a / det, (c * f - d * e) / det, (b * e - a * f) / det};
        return true;
    }
    float scale() const { return std::sqrt(std::fabs(a * d - b * c)); }
};

// Couleur CSS : #rgb(a), #rrggbb(aa), rgb(), rgba(), hsl(), hsla() et les noms courants
static bool parseColor(std::string s, paint::Rgba &out) {
    for (char &ch : s) ch = tolower((unsigned char) ch);
    while (!s.empty() && isspace((unsigned char) s[0])) s.erase(0, 1);
    while (!s.empty() && isspace((unsigned char) s.back())) s.pop_back();
    if (s.empty()) return false;
    if (s[0] == '#') {
        auto hex = [](char ch) { return ch >= '0' && ch <= '9' ? ch - '0' : ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : -1; };
        int v[8];
        const size_t n = s.size() - 1;
        if (n != 3 && n != 4 && n != 6 && n != 8) return false;
        for (size_t i = 0; i < n; i++)
            if ((v[i] = hex(s[i + 1])) < 0) return false;
        if (n <= 4) out = {(uint8_t) (v[0] * 17), (uint8_t) (v[1] * 17), (uint8_t) (v[2] * 17), (uint8_t) (n == 4 ? v[3] * 17 : 255)};
        else out = {(uint8_t) (v[0] * 16 + v[1]), (uint8_t) (v[2] * 16 + v[3]), (uint8_t) (v[4] * 16 + v[5]), (uint8_t) (n == 8 ? v[6] * 16 + v[7] : 255)};
        return true;
    }
    if (s.compare(0, 3, "rgb") == 0 || s.compare(0, 3, "hsl") == 0) {
        const size_t open = s.find('(');
        if (open == std::string::npos) return false;
        float v[4] = {0, 0, 0, 1};
        bool percent[4] = {false, false, false, false};
        const char *p = s.c_str() + open + 1;
        int n = 0;
        for (; n < 4; n++) {
            while (*p == ' ' || *p == ',' || *p == '/') p++;
            char *end = nullptr;
            const float read = strtof(p, &end);
            if (end == p) break; // rien lu : la valeur par defaut reste (opacite 1)
            v[n] = read;
            p = end;
            if (*p == '%') { percent[n] = true; p++; }
            while (isalpha((unsigned char) *p)) p++; // "deg"
        }
        if (n < 3) return false;
        const float alpha = std::max(0.0f, std::min(1.0f, percent[3] ? v[3] / 100 : v[3]));
        float rgb[3];
        if (s[0] == 'r') {
            for (int i = 0; i < 3; i++) rgb[i] = percent[i] ? v[i] * 2.55f : v[i];
        } else {
            const float h = std::fmod(std::fmod(v[0], 360) + 360, 360) / 30, sat = v[1] / 100, light = v[2] / 100;
            const float chroma = sat * std::min(light, 1 - light);
            auto channel = [&](float shift) {
                const float k = std::fmod(shift + h, 12);
                return 255 * (light - chroma * std::max(-1.0f, std::min({k - 3, 9 - k, 1.0f})));
            };
            rgb[0] = channel(0);
            rgb[1] = channel(8);
            rgb[2] = channel(4);
        }
        auto byte = [](float x) { return (uint8_t) std::max(0.0f, std::min(255.0f, x + 0.5f)); };
        out = {byte(rgb[0]), byte(rgb[1]), byte(rgb[2]), byte(alpha * 255)};
        return true;
    }
    static const struct { const char *name; uint32_t rgb; } names[] = {
        {"black", 0x000000}, {"white", 0xffffff}, {"red", 0xff0000}, {"green", 0x008000}, {"blue", 0x0000ff}, {"yellow", 0xffff00},
        {"cyan", 0x00ffff}, {"aqua", 0x00ffff}, {"magenta", 0xff00ff}, {"fuchsia", 0xff00ff}, {"gray", 0x808080}, {"grey", 0x808080},
        {"silver", 0xc0c0c0}, {"maroon", 0x800000}, {"olive", 0x808000}, {"lime", 0x00ff00}, {"teal", 0x008080}, {"navy", 0x000080},
        {"purple", 0x800080}, {"orange", 0xffa500}, {"pink", 0xffc0cb}, {"brown", 0xa52a2a}, {"gold", 0xffd700}, {"lightgray", 0xd3d3d3},
        {"lightgrey", 0xd3d3d3}, {"darkgray", 0xa9a9a9}, {"darkgrey", 0xa9a9a9}, {"lightblue", 0xadd8e6}, {"darkblue", 0x00008b},
        {"darkgreen", 0x006400}, {"darkred", 0x8b0000}, {"violet", 0xee82ee}, {"indigo", 0x4b0082}, {"crimson", 0xdc143c},
        {"skyblue", 0x87ceeb}, {"tomato", 0xff6347}, {"coral", 0xff7f50}, {"salmon", 0xfa8072}, {"khaki", 0xf0e68c}, {"beige", 0xf5f5dc}};
    if (s == "transparent") { out = {0, 0, 0, 0}; return true; }
    for (const auto &n : names)
        if (s == n.name) { out = {(uint8_t) (n.rgb >> 16), (uint8_t) (n.rgb >> 8), (uint8_t) n.rgb, 255}; return true; }
    return false;
}

struct Style {
    int kind = 0; // 0 uni, 1 degrade lineaire, 2 radial, 3 conique
    paint::Rgba color{0, 0, 0, 255};
    float g[6] = {0, 0, 0, 0, 0, 0}; // lineaire : x0 y0 x1 y1 ; radial : x0 y0 r0 x1 y1 r1 ; conique : angle x y
    std::vector<paint::Stop> stops;
};

struct State {
    Matrix m;
    Style fill, stroke;
    float lineWidth = 1, alpha = 1;
    int composite = 0; // 0 source-over, 1 destination-out, 2 lighter
    int cap = 0;       // 0 butt, 1 round, 2 square
    int align = 0;     // 0 gauche, 1 centre, 2 droite
    int baseline = 0;  // 0 alphabetique, 1 haut, 2 milieu, 3 bas
    float fontSize = 10;
    bool bold = false, italic = false;
    std::shared_ptr<std::vector<uint8_t>> clip; // null : tout
};

// Une image a recopier (RGBA) ou un masque de texte (un octet par point)
struct Image { int w = 0, h = 0; const uint8_t *rgba = nullptr; };
struct Mask { int w = 0, h = 0, ascent = 0; std::vector<uint8_t> alpha; };

class Canvas {
    struct Path { std::vector<Point> points; bool closed = false; };
    std::vector<Path> path;
    std::vector<State> saved;

    void blend(int x, int y, paint::Rgba c, float cover) {
        if (state.clip) cover *= (*state.clip)[(size_t) y * w + x] / 255.0f;
        const float sa = c.a / 255.0f * cover;
        if (sa <= 0) return;
        uint8_t *p = &pixels[((size_t) y * w + x) * 4];
        const float da = p[3] / 255.0f;
        if (state.composite == 1) { p[3] = (uint8_t) (da * (1 - std::min(1.0f, sa)) * 255 + 0.5f); return; }
        if (state.composite == 0 && sa >= 0.999f) { p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255; return; }
        const float keep = state.composite == 2 ? da : da * (1 - sa), out = std::min(1.0f, sa + keep);
        const uint8_t src[3] = {c.r, c.g, c.b};
        for (int i = 0; i < 3; i++) p[i] = (uint8_t) std::min(255.0f, (src[i] * sa + p[i] * keep) / out + 0.5f);
        p[3] = (uint8_t) (out * 255 + 0.5f);
    }
    // couleur d'un style au point (x, y) de l'image ; "back" ramene dans les coordonnees du dessin
    static paint::Rgba colorOf(const Style &s, const Matrix &back, float x, float y) {
        if (!s.kind) return s.color;
        const Point u = back.apply(x, y);
        float t = 0;
        if (s.kind == 1) {
            const float dx = s.g[2] - s.g[0], dy = s.g[3] - s.g[1], length = dx * dx + dy * dy;
            t = length > 0 ? ((u.x - s.g[0]) * dx + (u.y - s.g[1]) * dy) / length : 1;
        } else if (s.kind == 2) {
            const float dx = u.x - s.g[3], dy = u.y - s.g[4], span = s.g[5] - s.g[2];
            t = std::fabs(span) > 1e-6f ? (std::sqrt(dx * dx + dy * dy) - s.g[2]) / span : 1;
        } else {
            t = (std::atan2(u.y - s.g[2], u.x - s.g[1]) - s.g[0]) / 6.2831853f;
            t -= std::floor(t);
        }
        return paint::colorAt(s.stops, t);
    }
    struct Edge { float x, y0, y1, slope; int dir; };
    // Remplit des polygones (bords adoucis) ; "each" recoit chaque point touche et la part couverte
    void scan(const std::vector<std::vector<Point>> &polys, bool evenOdd, const std::function<void(int, int, float)> &each) const {
        std::vector<Edge> edges;
        float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f;
        for (const auto &poly : polys) {
            for (size_t i = 0; poly.size() > 2 && i < poly.size(); i++) {
                const Point a = poly[i], b = poly[(i + 1) % poly.size()];
                if (!(std::fabs(a.x) < 1e6f && std::fabs(a.y) < 1e6f && std::fabs(b.x) < 1e6f && std::fabs(b.y) < 1e6f)) continue;
                minX = std::min(minX, a.x); maxX = std::max(maxX, a.x);
                minY = std::min(minY, a.y); maxY = std::max(maxY, a.y);
                if (a.y == b.y) continue;
                const bool down = a.y < b.y;
                const Point top = down ? a : b, bottom = down ? b : a;
                edges.push_back({top.x, top.y, bottom.y, (bottom.x - top.x) / (bottom.y - top.y), down ? 1 : -1});
            }
        }
        if (edges.empty()) return;
        std::sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) { return a.y0 < b.y0; });
        const int left = std::max(0, (int) std::floor(minX)), right = std::min(w, (int) std::ceil(maxX)),
                  top = std::max(0, (int) std::floor(minY)), bottom = std::min(h, (int) std::ceil(maxY));
        if (right <= left || bottom <= top) return;
        std::vector<float> cover(right - left + 1);
        std::vector<const Edge *> active;
        std::vector<std::pair<float, int>> cross;
        size_t next = 0;
        for (int y = top; y < bottom; y++) {
            while (next < edges.size() && edges[next].y0 < y + 1) active.push_back(&edges[next++]);
            active.erase(std::remove_if(active.begin(), active.end(), [y](const Edge *e) { return e->y1 <= y; }), active.end());
            if (active.empty()) continue;
            std::fill(cover.begin(), cover.end(), 0.0f);
            for (int sub = 0; sub < 4; sub++) {
                const float sy = y + (sub + 0.5f) / 4;
                cross.clear();
                for (const Edge *e : active)
                    if (sy >= e->y0 && sy < e->y1) cross.push_back({e->x + (sy - e->y0) * e->slope, e->dir});
                std::sort(cross.begin(), cross.end());
                int winding = 0;
                for (size_t i = 0; i + 1 < cross.size(); i++) {
                    winding += cross[i].second;
                    if (!(evenOdd ? winding & 1 : winding != 0)) continue;
                    const float a = std::max((float) left, cross[i].first), b = std::min((float) right, cross[i + 1].first);
                    if (b <= a) continue;
                    int x = (int) a;
                    if ((int) b == x) { cover[x - left] += (b - a) / 4; continue; }
                    cover[x - left] += (x + 1 - a) / 4;
                    for (x++; x < (int) b; x++) cover[x - left] += 0.25f;
                    if (x < right) cover[x - left] += (b - x) / 4;
                }
            }
            for (int x = left; x < right; x++)
                if (cover[x - left] > 0.004f) each(x, y, std::min(1.0f, cover[x - left]));
        }
    }
    void paintPolygons(const std::vector<std::vector<Point>> &polys, bool evenOdd, const Style &style) {
        Matrix back;
        if (!state.m.invert(back)) return;
        scan(polys, evenOdd, [&](int x, int y, float cover) {
            paint::Rgba c = colorOf(style, back, x + 0.5f, y + 0.5f);
            c.a = (uint8_t) (c.a * state.alpha + 0.5f);
            blend(x, y, c, cover);
        });
        dirty = true;
    }
    std::vector<std::vector<Point>> polygons() const {
        std::vector<std::vector<Point>> out;
        for (const Path &p : path) out.push_back(p.points);
        return out;
    }
    std::vector<Point> quad(float x, float y, float rw, float rh) const {
        return {state.m.apply(x, y), state.m.apply(x + rw, y), state.m.apply(x + rw, y + rh), state.m.apply(x, y + rh)};
    }
    // tous les polygones d'un trait tournent dans le meme sens : leurs recouvrements ne comptent qu'une fois
    static void add(std::vector<std::vector<Point>> &out, std::vector<Point> poly) {
        float area = 0;
        for (size_t i = 0; i < poly.size(); i++) {
            const Point a = poly[i], b = poly[(i + 1) % poly.size()];
            area += a.x * b.y - b.x * a.y;
        }
        if (area < 0) std::reverse(poly.begin(), poly.end());
        out.push_back(poly);
    }
    void outline(const std::vector<Path> &lines) {
        const float half = std::max(0.35f, state.lineWidth * state.m.scale() / 2);
        std::vector<std::vector<Point>> out;
        auto disc = [&](Point c) {
            std::vector<Point> poly;
            const int n = std::max(8, std::min(32, (int) (half * 3)));
            for (int i = 0; i < n; i++) poly.push_back({c.x + half * std::cos(i * 6.2831853f / n), c.y + half * std::sin(i * 6.2831853f / n)});
            add(out, poly);
        };
        size_t total = 0;
        for (const Path &p : lines) {
            std::vector<Point> points = p.points;
            if (p.closed && points.size() > 1) points.push_back(points[0]);
            for (size_t i = 1; i < points.size() && total < 20000; i++, total++) {
                Point a = points[i - 1], b = points[i];
                const float dx = b.x - a.x, dy = b.y - a.y, length = std::sqrt(dx * dx + dy * dy);
                if (length < 1e-4f) continue;
                if (state.cap == 2 && !p.closed) { // bout carre : le trait depasse
                    if (i == 1) a = {a.x - dx / length * half, a.y - dy / length * half};
                    if (i == points.size() - 1) b = {b.x + dx / length * half, b.y + dy / length * half};
                }
                const float nx = -dy / length * half, ny = dx / length * half;
                add(out, {{a.x + nx, a.y + ny}, {b.x + nx, b.y + ny}, {b.x - nx, b.y - ny}, {a.x - nx, a.y - ny}});
                if (half > 1 && i + 1 < points.size()) disc(points[i]); // jointure arrondie
            }
            if (points.size() > 1 && half > 1) {
                if (p.closed) disc(points[0]);
                else if (state.cap == 1) { disc(points.front()); disc(points.back()); }
            }
        }
        paintPolygons(out, false, state.stroke);
    }
    void point(float x, float y, bool move) { // deja en coordonnees de l'image
        if (path.empty() || move) path.push_back(Path());
        if (path.back().points.size() < 20000) path.back().points.push_back({x, y});
    }

public:
    int w, h;
    std::vector<uint8_t> pixels; // RGBA, non premultiplie
    State state;
    bool dirty = true;
    Point last{0, 0}; // dernier point du chemin, en coordonnees du dessin

    Canvas(int width, int height) { resize(width, height); }
    void resize(int width, int height) { // comme dans un navigateur : tout est remis a zero
        w = std::max(1, std::min(width, 1280));
        h = std::max(1, std::min(height, 1280));
        pixels.assign((size_t) w * h * 4, 0);
        state = State();
        saved.clear();
        path.clear();
        dirty = true;
    }
    void save() { if (saved.size() < 64) saved.push_back(state); }
    void restore() {
        if (saved.empty()) return;
        state = saved.back();
        saved.pop_back();
    }
    void beginPath() { path.clear(); }
    void moveTo(float x, float y) {
        const Point p = state.m.apply(x, y);
        point(p.x, p.y, true);
        last = {x, y};
    }
    void lineTo(float x, float y) {
        const Point p = state.m.apply(x, y);
        point(p.x, p.y, false);
        last = {x, y};
    }
    void closePath() {
        if (path.empty() || path.back().points.empty()) return;
        path.back().closed = true;
        const Point start = path.back().points[0];
        path.push_back(Path());
        path.back().points.push_back(start);
    }
    void rect(float x, float y, float rw, float rh) {
        moveTo(x, y);
        lineTo(x + rw, y);
        lineTo(x + rw, y + rh);
        lineTo(x, y + rh);
        closePath();
    }
    void bezier(float x1, float y1, float x2, float y2, float x, float y) {
        if (path.empty()) moveTo(x1, y1);
        const Point a = last;
        for (int i = 1; i <= 24; i++) {
            const float t = i / 24.0f, u = 1 - t;
            const Point p = state.m.apply(u * u * u * a.x + 3 * u * u * t * x1 + 3 * u * t * t * x2 + t * t * t * x,
                                          u * u * u * a.y + 3 * u * u * t * y1 + 3 * u * t * t * y2 + t * t * t * y);
            point(p.x, p.y, false);
        }
        last = {x, y};
    }
    void quadratic(float x1, float y1, float x, float y) {
        if (path.empty()) moveTo(x1, y1);
        const Point a = last;
        bezier(a.x + (x1 - a.x) * 2 / 3, a.y + (y1 - a.y) * 2 / 3, x + (x1 - x) * 2 / 3, y + (y1 - y) * 2 / 3, x, y);
    }
    void ellipse(float cx, float cy, float rx, float ry, float turn, float from, float to, bool reverse) {
        const float full = 6.2831853f;
        float sweep = to - from;
        if (!reverse) {
            if (sweep >= full) sweep = full;
            else if ((sweep = std::fmod(sweep, full)) < 0) sweep += full;
        } else {
            if (sweep <= -full) sweep = -full;
            else if ((sweep = std::fmod(sweep, full)) > 0) sweep -= full;
        }
        if (!(std::fabs(sweep) <= full + 0.01f)) return;
        const float size = std::max(std::fabs(rx), std::fabs(ry)) * state.m.scale();
        const int n = std::max(6, std::min(240, (int) (std::fabs(sweep) * std::sqrt(size) * 2)));
        for (int i = 0; i <= n; i++) {
            const float a = from + sweep * i / n, x = rx * std::cos(a), y = ry * std::sin(a);
            lineTo(cx + x * std::cos(turn) - y * std::sin(turn), cy + x * std::sin(turn) + y * std::cos(turn));
        }
    }
    void arc(float cx, float cy, float r, float from, float to, bool reverse) { ellipse(cx, cy, r, r, 0, from, to, reverse); }
    // arc de rayon r raccordant le segment courant a celui qui va vers (x2, y2)
    void arcTo(float x1, float y1, float x2, float y2, float r) {
        if (path.empty()) { moveTo(x1, y1); return; }
        const float ax = last.x - x1, ay = last.y - y1, bx = x2 - x1, by = y2 - y1;
        const float la = std::sqrt(ax * ax + ay * ay), lb = std::sqrt(bx * bx + by * by), cross = ax * by - ay * bx;
        if (r <= 0 || la < 1e-4f || lb < 1e-4f || std::fabs(cross) < 1e-4f) { lineTo(x1, y1); return; }
        const float angle = std::acos(std::max(-1.0f, std::min(1.0f, (ax * bx + ay * by) / (la * lb)))), cut = r / std::tan(angle / 2);
        const float sx = x1 + ax / la * cut, sy = y1 + ay / la * cut, ex = x1 + bx / lb * cut, ey = y1 + by / lb * cut;
        const float mx = ax / la + bx / lb, my = ay / la + by / lb, lm = std::sqrt(mx * mx + my * my), far = r / std::sin(angle / 2);
        const float cx = x1 + mx / lm * far, cy = y1 + my / lm * far;
        lineTo(sx, sy);
        ellipse(cx, cy, r, r, 0, std::atan2(sy - cy, sx - cx), std::atan2(ey - cy, ex - cx), cross > 0);
    }
    void roundRect(float x, float y, float rw, float rh, float r) {
        r = std::max(0.0f, std::min(r, std::min(std::fabs(rw), std::fabs(rh)) / 2));
        moveTo(x + r, y);
        arcTo(x + rw, y, x + rw, y + rh, r);
        arcTo(x + rw, y + rh, x, y + rh, r);
        arcTo(x, y + rh, x, y, r);
        arcTo(x, y, x + rw, y, r);
        closePath();
    }
    void fill(bool evenOdd) { paintPolygons(polygons(), evenOdd, state.fill); }
    void stroke() { outline(path); }
    void fillRect(float x, float y, float rw, float rh) {
        const Matrix &m = state.m;
        // cas courant (fond d'un jeu) : rectangle droit aux bords entiers, couleur unie
        if (!m.b && !m.c && m.a > 0 && m.d > 0 && !state.fill.kind && !state.clip && !state.composite && state.alpha >= 1 && state.fill.color.a == 255) {
            const Point a = m.apply(x, y), b = m.apply(x + rw, y + rh);
            const float l = std::min(a.x, b.x), t = std::min(a.y, b.y), r = std::max(a.x, b.x), d = std::max(a.y, b.y);
            if (std::fabs(l - std::round(l)) < 0.01f && std::fabs(t - std::round(t)) < 0.01f && std::fabs(r - std::round(r)) < 0.01f &&
                std::fabs(d - std::round(d)) < 0.01f) {
                const int x0 = std::max(0, (int) std::round(l)), y0 = std::max(0, (int) std::round(t)),
                          x1 = std::min(w, (int) std::round(r)), y1 = std::min(h, (int) std::round(d));
                const paint::Rgba c = state.fill.color;
                for (int j = y0; j < y1 && x1 > x0; j++) {
                    uint8_t *p = &pixels[((size_t) j * w + x0) * 4];
                    for (int i = x0; i < x1; i++, p += 4) { p[0] = c.r; p[1] = c.g; p[2] = c.b; p[3] = 255; }
                }
                dirty = true;
                return;
            }
        }
        paintPolygons({quad(x, y, rw, rh)}, false, state.fill);
    }
    void clearRect(float x, float y, float rw, float rh) {
        scan({quad(x, y, rw, rh)}, false, [&](int i, int j, float cover) {
            if (state.clip && !(*state.clip)[(size_t) j * w + i]) return;
            uint8_t *p = &pixels[((size_t) j * w + i) * 4];
            p[3] = (uint8_t) (p[3] * (1 - cover) + 0.5f);
            if (!p[3]) p[0] = p[1] = p[2] = 0;
        });
        dirty = true;
    }
    void strokeRect(float x, float y, float rw, float rh) {
        Path p;
        p.points = quad(x, y, rw, rh);
        p.closed = true;
        outline({p});
    }
    void clip(bool evenOdd) {
        auto mask = std::make_shared<std::vector<uint8_t>>((size_t) w * h, 0);
        scan(polygons(), evenOdd, [&](int x, int y, float cover) {
            const size_t at = (size_t) y * w + x;
            (*mask)[at] = (uint8_t) (cover * (state.clip ? (*state.clip)[at] : 255) + 0.5f);
        });
        state.clip = mask;
    }
    // recopie la partie (sx, sy, sw, sh) d'une source dans le rectangle (dx, dy, dw, dh)
    void place(float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh,
               const std::function<paint::Rgba(float, float)> &sample) {
        Matrix back;
        if (!state.m.invert(back) || !dw || !dh) return;
        scan({quad(dx, dy, dw, dh)}, false, [&](int x, int y, float cover) {
            const Point u = back.apply(x + 0.5f, y + 0.5f);
            paint::Rgba c = sample(sx + (u.x - dx) / dw * sw, sy + (u.y - dy) / dh * sh);
            c.a = (uint8_t) (c.a * state.alpha + 0.5f);
            blend(x, y, c, cover);
        });
        dirty = true;
    }
    void drawImage(const Image &image, float sx, float sy, float sw, float sh, float dx, float dy, float dw, float dh) {
        if (!image.rgba || image.w <= 0 || image.h <= 0) return;
        const float scale = state.m.scale();
        const bool smooth = std::fabs(std::fabs(dw * scale) - std::fabs(sw)) > 0.5f || std::fabs(std::fabs(dh * scale) - std::fabs(sh)) > 0.5f;
        // le lissage ne deborde pas de la partie demandee (planches de sprites)
        const int i0 = std::max(0, (int) std::floor(std::min(sx, sx + sw))), i1 = std::min(image.w, (int) std::ceil(std::max(sx, sx + sw))) - 1,
                  j0 = std::max(0, (int) std::floor(std::min(sy, sy + sh))), j1 = std::min(image.h, (int) std::ceil(std::max(sy, sy + sh))) - 1;
        if (i1 < i0 || j1 < j0) return;
        place(sx, sy, sw, sh, dx, dy, dw, dh, [&](float x, float y) -> paint::Rgba {
            auto at = [&](int i, int j) {
                const uint8_t *p = image.rgba + ((size_t) std::max(j0, std::min(j1, j)) * image.w + std::max(i0, std::min(i1, i))) * 4;
                return paint::Rgba{p[0], p[1], p[2], p[3]};
            };
            if (!smooth) return at((int) std::floor(x), (int) std::floor(y));
            const int i = (int) std::floor(x - 0.5f), j = (int) std::floor(y - 0.5f);
            const float fx = x - 0.5f - i, fy = y - 0.5f - j;
            const paint::Rgba c[4] = {at(i, j), at(i + 1, j), at(i, j + 1), at(i + 1, j + 1)};
            const float part[4] = {(1 - fx) * (1 - fy), fx * (1 - fy), (1 - fx) * fy, fx * fy};
            float a = 0, r = 0, g = 0, b = 0;
            for (int k = 0; k < 4; k++) {
                const float v = part[k] * c[k].a;
                a += v; r += v * c[k].r; g += v * c[k].g; b += v * c[k].b;
            }
            if (a <= 0) return {0, 0, 0, 0};
            return {(uint8_t) (r / a + 0.5f), (uint8_t) (g / a + 0.5f), (uint8_t) (b / a + 0.5f), (uint8_t) (a + 0.5f)};
        });
    }
    // texte deja rendu en masque ; (x, y) comme dans fillText, "limit" : largeur maximale (0 : aucune)
    void text(const Mask &mask, float x, float y, const Style &style, float limit) {
        if (mask.w <= 0 || mask.h <= 0 || mask.alpha.size() < (size_t) mask.w * mask.h) return;
        const float dw = limit > 0 && limit < mask.w ? limit : mask.w;
        const float left = x - (state.align == 1 ? dw / 2 : state.align == 2 ? dw : 0);
        const float top = y - (state.baseline == 1 ? 0 : state.baseline == 2 ? mask.h / 2.0f : state.baseline == 3 ? mask.h : mask.ascent);
        Matrix back;
        if (!state.m.invert(back)) return;
        scan({quad(left, top, dw, mask.h)}, false, [&](int px, int py, float cover) {
            const Point u = back.apply(px + 0.5f, py + 0.5f);
            const int i = (int) std::floor((u.x - left) / dw * mask.w), j = (int) std::floor(u.y - top);
            if (i < 0 || j < 0 || i >= mask.w || j >= mask.h) return;
            paint::Rgba c = colorOf(style, back, px + 0.5f, py + 0.5f);
            c.a = (uint8_t) (c.a * state.alpha * mask.alpha[(size_t) j * mask.w + i] / 255 + 0.5f);
            blend(px, py, c, cover);
        });
        dirty = true;
    }
    void getPixels(int x, int y, int rw, int rh, uint8_t *out) const {
        for (int j = 0; j < rh; j++)
            for (int i = 0; i < rw; i++, out += 4) {
                const int px = x + i, py = y + j;
                if (px >= 0 && py >= 0 && px < w && py < h) memcpy(out, &pixels[((size_t) py * w + px) * 4], 4);
                else memset(out, 0, 4);
            }
    }
    void putPixels(const uint8_t *data, int rw, int rh, int x, int y) {
        for (int j = 0; j < rh; j++) {
            const int py = y + j;
            if (py < 0 || py >= h) continue;
            const int from = std::max(0, -x), to = std::min(rw, w - x);
            if (to > from) memcpy(&pixels[((size_t) py * w + x + from) * 4], data + ((size_t) j * rw + from) * 4, (size_t) (to - from) * 4);
        }
        dirty = true;
    }
};

// Une police CSS ("italic bold 16px Arial") : taille en pixels, gras, italique
static void parseFont(const std::string &font, float &size, bool &bold, bool &italic) {
    std::string s = font;
    for (char &c : s) c = tolower((unsigned char) c);
    bold = s.find("bold") != std::string::npos || s.find("700 ") != std::string::npos || s.find("800 ") != std::string::npos ||
           s.find("900 ") != std::string::npos || s.find("600 ") != std::string::npos;
    italic = s.find("italic") != std::string::npos || s.find("oblique") != std::string::npos;
    for (const char *unit : {"px", "pt", "rem", "em"}) {
        const size_t at = s.find(unit);
        if (at == std::string::npos) continue;
        size_t from = at;
        while (from && (isdigit((unsigned char) s[from - 1]) || s[from - 1] == '.')) from--;
        if (from == at) continue;
        const float v = (float) atof(s.c_str() + from);
        size = std::max(1.0f, std::min(300.0f, unit[0] == 'p' && unit[1] == 't' ? v * 4 / 3 : unit[1] == 'x' ? v : v * 16));
        return;
    }
}
}
