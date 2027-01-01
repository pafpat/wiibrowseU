// Petits panneaux poses sur la page : menu Tools, suggestions d'adresses, recherche dans la page.
enum { PANEL_NONE, PANEL_TOOLS, PANEL_ADDRESS, PANEL_FIND };
struct Panel {
    int kind = PANEL_NONE, choice = 0;
    std::vector<Widget> items; // action "" : simple texte
};

// Coupe un libelle trop long sans casser un caractere UTF-8
static std::string fit(const std::string &s, size_t max) {
    if (s.size() <= max) return s;
    size_t n = max;
    while (n && ((unsigned char) s[n] & 0xc0) == 0x80) n--;
    return s.substr(0, n) + "...";
}

// Favoris puis pages les plus visitees ; "filter" (facultatif) doit etre dans l'adresse ou le titre
static std::vector<std::pair<std::string, std::string>> suggestions(const std::string &filter, size_t max) {
    const std::map<std::string, std::string> names = titles();
    std::string wanted = filter;
    for (char &c : wanted) c = tolower((unsigned char) c);
    std::map<std::string, long> score;
    const std::vector<std::string> history = readLines(histFile());
    for (size_t i = 0; i < history.size(); i++) score[history[i]] += 100000 + (long) i; // nombre de visites, puis date
    for (const std::string &url : readLines(favFile())) score[url] += 100000000;
    std::vector<std::pair<long, std::string>> sorted;
    for (const auto &entry : score) {
        const std::string &url = entry.first;
        if (url.compare(0, 4, "http") != 0 || url.find("duckduckgo.com") != std::string::npos ||
            url.find("google.com/search") != std::string::npos) continue;
        auto name = names.find(url);
        std::string where = url + " " + (name == names.end() ? "" : name->second);
        for (char &c : where) c = tolower((unsigned char) c);
        if (wanted.empty() || where.find(wanted) != std::string::npos) sorted.push_back({entry.second, url});
    }
    std::sort(sorted.rbegin(), sorted.rend());
    std::vector<std::pair<std::string, std::string>> out;
    for (size_t i = 0; i < sorted.size() && i < max; i++) {
        auto name = names.find(sorted[i].second);
        out.push_back({sorted[i].second, name == names.end() || name->second.empty() ? sorted[i].second : name->second});
    }
    return out;
}

static Panel toolsPanel() {
    Panel p;
    p.kind = PANEL_TOOLS;
    p.items.push_back({{296, 408, 320, 64}, tr("Save page", "Enregistrer la page"), "save", 1});
    p.items.push_back({{296, 476, 320, 64}, tr("Find in page", "Chercher dans la page"), "find", 1});
    p.items.push_back({{296, 544, 320, 64}, tr("QR code of the page", "QR code de la page"), "qr", 1});
    return p;
}

// typed vide : on vient de toucher la barre d'adresse ; sinon ce qui a ete saisi, a confirmer
static Panel addressPanel(const std::string &typed) {
    Panel p;
    p.kind = PANEL_ADDRESS;
    const std::string first = typed.empty() ? std::string(tr("Type an address or a search (X)", "Saisir une adresse ou une recherche (X)"))
                                            : std::string(tr("Search: ", "Rechercher : ")) + fit(typed, 40);
    p.items.push_back({{190, 90, 900, 66}, first, typed.empty() ? std::string("type") : "go:" + toUrl(typed), 1});
    int row = 1;
    for (const auto &s : suggestions(typed, 7)) {
        p.items.push_back({{190, 90 + row * 72, 900, 66}, fit(s.second, 62), "go:" + s.first, 1});
        row++;
    }
    return p;
}

static void drawPanel(const Panel &p) {
    if (p.items.empty()) return;
    SDL_Rect all = p.items[0].r;
    for (const Widget &w : p.items) SDL_UnionRect(&all, &w.r, &all);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 20, 40, 70, 210);
    const SDL_Rect back = {all.x - 10, all.y - 8, all.w + 20, all.h + 16};
    SDL_RenderFillRect(ren, &back);
    for (size_t i = 0; i < p.items.size(); i++) {
        glossy(p.items[i].r, p.kind != PANEL_FIND && (int) i == p.choice);
        centered(p.items[i].label, p.items[i].r, INK);
    }
}

// Un onglet que l'on n'affiche pas
struct Tab {
    Page page;
    std::vector<std::string> history, ahead;
    std::map<std::string, int> scrolls;
    int scrollY = 0;
    std::string title, icon; // pour la barre des onglets
    int id = 0; // pour retrouver l'onglet quand sa page finit d'arriver
};
static const size_t MAX_TABS = 4;

// Adresse de l'icone d'une page : celle qu'elle annonce, sinon /favicon.ico du site
static std::string iconRef(const Page &page) {
    if (page.url.compare(0, 4, "http") != 0) return "";
    const std::string head = page.html.substr(0, 100000);
    std::string low = head;
    for (char &c : low) c = tolower((unsigned char) c);
    for (size_t i = low.find("<link"); i != std::string::npos; i = low.find("<link", i + 5)) {
        const size_t end = low.find('>', i);
        if (end == std::string::npos) break;
        const std::string tag = low.substr(i, end - i);
        const size_t rel = tag.find("rel="), href = tag.find("href=");
        if (rel == std::string::npos || href == std::string::npos || tag.substr(rel, 24).find("icon") == std::string::npos) continue;
        size_t a = i + href + 5;
        const char q = head[a];
        const bool quoted = q == '"' || q == '\'';
        if (quoted) a++;
        const size_t b = quoted ? head.find(q, a) : head.find_first_of(" \t\r\n>", a);
        if (b == std::string::npos || b > end) continue;
        const std::string url = resolve(page.url, head.substr(a, b - a));
        if (!url.empty() && url.find(".svg") == std::string::npos && !blocked(url)) return url;
    }
    return resolve(page.url, "/favicon.ico");
}

// Beaucoup de favicon.ico contiennent une image PNG, que SDL_image ne sait pas lire dans un .ico :
// on prend alors le PNG tel quel.
static SDL_Texture *iconPicture(const std::string &data) {
    const unsigned char *d = (const unsigned char *) data.data();
    if (data.size() > 6 && !d[0] && !d[1] && d[2] == 1 && !d[3]) {
        const size_t count = d[4] | d[5] << 8;
        for (size_t i = 0; i < count && 6 + 16 * i + 16 <= data.size(); i++) {
            const unsigned char *e = d + 6 + 16 * i;
            const size_t size = e[8] | e[9] << 8 | e[10] << 16 | (size_t) e[11] << 24;
            const size_t at = e[12] | e[13] << 8 | e[14] << 16 | (size_t) e[15] << 24;
            if (at < data.size() && size <= data.size() - at && data.compare(at, 4, "\x89PNG") == 0)
                return View::picture(data.substr(at, size));
        }
    }
    return View::picture(data);
}
// Une icone par adresse, recue en fond (une a la fois) pour ne jamais figer l'ecran. Meme une icone
// illisible est retenue : on ne la redemande pas. A appeler a chaque image affichee.
static size_t iconData(char *data, size_t size, size_t n, void *user) {
    std::string *out = (std::string *) user;
    if (out->size() + size * n > 200 * 1024) return 0;
    out->append(data, size * n);
    return size * n;
}
static SDL_Texture *iconOf(const std::string &url) {
    static std::map<std::string, SDL_Texture *> icons;
    static CURLM *multi = curl_multi_init();
    static CURL *easy = nullptr;
    static std::string wanted, body;
    if (easy) { // avancer la demande en cours
        int running = 0;
        curl_multi_perform(multi, &running);
        if (!running) {
            long code = 0;
            curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &code);
            SDL_Texture *made = code == 200 && !body.empty() ? iconPicture(body) : nullptr;
            if (!made && !privateMode) logLine("icon failed : " + std::to_string(code) + ", " + std::to_string(body.size()) + " bytes, " + hostOf(wanted));
            icons[wanted] = made;
            curl_multi_remove_handle(multi, easy);
            curl_easy_cleanup(easy);
            easy = nullptr;
        }
    }
    if (url.empty()) return nullptr;
    auto found = icons.find(url);
    if (found != icons.end()) return found->second;
    if (!easy && multi && icons.size() < 40 && (easy = curl_easy_init())) {
        proxy::apply(easy);
        wanted = url;
        body.clear();
        curl_easy_setopt(easy, CURLOPT_URL, wanted.c_str());
        curl_easy_setopt(easy, CURLOPT_CAINFO, "/vol/content/cacert.pem");
        curl_easy_setopt(easy, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
        curl_easy_setopt(easy, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(easy, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(easy, CURLOPT_PROTOCOLS_STR, "http,https");
        curl_easy_setopt(easy, CURLOPT_TIMEOUT, 8L);
        curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, iconData);
        curl_easy_setopt(easy, CURLOPT_WRITEDATA, &body);
        curl_multi_add_handle(multi, easy);
    }
    return nullptr;
}

// Barre des onglets, tout en haut : toujours affichee, avec de grosses zones a toucher
static const int STRIP = 52;
struct StripPlace { SDL_Rect tab, close; };
static int stripWidth(int n) { return std::min(360, (1280 - 88) / n); }
static StripPlace stripPlace(int i, int n) {
    const int w = stripWidth(n);
    return {{i * w + 2, 3, w - 4, STRIP - 5}, {i * w + w - 52, 3, 50, STRIP - 5}};
}
static SDL_Rect stripPlus(int n) { return {stripWidth(n) * n + 4, 3, 80, STRIP - 5}; }

// Titre d'un onglet : les pages de l'application n'en ont pas dans leur HTML
static std::string tabName(const std::string &title, const std::string &url) {
    if (!title.empty()) return title;
    if (url == "accueil") return tr("Home", "Accueil");
    if (url == "favoris") return tr("Favorites", "Favoris");
    if (url == "historique") return tr("History", "Historique");
    if (url == "parametres") return tr("Settings", "Paramètres");
    if (url == "downloads") return tr("Downloads", "Téléchargements");
    if (url == "workshop") return "Add-ons";
    if (url == "aide") return tr("Controls", "Commandes");
    if (url == "credits") return tr("Credits", "Crédits");
    const size_t at = url.find("://");
    return at == std::string::npos ? url : url.substr(at + 3);
}
// Raccourcit un titre jusqu'a ce qu'il tienne dans la place donnee
static std::string fitWidth(const std::string &s, int room) {
    std::string out = s;
    int w = 0, h = 0;
    for (size_t keep = std::min<size_t>(s.size(), 60);; keep--) {
        out = fit(s, keep);
        if (TTF_SizeUTF8(font, out.c_str(), &w, &h) != 0 || w <= room || keep <= 1) return out;
    }
}
