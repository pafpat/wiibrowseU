// Manifestes DASH (.mpd) : quelle qualite lire, et la liste de ses morceaux.
// Aucune dependance a la console : teste sur PC par tests/stream-test.cpp.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace dash {

typedef std::function<std::string(const std::string &base, const std::string &url)> Resolver;

// Un morceau a demander : une adresse, ou une partie d'un fichier
struct Piece {
    std::string url;
    uint64_t from = 0, to = 0; // "to" compris ; "ranged" dit s'ils comptent
    bool ranged = false;
    long long number = 0;      // pour reconnaitre les nouveaux morceaux d'un direct
};
struct Rendition {
    Piece init, index;         // index : boite "sidx" a lire pour connaitre les morceaux
    bool indexed = false;
    std::vector<Piece> pieces;
    std::string codecs;
    int width = 0, height = 0;
    long bandwidth = 0;
    bool found = false;
};
struct Plan {
    bool valid = false, live = false, encrypted = false;
    Rendition video, audio;
    double refresh = 4;        // direct : secondes entre deux relectures
};

// ---- un lecteur XML minimal
struct Node {
    std::string name, text;
    std::map<std::string, std::string> attributes;
    std::vector<Node> children;
    const Node *first(const char *wanted) const {
        for (const Node &c : children)
            if (c.name == wanted) return &c;
        return nullptr;
    }
    std::string get(const char *key) const {
        const auto found = attributes.find(key);
        return found == attributes.end() ? "" : found->second;
    }
};
static std::string decoded(const std::string &s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '&') {
            static const struct { const char *name; char c; } names[] = {{"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
            bool hit = false;
            for (const auto &n : names)
                if (s.compare(i, strlen(n.name), n.name) == 0) { out += n.c; i += strlen(n.name) - 1; hit = true; break; }
            if (hit) continue;
        }
        out += s[i];
    }
    return out;
}
// "mpd:Period" -> "Period"
static std::string local(const std::string &name) {
    const size_t at = name.find(':');
    return at == std::string::npos ? name : name.substr(at + 1);
}
static Node parseXml(const std::string &xml) {
    Node root;
    std::vector<Node *> stack = {&root};
    size_t count = 0;
    for (size_t i = 0; i < xml.size() && count < 30000;) {
        if (xml[i] != '<') {
            const size_t end = xml.find('<', i);
            const std::string piece = xml.substr(i, end == std::string::npos ? std::string::npos : end - i);
            if (piece.find_first_not_of(" \t\r\n") != std::string::npos) stack.back()->text += decoded(piece);
            i = end == std::string::npos ? xml.size() : end;
            continue;
        }
        if (xml.compare(i, 4, "<!--") == 0) { const size_t e = xml.find("-->", i); i = e == std::string::npos ? xml.size() : e + 3; continue; }
        if (xml.compare(i, 9, "<![CDATA[") == 0) {
            const size_t e = xml.find("]]>", i);
            stack.back()->text += xml.substr(i + 9, (e == std::string::npos ? xml.size() : e) - i - 9);
            i = e == std::string::npos ? xml.size() : e + 3;
            continue;
        }
        size_t end = i + 1;
        for (char quote = 0; end < xml.size(); end++) {
            if (quote) { if (xml[end] == quote) quote = 0; }
            else if (xml[end] == '"' || xml[end] == '\'') quote = xml[end];
            else if (xml[end] == '>') break;
        }
        if (end >= xml.size()) break;
        const std::string tag = xml.substr(i + 1, end - i - 1);
        i = end + 1;
        if (tag.empty() || tag[0] == '?' || tag[0] == '!') continue;
        if (tag[0] == '/') { if (stack.size() > 1) stack.pop_back(); continue; }
        size_t at = tag.find_first_of(" \t\r\n/");
        Node node;
        node.name = local(tag.substr(0, at));
        while (at != std::string::npos && at < tag.size()) {
            const size_t eq = tag.find('=', at);
            if (eq == std::string::npos) break;
            size_t a = tag.find_first_not_of(" \t\r\n/", at);
            std::string key = tag.substr(a, eq - a);
            while (!key.empty() && isspace((unsigned char) key.back())) key.pop_back();
            size_t q = tag.find_first_of("\"'", eq);
            if (q == std::string::npos) break;
            const size_t close = tag.find(tag[q], q + 1);
            if (close == std::string::npos) break;
            node.attributes[local(key)] = decoded(tag.substr(q + 1, close - q - 1));
            at = close + 1;
        }
        count++;
        // les enfants d'un noeud peuvent deplacer ses freres en memoire, jamais ses ancetres encore ouverts
        stack.back()->children.push_back(node);
        if (tag.back() != '/' && stack.size() < 64) stack.push_back(&stack.back()->children.back());
    }
    return root;
}

// "PT1H2M3.5S" -> secondes
static double seconds(const std::string &iso) {
    double total = 0, value = 0;
    bool time = false, digits = false;
    const char *p = iso.c_str();
    while (*p) {
        if (isdigit((unsigned char) *p) || *p == '.') {
            char *end = nullptr;
            value = strtod(p, &end);
            p = end > p ? end : p + 1; // un "." seul n'est pas un nombre
            digits = true;
            continue;
        }
        if (*p == 'T') time = true;
        else if (digits) {
            if (*p == 'D') total += value * 86400;
            else if (*p == 'H') total += value * 3600;
            else if (*p == 'M') total += value * (time ? 60 : 30 * 86400);
            else if (*p == 'S') total += value;
            digits = false;
        }
        p++;
    }
    return total;
}
// "2026-01-02T03:04:05Z" -> secondes depuis 1970 (UTC)
static double date(const std::string &iso) {
    int y = 0, mo = 0, d = 0, h = 0, mi = 0;
    double s = 0;
    if (sscanf(iso.c_str(), "%d-%d-%dT%d:%d:%lf", &y, &mo, &d, &h, &mi, &s) < 3) return 0;
    y -= mo <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
    const long long doy = (153 * (mo + (mo > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return (double) (era * 146097 + doe - 719468) * 86400 + h * 3600 + mi * 60 + s;
}

// $RepresentationID$, $Number%05d$, $Time$, $Bandwidth$, $$
static std::string expand(const std::string &pattern, const std::string &id, long bandwidth, long long number, long long time) {
    std::string out;
    for (size_t i = 0; i < pattern.size(); i++) {
        if (pattern[i] != '$') { out += pattern[i]; continue; }
        const size_t end = pattern.find('$', i + 1);
        if (end == std::string::npos) { out += pattern.substr(i); break; }
        std::string name = pattern.substr(i + 1, end - i - 1);
        int width = 0;
        const size_t percent = name.find('%');
        if (percent != std::string::npos) {
            width = std::min(20, atoi(name.c_str() + percent + 1));
            name = name.substr(0, percent);
        }
        std::string value;
        if (name.empty()) value = "$";
        else if (name == "RepresentationID") value = id;
        else if (name == "Number") value = std::to_string(number);
        else if (name == "Time") value = std::to_string(time);
        else if (name == "Bandwidth") value = std::to_string(bandwidth);
        while ((int) value.size() < width) value.insert(0, "0");
        out += value;
        i = end;
    }
    return out;
}

static bool range(const std::string &text, Piece &p) {
    const size_t dash = text.find('-');
    if (dash == std::string::npos) return false;
    p.from = strtoull(text.c_str(), nullptr, 10);
    p.to = strtoull(text.c_str() + dash + 1, nullptr, 10);
    p.ranged = p.to >= p.from;
    return p.ranged;
}

// La qualite a lire parmi celles d'un ensemble : attributs de l'ensemble puis de la representation
struct Candidate { const Node *set, *rep; std::string codecs, mime; int width, height; long bandwidth; bool locked; };

static const size_t MAX_PIECES = 6000;

// Remplit "r" avec les morceaux de la representation choisie
static void build(const Candidate &c, const Node &period, const std::string &base, double duration, const Node &mpd, bool live,
                  double periodStart, double now, const Resolver &resolve, Rendition &r) {
    r.codecs = c.codecs;
    r.width = c.width;
    r.height = c.height;
    r.bandwidth = c.bandwidth;
    const std::string id = c.rep->get("id");
    // SegmentTemplate et SegmentList heritent d'un niveau a l'autre : le plus precis gagne
    std::map<std::string, std::string> settings;
    const Node *timeline = nullptr, *list = nullptr, *single = nullptr, *initialization = nullptr;
    bool templated = false;
    for (const Node *level : {&period, c.set, c.rep})
        for (const char *kind : {"SegmentBase", "SegmentList", "SegmentTemplate"}) {
            const Node *n = level->first(kind);
            if (!n) continue;
            for (const auto &a : n->attributes) settings[a.first] = a.second;
            if (const Node *t = n->first("SegmentTimeline")) timeline = t;
            if (const Node *i = n->first("Initialization")) initialization = i;
            if (!strcmp(kind, "SegmentTemplate")) templated = true;
            else if (!strcmp(kind, "SegmentList")) list = n;
            else single = n;
        }
    auto number = [&](const char *key, double fallback) {
        const auto found = settings.find(key);
        return found == settings.end() ? fallback : atof(found->second.c_str());
    };
    const double scale = std::max(1.0, number("timescale", 1)), length = number("duration", 0);
    const long long start = (long long) number("startNumber", 1);
    if (templated) {
        const std::string media = settings["media"], init = settings["initialization"];
        if (media.empty()) return;
        if (!init.empty()) r.init.url = resolve(base, expand(init, id, c.bandwidth, 0, 0));
        else if (initialization && !initialization->get("sourceURL").empty()) r.init.url = resolve(base, initialization->get("sourceURL"));
        auto add = [&](long long n, long long t) {
            if (r.pieces.size() >= MAX_PIECES) return;
            Piece p;
            p.url = resolve(base, expand(media, id, c.bandwidth, n, t));
            p.number = live && timeline ? t : n;
            r.pieces.push_back(p);
        };
        if (timeline) {
            long long t = 0, n = start;
            for (size_t i = 0; i < timeline->children.size(); i++) {
                const Node &s = timeline->children[i];
                if (s.name != "S") continue;
                if (!s.get("t").empty()) t = atoll(s.get("t").c_str());
                const long long d = atoll(s.get("d").c_str());
                long long repeat = atoll(s.get("r").c_str());
                if (d <= 0) continue;
                if (repeat < 0) { // jusqu'au morceau suivant, ou a la fin
                    const long long until = i + 1 < timeline->children.size() && !timeline->children[i + 1].get("t").empty()
                        ? atoll(timeline->children[i + 1].get("t").c_str()) : (long long) (duration * scale);
                    repeat = std::max(0LL, (until - t + d - 1) / d - 1);
                }
                for (long long k = 0; k <= repeat && r.pieces.size() < MAX_PIECES; k++, t += d) add(n++, t);
            }
        } else if (length > 0) {
            long long first = 0, count = (long long) std::ceil(duration * scale / length - 1e-6);
            if (live) { // les derniers morceaux deja produits
                const double since = now - date(mpd.get("availabilityStartTime")) - periodStart;
                const long long last = (long long) (since * scale / length) - 1;
                first = std::max(0LL, last - 3);
                count = last + 1;
            }
            for (long long k = first; k < count && r.pieces.size() < MAX_PIECES; k++) add(start + k, (long long) (k * length));
        }
    } else if (list) {
        if (initialization) {
            r.init.url = resolve(base, initialization->get("sourceURL"));
            if (r.init.url.empty()) r.init.url = base;
            range(initialization->get("range"), r.init);
        }
        long long n = start;
        for (const Node &s : list->children) {
            if (s.name != "SegmentURL" || r.pieces.size() >= MAX_PIECES) continue;
            Piece p;
            p.url = s.get("media").empty() ? base : resolve(base, s.get("media"));
            range(s.get("mediaRange"), p);
            p.number = n++;
            r.pieces.push_back(p);
        }
    } else if (single) { // un seul fichier : son index dit ou sont les morceaux
        r.init.url = r.index.url = base;
        if (!initialization || !range(initialization->get("range"), r.init) || !range(settings["indexRange"], r.index)) return;
        r.indexed = true;
    }
    r.found = !r.init.url.empty() && (r.indexed || !r.pieces.empty());
}

// "manifest" : adresse du .mpd ; "now" : heure actuelle (pour les directs)
static Plan parse(const std::string &xml, const std::string &manifest, const Resolver &resolve, double now = (double) time(nullptr)) {
    Plan plan;
    const Node document = parseXml(xml);
    const Node *mpd = document.first("MPD");
    if (!mpd) return plan;
    plan.live = mpd->get("type") == "dynamic";
    plan.refresh = std::max(2.0, seconds(mpd->get("minimumUpdatePeriod")));
    auto based = [&](const std::string &from, const Node &n) {
        const Node *b = n.first("BaseURL");
        if (!b || b->text.empty()) return from;
        std::string text = b->text;
        while (!text.empty() && isspace((unsigned char) text.back())) text.pop_back();
        while (!text.empty() && isspace((unsigned char) text[0])) text.erase(0, 1);
        return resolve(from, text);
    };
    const double total = seconds(mpd->get("mediaPresentationDuration"));
    // plusieurs periodes (publicites, chapitres) : on lit la plus longue ; en direct, la derniere
    std::vector<const Node *> periods;
    for (const Node &n : mpd->children)
        if (n.name == "Period") periods.push_back(&n);
    if (periods.empty()) return plan;
    size_t chosen = 0;
    double chosenStart = 0, chosenLength = 0, running = 0;
    for (size_t i = 0; i < periods.size(); i++) {
        const double start = periods[i]->get("start").empty() ? running : seconds(periods[i]->get("start"));
        double length = seconds(periods[i]->get("duration"));
        if (!length) length = i + 1 < periods.size() && !periods[i + 1]->get("start").empty() ? seconds(periods[i + 1]->get("start")) - start : total - start;
        running = start + std::max(0.0, length);
        if (plan.live || length > chosenLength || i == 0) { chosen = i; chosenStart = start; chosenLength = std::max(0.0, length); }
    }
    const Node &period = *periods[chosen];
    std::vector<Candidate> videos, audios;
    bool lockedVideo = false;
    for (const Node &set : period.children) {
        if (set.name != "AdaptationSet") continue;
        for (const Node &rep : set.children) {
            if (rep.name != "Representation") continue;
            auto either = [&](const char *key) { return rep.get(key).empty() ? set.get(key) : rep.get(key); };
            Candidate c{&set, &rep, either("codecs"), either("mimeType"), atoi(either("width").c_str()), atoi(either("height").c_str()),
                        atol(rep.get("bandwidth").c_str()), set.first("ContentProtection") || rep.first("ContentProtection")};
            std::string kind = set.get("contentType");
            if (kind.empty()) kind = c.mime.substr(0, c.mime.find('/'));
            if (c.mime.find("webm") != std::string::npos) continue; // conteneur non lu
            if (kind == "video") {
                if (!c.codecs.empty() && c.codecs.compare(0, 3, "avc") != 0) continue; // HEVC, VP9, AV1
                if (c.width > 1280 || c.height > 720) continue;
                if (c.locked) { lockedVideo = true; continue; }
                videos.push_back(c);
            } else if (kind == "audio") {
                if (!c.codecs.empty() && c.codecs.compare(0, 4, "mp4a") != 0 && c.codecs != "opus" && c.codecs != "Opus") continue;
                if (!c.locked) audios.push_back(c);
            }
        }
    }
    plan.valid = true;
    plan.encrypted = videos.empty() && lockedVideo;
    // la meilleure qualite sous la limite, sinon la plus legere
    auto best = [](const std::vector<Candidate> &list, long limit) -> const Candidate * {
        const Candidate *under = nullptr, *smallest = nullptr;
        for (const Candidate &c : list) {
            if (!smallest || c.bandwidth < smallest->bandwidth) smallest = &c;
            if (c.bandwidth <= limit && (!under || c.bandwidth > under->bandwidth)) under = &c;
        }
        return under ? under : smallest;
    };
    const std::string top = based(based(manifest, *mpd), period);
    const double duration = chosenLength > 0 ? chosenLength : total;
    for (int k = 0; k < 2; k++) {
        const Candidate *c = best(k ? audios : videos, k ? 200000 : 2000000);
        if (!c) continue;
        build(*c, period, based(based(top, *c->set), *c->rep), duration, *mpd, plan.live, chosenStart, now, resolve, k ? plan.audio : plan.video);
    }
    return plan;
}
}
