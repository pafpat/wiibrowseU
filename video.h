// Lecteur video : fichiers MP4 / MOV en H.264 et flux HLS (.m3u8, experimental), decodes par la console (h264 de Cafe OS).
// Image seule : les decodeurs AAC courants imposeraient leur licence au projet.
#include <h264/decode.h>
#include <malloc.h>
#include <cstring>
#include "hls.h"

namespace video {

struct Sample { uint32_t offset, size; double time; bool key; };
struct Track {
    std::vector<Sample> samples;
    std::string header; // SPS et PPS au format "Annex B"
    int width = 0, height = 0, profile = 0, level = 0, nalSize = 4;
};
struct Frame { double time; std::vector<uint8_t> y, uv; int pitch; };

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

// Trouve la piste video dans le fichier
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
    const uint8_t *trak, *mdia, *mdhd, *hdlr, *minf, *stbl;
    size_t ntrak, nmdia, nmdhd, nhdlr, nminf, nstbl;
    bool picture = false;
    for (int i = 0; box(moov.data(), moov.size(), "trak", trak, ntrak, i); i++) {
        if (!box(trak, ntrak, "mdia", mdia, nmdia) || !box(mdia, nmdia, "hdlr", hdlr, nhdlr) || nhdlr < 12) continue;
        if (picture || memcmp(hdlr + 8, "vide", 4) != 0) continue;
        if (!box(mdia, nmdia, "mdhd", mdhd, nmdhd) || nmdhd < 24 || !box(mdia, nmdia, "minf", minf, nminf) ||
            !box(minf, nminf, "stbl", stbl, nstbl)) continue;
        uint32_t timescale = be32(mdhd + (mdhd[0] == 1 ? 20 : 12));
        picture = readVideo(stbl, nstbl, t) && readTable(stbl, nstbl, timescale, t.samples);
    }
    return picture;
}

static std::vector<Frame> ready; // images decodees, pas encore affichees
static int shownWidth, shownHeight;

// Appele par le decodeur : on copie l'image (NV12)
static void onFrame(H264DecodeOutput *out) {
    for (int i = 0; i < out->frameCount; i++) {
        H264DecodeResult *r = out->decodeResults[i];
        if (!r->framebuffer || r->nextLine <= 0) continue;
        const uint8_t *px = (const uint8_t *) r->framebuffer;
        int pitch = r->nextLine, coded = (r->height + 15) & ~15;
        Frame fr;
        fr.time = r->timestamp;
        fr.pitch = pitch;
        fr.y.assign(px, px + pitch * shownHeight);
        fr.uv.assign(px + pitch * coded, px + pitch * coded + pitch * ((shownHeight + 1) / 2));
        ready.push_back(std::move(fr));
    }
}

// Reglages communs a tous les telechargements de video
static void setup(CURL *easy, const std::string &url) {
    const std::string jar = cookieFile();
    curl_easy_setopt(easy, CURLOPT_URL, url.c_str());
    curl_easy_setopt(easy, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(easy, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(easy, CURLOPT_COOKIEFILE, jar.c_str());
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
    virtual ~Source() {}
};

struct FileSource : Source {
    Stream &s;
    const Track &t;
    size_t at = 0;
    FileSource(Stream &stream, const Track &track) : s(stream), t(track) {}
    void pump() override { s.pump(); }
    int next(std::vector<uint8_t> &unit, double &time) override {
        if (at >= t.samples.size()) return -1;
        const Sample &x = t.samples[at];
        if ((uint64_t) x.offset + x.size > s.have) return s.done ? -1 : 0; // pas encore recu
        at++;
        std::vector<uint8_t> raw(x.size);
        if (x.size > 1000 * 1024 || fseek(s.f, x.offset, SEEK_SET) || fread(raw.data(), 1, x.size, s.f) != x.size) {
            at = t.samples.size();
            return -1;
        }
        unit.clear();
        if (x.key && t.header.size() < 4096) unit.assign(t.header.begin(), t.header.end());
        for (size_t i = 0; i + t.nalSize <= raw.size();) {
            size_t n = 0;
            for (int k = 0; k < t.nalSize; k++) n = n << 8 | raw[i + k];
            i += t.nalSize;
            if (n > raw.size() - i) break;
            unit.insert(unit.end(), {0, 0, 0, 1});
            unit.insert(unit.end(), raw.begin() + i, raw.begin() + i + n);
            i += n;
        }
        time = x.time;
        return 1;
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
    void request(const std::string &url) {
        easy = curl_easy_init();
        if (!easy || !multi) { broken = true; return; }
        setup(easy, url);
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
                request(resolve(address, segments[at].url));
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
    std::string failure() override {
        return broken ? tr("Video download interrupted", "Téléchargement de la vidéo interrompu") : "";
    }
    ~HlsSource() {
        if (easy && multi) curl_multi_remove_handle(multi, easy);
        if (easy) curl_easy_cleanup(easy);
        if (multi) curl_multi_cleanup(multi);
    }
};

// Lit les images jusqu'a la fin ou B. Renvoie un message d'erreur, ou "".
static std::string show(Source &source, int width, int height, int profile, int level) {
    const std::string unsupported = tr("This video format is not supported", "Format vidéo non pris en charge");
    if (width < 16 || height < 16 || width > 1280 || height > 720)
        return tr("Video too large (720p maximum)", "Vidéo trop grande (720p maximum)");
    uint32_t need = 0;
    if (H264DECMemoryRequirement(profile, level, width, height, &need) != H264_ERROR_OK) return unsupported;
    int pitch = (width + 255) & ~255, coded = (height + 15) & ~15;
    void *work = memalign(0x100, need), *picture = memalign(0x100, pitch * coded * 3 / 2);
    uint8_t *stream = (uint8_t *) memalign(0x100, 1024 * 1024);
    SDL_Texture *tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_NV12, SDL_TEXTUREACCESS_STREAMING, width, height);
    shownWidth = width;
    shownHeight = height;
    ready.clear();
    std::string error;
    bool open = work && picture && stream && tex && H264DECInitParam(need, work) == H264_ERROR_OK &&
                H264DECSetParam_FPTR_OUTPUT(work, onFrame) == H264_ERROR_OK &&
                H264DECSetParam_OUTPUT_PER_FRAME(work, 1) == H264_ERROR_OK && H264DECOpen(work) == H264_ERROR_OK;
    if (!open || H264DECBegin(work) != H264_ERROR_OK) error = unsupported;

    float ratio = std::min(1280.0f / width, 720.0f / height);
    SDL_Rect where = {0, 0, (int) (width * ratio), (int) (height * ratio)};
    where.x = (1280 - where.w) / 2;
    where.y = (720 - where.h) / 2;
    const SDL_Rect close = {1180, 16, 84, 64};
    std::vector<uint8_t> unit;
    int failures = 0;
    double clock = 0;
    Uint32 last = SDL_GetTicks();
    bool paused = false, quit = false, picked = false, starved = false, ended = false;

    while (error.empty() && !quit) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { SDL_PushEvent(&e); quit = true; break; }
            if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_B) quit = true;
                if (e.cbutton.button == SDL_CONTROLLER_BUTTON_A) paused = !paused;
            }
            if (e.type == SDL_FINGERUP) {
                if (inside(close, e.tfinger.x * 1280, e.tfinger.y * 720)) quit = true;
                else paused = !paused;
            }
        }
        source.pump(); // le telechargement continue, meme en pause
        Uint32 now = SDL_GetTicks();
        if (!paused && picked && !starved) clock += (now - last) / 1000.0;
        last = now;

        // quelques images d'avance, pour les remettre dans l'ordre d'affichage
        starved = false;
        while (!quit && !ended && ready.size() < 8) {
            double time = 0;
            const int got = source.next(unit, time);
            if (got <= 0) {
                ended = got < 0;
                starved = !ended && ready.size() < 2;
                break;
            }
            if (unit.empty() || unit.size() > 1024 * 1024) continue;
            memcpy(stream, unit.data(), unit.size());
            if (H264DECSetBitstream(work, stream, unit.size(), time) != H264_ERROR_OK ||
                (H264DECExecute(work, picture) & ~0xff) != 0) { // 0xe4 & co : image avec avertissement
                if (++failures > 30) { error = unsupported; break; }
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
            }
            if (!picked || ready[first].time <= clock) {
                const Frame &fr = ready[first];
                SDL_UpdateNVTexture(tex, nullptr, fr.y.data(), fr.pitch, fr.uv.data(), fr.pitch);
                ready.erase(ready.begin() + first);
                picked = true;
            }
        } else if (ended) break; // fin
        SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
        SDL_RenderClear(ren);
        if (picked) SDL_RenderCopy(ren, tex, nullptr, &where);
        glossy(close, false);
        centered("X", close, INK);
        if (paused || starved) {
            glossy({440, 600, 400, 70}, true);
            centered(paused ? tr("Paused (A)", "En pause (A)") : tr("Loading...", "Chargement..."), {440, 600, 400, 70}, INK);
        }
        SDL_RenderPresent(ren);
    }
    if (error.empty() && !quit) error = source.failure();
    if (open) {
        H264DECFlush(work);
        H264DECEnd(work);
        H264DECClose(work);
    }
    ready.clear();
    if (tex) SDL_DestroyTexture(tex);
    free(stream);
    free(picture);
    free(work);
    return error;
}

// Adresse sans ses parametres, en minuscules, finit-elle par "end" ?
static bool endsWith(const std::string &url, const std::string &end) {
    std::string path = url.substr(0, url.find_first_of("?#"));
    for (char &c : path) c = tolower((unsigned char) c);
    return path.size() >= end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0;
}

static std::string playHls(const std::string &url) {
    const std::string failed = tr("Video download failed", "Impossible de télécharger la vidéo");
    const std::string unsupported = tr("This video format is not supported", "Format vidéo non pris en charge");
    std::string text, address = url;
    if (progressHook) progressHook(0, 0, true);
    if (!download(url, text, address)) return failed;
    hls::Playlist list = hls::parse(text);
    if (!list.valid) return unsupported;
    if (!list.variants.empty()) { // plusieurs qualites : on en choisit une
        const int chosen = hls::choose(list.variants);
        if (chosen < 0) return tr("No playable quality (H.264, 720p maximum)", "Aucune qualité lisible (H.264, 720p maximum)");
        logLine("stream quality " + std::to_string(list.variants[chosen].height) + "p, " +
                std::to_string(list.variants[chosen].bandwidth / 1000) + " kbit/s");
        const std::string next = resolve(address, list.variants[chosen].url);
        address = next;
        if (!download(next, text, address)) return failed;
        list = hls::parse(text);
    }
    if (list.encrypted) return tr("Encrypted stream: not supported", "Flux chiffré : non pris en charge");
    if (list.fragmented) return tr("This kind of stream (fMP4) is not supported yet", "Ce type de flux (fMP4) n'est pas encore pris en charge");
    if (!list.valid || list.segments.empty()) return unsupported;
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
        if (progressHook && progressHook(source.received, 0, true)) return "";
        SDL_Delay(10);
    }
    source.base = source.units.front().time;
    return show(source, sps.width, sps.height, sps.profile, sps.level);
}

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
                if (progressHook && progressHook((double) s.have, s.total, true)) cancelled = true;
                if (!found && !s.done) curl_multi_wait(s.multi, nullptr, 0, 30, nullptr);
            }
            if (cancelled) error.clear();
            else if (found || (s.done && s.ok)) {
                logLine("video start after " + std::to_string((unsigned) (s.have / 1024)) + " KB" + (s.done ? " (whole file)" : ""));
                Track t;
                if (demux(s.f, t)) {
                    FileSource source(s, t);
                    error = show(source, t.width, t.height, t.profile, t.level);
                } else error = tr("This video format is not supported", "Format vidéo non pris en charge");
            }
        }
    } // ferme le fichier avant de l'effacer
    remove(file.c_str());
    return error;
}

static std::string play(const std::string &url) {
    logLine("video " + url.substr(0, url.find('?')));
    const std::string error = endsWith(url, ".m3u8") ? playHls(url) : playFile(url);
    SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION); // les boutons du lecteur ne servent pas a la page
    if (!error.empty()) logLine("video error : " + error);
    return error;
}

// Adresse d'une video : .mp4, .m4v, .mov ou flux .m3u8
static bool isFile(const std::string &url) {
    std::string start = url.substr(0, 4);
    for (char &c : start) c = tolower((unsigned char) c);
    return start == "http" && (endsWith(url, ".mp4") || endsWith(url, ".m4v") || endsWith(url, ".mov") || endsWith(url, ".m3u8"));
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
            if (!endsWith(url, ".m3u8")) return url;
            if (stream.empty()) stream = url;
        }
    if (!stream.empty()) return stream;
    // lecteurs en JavaScript : l'adresse du flux est souvent ecrite dans la page ("https:\/\/...m3u8")
    for (size_t i = low.find(".m3u8"); i != std::string::npos; i = low.find(".m3u8", i + 1)) {
        const size_t open = html.find_last_of("\"'", i), close = html.find_first_of("\"'<> \r\n", i);
        if (open == std::string::npos || close == std::string::npos || close - open > 2000) continue;
        std::string url = html.substr(open + 1, close - open - 1);
        for (size_t x; (x = url.find("\\/")) != std::string::npos;) url.erase(x, 1);
        for (size_t x; (x = url.find("\\u0026")) != std::string::npos;) url.replace(x, 6, "&");
        for (size_t x; (x = url.find("&amp;")) != std::string::npos;) url.replace(x, 5, "&");
        if (url.compare(0, 4, "http") == 0 && endsWith(url, ".m3u8") && !blocked(url)) return url;
    }
    return "";
}
}
