// Test PC de reader.h
#include <cstdio>
#include "../reader.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok  " : "ECHEC", what);
    failed += !ok;
}

int main(int argc, char **argv) {
    if (argc > 1) { // essai sur un vrai fichier
        std::string html;
        FILE *f = fopen(argv[1], "rb");
        char buf[65536];
        for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) html.append(buf, n);
        const std::string out = reader::extract(html);
        printf("titre : %s\nentree %zu o, sortie %zu o\n%.600s\n", reader::title(html).c_str(), html.size(), out.size(), out.c_str());
        return 0;
    }
    std::string long_text;
    for (int i = 0; i < 40; i++) long_text += "Une phrase de texte assez longue. ";
    const std::string page = "<html><head><title>  Mon\n  titre </title><style>p{}</style></head><body><nav><a href=x>menu</a></nav>"
        "<script>var a='<p>pas ca</p>';</script><!-- <p>commentaire</p> --><article><h2>Partie</h2><p class=\"a>b\">" + long_text +
        "<a href='/lien?a=1' onclick=alert(1)>suite</a> 2 < 3</p><img src=\"/i.png\" onerror=x><a href=\"javascript:x()\">js</a>"
        "<aside>pub<aside>encore</aside>fin</aside><p>apres</p></article><footer>pied</footer></body></html>";
    const std::string out = reader::extract(page);
    auto has = [&](const char *s) { return out.find(s) != std::string::npos; };
    expect(reader::title(page) == "Mon titre", "titre");
    expect(has("<h1>Mon titre</h1>") && has("<h2>Partie</h2>"), "titres gardes");
    expect(has("<a href=\"/lien?a=1\">suite</a>"), "lien sans autre attribut");
    expect(!has("menu") && !has("pas ca") && !has("commentaire") && !has("pied"), "menu, script, commentaire, pied retires");
    expect(!has("pub") && !has("encore") && !has("fin</") && has("apres"), "blocs imbriques retires");
    expect(has("2 &lt; 3"), "chevron dans le texte");
    expect(has("<img src=\"/i.png\"") && !has("onerror") && !has("javascript:"), "image et liens nettoyes");
    expect(reader::extract("<body><p>court</p></body>").empty(), "page trop courte");
    expect(reader::extract("<body><p").empty() && reader::title("<title>").empty(), "HTML casse");
    return failed ? 1 : 0;
}
