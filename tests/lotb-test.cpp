// Test PC de paint.h et webfont.h :
//   g++ -std=c++17 -O1 -Wall -o /tmp/lotb-test tests/lotb-test.cpp && /tmp/lotb-test
#include <cstdio>
#include "../paint.h"
#include "../webfont.h"
#include "../proxy.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static std::string join(const std::string &base, const std::string &url) {
    if (url.compare(0, 4, "http") == 0) return url;
    return base.substr(0, base.rfind('/') + 1) + url;
}

int main() {
    // coins arrondis
    const paint::Radii r = paint::fit({20, 20, 20, 20, 20, 20, 20, 20}, 100, 60);
    expect(paint::round(r), "boite arrondie reconnue");
    expect(paint::span(0, 100, 60, r).left > 10 && paint::span(30, 100, 60, r).left == 0, "coin retire en haut, rien au milieu");
    expect(paint::span(0, 100, 60, r).right < 90 && paint::span(59, 100, 60, r).left > 10, "les quatre coins");
    const paint::Radii big = paint::fit({999, 999, 999, 999, 999, 999, 999, 999}, 40, 40);
    expect(big.tlx == 20 && big.bry == 20, "rayons trop grands reduits");
    // degrades
    const std::vector<paint::Stop> two = {{0, {255, 0, 0, 255}}, {1, {0, 0, 255, 255}}};
    const paint::Rgba mid = paint::colorAt(two, 0.5f);
    expect(mid.r == 128 && mid.b == 128 && mid.a == 255, "melange au milieu");
    expect(paint::colorAt(two, -3).r == 255 && paint::colorAt(two, 9).b == 255, "avant et apres les arrets");
    const paint::Rgba faded = paint::colorAt({{0, {200, 0, 0, 255}}, {1, {0, 0, 0, 0}}}, 0.5f);
    expect(faded.r == 200 && faded.a == 128, "vers le transparent sans frange sombre");
    paint::Gradient g{paint::LINEAR, 50, 0, 50, 100, two};
    int tw = 0, th = 0;
    paint::size(g, 800, 100, tw, th);
    expect(tw == 1 && th == 100, "degrade vertical : image d'une colonne");
    std::vector<uint8_t> px(tw * th * 4);
    paint::fill(px.data(), tw, th, 800, 100, g);
    expect(px[0] > 250 && px[2] < 5 && px[99 * 4] < 5 && px[99 * 4 + 2] > 250, "rouge en haut, bleu en bas");
    paint::Gradient round{paint::RADIAL, 50, 50, 50, 50, two};
    paint::size(round, 100, 100, tw, th);
    px.assign(tw * th * 4, 0);
    paint::fill(px.data(), tw, th, 100, 100, round);
    expect(px[(50 * 100 + 50) * 4] > 240 && px[2] > 250, "radial : centre et coin");

    // @font-face
    const std::string css = "/* @font-face { font-family: fausse; src: url(x.ttf) } */"
        "@font-face{font-family:'Open Sans';font-weight:400;src:url(cyr.woff2) format('woff2');unicode-range:U+0400-045F, U+0490}"
        "@font-face{font-family:'Open Sans';font-weight:400;src:url(lat.woff2) format('woff2');unicode-range:U+0000-00FF, U+0131}"
        "@font-face { font-family: \"Open Sans\"; font-weight: 700; src: local('x'), url('b.eot'); src: url('b.eot?#iefix') format('embedded-opentype'), url(\"b.woff\") format(\"woff\"), url(b.svg#a) format('svg'); }"
        "@font-face{font-family:Var;font-weight:100 900;font-style:italic;src:url(https://cdn.test/v.ttf)}";
    std::vector<webfont::Face> faces;
    webfont::parse(css, "https://site.test/css/main.css", join, faces);
    expect(faces.size() == 3, "trois polices latines gardees");
    const webfont::Face *f = webfont::pick(faces, "open sans", 400, false);
    expect(f && f->urls.size() == 1 && f->urls[0] == "https://site.test/css/lat.woff2", "sous-ensemble latin, adresse absolue");
    f = webfont::pick(faces, "open sans", 800, false);
    expect(f && f->urls.size() == 1 && f->urls[0] == "https://site.test/css/b.woff", "gras : woff, ni eot ni svg");
    f = webfont::pick(faces, "var", 650, true);
    expect(f && f->low == 100 && f->high == 900 && f->italic, "police variable");
    expect(!webfont::pick(faces, "arial", 400, false), "famille absente");
    const std::vector<std::string> names = webfont::families("'Open Sans', \"Roboto Mono\" , sans-serif");
    expect(names.size() == 3 && names[0] == "open sans" && names[1] == "roboto mono", "liste de familles");
    expect(webfont::styles("<style>a{}</style><p><STYLE type=x>b{}</STYLE>") == "a{}\nb{}\n", "balises style");

    // data: et SVG
    std::string type;
    expect(webfont::dataUrl("data:text/plain;base64,Ym9uam91cg==", &type) == "bonjour" && type == "text/plain", "data base64");
    expect(webfont::dataUrl("data:image/svg+xml,%3Csvg%3E%3C/svg%3E") == "<svg></svg>", "data avec %");
    int w = 0, h = 0;
    webfont::svgSize("<?xml?><svg xmlns='a' width=\"24\" height='30px'>", w, h);
    expect(w == 24 && h == 30, "taille annoncee");
    webfont::svgSize("<svg viewBox=\"0 0 512 256\" width=\"100%\">", w, h);
    expect(w == 512 && h == 256, "taille par le viewBox");
    webfont::svgSize("<svg stroke-width=\"2\" viewBox=\"0,0,20,10\" width=\"40\">", w, h);
    expect(w == 40 && h == 20, "hauteur deduite, stroke-width ignore");
    const std::string ink = webfont::svgColored("<svg viewBox=\"0 0 1 1\"><path stroke=\"currentColor\"/></svg>", "#112233", "#445566");
    expect(ink.find("stroke=\"#112233\"") != std::string::npos && ink.find("<svg fill=\"#445566\"") == 0, "couleurs posees");
    expect(webfont::svgColored("<svg fill=\"none\">", "#000000", "#445566") == "<svg fill=\"none\">", "remplissage garde");

    // <audio> remplace par un bouton
    const std::string page = webfont::audioLinks("<p><audio controls><source src=\"son.mp3\" type=\"audio/mpeg\"></audio> et <AUDIO src='https://a.test/b.ogg?x=1&amp;y=2'></AUDIO><audio></audio></p>", "https://site.test/d/p.html", join, "Play");
    expect(page.find("href=\"https://site.test/d/son.mp3#wiiu-audio\"") != std::string::npos, "source relative");
    expect(page.find("href=\"https://a.test/b.ogg?x=1&y=2#wiiu-audio\"") != std::string::npos && page.find("<audio") == std::string::npos && page.find("<AUDIO") == std::string::npos, "src sur la balise, balises vides retirees");

    expect(proxy::normalize(" socks5://a.test:1080/ ") == "socks5h://a.test:1080" && proxy::normalize("1.2.3.4:8080") == "http://1.2.3.4:8080" && proxy::normalize("https://u:p@h:1") == "https://u:p@h:1", "adresses de proxy");
    expect(proxy::normalize("ftp://a").empty() && proxy::normalize("a b").empty() && proxy::normalize("http://a/chemin").empty() && proxy::normalize("").empty(), "adresses refusees");
    expect(proxy::shown("socks5h://moi:secret@h:1") == "socks5h://moi:***@h:1" && proxy::shown("http://h:1") == "http://h:1", "mot de passe masque");
    expect(proxy::field("ip=1.2.3.4\nloc=NL\n", "loc") == "NL" && proxy::field("ip=1.2.3.4\n", "loc").empty(), "pays lu");
    std::string video = webfont::videoSizes("<video width=\"640\" height=360 src=a></video><VIDEO width=100%>");
    expect(video.find("<video style=\"width:640px;height:360px\"") == 0 && video.find("<VIDEO width") != std::string::npos, "place des videos");
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
