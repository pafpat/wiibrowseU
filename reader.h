// Mode lecture : garde le texte, les titres, les listes, les liens et les images d'une page.
// Aucune dependance a la console : teste sur PC par tests/reader-test.cpp.
#include <algorithm>
#include <cctype>
#include <cstring>
#include <string>

namespace reader {

static std::string lower(std::string s) {
    for (char &c : s) c = tolower((unsigned char) c);
    return s;
}

// Titre de la page sur une seule ligne, sans balise (les entites HTML sont gardees telles quelles)
static std::string title(const std::string &html) {
    // le titre est au debut : inutile de parcourir toute la page
    const std::string low = lower(html.substr(0, 200000));
    size_t a = low.find("<title");
    if (a == std::string::npos || (a = low.find('>', a)) == std::string::npos) return "";
    const size_t b = low.find("</title", ++a);
    if (b == std::string::npos) return "";
    std::string out;
    for (size_t i = a; i < b && out.size() < 90; i++) {
        const unsigned char c = html[i];
        if (c == '<' || c == '>') continue;
        if (isspace(c)) { if (!out.empty() && out.back() != ' ') out += ' '; }
        else out += (char) c;
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    // ne pas couper au milieu d'un caractere UTF-8
    if (out.size() >= 90) {
        while (!out.empty() && ((unsigned char) out.back() & 0xc0) == 0x80) out.pop_back();
        if (!out.empty() && ((unsigned char) out.back() & 0xc0) == 0xc0) out.pop_back();
    }
    return out;
}

// Valeur de l'attribut "name" dans la balise "tag" (sans les chevrons)
static std::string attribute(const std::string &tag, const char *name) {
    const std::string low = lower(tag);
    const size_t n = strlen(name);
    for (size_t at = low.find(name); at != std::string::npos; at = low.find(name, at + 1)) {
        if (at == 0 || !isspace((unsigned char) low[at - 1])) continue;
        size_t i = at + n;
        while (i < tag.size() && isspace((unsigned char) tag[i])) i++;
        if (i >= tag.size() || tag[i] != '=') continue;
        i++;
        while (i < tag.size() && isspace((unsigned char) tag[i])) i++;
        if (i >= tag.size()) return "";
        size_t end;
        if (tag[i] == '"' || tag[i] == '\'') {
            end = tag.find(tag[i], i + 1);
            i++;
        } else end = tag.find_first_of(" \t\r\n", i);
        std::string v = tag.substr(i, end == std::string::npos ? std::string::npos : end - i), safe;
        for (char c : v) {
            if (c == '"') safe += "&quot;";
            else if (c != '<' && c != '>') safe += c;
        }
        return safe;
    }
    return "";
}

// Fin de la balise ouverte en "at" ('>' hors des guillemets)
static size_t closing(const std::string &html, size_t at) {
    char quote = 0;
    for (size_t i = at + 1; i < html.size(); i++) {
        const char c = html[i];
        if (quote) { if (c == quote) quote = 0; }
        else if ((c == '"' || c == '\'') && html[i - 1] == '=') quote = c;
        else if (c == '>') return i;
    }
    return std::string::npos;
}

static bool among(const std::string &name, const char *list) {
    return std::string(list).find(" " + name + " ") != std::string::npos;
}

// Corps simplifie de "part" ; "letters" recoit le nombre de caracteres de texte gardes
static std::string clean(const std::string &html, const std::string &low, size_t from, size_t to, size_t &letters) {
    std::string out, skip;
    int depth = 0;
    letters = 0;
    for (size_t i = from; i < to;) {
        if (html[i] != '<') {
            const size_t next = std::min(html.find('<', i), to);
            if (skip.empty()) {
                bool space = false;
                for (size_t k = i; k < next; k++) {
                    if (isspace((unsigned char) html[k])) space = true;
                    else {
                        if (space) out += ' ';
                        space = false;
                        out += html[k];
                        letters++;
                    }
                }
                if (space) out += ' ';
            }
            i = next;
            continue;
        }
        if (low.compare(i, 4, "<!--") == 0) {
            const size_t end = low.find("-->", i + 4);
            i = end == std::string::npos ? to : end + 3;
            continue;
        }
        const bool close = i + 1 < to && html[i + 1] == '/';
        size_t a = i + (close ? 2 : 1), b = a;
        while (b < to && isalnum((unsigned char) low[b])) b++;
        if (b == a && !(a < to && (low[a] == '!' || low[a] == '?'))) { // un "<" dans le texte
            if (skip.empty()) out += "&lt;";
            i++;
            continue;
        }
        const size_t end = closing(html, i);
        if (end == std::string::npos) break;
        const std::string name = low.substr(a, b - a);
        const std::string tag = html.substr(i + 1, end - i - 1);
        i = end + 1;
        if (!close && among(name, " script style textarea template noscript ")) { // contenu brut
            const size_t stop = low.find("</" + name, i);
            i = stop == std::string::npos ? to : stop;
            continue;
        }
        if (!skip.empty()) {
            if (name == skip) {
                if (close && --depth <= 0) skip.clear();
                else if (!close && tag.back() != '/') depth++;
            }
            continue;
        }
        if (!close && among(name, " nav footer aside form svg iframe select button dialog ")) {
            if (tag.back() != '/') { skip = name; depth = 1; }
            continue;
        }
        if (!close && tag.back() != '/' && among(name, " div ul table span ")) { // menus de langues, encadres de liens
            const std::string cls = lower(attribute(tag, "class"));
            if (cls.find("dropdown") != std::string::npos || cls.find("navbox") != std::string::npos ||
                cls.find("editsection") != std::string::npos) {
                skip = name;
                depth = 1;
                continue;
            }
        }
        if (among(name, " h1 h2 h3 h4 h5 h6 p ul ol li pre blockquote code b strong i em div table "))
            out += (close ? "</" : "<") + name + ">";
        else if (name == "tr") out += close ? "</div>" : "<div>";
        else if (name == "td" || name == "th") out += " ";
        else if (name == "br" || name == "hr") out += "<" + name + ">";
        else if (name == "a") {
            const std::string href = close ? "" : attribute(tag, "href");
            out += close ? "</a>" : href.empty() || lower(href).compare(0, 11, "javascript:") == 0 ? "<a>" : "<a href=\"" + href + "\">";
        } else if (name == "img" && !close) {
            const std::string src = attribute(tag, "src");
            if (!src.empty() && src.compare(0, 5, "data:") != 0) out += "<div><img src=\"" + src + "\" style=\"max-width:100%\"></div>";
        }
    }
    return out;
}

// Page de lecture complete, ou "" s'il n'y a pas assez de texte
static std::string extract(const std::string &html) {
    const std::string low = lower(html);
    std::string body;
    size_t letters = 0;
    // le contenu principal d'abord, s'il est declare et assez long
    for (const char *zone : {"article", "main"}) {
        const size_t a = low.find("<" + std::string(zone));
        const size_t b = low.rfind("</" + std::string(zone));
        if (a == std::string::npos || b == std::string::npos || b <= a) continue;
        body = clean(html, low, a, b, letters);
        if (letters >= 500) break;
    }
    if (letters < 500) {
        const size_t a = low.find("<body");
        body = clean(html, low, a == std::string::npos ? 0 : a, html.size(), letters);
    }
    if (letters < 200) return "";
    const std::string head = title(html);
    return "<meta charset=utf-8><style>body{max-width:900px;margin:0 auto;padding:24px;font-size:22px;line-height:1.5}"
           "img{max-width:100%}</style><body>" +
           (head.empty() || body.find("<h1>") != std::string::npos ? std::string() : "<h1>" + head + "</h1>") + body;
}
}
