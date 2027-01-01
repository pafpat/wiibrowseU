// Media Source : la page remet elle-meme les morceaux fMP4 de sa video (lecteurs en JavaScript).
// Ils sont decoupes ici en images et en trames de son, que le lecteur consomme. Sans dependance a la console.
#pragma once
#include <cstdlib>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <vector>
#include "fmp4.h"

namespace mse {

struct Unit { std::vector<uint8_t> data; double time; };
struct Buffer {                // un SourceBuffer de la page
    std::string pending;       // octets recus qui ne font pas encore une boite entiere
    std::string moof;          // en attente de son "mdat"
    fmp4::Init init;
    std::vector<uint64_t> clock;
    double start = -1, end = 0;
    double offset = 0;         // timestampOffset
};
struct State {
    std::mutex lock;           // le decodeur lit les files depuis son fil
    std::vector<Buffer> buffers;
    std::deque<Unit> pictures, voices;
    fmp4::Track picture, voice; // codec NONE tant qu'on ne les connait pas
    size_t bytes = 0;           // en attente de lecture
    bool ended = false, encrypted = false;
    int generation = 0;         // change a chaque nouvelle video de la page
};
static State state;
static bool trial = false; // YouTube a l'essai (onglet Testeur)
static const char *APP_PAGE = "https://wwwiiu.18112012.xyz/"; // comment l'application se presente au lecteur
static const size_t LIMIT = 24 * 1024 * 1024;

static void reset() {
    std::lock_guard<std::mutex> held(state.lock);
    state.buffers.clear();
    state.pictures.clear();
    state.voices.clear();
    state.picture = fmp4::Track();
    state.voice = fmp4::Track();
    state.bytes = 0;
    state.ended = state.encrypted = false;
    state.generation++;
}
// "video/mp4; codecs=\"avc1.4d401f\"" : seulement ce que le decodeur sait lire
static bool supported(const std::string &type) {
    if (type.compare(0, 9, "video/mp4") != 0 && type.compare(0, 9, "audio/mp4") != 0) return false;
    // le decodeur de la console s'arrete a 720p ; au-dela de 30 images par seconde il ne suit pas
    auto number = [&](const char *name) { const size_t n = type.find(name); return n == std::string::npos ? 0 : atoi(type.c_str() + n + strlen(name)); };
    if (number("width=") > 1280 || number("height=") > 720 || number("framerate=") > 30) return false;
    size_t at = type.find("codecs=");
    if (at == std::string::npos) return true;
    at += 7;
    while (at < type.size()) {
        while (at < type.size() && (type[at] == '"' || type[at] == '\'' || type[at] == ' ' || type[at] == ',')) at++;
        if (at >= type.size() || type[at] == ';') break;
        const std::string codec = type.substr(at, type.find_first_of(",\"';", at) - at);
        if (codec.compare(0, 4, "avc1") != 0 && codec.compare(0, 4, "avc3") != 0 && codec.compare(0, 4, "mp4a") != 0 && codec != "opus") return false;
        at += codec.size();
    }
    return true;
}
static int add() {
    std::lock_guard<std::mutex> held(state.lock);
    if (state.buffers.size() >= 4) return 0;
    state.buffers.emplace_back();
    return (int) state.buffers.size();
}

static void media(Buffer &b, const std::string &segment) {
    b.clock.resize(b.init.tracks.size(), 0);
    for (size_t i = 0; i < b.init.tracks.size(); i++) {
        const fmp4::Track &t = b.init.tracks[i];
        std::vector<fmp4::Sample> samples;
        fmp4::fragment(segment, t, samples, b.clock[i]);
        for (const fmp4::Sample &s : samples) {
            if (state.bytes > LIMIT) return;
            const uint8_t *raw = (const uint8_t *) segment.data() + s.offset;
            Unit u;
            u.time = s.time + b.offset;
            if (t.video) fmp4::annexB(raw, s.size, t, s.key, u.data);
            else u.data.assign(raw, raw + s.size);
            state.bytes += u.data.size();
            if (b.start < 0) b.start = u.time;
            if (u.time > b.end) b.end = u.time;
            (t.video ? state.pictures : state.voices).push_back(std::move(u));
        }
    }
}
// appendBuffer : les morceaux peuvent etre coupes n'importe ou
static bool append(int id, const std::string &data) {
    std::lock_guard<std::mutex> held(state.lock);
    if (id < 1 || id > (int) state.buffers.size()) return false;
    Buffer &b = state.buffers[id - 1];
    if (b.pending.size() + data.size() > LIMIT) { b.pending.clear(); return false; }
    b.pending += data;
    size_t at = 0;
    while (at + 8 <= b.pending.size()) {
        const uint8_t *p = (const uint8_t *) b.pending.data() + at;
        uint64_t size = fmp4::be32(p);
        if (size == 1) {
            if (at + 16 > b.pending.size()) break;
            size = fmp4::be64(p + 8);
        }
        if (size < 8 || size > LIMIT) { b.pending.clear(); b.moof.clear(); return false; }
        if (size > b.pending.size() - at) break;
        const std::string box = b.pending.substr(at, size), name = box.substr(4, 4);
        at += size;
        if (name == "moov") {
            fmp4::Init init;
            if (!fmp4::init(box, init)) { b.pending.clear(); b.moof.clear(); return false; }
            if (init.encrypted) { state.encrypted = true; b.pending.clear(); b.moof.clear(); return false; } // DRM : refuse
            b.init = init;
            b.clock.assign(init.tracks.size(), 0);
            for (const fmp4::Track &t : init.tracks) (t.video ? state.picture : state.voice) = t;
        } else if (name == "moof") b.moof = box;
        else if (name == "mdat" && !b.moof.empty()) {
            media(b, b.moof + box);
            b.moof.clear();
        }
    }
    b.pending.erase(0, at);
    return true;
}
// ce qui est disponible pour ce tampon : [debut, fin] en secondes ; false : rien
static bool range(int id, double &start, double &end) {
    std::lock_guard<std::mutex> held(state.lock);
    if (id < 1 || id > (int) state.buffers.size() || state.buffers[id - 1].start < 0) return false;
    start = state.buffers[id - 1].start;
    end = state.buffers[id - 1].end;
    return true;
}
static void offset(int id, double seconds) {
    std::lock_guard<std::mutex> held(state.lock);
    if (id >= 1 && id <= (int) state.buffers.size()) state.buffers[id - 1].offset = seconds;
}
static bool take(std::deque<Unit> &queue, std::vector<uint8_t> &data, double &time) {
    std::lock_guard<std::mutex> held(state.lock);
    if (queue.empty()) return false;
    state.bytes -= queue.front().data.size();
    data.swap(queue.front().data);
    time = queue.front().time;
    queue.pop_front();
    return true;
}
}
