// Son des videos et du lecteur audio : decodage par FFmpeg (libavcodec, LGPL 2.1 : AAC, MP3, Opus, Vorbis),
// sortie par le peripherique SDL de la musique.
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/mem.h>
}

namespace video {

static SDL_AudioDeviceID device = 0; // ouvert par main.cpp ; 0 : pas de son
static SDL_AudioSpec deviceSpec;

struct Sound {
    AVCodecContext *ctx = nullptr;
    AVPacket *packet = nullptr;
    AVFrame *frame = nullptr;
    SDL_AudioStream *convert = nullptr;
    int rate = 0, channels = 0;
    double end = 0; // heure de la fin du son deja mis en file
    bool broken = false;

    // config : ce que le conteneur donne au decodeur ("AudioSpecificConfig", "OpusHead"...), ou vide
    bool open(const std::string &config, AVCodecID id = AV_CODEC_ID_AAC) {
        const AVCodec *codec = avcodec_find_decoder(id);
        if (!device || !codec) return false;
        ctx = avcodec_alloc_context3(codec);
        packet = av_packet_alloc();
        frame = av_frame_alloc();
        if (!ctx || !packet || !frame) return false;
        if (!config.empty()) {
            ctx->extradata = (uint8_t *) av_mallocz(config.size() + AV_INPUT_BUFFER_PADDING_SIZE);
            if (!ctx->extradata) return false;
            memcpy(ctx->extradata, config.data(), config.size());
            ctx->extradata_size = config.size();
        }
        if (avcodec_open2(ctx, codec, nullptr) < 0) return false;
        SDL_ClearQueuedAudio(device);
        SDL_PauseAudioDevice(device, 1);
        return true;
    }
    // secondes de son pas encore jouees
    double waiting() const {
        const int frameBytes = deviceSpec.channels * SDL_AUDIO_BITSIZE(deviceSpec.format) / 8;
        return SDL_GetQueuedAudioSize(device) / (double) (frameBytes * deviceSpec.freq);
    }
    double heard() const { return end - waiting(); }

    void feed(const std::vector<uint8_t> &data, double time) {
        if (broken || data.empty() || data.size() > 64 * 1024) return;
        std::vector<uint8_t> padded(data);
        padded.resize(data.size() + AV_INPUT_BUFFER_PADDING_SIZE, 0);
        packet->data = padded.data();
        packet->size = data.size();
        if (avcodec_send_packet(ctx, packet) < 0) return; // trame abimee : on passe
        while (avcodec_receive_frame(ctx, frame) == 0) play(time);
    }
    void play(double time) {
        const int n = frame->ch_layout.nb_channels, samples = frame->nb_samples;
        if (frame->format != AV_SAMPLE_FMT_FLTP || n < 1 || n > 6 || frame->sample_rate < 8000) return;
        if (!convert || rate != frame->sample_rate || channels != n) {
            if (convert) SDL_FreeAudioStream(convert);
            rate = frame->sample_rate;
            channels = n;
            convert = SDL_NewAudioStream(AUDIO_F32SYS, n, rate, deviceSpec.format, deviceSpec.channels, deviceSpec.freq);
            if (!convert) { broken = true; return; }
        }
        std::vector<float> mixed((size_t) samples * n);
        for (int c = 0; c < n; c++) {
            const float *from = (const float *) frame->extended_data[c];
            for (int i = 0; i < samples; i++) mixed[(size_t) i * n + c] = from[i];
        }
        SDL_AudioStreamPut(convert, mixed.data(), mixed.size() * sizeof(float));
        const int ready = SDL_AudioStreamAvailable(convert);
        if (ready > 0) {
            std::vector<uint8_t> out(ready);
            const int got = SDL_AudioStreamGet(convert, out.data(), ready);
            if (got > 0) SDL_QueueAudio(device, out.data(), got);
        }
        end = time + (double) samples / rate;
    }
    ~Sound() {
        if (device && ctx) {
            SDL_PauseAudioDevice(device, 1);
            SDL_ClearQueuedAudio(device);
        }
        if (convert) SDL_FreeAudioStream(convert);
        av_frame_free(&frame);
        av_packet_free(&packet);
        avcodec_free_context(&ctx);
    }
};
}
