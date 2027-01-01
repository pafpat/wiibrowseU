// Test PC de web.h (reseau requis) : sh tests/make-web-test.sh
#include <cstdio>
#include <cstdlib>
#include "../web.h"

static int bad = 0;
static void check(const char *name, bool ok) {
    printf("%s %s\n", ok ? "OK  " : "ECHEC", name);
    bad += !ok;
}

int main() {
    check("origine : port habituel", web::origin("https://Exemple.TEST/a?b") == "https://exemple.test:443");
    check("origine : page interne", web::origin("downloads") == "null");
    check("en-tete Origin", web::header("https://exemple.test:443") == "https://exemple.test");
    web::Cookie c;
    check("cookie simple", web::parseCookie("a=1", "www.exemple.test", true, 100, c) && c.domain == "www.exemple.test" && c.path == "/");
    c = web::Cookie();
    check("cookie domaine parent", web::parseCookie("a=1; Domain=exemple.test; Path=/x; Secure; Max-Age=50", "www.exemple.test", true, 100, c) &&
          c.domain == ".exemple.test" && c.path == "/x" && c.secure && c.expires == 150);
    check("domaine d'un autre site refuse", !web::parseCookie("a=1; domain=banque.test", "pirate.test", true, 100, c));
    check("domaine .test seul refuse", !web::parseCookie("a=1; domain=test", "pirate.test", true, 100, c));
    check("Secure refuse en http", !web::parseCookie("a=1; secure", "exemple.test", false, 100, c));
    check("chemin", web::pathMatch("/a", "/a/b") && !web::pathMatch("/a", "/ab") && web::pathMatch("/", "/ab"));

    std::string out;
    const char *open = "https://api.github.com/", *closed = "https://example.com/";
    check("meme site : lu", web::fetch("https://example.com/page", closed, "", "", "wwwiiu-test", out) && !out.empty());
    check("autre site sans autorisation : refuse", !web::fetch("https://exemple.test/", closed, "", "", "wwwiiu-test", out) && out.empty());
    check("autre site qui autorise : lu", web::fetch("https://exemple.test/", open, "", "", "wwwiiu-test", out) && !out.empty());
    check("page sans origine : regle entre sites", !web::fetch("downloads", closed, "", "", "wwwiiu-test", out));
    { // cookies ecrits par nous : ils se relisent, HttpOnly compris, et une liste vide ne vide rien
        const char *jar = "cookie-test.tmp";
        remove(jar);
        CURL *a = curl_easy_init();
        curl_easy_setopt(a, CURLOPT_COOKIEFILE, "");
        curl_easy_setopt(a, CURLOPT_COOKIELIST, "#HttpOnly_.exemple.test\tTRUE\t/\tTRUE\t2147483647\tSOCS\taccepte");
        curl_easy_setopt(a, CURLOPT_COOKIELIST, "exemple.test\tFALSE\t/\tFALSE\t0\tsession\t1");
        web::saveCookies(a, jar);
        curl_easy_cleanup(a);
        CURL *b = curl_easy_init(); // relu par une autre connexion, comme au lancement suivant
        curl_easy_setopt(b, CURLOPT_COOKIEFILE, jar);
        curl_easy_setopt(b, CURLOPT_COOKIELIST, "RELOAD");
        std::string all;
        curl_slist *list = nullptr;
        curl_easy_getinfo(b, CURLINFO_COOKIELIST, &list);
        for (curl_slist *l = list; l; l = l->next) all += std::string(l->data) + "\n";
        curl_slist_free_all(list);
        curl_easy_cleanup(b);
        check("cookies relus", all.find("#HttpOnly_.exemple.test") != std::string::npos && all.find("SOCS\taccepte") != std::string::npos && all.find("session\t1") != std::string::npos);
        CURL *empty = curl_easy_init();
        curl_easy_setopt(empty, CURLOPT_COOKIEFILE, "");
        web::saveCookies(empty, jar);
        curl_easy_cleanup(empty);
        FILE *f = fopen(jar, "r");
        check("liste vide : fichier garde", f && fseek(f, 0, SEEK_END) == 0 && ftell(f) > 60);
        if (f) fclose(f);
        remove(jar);
    }
    // relecture immediate du fichier par un autre fil (chargement en arriere-plan) : CURLOPT_COOKIELIST "RELOAD"
    {
        const char *jar = "/tmp/web-test-reload.txt";
        web::writeCookies({".example.com\tTRUE\t/\tFALSE\t0\tsession\tabc"}, jar);
        CURL *h = curl_easy_init();
        curl_easy_setopt(h, CURLOPT_COOKIEFILE, jar);
        curl_easy_setopt(h, CURLOPT_COOKIELIST, "RELOAD");
        check("cookies charges par RELOAD", web::cookieLines(h).size() == 1);
        curl_easy_setopt(h, CURLOPT_URL, "https://example.com/");
        curl_easy_setopt(h, CURLOPT_NOBODY, 1L);
        curl_easy_perform(h);
        check("toujours la apres la requete, sans doublon", web::cookieLines(h).size() == 1);
        curl_easy_setopt(h, CURLOPT_COOKIELIST, "ALL");
        curl_easy_reset(h); // la poignee est reutilisee pour la page suivante
        curl_easy_setopt(h, CURLOPT_COOKIEFILE, jar);
        curl_easy_setopt(h, CURLOPT_COOKIELIST, "RELOAD");
        check("poignee reutilisee : relus", web::cookieLines(h).size() == 1);
        curl_easy_cleanup(h);
    }
    printf("%d echec(s)\n", bad);
    return bad != 0;
}
