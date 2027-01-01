// Lecteur audio du navigateur : MP3, AAC, Opus, Vorbis et M4A, recus et decodes dans un fil a part.
// Les conteneurs sont dans ogg.h, le decodage et la sortie du son dans sound.h. A inclure apres video.h.
#include "ogg.h"

namespace audio {

enum Phase { LOADING, PLAYING, FINISHED, FAILED };

struct State {
    std::string source, jar, name; // adresse ou chemin sur la carte SD
    std::atomic<bool> stop{false}, paused{false};
    std::atomic<float> position{0}, duration{0};
    std::atomic<int> phase{LOADING};
    bool saved = false; // deja ajoute aux telechargements (fil principal)
};
static std::shared_ptr<State> state; // null : pas de lecteur a l'ecran
static SDL_Thread *thread = nullptr;

// Un nom de fichier ou une adresse qui designe un son
static bool isName(const std::string &url) {
    for (const char *end : {".mp3", ".ogg", ".oga", ".opus", ".aac", ".m4a"})
        if (video::endsWith(url, end)) return true;
    return false;
}
// Les types annonces par les serveurs que le lecteur sait lire (le WAV ou le FLAC, non)
static bool isType(const std::string &mime) {
    for (const char *type : {"audio/mpeg", "audio/mp3", "audio/ogg", "audio/opus", "audio/aac", "audio/x-aac", "audio/mp4", "audio/x-m4a"})
        if (mime.compare(0, strlen(type), type) == 0) return true;
    return false;
}
static std::string nameOf(const std::string &url) {
    std::string path = url.substr(0, url.find_first_of("?#"));
    path = path.substr(path.find_last_of('/') + 1);
    char *plain = curl_easy_unescape(nullptr, path.c_str(), 0, nullptr);
    const std::string out = plain ? plain : path;
    curl_free(plain);
    return out.empty() ? "audio" : out;
}

static const size_t LIMIT = 128 * 1024 * 1024; // un son est garde en memoire le temps de sa lecture
static size_t receive(char *data, size_t size, size_t n, void *user) {
    std::string *out = (std::string *) user;
    if (out->size() + size * n > LIMIT) return 0;
    out->append(data, size * n);
    return size * n;
}

// La boite "moov" d'un M4A, pour y lire la piste son
static bool readMp4(const std::string &data, video::Track &track) {
    for (size_t at = 0; at + 8 <= data.size();) {
        const size_t size = video::be32((const uint8_t *) data.data() + at);
        if (size < 8 || size > data.size() - at) return false;
        if (data.compare(at + 4, 4, "moov") == 0) {
            const std::vector<uint8_t> moov(data.begin() + at + 8, data.begin() + at + size);
            video::demuxMoov(moov, track); // "faux" sans image : seul le son nous interesse
            return !track.audio.empty();
        }
        at += size;
    }
    return false;
}

// Lit jusqu'a la fin ou l'arret demande ; renvoie false si le son n'a pas pu etre lu
static bool play(State &s) {
    const bool web = s.source.compare(0, 4, "http") == 0;
    std::string data;
    FILE *file = nullptr;
    CURLM *multi = nullptr;
    CURL *easy = nullptr;
    bool complete = false, broken = false;
    if (web) {
        multi = curl_multi_init();
        easy = curl_easy_init();
        if (easy) proxy::apply(easy);
        if (!multi || !easy) broken = true;
        else {
            curl_easy_setopt(easy, CURLOPT_URL, s.source.c_str());
            curl_easy_setopt(easy, CURLOPT_CAINFO, "/vol/content/cacert.pem");
            curl_easy_setopt(easy, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
            curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(easy, CURLOPT_FAILONERROR, 1L);
            curl_easy_setopt(easy, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(easy, CURLOPT_CONNECTTIMEOUT, 15L);
            {
                std::lock_guard<std::mutex> held(web::cookieLock);
                curl_easy_setopt(easy, CURLOPT_COOKIEFILE, s.jar.c_str());
                curl_easy_setopt(easy, CURLOPT_COOKIELIST, "RELOAD");
            }
            curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, receive);
            curl_easy_setopt(easy, CURLOPT_WRITEDATA, &data);
            curl_multi_add_handle(multi, easy);
        }
    } else if (!(file = fopen(s.source.c_str(), "rb"))) broken = true;

    bool ok = false;
    {
        video::Sound sound;
        ogg::Reader pages;
        video::Track track;
        AVCodecParserContext *parser = nullptr;
        ogg::Format format = ogg::UNKNOWN;
        bool opened = false, opus = false;
        size_t fed = 0, sample = 0, tag = 0;
        long long total = 0;
        std::vector<uint8_t> packet;
        while (!s.stop && !broken) {
            // ce qui arrive
            if (!complete && easy) {
                int running = 0;
                if (curl_multi_perform(multi, &running) != CURLM_OK) broken = true;
                if (!running) {
                    int left = 0;
                    while (CURLMsg *m = curl_multi_info_read(multi, &left))
                        if (m->msg == CURLMSG_DONE && m->data.result != CURLE_OK) broken = data.empty();
                    complete = true;
                }
                curl_off_t length = -1;
                if (curl_easy_getinfo(easy, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length) == CURLE_OK && length > 0) total = length;
            } else if (!complete && file) {
                char buf[32768];
                const size_t n = data.size() < LIMIT ? fread(buf, 1, sizeof buf, file) : 0;
                data.append(buf, n);
                if (!n) {
                    complete = true;
                    total = data.size();
                }
            }
            // quel format
            if (format == ogg::UNKNOWN) {
                tag = ogg::id3(data);
                if (data.size() >= tag + 12 || complete) {
                    format = ogg::format(data);
                    if (format == ogg::UNKNOWN) break;
                    if (format == ogg::MP3 || format == ogg::AAC) {
                        const AVCodecID id = format == ogg::MP3 ? AV_CODEC_ID_MP3 : AV_CODEC_ID_AAC;
                        parser = av_parser_init(id);
                        if (!parser || !sound.open("", id)) break;
                        opened = true;
                        fed = std::min(tag, data.size());
                    }
                }
            }
            if (!opened && format == ogg::OGG) {
                pages.read(data);
                if (!pages.packets.empty()) {
                    opus = pages.packets[0].compare(0, 8, "OpusHead") == 0;
                    const size_t headers = opus ? 2 : 3;
                    if (pages.packets.size() >= headers) {
                        opened = opus ? sound.open(pages.packets[0], AV_CODEC_ID_OPUS)
                                      : sound.open(ogg::vorbisSetup(pages.packets[0], pages.packets[1], pages.packets[2]), AV_CODEC_ID_VORBIS);
                        if (!opened) break;
                        pages.packets.erase(pages.packets.begin(), pages.packets.begin() + headers);
                    }
                }
            }
            if (!opened && format == ogg::MP4 && complete) {
                if (!readMp4(data, track) || !sound.open(track.audioConfig, track.audioCodec)) break;
                opened = true;
                s.duration = (float) track.audio.back().time;
            }
            // le decodage : une seconde et demie d'avance suffit
            bool dry = false; // plus rien a decoder pour l'instant
            for (int n = 0; opened && !s.paused && n < 400 && sound.waiting() < 1.5; n++) {
                if (parser) {
                    if (fed >= data.size()) { dry = true; break; }
                    const size_t size = std::min<size_t>(data.size() - fed, 4096);
                    std::vector<uint8_t> chunk(data.begin() + fed, data.begin() + fed + size);
                    chunk.resize(size + AV_INPUT_BUFFER_PADDING_SIZE, 0);
                    uint8_t *out = nullptr;
                    int length = 0;
                    const int used = av_parser_parse2(parser, sound.ctx, &out, &length, chunk.data(), size, AV_NOPTS_VALUE, AV_NOPTS_VALUE, 0);
                    if (used < 0 || (!used && !length)) { dry = true; break; }
                    fed += used;
                    if (length) {
                        packet.assign(out, out + length);
                        sound.feed(packet, sound.end);
                    }
                } else if (format == ogg::OGG) {
                    if (pages.packets.empty()) pages.read(data);
                    if (pages.packets.empty()) { dry = true; break; }
                    packet.assign(pages.packets.front().begin(), pages.packets.front().end());
                    pages.packets.pop_front();
                    sound.feed(packet, sound.end);
                } else {
                    if (sample >= track.audio.size()) { dry = true; break; }
                    const video::Sample &x = track.audio[sample++];
                    if ((uint64_t) x.offset + x.size > data.size()) continue;
                    packet.assign(data.begin() + x.offset, data.begin() + x.offset + x.size);
                    sound.feed(packet, sound.end);
                }
            }
            if (opened) {
                if (parser && total > 0 && sound.ctx->bit_rate > 0) s.duration = (float) ((total - (long long) tag) * 8.0 / sound.ctx->bit_rate);
                SDL_PauseAudioDevice(video::device, s.paused ? 1 : 0);
                if (sound.end > 0) {
                    s.phase = PLAYING;
                    s.position = (float) std::max(0.0, sound.heard());
                    ok = true;
                }
                if (complete && dry && sound.waiting() < 0.05) break; // fini
            } else if (complete && format != ogg::MP4) break;
            SDL_Delay(10);
        }
        if (parser) av_parser_close(parser);
    } // le son est rendu a la musique ici
    if (easy && multi) curl_multi_remove_handle(multi, easy);
    if (easy) curl_easy_cleanup(easy);
    if (multi) curl_multi_cleanup(multi);
    if (file) fclose(file);
    return ok;
}

static int run(void *user) {
    State &s = *(State *) user;
    const bool ok = play(s);
    s.phase = ok ? FINISHED : FAILED;
    return 0;
}

static void stop() {
    if (thread) {
        state->stop = true;
        SDL_WaitThread(thread, nullptr);
        thread = nullptr;
    }
    state.reset();
}
static void start(const std::string &source, const std::string &jar) {
    stop();
    state = std::make_shared<State>();
    state->source = source;
    state->jar = jar;
    state->name = nameOf(source);
    thread = SDL_CreateThreadWithStackSize(run, "audio", 256 * 1024, state.get());
    if (!thread) state->phase = FAILED;
}
// Un son occupe la sortie : la musique de fond attend
static bool busy() { return state && state->phase < FINISHED; }
static void toggle() {
    if (!state) return;
    if (state->phase == FINISHED) { // recommencer
        const std::string source = state->source, jar = state->jar;
        const bool saved = state->saved;
        start(source, jar);
        state->saved = saved;
    } else state->paused = !state->paused;
}
}
