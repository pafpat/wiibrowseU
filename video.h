// Lecteur video : fichiers MP4 / MOV en H.264 et flux HLS (.m3u8, experimental), decodes par la console (h264 de Cafe OS).
// Son AAC : decodeur de FFmpeg (voir sound.h et content/licenses.txt).
#include <h264/decode.h>
#include <malloc.h>
#include <cstring>
#include <functional>
#include "hls.h"
#include "fmp4.h"
#include "dash.h"
#include "mse.h"
#include "sound.h"
#include "ogg.h"

namespace video {

struct Sample { uint32_t offset, size; double time; bool key; };
struct Track {
    std::vector<Sample> samples;
    std::string header; // SPS et PPS au format "Annex B"
    int width = 0, height = 0, profile = 0, level = 0, nalSize = 4;
    std::vector<Sample> audio; // piste son (AAC, MP3 ou Opus), vide s'il n'y en a pas
    std::string audioConfig;
    AVCodecID audioCodec = AV_CODEC_ID_AAC;
};
struct Frame { double time; std::vector<uint8_t> y, uv; int pitch, width, height; };

static uint32_t be32(const uint8_t *p) { return (uint32_t) p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }
static int be16(const uint8_t *p) { return p[0] << 8 | p[1]; }

// Cherche une boite MP4 parmi les enfants ; renvoie son contenu
static bool box(const uint8_t *p, size_t len, const char *name, const uint8_t *&out, size_t &outLen, int skip = 0) {
    for (size_t i = 0; i + 8 <= len;) {
        size_t size = be32(p + i);
        if (size < 8 || size > len - i) return false;
        if (memcmp(p + i + 4, name, 4) == 0 && skip-- == 0) {
            out = p + i + 8;
            outLen = size - 8;
            return true;
        }
        i += size;
    }
    return false;
}

// Description H.264 de la piste video
static bool readVideo(const uint8_t *stbl, size_t len, Track &t) {
    const uint8_t *stsd, *avc, *avcc;
    size_t nsd, navc, navcc;
    if (!box(stbl, len, "stsd", stsd, nsd) || nsd < 16 || !box(stsd + 8, nsd - 8, "avc1", avc, navc) || navc < 86) return false;
    t.width = be16(avc + 24);
    t.height = be16(avc + 26);
    if (!box(avc + 78, navc - 78, "avcC", avcc, navcc) || navcc < 7) return false;
    t.profile = avcc[1];
    t.level = avcc[3];
    t.nalSize = (avcc[4] & 3) + 1;
    size_t at = 5;
    for (int set = 0; set < 2 && at < navcc; set++) { // SPS puis PPS
        int count = avcc[at++] & (set ? 0xff : 0x1f);
        for (int i = 0; i < count && at + 2 <= navcc; i++) {
            size_t n = be16(avcc + at);
            at += 2;
            if (at + n > navcc) return false;
            t.header.append("\0\0\0\1", 4);
            t.header.append((const char *) avcc + at, n);
            at += n;
        }
    }
    return true;
}

// Table des images d'une piste "stbl"
static bool readTable(const uint8_t *stbl, size_t len, uint32_t timescale, std::vector<Sample> &samples) {
    const uint8_t *stsz, *stsc, *stco, *stts, *ctts, *stss;
    size_t nsz, nsc, nco, nts, nct = 0, nss = 0;
    bool large = false;
    if (!box(stbl, len, "stco", stco, nco)) {
        large = true;
        if (!box(stbl, len, "co64", stco, nco)) return false;
    }
    if (!box(stbl, len, "stsz", stsz, nsz) || nsz < 12 || !box(stbl, len, "stsc", stsc, nsc) || nsc < 8 ||
        !box(stbl, len, "stts", stts, nts) || nts < 8 || nco < 8 || timescale == 0) return false;
    uint32_t fixed = be32(stsz + 4), count = be32(stsz + 8), chunks = be32(stco + 4), runs = be32(stsc + 4);
    size_t step = large ? 8 : 4;
    if (count == 0 || count > 500000 || (!fixed && (nsz - 12) / 4 < count) || (nco - 8) / step < chunks ||
        (nsc - 8) / 12 < runs || runs == 0) return false;
    samples.resize(count);
    uint32_t s = 0, run = 0;
    for (uint32_t c = 0; c < chunks && s < count; c++) {
        while (run + 1 < runs && c + 1 >= be32(stsc + 8 + (run + 1) * 12)) run++;
        uint32_t per = be32(stsc + 8 + run * 12 + 4);
        uint32_t offset = be32(stco + 8 + c * step + (large ? 4 : 0));
        for (uint32_t i = 0; i < per && s < count; i++, s++) {
            uint32_t size = fixed ? fixed : be32(stsz + 12 + s * 4);
            samples[s] = {offset, size, 0, false};
            offset += size;
        }
    }
    if (s < count) return false;
    // temps de decodage, puis decalage d'affichage
    double time = 0;
    s = 0;
    for (uint32_t i = 0; i < be32(stts + 4) && 16 + i * 8 <= nts; i++)
        for (uint32_t k = 0; k < be32(stts + 8 + i * 8) && s < count; k++, s++) {
            samples[s].time = time;
            time += (double) be32(stts + 12 + i * 8) / timescale;
        }
    if (box(stbl, len, "ctts", ctts, nct) && nct >= 8) {
        s = 0;
        for (uint32_t i = 0; i < be32(ctts + 4) && 16 + i * 8 <= nct; i++)
            for (uint32_t k = 0; k < be32(ctts + 8 + i * 8) && s < count; k++, s++)
                samples[s].time += (double) (int32_t) be32(ctts + 12 + i * 8) / timescale;
    }
    if (box(stbl, len, "stss", stss, nss) && nss >= 8) {
        for (uint32_t i = 0; i < be32(stss + 4) && 12 + i * 4 <= nss; i++) {
            uint32_t n = be32(stss + 8 + i * 4);
            if (n >= 1 && n <= count) samples[n - 1].key = true;
        }
    } else for (Sample &x : samples) x.key = true;
    double first = samples[0].time;
    for (const Sample &x : samples) first = std::min(first, x.time);
    for (Sample &x : samples) x.time -= first;
    return true;
}

// Descripteur "esds" : on avance de balise en balise jusqu'a la configuration AAC (balise 5) ; le MP3 n'en a pas
static bool aacConfig(const uint8_t *p, size_t len, std::string &out, bool &mp3) {
    bool aac = false;
    for (size_t i = 4; i + 2 <= len;) {
        const int tag = p[i++];
        size_t n = 0;
        for (int k = 0; k < 4 && i < len; k++) {
            n = n << 7 | (p[i] & 0x7f);
            if (!(p[i++] & 0x80)) break;
        }
        if (tag == 3) { // ES : identifiant, drapeaux, puis les balises suivantes
            if (i + 3 > len) return false;
            const int flags = p[i + 2];
            i += 3 + (flags & 0x80 ? 2 : 0);
            if ((flags & 0x40) && i < len) i += 1 + p[i];
            if (flags & 0x20) i += 2;
        } else if (tag == 4) {
            if (i + 13 > len) return false;
            aac = p[i] == 0x40 || p[i] == 0x67;
            if (p[i] == 0x69 || p[i] == 0x6b) { mp3 = true; out.clear(); return true; }
            i += 13;
        } else if (tag == 5) {
            if (!aac || n == 0 || n > len - i) return false;
            out.assign((const char *) p + i, n);
            return true;
        } else i += n;
    }
    return false;
}

// Piste son "mp4a" (MP4 et QuickTime, ou "esds" est range dans "wave")
static bool readAudio(const uint8_t *stbl, size_t len, Track &t) {
    const uint8_t *stsd, *entry, *wave, *esds;
    size_t nsd, nentry, nwave, nesds;
    if (!box(stbl, len, "stsd", stsd, nsd) || nsd < 16) return false;
    if (box(stsd + 8, nsd - 8, "Opus", entry, nentry) && nentry >= 28) {
        if (!box(entry + 28, nentry - 28, "dOps", esds, nesds)) return false;
        t.audioCodec = AV_CODEC_ID_OPUS;
        t.audioConfig = ogg::opusHead(esds, nesds);
        return !t.audioConfig.empty();
    }
    if (!box(stsd + 8, nsd - 8, "mp4a", entry, nentry) || nentry < 28) return false;
    const int version = be16(entry + 8);
    const size_t skip = version == 1 ? 44 : version == 2 ? 64 : 28;
    if (nentry < skip) return false;
    if (!box(entry + skip, nentry - skip, "esds", esds, nesds) &&
        !(box(entry + skip, nentry - skip, "wave", wave, nwave) && box(wave, nwave, "esds", esds, nesds))) return false;
    bool mp3 = false;
    if (!aacConfig(esds, nesds, t.audioConfig, mp3)) return false;
    t.audioCodec = mp3 ? AV_CODEC_ID_MP3 : AV_CODEC_ID_AAC;
    return true;
}

// Trouve la piste video dans le fichier
static bool demuxMoov(const std::vector<uint8_t> &moov, Track &t);
static bool demux(FILE *f, Track &t) {
    std::vector<uint8_t> moov;
    long at = 0;
    for (int n = 0; n < 64; n++) {
        uint8_t h[8];
        if (fseek(f, at, SEEK_SET) || fread(h, 1, 8, f) != 8) return false;
        uint32_t size = be32(h);
        if (size == 1) { // boite dont la taille est sur 64 bits
            uint8_t wide[8];
            if (fread(wide, 1, 8, f) != 8 || be32(wide)) return false;
            size = be32(wide + 4);
        }
        if (size < 8) return false;
        if (memcmp(h + 4, "moov", 4) == 0) {
            if (size > 8 * 1024 * 1024) return false;
            moov.resize(size - 8);
            if (fread(moov.data(), 1, moov.size(), f) != moov.size()) return false;
            break;
        }
        at += size;
    }
    return demuxMoov(moov, t);
}

static bool demuxMoov(const std::vector<uint8_t> &moov, Track &t) {
    const uint8_t *trak, *mdia, *mdhd, *hdlr, *minf, *stbl;
    size_t ntrak, nmdia, nmdhd, nhdlr, nminf, nstbl;
    bool picture = false;
    for (int i = 0; box(moov.data(), moov.size(), "trak", trak, ntrak, i); i++) {
        if (!box(trak, ntrak, "mdia", mdia, nmdia) || !box(mdia, nmdia, "hdlr", hdlr, nhdlr) || nhdlr < 12) continue;
        const bool isSound = memcmp(hdlr + 8, "soun", 4) == 0;
        if (isSound ? !t.audio.empty() : picture || memcmp(hdlr + 8, "vide", 4) != 0) continue;
        if (!box(mdia, nmdia, "mdhd", mdhd, nmdhd) || nmdhd < 24 || !box(mdia, nmdia, "minf", minf, nminf) ||
            !box(minf, nminf, "stbl", stbl, nstbl)) continue;
        uint32_t timescale = be32(mdhd + (mdhd[0] == 1 ? 20 : 12));
        if (isSound) {
            if (!readAudio(stbl, nstbl, t) || !readTable(stbl, nstbl, timescale, t.audio)) t.audio.clear();
        } else picture = readVideo(stbl, nstbl, t) && readTable(stbl, nstbl, timescale, t.samples);
    }
    return picture;
}

static std::vector<Frame> ready; // images decodees, pas encore affichees
static int shownWidth, shownHeight;
static bool adaptive = false; // la taille peut changer en cours de route (Media Source)

// Appele par le decodeur : on copie l'image (NV12)
static void onFrame(H264DecodeOutput *out) {
    for (int i = 0; i < out->frameCount; i++) {
        H264DecodeResult *r = out->decodeResults[i];
        if (!r->framebuffer || r->nextLine <= 0) continue;
        const uint8_t *px = (const uint8_t *) r->framebuffer;
        int pitch = r->nextLine, coded = (r->height + 15) & ~15;
        if (adaptive && r->width >= 16 && r->width <= 1280 && r->height >= 16 && r->height <= 720) {
            shownWidth = r->width;
            shownHeight = r->height;
        }
        Frame fr;
        fr.time = r->timestamp;
        fr.pitch = pitch;
        fr.width = shownWidth;
        fr.height = shownHeight;
        fr.y.assign(px, px + pitch * shownHeight);
        fr.uv.assign(px + pitch * coded, px + pitch * coded + pitch * ((shownHeight + 1) / 2));
        ready.push_back(std::move(fr));
    }
}

// Ce que le fil de lecture partage avec l'ecran : main.cpp dessine les images la ou il veut (dans la page
// ou en plein ecran) et commande la pause et l'arret.
struct Playback {
    std::string url;
    std::mutex lock; // protege l'image
    std::vector<uint8_t> y, uv;
    int pitch = 0, width = 0, height = 0;
    bool fresh = false; // une nouvelle image attend d'etre affichee
    std::atomic<bool> stop{false}, paused{false}, waiting{false};
    std::atomic<int> phase{0}; // 0 chargement, 1 lecture, 2 terminee
    std::atomic<float> position{0}, duration{0};
    std::string error; // a lire une fois la lecture terminee
};
static std::shared_ptr<Playback> current; // null : pas de video
static SDL_Thread *thread = nullptr;
static bool halted() { return current && current->stop; }
static int abortRequested(void *, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return halted() ? 1 : 0; }

// Reglages communs a tous les telechargements de video
static void setup(CURL *easy, const std::string &url) {
    const std::string jar = cookieFile();
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    {
        std::lock_guard<std::mutex> held(web::cookieLock);
        curl_easy_setopt(easy, CURLOPT_COOKIEFILE, jar.c_str());
        curl_easy_setopt(easy, CURLOPT_COOKIELIST, "RELOAD");
    }
    curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(easy, CURLOPT_NOPROGRESS, 0L); // l'arret de la lecture interrompt les demandes en cours
    curl_easy_setopt(easy, CURLOPT_XFERINFOFUNCTION, abortRequested);
    curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_LIMIT, 100L);
    curl_easy_setopt(easy, CURLOPT_LOW_SPEED_TIME, 20L);
    fastNetwork(easy);
}

// La video est ecrite sur la carte SD pendant qu'on la lit : un seul fichier, ouvert en lecture et ecriture
struct Stream {
    CURLM *multi = nullptr;
    CURL *easy = nullptr;
    FILE *f = nullptr;
    size_t have = 0; // octets deja recus
    double total = 0;
    bool done = false, ok = false;

    static size_t receive(char *data, size_t size, size_t n, void *user) {
        Stream *s = (Stream *) user;
        size_t len = size * n;
        if (s->have + len > 300 * 1024 * 1024 || fseek(s->f, s->have, SEEK_SET) || fwrite(data, 1, len, s->f) != len) return 0;
        s->have += len;
        return len;
    }
    bool start(const std::string &url, const std::string &file) {
        f = fopen(file.c_str(), "w+b");
        multi = curl_multi_init();
        easy = curl_easy_init();
        if (!f || !multi || !easy) return false;
        setup(easy, url);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
        return curl_multi_add_handle(multi, easy) == CURLM_OK;
    }
    // Fait avancer le telechargement sans bloquer
    void pump() {
        if (done) return;
        int running = 0;
        if (curl_multi_perform(multi, &running) != CURLM_OK) { done = true; return; }
        curl_off_t length = 0;
        if (curl_easy_getinfo(easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == CURLE_OK && length > 0) total = length;
        if (running) return;
        done = true;
        int left = 0;
        while (CURLMsg *m = curl_multi_info_read(multi, &left)) {
            long code = 0;
            curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
            if (m->msg == CURLMSG_DONE) ok = m->data.result == CURLE_OK && code == 200;
        }
    }
    ~Stream() {
        if (easy && multi) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
        if (f) fclose(f);
    }
};

// La table "moov" est-elle deja arrivee ? (au debut du fichier : la lecture demarre tout de suite)
static bool indexReady(Stream &s) {
    uint64_t at = 0;
    for (int n = 0; n < 64 && at + 16 <= s.have; n++) {
        uint8_t h[16];
        if (fseek(s.f, at, SEEK_SET) || fread(h, 1, 16, s.f) != 16) return false;
        uint64_t size = be32(h);
        if (size == 1) size = (uint64_t) be32(h + 8) << 32 | be32(h + 12); // boite de plus de 4 Go
        if (size < 8) return false;
        if (memcmp(h + 4, "moov", 4) == 0) return at + size <= s.have;
        at += size;
    }
    return false;
}

// D'ou viennent les images : un fichier MP4 ou un flux HLS
struct Source {
    virtual void pump() = 0; // fait avancer le telechargement, sans bloquer
    // une image "Annex B" et son heure. 1 : image ; 0 : pas encore recue ; -1 : fini
    virtual int next(std::vector<uint8_t> &unit, double &time) = 0;
    virtual std::string failure() { return ""; }
    virtual const std::string *audioConfig() { return nullptr; } // null : pas de son
    virtual AVCodecID audioCodec() { return AV_CODEC_ID_AAC; }
    virtual double duration() { return 0; } // inconnue pour un flux
    // la trame de son suivante, si elle est recue
    virtual bool nextAudio(std::vector<uint8_t> &, double &) { return false; }
    virtual ~Source() {}
};
// Une image du fichier (longueurs + NAL) au format "Annex B" attendu par le decodeur
static void annexB(const std::vector<uint8_t> &raw, const Track &t, bool key, std::vector<uint8_t> &unit) {
    unit.clear();
    if (key && t.header.size() < 4096) unit.assign(t.header.begin(), t.header.end());
    for (size_t i = 0; i + t.nalSize <= raw.size();) {
        size_t n = 0;
        for (int k = 0; k < t.nalSize; k++) n = n << 8 | raw[i + k];
        i += t.nalSize;
        if (n > raw.size() - i) break;
        unit.insert(unit.end(), {0, 0, 0, 1});
        unit.insert(unit.end(), raw.begin() + i, raw.begin() + i + n);
        i += n;
    }
}


struct FileSource : Source {
    Stream &s;
    const Track &t;
    size_t at = 0, sound = 0;
    FileSource(Stream &stream, const Track &track) : s(stream), t(track) {}
    // Image et son sont a des endroits differents du fichier : chacun garde un bloc en memoire, pour ne pas
    // faire sauter la carte SD a chaque trame
    struct Window { std::vector<uint8_t> data; size_t from = 0; } pictures, voices;
    bool read(Window &w, size_t offset, size_t size, uint8_t *out) {
        if (offset < w.from || offset + size > w.from + w.data.size()) {
            w.data.resize(std::max(size, std::min<size_t>(64 * 1024, s.have - offset)));
            w.from = offset;
            if (fseek(s.f, offset, SEEK_SET) || fread(w.data.data(), 1, w.data.size(), s.f) != w.data.size()) {
                w.data.clear();
                return false;
            }
        }
        memcpy(out, w.data.data() + (offset - w.from), size);
        return true;
    }
    void pump() override { s.pump(); }
    int next(std::vector<uint8_t> &unit, double &time) override {
        if (at >= t.samples.size()) return -1;
        const Sample &x = t.samples[at];
        if ((uint64_t) x.offset + x.size > s.have) return s.done ? -1 : 0; // pas encore recu
        at++;
        std::vector<uint8_t> raw(x.size);
        if (x.size > 1000 * 1024 || !read(pictures, x.offset, x.size, raw.data())) {
            at = t.samples.size();
            return -1;
        }
        annexB(raw, t, x.key, unit);
        time = x.time;
        return 1;
    }
    const std::string *audioConfig() override { return t.audio.empty() ? nullptr : &t.audioConfig; }
    AVCodecID audioCodec() override { return t.audioCodec; }
    double duration() override { return t.samples.empty() ? 0 : t.samples.back().time; }
    bool nextAudio(std::vector<uint8_t> &frame, double &time) override {
        while (sound < t.audio.size() && t.audio[sound].size > 64 * 1024) sound++; // trame aberrante : passee
        if (sound >= t.audio.size()) return false;
        const Sample &x = t.audio[sound];
        if ((uint64_t) x.offset + x.size > s.have) return false;
        frame.resize(x.size);
        if (!read(voices, x.offset, x.size, frame.data())) return false;
        sound++;
        time = x.time;
        return true;
    }
    std::string failure() override {
        return s.done && !s.ok ? tr("Video download interrupted", "Téléchargement de la vidéo interrompu") : "";
    }
};

// Petit fichier (liste .m3u8) recu en entier ; B annule
static bool download(const std::string &url, std::string &out, std::string &address) {
    CURL *c = curl_easy_init();
    if (!c) return false;
    out.clear();
    setup(c, url);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    const bool ok = curl_easy_perform(c) == CURLE_OK;
    char *effective = nullptr;
    if (ok && curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective) address = effective;
    curl_easy_cleanup(c);
    return ok;
}

// Streaming HLS : les segments sont recus en memoire l'un apres l'autre ; en direct, la liste est relue
struct HlsSource : Source {
    CURLM *multi = curl_multi_init();
    CURL *easy = nullptr;
    const std::string address; // liste de la qualite lue
    std::vector<hls::Segment> segments;
    hls::TsDemux demux;
    std::deque<hls::Unit> units;
    std::string text;
    size_t at = 0;
    long lastSequence = -1;
    double received = 0, base = 0, segmentStart = 0;
    bool ended, playlist = false, broken = false;
    int retries = 0, failures = 0;
    Uint32 reloadAt = 0, lastNews = SDL_GetTicks();
    Uint32 reloadEvery;

    HlsSource(const std::string &url, const hls::Playlist &list)
        : address(url), segments(list.segments), ended(list.ended), reloadEvery((Uint32) (list.target * 500)) {
        lastSequence = segments.back().sequence;
        if (!ended && segments.size() > 3) at = segments.size() - 3; // en direct : pres de la fin
    }
    static size_t receive(char *data, size_t size, size_t n, void *user) {
        HlsSource *s = (HlsSource *) user;
        const size_t len = size * n;
        s->received += len;
        if (s->playlist) {
            if (s->text.size() + len > 2 * 1024 * 1024) return 0;
            s->text.append(data, len);
        } else {
            if (s->units.size() > 3000) return 0; // segment aberrant
            s->demux.feed((const uint8_t *) data, len, s->units);
        }
        return len;
    }
    void request(const std::string &url, uint64_t from = 0, uint64_t length = 0) {
        easy = curl_easy_init();
        if (!easy || !multi) { broken = true; return; }
        setup(easy, url);
        if (length) curl_easy_setopt(easy, CURLOPT_RANGE, (std::to_string(from) + "-" + std::to_string(from + length - 1)).c_str());
        curl_easy_setopt(easy, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, this);
        curl_multi_add_handle(multi, easy);
        segmentStart = received;
    }
    void finished(bool ok) {
        if (playlist) { // direct : on ajoute les nouveaux segments
            reloadAt = SDL_GetTicks() + reloadEvery;
            const hls::Playlist list = hls::parse(ok ? text : "");
            for (const hls::Segment &x : list.segments)
                if (x.sequence > lastSequence) {
                    segments.push_back(x);
                    lastSequence = x.sequence;
                    lastNews = SDL_GetTicks();
                }
            if ((list.valid && list.ended) || SDL_GetTicks() - lastNews > 60000) ended = true;
            return;
        }
        // un segment rate avant d'avoir rien recu est redemande ; sinon on le saute
        if (!ok && received == segmentStart && ++retries < 3) return;
        demux.flush(units);
        retries = 0;
        at++;
        failures = ok ? 0 : failures + 1;
        if (failures >= 3) broken = true;
    }
    void pump() override {
        if (easy) {
            int running = 0;
            if (curl_multi_perform(multi, &running) == CURLM_OK && running) return;
            bool ok = false;
            int left = 0;
            while (CURLMsg *m = curl_multi_info_read(multi, &left))
                if (m->msg == CURLMSG_DONE) ok = m->data.result == CURLE_OK;
            curl_multi_remove_handle(multi, easy);
            curl_easy_cleanup(easy);
            easy = nullptr;
            finished(ok);
        } else if (!broken && at < segments.size()) {
            if (units.size() < 240) { // quelques secondes d'avance suffisent
                playlist = false;
                request(resolve(address, segments[at].url), segments[at].from, segments[at].length);
            }
        } else if (!broken && !ended && SDL_TICKS_PASSED(SDL_GetTicks(), reloadAt)) {
            playlist = true;
            text.clear();
            request(address);
        }
    }
    bool over() const { return broken || (ended && !easy && at >= segments.size()); }
    int next(std::vector<uint8_t> &unit, double &time) override {
        if (!units.empty()) {
            unit.swap(units.front().data);
            time = units.front().time - base;
            units.pop_front();
            return 1;
        }
        return over() ? -1 : 0;
    }
    const std::string aacInStream; // trames ADTS : elles portent leur configuration
    const std::string *audioConfig() override { return &aacInStream; }
    bool nextAudio(std::vector<uint8_t> &frame, double &time) override {
        if (demux.audio.empty()) return false;
        frame.swap(demux.audio.front().data);
        time = demux.audio.front().time - base;
        demux.audio.pop_front();
        return true;
    }
    std::string failure() override {
        return broken ? tr("Video download interrupted", "Téléchargement de la vidéo interrompu") : "";
    }
    ~HlsSource() {
        if (easy && multi) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
    }
};

// " (etape 0x12345678)" : de quoi comprendre un refus du decodeur
static std::string hint(const char *step, int code) {
    char text[48];
    snprintf(text, sizeof text, " (%s%s0x%x)", step, *step ? " " : "", (unsigned) code);
    return text;
}

// Lit les images jusqu'a la fin ou l'arret demande, sans rien dessiner. Renvoie un message d'erreur, ou "".
static std::string show(Source &source, int width, int height, int profile, int level) {
    Playback &out = *current;
    const std::string unsupported = tr("This video format is not supported", "Format vidéo non pris en charge");
    if (width < 16 || height < 16 || width > 1280 || height > 720)
        return tr("Video too large (720p maximum)", "Vidéo trop grande (720p maximum)");
    uint32_t need = 0;
    // le code affiche entre parentheses dit a quelle etape le decodeur refuse la video
    int code = H264DECMemoryRequirement(profile, level, width, height, &need);
    if (code != H264_ERROR_OK) return unsupported + hint("memory", code);
    int pitch = (width + 255) & ~255, coded = (height + 15) & ~15;
    void *work = memalign(0x100, need), *picture = memalign(0x100, pitch * coded * 3 / 2);
    uint8_t *stream = (uint8_t *) memalign(0x100, 1024 * 1024);
    shownWidth = width;
    shownHeight = height;
    ready.clear();
    std::string error;
    const char *step = "buffers";
    bool open = work && picture && stream;
    auto check = [&](const char *name, int result) {
        if (open && result != H264_ERROR_OK) { open = false; step = name; code = result; }
    };
    if (open) check("init", H264DECInitParam(need, work));
    if (open) check("output", H264DECSetParam_FPTR_OUTPUT(work, onFrame));
    if (open) check("perframe", H264DECSetParam_OUTPUT_PER_FRAME(work, 1));
    if (open) check("open", H264DECOpen(work));
    if (open) check("begin", H264DECBegin(work));
    if (!open) error = unsupported + hint(step, code);

    out.duration = (float) source.duration();
    std::vector<uint8_t> unit;
    int failures = 0, sent = 0, logged = 0;
    double clock = 0;
    Uint32 last = SDL_GetTicks();
    bool picked = false, starved = false, ended = false;
    Sound sound;
    bool audible = false, tried = false;
    int displayed = 0, skipped = 0;
    const Uint32 began = SDL_GetTicks();
    std::vector<uint8_t> voice;

    while (error.empty() && !out.stop) {
        const bool paused = out.paused;
        source.pump(); // le telechargement continue, meme en pause
        Uint32 now = SDL_GetTicks();
        if (!paused && picked && !starved) clock += (now - last) / 1000.0;
        last = now;

        // quelques images d'avance, pour les remettre dans l'ordre d'affichage
        starved = false;
        while (!out.stop && !ended && ready.size() < 8) {
            double time = 0;
            const int got = source.next(unit, time);
            if (got <= 0) {
                ended = got < 0;
                starved = !ended && ready.size() < 2;
                break;
            }
            if (unit.empty() || unit.size() > 1024 * 1024) continue;
            memcpy(stream, unit.data(), unit.size());
            sent++;
            const char *what = "bitstream";
            int result = H264DECSetBitstream(work, stream, unit.size(), time);
            if (result == H264_ERROR_OK) {
                what = "decode";
                result = H264DECExecute(work, picture);
                if ((result & ~0xff) == 0) result = H264_ERROR_OK; // 0xe4 & co : image avec avertissement
            }
            if (result == H264_ERROR_OK) failures = 0;
            else {
                if (logged++ < 8) logLine("h264 " + std::string(what) + hint("", result) + ", image " + std::to_string(sent) + ", " + std::to_string((unsigned) unit.size()) + " octets");
                // seuls des echecs a la suite arretent la lecture (4 secondes environ)
                if (++failures > 120) { error = unsupported + hint(what, result); break; }
            }
        }
        // le son : environ une demi-seconde d'avance ; l'image se cale sur lui en douceur
        if (error.empty() && !tried && picked && source.audioConfig()) {
            tried = true;
            audible = sound.open(*source.audioConfig(), source.audioCodec());
            if (!audible) logLine("no sound : decoder not opened");
        }
        if (audible) {
            double time = 0;
            for (int n = 0; n < 60 && sound.waiting() < 0.6 && source.nextAudio(voice, time); n++) sound.feed(voice, time);
            SDL_PauseAudioDevice(device, paused ? 1 : 0);
            // La file du peripherique se vide par blocs d'environ 90 ms : suivre cette heure telle quelle fait
            // saccader l'image. On garde notre horloge et on rattrape le son petit a petit.
            if (!paused && sound.waiting() > 0.05) {
                const double late = sound.heard() - clock;
                clock += late > 0.3 || late < -0.3 ? late : late * 0.03;
            }
        }
        if (!ready.empty()) {
            // l'image la plus ancienne en attente, si son heure est venue
            size_t first = 0;
            for (size_t i = 1; i < ready.size(); i++)
                if (ready[i].time < ready[first].time) first = i;
            while (picked && ready.size() > 1) {
                size_t second = first == 0 ? 1 : 0;
                for (size_t i = 0; i < ready.size(); i++)
                    if (i != first && ready[i].time < ready[second].time) second = i;
                if (ready[second].time > clock) break;
                ready.erase(ready.begin() + first);
                first = second > first ? second - 1 : second;
                skipped++;
            }
            if (!picked || ready[first].time <= clock) {
                Frame &fr = ready[first];
                {
                    std::lock_guard<std::mutex> held(out.lock);
                    out.y.swap(fr.y);
                    out.uv.swap(fr.uv);
                    out.pitch = fr.pitch;
                    out.width = fr.width;
                    out.height = fr.height;
                    out.fresh = true;
                }
                ready.erase(ready.begin() + first);
                picked = true;
                out.phase = 1;
                displayed++;
            }
        } else if (ended) break; // fin
        out.position = (float) clock;
        out.waiting = starved;
        SDL_Delay(5);
    }
    logLine("video : " + std::to_string(displayed) + " images affichees, " + std::to_string(skipped) + " sautees, " +
            std::to_string((SDL_GetTicks() - began) / 1000) + " s");
    if (error.empty() && !out.stop) error = source.failure();
    if (open) {
        H264DECFlush(work);
        H264DECEnd(work);
        H264DECClose(work);
    }
    ready.clear();
    free(stream);
    free(picture);
    free(work);
    return error;
}

// Adresse sans ses parametres, en minuscules, finit-elle par "end" ?
static bool endsWith(const std::string &url, const std::string &end) {
    std::string path = url.substr(0, url.find_first_of("?#"));
    // "https://badapple.mov" : ce ".mov" est le nom du site, pas une extension de fichier
    const size_t host = path.find("://");
    if (host != std::string::npos && path.find('/', host + 3) == std::string::npos) return false;
    for (char &c : path) c = tolower((unsigned char) c);
    return path.size() >= end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0;
}

// ---- Flux fMP4 (DASH, ou HLS "CMAF") : une voie pour l'image, une autre pour le son quand il est donne a part.
// Chaque morceau est recu en entier puis decoupe en images et en trames de son.
struct Fmp4Source : Source {
    struct Lane {
        dash::Rendition media;
        fmp4::Init init;
        std::vector<uint64_t> clock; // temps de chaque piste, d'un morceau a l'autre
        std::string body;
        CURL *easy = nullptr;
        size_t at = 0;
        int retries = 0;
        long long last = -1;         // numero du dernier morceau connu (direct)
    };
    struct Unit { std::vector<uint8_t> data; double time; };
    CURLM *multi = curl_multi_init();
    Lane lanes[2];                   // 0 : image (et son s'il est melange) ; 1 : son a part
    std::deque<Unit> pictures, voices;
    std::string config;              // configuration du decodeur de son
    AVCodecID codec = AV_CODEC_ID_AAC;
    bool sounding = false, broken = false, live = false;
    double base = -1, received = 0;
    int failures = 0;
    // direct : adresses a relire, et ce qu'il faut en tirer
    std::vector<std::string> watched, answers;
    std::function<bool(const std::vector<std::string> &, dash::Rendition &, dash::Rendition &)> update;
    CURL *reload = nullptr;
    std::string answer;
    Uint32 reloadAt = 0, reloadEvery = 4000, lastNews = SDL_GetTicks();

    static size_t receive(char *data, size_t size, size_t n, void *user) {
        std::string *out = (std::string *) user;
        if (out->size() + size * n > 32 * 1024 * 1024) return 0;
        out->append(data, size * n);
        return size * n;
    }
    static CURL *request(CURLM *multi, const dash::Piece &p, std::string &out) {
        CURL *c = curl_easy_init();
        if (!c) return nullptr;
        setup(c, p.url);
        if (p.ranged) curl_easy_setopt(c, CURLOPT_RANGE, (std::to_string(p.from) + "-" + std::to_string(p.to)).c_str());
        curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
        out.clear();
        curl_multi_add_handle(multi, c);
        return c;
    }
    // Un petit morceau (initialisation, index), attendu ici ; B annule
    static bool piece(const dash::Piece &p, std::string &out) {
        CURL *c = curl_easy_init();
        if (!c) return false;
        setup(c, p.url);
        if (p.ranged) curl_easy_setopt(c, CURLOPT_RANGE, (std::to_string(p.from) + "-" + std::to_string(p.to)).c_str());
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
        curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
        out.clear();
        const bool ok = curl_easy_perform(c) == CURLE_OK && partial(c, p);
        curl_easy_cleanup(c);
        return ok;
    }
    // un serveur qui ignore la demande d'un morceau enverrait tout le fichier : reponse inutilisable
    static bool partial(CURL *c, const dash::Piece &p) {
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        return !p.ranged || code == 206;
    }

    void demux(int which) {
        Lane &lane = lanes[which];
        lane.clock.resize(lane.init.tracks.size(), 0);
        for (size_t i = 0; i < lane.init.tracks.size(); i++) {
            const fmp4::Track &t = lane.init.tracks[i];
            // la voie 0 ne donne son propre son que s'il n'y en a pas a part
            if (t.video ? which != 0 : which == 0 && !lanes[1].init.tracks.empty()) continue;
            std::vector<fmp4::Sample> samples;
            fmp4::fragment(lane.body, t, samples, lane.clock[i]);
            const uint8_t *data = (const uint8_t *) lane.body.data();
            for (const fmp4::Sample &x : samples) {
                if (t.video) {
                    if (base < 0) base = x.time;
                    if (pictures.size() > 3000) break;
                    pictures.push_back({{}, x.time});
                    fmp4::annexB(data + x.offset, x.size, t, x.key, pictures.back().data);
                } else if (voices.size() < 6000 && x.size <= 64 * 1024)
                    voices.push_back({std::vector<uint8_t>(data + x.offset, data + x.offset + x.size), x.time});
            }
        }
        lane.body.clear();
    }
    void merge(int which, const dash::Rendition &fresh) { // direct : les nouveaux morceaux seulement
        Lane &lane = lanes[which];
        for (const dash::Piece &p : fresh.pieces)
            if (p.number > lane.last && lane.media.pieces.size() < 100000) {
                lane.media.pieces.push_back(p);
                lane.last = p.number;
                lastNews = SDL_GetTicks();
            }
    }
    void pump() override {
        if (!multi) { broken = true; return; }
        for (int k = 0; k < 2; k++) {
            Lane &lane = lanes[k];
            if (broken || lane.easy || lane.at >= lane.media.pieces.size()) continue;
            // quelques secondes d'avance suffisent
            if (k == 0 ? pictures.size() < 240 : voices.size() < 400) lane.easy = request(multi, lane.media.pieces[lane.at], lane.body);
        }
        if (live && !reload && SDL_TICKS_PASSED(SDL_GetTicks(), reloadAt) && answers.size() < watched.size())
            reload = request(multi, dash::Piece{watched[answers.size()]}, answer);
        int running = 0;
        curl_multi_perform(multi, &running);
        int left = 0;
        while (CURLMsg *m = curl_multi_info_read(multi, &left)) {
            if (m->msg != CURLMSG_DONE) continue;
            CURL *done = m->easy_handle;
            bool ok = m->data.result == CURLE_OK;
            for (int k = 0; k < 2; k++)
                if (ok && lanes[k].easy == done) ok = partial(done, lanes[k].media.pieces[lanes[k].at]);
            curl_multi_remove_handle(multi, done);
            curl_easy_cleanup(done);
            if (done == reload) {
                reload = nullptr;
                answers.push_back(ok ? answer : "");
                if (answers.size() == watched.size()) {
                    dash::Rendition picture, voice;
                    if (update && update(answers, picture, voice)) {
                        merge(0, picture);
                        merge(1, voice);
                    }
                    answers.clear();
                    reloadAt = SDL_GetTicks() + reloadEvery;
                    if (SDL_GetTicks() - lastNews > 60000) live = false; // plus rien de neuf : fini
                }
                continue;
            }
            for (int k = 0; k < 2; k++) {
                Lane &lane = lanes[k];
                if (lane.easy != done) continue;
                lane.easy = nullptr;
                if (!ok && ++lane.retries < 3) continue; // redemande
                lane.retries = 0;
                lane.at++;
                failures = ok ? 0 : failures + 1;
                if (failures >= 3) broken = true;
                if (ok) {
                    received += lane.body.size();
                    demux(k);
                } else lane.body.clear();
            }
        }
    }
    bool over() const {
        if (broken) return true;
        // la fin se juge sur l'image : un son qu'on ne sait pas jouer ne doit pas bloquer la lecture
        return !live && !lanes[0].easy && lanes[0].at >= lanes[0].media.pieces.size();
    }
    int next(std::vector<uint8_t> &unit, double &time) override {
        if (!pictures.empty()) {
            unit.swap(pictures.front().data);
            time = pictures.front().time - base;
            pictures.pop_front();
            return 1;
        }
        return over() ? -1 : 0;
    }
    const std::string *audioConfig() override { return sounding ? &config : nullptr; }
    AVCodecID audioCodec() override { return codec; }
    bool nextAudio(std::vector<uint8_t> &frame, double &time) override {
        if (voices.empty()) return false;
        frame.swap(voices.front().data);
        time = voices.front().time - base;
        voices.pop_front();
        return true;
    }
    std::string failure() override {
        return broken ? tr("Video download interrupted", "Téléchargement de la vidéo interrompu") : "";
    }
    ~Fmp4Source() {
        for (Lane &lane : lanes)
            if (lane.easy) { if (multi) curl_multi_remove_handle(multi, lane.easy); curl_easy_cleanup(lane.easy); }
        if (reload) { if (multi) curl_multi_remove_handle(multi, reload); curl_easy_cleanup(reload); }
        if (multi) curl_multi_cleanup(multi);
    }
};

// Prepare les deux voies (initialisation, index), attend la premiere image puis lit
static std::string playSegmented(Fmp4Source &source, const dash::Rendition &picture, const dash::Rendition &voice) {
    const std::string failed = tr("Video download failed", "Impossible de télécharger la vidéo");
    const std::string unsupported = tr("This video format is not supported", "Format vidéo non pris en charge");
    const std::string locked = tr("Protected video (DRM): not supported", "Vidéo protégée (DRM) : non prise en charge");
    for (int k = 0; k < 2; k++) {
        const dash::Rendition &r = k ? voice : picture;
        if (!r.found) continue;
        Fmp4Source::Lane &lane = source.lanes[k];
        lane.media = r;
        std::string data;
        if (!Fmp4Source::piece(r.init, data) || !fmp4::init(data, lane.init)) {
            if (k) { lane = Fmp4Source::Lane(); continue; } // tant pis pour le son
            return data.empty() ? failed : unsupported;
        }
        if (lane.init.encrypted) return locked;
        if (r.indexed) {
            if (!Fmp4Source::piece(r.index, data)) return failed;
            for (const fmp4::Range &x : fmp4::index(data, r.index.from)) {
                dash::Piece p;
                p.url = r.index.url;
                p.from = x.from;
                p.to = x.from + x.size - 1;
                p.ranged = x.size > 0;
                if (p.ranged && lane.media.pieces.size() < 100000) lane.media.pieces.push_back(p);
            }
        }
        if (lane.media.pieces.empty()) return unsupported;
        lane.last = lane.media.pieces.back().number;
    }
    const fmp4::Track *image = nullptr, *sound = nullptr;
    for (const fmp4::Track &t : source.lanes[0].init.tracks)
        if (t.video && t.codec == fmp4::H264) image = &t;
        else if (!t.video) sound = &t;
    for (const fmp4::Track &t : source.lanes[1].init.tracks)
        if (!t.video) sound = &t;
    if (!image) return unsupported;
    if (sound) {
        source.sounding = true;
        source.config = sound->setup;
        source.codec = sound->codec == fmp4::MP3 ? AV_CODEC_ID_MP3 : sound->codec == fmp4::OPUS ? AV_CODEC_ID_OPUS : AV_CODEC_ID_AAC;
    }
    logLine(std::string("stream fmp4 ") + (source.live ? "live, " : "video, ") + std::to_string(source.lanes[0].media.pieces.size()) +
            " segments" + (sound ? "" : ", no sound"));
    while (source.pictures.empty()) {
        source.pump();
        if (source.over() && source.pictures.empty()) return source.failure().empty() ? unsupported : source.failure();
        if (halted()) return "";
        SDL_Delay(10);
    }
    return show(source, image->width, image->height, image->profile, image->level);
}

static std::string playDash(const std::string &url) {
    std::string text, address = url;
    if (!download(url, text, address)) return tr("Video download failed", "Impossible de télécharger la vidéo");
    const dash::Resolver join = [](const std::string &from, const std::string &ref) { return resolve(from, ref); };
    const dash::Plan plan = dash::parse(text, address, join);
    if (!plan.valid) return tr("This video format is not supported", "Format vidéo non pris en charge");
    if (plan.encrypted) return tr("Protected video (DRM): not supported", "Vidéo protégée (DRM) : non prise en charge");
    if (!plan.video.found) return tr("No playable quality (H.264, 720p maximum)", "Aucune qualité lisible (H.264, 720p maximum)");
    logLine("stream quality " + std::to_string(plan.video.height) + "p, " + std::to_string(plan.video.bandwidth / 1000) + " kbit/s (dash)");
    Fmp4Source source;
    source.live = plan.live;
    source.reloadEvery = (Uint32) (std::min(plan.refresh, 10.0) * 1000);
    source.watched = {address};
    source.update = [address, join](const std::vector<std::string> &bodies, dash::Rendition &picture, dash::Rendition &voice) {
        const dash::Plan fresh = dash::parse(bodies[0], address, join);
        picture = fresh.video;
        voice = fresh.audio;
        return fresh.valid;
    };
    return playSegmented(source, plan.video, plan.audio);
}

// Une liste HLS de segments fMP4 mise sous la meme forme qu'un manifeste DASH
static dash::Rendition fromPlaylist(const hls::Playlist &list, const std::string &address) {
    dash::Rendition r;
    r.init.url = resolve(address, list.map.url);
    if (list.map.length) {
        r.init.from = list.map.from;
        r.init.to = list.map.from + list.map.length - 1;
        r.init.ranged = true;
    }
    // en direct, on commence pres de la fin
    const size_t first = !list.ended && list.segments.size() > 3 ? list.segments.size() - 3 : 0;
    for (size_t i = first; i < list.segments.size(); i++) {
        const hls::Segment &x = list.segments[i];
        dash::Piece p;
        p.url = resolve(address, x.url);
        if (x.length) {
            p.from = x.from;
            p.to = x.from + x.length - 1;
            p.ranged = true;
        }
        p.number = x.sequence;
        r.pieces.push_back(p);
    }
    r.found = !list.map.url.empty() && !r.pieces.empty();
    return r;
}

static std::string playHls(const std::string &url) {
    const std::string failed = tr("Video download failed", "Impossible de télécharger la vidéo");
    const std::string unsupported = tr("This video format is not supported", "Format vidéo non pris en charge");
    std::string text, address = url;
    if (!download(url, text, address)) return failed;
    hls::Playlist list = hls::parse(text);
    std::string soundList;
    if (!list.valid) return unsupported;
    if (!list.variants.empty()) { // plusieurs qualites : on en choisit une
        const int chosen = hls::choose(list.variants);
        if (chosen < 0) return tr("No playable quality (H.264, 720p maximum)", "Aucune qualité lisible (H.264, 720p maximum)");
        logLine("stream quality " + std::to_string(list.variants[chosen].height) + "p, " +
                std::to_string(list.variants[chosen].bandwidth / 1000) + " kbit/s");
        // le son donne a part, pour cette qualite
        for (const hls::Sound &sound : list.sounds)
            if (sound.group == list.variants[chosen].audio && (soundList.empty() || sound.preferred)) soundList = resolve(address, sound.url);
        const std::string next = resolve(address, list.variants[chosen].url);
        address = next;
        if (!download(next, text, address)) return failed;
        list = hls::parse(text);
    }
    if (list.encrypted) return tr("Encrypted stream: not supported", "Flux chiffré : non pris en charge");
    if (!list.valid || list.segments.empty()) return unsupported;
    if (list.fragmented) { // segments fMP4 : meme lecteur que pour le DASH
        std::string voiceText, voiceAddress = soundList;
        hls::Playlist voiceList;
        if (!soundList.empty() && download(soundList, voiceText, voiceAddress)) voiceList = hls::parse(voiceText);
        if (voiceList.encrypted) return tr("Encrypted stream: not supported", "Flux chiffré : non pris en charge");
        const dash::Rendition picture = fromPlaylist(list, address);
        const dash::Rendition voice = voiceList.fragmented ? fromPlaylist(voiceList, voiceAddress) : dash::Rendition();
        Fmp4Source source;
        source.live = !list.ended;
        source.reloadEvery = (Uint32) (list.target * 500);
        source.watched = {address};
        if (voice.found) source.watched.push_back(voiceAddress);
        source.update = [address, voiceAddress](const std::vector<std::string> &bodies, dash::Rendition &p, dash::Rendition &v) {
            const hls::Playlist first = hls::parse(bodies[0]);
            if (!first.valid) return false;
            p = fromPlaylist(first, address);
            if (bodies.size() > 1) v = fromPlaylist(hls::parse(bodies[1]), voiceAddress);
            return true;
        };
        return playSegmented(source, picture, voice);
    }
    logLine(std::string("stream ") + (list.ended ? "video, " : "live, ") + std::to_string(list.segments.size()) + " segments");

    HlsSource source(address, list);
    // on attend la premiere image qui decrit la video (SPS), sans laquelle rien ne peut etre decode
    hls::Sps sps;
    for (;;) {
        source.pump();
        while (!source.units.empty() && !hls::readSps(source.units.front().data, sps)) source.units.pop_front();
        if (!source.units.empty()) break;
        if (source.demux.unsupported) return unsupported;
        if (source.over()) return source.failure().empty() ? unsupported : source.failure();
        if (halted()) return "";
        SDL_Delay(10);
    }
    source.base = source.units.front().time;
    return show(source, sps.width, sps.height, sps.profile, sps.level);
}

// Decode une seule image cle, pour l'apercu. null si le decodeur refuse.
static SDL_Texture *stillFrame(const Track &t, const std::vector<uint8_t> &unit) {
    uint32_t need = 0;
    if (t.width < 16 || t.height < 16 || t.width > 1280 || t.height > 720 || unit.empty() || unit.size() > 1024 * 1024 ||
        H264DECMemoryRequirement(t.profile, t.level, t.width, t.height, &need) != H264_ERROR_OK) return nullptr;
    const int pitch = (t.width + 255) & ~255, coded = (t.height + 15) & ~15;
    void *work = memalign(0x100, need), *picture = memalign(0x100, pitch * coded * 3 / 2);
    uint8_t *stream = (uint8_t *) memalign(0x100, 1024 * 1024);
    SDL_Texture *texture = nullptr;
    shownWidth = t.width;
    shownHeight = t.height;
    ready.clear();
    if (work && picture && stream && H264DECInitParam(need, work) == H264_ERROR_OK &&
        H264DECSetParam_FPTR_OUTPUT(work, onFrame) == H264_ERROR_OK && H264DECSetParam_OUTPUT_PER_FRAME(work, 1) == H264_ERROR_OK &&
        H264DECOpen(work) == H264_ERROR_OK) {
        if (H264DECBegin(work) == H264_ERROR_OK) {
            memcpy(stream, unit.data(), unit.size());
            if (H264DECSetBitstream(work, stream, unit.size(), 0) == H264_ERROR_OK) H264DECExecute(work, picture);
            H264DECFlush(work);
            H264DECEnd(work);
        }
        H264DECClose(work);
    }
    if (!ready.empty()) {
        texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_NV12, SDL_TEXTUREACCESS_STATIC, t.width, t.height);
        const Frame &fr = ready.front();
        if (texture) SDL_UpdateNVTexture(texture, nullptr, fr.y.data(), fr.pitch, fr.uv.data(), fr.pitch);
    }
    ready.clear();
    free(stream);
    free(picture);
    free(work);
    return texture;
}

// Apercu quand le site ne fournit pas d'image : on ne demande que la table des images et une seule image
// (quelques centaines de Ko au plus). Un serveur qui ne sait pas envoyer un morceau : pas d'image.
static size_t rangeData(char *data, size_t size, size_t n, void *user) {
    std::pair<std::string, size_t> *out = (std::pair<std::string, size_t> *) user;
    if (out->first.size() + size * n > out->second) return 0; // le serveur envoie tout : on coupe
    out->first.append(data, size * n);
    return size * n;
}
static bool range(const std::string &url, uint64_t from, size_t length, std::string &out) {
    CURL *c = curl_easy_init();
    if (!c || !length) return false;
    std::pair<std::string, size_t> got{"", length};
    const std::string bytes = std::to_string(from) + "-" + std::to_string(from + length - 1);
    setup(c, url);
    curl_easy_setopt(c, CURLOPT_RANGE, bytes.c_str());
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 6L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, rangeData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &got);
    const CURLcode res = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_cleanup(c);
    out.swap(got.first);
    return res == CURLE_OK && code == 206 && !out.empty();
}
static SDL_Texture *remoteFrame(const std::string &url) {
    std::string head, piece;
    if (!range(url, 0, 64 * 1024, head)) return nullptr;
    uint64_t at = 0;
    Track t;
    bool found = false;
    for (int n = 0; n < 32 && !found; n++) { // on saute de boite en boite jusqu'a "moov"
        if (at + 16 <= head.size()) piece = head.substr(at, 16);
        else if (!range(url, at, 16, piece) || piece.size() < 16) return nullptr;
        const uint8_t *h = (const uint8_t *) piece.data();
        uint64_t size = be32(h);
        if (size == 1) size = (uint64_t) be32(h + 8) << 32 | be32(h + 12);
        if (size < 8) return nullptr;
        if (memcmp(h + 4, "moov", 4) == 0) {
            if (size > 3 * 1024 * 1024) return nullptr;
            if (at + size <= head.size()) piece = head.substr(at + 8, size - 8);
            else if (!range(url, at + 8, size - 8, piece) || piece.size() != size - 8) return nullptr;
            found = demuxMoov(std::vector<uint8_t>(piece.begin(), piece.end()), t);
            if (!found) return nullptr;
        }
        at += size;
    }
    if (!found || t.samples.empty()) return nullptr;
    // une image cle vers 10 % de la video : le tout debut est souvent noir
    double length = 0;
    for (const Sample &x : t.samples) length = std::max(length, x.time);
    size_t chosen = 0;
    for (size_t i = 0; i < t.samples.size(); i++)
        if (t.samples[i].key && t.samples[i].time >= length / 10) { chosen = i; break; }
    const Sample &x = t.samples[chosen];
    if (x.size > 700 * 1024 || !range(url, x.offset, x.size, piece) || piece.size() != x.size) return nullptr;
    std::vector<uint8_t> unit;
    annexB(std::vector<uint8_t>(piece.begin(), piece.end()), t, true, unit);
    return stillFrame(t, unit);
}

struct Preview {
    std::string url;
    SDL_Texture *picture = nullptr;
    int waited = 0;
    std::vector<std::pair<std::string, SDL_Texture *>> seen; // revenir sur une page ne redemande rien

    void reset() {
        picture = nullptr; // elle reste dans "seen"
        url.clear();
        waited = 0;
    }
    // a appeler a chaque image affichee ; la demande part apres un premier affichage de la page
    void update(const std::string &wanted) {
        if (wanted != url) { reset(); url = wanted; }
        if (waited > 1) return;
        for (const auto &old : seen)
            if (old.first == url) { picture = old.second; waited = 2; return; }
        if (++waited < 2) return;
        picture = remoteFrame(url);
        seen.push_back({url, picture});
        if (seen.size() > 4) {
            if (seen.front().second) SDL_DestroyTexture(seen.front().second);
            seen.erase(seen.begin());
        }
    }
};
static Preview preview;

static std::string playFile(const std::string &url) {
    if (!WHBMountSdCard()) return tr("No SD card", "Pas de carte SD");
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu";
    mkdir(dir.c_str(), 0777);
    const std::string file = dir + "/video.tmp";
    std::string error = tr("Video download failed", "Impossible de télécharger la vidéo");
    {
        Stream s;
        if (s.start(url, file)) {
            // on attend seulement la table des images ; si elle est a la fin, tout le fichier
            bool found = false, cancelled = false;
            while (!found && !s.done && !cancelled) {
                s.pump();
                found = indexReady(s);
                if (halted()) cancelled = true;
                if (!found && !s.done) curl_multi_wait(s.multi, nullptr, 0, 30, nullptr);
            }
            if (cancelled) error.clear();
            else if (found || (s.done && s.ok)) {
                logLine("video start after " + std::to_string((unsigned) (s.have / 1024)) + " KB" + (s.done ? " (whole file)" : ""));
                Track t;
                if (demux(s.f, t)) {
                    FileSource source(s, t);
                    error = show(source, t.width, t.height, t.profile, t.level);
                } else error = std::string(tr("This video format is not supported", "Format vidéo non pris en charge")) + " (mp4)";
            }
        }
    } // ferme le fichier avant de l'effacer
    remove(file.c_str());
    return error;
}

// Media Source : les scripts de la page deposent les morceaux (mse.h), on les lit au fur et a mesure
struct MseSource : Source {
    const int generation = mse::state.generation;
    double base = 0;
    std::string config;
    bool replaced() { // la page est passee a une autre video
        std::lock_guard<std::mutex> held(mse::state.lock);
        return mse::state.generation != generation;
    }
    void pump() override {}
    int next(std::vector<uint8_t> &unit, double &time) override {
        if (replaced()) return -1;
        if (mse::take(mse::state.pictures, unit, time)) {
            time -= base;
            return 1;
        }
        std::lock_guard<std::mutex> held(mse::state.lock);
        return mse::state.ended ? -1 : 0;
    }
    const std::string *audioConfig() override {
        std::lock_guard<std::mutex> held(mse::state.lock);
        if (mse::state.voice.codec == fmp4::NONE) return nullptr;
        config = mse::state.voice.setup;
        return &config;
    }
    AVCodecID audioCodec() override {
        std::lock_guard<std::mutex> held(mse::state.lock);
        const fmp4::Codec c = mse::state.voice.codec;
        return c == fmp4::MP3 ? AV_CODEC_ID_MP3 : c == fmp4::OPUS ? AV_CODEC_ID_OPUS : AV_CODEC_ID_AAC;
    }
    bool nextAudio(std::vector<uint8_t> &frame, double &time) override {
        if (replaced() || !mse::take(mse::state.voices, frame, time)) return false;
        time -= base;
        return true;
    }
};
static std::string playMse() {
    MseSource source;
    for (;;) { // la premiere image, et la description de la video
        {
            std::lock_guard<std::mutex> held(mse::state.lock);
            if (mse::state.encrypted) return tr("Protected video (DRM): not supported", "Vidéo protégée (DRM) : non prise en charge");
            if (mse::state.picture.codec != fmp4::NONE && !mse::state.pictures.empty()) {
                source.base = mse::state.pictures.front().time;
                break;
            }
            if (mse::state.ended || mse::state.generation != source.generation) return "";
        }
        if (halted()) return "";
        SDL_Delay(20);
    }
    adaptive = true; // le lecteur du site peut changer de qualite
    const std::string error = show(source, 1280, 720, 100, 31);
    adaptive = false;
    return error;
}

static std::string play(const std::string &url) {
    logLine("video " + url.substr(0, url.find('?')));
    const bool dashed = endsWith(url, ".mpd"), listed = endsWith(url, ".m3u8");
    const std::string error = url.compare(0, 4, "mse:") == 0 ? playMse() : dashed ? playDash(url) : listed ? playHls(url) : playFile(url);
    if (!error.empty()) logLine("video error : " + error);
    return error;
}

// Un flux n'est pas un fichier que l'on peut garder
static bool streamed(const std::string &url) { return url.compare(0, 4, "mse:") == 0 || endsWith(url, ".m3u8") || endsWith(url, ".mpd"); }
static int runPlayback(void *user) {
    Playback &p = *(Playback *) user;
    p.error = play(p.url);
    p.phase = 2;
    return 0;
}
static void stop() {
    if (thread) {
        current->stop = true;
        SDL_WaitThread(thread, nullptr);
        thread = nullptr;
    }
    current.reset();
}
static void start(const std::string &url) {
    stop();
    current = std::make_shared<Playback>();
    current->url = url;
    thread = SDL_CreateThreadWithStackSize(runPlayback, "video", 512 * 1024, current.get());
    if (!thread) current->phase = 2;
}

// Adresse d'une video : .mp4, .m4v, .mov ou flux .m3u8
static bool isFile(const std::string &url) {
    std::string start = url.substr(0, 4);
    for (char &c : start) c = tolower((unsigned char) c);
    return start == "http" && (endsWith(url, ".mp4") || endsWith(url, ".m4v") || endsWith(url, ".mov") || endsWith(url, ".m3u8") || endsWith(url, ".mpd"));
}

// Image d'apercu de la video d'une page : <video poster>, sinon og:image. "" si la page n'en donne pas.
static std::string poster(const std::string &base, const std::string &html) {
    std::string low = html;
    for (char &c : low) c = tolower((unsigned char) c);
    const char *starts[] = {"<video", "property=\"og:image\"", "name=\"twitter:image\""};
    const char *keys[] = {" poster=", " content=", " content="};
    for (int k = 0; k < 3; k++)
        for (size_t i = low.find(starts[k]); i != std::string::npos; i = low.find(starts[k], i + 1)) {
            const size_t open = low.rfind('<', i), end = low.find('>', i), s = low.find(keys[k], open);
            if (open == std::string::npos || end == std::string::npos || s == std::string::npos || s > end) continue;
            const size_t a = s + strlen(keys[k]);
            if (a >= html.size() || (html[a] != '"' && html[a] != '\'')) continue;
            const size_t b = html.find(html[a], a + 1);
            if (b == std::string::npos || b > end) continue;
            std::string url = resolve(base, html.substr(a + 1, b - a - 1));
            for (size_t amp; (amp = url.find("&amp;")) != std::string::npos;) url.replace(amp, 5, "&");
            if (url.compare(0, 4, "http") == 0 && !blocked(url)) return url;
        }
    return "";
}

// Premiere video d'une page : <video src>, <source src>, og:video, puis une adresse .m3u8 dans les scripts.
// Un fichier est prefere a un flux quand la page propose les deux.
static std::string find(const std::string &base, const std::string &html) {
    std::string low = html;
    for (char &c : low) c = tolower((unsigned char) c);
    const char *starts[] = {"<video", "<source", "property=\"og:video\""};
    const char *keys[] = {" src=", " src=", " content="};
    std::string stream;
    for (int k = 0; k < 3; k++)
        for (size_t i = low.find(starts[k]); i != std::string::npos; i = low.find(starts[k], i + 1)) {
            size_t end = low.find('>', i), s = low.find(keys[k], i);
            if (end == std::string::npos || s == std::string::npos || s > end) continue;
            size_t a = s + strlen(keys[k]);
            if (html[a] != '"' && html[a] != '\'') continue;
            size_t b = html.find(html[a], a + 1);
            if (b == std::string::npos || b > end) continue;
            std::string url = resolve(base, html.substr(a + 1, b - a - 1));
            for (size_t amp; (amp = url.find("&amp;")) != std::string::npos;) url.replace(amp, 5, "&");
            std::string path = url.substr(0, url.find_first_of("?#"));
            if (url.empty() || url.find("wbu.local") != std::string::npos || blocked(url) ||
                url.compare(0, 4, "http") != 0 || path.find(".webm") != std::string::npos) continue;
            if (endsWith(url, ".mp3") || endsWith(url, ".ogg") || endsWith(url, ".oga") || endsWith(url, ".opus") ||
                endsWith(url, ".aac") || endsWith(url, ".m4a")) continue; // le <source> d'un <audio>
            if (!endsWith(url, ".m3u8") && !endsWith(url, ".mpd")) return url;
            if (stream.empty()) stream = url;
        }
    if (!stream.empty()) return stream;
    // lecteurs en JavaScript : l'adresse du flux est souvent ecrite dans la page ("https:\/\/...m3u8" ou ".mpd")
    for (const char *kind : {".m3u8", ".mpd"})
    for (size_t i = low.find(kind); i != std::string::npos; i = low.find(kind, i + 1)) {
        const size_t open = html.find_last_of("\"'", i), close = html.find_first_of("\"'<> \r\n", i);
        if (open == std::string::npos || close == std::string::npos || close - open > 2000) continue;
        std::string url = html.substr(open + 1, close - open - 1);
        for (size_t x; (x = url.find("\\/")) != std::string::npos;) url.erase(x, 1);
        for (size_t x; (x = url.find("\\u0026")) != std::string::npos;) url.replace(x, 6, "&");
        for (size_t x; (x = url.find("&amp;")) != std::string::npos;) url.replace(x, 5, "&");
        if (url.compare(0, 4, "http") == 0 && endsWith(url, kind) && !blocked(url)) return url;
    }
    return "";
}
}
