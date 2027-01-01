// Conteneurs audio : pages Ogg (Opus, Vorbis), reconnaissance du format, en-tetes attendus par les decodeurs.
// Aucune dependance a la console : teste sur PC par tests/ogg-test.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#include <deque>
#include <string>

namespace ogg {

enum Format { UNKNOWN, OGG, MP3, AAC, MP4 };

// Taille de l'etiquette ID3v2 en tete de fichier (0 : aucune)
static size_t id3(const std::string &d) {
    if (d.size() < 10 || d.compare(0, 3, "ID3") != 0) return 0;
    size_t n = 0;
    for (int i = 6; i < 10; i++) n = n << 7 | (d[i] & 0x7f);
    return n + 10 + ((d[5] & 0x10) ? 10 : 0);
}

// Il faut au moins 12 octets apres l'etiquette ID3
static Format format(const std::string &d) {
    if (d.size() >= 4 && d.compare(0, 4, "OggS") == 0) return OGG;
    if (d.size() >= 8 && d.compare(4, 4, "ftyp") == 0) return MP4;
    const size_t at = id3(d);
    if (at + 2 > d.size()) return at ? MP3 : UNKNOWN;
    const uint8_t a = d[at], b = d[at + 1];
    if (a == 0xff && (b & 0xf6) == 0xf0) return AAC;          // trames ADTS
    if (a == 0xff && (b & 0xe0) == 0xe0 && (b & 0x06)) return MP3;
    return at ? MP3 : UNKNOWN;
}

// Decoupe les pages Ogg en paquets. read() peut etre rappele quand "data" a grandi.
struct Reader {
    std::deque<std::string> packets; // paquets complets du flux audio, dans l'ordre
    size_t at = 0;
    uint32_t serial = 0;
    bool chosen = false, ended = false;
    std::string partial;

    void read(const std::string &data) {
        while (!ended && at + 27 <= data.size()) {
            if (data.compare(at, 4, "OggS") != 0) { // octets perdus : page suivante
                const size_t next = data.find("OggS", at + 1);
                if (next == std::string::npos) { at = data.size() - 3; return; }
                at = next;
                partial.clear();
                continue;
            }
            const uint8_t *p = (const uint8_t *) data.data() + at;
            const size_t count = p[26];
            if (at + 27 + count > data.size()) return;
            size_t body = 0;
            for (size_t i = 0; i < count; i++) body += p[27 + i];
            if (at + 27 + count + body > data.size()) return;
            const uint32_t id = p[14] | p[15] << 8 | p[16] << 16 | (uint32_t) p[17] << 24;
            const size_t from = at + 27 + count;
            // le flux retenu est le premier qui commence par un en-tete Opus ou Vorbis
            if (!chosen && (p[5] & 2) && (data.compare(from, 8, "OpusHead") == 0 || data.compare(from, 7, "\x01vorbis") == 0)) {
                chosen = true;
                serial = id;
            }
            if (chosen && id == serial) {
                if (!(p[5] & 1)) partial.clear(); // la page ne continue pas un paquet
                size_t offset = from;
                for (size_t i = 0; i < count; i++) {
                    partial.append(data, offset, p[27 + i]);
                    offset += p[27 + i];
                    if (partial.size() > 1024 * 1024) partial.clear();
                    if (p[27 + i] < 255) {
                        if (!partial.empty()) packets.push_back(partial);
                        partial.clear();
                    }
                }
                if (p[5] & 4) ended = true;
            }
            at = from + body;
        }
    }
};

// Les trois en-tetes Vorbis reunis comme le decodeur les attend
static std::string vorbisSetup(const std::string &one, const std::string &two, const std::string &three) {
    std::string out(1, (char) 2);
    for (const std::string *h : {&one, &two}) {
        size_t n = h->size();
        for (; n >= 255; n -= 255) out += (char) 255;
        out += (char) n;
    }
    return out + one + two + three;
}

// Boite "dOps" d'un MP4 -> en-tete "OpusHead" (les nombres changent de sens)
static std::string opusHead(const uint8_t *d, size_t len) {
    if (len < 11 || d[0] != 0) return "";
    std::string out = "OpusHead";
    out += (char) 1;
    out += (char) d[1];                                   // voies
    out += (char) d[3]; out += (char) d[2];               // echantillons a ignorer
    for (int i = 7; i >= 4; i--) out += (char) d[i];      // frequence d'origine
    out += (char) d[9]; out += (char) d[8];               // gain
    out += (char) d[10];                                  // disposition des voies
    if (d[10]) {
        if (len < 13 + (size_t) d[1]) return "";
        out.append((const char *) d + 11, 2 + d[1]);
    }
    return out;
}
}
