// Installer depuis GitHub : les fichiers d'une version ne sont pas dans la page du depot (GitHub les charge apres coup),
// on les demande donc a son API officielle pour en faire une page simple. La plupart des projets Wii U publient des
// zip : on y prend les applications, plugins et modules, sans jamais ecrire hors du dossier wiiu de la carte SD.
// Aucune dependance a la console : teste sur PC par tests/github-test.cpp.
#include <zlib.h>
#include <sys/stat.h>
#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

namespace gh {

static std::string lower(std::string s) {
    for (char &c : s) c = tolower((unsigned char) c);
    return s;
}
static bool endsWith(const std::string &s, const char *end) {
    const size_t n = strlen(end);
    return s.size() >= n && lower(s.substr(s.size() - n)) == end;
}
static bool startsWith(const std::string &s, const std::string &start) { return s.compare(0, start.size(), start) == 0; }

// ---------- adresses ----------
enum Kind { NONE, REPO, RELEASES, LATEST, TAG };
struct Route { Kind kind = NONE; std::string owner, repo, tag; };

static std::vector<std::string> segments(const std::string &url) { // apres "https://github.com/"
    std::vector<std::string> out;
    std::string path = url.substr(0, url.find_first_of("?#"));
    const size_t host = path.find("://");
    if (host == std::string::npos) return out;
    const std::string rest = path.substr(host + 3);
    const size_t slash = rest.find('/');
    const std::string name = lower(rest.substr(0, slash));
    if (name != "github.com" && name != "www.github.com") return out;
    for (size_t a = slash; a != std::string::npos && a < rest.size();) {
        const size_t b = rest.find('/', a + 1);
        const std::string part = rest.substr(a + 1, b == std::string::npos ? b : b - a - 1);
        if (!part.empty()) out.push_back(part);
        a = b;
    }
    return out;
}
static bool plain(const std::string &s) {
    for (unsigned char c : s)
        if (!isalnum(c) && c != '-' && c != '_' && c != '.') return false;
    return !s.empty() && s != "." && s != "..";
}
static bool installable(const std::string &name);
static Route route(const std::string &url) {
    Route r;
    const std::vector<std::string> s = segments(url);
    if (s.size() < 2 || !plain(s[0]) || !plain(s[1])) return r;
    for (const char *other : {"settings", "features", "topics", "search", "login", "explore", "marketplace", "orgs", "sponsors",
                              "apps", "collections", "about", "users", "notifications", "trending", "site", "readme", "signup"})
        if (lower(s[0]) == other) return r;
    r.owner = s[0];
    r.repo = s[1];
    if (s.size() == 2) r.kind = REPO;
    else if (installable(s.back()) && (s.size() == 3 || (s.size() == 4 && s[2] == "releases"))) r.kind = RELEASES; // nom d'un fichier tape apres le depot
    else if (s[2] == "releases") {
        if (s.size() == 3) r.kind = RELEASES;
        else if (s.size() == 4 && s[3] == "latest") r.kind = LATEST;
        else if (s.size() >= 5 && s[3] == "tag") {
            r.kind = TAG;
            r.tag = s[4];
            for (size_t i = 5; i < s.size(); i++) r.tag += "/" + s[i];
        }
    }
    return r;
}
static std::string apiUrl(const Route &r) {
    const std::string base = "https://api.github.com/repos/" + r.owner + "/" + r.repo + "/releases";
    return r.kind == TAG ? base + "/tags/" + r.tag : base + "?per_page=6";
}
// l'adresse a demander a la place : l'API pour les versions, le fichier lui-meme pour un fichier du depot
static std::string direct(const std::string &url) {
    const Route r = route(url);
    if (r.kind == RELEASES || r.kind == LATEST || r.kind == TAG) return apiUrl(r);
    const std::vector<std::string> s = segments(url);
    if (s.size() >= 5 && s[2] == "blob")
        for (const char *ext : {".wuhb", ".rpx", ".wps", ".wms", ".zip"})
            if (endsWith(s.back(), ext)) {
                std::string out = url;
                out.replace(out.find("/blob/"), 6, "/raw/");
                return out;
            }
    return url;
}

// ---------- JSON (juste ce qu'il faut pour les reponses de l'API) ----------
struct Json {
    std::string text; // chaine, ou nombre / mot tel quel
    std::vector<std::pair<std::string, Json>> fields;
    std::vector<Json> items;
    bool array = false;
    const Json &operator[](const char *key) const {
        static const Json none;
        for (const auto &f : fields)
            if (f.first == key) return f.second;
        return none;
    }
};
static void utf8(std::string &out, unsigned c) {
    if (c < 0x80) out += (char) c;
    else if (c < 0x800) { out += (char) (0xC0 | c >> 6); out += (char) (0x80 | (c & 63)); }
    else if (c < 0x10000) { out += (char) (0xE0 | c >> 12); out += (char) (0x80 | (c >> 6 & 63)); out += (char) (0x80 | (c & 63)); }
    else { out += (char) (0xF0 | c >> 18); out += (char) (0x80 | (c >> 12 & 63)); out += (char) (0x80 | (c >> 6 & 63)); out += (char) (0x80 | (c & 63)); }
}
static void space(const std::string &s, size_t &i) {
    while (i < s.size() && isspace((unsigned char) s[i])) i++;
}
static std::string readString(const std::string &s, size_t &i) { // s[i] est le guillemet
    std::string out;
    unsigned high = 0;
    for (i++; i < s.size() && s[i] != '"'; i++) {
        if (s[i] != '\\' || i + 1 >= s.size()) { out += s[i]; continue; }
        const char c = s[++i];
        if (c == 'n') out += '\n';
        else if (c == 't') out += '\t';
        else if (c == 'r' || c == 'b' || c == 'f') out += ' ';
        else if (c == 'u' && i + 4 < s.size()) {
            const unsigned u = strtoul(s.substr(i + 1, 4).c_str(), nullptr, 16);
            i += 4;
            if (u >= 0xD800 && u < 0xDC00) high = u;
            else if (u >= 0xDC00 && u < 0xE000 && high) { utf8(out, 0x10000 + ((high - 0xD800) << 10) + (u - 0xDC00)); high = 0; }
            else utf8(out, u);
        } else out += c;
    }
    if (i < s.size()) i++;
    return out;
}
static Json readJson(const std::string &s, size_t &i, int depth = 0) {
    Json v;
    space(s, i);
    if (i >= s.size() || depth > 12) { i = s.size(); return v; }
    if (s[i] == '"') { v.text = readString(s, i); return v; }
    if (s[i] == '{' || s[i] == '[') {
        v.array = s[i] == '[';
        const char close = v.array ? ']' : '}';
        i++;
        while (true) {
            space(s, i);
            if (i >= s.size()) break;
            if (s[i] == close) { i++; break; }
            if (s[i] == ',') { i++; continue; }
            const size_t before = i;
            if (v.array) v.items.push_back(readJson(s, i, depth + 1));
            else {
                if (s[i] != '"') { i = s.size(); break; }
                const std::string key = readString(s, i);
                space(s, i);
                if (i < s.size() && s[i] == ':') i++;
                v.fields.emplace_back(key, readJson(s, i, depth + 1));
            }
            if (i == before) { i = s.size(); break; }
        }
        return v;
    }
    const size_t start = i;
    while (i < s.size() && !strchr(",]} \t\r\n", s[i])) i++;
    v.text = s.substr(start, i - start);
    return v;
}
static Json parse(const std::string &s) {
    size_t i = 0;
    return readJson(s, i);
}

// ---------- pages ----------
static std::string escape(const std::string &s) {
    std::string out;
    for (char c : s) {
        if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else if (c == '&') out += "&amp;";
        else if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}
static std::string size(const std::string &bytes) {
    const double n = atof(bytes.c_str());
    char out[32];
    if (n >= 1048576) snprintf(out, sizeof out, "%.1f Mo", n / 1048576);
    else snprintf(out, sizeof out, "%.0f Ko", n / 1024 + 0.5);
    return out;
}
static bool installable(const std::string &name) {
    for (const char *ext : {".wuhb", ".rpx", ".wps", ".wms", ".zip"})
        if (endsWith(name, ext)) return true;
    return false;
}
// La page des versions d'un depot, a partir de la reponse de l'API
static std::string page(const Route &r, const std::string &body, bool french) {
    const Json json = parse(body);
    const std::string repo = "https://github.com/" + r.owner + "/" + r.repo;
    std::string out = "<meta charset=utf-8><body style=\"padding:24px\"><h1>" + escape(r.owner + " / " + r.repo) + "</h1><p><a href=\"" + repo + "\">" +
                      (french ? "Page du dépôt" : "Repository page") + "</a></p>";
    std::vector<const Json *> releases;
    if (json.array)
        for (const Json &one : json.items) releases.push_back(&one);
    else if (!json["tag_name"].text.empty()) releases.push_back(&json);
    if (releases.empty()) {
        const std::string message = json["message"].text;
        const char *why = lower(message).find("rate limit") != std::string::npos
                              ? (french ? "GitHub limite le nombre de demandes : réessaie dans une heure." : "GitHub limits how many requests can be made: try again in an hour.")
                          : json.array || message == "Not Found" ? (french ? "Ce dépôt n'a pas publié de version." : "This repository has no release.")
                                                                  : (french ? "GitHub n'a pas répondu comme prévu." : "GitHub did not answer as expected.");
        return out + "<p class=err>" + why + "</p><p>" + escape(apiUrl(r)) + "</p><p>" + escape(body.substr(0, 160)) + "</p>";
    }
    for (const Json *release : releases) {
        const std::string title = (*release)["name"].text, tag = (*release)["tag_name"].text;
        out += "<h2>" + escape(title.empty() || title == "null" ? tag : title) + "</h2><p>" + escape(tag) + " &middot; " +
               escape((*release)["published_at"].text.substr(0, 10));
        if ((*release)["prerelease"].text == "true") out += french ? " &middot; version d'essai" : " &middot; pre-release";
        out += "</p><ul>";
        int shown = 0, others = 0;
        for (const Json &asset : (*release)["assets"].items) {
            const std::string name = asset["name"].text, url = asset["browser_download_url"].text;
            if (!startsWith(url, "https://github.com/")) continue;
            if (!installable(name)) { others++; continue; }
            shown++;
            out += "<li style=\"padding:8px 0\"><a href=\"" + escape(url) + "\">" + escape(name) + "</a> (" + size(asset["size"].text) + ")</li>";
        }
        out += "</ul>";
        if (!shown) out += std::string("<p>") + (french ? "Aucun fichier à installer sur Wii U dans cette version." : "No file to install on a Wii U in this release.") + "</p>";
        if (others) out += std::string("<p>") + (french ? "Autres fichiers non affichés : " : "Other files not shown: ") + std::to_string(others) + "</p>";
    }
    return out;
}
// Sur la page d'un depot : un lien en haut vers les fichiers a installer
static void banner(const Route &r, std::string &html, bool french) {
    const std::string add = "<p style=\"background:#fff3c4;color:#000;padding:10px\"><a href=\"https://github.com/" + r.owner + "/" + r.repo +
                            "/releases\">" + (french ? "Installer depuis ce dépôt : voir ses versions" : "Install from this repository: see its releases") + "</a></p>";
    size_t at = lower(html).find("<body");
    at = at == std::string::npos ? std::string::npos : html.find('>', at);
    html.insert(at == std::string::npos ? 0 : at + 1, add);
}

// ---------- zip ----------
struct Entry {
    std::string name, target; // nom dans le zip ; chemin sur la carte SD
    uint32_t offset = 0, packed = 0, size = 0, crc = 0;
    int method = 0;
};

static unsigned u16(const unsigned char *p) { return p[0] | p[1] << 8; }
static uint32_t u32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t) p[3] << 24; }

// Chemin sur la carte SD pour un fichier du zip ; vide : on n'y touche pas. appDirs : dossiers du zip contenant un .rpx
static std::string targetFor(const std::string &name, const std::vector<std::string> &appDirs) {
    if (name.empty() || name[0] == '/' || name.back() == '/') return "";
    for (unsigned char c : name)
        if (c < 32 || strchr("\\:*?\"<>|", c)) return "";
    std::vector<std::string> part(1);
    for (char c : name)
        if (c == '/') part.emplace_back();
        else part.back() += c;
    for (const std::string &p : part)
        if (p.empty() || p[0] == '.' || p == "__MACOSX" || p.back() == '.' || p.back() == ' ') return "";
    // range comme sur la carte SD : wiiu/... (parfois sous un dossier du genre "sdcard/")
    for (size_t i = 0; i + 1 < part.size(); i++) {
        const std::string low = lower(part[i]);
        if (low != "wiiu" && !(i == 0 && low == "apps")) continue;
        std::string out = "wiiu";
        for (size_t k = low == "apps" ? i : i + 1; k < part.size(); k++) out += "/" + part[k];
        if (startsWith(lower(out), "wiiu/wwwiiu/")) return ""; // nos reglages et nos donnees
        return out;
    }
    const std::string base = part.back();
    if (endsWith(base, ".wps")) return "wiiu/environments/aroma/plugins/" + base;
    if (endsWith(base, ".wms")) return "wiiu/environments/aroma/modules/" + base;
    if (endsWith(base, ".wuhb")) return "wiiu/apps/" + base;
    // "99_autoboot.rpx" : un module de demarrage d'Aroma (nom numerote), pas une application
    if (endsWith(base, ".rpx") && base.size() > 3 && isdigit((unsigned char) base[0]) && isdigit((unsigned char) base[1]) && base[2] == '_')
        return "wiiu/environments/aroma/modules/setup/" + base;
    // application en .rpx : tout son dossier va ensemble (icone, meta.xml, donnees)
    for (const std::string &dir : appDirs)
        if (startsWith(name, dir + "/")) {
            const size_t slash = dir.find_last_of('/');
            return "wiiu/apps/" + dir.substr(slash == std::string::npos ? 0 : slash + 1) + "/" + name.substr(dir.size() + 1);
        }
    if (endsWith(base, ".rpx")) return "wiiu/apps/" + base.substr(0, base.size() - 4) + "/" + base;
    return "";
}

// Fichiers du zip a installer. false : zip illisible (error : "bad", "locked", "big")
static bool list(const std::string &path, std::vector<Entry> &out, std::string &error) {
    out.clear();
    error = "bad";
    FILE *f = fopen(path.c_str(), "rb");
    if (!f) return false;
    bool ok = false;
    do {
        if (fseek(f, 0, SEEK_END) != 0) break;
        const long length = ftell(f);
        if (length < 22) break;
        const long tail = std::min(length, 65536L + 22);
        std::vector<unsigned char> end(tail);
        if (fseek(f, length - tail, SEEK_SET) != 0 || fread(end.data(), 1, tail, f) != (size_t) tail) break;
        long at = tail - 22;
        while (at >= 0 && u32(&end[at]) != 0x06054b50) at--;
        if (at < 0) break;
        const unsigned count = u16(&end[at + 10]);
        const uint32_t bytes = u32(&end[at + 12]), start = u32(&end[at + 16]);
        if (count == 0xFFFF || bytes > 4 * 1024 * 1024 || start > (uint32_t) length || bytes > (uint32_t) length - start) { error = "big"; break; }
        std::vector<unsigned char> dir(bytes);
        if (fseek(f, start, SEEK_SET) != 0 || (bytes && fread(dir.data(), 1, bytes, f) != bytes)) break;
        std::vector<Entry> all;
        std::vector<std::string> appDirs;
        unsigned long long total = 0;
        size_t p = 0;
        unsigned i = 0;
        for (; i < count; i++) {
            if (p + 46 > dir.size() || u32(&dir[p]) != 0x02014b50) break;
            const unsigned flags = u16(&dir[p + 8]), nameLength = u16(&dir[p + 28]);
            const size_t next = p + 46 + nameLength + u16(&dir[p + 30]) + u16(&dir[p + 32]);
            if (next > dir.size()) break;
            Entry e;
            e.name.assign((const char *) &dir[p + 46], nameLength);
            e.method = u16(&dir[p + 10]);
            e.crc = u32(&dir[p + 16]);
            e.packed = u32(&dir[p + 20]);
            e.size = u32(&dir[p + 24]);
            e.offset = u32(&dir[p + 42]);
            p = next;
            if (flags & 1) { error = "locked"; break; }
            const size_t slash = e.name.find_last_of('/');
            if (slash != std::string::npos && endsWith(e.name, ".rpx")) appDirs.push_back(e.name.substr(0, slash));
            all.push_back(e);
        }
        if (i < count) break;
        for (Entry &e : all) {
            e.target = targetFor(e.name, appDirs);
            if (e.target.empty() || (e.method != 0 && e.method != 8)) continue;
            total += e.size;
            out.push_back(e);
        }
        if (total > 700ULL * 1024 * 1024 || out.size() > 3000) { error = "big"; out.clear(); break; }
        ok = true;
    } while (false);
    fclose(f);
    if (ok) error.clear();
    return ok;
}

static bool makeFolders(const std::string &root, const std::string &target) {
    for (size_t slash = target.find('/'); slash != std::string::npos; slash = target.find('/', slash + 1))
        mkdir((root + "/" + target.substr(0, slash)).c_str()
#ifndef _WIN32
              , 0777
#endif
        );
    return true;
}
static bool unpack(FILE *zip, const Entry &e, const std::string &file) {
    unsigned char head[30];
    if (fseek(zip, e.offset, SEEK_SET) != 0 || fread(head, 1, 30, zip) != 30 || u32(head) != 0x04034b50) return false;
    if (fseek(zip, u16(head + 26) + u16(head + 28), SEEK_CUR) != 0) return false;
    FILE *out = fopen(file.c_str(), "wb");
    if (!out) return false;
    std::vector<unsigned char> in(64 * 1024), made(64 * 1024); // sur le tas : la pile de la console est petite
    z_stream z = {};
    bool ok = e.method == 0 || inflateInit2(&z, -15) == Z_OK;
    uint32_t left = e.packed, written = 0, crc = crc32(0, nullptr, 0);
    int state = Z_OK;
    while (ok && (left || (e.method == 8 && state != Z_STREAM_END))) {
        const size_t n = std::min<size_t>(left, in.size());
        if (n && fread(in.data(), 1, n, zip) != n) { ok = false; break; }
        left -= n;
        if (e.method == 0) {
            ok = fwrite(in.data(), 1, n, out) == n;
            crc = crc32(crc, in.data(), n);
            written += n;
            continue;
        }
        z.next_in = in.data();
        z.avail_in = n;
        do {
            z.next_out = made.data();
            z.avail_out = made.size();
            state = inflate(&z, Z_NO_FLUSH);
            const size_t got = made.size() - z.avail_out;
            if ((state != Z_OK && state != Z_STREAM_END && !(state == Z_BUF_ERROR && left)) || got > e.size - written) { ok = false; break; }
            ok = fwrite(made.data(), 1, got, out) == got;
            crc = crc32(crc, made.data(), got);
            written += got;
        } while (ok && state != Z_STREAM_END && z.avail_out == 0);
        if (!left && state != Z_STREAM_END) ok = false; // donnees tronquees
    }
    if (e.method == 8) inflateEnd(&z);
    if (fclose(out) != 0) ok = false;
    return ok && written == e.size && crc == e.crc;
}
static bool exists(const std::string &file) {
    struct stat st;
    return stat(file.c_str(), &st) == 0;
}
// Tout est d'abord ecrit a cote : les fichiers en place ne sont remplaces que si tout le zip est bon
static bool install(const std::string &zip, const std::vector<Entry> &entries, const std::string &root) {
    FILE *f = fopen(zip.c_str(), "rb");
    if (!f) return false;
    bool ok = !entries.empty();
    size_t done = 0;
    for (; ok && done < entries.size(); done++) {
        makeFolders(root, entries[done].target);
        ok = unpack(f, entries[done], root + "/" + entries[done].target + ".new");
    }
    fclose(f);
    if (!ok) {
        for (size_t i = 0; i < done; i++) remove((root + "/" + entries[i].target + ".new").c_str());
        return false;
    }
    for (const Entry &e : entries) {
        const std::string target = root + "/" + e.target, made = target + ".new", old = target + ".old";
        if (!exists(made)) continue; // deux fois le meme nom dans le zip
        const bool replaced = exists(target);
        if (replaced) {
            remove(old.c_str());
            if (rename(target.c_str(), old.c_str()) != 0) { ok = false; remove(made.c_str()); continue; }
        }
        if (rename(made.c_str(), target.c_str()) != 0) {
            ok = false;
            remove(made.c_str());
            if (replaced) rename(old.c_str(), target.c_str());
        } else if (replaced) remove(old.c_str());
    }
    return ok;
}
}
