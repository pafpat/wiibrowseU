// MP4 fragmente (DASH, HLS "CMAF") : segment d'initialisation, fragments moof/mdat et index sidx.
// Aucune dependance a la console : teste sur PC par tests/stream-test.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include "ogg.h"

namespace fmp4 {

enum Codec { NONE, H264, AAC, MP3, OPUS };

struct Track {
    int id = 0;
    bool video = false;
    Codec codec = NONE;
    uint32_t timescale = 0;
    std::string setup; // video : SPS et PPS au format "Annex B" ; son : configuration du decodeur
    int nalSize = 4, width = 0, height = 0, profile = 0, level = 0;
    uint32_t duration = 0, size = 0, flags = 0; // valeurs par defaut des images (boite trex)
};
struct Init { std::vector<Track> tracks; bool encrypted = false; };
struct Sample { size_t offset = 0, size = 0; double time = 0; bool key = false; };

static uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static uint64_t be64(const uint8_t *p) { return (uint64_t) be32(p) << 32 | be32(p + 4); }
static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

struct Box { const uint8_t *data = nullptr; size_t size = 0, start = 0, whole = 0; char name[5] = {0}; };
// La boite qui commence a "at" ; false : plus rien d'entier
static bool read(const uint8_t *p, size_t len, size_t at, Box &out) {
    if (at + 8 > len) return false;
    uint64_t size = be32(p + at);
    size_t head = 8;
    if (size == 1) {
        if (at + 16 > len) return false;
        size = be64(p + at + 8);
        head = 16;
    } else if (size == 0) size = len - at;
    if (size < head || size > len - at) return false;
    out.data = p + at + head;
    out.size = (size_t) size - head;
    out.start = at;
    out.whole = (size_t) size;
    memcpy(out.name, p + at + 4, 4);
    return true;
}
// La "skip"-ieme boite "name" parmi les enfants de "parent"
static bool child(const Box &parent, const char *name, Box &out, int skip = 0) {
    for (size_t at = 0; read(parent.data, parent.size, at, out); at += out.whole)
        if (!strcmp(out.name, name) && skip-- == 0) return true;
    return false;
}

static bool avcConfig(const Box &avcc, Track &t) {
    const uint8_t *p = avcc.data;
    if (avcc.size < 7) return false;
    t.profile = p[1];
    t.level = p[3];
    t.nalSize = (p[4] & 3) + 1;
    size_t at = 5;
    for (int set = 0; set < 2 && at < avcc.size; set++) { // SPS puis PPS
        const int count = p[at++] & (set ? 0xff : 0x1f);
        for (int i = 0; i < count && at + 2 <= avcc.size; i++) {
            const size_t n = be16(p + at);
            at += 2;
            if (at + n > avcc.size) return false;
            t.setup.append("\0\0\0\1", 4);
            t.setup.append((const char *) p + at, n);
            at += n;
        }
    }
    return !t.setup.empty();
}
// Descripteur "esds" : la configuration AAC est dans la balise 5
static bool esdsConfig(const Box &esds, Track &t) {
    const uint8_t *p = esds.data;
    bool aac = false;
    for (size_t i = 4; i + 2 <= esds.size;) {
        const int tag = p[i++];
        size_t n = 0;
        for (int k = 0; k < 4 && i < esds.size; k++) {
            n = n << 7 | (p[i] & 0x7f);
            if (!(p[i++] & 0x80)) break;
        }
        if (tag == 3) {
            if (i + 3 > esds.size) return false;
            const int flags = p[i + 2];
            i += 3 + (flags & 0x80 ? 2 : 0);
            if ((flags & 0x40) && i < esds.size) i += 1 + p[i];
            if (flags & 0x20) i += 2;
        } else if (tag == 4) {
            if (i + 13 > esds.size) return false;
            if (p[i] == 0x69 || p[i] == 0x6b) { t.codec = MP3; return true; }
            aac = p[i] == 0x40 || p[i] == 0x67;
            i += 13;
        } else if (tag == 5) {
            if (!aac || !n || i + n > esds.size) return false;
            t.codec = AAC;
            t.setup.assign((const char *) p + i, n);
            return true;
        } else i += n;
    }
    return false;
}
// Premiere description d'echantillon d'une piste
static void describe(const Box &stsd, Track &t, bool &encrypted) {
    Box entry;
    if (stsd.size < 16 || !read(stsd.data, stsd.size, 8, entry)) return;
    if (!strcmp(entry.name, "encv") || !strcmp(entry.name, "enca")) { encrypted = true; return; }
    Box inner = entry, found;
    if (t.video) {
        if ((strcmp(entry.name, "avc1") && strcmp(entry.name, "avc3")) || entry.size < 78) return;
        t.width = be16(entry.data + 24);
        t.height = be16(entry.data + 26);
        inner.data += 78;
        inner.size -= 78;
        if (child(inner, "avcC", found) && avcConfig(found, t)) t.codec = H264;
        return;
    }
    if (entry.size < 28) return;
    const int version = be16(entry.data + 8);
    const size_t skip = version == 1 ? 44 : version == 2 ? 64 : 28;
    if (entry.size < skip) return;
    inner.data += skip;
    inner.size -= skip;
    if (!strcmp(entry.name, "mp4a") && child(inner, "esds", found)) esdsConfig(found, t);
    else if (!strcmp(entry.name, "Opus") && child(inner, "dOps", found)) {
        t.setup = ogg::opusHead(found.data, found.size);
        if (!t.setup.empty()) t.codec = OPUS;
    } else if (!strcmp(entry.name, ".mp3")) t.codec = MP3;
}

// Le segment d'initialisation ("moov") : les pistes et comment les decoder
static bool init(const std::string &data, Init &out) {
    Box file;
    file.data = (const uint8_t *) data.data();
    file.size = data.size();
    Box moov, trak;
    if (!child(file, "moov", moov)) return false;
    for (int i = 0; child(moov, "trak", trak, i) && i < 16; i++) {
        Box tkhd, mdia, mdhd, hdlr, minf, stbl, stsd;
        if (!child(trak, "tkhd", tkhd) || tkhd.size < 24 || !child(trak, "mdia", mdia) || !child(mdia, "mdhd", mdhd) || mdhd.size < 24 ||
            !child(mdia, "hdlr", hdlr) || hdlr.size < 12) continue;
        const bool video = !memcmp(hdlr.data + 8, "vide", 4);
        if (!video && memcmp(hdlr.data + 8, "soun", 4)) continue;
        Track t;
        t.video = video;
        t.id = be32(tkhd.data + (tkhd.data[0] == 1 ? 20 : 12));
        t.timescale = be32(mdhd.data + (mdhd.data[0] == 1 ? 20 : 12));
        if (child(mdia, "minf", minf) && child(minf, "stbl", stbl) && child(stbl, "stsd", stsd)) describe(stsd, t, out.encrypted);
        Box mvex, trex;
        if (child(moov, "mvex", mvex))
            for (int k = 0; child(mvex, "trex", trex, k) && k < 16; k++)
                if (trex.size >= 24 && (int) be32(trex.data + 4) == t.id) {
                    t.duration = be32(trex.data + 12);
                    t.size = be32(trex.data + 16);
                    t.flags = be32(trex.data + 20);
                }
        if (t.codec != NONE && t.timescale) out.tracks.push_back(t);
    }
    Box pssh;
    if (child(moov, "pssh", pssh)) out.encrypted = true; // protection par DRM
    return !out.tracks.empty() || out.encrypted;
}

// Les echantillons d'une piste dans un segment ("moof" + "mdat"), avec leur heure d'affichage en secondes.
// "clock" suit le temps d'un fragment au suivant quand le segment ne le redit pas.
static void fragment(const std::string &data, const Track &t, std::vector<Sample> &out, uint64_t &clock) {
    Box file;
    file.data = (const uint8_t *) data.data();
    file.size = data.size();
    Box moof;
    for (int m = 0; child(file, "moof", moof, m) && m < 1000; m++) {
        Box traf;
        for (int f = 0; child(moof, "traf", traf, f) && f < 16; f++) {
            Box tfhd, tfdt, trun;
            if (!child(traf, "tfhd", tfhd) || tfhd.size < 8 || (int) be32(tfhd.data + 4) != t.id) continue;
            const uint32_t flags = be32(tfhd.data) & 0xffffff;
            uint32_t duration = t.duration, size = t.size, sampleFlags = t.flags;
            size_t at = 8, base = moof.start;
            auto take = [&](uint32_t bit, uint32_t *value, size_t width) {
                if (!(flags & bit) || at + width > tfhd.size) return;
                if (value) *value = be32(tfhd.data + at);
                at += width;
            };
            take(0x1, nullptr, 8); // position dans le fichier entier : les segments DASH comptent depuis leur "moof"
            take(0x2, nullptr, 4);
            take(0x8, &duration, 4);
            take(0x10, &size, 4);
            take(0x20, &sampleFlags, 4);
            if (child(traf, "tfdt", tfdt) && tfdt.size >= 8)
                clock = tfdt.data[0] == 1 && tfdt.size >= 12 ? be64(tfdt.data + 4) : be32(tfdt.data + 4);
            size_t next = 0; // ou commencent les donnees du "trun" suivant
            for (int r = 0; child(traf, "trun", trun, r) && r < 64; r++) {
                if (trun.size < 8) break;
                const uint32_t has = be32(trun.data) & 0xffffff, count = be32(trun.data + 4);
                const int version = trun.data[0];
                size_t p = 8;
                size_t position = next;
                if (has & 0x1) {
                    if (p + 4 > trun.size) break;
                    position = (size_t) ((int64_t) base + (int32_t) be32(trun.data + p));
                    p += 4;
                }
                uint32_t first = sampleFlags;
                if (has & 0x4) {
                    if (p + 4 > trun.size) break;
                    first = be32(trun.data + p);
                    p += 4;
                }
                for (uint32_t i = 0; i < count && i < 20000 && out.size() < 20000; i++) { // "count" vient du reseau
                    uint32_t d = duration, n = size, fl = i == 0 && (has & 0x4) ? first : sampleFlags;
                    int64_t shift = 0;
                    const size_t need = ((has & 0x100) ? 4 : 0) + ((has & 0x200) ? 4 : 0) + ((has & 0x400) ? 4 : 0) + ((has & 0x800) ? 4 : 0);
                    if (p + need > trun.size) break;
                    if (has & 0x100) { d = be32(trun.data + p); p += 4; }
                    if (has & 0x200) { n = be32(trun.data + p); p += 4; }
                    if (has & 0x400) { fl = be32(trun.data + p); p += 4; }
                    if (has & 0x800) { shift = version ? (int64_t) (int32_t) be32(trun.data + p) : (int64_t) be32(trun.data + p); p += 4; }
                    if (position <= data.size() && n <= data.size() - position && n) {
                        Sample s;
                        s.offset = position;
                        s.size = n;
                        s.time = (double) ((int64_t) clock + shift) / t.timescale;
                        s.key = !(fl & 0x10000); // "sample_is_non_sync_sample"
                        out.push_back(s);
                    }
                    position += n;
                    clock += d;
                }
                next = position;
            }
        }
    }
}

// Une image (longueurs + NAL) au format "Annex B" attendu par le decodeur
static void annexB(const uint8_t *raw, size_t size, const Track &t, bool key, std::vector<uint8_t> &unit) {
    unit.clear();
    if (key && t.setup.size() < 4096) unit.assign(t.setup.begin(), t.setup.end());
    for (size_t i = 0; i + t.nalSize <= size;) {
        size_t n = 0;
        for (int k = 0; k < t.nalSize; k++) n = n << 8 | raw[i + k];
        i += t.nalSize;
        if (n > size - i) break;
        unit.insert(unit.end(), {0, 0, 0, 1});
        unit.insert(unit.end(), raw + i, raw + i + n);
        i += n;
    }
}

struct Range { uint64_t from = 0, size = 0; double duration = 0; };
// Index "sidx" d'un fichier lu par morceaux ; "offset" : position de "data" dans le fichier
static std::vector<Range> index(const std::string &data, uint64_t offset) {
    std::vector<Range> out;
    Box file, sidx;
    file.data = (const uint8_t *) data.data();
    file.size = data.size();
    if (!child(file, "sidx", sidx) || sidx.size < 24) return out;
    const uint8_t *p = sidx.data;
    const uint32_t scale = be32(p + 8);
    size_t at = 12;
    uint64_t first;
    if (p[0] == 0) { first = be32(p + at + 4); at += 8; }
    else {
        if (sidx.size < 32) return out;
        first = be64(p + at + 8);
        at += 16;
    }
    if (at + 4 > sidx.size || !scale) return out;
    const int count = be16(p + at + 2);
    at += 4;
    uint64_t where = offset + sidx.start + sidx.whole + first;
    for (int i = 0; i < count && at + 12 <= sidx.size; i++, at += 12) {
        const uint32_t info = be32(p + at);
        if (info & 0x80000000u) return {}; // un index d'index : non pris en charge
        Range r;
        r.from = where;
        r.size = info & 0x7fffffff;
        r.duration = (double) be32(p + at + 4) / scale;
        where += r.size;
        out.push_back(r);
    }
    return out;
}
}
