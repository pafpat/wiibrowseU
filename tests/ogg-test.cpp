// Test PC de ogg.h :
//   g++ -std=c++17 -O1 -Wall -o /tmp/ogg-test tests/ogg-test.cpp && /tmp/ogg-test
#include <cstdio>
#include <vector>
#include "../ogg.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
// une page : drapeaux, numero de flux, morceaux (longueurs de la table) et contenu
static std::string page(int flags, int serial, const std::vector<int> &lacing, const std::string &body) {
    std::string out = "OggS";
    out += (char) 0;
    out += (char) flags;
    out += std::string(8, 0); // position
    for (int i = 0; i < 4; i++) out += (char) (serial >> (8 * i));
    out += std::string(8, 0); // numero de page, somme de controle
    out += (char) lacing.size();
    for (int n : lacing) out += (char) n;
    return out + body;
}

int main() {
    const std::string head = "OpusHead" + std::string(11, 1), big(300, 'x');
    const std::string file = page(2, 7, {(int) head.size()}, head) + page(2, 9, {5}, "other") +
                             page(0, 7, {3, 255}, "abc" + big.substr(0, 255)) + page(0, 9, {2}, "no") +
                             page(1, 7, {45, 0}, big.substr(255)) + page(4, 7, {1}, "z");
    ogg::Reader whole;
    whole.read(file);
    expect(whole.packets.size() == 4 && whole.packets[0] == head && whole.packets[1] == "abc", "paquets du flux audio seulement");
    expect(whole.packets.size() == 4 && whole.packets[2] == big && whole.packets[3] == "z" && whole.ended, "paquet a cheval sur deux pages");
    ogg::Reader slow;
    std::string got;
    for (char c : file) {
        got += c;
        slow.read(got);
    }
    expect(slow.packets == whole.packets, "recu octet par octet : pareil");
    ogg::Reader dirty;
    dirty.read("junk junk" + file);
    expect(dirty.packets == whole.packets, "octets avant la premiere page ignores");

    expect(ogg::format("OggS........") == ogg::OGG && ogg::format(std::string("\0\0\0\x20" "ftypM4A ", 12)) == ogg::MP4, "ogg et mp4");
    expect(ogg::format("\xff\xfb\x90\x64") == ogg::MP3 && ogg::format("\xff\xf1\x50\x80") == ogg::AAC, "mp3 et aac");
    const std::string tag = std::string("ID3\x04\0\0\0\0\x01\x00", 10) + std::string(128, 0) + "\xff\xfb\x90\x64";
    expect(ogg::id3(tag) == 138 && ogg::format(tag) == ogg::MP3, "etiquette ID3 sautee");
    expect(ogg::format("<html><body>") == ogg::UNKNOWN, "autre chose refuse");

    const std::string setup = ogg::vorbisSetup(std::string(30, 'a'), std::string(300, 'b'), "cc");
    expect(setup.size() == 1 + 1 + 2 + 30 + 300 + 2 && setup[0] == 2 && setup[1] == 30 && (unsigned char) setup[2] == 255 && setup[3] == 45, "en-tetes vorbis");
    const uint8_t dops[] = {0, 2, 0x01, 0x38, 0, 0, 0xbb, 0x80, 0, 0, 0};
    const std::string opus = ogg::opusHead(dops, sizeof dops);
    expect(opus.size() == 19 && opus[9] == 2 && opus[10] == 0x38 && opus[11] == 0x01 && (unsigned char) opus[12] == 0x80 && (unsigned char) opus[13] == 0xbb, "en-tete opus");

    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
