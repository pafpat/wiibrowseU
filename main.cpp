#include <curl/curl.h>
#include <SDL.h>
#include <SDL_ttf.h>
#include <coreinit/memory.h>
#include <whb/sdcard.h>
#include "logo.h"
#include <sys/stat.h>
#include <ctime>
#include <dirent.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define APP_VERSION "b0.020" // a augmenter a chaque mise a jour
static const char *HOME_URL = "https://example.com/";
static const size_t MAX_PAGE = 2 * 1024 * 1024;
static const size_t WIDTH = 76, ROWS = 18;

struct Page { std::string url, html; };

// Code Unicode -> texte UTF-8
static std::string utf8(unsigned cp) {
    std::string o;
    if (cp < 0x80) o += (char) cp;
    else if (cp < 0x800) { o += (char) (0xC0 | (cp >> 6)); o += (char) (0x80 | (cp & 63)); }
    else { o += (char) (0xE0 | (cp >> 12)); o += (char) (0x80 | ((cp >> 6) & 63)); o += (char) (0x80 | (cp & 63)); }
    return o;
}
static size_t onData(char *data, size_t size, size_t n, void *user) {
    std::string *out = static_cast<std::string *>(user);
    if (out->size() + size * n > MAX_PAGE) return 0;
    out->append(data, size * n);
    return size * n;
}

static std::string resolve(const std::string &base, const std::string &ref) {
    std::string result;
    CURLU *u = curl_url();
    char *full = nullptr;
    if (u && !curl_url_set(u, CURLUPART_URL, base.c_str(), 0) &&
        !curl_url_set(u, CURLUPART_URL, ref.c_str(), 0) &&
        !curl_url_get(u, CURLUPART_URL, &full, 0)) {
        result = full;
        curl_free(full);
    }
    curl_url_cleanup(u);
    return result.compare(0, 4, "http") == 0 ? result : "";
}

static std::string favFile() {
    if (!WHBMountSdCard()) return "";
    return std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/favorites.txt";
}

static std::string histFile() {
    if (!WHBMountSdCard()) return "";
    return std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/history.txt";
}

static std::vector<std::string> readLines(const std::string &file) {
    std::vector<std::string> out;
    FILE *f = fopen(file.c_str(), "r");
    char buf[2048];
    while (f && fgets(buf, sizeof buf, f)) {
        std::string u = buf;
        while (!u.empty() && (u.back() == '\n' || u.back() == '\r')) u.pop_back();
        if (!u.empty()) out.push_back(u);
    }
    if (f) fclose(f);
    return out;
}

static bool writeLines(const std::string &file, const std::vector<std::string> &lines) {
    FILE *f = fopen(file.c_str(), "w");
    if (!f) return false;
    for (const std::string &l : lines) fprintf(f, "%s\n", l.c_str());
    fclose(f);
    return true;
}

static bool isFavorite(const std::string &url) {
    for (const std::string &u : readLines(favFile()))
        if (u == url) return true;
    return false;
}

// Ajoute le favori s'il n'y est pas, sinon l'enleve
static bool toggleFavorite(const std::string &url) {
    std::vector<std::string> kept;
    bool found = false;
    for (const std::string &u : readLines(favFile())) {
        if (u == url) found = true;
        else kept.push_back(u);
    }
    if (!found) kept.push_back(url);
    return writeLines(favFile(), kept);
}

static void addHistory(const std::string &url) {
    std::vector<std::string> h = readLines(histFile());
    if (!h.empty() && h.back() == url) return;
    h.push_back(url);
    if (h.size() > 100) h.erase(h.begin());
    writeLines(histFile(), h);
}

static Page listPage(const std::string &id, const std::string &title, const std::vector<std::string> &urls) {
    Page p{id, "<meta charset=utf-8><h1>" + title + "</h1><ul>"};
    for (const std::string &u : urls)
        if (u.find('"') == std::string::npos && u.find('<') == std::string::npos)
            p.html += "<li><a href=\"" + u + "\">" + u + "</a></li>";
    return p;
}

static bool useGoogle = true;

// http:// ou https:// au debut : lien direct. Sinon : recherche.
static std::string toUrl(const std::string &in) {
    std::string start = in.substr(0, 8);
    for (char &c : start) c = tolower((unsigned char) c);
    if (start.compare(0, 7, "http://") == 0 || start == "https://") return in;
    char *q = curl_easy_escape(nullptr, in.c_str(), 0);
    std::string url = std::string(useGoogle ? "https://www.google.com/search?q=" : "https://lite.duckduckgo.com/lite/?q=") + (q ? q : "");
    curl_free(q);
    return url;
}

// Les resultats DuckDuckGo passent par une redirection : on prend la vraie adresse
static std::string direct(const std::string &url) {
    size_t a = url.find("uddg=");
    if (a == std::string::npos || url.find("duckduckgo.com/l/") == std::string::npos) return url;
    a += 5;
    std::string enc = url.substr(a, url.find('&', a) - a);
    char *d = curl_easy_unescape(nullptr, enc.c_str(), 0, nullptr);
    std::string out = d ? d : url;
    curl_free(d);
    return out;
}

static bool adblock = false; // deviendra un add-on

// Domaines de pub et de pistage ; on peut en ajouter dans wiiu/wiibrowseU-blocage.txt (un par ligne)
static bool blocked(const std::string &url) {
    if (!adblock) return false;
    static std::vector<std::string> list = {"doubleclick.net", "googlesyndication.com", "googleadservices.com",
        "google-analytics.com", "googletagmanager.com", "adnxs.com", "adsrvr.org", "amazon-adsystem.com",
        "taboola.com", "outbrain.com", "criteo.com", "criteo.net", "scorecardresearch.com", "hotjar.com",
        "pubmatic.com", "rubiconproject.com", "openx.net", "adform.net", "smartadserver.com"};
    static bool extra = false;
    if (!extra && WHBMountSdCard()) {
        extra = true;
        for (const std::string &d : readLines(std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/blocklist.txt"))
            list.push_back(d);
    }
    size_t a = url.find("://");
    if (a == std::string::npos) return false;
    a += 3;
    std::string host = url.substr(a, url.find_first_of("/?#:", a) - a);
    for (char &c : host) c = tolower((unsigned char) c);
    for (const std::string &d : list)
        if (host == d || (host.size() > d.size() && host.compare(host.size() - d.size() - 1, std::string::npos, "." + d) == 0))
            return true;
    return false;
}

static Page load(const std::string &target);
static bool french = false;
static const char *tr(const char *en, const char *fr) { return french ? fr : en; }

// Journal : sd:/wiiu/wwwiiu/logs/log.txt (les adresses sont notees sans leurs parametres)
static std::string logFile() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/logs";
    mkdir(dir.c_str(), 0777);
    return dir + "/log.txt";
}
static void logLine(const std::string &msg) {
    std::string file = logFile();
    struct stat st;
    bool big = stat(file.c_str(), &st) == 0 && st.st_size > 200 * 1024;
    FILE *f = fopen(file.c_str(), big ? "w" : "a");
    if (!f) return;
    char when[24] = "";
    time_t now = time(nullptr);
    if (tm *local = localtime(&now)) strftime(when, sizeof when, "%Y-%m-%d %H:%M:%S", local);
    fprintf(f, "%s %s\n", when, msg.c_str());
    fclose(f);
}
struct Addon { std::string file, name, desc; bool installed; };
static std::vector<Addon> addons;
static std::string addonError;

static std::string pendingPost; // formulaire a envoyer avec la prochaine page
static std::string cookieFile();

// document.cookie : lecture et ecriture dans le fichier de cookies de curl (format Netscape)
static std::string hostOf(const std::string &url) {
    size_t a = url.find("://");
    if (a == std::string::npos) return "";
    a += 3;
    return url.substr(a, url.find_first_of("/?#:", a) - a);
}
static std::vector<std::string> cookieFields(const std::string &line) {
    std::vector<std::string> f(1);
    for (char c : line)
        if (c == '\t') f.push_back("");
        else if (c != '\r' && c != '\n') f.back() += c;
    return f;
}
static bool domainMatch(std::string domain, const std::string &host) {
    if (!domain.empty() && domain[0] == '.') domain.erase(0, 1);
    return host == domain || (host.size() > domain.size() &&
        host.compare(host.size() - domain.size() - 1, std::string::npos, "." + domain) == 0);
}
static std::string readCookies(const std::string &url) {
    std::string out, host = hostOf(url);
    FILE *f = fopen(cookieFile().c_str(), "r");
    char buf[8192];
    while (f && fgets(buf, sizeof buf, f)) {
        if (buf[0] == '#') continue; // commentaires et cookies HttpOnly, caches aux scripts
        std::vector<std::string> c = cookieFields(buf);
        if (c.size() == 7 && domainMatch(c[0], host)) out += (out.empty() ? "" : "; ") + c[5] + "=" + c[6];
    }
    if (f) fclose(f);
    return out;
}
static void writeCookie(const std::string &url, const std::string &text) {
    std::string pair = text.substr(0, text.find(';')), host = hostOf(url), file = cookieFile();
    size_t eq = pair.find('=');
    if (eq == std::string::npos || host.empty() || file.empty() || pair.find_first_of("\t\r\n") != std::string::npos) return;
    std::string name = pair.substr(0, eq), value = pair.substr(eq + 1), kept;
    FILE *f = fopen(file.c_str(), "r");
    char buf[8192];
    while (f && fgets(buf, sizeof buf, f)) {
        std::vector<std::string> c = cookieFields(buf);
        if (!(c.size() == 7 && c[0] == host && c[5] == name)) kept += buf;
    }
    if (f) fclose(f);
    if (text.find("max-age=0") == std::string::npos && text.find("Max-Age=0") == std::string::npos)
        kept += host + "\tFALSE\t/\tFALSE\t2147483647\t" + name + "\t" + value + "\n";
    if ((f = fopen(file.c_str(), "w"))) {
        fwrite(kept.data(), 1, kept.size(), f);
        fclose(f);
    }
}

static std::string cookieFile() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/cookies";
    mkdir(dir.c_str(), 0777);
    return dir + "/cookies.txt";
}

static std::string addonDir() {
    if (!WHBMountSdCard()) return "";
    std::string d = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/addons";
    mkdir(d.c_str(), 0777);
    return d;
}

static bool validAddon(const std::string &n) {
    return n.size() > 3 && n.size() < 60 && n[0] != '.' && n.compare(n.size() - 3, 3, ".js") == 0 &&
        n.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-_.") == std::string::npos;
}

// Page "Workshop". Les liens wbu.local sont des actions internes, jamais telecharges.
static Page workshop(const std::string &action) {
    Page p{"workshop", ""};
    addons.clear();
    addonError.clear();
    std::vector<std::string> conf = readLines(std::string(WHBMountSdCard() ? WHBGetSdCardMountPath() : "") +
                                              "/wiiu/wwwiiu/addons-url.txt");
    // le fichier sur la carte SD, s'il existe, remplace l'adresse par defaut
    std::string site = conf.empty() ? "https://wwwiiu.18112012.xyz/addons" : conf[0];
    while (!site.empty() && (site.back() == '/' || site.back() == ' ')) site.pop_back();
    if (site.compare(0, 8, "https://") != 0) {
        addonError = tr("Invalid add-ons address", "Adresse des add-ons invalide");
        return p;
    }
    size_t slash = action.find('/');
    if (slash != std::string::npos) {
        std::string verb = action.substr(0, slash), name = action.substr(slash + 1);
        std::string file = addonDir() + "/" + name;
        if (validAddon(name) && verb == "remove") remove(file.c_str());
        if (validAddon(name) && verb == "install") {
            std::string code = load(site + "/addons/" + name).html;
            // sinon, l'addon est peut-etre a cote de addons.txt
            if (code.empty() || code[0] == '<') code = load(site + "/" + name).html;
            FILE *f = code.empty() || code[0] == '<' ? nullptr : fopen(file.c_str(), "w");
            if (f) { fwrite(code.data(), 1, code.size(), f); fclose(f); }
            else addonError = tr("Install failed", "Installation impossible");
            logLine("addon " + name + (addonError.empty() ? " installed" : " failed"));
        }
    }
    // addons.txt : une ligne par addon, fichier.js|Nom|Description
    std::string list = load(site + "/addons.txt").html;
    for (size_t a = 0; a < list.size();) {
        size_t b = list.find('\n', a);
        if (b == std::string::npos) b = list.size();
        std::string line = list.substr(a, b - a);
        a = b + 1;
        size_t x = line.find('|'), y = line.find('|', x + 1);
        if (x == std::string::npos || y == std::string::npos) continue;
        std::string file = line.substr(0, x), name = line.substr(x + 1, y - x - 1), desc = line.substr(y + 1);
        if (!validAddon(file) || (name + desc).find('<') != std::string::npos) continue;
        FILE *f = fopen((addonDir() + "/" + file).c_str(), "r");
        bool has = f != nullptr;
        if (f) fclose(f);
        addons.push_back({file, name, desc, has});
    }
    if (addons.empty() && addonError.empty()) addonError = tr("No add-on found", "Aucun add-on trouvé");
    return p;
}

static Page load(const std::string &target) {
    if (target.find("wbu.local") != std::string::npos) return Page{target, ""};
    if (target == "favoris") return listPage("favoris", tr("Favorites", "Favoris"), readLines(favFile()));
    if (target == "historique") {
        std::vector<std::string> h = readLines(histFile());
        return listPage("historique", tr("History", "Historique"), std::vector<std::string>(h.rbegin(), h.rend()));
    }
    const std::string url = direct(target);
    if (blocked(url)) return Page{url, ""};
    Page page;
    page.url = url;
    std::string body;
    std::string post;
    post.swap(pendingPost); // une seule fois, pas pour les images ou les scripts
    CURL *curl = curl_easy_init();
    if (curl && !post.empty()) curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, post.c_str());
    if (!curl) { page.html = "<p>Erreur : initialisation de curl</p>"; return page; }
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    // cookies : lus avant la requete, enregistres a la fin
    const std::string jar = cookieFile();
    curl_easy_setopt(curl, CURLOPT_COOKIEFILE, jar.c_str());
    if (!jar.empty()) curl_easy_setopt(curl, CURLOPT_COOKIEJAR, jar.c_str());
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &body);
    CURLcode res = curl_easy_perform(curl);
    char *effective = nullptr;
    if (curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective)
        page.url = effective;
    char *type = nullptr;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &type);
    std::string mime = type ? type : "";
    for (char &c : mime) c = tolower((unsigned char) c);
    if (mime.find("text/html") != std::string::npos && mime.find("8859-1") != std::string::npos) {
        std::string converted;
        for (unsigned char c : body) converted += utf8(c);
        body.swap(converted);
    }
    curl_easy_cleanup(curl);
    if (res != CURLE_OK) logLine("error " + url.substr(0, url.find('?')) + " : " + curl_easy_strerror(res));
    // CURLE_WRITE_ERROR : page tronquee a MAX_PAGE, on affiche ce qu'on a.
    if (res != CURLE_OK && res != CURLE_WRITE_ERROR) {
        page.html = std::string("<p class=err>") + tr("Error: ", "Erreur : ") + curl_easy_strerror(res) + "</p>";
        return page;
    }
    if (body.find("challenge-platform") != std::string::npos && body.find("Just a moment") != std::string::npos)
        body = std::string("<meta charset=utf-8><h1>") + tr("Unsupported check", "Vérification non prise en charge") + "</h1><p>" +
               tr("This site requires an anti-bot check. Open it on your phone or PC.",
                  "Ce site demande une vérification anti-robots. Ouvre-le sur ton téléphone ou ton PC.") + "</p>";
    page.html = body;
    return page;
}

static Page downloads() {
    Page p{"downloads", std::string("<meta charset=utf-8><h1>") + tr("Downloads", "Téléchargements") + "</h1><p>wiiu/wwwiiu/download</p><ul>"};
    if (!WHBMountSdCard()) return p;
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/download";
    mkdir(dir.c_str(), 0777);
    if (DIR *folder = opendir(dir.c_str())) {
        while (dirent *e = readdir(folder)) {
            std::string n = e->d_name;
            if (n[0] != '.' && n.find('<') == std::string::npos) p.html += "<li>" + n + "</li>";
        }
        closedir(folder);
    }
    return p;
}

static std::string settingsFile() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/settings";
    mkdir(dir.c_str(), 0777);
    return dir + "/settings.txt";
}

// Cree les dossiers et recupere les fichiers des anciennes versions
static int savedMusic = -1;
static void setupFolders() {
    if (!WHBMountSdCard()) return;
    std::string w = std::string(WHBGetSdCardMountPath()) + "/wiiu/";
    mkdir((w + "wwwiiu").c_str(), 0777);
    rename((w + "wiibrowseU-addons").c_str(), (w + "wwwiiu/addons").c_str());
    rename((w + "netsurf-favoris.txt").c_str(), (w + "wwwiiu/favorites.txt").c_str());
    rename((w + "wiibrowseU-historique.txt").c_str(), (w + "wwwiiu/history.txt").c_str());
    rename((w + "wiibrowseU/cookies.txt").c_str(), cookieFile().c_str());
    for (const std::string &l : readLines(settingsFile()))
        {
        if (l == "search=duckduckgo") useGoogle = false;
        if (l == "lang=fr") french = true;
        if (l == "music=on") savedMusic = 1;
        if (l == "music=off") savedMusic = 0;
    }
}

static int settingsTab = 0;
static int musicSetting = -1; // -1 : pas encore demande, 0 : non, 1 : oui

static void saveSettings() {
    writeLines(settingsFile(), {useGoogle ? "search=google" : "search=duckduckgo", french ? "lang=fr" : "lang=en",
                               musicSetting == 1 ? "music=on" : musicSetting == 0 ? "music=off" : "music=ask"});
}

// Elements des ecrans Settings et Add-ons. kind : 0 texte, 1 bouton, 2 bouton choisi, 3 installer
struct Widget { SDL_Rect r; std::string label, action; int kind; };

static std::vector<Widget> widgets(const std::string &url, int x, int w, int scroll) {
    std::vector<Widget> out;
    int left = x + 40, width = w - 80;
    auto add = [&](int dx, int y, int ww, int h, const std::string &label, const std::string &action, int kind) {
        out.push_back({{left + dx, 80 + y - scroll, ww, h}, label, action, kind});
    };
    if (url == "parametres") {
        add(0, 24, width, 40, tr("Settings", "Paramètres"), "", 0);
        const char *tabs[] = {tr("General", "Général"), tr("Language", "Langue"), tr("Data", "Données")};
        for (int i = 0; i < 3; i++)
            add(i * (width / 3), 80, width / 3 - 12, 70, tabs[i], "tab" + std::to_string(i), i == settingsTab ? 2 : 1);
        if (settingsTab == 0) {
            add(0, 190, width, 40, tr("Search engine", "Moteur de recherche"), "", 0);
            add(0, 240, width / 2 - 12, 70, "Google", "google", useGoogle ? 2 : 1);
            add(width / 2, 240, width / 2 - 12, 70, "DuckDuckGo", "ddg", useGoogle ? 1 : 2);
            add(0, 350, width, 40, tr("Background music", "Musique de fond"), "", 0);
            add(0, 400, width / 2 - 12, 70, tr("On", "Oui"), "music1", musicSetting == 1 ? 2 : 1);
            add(width / 2, 400, width / 2 - 12, 70, tr("Off", "Non"), "music0", musicSetting == 1 ? 1 : 2);
            add(0, 500, width, 40, "wwwiiu " APP_VERSION, "", 0);
        } else if (settingsTab == 1) {
            add(0, 200, width, 70, "English", "en", french ? 1 : 2);
            add(0, 290, width, 70, "Français", "fr", french ? 2 : 1);
        } else {
            add(0, 200, width, 70, tr("Clear history", "Effacer l'historique"), "history", 1);
            add(0, 290, width, 70, tr("Clear cookies", "Effacer les cookies"), "cookies", 1);
            add(0, 380, width, 70, tr("Clear logs", "Effacer les journaux"), "logs", 1);
        }
    } else if (url == "workshop") {
        add(0, 24, width, 40, "Add-ons", "", 0);
        if (!addonError.empty()) add(0, 80, width, 40, addonError, "", 0);
        int y = 130;
        for (const Addon &a : addons) {
            add(0, y, width - 260, 36, a.name, "", 0);
            add(0, y + 40, width - 260, 36, a.desc.substr(0, 55), "", 0);
            add(width - 240, y + 4, 240, 70, a.installed ? tr("Remove", "Retirer") : tr("Install", "Installer"),
                std::string("https://wbu.local/") + (a.installed ? "remove/" : "install/") + a.file, a.installed ? 1 : 3);
            y += 110;
        }
    }
    return out;
}

// Navigation demandee par l'utilisateur : pages internes comprises
static Page navigate(const std::string &target) {
    if (target == "downloads") return downloads();
    if (target == "parametres") return Page{"parametres", ""};
    if (target == "workshop") return workshop("");
    if (target.compare(0, 18, "https://wbu.local/") == 0) return workshop(target.substr(18));
    logLine("page " + target.substr(0, target.find('?')));
    return load(target);
}

struct Button { SDL_Rect r; std::string label; };
static SDL_Renderer *ren;
static TTF_Font *font;
#include "view.h"

// Rectangle arrondi avec degrade vertical
static void grad(SDL_Rect r, SDL_Color a, SDL_Color b, int rad) {
    for (int i = 0; i < r.h; i++) {
        float t = (float) i / r.h;
        int d = i < rad ? rad - i : i >= r.h - rad ? i - (r.h - rad - 1) : 0;
        int in = d ? rad - (int) SDL_sqrtf((float) (rad * rad - d * d)) : 0;
        SDL_SetRenderDrawColor(ren, a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                               a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
        SDL_RenderDrawLine(ren, r.x + in, r.y + i, r.x + r.w - 1 - in, r.y + i);
    }
}
// Bouton brillant : bordure, degrade, reflet
static void glossy(SDL_Rect r, bool active) {
    int rad = r.h / 4;
    grad(r, {90, 165, 215, 255}, {60, 130, 190, 255}, rad);
    SDL_Rect in = {r.x + 2, r.y + 2, r.w - 4, r.h - 4};
    if (active) grad(in, {255, 240, 170, 255}, {255, 195, 60, 255}, rad - 2);
    else grad(in, {250, 253, 255, 255}, {185, 222, 245, 255}, rad - 2);
    grad({r.x + 6, r.y + 4, r.w - 12, r.h / 2 - 4}, {255, 255, 255, 230}, {255, 255, 255, 70}, rad / 2);
}
static void bubble(int cx, int cy, int rad) {
    for (int y = -rad; y <= rad; y++) {
        int x = (int) SDL_sqrtf((float) (rad * rad - y * y));
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 30 + 60 * (rad - y) / (2 * rad));
        SDL_RenderDrawLine(ren, cx - x, cy + y, cx + x, cy + y);
    }
}
static void background() {
    grad({0, 0, 1280, 720}, {90, 190, 240, 255}, {225, 247, 255, 255}, 0);
    bubble(90, 640, 130);
    bubble(1190, 180, 90);
    bubble(1080, 660, 55);
    bubble(300, 130, 40);
}
static void text(const std::string &t, int x, int y, SDL_Color c) {
    if (t.empty()) return;
    SDL_Surface *sf = TTF_RenderUTF8_Blended(font, t.c_str(), c);
    if (!sf) return;
    SDL_Texture *tx = SDL_CreateTextureFromSurface(ren, sf);
    SDL_Rect d = {x, y, sf->w, sf->h};
    SDL_RenderCopy(ren, tx, nullptr, &d);
    SDL_DestroyTexture(tx);
    SDL_FreeSurface(sf);
}
static const SDL_Color INK = {30, 30, 35, 255}, WHITE = {255, 255, 255, 255},
    BLUE = {20, 100, 190, 255};

// Texte centre horizontalement et verticalement dans un rectangle
static void centered(const std::string &t, const SDL_Rect &r, SDL_Color c) {
    int w = 0, h = 0;
    TTF_SizeUTF8(font, t.c_str(), &w, &h);
    text(t, r.x + (r.w - w) / 2, r.y + (r.h - h) / 2, c);
}

// Icones dessinees a la main
static void thick(int x1, int y1, int x2, int y2) {
    for (int i = -2; i <= 2; i++) {
        SDL_RenderDrawLine(ren, x1 + i, y1, x2 + i, y2);
        SDL_RenderDrawLine(ren, x1, y1 + i, x2, y2 + i);
    }
}
static void houseIcon(int cx, int cy) {
    SDL_SetRenderDrawColor(ren, 20, 100, 190, 255);
    thick(cx - 20, cy - 2, cx, cy - 19);
    thick(cx, cy - 19, cx + 20, cy - 2);
    thick(cx - 13, cy - 4, cx - 13, cy + 17);
    thick(cx + 13, cy - 4, cx + 13, cy + 17);
    thick(cx - 13, cy + 17, cx + 13, cy + 17);
}
static void reloadIcon(int cx, int cy) {
    SDL_SetRenderDrawColor(ren, 20, 100, 190, 255);
    for (int a = 0; a < 290; a += 10) {
        float r1 = a * 3.14159f / 180, r2 = (a + 10) * 3.14159f / 180;
        thick(cx + 17 * SDL_cosf(r1), cy + 17 * SDL_sinf(r1), cx + 17 * SDL_cosf(r2), cy + 17 * SDL_sinf(r2));
    }
    // pointe de la fleche, au bout de l'arc
    int ex = cx + 6, ey = cy - 16;
    thick(ex, ey, ex - 11, ey - 7);
    thick(ex, ey, ex - 8, ey + 10);
}
static void starIcon(int cx, int cy, bool filled) {
    float px[10], py[10];
    for (int i = 0; i < 10; i++) {
        float a = (-90 + i * 36) * 3.14159f / 180, r = i % 2 ? 10 : 23;
        px[i] = cx + r * SDL_cosf(a);
        py[i] = cy + r * SDL_sinf(a);
    }
    if (filled) {
        SDL_SetRenderDrawColor(ren, 250, 170, 0, 255);
        for (int y = cy - 23; y <= cy + 23; y++)
            for (int x = cx - 23; x <= cx + 23; x++) {
                bool in = false;
                for (int i = 0, j = 9; i < 10; j = i++)
                    if ((py[i] > y) != (py[j] > y) && x < (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i])
                        in = !in;
                if (in) SDL_RenderDrawPoint(ren, x, y);
            }
    } else {
        SDL_SetRenderDrawColor(ren, 20, 100, 190, 255);
        for (int i = 0; i < 10; i++) thick(px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10]);
    }
}

static bool inside(const SDL_Rect &r, int x, int y) {
    SDL_Point p = {x, y};
    return SDL_PointInRect(&p, &r);
}

// Enregistre l'image affichee sur la carte SD
static bool screenshot() {
    if (!WHBMountSdCard()) return false;
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/screenshots";
    mkdir(dir.c_str(), 0777);
    std::string file = dir + "/wwwiiu-" + std::to_string((long long) time(nullptr)) + ".bmp";
    SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormat(0, 1280, 720, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!sf) return false;
    bool ok = SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0
        && SDL_SaveBMP(sf, file.c_str()) == 0;
    SDL_FreeSurface(sf);
    return ok;
}

int main() {
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER);
    TTF_Init();
    curl_global_init(CURL_GLOBAL_DEFAULT);
    SDL_Window *win = SDL_CreateWindow("wwwiiu", 0, 0, 1280, 720, 0);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);

    // Police systeme de la Wii U
    void *data = nullptr;
    uint32_t size = 0;
    OSGetSharedData(OS_SHAREDDATATYPE_FONT_STANDARD, 0, &data, &size);
    font = TTF_OpenFontRW(SDL_RWFromMem(data, size), 1, 26);
    if (!font) return 1;

    const SDL_Rect menuButton = {8, 6, 68, 68}, backButton = {84, 10, 80, 60}, forwardButton = {170, 10, 80, 60},
        reloadButton = {268, 10, 80, 60}, httpsButton = {366, 10, 76, 60}, addressBar = {452, 10, 450, 60},
        trashButton = {912, 10, 70, 60}, starButton = {990, 10, 80, 60};
    std::vector<Button> menu = {{{16, 100, 268, 70}, ""}, {{16, 182, 268, 70}, ""},
        {{16, 264, 268, 70}, ""}, {{16, 346, 268, 70}, ""}, {{16, 428, 268, 70}, ""}};
    setupFolders();
    logLine("start wwwiiu " APP_VERSION);
    musicSetting = savedMusic;
    // Musique de fond : le morceau est remis dans la file quand il se termine
    SDL_InitSubSystem(SDL_INIT_AUDIO);
    SDL_AudioSpec spec;
    Uint8 *song = nullptr;
    Uint32 songSize = 0;
    SDL_AudioDeviceID speaker = 0;
    if (SDL_LoadWAV("/vol/content/music.wav", &spec, &song, &songSize))
        speaker = SDL_OpenAudioDevice(nullptr, 0, &spec, nullptr, 0);
    if (!speaker) logLine(std::string("music unavailable: ") + SDL_GetError());
    bool siteHasSound = false; // passera a true quand une page jouera du son (videos, plus tard)
    const SDL_Rect yesButton = {370, 400, 250, 80}, noButton = {660, 400, 250, 80};
    auto chooseMusic = [&](bool on) {
        musicSetting = on ? 1 : 0;
        saveSettings();
    };
    SDL_Texture *logo = IMG_LoadTexture_RW(ren, SDL_RWFromConstMem(LOGO_PNG, sizeof LOGO_PNG), 1);
    bool cleared = false; // barre d'adresse videe avec la poubelle
    static View view;
    view.fontData = data;
    view.fontSize = size;
    Page page = load(HOME_URL);
    view.show(page);
    addHistory(page.url);
    bool menuOpen = false, fav = isFavorite(page.url);
    int scrollY = 0;
    std::vector<std::string> history;
    std::string address, next;
    int fingerY = 0, dragY = 0;
    bool typing = false, dragged = false, running = true, remember = true;

    bool shot = false;
    std::string notice;
    Uint32 noticeEnd = 0;

    auto openKeyboard = [&](const char *start = nullptr) { // clavier officiel de la Wii U
        typing = true;
        address.clear();
        // le clavier s'ouvre avec l'adresse actuelle, pour la completer ou la corriger
        std::string current = start ? start : !cleared && page.url.compare(0, 4, "http") == 0 ? page.url : "";
        SDL_WiiUSetSWKBDInitialText(current.c_str());
        SDL_StartTextInput();
    };
    std::vector<std::string> ahead; // pages "suivantes"
    bool goingForward = false;
    float zoom = 1;
    SDL_GameController *pad = nullptr;
    auto forward = [&]() {
        if (ahead.empty()) return;
        next = ahead.back();
        ahead.pop_back();
        goingForward = true;
    };
    auto back = [&]() {
        if (history.empty()) return;
        ahead.push_back(page.url);
        next = history.back();
        history.pop_back();
        remember = false;
    };
    auto scroll = [&](int n) {
        scrollY += n;
        int max = view.maxScroll();
        for (const Widget &it : widgets(page.url, 0, 980, 0))
            if (it.r.y + it.r.h - 700 > max) max = it.r.y + it.r.h - 700;
        if (scrollY > max) scrollY = max;
        if (scrollY < 0) scrollY = 0;
    };
    bool field = false; // le clavier remplit un champ de la page
    auto openField = [&]() {
        view.wantsText = false;
        typing = field = true;
        address.clear();
        SDL_WiiUSetSWKBDInitialText(view.fieldValue.c_str());
        SDL_StartTextInput();
    };
    auto tap = [&](int x, int y) {
        if (musicSetting < 0) { // question du premier lancement
            if (inside(yesButton, x, y)) chooseMusic(true);
            else if (inside(noButton, x, y)) chooseMusic(false);
            return;
        }
        if (menuOpen && x < 300 && y >= 80) {
            const char *targets[] = {"favoris", "historique", "workshop", "downloads", "parametres"};
            for (size_t i = 0; i < menu.size(); i++)
                if (inside(menu[i].r, x, y)) next = targets[i];
            return;
        }
        if (inside(menuButton, x, y)) {
            menuOpen = !menuOpen;
            view.setArea(menuOpen ? 300 : 0, menuOpen ? 980 : 1280);
            scroll(0);
        }
        else if (inside(httpsButton, x, y)) { openKeyboard("https://"); }
        else if (inside(trashButton, x, y)) cleared = true;
        else if (inside(backButton, x, y)) back();
        else if (inside(forwardButton, x, y)) forward();
        else if (inside(reloadButton, x, y)) { next = page.url; remember = false; }
        else if (inside(starButton, x, y)) {
            if (page.url.compare(0, 4, "http") == 0) {
                bool ok = toggleFavorite(page.url);
                fav = isFavorite(page.url);
                notice = !ok ? tr("Favorite failed", "Échec du favori") : fav ? tr("Added to favorites", "Favori ajouté") : tr("Removed from favorites", "Favori retiré");
                noticeEnd = SDL_GetTicks() + 2000;
            }
        }
        else if (inside(addressBar, x, y)) openKeyboard();
        else {
            if (page.url == "parametres" || page.url == "workshop") {
                for (const Widget &it : widgets(page.url, menuOpen ? 300 : 0, menuOpen ? 980 : 1280, scrollY)) {
                    if (it.action.empty() || y < 80 || !inside(it.r, x, y)) continue;
                    const std::string &a = it.action;
                    if (a.compare(0, 3, "tab") == 0) { settingsTab = a[3] - '0'; scrollY = 0; }
                    else if (a == "google" || a == "ddg") { useGoogle = a == "google"; saveSettings(); }
                    else if (a == "music0" || a == "music1") chooseMusic(a == "music1");
        else if (a == "en" || a == "fr") { french = a == "fr"; saveSettings(); }
                    else if (a == "history" || a == "cookies" || a == "logs") {
                        std::string file = a == "history" ? histFile() : a == "cookies" ? cookieFile() : logFile();
                        remove(file.c_str());
                        notice = tr("Cleared", "Effacé");
                        noticeEnd = SDL_GetTicks() + 1500;
                    } else { next = a; remember = false; }
                    return;
                }
                return;
            }
            next = view.click(x, y, scrollY);
            if (view.wantsText) openField();
            // seule la page Workshop a le droit d'installer des addons
            if (next.compare(0, 18, "https://wbu.local/") == 0) { // jamais depuis une page web
                next.clear();
                pendingPost.clear();
            }
        }
    };

    while (running) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_TEXTINPUT && typing) address += e.text.text;
            else if (typing && e.type != SDL_CONTROLLERDEVICEADDED) continue;
            else if (e.type == SDL_CONTROLLERDEVICEADDED) pad = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_FINGERDOWN) {
                fingerY = dragY = e.tfinger.y * 720;
                dragged = false;
            } else if (e.type == SDL_FINGERMOTION) {
                int y = e.tfinger.y * 720;
                if (abs(y - fingerY) > 20) dragged = true;
                if (dragged && abs(y - dragY) >= 8) { scroll(dragY - y); dragY = y; }
            } else if (e.type == SDL_FINGERUP) {
                if (!dragged) tap(e.tfinger.x * 1280, e.tfinger.y * 720);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = e.cbutton.button;
                if (musicSetting < 0) {
                    if (b == SDL_CONTROLLER_BUTTON_A) chooseMusic(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) chooseMusic(false);
                    continue;
                }
                int dx = b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? -1 : 0;
                int dy = b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 0;
                if (b == SDL_CONTROLLER_BUTTON_Y) shot = true;
                if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                    zoom += b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER ? 0.25f : -0.25f;
                    zoom = zoom < 0.75f ? 0.75f : zoom > 2 ? 2 : zoom;
                    view.setZoom(zoom);
                    scroll(0);
                    notice = "Zoom " + std::to_string((int) (zoom * 100)) + " %";
                    noticeEnd = SDL_GetTicks() + 1500;
                }
                {
                    scroll(dy * 200);
                    if (b == SDL_CONTROLLER_BUTTON_B) { if (menuOpen) menuOpen = false; else back(); view.setArea(menuOpen ? 300 : 0, menuOpen ? 980 : 1280); }
                    if (b == SDL_CONTROLLER_BUTTON_START) {
                        menuOpen = !menuOpen;
                        view.setArea(menuOpen ? 300 : 0, menuOpen ? 980 : 1280);
                    }
                    if (b == SDL_CONTROLLER_BUTTON_X) openKeyboard();
                }
            }
        }

        // Fin de saisie : OK (texte recu) ou clavier ferme
        if (typing && (!address.empty() || !SDL_IsScreenKeyboardShown(win))) {
            typing = false;
            SDL_StopTextInput();
            if (field) {
                if (!address.empty()) view.setText(address);
            } else if (!address.empty()) next = toUrl(address);
            field = false;
        }

        // Defilement fluide avec le stick gauche
        if (pad && !typing) {
            int axis = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
            if (abs(axis) > 8000) scroll(axis / 1200);
        }

        background();
        view.paint(scrollY);
        if (page.url == "parametres" || page.url == "workshop") {
            int x0 = menuOpen ? 300 : 0, w0 = menuOpen ? 980 : 1280;
            grad({x0, 80, w0, 640}, {244, 251, 255, 255}, {200, 230, 250, 255}, 0);
            for (const Widget &it : widgets(page.url, x0, w0, scrollY)) {
                if (it.kind == 0) { text(it.label, it.r.x, it.r.y + 4, INK); continue; }
                glossy(it.r, it.kind == 2);
                centered(it.label, it.r, INK);
                if (it.kind == 3) { // fleche de telechargement
                    SDL_SetRenderDrawColor(ren, 20, 100, 190, 255);
                    int cx = it.r.x + 30, cy = it.r.y + 35;
                    thick(cx, cy - 18, cx, cy + 6); thick(cx - 10, cy - 4, cx, cy + 7);
                    thick(cx + 10, cy - 4, cx, cy + 7); thick(cx - 14, cy + 16, cx + 14, cy + 16);
                }
            }
        }
        grad({0, 0, 1280, 80}, {255, 255, 255, 255}, {170, 215, 245, 255}, 0);
        if (logo) SDL_RenderCopy(ren, logo, nullptr, &menuButton);
        for (const SDL_Rect &r : {backButton, forwardButton, reloadButton, httpsButton, addressBar, trashButton}) glossy(r, false);
        SDL_SetRenderDrawColor(ren, 20, 100, 190, history.empty() ? 80 : 255);
        thick(106, 40, 142, 40); thick(106, 40, 122, 24); thick(106, 40, 122, 56);
        SDL_SetRenderDrawColor(ren, 20, 100, 190, ahead.empty() ? 80 : 255);
        thick(228, 40, 192, 40); thick(228, 40, 212, 24); thick(228, 40, 212, 56);
        reloadIcon(308, 40);
        centered("://", httpsButton, BLUE);
        SDL_SetRenderDrawColor(ren, 20, 100, 190, 255); // poubelle
        thick(932, 27, 962, 27); thick(942, 21, 952, 21);
        thick(936, 30, 938, 58); thick(958, 30, 956, 58); thick(938, 58, 956, 58);
        thick(947, 34, 947, 52);
        glossy(starButton, false);
        starIcon(1030, 41, fav);
        if (!cleared && page.url.compare(0, 4, "http") == 0) text(page.url.substr(0, 30), addressBar.x + 14, addressBar.y + 15, INK);
        char date[16] = "";
        time_t now = time(nullptr);
        if (tm *local = localtime(&now)) strftime(date, sizeof date, "%d/%m/%Y", local);
        centered(date, {1080, 8, 196, 32}, BLUE);
        centered(APP_VERSION, {1080, 42, 196, 32}, BLUE);
        if (menuOpen) {
            grad({0, 80, 300, 640}, {240, 250, 255, 255}, {170, 215, 245, 255}, 0);
            const char *names[] = {tr("Favorites", "Favoris"), tr("History", "Historique"), "Add-ons",
                tr("Downloads", "Téléchargements"), tr("Settings", "Paramètres")};
            for (size_t i = 0; i < menu.size(); i++) menu[i].label = names[i];
            for (const Button &b : menu) { glossy(b.r, false); centered(b.label, b.r, INK); }
        }
        if (shot) {
            notice = screenshot() ? tr("Screenshot saved", "Capture enregistrée") : tr("Screenshot failed", "Échec de la capture");
            noticeEnd = SDL_GetTicks() + 2000;
            shot = false;
        } else if (SDL_GetTicks() < noticeEnd) {
            glossy({440, 620, 400, 70}, true);
            centered(notice, {440, 620, 400, 70}, INK);
        }
        if (musicSetting < 0) {
            grad({0, 80, 1280, 640}, {20, 40, 70, 180}, {20, 40, 70, 180}, 0);
            grad({310, 220, 660, 300}, {245, 252, 255, 255}, {180, 220, 248, 255}, 28);
            centered(tr("Play background music?", "Activer la musique de fond ?"), {310, 270, 660, 60}, INK);
            glossy(yesButton, false);
            centered(tr("Yes (A)", "Oui (A)"), yesButton, INK);
            glossy(noButton, false);
            centered(tr("No (B)", "Non (B)"), noButton, INK);
        }
        if (speaker) {
            bool play = musicSetting == 1 && !siteHasSound;
            if (play && SDL_GetQueuedAudioSize(speaker) < songSize / 2) SDL_QueueAudio(speaker, song, songSize);
            SDL_PauseAudioDevice(speaker, play ? 0 : 1);
        }
        SDL_RenderPresent(ren);

        if (!next.empty()) {
            glossy({440, 320, 400, 80}, false);
            centered(tr("Loading...", "Chargement..."), {440, 320, 400, 80}, INK);
            SDL_RenderPresent(ren);
            if (remember && next != page.url) {
                history.push_back(page.url);
                if (!goingForward) ahead.clear();
            }
            goingForward = false;
            page = navigate(next);
            next.clear();
            remember = true;
            view.show(page);
            scrollY = 0;
            cleared = false;
            fav = isFavorite(page.url);
            if (page.url.compare(0, 4, "http") == 0) addHistory(page.url);
        }
    }

    if (speaker) SDL_CloseAudioDevice(speaker);
    SDL_FreeWAV(song);
    curl_global_cleanup();
    TTF_CloseFont(font);
    TTF_Quit();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    return 0;
}
