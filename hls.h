// Streaming HLS : lecture des listes .m3u8 et des segments MPEG-TS en H.264 (les segments fMP4 sont lus par fmp4.h).
// Aucune dependance a la console : teste sur PC par tests/hls-test.cpp.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <string>
#include <utility>
#include <vector>

namespace hls {

struct Variant { std::string url, codecs, audio; int width = 0, height = 0; long bandwidth = 0; }; // audio : groupe de son a part
// from / length : partie d'un fichier (length 0 : tout le fichier)
struct Segment { std::string url; long sequence = 0; double duration = 0; uint64_t from = 0, length = 0; };
struct Sound { std::string group, url; bool preferred = false; }; // piste son donnee a part
struct Playlist {
    bool valid = false, ended = false;
    bool encrypted = false;                     // chiffrement : non pris en charge
    bool fragmented = false;                    // segments fMP4, avec leur initialisation "map"
    Segment map;
    std::vector<Sound> sounds;
    double target = 6;
    std::vector<Variant> variants;              // liste principale : une entree par qualite
    std::vector<Segment> segments;              // liste d'une qualite
};

// "longueur a partir de debut" ; sans debut, le morceau suit le precedent
static void byterange(const std::string &text, Segment &s, uint64_t follow) {
    const size_t at = text.find('@');
    s.length = strtoull(text.c_str(), nullptr, 10);
    s.from = at == std::string::npos ? follow : strtoull(text.c_str() + at + 1, nullptr, 10);
}

// Valeur d'un attribut "NOM=valeur" ou NOM="valeur,avec,virgules"
static std::string attribute(const std::string &line, const std::string &name) {
    size_t at = line.find(':');
    while (at != std::string::npos && ++at < line.size()) {
        size_t eq = line.find('=', at);
        if (eq == std::string::npos) break;
        const std::string key = line.substr(at, eq - at);
        size_t end;
        std::string value;
        if (eq + 1 < line.size() && line[eq + 1] == '"') {
            size_t close = line.find('"', eq + 2);
            if (close == std::string::npos) break;
            value = line.substr(eq + 2, close - eq - 2);
            end = line.find(',', close);
        } else {
            end = line.find(',', eq);
            value = line.substr(eq + 1, end == std::string::npos ? std::string::npos : end - eq - 1);
        }
        if (key == name) return value;
        at = end;
    }
    return "";
}

static Playlist parse(const std::string &text) {
    Playlist p;
    Variant variant;
    bool wantVariant = false, wantSegment = false;
    double duration = 0;
    long sequence = 0;
    Segment part;      // portee du prochain morceau
    uint64_t follow = 0;
    for (size_t at = 0; at < text.size();) {
        size_t end = text.find('\n', at);
        if (end == std::string::npos) end = text.size();
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty()) continue;
        auto is = [&](const char *tag) { return line.compare(0, strlen(tag), tag) == 0; };
        if (!p.valid) { // la premiere ligne doit etre #EXTM3U (eventuellement apres un BOM)
            if (line.find("#EXTM3U") == std::string::npos) return p;
            p.valid = true;
        } else if (is("#EXT-X-STREAM-INF:")) {
            variant = Variant();
            variant.bandwidth = atol(attribute(line, "BANDWIDTH").c_str());
            variant.codecs = attribute(line, "CODECS");
            variant.audio = attribute(line, "AUDIO");
            const std::string size = attribute(line, "RESOLUTION");
            const size_t x = size.find('x');
            if (x != std::string::npos) {
                variant.width = atoi(size.c_str());
                variant.height = atoi(size.c_str() + x + 1);
            }
            wantVariant = true;
        } else if (is("#EXTINF:")) {
            duration = atof(line.c_str() + 8);
            wantSegment = true;
        } else if (is("#EXT-X-MEDIA-SEQUENCE:")) sequence = atol(line.c_str() + 22);
        else if (is("#EXT-X-TARGETDURATION:")) p.target = std::max(1.0, atof(line.c_str() + 22));
        else if (is("#EXT-X-ENDLIST")) p.ended = true;
        else if (is("#EXT-X-KEY:")) { if (attribute(line, "METHOD") != "NONE") p.encrypted = true; }
        else if (is("#EXT-X-MAP:")) {
            p.fragmented = true;
            p.map.url = attribute(line, "URI");
            byterange(attribute(line, "BYTERANGE"), p.map, 0);
        } else if (is("#EXT-X-BYTERANGE:")) byterange(line.substr(17), part, follow);
        else if (is("#EXT-X-MEDIA:")) {
            if (attribute(line, "TYPE") == "AUDIO" && !attribute(line, "URI").empty() && p.sounds.size() < 40)
                p.sounds.push_back({attribute(line, "GROUP-ID"), attribute(line, "URI"), attribute(line, "DEFAULT") == "YES"});
        }
        else if (line[0] != '#') {
            if (wantVariant) {
                variant.url = line;
                p.variants.push_back(variant);
            } else if (wantSegment && p.segments.size() < 20000) {
                Segment s;
                s.url = line;
                s.sequence = sequence++;
                s.duration = duration;
                s.from = part.from;
                s.length = part.length;
                follow = part.length ? part.from + part.length : 0;
                p.segments.push_back(s);
            }
            wantVariant = wantSegment = false;
            part = Segment();
        }
    }
    return p;
}

// Qualite a lire : H.264, 720p au plus, la meilleure sous 1,5 Mbit/s (sinon la plus legere). -1 : aucune.
static int choose(const std::vector<Variant> &v, bool anySound = false) {
    int best = -1, smallest = -1;
    for (int i = 0; i < (int) v.size(); i++) {
        if (v[i].height > 720 || v[i].width > 1280) continue;
        if (!v[i].codecs.empty() && v[i].codecs.find("avc1") == std::string::npos) continue; // son seul, HEVC...
        // le son Dolby (AC-3, EC-3) n'est pas lu : une autre variante d'abord
        if (!anySound && (v[i].codecs.find("ac-3") != std::string::npos || v[i].codecs.find("ec-3") != std::string::npos)) continue;
        if (smallest < 0 || v[i].bandwidth < v[smallest].bandwidth) smallest = i;
        if (v[i].bandwidth <= 1500000 && (best < 0 || v[i].bandwidth > v[best].bandwidth)) best = i;
    }
    if (best >= 0 || smallest >= 0) return best >= 0 ? best : smallest;
    return anySound ? -1 : choose(v, true); // que du Dolby : image sans son
}

struct Unit { std::vector<uint8_t> data; double time = 0; }; // une image au format "Annex B"

// Extrait la video H.264 d'un flux MPEG-TS donne par morceaux.
// Les images sont separees par le marqueur AUD (NAL 9) : un paquet PES ne commence pas forcement sur une image.
class TsDemux {
    std::vector<uint8_t> rest, es; // octets TS incomplets ; video pas encore decoupee
    std::deque<std::pair<size_t, double>> marks; // position dans "es" d'un PES date, et son heure
    size_t scanned = 0;
    int pmtPid = -1, videoPid = -1;
    int audioPid = -1;
    std::vector<uint8_t> aac; // son pas encore decoupe en trames ADTS
    size_t stampedAt = 0;     // position dans "aac" de la trame qui porte "stampedTime"
    double stampedTime = -1, nextAudio = -1;
    int delimited = -1; // -1 : pas encore su ; 0 : pas d'AUD, une image par PES ; 1 : AUD
    double offset = 0, lastDts = 0, lastTime = -1;
    bool started = false;

    static double stamp(const uint8_t *p) {
        const uint64_t v = (uint64_t) (p[0] & 0x0e) << 29 | (uint64_t) p[1] << 22 | (uint64_t) (p[2] & 0xfe) << 14 |
                           (uint64_t) p[3] << 7 | p[4] >> 1;
        return v / 90000.0;
    }
    // position du prochain AUD a partir de "from" (zero de tete compris), ou npos
    size_t delimiter(size_t from) const {
        for (size_t i = from; i + 3 < es.size(); i++)
            if (es[i] == 0 && es[i + 1] == 0 && es[i + 2] == 1 && (es[i + 3] & 0x1f) == 9)
                return i > 0 && es[i - 1] == 0 ? i - 1 : i;
        return std::string::npos;
    }
    // sort les "n" premiers octets comme une image
    void emit(size_t n, std::deque<Unit> &out) {
        if (n == 0) return;
        double time = lastTime < 0 ? 0 : lastTime + 1.0 / 30;
        while (!marks.empty() && marks.front().first <= 3) { // l'image commence dans ce PES
            time = marks.front().second;
            marks.pop_front();
        }
        Unit u;
        u.data.assign(es.begin(), es.begin() + n);
        u.time = lastTime = time;
        out.push_back(std::move(u));
        es.erase(es.begin(), es.begin() + n);
        for (auto &m : marks) m.first = m.first > n ? m.first - n : 0;
        scanned = 0;
    }
    void split(std::deque<Unit> &out) {
        if (delimited != 1) return;
        for (;;) {
            const size_t at = delimiter(std::max<size_t>(scanned, 3)); // pas celui qui ouvre l'image
            if (at == std::string::npos) break;
            if (at == 0) { scanned = 4; continue; }
            emit(at, out);
        }
        scanned = es.size() > 4 ? es.size() - 4 : 0;
    }
    // table des programmes : "p" pointe sur le debut de la section
    void table(const uint8_t *p, size_t len, bool map) {
        if (len < 12) return;
        size_t end = 3 + (((p[1] & 0x0f) << 8) | p[2]);
        if (end > len || end < 12) return;
        end -= 4; // controle
        if (!map) {
            for (size_t i = 8; p[0] == 0 && i + 4 <= end; i += 4)
                if (p[i] || p[i + 1]) pmtPid = ((p[i + 2] & 0x1f) << 8) | p[i + 3];
            return;
        }
        if (p[0] != 2) return;
        for (size_t i = 12 + (((p[10] & 0x0f) << 8) | p[11]); i + 5 <= end; i += 5 + (((p[i + 3] & 0x0f) << 8) | p[i + 4])) {
            const int pid = ((p[i + 1] & 0x1f) << 8) | p[i + 2];
            if (p[i] == 0x1b) videoPid = pid;          // H.264
            else if (p[i] == 0x24) unsupported = true; // HEVC
            else if (p[i] == 0x0f && audioPid < 0) audioPid = pid; // AAC (ADTS)
        }
    }
    // le son : un PES contient plusieurs trames ADTS, et une trame peut continuer dans le PES suivant
    void sound(const uint8_t *d, size_t n, bool start) {
        if (start) {
            if (n < 9 || d[0] || d[1] || d[2] != 1 || (size_t) 9 + d[8] > n) return;
            if (started && (d[7] & 0x80) && n >= 14) {
                stampedTime = stamp(d + 9) + offset;
                stampedAt = aac.size();
            }
            const size_t header = 9 + d[8];
            d += header;
            n -= header;
        }
        aac.insert(aac.end(), d, d + n);
        static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
        size_t at = 0;
        while (aac.size() - at >= 7) {
            const uint8_t *h = aac.data() + at;
            const size_t len = (size_t) (h[3] & 3) << 11 | (size_t) h[4] << 3 | h[5] >> 5;
            const int rate = (h[2] >> 2) & 15;
            if (h[0] != 0xff || (h[1] & 0xf6) != 0xf0 || len < 7 || rate > 12) { at++; continue; } // resynchronisation
            if (aac.size() - at < len) break;
            if (stampedTime >= 0 && at >= stampedAt) {
                nextAudio = stampedTime;
                stampedTime = -1;
            }
            if (nextAudio >= 0 && audio.size() < 3000) {
                Unit u;
                u.data.assign(h, h + len);
                u.time = nextAudio;
                audio.push_back(std::move(u));
                nextAudio += 1024.0 / rates[rate];
            }
            at += len;
        }
        aac.erase(aac.begin(), aac.begin() + at);
        stampedAt = stampedAt > at ? stampedAt - at : 0;
    }
    void packet(const uint8_t *p, std::deque<Unit> &out) {
        const int pid = ((p[1] & 0x1f) << 8) | p[2];
        const bool start = p[1] & 0x40;
        size_t at = 4;
        if (p[3] & 0x20) at += 1 + p[4];
        if (!(p[3] & 0x10) || at >= 188) return;
        const uint8_t *d = p + at;
        size_t n = 188 - at;
        if (pid == 0 || pid == pmtPid) {
            if (!start || (size_t) d[0] + 1 >= n) return;
            table(d + 1 + d[0], n - 1 - d[0], pid != 0);
            return;
        }
        if (pid == audioPid) { sound(d, n, start); return; }
        if (pid != videoPid) return;
        if (start) {
            if (n < 9 || d[0] || d[1] || d[2] != 1) return;
            const size_t header = 9 + d[8];
            if (header > n) return;
            if (delimited < 0 && !es.empty()) delimited = delimiter(0) != std::string::npos;
            if (delimited == 0) emit(es.size(), out); // le PES precedent etait une image
            if ((d[7] & 0x80) && n >= 14) {
                const double shown = stamp(d + 9), decoded = (d[7] & 0x40) && n >= 19 ? stamp(d + 14) : shown;
                // les horloges repartent de zero a chaque coupure : on garde un temps continu
                if (!started) offset = -decoded;
                else if (decoded + offset < lastDts - 1 || decoded + offset > lastDts + 10) offset = lastDts + 0.04 - decoded;
                started = true;
                lastDts = decoded + offset;
                marks.push_back({es.size(), shown + offset});
            }
            d += header;
            n -= header;
        }
        if (!started) return;
        if (es.size() + n > 3 * 1024 * 1024) { es.clear(); marks.clear(); scanned = 0; } // flux aberrant
        es.insert(es.end(), d, d + n);
        split(out);
    }

public:
    bool unsupported = false;
    std::deque<Unit> audio; // trames AAC, dans l'ordre

    void feed(const uint8_t *data, size_t len, std::deque<Unit> &out) {
        rest.insert(rest.end(), data, data + len);
        size_t at = 0;
        while (rest.size() - at >= 188) {
            if (rest[at] != 0x47) { at++; continue; } // resynchronisation
            packet(rest.data() + at, out);
            at += 188;
        }
        rest.erase(rest.begin(), rest.begin() + at);
    }
    // fin d'un segment : la derniere image est complete
    void flush(std::deque<Unit> &out) {
        split(out);
        emit(es.size(), out);
        marks.clear();
        rest.clear();
        aac.clear();
        stampedTime = -1;
    }
};

struct Sps { int width = 0, height = 0, profile = 0, level = 0; };

// Lit le premier SPS d'une image : le decodeur a besoin de la taille et du niveau avant de commencer
static bool readSps(const std::vector<uint8_t> &au, Sps &out) {
    size_t at = 0;
    for (; at + 4 < au.size(); at++)
        if (au[at] == 0 && au[at + 1] == 0 && au[at + 2] == 1 && (au[at + 3] & 0x1f) == 7) break;
    if (at + 4 >= au.size()) return false;
    std::vector<uint8_t> raw; // sans les octets d'echappement 00 00 03
    for (size_t i = at + 4; i < au.size() && raw.size() < 1024; i++) {
        if (i + 2 < au.size() && au[i] == 0 && au[i + 1] == 0 && au[i + 2] <= 1) break;
        if (au[i] == 3 && i >= at + 6 && au[i - 1] == 0 && au[i - 2] == 0) continue;
        raw.push_back(au[i]);
    }
    size_t bit = 0;
    bool bad = false;
    auto u = [&](int n) {
        uint32_t v = 0;
        while (n--) {
            if (bit >= raw.size() * 8) { bad = true; return 0u; }
            v = v << 1 | ((raw[bit / 8] >> (7 - bit % 8)) & 1);
            bit++;
        }
        return v;
    };
    auto ue = [&]() {
        int zeros = 0;
        while (!bad && zeros < 31 && u(1) == 0) zeros++;
        return (1u << zeros) - 1 + u(zeros);
    };
    auto se = [&]() { const uint32_t v = ue(); return v & 1 ? (int) ((v + 1) / 2) : -(int) (v / 2); };
    out.profile = u(8);
    u(8);
    out.level = u(8);
    ue();
    uint32_t chroma = 1;
    const int p = out.profile;
    if (p == 100 || p == 110 || p == 122 || p == 244 || p == 44 || p == 83 || p == 86 || p == 118 || p == 128 ||
        p == 138 || p == 139 || p == 134 || p == 135) {
        chroma = ue();
        if (chroma == 3) u(1);
        ue();
        ue();
        u(1);
        if (u(1))
            for (int i = 0; i < (chroma == 3 ? 12 : 8) && !bad; i++) {
                if (!u(1)) continue;
                int last = 8, next = 8;
                for (int j = 0; j < (i < 6 ? 16 : 64) && !bad; j++) {
                    if (next) next = (last + se() + 256) % 256;
                    if (next) last = next;
                }
            }
    }
    ue();
    const uint32_t order = ue();
    if (order == 0) ue();
    else if (order == 1) {
        u(1);
        se();
        se();
        for (uint32_t i = ue(); i && !bad && i <= 256; i--) se();
    }
    ue();
    u(1);
    const uint32_t mbWide = ue() + 1, mapHigh = ue() + 1, frames = u(1);
    if (!frames) u(1);
    u(1);
    uint32_t left = 0, right = 0, top = 0, bottom = 0;
    if (u(1)) { left = ue(); right = ue(); top = ue(); bottom = ue(); }
    if (bad || mbWide > 512 || mapHigh > 512) return false;
    const int cropX = chroma == 1 || chroma == 2 ? 2 : 1, cropY = (chroma == 1 ? 2 : 1) * (2 - frames);
    out.width = (int) (mbWide * 16) - (int) (left + right) * cropX;
    out.height = (int) ((2 - frames) * mapHigh * 16) - (int) (top + bottom) * cropY;
    return out.width > 0 && out.height > 0;
}
}
