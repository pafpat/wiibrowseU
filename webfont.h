// Polices des sites (@font-face, que litehtml ignore), images "data:" et taille des SVG.
// Aucune dependance a la console : teste sur PC par tests/lotb-test.cpp.
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace webfont {

struct Face {
    std::string family;             // en minuscules, sans guillemets
    std::vector<std::string> urls;  // adresses a essayer, dans l'ordre
    int low = 400, high = 400;      // graisses couvertes
    bool italic = false;
};
typedef std::function<std::string(const std::string &base, const std::string &url)> Resolver;

static std::string lower(std::string s) {
    for (char &c : s) c = tolower((unsigned char) c);
    return s;
}
static std::string trim(const std::string &s) {
    size_t a = 0, b = s.size();
    while (a < b && isspace((unsigned char) s[a])) a++;
    while (b > a && isspace((unsigned char) s[b - 1])) b--;
    return s.substr(a, b - a);
}
static std::string unquote(const std::string &raw) {
    std::string s = trim(raw);
    if (s.size() >= 2 && (s[0] == '"' || s[0] == '\'') && s.back() == s[0]) s = s.substr(1, s.size() - 2);
    return s;
}
// Coupe en "by", sauf entre guillemets ou parentheses
static std::vector<std::string> split(const std::string &s, char by) {
    std::vector<std::string> out(1);
    char quote = 0;
    int depth = 0;
    for (char c : s) {
        if (quote) { if (c == quote) quote = 0; }
        else if (c == '"' || c == '\'') quote = c;
        else if (c == '(') depth++;
        else if (c == ')') depth--;
        else if (c == by && depth <= 0) { out.push_back(""); continue; }
        out.back() += c;
    }
    return out;
}

// 'Open Sans', "Roboto", serif -> open sans, roboto, serif
static std::vector<std::string> families(const std::string &list) {
    std::vector<std::string> out;
    for (const std::string &part : split(list, ',')) {
        const std::string name = lower(unquote(part));
        if (!name.empty()) out.push_back(name);
    }
    return out;
}

// unicode-range : la police sert-elle aux lettres latines ? (les sites la decoupent par alphabet)
static bool latin(const std::string &ranges) {
    if (trim(ranges).empty()) return true;
    for (const std::string &part : split(ranges, ',')) {
        std::string r = lower(trim(part));
        if (r.compare(0, 2, "u+") != 0) continue;
        r = r.substr(2);
        const size_t dash = r.find('-');
        std::string from = r.substr(0, dash), to = dash == std::string::npos ? from : r.substr(dash + 1);
        for (char &c : from) if (c == '?') c = '0';
        for (char &c : to) if (c == '?') c = 'f';
        if (strtol(from.c_str(), nullptr, 16) <= 'a' && strtol(to.c_str(), nullptr, 16) >= 'a') return true;
    }
    return false;
}

static int weightOf(const std::string &v, int otherwise) {
    const std::string s = lower(trim(v));
    if (s == "normal") return 400;
    if (s == "bold") return 700;
    const int n = atoi(s.c_str());
    return n >= 1 && n <= 1000 ? n : otherwise;
}

// Les adresses d'un "src:" que FreeType sait lire (ttf, otf, woff, woff2)
static std::vector<std::string> sources(const std::string &src, const std::string &base, const Resolver &resolve) {
    std::vector<std::string> out;
    for (const std::string &item : split(src, ',')) {
        const std::string low = lower(item);
        const size_t a = low.find("url(");
        if (a == std::string::npos) continue;
        size_t b = a + 4;
        char quote = 0;
        for (; b < item.size(); b++) {
            if (quote) { if (item[b] == quote) quote = 0; }
            else if (item[b] == '"' || item[b] == '\'') quote = item[b];
            else if (item[b] == ')') break;
        }
        const std::string url = unquote(item.substr(a + 4, b - a - 4));
        if (url.empty()) continue;
        const size_t f = low.find("format(", b);
        if (f != std::string::npos) {
            const std::string format = lower(unquote(item.substr(f + 7, low.find(')', f) - f - 7)));
            if (format.compare(0, 5, "embed") == 0 || format == "svg") continue;
        }
        if (url.compare(0, 5, "data:") == 0) { out.push_back(url); continue; }
        const std::string path = lower(url.substr(0, url.find_first_of("?#")));
        if (path.size() > 4 && (path.compare(path.size() - 4, 4, ".eot") == 0 || path.compare(path.size() - 4, 4, ".svg") == 0)) continue;
        const std::string full = resolve(base, url);
        if (!full.empty()) out.push_back(full);
    }
    return out;
}

// Ajoute a "out" les @font-face de "css" ; les adresses relatives partent de "base"
static void parse(const std::string &css, const std::string &base, const Resolver &resolve, std::vector<Face> &out) {
    std::string text; // sans les commentaires
    for (size_t i = 0; i < css.size();) {
        if (css.compare(i, 2, "/*") == 0) {
            const size_t end = css.find("*/", i + 2);
            i = end == std::string::npos ? css.size() : end + 2;
        } else text += css[i++];
    }
    const std::string low = lower(text);
    for (size_t at = low.find("@font-face"); at != std::string::npos && out.size() < 200; at = low.find("@font-face", at + 10)) {
        const size_t open = text.find('{', at);
        if (open == std::string::npos) break;
        const size_t close = text.find('}', open);
        if (close == std::string::npos) break;
        Face face;
        std::string src, ranges;
        for (const std::string &line : split(text.substr(open + 1, close - open - 1), ';')) {
            const size_t colon = line.find(':');
            if (colon == std::string::npos) continue;
            const std::string name = lower(trim(line.substr(0, colon))), value = trim(line.substr(colon + 1));
            if (name == "font-family") face.family = lower(unquote(value));
            else if (name == "src") { if (lower(value).find("url(") != std::string::npos) src = value; } // le dernier "src" utile gagne
            else if (name == "font-style") face.italic = lower(value).compare(0, 6, "italic") == 0 || lower(value).compare(0, 7, "oblique") == 0;
            else if (name == "unicode-range") ranges = value;
            else if (name == "font-weight") {
                const size_t space = value.find(' ');
                face.low = weightOf(value.substr(0, space), 400);
                face.high = space == std::string::npos ? face.low : weightOf(value.substr(space + 1), face.low);
            }
        }
        if (face.family.empty() || !latin(ranges)) continue;
        face.urls = sources(src, base, resolve);
        if (!face.urls.empty()) out.push_back(face);
    }
}

// <audio> (que litehtml ne sait pas lire) devient un bouton qui ouvre le lecteur
static std::string audioLinks(std::string html, const std::string &base, const Resolver &resolve, const std::string &label) {
    std::string low = lower(html);
    for (size_t i = low.find("<audio"); i != std::string::npos; i = low.find("<audio", i)) {
        const size_t open = low.find('>', i);
        if (open == std::string::npos) break;
        size_t end = low.find("</audio>", open), next = low.find("<audio", open);
        end = end == std::string::npos || end > next ? open + 1 : end + 8;
        std::string box;
        const size_t s = low.find(" src=", i); // sur la balise, sinon sur son premier <source>
        if (s != std::string::npos && s + 6 < end && (html[s + 5] == '"' || html[s + 5] == '\'')) {
            const size_t b = html.find(html[s + 5], s + 6);
            std::string url = b == std::string::npos || b > end ? "" : resolve(base, html.substr(s + 6, b - s - 6));
            for (size_t amp; (amp = url.find("&amp;")) != std::string::npos;) url.replace(amp, 5, "&");
            url = url.substr(0, url.find('#'));
            if (url.compare(0, 4, "http") == 0 && url.find_first_of("\"<>") == std::string::npos)
                box = "<a href=\"" + url + "#wiiu-audio\" style=\"display:inline-block;margin:6px 0;padding:10px 22px;border-radius:22px;"
                      "background-color:#2a7de1;color:#ffffff;text-decoration:none\">\xe2\x96\xb6 " + label + "</a>";
        }
        html.replace(i, end - i, box);
        low.replace(i, end - i, box);
        i += box.size();
    }
    return html;
}

static std::string rootAttribute(const std::string &tag, const std::string &low, const char *name); // plus bas
// <video width=".." height=".."> : la page lui reserve cette place (litehtml ignore ces attributs ici)
static std::string videoSizes(std::string html) {
    std::string low = lower(html);
    for (size_t i = low.find("<video"); i != std::string::npos; i = low.find("<video", i + 6)) {
        const size_t end = low.find('>', i);
        if (end == std::string::npos) break;
        const std::string tag = html.substr(i, end - i), lowTag = low.substr(i, end - i);
        if (lowTag.find(" style=") != std::string::npos) continue;
        auto pixels = [&](const char *name) {
            const std::string v = rootAttribute(tag, lowTag, name);
            return v.find('%') != std::string::npos ? 0 : atoi(v.c_str());
        };
        const int w = pixels("width"), h = pixels("height");
        if (w < 120 || h < 70 || w > 4000 || h > 4000) continue;
        const std::string style = " style=\"width:" + std::to_string(w) + "px;height:" + std::to_string(h) + "px\"";
        html.insert(i + 6, style);
        low.insert(i + 6, style);
    }
    return html;
}

// Contenu des balises <style> d'une page
static std::string styles(const std::string &html) {
    const std::string low = lower(html);
    std::string out;
    for (size_t i = low.find("<style"); i != std::string::npos; i = low.find("<style", i + 6)) {
        const size_t open = low.find('>', i);
        if (open == std::string::npos) break;
        const size_t end = low.find("</style", open);
        if (end == std::string::npos) break;
        out += html.substr(open + 1, end - open - 1) + "\n";
    }
    return out;
}

// La police la plus proche de ce qui est demande, ou nullptr si la famille n'est pas fournie par la page
static const Face *pick(const std::vector<Face> &faces, const std::string &family, int weight, bool italic) {
    const Face *best = nullptr;
    int score = 0;
    for (const Face &f : faces) {
        if (f.family != family) continue;
        const int off = weight < f.low ? f.low - weight : weight > f.high ? weight - f.high : 0;
        const int s = (f.italic != italic ? 5000 : 0) + off;
        if (!best || s < score) { best = &f; score = s; }
    }
    return best;
}

// Contenu d'une adresse "data:" (base64 ou %xx) ; "type" recoit le type annonce
static std::string dataUrl(const std::string &url, std::string *type = nullptr) {
    if (lower(url.substr(0, 5)) != "data:") return "";
    const size_t comma = url.find(',');
    if (comma == std::string::npos) return "";
    const std::string head = lower(url.substr(5, comma - 5));
    if (type) *type = head.substr(0, head.find(';'));
    std::string out;
    if (head.size() >= 7 && head.compare(head.size() - 7, 7, ";base64") == 0) {
        unsigned bits = 0;
        int count = 0;
        for (size_t i = comma + 1; i < url.size(); i++) {
            const char c = url[i];
            int v;
            if (c >= 'A' && c <= 'Z') v = c - 'A';
            else if (c >= 'a' && c <= 'z') v = c - 'a' + 26;
            else if (c >= '0' && c <= '9') v = c - '0' + 52;
            else if (c == '+' || c == '-') v = 62;
            else if (c == '/' || c == '_') v = 63;
            else if (c == '=') break;
            else continue;
            bits = bits << 6 | v;
            count += 6;
            if (count >= 8) out += (char) (bits >> (count -= 8));
        }
    } else
        for (size_t i = comma + 1; i < url.size(); i++) {
            if (url[i] == '%' && i + 2 < url.size() && isxdigit((unsigned char) url[i + 1]) && isxdigit((unsigned char) url[i + 2])) {
                out += (char) strtol(url.substr(i + 1, 2).c_str(), nullptr, 16);
                i += 2;
            } else out += url[i];
        }
    return out;
}

// Valeur de l'attribut "name" (en minuscules dans "low") de la balise ouvrante d'un SVG
static std::string rootAttribute(const std::string &tag, const std::string &low, const char *name) {
    const size_t n = strlen(name);
    for (size_t at = low.find(name); at != std::string::npos; at = low.find(name, at + 1)) {
        if (at == 0 || !isspace((unsigned char) low[at - 1])) continue;
        size_t i = at + n;
        while (i < tag.size() && isspace((unsigned char) tag[i])) i++;
        if (i >= tag.size() || tag[i] != '=') continue;
        i++;
        while (i < tag.size() && isspace((unsigned char) tag[i])) i++;
        if (i >= tag.size() || (tag[i] != '"' && tag[i] != '\'')) return tag.substr(i, tag.find_first_of(" \t\r\n/>", i) - i);
        const size_t end = tag.find(tag[i], i + 1);
        return end == std::string::npos ? "" : tag.substr(i + 1, end - i - 1);
    }
    return "";
}

// Taille annoncee d'un SVG : width / height en pixels, sinon le viewBox ; 0 si rien
static void svgSize(const std::string &svg, int &w, int &h) {
    w = h = 0;
    const size_t at = lower(svg.substr(0, 4000)).find("<svg");
    if (at == std::string::npos) return;
    const std::string tag = svg.substr(at, svg.find('>', at) - at), low = lower(tag);
    auto pixels = [&](const char *name) {
        const std::string v = rootAttribute(tag, low, name);
        return v.find('%') != std::string::npos || v.find("em") != std::string::npos ? 0 : (int) (atof(v.c_str()) + 0.5);
    };
    w = pixels("width");
    h = pixels("height");
    float box[4] = {0, 0, 0, 0};
    std::string view = rootAttribute(tag, low, "viewbox");
    for (char &c : view) if (c == ',') c = ' ';
    const char *p = view.c_str();
    for (float &v : box) {
        char *end = nullptr;
        v = strtof(p, &end);
        p = end;
    }
    if (box[2] > 0 && box[3] > 0) {
        if (w <= 0 && h <= 0) { w = (int) (box[2] + 0.5f); h = (int) (box[3] + 0.5f); }
        else if (w <= 0) w = (int) (h * box[2] / box[3] + 0.5f);
        else if (h <= 0) h = (int) (w * box[3] / box[2] + 0.5f);
    }
}

// SVG en ligne : "currentColor" devient la couleur du texte, et la couleur de remplissage CSS est posee
// sur la balise <svg> si elle n'en a pas
static std::string svgColored(std::string svg, const std::string &color, const std::string &fill) {
    std::string low = lower(svg);
    for (size_t at = low.find("currentcolor"); at != std::string::npos; at = low.find("currentcolor", at + color.size())) {
        svg.replace(at, 12, color);
        low.replace(at, 12, color);
    }
    const size_t at = low.find("<svg");
    if (at == std::string::npos || fill.empty()) return svg;
    const size_t end = svg.find('>', at);
    const std::string tag = svg.substr(at, end - at);
    if (rootAttribute(tag, lower(tag), "fill").empty()) svg.insert(at + 4, " fill=\"" + fill + "\"");
    return svg;
}
}
