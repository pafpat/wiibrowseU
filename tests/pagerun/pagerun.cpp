// Ouvre une page avec le moteur de wwwiiu (litehtml + QuickJS + le DOM de js.h) et dit ce qui lui manque.
//   sh tests/pagerun/make.sh && /tmp/pagerun URL [secondes] [code a executer a la fin]
#include "host.h"

int main(int argc, char **argv) {
    if (argc < 2) return 2;
    curl_global_init(CURL_GLOBAL_DEFAULT);
    remove(cookieFile().c_str());
    const std::string wanted = argv[1];
    const int seconds = argc > 2 ? atoi(argv[2]) : 10;
    static HostView view;
    js::framesOn = true;
    js::frameHost.fetch = [](const std::string &url, const std::string &referer, std::string &html, std::string &final) {
        long status = 0;
        html = hostGet(url, referer, &status, &final);
        if (getenv("PAGERUN_SKELETON")) { // la page du cadre sans ses scripts
            std::string bare = html;
            for (size_t a = bare.find("<script"); a != std::string::npos; a = bare.find("<script", a + 9)) {
                const size_t b = bare.find("</script>", a);
                if (b == std::string::npos) break;
                const size_t open = bare.find('>', a) + 1;
                bare.replace(open, b - open, "...");
            }
            const size_t h = bare.find("</head>");
            fprintf(stdout, "[skeleton %zu] %.1500s\n", bare.size(), bare.c_str() + (h == std::string::npos ? 0 : h));
        }
        // PAGERUN_FRAME="colonne,colonne" : le code du premier script du cadre a ces endroits
        if (const char *at = getenv("PAGERUN_FRAME")) {
            const size_t open = html.find("<script"), from = open == std::string::npos ? open : html.find('>', open) + 1;
            for (const char *p = at; p && from != std::string::npos; p = strchr(p, ','), p = p ? p + 1 : p) {
                const size_t col = atoi(p);
                if (from + col < html.size()) fprintf(stdout, "[frame %zu] %.420s\n", col, html.substr(from + (col > 260 ? col - 260 : 0), 420).c_str());
            }
        }
        return !html.empty() && status < 500;
    };
    js::frameHost.make = [](const std::string &html, const std::string &, litehtml::document::ptr &document) -> std::shared_ptr<void> {
        document = litehtml::document::createFromString(html.c_str(), &view);
        document->render(1280);
        return std::shared_ptr<void>((void *) document.get(), [keep = document](void *) {});
    };
    js::frameHost.changed = [](void *p, bool) { litehtml::document *d = (litehtml::document *) p; d->restyle(); d->render(1280); };
    js::verbose = true;
    js::stackLimit = (getenv("PAGERUN_STACK") ? atoi(getenv("PAGERUN_STACK")) : 1536) * 1024;
    const std::string referrer = getenv("PAGERUN_REFERER") ? getenv("PAGERUN_REFERER") : "";
    js::frameReferrer = referrer;
    js::patience = 15000;
    js::debugPrelude = "console.log = console.warn = console.error = console.info = (...a) => __hlog(a.map(x => x && x.stack ? x + ' ' + x.stack : String(x)).join(' ').slice(0, 400));";
    if (getenv("PAGERUN_MISSING")) { // signaler les objets demandes et absents
        FILE *f = fopen("tests/pagerun/missing.js", "rb");
        char buf[4096];
        for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) js::debugPrelude.append(buf, n);
        if (f) fclose(f);
    }
    long status = 0;
    std::string url;
    const std::string html = wanted.compare(0, 4, "http") == 0 ? hostGet(wanted, referrer, &status, &url) : [&] {
        std::string s;
        FILE *f = fopen(wanted.c_str(), "rb");
        char buf[4096];
        for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) s.append(buf, n);
        if (f) fclose(f);
        url = "https://wwwiiu.18112012.xyz/essai.html";
        return s;
    }();
    fprintf(stdout, "[page] %ld %zu octets\n", status, html.size());
    litehtml::document::ptr doc = litehtml::document::createFromString(html.c_str(), &view);
    doc->render(1280);
    js::run(doc, url, url, html);
    const Uint32 end = SDL_GetTicks() + seconds * 1000;
    while (SDL_GetTicks() < end) {
        js::tick();
        if (js::dirty) { js::dirty = false; doc->restyle(); doc->render(1280); }
        if (!js::navigation.empty()) {
            fprintf(stdout, "[navigation] %s\n", js::navigation.c_str());
            js::navigation.clear();
        }
        SDL_Delay(10);
    }
    if (argc > 3) js::eval(std::string("__hlog(String(") + argv[3] + "))", 3000);
    if (const char *code = getenv("PAGERUN_INFRAME")) // du code execute dans le premier cadre
        if (!js::frames.empty()) js::inFrame(*js::frames[0], [&] { js::eval(std::string("try { __hlog(String(") + code + ")) } catch (e) { __hlog(String(e)) }", 3000); });
    fprintf(stdout, "[mse] %zu images (%.2f a %.2f s), %zu trames de son (%.2f s), codecs %d/%d, config son %zu octets, fini %d, premiere image %zu octets\n", mse::state.pictures.size(), mse::state.pictures.empty() ? 0 : mse::state.pictures.front().time, mse::state.pictures.empty() ? 0 : mse::state.pictures.back().time, mse::state.voices.size(), mse::state.voices.empty() ? 0 : mse::state.voices.back().time, (int) mse::state.picture.codec, (int) mse::state.voice.codec, mse::state.voice.setup.size(), (int) mse::state.ended, mse::state.pictures.empty() ? 0 : mse::state.pictures.front().data.size());
    fprintf(stdout, "[cpu] %.1f s\n", (double) clock() / CLOCKS_PER_SEC);
    js::stop();
    threads::reap(true);
    return 0;
}
