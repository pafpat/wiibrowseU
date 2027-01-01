// Test PC de hls.h : hls-test liste.m3u8 [segment.ts ...]
#include <cstdio>
#include "../hls.h"

static std::string readAll(const char *path) {
    std::string out;
    FILE *f = fopen(path, "rb");
    char buf[65536];
    for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) out.append(buf, n);
    if (f) fclose(f);
    return out;
}

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    const hls::Playlist p = hls::parse(readAll(argv[1]));
    printf("liste : valide=%d qualites=%zu segments=%zu fini=%d chiffre=%d fmp4=%d\n", p.valid, p.variants.size(),
           p.segments.size(), p.ended, p.encrypted, p.fragmented);
    const int c = hls::choose(p.variants);
    if (c >= 0) printf("choisie : %dx%d %ld bit/s %s\n", p.variants[c].width, p.variants[c].height, p.variants[c].bandwidth, p.variants[c].url.c_str());
    hls::TsDemux demux;
    std::deque<hls::Unit> units;
    for (int i = 2; i < argc; i++) {
        const std::string data = readAll(argv[i]);
        // par petits morceaux, comme ils arrivent du reseau
        for (size_t at = 0; at < data.size(); at += 1371)
            demux.feed((const uint8_t *) data.data() + at, std::min<size_t>(1371, data.size() - at), units);
        demux.flush(units);
    }
    if (argc < 3) return 0;
    hls::Sps sps;
    bool got = false;
    double low = 1e9, high = -1e9;
    size_t biggest = 0, startCodes = 0, aud = 0, delimiters = 0;
    std::vector<double> times;
    for (const hls::Unit &u : units) {
        if (!got) got = hls::readSps(u.data, sps);
        low = std::min(low, u.time);
        high = std::max(high, u.time);
        biggest = std::max(biggest, u.data.size());
        times.push_back(u.time);
        aud += u.data.size() > 5 && !u.data[0] && !u.data[1] && ((u.data[2] == 1 && (u.data[3] & 31) == 9) || (!u.data[2] && u.data[3] == 1 && (u.data[4] & 31) == 9));
        for (size_t k = 0; k + 3 < u.data.size(); k++) delimiters += !u.data[k] && !u.data[k + 1] && u.data[k + 2] == 1 && (u.data[k + 3] & 31) == 9;
        startCodes += u.data.size() > 4 && u.data[0] == 0 && u.data[1] == 0 && (u.data[2] == 1 || (u.data[2] == 0 && u.data[3] == 1));
    }
    printf("images=%zu (annex B : %zu) de %.2f a %.2f s, plus grosse=%zu o\n", units.size(), startCodes, low, high, biggest);
    std::sort(times.begin(), times.end());
    double gap = 0;
    size_t same = 0;
    for (size_t i = 1; i < times.size(); i++) { gap = std::max(gap, times[i] - times[i - 1]); same += times[i] - times[i - 1] < 0.001; }
    printf("commencant par AUD=%zu, AUD au total=%zu, ecart max entre images=%.3f s, heures en double=%zu\n", aud, delimiters, gap, same);
    printf("sps=%d : %dx%d profil %d niveau %d\n", got, sps.width, sps.height, sps.profile, sps.level);
    printf("son : %zu trames AAC de %.2f a %.2f s\n", demux.audio.size(), demux.audio.empty() ? 0 : demux.audio.front().time, demux.audio.empty() ? 0 : demux.audio.back().time);
    return 0;
}
