// Test PC de dash.h, fmp4.h et hls.h (fMP4) :
//   g++ -std=c++17 -O1 -Wall -o /tmp/stream-test tests/stream-test.cpp && /tmp/stream-test
// Avec de vrais fichiers : stream-test init.mp4 segment.m4s [...]
#include <cstdio>
#include "../dash.h"
#include "../fmp4.h"
#include "../hls.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static std::string join(const std::string &base, const std::string &url) {
    if (url.compare(0, 4, "http") == 0) return url;
    return base.substr(0, base.rfind('/') + 1) + url;
}
static std::string number(uint64_t v, int bytes) {
    std::string out;
    for (int i = bytes - 1; i >= 0; i--) out += (char) (v >> (8 * i));
    return out;
}
static std::string box(const char *name, const std::string &body) { return number(body.size() + 8, 4) + name + body; }
static std::string full(const char *name, int version, uint32_t flags, const std::string &body) {
    return box(name, number(version, 1) + number(flags, 3) + body);
}

static std::string readAll(const char *path) {
    std::string out;
    FILE *f = fopen(path, "rb");
    char buf[65536];
    for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) out.append(buf, n);
    if (f) fclose(f);
    return out;
}
static void real(int argc, char **argv) {
    fmp4::Init init;
    const bool ok = fmp4::init(readAll(argv[1]), init);
    printf("init : %d, pistes %zu, protege %d\n", ok, init.tracks.size(), init.encrypted);
    for (const fmp4::Track &t : init.tracks) {
        printf("piste %d %s codec %d %dx%d profil %d niveau %d timescale %u config %zu o\n", t.id, t.video ? "image" : "son", (int) t.codec,
               t.width, t.height, t.profile, t.level, t.timescale, t.setup.size());
        uint64_t clock = 0;
        for (int i = 2; i < argc; i++) {
            const std::string data = readAll(argv[i]);
            std::vector<fmp4::Sample> samples;
            fmp4::fragment(data, t, samples, clock);
            size_t bytes = 0, keys = 0, bad = 0;
            double low = 1e18, high = -1e18;
            for (const fmp4::Sample &s : samples) {
                bytes += s.size;
                keys += s.key;
                low = std::min(low, s.time);
                high = std::max(high, s.time);
                if (t.video) {
                    std::vector<uint8_t> unit;
                    fmp4::annexB((const uint8_t *) data.data() + s.offset, s.size, t, s.key, unit);
                    bad += unit.size() < 5 || unit[0] || unit[1] || unit[2] || unit[3] != 1;
                }
            }
            printf("  %s : %zu echantillons (%zu cles, %zu illisibles) %zu o sur %zu, de %.3f a %.3f s\n", argv[i], samples.size(), keys, bad,
                   bytes, data.size(), samples.empty() ? 0 : low, samples.empty() ? 0 : high);
        }
    }
}

// Les morceaux a demander pour un vrai manifeste : "adresse debut fin" (fin 0 : tout le fichier)
static void show(const char *what, const dash::Rendition &r) {
    printf("%s trouve=%d %dx%d %ld bit/s %zu morceaux index=%d\n", what, r.found, r.width, r.height, r.bandwidth, r.pieces.size(), r.indexed);
    printf("%s init %s %llu %llu\n", what, r.init.url.c_str(), (unsigned long long) r.init.from, (unsigned long long) (r.init.ranged ? r.init.to : 0));
    for (size_t i = 0; i < r.pieces.size() && i < 2; i++)
        printf("%s piece %s %llu %llu\n", what, r.pieces[i].url.c_str(), (unsigned long long) r.pieces[i].from, (unsigned long long) (r.pieces[i].ranged ? r.pieces[i].to : 0));
}

int main(int argc, char **argv) {
    if (argc > 3 && std::string(argv[1]) == "--dash") {
        const dash::Plan p = dash::parse(readAll(argv[2]), argv[3], join);
        printf("manifeste valide=%d direct=%d protege=%d\n", p.valid, p.live, p.encrypted);
        show("image", p.video);
        show("son", p.audio);
        return 0;
    }
    if (argc > 2 && std::string(argv[1]) == "--hls") {
        const hls::Playlist p = hls::parse(readAll(argv[2]));
        const int c = hls::choose(p.variants);
        printf("qualites %zu, sons %zu, fmp4 %d, morceaux %zu, init %s %llu %llu\n", p.variants.size(), p.sounds.size(), p.fragmented, p.segments.size(),
               p.map.url.c_str(), (unsigned long long) p.map.from, (unsigned long long) p.map.length);
        if (c >= 0) printf("image %s %dx%d groupe %s\n", p.variants[c].url.c_str(), p.variants[c].width, p.variants[c].height, p.variants[c].audio.c_str());
        if (c >= 0) for (const hls::Sound &s : p.sounds)
            if (s.group == p.variants[c].audio) { printf("son %s\n", s.url.c_str()); break; }
        for (size_t i = 0; i < p.segments.size() && i < 2; i++)
            printf("piece %s %llu %llu\n", p.segments[i].url.c_str(), (unsigned long long) p.segments[i].from, (unsigned long long) p.segments[i].length);
        return 0;
    }
    if (argc > 2) { real(argc, argv); return 0; }
    // ---- DASH : modele avec numeros
    const std::string mpd = "<?xml version=\"1.0\"?><!-- c --><MPD type=\"static\" mediaPresentationDuration=\"PT1M2.5S\">"
        "<BaseURL>video/</BaseURL><Period>"
        "<AdaptationSet mimeType=\"video/mp4\"><SegmentTemplate timescale=\"1000\" duration=\"6000\" startNumber=\"1\" "
        "initialization=\"$RepresentationID$/init.mp4\" media=\"$RepresentationID$/seg-$Number%04d$.m4s\"/>"
        "<Representation id=\"low\" codecs=\"avc1.4d401e\" width=\"640\" height=\"360\" bandwidth=\"600000\"/>"
        "<Representation id=\"mid\" codecs=\"avc1.4d401f\" width=\"1280\" height=\"720\" bandwidth=\"1800000\"/>"
        "<Representation id=\"big\" codecs=\"avc1.640028\" width=\"1920\" height=\"1080\" bandwidth=\"5000000\"/>"
        "<Representation id=\"hevc\" codecs=\"hvc1.1\" width=\"640\" height=\"360\" bandwidth=\"700000\"/></AdaptationSet>"
        "<AdaptationSet contentType=\"audio\" mimeType=\"audio/mp4\"><Representation id=\"a\" codecs=\"mp4a.40.2\" bandwidth=\"128000\">"
        "<SegmentTemplate timescale=\"48000\" initialization=\"a-init.mp4\" media=\"a-$Time$.m4s\"><SegmentTimeline>"
        "<S t=\"0\" d=\"96000\" r=\"2\"/><S d=\"48000\"/></SegmentTimeline></SegmentTemplate></Representation></AdaptationSet>"
        "<AdaptationSet mimeType=\"text/vtt\"><Representation id=\"t\" bandwidth=\"1\"/></AdaptationSet></Period></MPD>";
    dash::Plan p = dash::parse(mpd, "https://cdn.test/films/a.mpd", join);
    expect(p.valid && !p.live && !p.encrypted && p.video.found && p.video.height == 720, "720p H.264 choisi, ni 1080p ni HEVC");
    expect(p.video.init.url == "https://cdn.test/films/video/mid/init.mp4" && p.video.pieces.size() == 11 &&
           p.video.pieces[0].url == "https://cdn.test/films/video/mid/seg-0001.m4s" && p.video.pieces[10].url.find("seg-0011") != std::string::npos,
           "adresses numerotees, BaseURL");
    expect(p.audio.found && p.audio.pieces.size() == 4 && p.audio.pieces[2].url.find("a-192000.m4s") != std::string::npos &&
           p.audio.pieces[3].url.find("a-288000.m4s") != std::string::npos, "frise des temps");
    // un seul fichier avec index
    p = dash::parse("<MPD mediaPresentationDuration=\"PT10S\"><Period><AdaptationSet><Representation id=\"v\" mimeType=\"video/mp4\" "
                    "codecs=\"avc1.4d401f\" width=\"854\" height=\"480\" bandwidth=\"900000\"><BaseURL>v.mp4?k=1&amp;s=2</BaseURL>"
                    "<SegmentBase indexRange=\"800-999\"><Initialization range=\"0-799\"/></SegmentBase></Representation></AdaptationSet></Period></MPD>",
                    "https://cdn.test/x.mpd", join);
    expect(p.video.found && p.video.indexed && p.video.init.to == 799 && p.video.index.from == 800 && p.video.index.url == "https://cdn.test/v.mp4?k=1&s=2" && !p.audio.found,
           "fichier unique avec index");
    // liste explicite, protection, direct
    p = dash::parse("<MPD><Period duration=\"PT8S\"><AdaptationSet mimeType=\"video/mp4\"><Representation id=\"v\" codecs=\"avc1.4d401f\" "
                    "width=\"640\" height=\"360\" bandwidth=\"1\"><SegmentList><Initialization sourceURL=\"i.mp4\"/><SegmentURL media=\"1.m4s\"/>"
                    "<SegmentURL mediaRange=\"10-19\"/></SegmentList></Representation></AdaptationSet></Period></MPD>", "https://c.test/a/m.mpd", join);
    expect(p.video.found && p.video.pieces.size() == 2 && p.video.pieces[1].ranged && p.video.pieces[1].from == 10 && p.video.pieces[1].to == 19 && p.video.pieces[0].url == "https://c.test/a/1.m4s", "liste de morceaux");
    p = dash::parse("<MPD><Period><AdaptationSet mimeType=\"video/mp4\"><ContentProtection schemeIdUri=\"urn:mpeg:dash:mp4protection:2011\"/>"
                    "<Representation id=\"v\" codecs=\"avc1.4d401f\" width=\"640\" height=\"360\"/></AdaptationSet></Period></MPD>", "https://c.test/m.mpd", join);
    expect(p.valid && p.encrypted && !p.video.found, "protection DRM reconnue et refusee");
    p = dash::parse("<MPD type=\"dynamic\" availabilityStartTime=\"2026-01-01T00:00:00Z\" minimumUpdatePeriod=\"PT3S\"><Period start=\"PT0S\">"
                    "<AdaptationSet mimeType=\"video/mp4\"><SegmentTemplate duration=\"2\" startNumber=\"1\" initialization=\"i.mp4\" media=\"$Number$.m4s\"/>"
                    "<Representation id=\"v\" codecs=\"avc1.4d401f\" width=\"640\" height=\"360\" bandwidth=\"1\"/></AdaptationSet></Period></MPD>",
                    "https://c.test/m.mpd", join, dash::date("2026-01-01T00:01:00Z"));
    expect(p.live && p.video.pieces.size() == 4 && p.video.pieces.back().number == 30 && p.refresh == 3, "direct : les derniers morceaux produits");
    expect(dash::seconds("P1DT2H3M4.5S") == 93784.5 && dash::date("1970-01-02T00:00:00Z") == 86400, "durees et dates");
    expect(!dash::parse("<html></html>", "x", join).valid && !dash::parse("<MPD><Period", "x", join).video.found, "fichier casse");

    // ---- fMP4 : un segment d'initialisation et un fragment fabriques
    const std::string sps("\x67\x4d\x40\x1f", 4), pps("\x68\xee\x3c\x80", 4);
    const std::string avcc = box("avcC", std::string("\x01\x4d\x40\x1f\xff\xe1", 6) + number(sps.size(), 2) + sps + std::string("\x01", 1) + number(pps.size(), 2) + pps);
    const std::string avc1 = box("avc1", std::string(24, 0) + number(640, 2) + number(360, 2) + std::string(50, 0) + avcc);
    const std::string stbl = box("stbl", full("stsd", 0, 0, number(1, 4) + avc1));
    const std::string trak = box("trak", full("tkhd", 0, 7, number(0, 4) + number(0, 4) + number(1, 4) + std::string(68, 0)) +
                                 box("mdia", full("mdhd", 0, 0, number(0, 8) + number(1000, 4) + std::string(8, 0)) +
                                             full("hdlr", 0, 0, number(0, 4) + "vide" + std::string(13, 0)) + box("minf", stbl)));
    const std::string start = box("ftyp", "isom") + box("moov", trak + box("mvex", full("trex", 0, 0, number(1, 4) + number(1, 4) + number(40, 4) + number(0, 4) + number(0x10000, 4))));
    fmp4::Init init;
    expect(fmp4::init(start, init) && init.tracks.size() == 1 && init.tracks[0].video && init.tracks[0].codec == fmp4::H264 &&
           init.tracks[0].width == 640 && init.tracks[0].profile == 0x4d && init.tracks[0].level == 0x1f && !init.encrypted, "initialisation lue");
    const std::string nal1 = number(3, 4) + "\x65" "ab", nal2 = number(2, 4) + "\x41" "c";
    auto moof = [&](int offset) {
        return box("moof", full("mfhd", 0, 0, number(1, 4)) +
                   box("traf", full("tfhd", 0, 0x20000, number(1, 4)) + full("tfdt", 1, 0, number(5000, 8)) +
                               full("trun", 1, 0xa05, number(2, 4) + number(offset, 4) + number(0, 4) + number(nal1.size(), 4) + number(0, 4) +
                                    number(nal2.size(), 4) + number((uint32_t) -20, 4))));
    };
    const std::string segment = moof((int) moof(0).size() + 8) + box("mdat", nal1 + nal2);
    uint64_t clock = 0;
    std::vector<fmp4::Sample> samples;
    fmp4::fragment(segment, init.tracks[0], samples, clock);
    expect(samples.size() == 2 && samples[0].size == nal1.size() && samples[0].time == 5.0 && samples[0].key && samples[1].time == 5.02 && !samples[1].key && clock == 5080,
           "echantillons : places, temps, images cles");
    std::vector<uint8_t> unit;
    if (samples.size() == 2) fmp4::annexB((const uint8_t *) segment.data() + samples[0].offset, samples[0].size, init.tracks[0], true, unit);
    expect(unit.size() == 8 + 8 + 4 + 3 && unit[3] == 1 && unit[4] == 0x67 && unit.back() == 'b', "image au format annexe B");
    std::vector<fmp4::Sample> none;
    for (size_t cut = 0; cut < segment.size(); cut += 7) fmp4::fragment(segment.substr(0, cut), init.tracks[0], none, clock);
    for (size_t cut = 0; cut < start.size(); cut += 5) { fmp4::Init broken; fmp4::init(start.substr(0, cut), broken); }
    expect(true, "fichiers tronques sans plantage");
    // index sidx
    const std::string sidx = full("sidx", 0, 0, number(1, 4) + number(1000, 4) + number(0, 4) + number(0, 4) + number(0, 2) + number(2, 2) +
                                  number(500, 4) + number(4000, 4) + number(0x90000000u, 4) + number(700, 4) + number(2000, 4) + number(0x90000000u, 4));
    const std::vector<fmp4::Range> ranges = fmp4::index(sidx, 800);
    expect(ranges.size() == 2 && ranges[0].from == 800 + sidx.size() && ranges[1].from == ranges[0].from + 500 && ranges[1].size == 700 && ranges[0].duration == 4, "index sidx");

    // ---- HLS fMP4
    const hls::Playlist master = hls::parse("#EXTM3U\n#EXT-X-MEDIA:TYPE=AUDIO,GROUP-ID=\"aud\",NAME=\"fr\",DEFAULT=YES,URI=\"a.m3u8\"\n"
                                            "#EXT-X-STREAM-INF:BANDWIDTH=900000,CODECS=\"avc1.4d401f,mp4a.40.2\",RESOLUTION=854x480,AUDIO=\"aud\"\nv.m3u8\n");
    expect(master.variants.size() == 1 && master.variants[0].audio == "aud" && master.sounds.size() == 1 && master.sounds[0].url == "a.m3u8" && master.sounds[0].preferred,
           "son a part");
    const hls::Playlist media = hls::parse("#EXTM3U\n#EXT-X-TARGETDURATION:4\n#EXT-X-MAP:URI=\"f.mp4\",BYTERANGE=\"700@0\"\n"
                                           "#EXTINF:4,\n#EXT-X-BYTERANGE:1000@700\nf.mp4\n#EXTINF:4,\n#EXT-X-BYTERANGE:500\nf.mp4\n#EXT-X-ENDLIST\n");
    const std::vector<hls::Variant> dolby = {{"a", "avc1.64001e,mp4a.40.2", "", 768, 432, 1200000}, {"b", "avc1.64001e,ac-3", "", 768, 432, 1400000}};
    expect(hls::choose(dolby) == 0 && hls::choose({dolby[1]}) == 0, "son AAC prefere au Dolby");
    expect(media.fragmented && media.map.url == "f.mp4" && media.map.length == 700 && media.segments.size() == 2 && media.segments[0].from == 700 &&
           media.segments[1].from == 1700 && media.segments[1].length == 500 && media.ended && !media.encrypted, "morceaux d'un fichier");
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
