// Test PC de github.h : adresses, page des versions et installation d'un zip.
// sh tests/make-github-test.sh
#include "../github.h"
#include <iostream>

static int failures = 0;
static void check(bool ok, const std::string &what) {
    if (!ok) { failures++; std::cout << "ECHEC : " << what << "\n"; }
}
static std::string read(const std::string &file) {
    std::string out;
    FILE *f = fopen(file.c_str(), "rb");
    int c;
    while (f && (c = fgetc(f)) != EOF) out += (char) c;
    if (f) fclose(f);
    return out;
}

// argv : reponse de l'API, zip de test, dossier qui sert de carte SD
int main(int argc, char **argv) {
    using namespace gh;
    check(route("https://github.com/a/b").kind == REPO, "depot");
    check(route("https://github.com/a/b/releases").kind == RELEASES, "versions");
    check(route("https://github.com/a/b/releases/latest").kind == LATEST, "derniere");
    check(route("https://github.com/a/b/releases/tag/v1.0").tag == "v1.0", "etiquette");
    check(route("https://github.com/a/b/releases/download/v1/x.wuhb").kind == NONE, "fichier d'une version");
    check(route("https://github.com/a/b/Jeu.wuhb").kind == RELEASES, "nom de fichier apres le depot");
    check(route("https://github.com/a/b/releases/Jeu.wuhb").kind == RELEASES, "nom de fichier apres releases");
    check(apiUrl(route("https://github.com/a/b/releases/latest")).find("per_page") != std::string::npos, "derniere : liste");
    check(route("https://github.com/settings/profile").kind == NONE, "page de GitHub");
    check(route("https://example.com/a/b").kind == NONE, "autre site");
    check(direct("https://github.com/a/b/blob/main/x.wps") == "https://github.com/a/b/raw/main/x.wps", "fichier du depot");
    check(direct("https://github.com/a/b/blob/main/x.cpp") == "https://github.com/a/b/blob/main/x.cpp", "code source inchange");

    const std::vector<std::string> dirs = {"Jeu/monjeu"};
    check(targetFor("wiiu/environments/aroma/plugins/a.wps", {}) == "wiiu/environments/aroma/plugins/a.wps", "chemin SD");
    check(targetFor("sdcard/wiiu/apps/x.wuhb", {}) == "wiiu/apps/x.wuhb", "sous un dossier");
    check(targetFor("a.wps", {}) == "wiiu/environments/aroma/plugins/a.wps", "plugin seul");
    check(targetFor("dist/a.wms", {}) == "wiiu/environments/aroma/modules/a.wms", "module seul");
    check(targetFor("a.wuhb", {}) == "wiiu/apps/a.wuhb", "wuhb seul");
    check(targetFor("a.rpx", {}) == "wiiu/apps/a/a.rpx", "rpx seul");
    check(targetFor("99_autoboot.rpx", {}) == "wiiu/environments/aroma/modules/setup/99_autoboot.rpx", "module de demarrage");
    check(targetFor("Jeu/monjeu/icon.png", dirs) == "wiiu/apps/monjeu/icon.png", "dossier d'application");
    for (const char *bad : {"../x.wps", "wiiu/../x", "/wiiu/apps/x", "wiiu/wwwiiu/settings/beta-key.txt", "wiiu\\apps\\x.wuhb",
                            "c:/x.wps", "README.md", "__MACOSX/a.wps", "wiiu/apps/", "Wiiu/WwwiiU/cookies/x"})
        check(targetFor(bad, {}).empty(), std::string("refuse : ") + bad);

    if (argc > 1) {
        const std::string body = read(argv[1]);
        const std::string made = page(route("https://github.com/wiiu-env/AutobootModule/releases"), body, true);
        check(made.find("releases/download/") != std::string::npos, "lien d'un fichier dans la page");
        std::cout << made.substr(0, 600) << "\n";
    }
    check(page(route("https://github.com/a/b/releases"), "[]", true).find("publié de version") != std::string::npos, "sans version");
    check(page(route("https://github.com/a/b/releases"), "{\"message\":\"API rate limit exceeded\"}", false).find("an hour") != std::string::npos, "limite");

    if (argc > 3) {
        std::vector<Entry> entries;
        std::string error;
        check(list(argv[2], entries, error), "lecture du zip : " + error);
        for (const Entry &e : entries) std::cout << e.name << " -> " << e.target << " (" << e.size << ")\n";
        check(install(argv[2], entries, argv[3]), "installation");
        check(install(argv[2], entries, argv[3]), "reinstallation par-dessus");
        for (const Entry &e : entries) {
            const std::string file = std::string(argv[3]) + "/" + e.target;
            check(read(file).size() == e.size, "taille de " + e.target);
            check(!exists(file + ".new") && !exists(file + ".old"), "restes de " + e.target);
        }
        // un zip abime ne doit rien remplacer
        std::string broken = read(argv[2]);
        if (!entries.empty() && entries[0].packed > 8) {
            broken[entries[0].offset + 30 + entries[0].name.size() + 40 % entries[0].packed] ^= 0x55;
            const std::string copy = std::string(argv[3]) + "/broken.zip";
            FILE *f = fopen(copy.c_str(), "wb");
            fwrite(broken.data(), 1, broken.size(), f);
            fclose(f);
            const std::string kept = read(std::string(argv[3]) + "/" + entries[0].target);
            std::vector<Entry> again;
            check(list(copy, again, error) && !install(copy, again, argv[3]), "zip abime refuse");
            check(read(std::string(argv[3]) + "/" + entries[0].target) == kept, "fichier en place garde");
        }
    }
    std::cout << failures << " echec(s)\n";
    return failures != 0;
}
