#include <curl/curl.h>
#include <SDL.h>
#include <SDL_ttf.h>
#include <coreinit/memory.h>
#include <whb/sdcard.h>
#include "logo.h"
#include "reader.h"
#include <coreinit/energysaver.h>
#include <sys/stat.h>
#include <ctime>
#include <malloc.h>
#include <sys/socket.h>
#include <cstring>
#include <map>
#include <algorithm>
#include <dirent.h>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#define APP_VERSION "b0.043" // affichee ; a augmenter a chaque mise a jour
#define APP_BUILD 52          // compteur de version.txt : +1 a chaque mise a jour, meme apres la 1.0
static const char *HOME_URL = "accueil";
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

// Titres des pages visitees, gardes a part : favorites.txt et history.txt restent de simples adresses
static std::string titlesFile() {
    if (!WHBMountSdCard()) return "";
    return std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/titles.txt";
}
static std::map<std::string, std::string> titles() {
    std::map<std::string, std::string> out;
    for (const std::string &line : readLines(titlesFile())) {
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) out[line.substr(0, tab)] = line.substr(tab + 1);
    }
    return out;
}
static void rememberTitle(const std::string &url, const std::string &title) {
    if (title.empty() || url.size() > 1800) return;
    std::vector<std::string> kept;
    for (const std::string &line : readLines(titlesFile()))
        if (line.compare(0, url.size() + 1, url + "\t") != 0) kept.push_back(line);
    kept.push_back(url + "\t" + title);
    if (kept.size() > 300) kept.erase(kept.begin());
    writeLines(titlesFile(), kept);
}
// Liste de liens : le titre s'il est connu, avec l'adresse en petit
static std::string linkList(const std::vector<std::string> &urls) {
    const std::map<std::string, std::string> names = titles();
    std::string out = "<ul>";
    for (const std::string &u : urls) {
        if (u.find('"') != std::string::npos || u.find('<') != std::string::npos) continue;
        const auto found = names.find(u);
        if (found == names.end()) out += "<li><a href=\"" + u + "\">" + u + "</a></li>";
        else out += "<li><a href=\"" + u + "\">" + found->second + "</a><br><small>" + u.substr(0, 90) + "</small></li>";
    }
    return out + "</ul>";
}

static Page listPage(const std::string &id, const std::string &title, const std::vector<std::string> &urls) {
    return Page{id, "<meta charset=utf-8><h1>" + title + "</h1>" + linkList(urls)};
}

static bool useGoogle = false; // DuckDuckGo par defaut
static bool darkUi = false; // theme de l'application
static int pageTheme = 0;   // theme force sur les pages : 0 celui du site, 1 sombre, 2 clair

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

static bool adblock = false; // active par l'add-on adblock.js (voir refreshAdblock)

// Domaines de pub et de pistage ; on peut en ajouter dans wiiu/wwwiiu/blocklist.txt (un par ligne)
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

static Page load(const std::string &target, bool visit = false); // visit : page demandee, peut etre un telechargement
static Page downloads();
static std::string resource(const std::string &url);      // image, style ou script, garde en memoire
static void prefetch(const std::string &base, const std::string &html);
static void clearCache();
// Affiche l'avancement ; renvoie true pour annuler
static bool (*progressHook)(double done, double total, bool saving) = nullptr;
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

// Le bloqueur de pub est actif quand l'add-on adblock.js est installe
static void refreshAdblock() {
    struct stat st;
    bool on = stat((addonDir() + "/adblock.js").c_str(), &st) == 0;
    if (on != adblock) clearCache();
    adblock = on;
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
    refreshAdblock();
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

// Application homebrew telechargee, en attente de la reponse "installer ?"
static std::string installFile, installName;
static bool installSure = false; // deuxieme fenetre (plugins et modules)

static bool endsWith(const std::string &url, const char *ext) {
    std::string path = url.substr(0, url.find_first_of("?#")), end = ext;
    for (char &c : path) c = tolower((unsigned char) c);
    return path.size() > end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0;
}
// plugins (.wps) et modules (.wms) d'Aroma : ils tournent avec le systeme, double confirmation
static bool isPlugin(const std::string &name) { return endsWith(name, ".wps"); }
static bool isModule(const std::string &name) { return endsWith(name, ".wms"); }
static bool isApp(const std::string &url) {
    return endsWith(url, ".wuhb") || endsWith(url, ".rpx") || isPlugin(url) || isModule(url);
}
static const char *installFolder(const std::string &name) {
    return isPlugin(name) ? "wiiu/environments/aroma/plugins" :
           isModule(name) ? "wiiu/environments/aroma/modules" : "wiiu/apps";
}

static std::string appPath(const std::string &name) {
    if (!WHBMountSdCard()) return "";
    std::string dir = WHBGetSdCardMountPath(), folder = installFolder(name);
    for (size_t a = 0; a < folder.size();) { // cree les dossiers un par un
        size_t b = folder.find('/', a);
        if (b == std::string::npos) b = folder.size();
        dir += "/" + folder.substr(a, b - a);
        mkdir(dir.c_str(), 0777);
        a = b + 1;
    }
    return dir + "/" + name;
}

// Deplace le fichier dans son dossier ; une ancienne version n'est effacee que si tout a reussi
static bool installApp() {
    std::string target = appPath(installName), old = target + ".old";
    if (target.empty()) return false;
    struct stat st;
    bool replaced = stat(target.c_str(), &st) == 0;
    if (replaced) {
        remove(old.c_str());
        if (rename(target.c_str(), old.c_str()) != 0) return false;
    }
    bool ok = rename(installFile.c_str(), target.c_str()) == 0;
    if (replaced) {
        if (ok) remove(old.c_str());
        else rename(old.c_str(), target.c_str());
    }
    logLine("install " + installName + (ok ? " ok" : " failed"));
    return ok;
}

// Telechargements plus rapides : fenetre TCP agrandie et ecriture sur la carte SD par gros blocs
static int tuneSocket(void *, curl_socket_t s, curlsocktype) {
    const int on = 1, size = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_WINSCALE, &on, sizeof on);
    setsockopt(s, SOL_SOCKET, SO_TCPSACK, &on, sizeof on);
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
    return CURL_SOCKOPT_OK; // un reglage refuse n'empeche pas de telecharger
}
static void fastNetwork(CURL *c) {
    curl_easy_setopt(c, CURLOPT_BUFFERSIZE, 256L * 1024);
    curl_easy_setopt(c, CURLOPT_SOCKOPTFUNCTION, tuneSocket);
}
// Tampon d'ecriture aligne ; a liberer apres fclose
static char *bigBuffer(FILE *f) {
    static const size_t SIZE = 512 * 1024;
    char *buf = f ? (char *) memalign(0x40, SIZE) : nullptr;
    if (buf) setvbuf(f, buf, _IOFBF, SIZE);
    return buf;
}
static void logSpeed(CURL *c, const char *what) {
    curl_off_t bytes = 0, speed = 0;
    curl_easy_getinfo(c, CURLINFO_SIZE_DOWNLOAD_T, &bytes);
    curl_easy_getinfo(c, CURLINFO_SPEED_DOWNLOAD_T, &speed);
    logLine(std::string(what) + " : " + std::to_string((long long) bytes / 1024) + " KB, " +
            std::to_string((long long) speed / 1024) + " KB/s");
}

// Reception d'une reponse : en memoire, ou dans wiiu/wwwiiu/download si ce n'est pas une page
struct Sink {
    CURL *curl;
    bool visit, decided = false, saving = false, failed = false, cancelled = false;
    std::string body, disposition, name, file, original;
    FILE *f = nullptr;
    char *buffer = nullptr;
};

static std::string downloadDir() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/download";
    mkdir(dir.c_str(), 0777);
    return dir;
}

// Nom de fichier sans chemin ni caracteres interdits sur la carte SD
static std::string safeName(const std::string &raw) {
    std::string n;
    for (unsigned char c : raw)
        n += isalnum(c) || c == '-' || c == '_' || c == '.' || c == ' ' || c == '(' || c == ')' ? (char) c : '_';
    while (!n.empty() && (n[0] == '.' || n[0] == ' ')) n.erase(0, 1);
    while (!n.empty() && (n.back() == '.' || n.back() == ' ')) n.pop_back();
    if (n.size() > 80) n = n.substr(n.size() - 80);
    return n.empty() ? "fichier" : n;
}

static size_t onHeader(char *data, size_t size, size_t n, void *user) {
    Sink *s = static_cast<Sink *>(user);
    std::string line(data, size * n), low = line;
    for (char &c : low) c = tolower((unsigned char) c);
    if (low.compare(0, 5, "http/") == 0) s->disposition.clear(); // nouvelle reponse apres redirection
    if (low.compare(0, 20, "content-disposition:") == 0) s->disposition = line.substr(20);
    return size * n;
}

// Faut-il enregistrer cette reponse au lieu de l'afficher ?
static void decide(Sink *s) {
    s->decided = true;
    long code = 0;
    char *type = nullptr, *effective = nullptr;
    curl_easy_getinfo(s->curl, CURLINFO_RESPONSE_CODE, &code);
    curl_easy_getinfo(s->curl, CURLINFO_CONTENT_TYPE, &type);
    curl_easy_getinfo(s->curl, CURLINFO_EFFECTIVE_URL, &effective);
    std::string mime = type ? type : "", low = s->disposition;
    for (char &c : mime) c = tolower((unsigned char) c);
    for (char &c : low) c = tolower((unsigned char) c);
    bool shown = mime.empty() || mime.compare(0, 5, "text/") == 0 || mime.find("html") != std::string::npos ||
                 mime.find("xml") != std::string::npos || mime.find("json") != std::string::npos ||
                 mime.find("javascript") != std::string::npos;
    if (effective && isApp(effective) && mime.find("html") == std::string::npos) shown = false;
    if (code != 200 || (shown && low.find("attachment") == std::string::npos)) return;
    s->saving = true;
    std::string name;
    size_t a = low.find("filename=");
    if (a != std::string::npos) {
        name = s->disposition.substr(a + 9);
        bool quoted = !name.empty() && name[0] == '"';
        if (quoted) name.erase(0, 1);
        name = name.substr(0, name.find_first_of(quoted ? "\"\r\n" : ";\r\n"));
    } else if (effective) {
        std::string url = effective;
        url = url.substr(0, url.find_first_of("?#"));
        std::string last = url.substr(url.find_last_of('/') + 1);
        char *d = curl_easy_unescape(nullptr, last.c_str(), 0, nullptr);
        if (d) name = d;
        curl_free(d);
    }
    name = safeName(name);
    std::string dir = downloadDir();
    if (dir.empty()) { s->failed = true; return; }
    s->name = name;
    s->original = name;
    struct stat st;
    for (int i = 2; i < 100 && stat((dir + "/" + s->name).c_str(), &st) == 0; i++) s->name = std::to_string(i) + "-" + name;
    s->file = dir + "/" + s->name;
    s->f = fopen((s->file + ".part").c_str(), "wb");
    s->buffer = bigBuffer(s->f);
    if (!s->f) s->failed = true;
}

static size_t onReceive(char *data, size_t size, size_t n, void *user) {
    Sink *s = static_cast<Sink *>(user);
    if (s->visit && !s->decided) decide(s);
    if (!s->saving) return onData(data, size, n, &s->body);
    if (!s->f || fwrite(data, 1, size * n, s->f) != size * n) { s->failed = true; return 0; }
    return size * n;
}

static int onProgress(void *user, curl_off_t total, curl_off_t done, curl_off_t, curl_off_t) {
    Sink *s = static_cast<Sink *>(user);
    if (progressHook && progressHook((double) done, (double) total, s->saving)) s->cancelled = true;
    return s->cancelled ? 1 : 0;
}

// Page d'accueil : acces rapides, favoris et dernieres pages visitees
static Page homePage() {
    Page p{"accueil", std::string("<meta charset=utf-8><body style=\"padding:24px\"><h1>wwwiiu</h1><p>") +
        tr("X: type an address or a search. + : menu.", "X : saisir une adresse ou une recherche. + : menu.") + "</p><h2>" +
        tr("Quick access", "Accès rapide") + "</h2><ul><li><a href=\"https://lite.duckduckgo.com/lite/\">DuckDuckGo</a></li><li><a href=\"" +
        tr("https://en.m.wikipedia.org/", "https://fr.m.wikipedia.org/") + "\">Wikipedia</a></li></ul>"};
    std::vector<std::string> favorites = readLines(favFile()), recent, visited = readLines(histFile());
    if (favorites.size() > 10) favorites.resize(10);
    for (size_t i = visited.size(); i-- > 0 && recent.size() < 8;)
        if (visited[i].compare(0, 4, "http") == 0 && std::find(recent.begin(), recent.end(), visited[i]) == recent.end())
            recent.push_back(visited[i]);
    if (!favorites.empty()) p.html += std::string("<h2>") + tr("Favorites", "Favoris") + "</h2>" + linkList(favorites);
    if (!recent.empty()) p.html += std::string("<h2>") + tr("Recently visited", "Visitées récemment") + "</h2>" + linkList(recent);
    return p;
}

// Aide : toutes les commandes
static Page helpPage() {
    const char *rows[][3] = {
        {"X", "Type an address or a search", "Saisir une adresse ou une recherche"},
        {"+", "Open the menu", "Ouvrir le menu"},
        {"B", "Previous page", "Page précédente"},
        {"(-)", "Play the video of the page, otherwise reading mode", "Lire la vidéo de la page, sinon mode lecture"},
        {"L / R", "Zoom out / in (remembered)", "Zoom arrière / avant (mémorisé)"},
        {"ZL + ZR", "Screenshot to the SD card", "Capture d'écran sur la carte SD"},
        {"Stick L", "Scroll", "Défiler"},
        {"Stick R", "Scroll fast", "Défiler vite"},
        {"Up / Down", "Scroll by steps", "Défiler par pas"},
        {"Left / Right", "Page up / page down", "Écran précédent / suivant"},
        {"L3 / R3", "Press a stick: top / bottom of the page", "Appui sur un stick : haut / bas de la page"},
        {"A", "Pause a video", "Mettre une vidéo en pause"},
        {"Swipe", "Right: previous page. Left: next page", "Vers la droite : précédente. Vers la gauche : suivante"},
    };
    Page p{"aide", std::string("<meta charset=utf-8><body style=\"padding:24px\"><h1>") + tr("Controls", "Commandes") + "</h1><table>"};
    for (const auto &r : rows) p.html += std::string("<tr><td style=\"width:190px;padding:6px\"><b>") + r[0] + "</b></td><td style=\"padding:6px\">" + tr(r[1], r[2]) + "</td></tr>";
    p.html += "</table>";
    return p;
}

// Enregistre le HTML de la page dans download ; renvoie le nom du fichier, ou "" en cas d'echec
static std::string savePage(const Page &page) {
    const std::string dir = downloadDir();
    if (dir.empty() || page.html.empty()) return "";
    std::string name = reader::title(page.html);
    if (name.empty()) name = hostOf(page.url);
    name = safeName(name.substr(0, 60));
    std::string file = name + ".html";
    struct stat st;
    for (int i = 2; i < 100 && stat((dir + "/" + file).c_str(), &st) == 0; i++) file = name + "-" + std::to_string(i) + ".html";
    if (stat((dir + "/" + file).c_str(), &st) == 0) return "";
    FILE *f = fopen((dir + "/" + file).c_str(), "wb");
    if (!f) return "";
    std::string html = page.html;
    if (page.url.compare(0, 4, "http") == 0 && page.url.find_first_of("\"<>") == std::string::npos) {
        size_t at = reader::lower(html).find("<head");
        at = at == std::string::npos ? 0 : html.find('>', at);
        html.insert(at == std::string::npos ? 0 : at ? at + 1 : 0, "<base href=\"" + page.url + "\">");
    }
    const bool ok = fwrite(html.data(), 1, html.size(), f) == html.size();
    return fclose(f) == 0 && ok ? file : "";
}

static Page load(const std::string &target, bool visit) {
    if (target.find("wbu.local") != std::string::npos) return Page{target, ""};
    if (target == "accueil") return homePage();
    if (target == "aide") return helpPage();
    if (target == "favoris") return listPage("favoris", tr("Favorites", "Favoris"), readLines(favFile()));
    if (target == "historique") {
        std::vector<std::string> h = readLines(histFile());
        return listPage("historique", tr("History", "Historique"), std::vector<std::string>(h.rbegin(), h.rend()));
    }
    const std::string url = direct(target);
    if (blocked(url)) return Page{url, ""};
    Page page;
    page.url = url;
    Sink sink;
    std::string &body = sink.body;
    sink.visit = visit;
    std::string post;
    post.swap(pendingPost); // une seule fois, pas pour les images ou les scripts
    static CURL *shared = nullptr; // reutilise les connexions deja ouvertes (pas de nouvelle negociation TLS)
    if (!shared) shared = curl_easy_init();
    CURL *curl = shared;
    if (curl) curl_easy_reset(curl);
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
    sink.curl = curl;
    fastNetwork(curl);
    if (visit) { // un gros fichier peut prendre longtemps : on coupe seulement si plus rien n'arrive
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 100L);
        curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 20L);
        curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
        curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &sink);
        curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, onHeader);
        curl_easy_setopt(curl, CURLOPT_HEADERDATA, &sink);
    } else curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onReceive);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &sink);
    CURLcode res = curl_easy_perform(curl);
    if (sink.saving) logSpeed(curl, "download speed");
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
    curl_easy_setopt(curl, CURLOPT_COOKIELIST, "FLUSH"); // cookies ecrits sur la carte
    curl_easy_setopt(curl, CURLOPT_COOKIELIST, "ALL");   // puis oublies : le fichier reste la reference
    curl_easy_reset(curl);
    if (sink.saving) { // telechargement : on garde le fichier seulement s'il est complet
        bool ok = sink.f && fclose(sink.f) == 0 && res == CURLE_OK && !sink.failed;
        free(sink.buffer);
        if (ok) ok = rename((sink.file + ".part").c_str(), sink.file.c_str()) == 0;
        if (!ok && !sink.file.empty()) remove((sink.file + ".part").c_str());
        logLine("download " + sink.name + (ok ? " ok" : " failed"));
        if (ok && isApp(sink.original)) {
            installFile = sink.file;
            installName = sink.original;
        }
        Page list = downloads();
        list.html = std::string("<meta charset=utf-8><p style=\"background:#fff3c4;padding:8px\">") +
                    (ok ? tr("Downloaded: ", "Téléchargé : ") + sink.name
                        : sink.cancelled ? std::string(tr("Download cancelled", "Téléchargement annulé"))
                                         : std::string(tr("Download failed", "Échec du téléchargement"))) +
                    "</p>" + list.html;
        return list;
    }
    if (res != CURLE_OK) logLine("error " + url.substr(0, url.find('?')) + " : " + curl_easy_strerror(res));
    // CURLE_WRITE_ERROR : page tronquee a MAX_PAGE, on affiche ce qu'on a.
    if (res != CURLE_OK && res != CURLE_WRITE_ERROR) {
        page.html = std::string("<p class=err>") + tr("Error: ", "Erreur : ") + curl_easy_strerror(res) + "</p>";
        return page;
    }
    // Google exige un JavaScript complet (controle anti-robots) : on affiche DuckDuckGo a la place
    size_t q = url.find("q=");
    if (q != std::string::npos && url.find("/search?") != std::string::npos && hostOf(url).find("google.") != std::string::npos &&
        hostOf(page.url).find("google.") != std::string::npos && body.find("/httpservice/retry/enablejs") != std::string::npos) {
        std::string query = url.substr(q + 2, url.find('&', q) - q - 2);
        Page other = load("https://lite.duckduckgo.com/lite/?q=" + query);
        other.html = std::string("<p style=\"background:#fff3c4;padding:8px\">") +
                     tr("Google refuses this browser: DuckDuckGo results.", "Google refuse ce navigateur : résultats DuckDuckGo.") +
                     "</p>" + other.html;
        return other;
    }
    if (body.find("challenge-platform") != std::string::npos && body.find("Just a moment") != std::string::npos)
        body = std::string("<meta charset=utf-8><h1>") + tr("Unsupported check", "Vérification non prise en charge") + "</h1><p>" +
               tr("This site requires an anti-bot check. Open it on your phone or PC.",
                  "Ce site demande une vérification anti-robots. Ouvre-le sur ton téléphone ou ton PC.") + "</p>";
    page.html = body;
    return page;
}

// Images, styles et scripts deja recus, pour ne pas les redemander a chaque page
static std::map<std::string, std::string> cache;
static size_t cacheSize = 0;
static const size_t MAX_CACHE = 8 * 1024 * 1024;

static void clearCache() {
    cache.clear();
    cacheSize = 0;
}
static void remember(const std::string &url, const std::string &body) {
    if (body.empty() || cache.count(url)) return;
    if (cacheSize + body.size() > MAX_CACHE) clearCache();
    cache[url] = body;
    cacheSize += body.size();
}
static std::string resource(const std::string &url) {
    auto found = cache.find(url);
    if (found != cache.end()) return found->second;
    std::string body = load(url).html;
    if (body.compare(0, 13, "<p class=err>") != 0) remember(url, body);
    return body;
}

// Adresses des images, feuilles de style et scripts d'une page
static std::vector<std::string> resourcesOf(const std::string &base, const std::string &html) {
    std::vector<std::string> urls;
    std::string low = html;
    for (char &c : low) c = tolower((unsigned char) c);
    for (size_t i = low.find('<'); i != std::string::npos && urls.size() < 40; i = low.find('<', i + 1)) {
        const char *key = low.compare(i, 5, "<img ") == 0 || low.compare(i, 8, "<script ") == 0 ? " src=" :
                          low.compare(i, 6, "<link ") == 0 ? " href=" : nullptr;
        if (!key) continue;
        size_t end = low.find('>', i);
        if (end == std::string::npos) break;
        std::string tag = low.substr(i, end - i);
        if (tag[1] == 'l' && tag.find("stylesheet") == std::string::npos) continue;
        size_t s = tag.find(key);
        if (s == std::string::npos) continue;
        size_t a = i + s + std::string(key).size();
        char q = html[a];
        bool quoted = q == '"' || q == '\'';
        if (quoted) a++;
        size_t b = quoted ? html.find(q, a) : html.find_first_of(" \t\r\n>", a);
        if (b == std::string::npos || b > i + 4096) continue;
        std::string ref = html.substr(a, b - a);
        for (size_t amp; (amp = ref.find("&amp;")) != std::string::npos;) ref.replace(amp, 5, "&");
        std::string url = resolve(base, ref);
        if (url.empty() || url.find("wbu.local") != std::string::npos || blocked(url) || cache.count(url)) continue;
        if (std::find(urls.begin(), urls.end(), url) == urls.end()) urls.push_back(url);
    }
    return urls;
}

// Telecharge les ressources d'une page en parallele avant la mise en forme
static void prefetch(const std::string &base, const std::string &html) {
    static CURLM *multi = nullptr; // garde les connexions ouvertes d'une page a l'autre
    if (!multi) {
        multi = curl_multi_init();
        if (!multi) return;
        curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 6L);
    }
    const std::vector<std::string> urls = resourcesOf(base, html);
    if (urls.empty()) return;
    const std::string jar = cookieFile();
    std::vector<std::string> bodies(urls.size());
    std::vector<CURL *> jobs;
    for (size_t i = 0; i < urls.size(); i++) {
        CURL *c = curl_easy_init();
        if (!c) break;
        curl_easy_setopt(c, CURLOPT_URL, urls[i].c_str());
        curl_easy_setopt(c, CURLOPT_CAINFO, "/vol/content/cacert.pem");
        curl_easy_setopt(c, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_COOKIEFILE, jar.c_str());
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &bodies[i]);
        curl_easy_setopt(c, CURLOPT_PRIVATE, (char *) (uintptr_t) i);
        curl_multi_add_handle(multi, c);
        jobs.push_back(c);
    }
    int active = 1;
    Uint32 end = SDL_GetTicks() + 12000;
    while (active && SDL_GetTicks() < end) {
        if (curl_multi_perform(multi, &active) != CURLM_OK) break;
        if (active) curl_multi_wait(multi, nullptr, 0, 50, nullptr);
        if (progressHook && progressHook(0, 0, false)) break;
    }
    int left = 0;
    while (CURLMsg *m = curl_multi_info_read(multi, &left)) {
        if (m->msg != CURLMSG_DONE || m->data.result != CURLE_OK) continue;
        char *index = nullptr;
        long code = 0;
        curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, &index);
        curl_easy_getinfo(m->easy_handle, CURLINFO_RESPONSE_CODE, &code);
        size_t i = (size_t) (uintptr_t) index;
        if (code == 200 && i < urls.size()) remember(urls[i], bodies[i]);
    }
    for (CURL *c : jobs) {
        curl_multi_remove_handle(multi, c);
        curl_easy_cleanup(c);
    }
}

// Fichiers de download que le navigateur sait afficher (noms sans chemin ni caractere special)
static bool readable(const std::string &name) {
    if (name != safeName(name)) return false;
    std::string low = name;
    for (char &c : low) c = tolower((unsigned char) c);
    for (const char *end : {".html", ".htm", ".txt"}) {
        const size_t n = strlen(end);
        if (low.size() > n && low.compare(low.size() - n, n, end) == 0) return true;
    }
    return false;
}

static Page openSaved(const std::string &name) {
    Page p{"lire:" + name, "<meta charset=utf-8>"};
    std::string content;
    const std::string dir = downloadDir();
    FILE *f = !dir.empty() && readable(name) ? fopen((dir + "/" + name).c_str(), "rb") : nullptr;
    char buf[4096];
    for (size_t n; f && content.size() < MAX_PAGE && (n = fread(buf, 1, sizeof buf, f));) content.append(buf, n);
    if (f) fclose(f);
    else return Page{p.url, p.html + "<p>" + tr("Cannot open this file", "Impossible d'ouvrir ce fichier") + "</p>"};
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".txt") == 0) {
        p.html += "<pre style=\"white-space:pre-wrap\">";
        for (char c : content) {
            if (c == '<') p.html += "&lt;";
            else if (c == '&') p.html += "&amp;";
            else p.html += c;
        }
        p.html += "</pre>";
    } else p.html = content;
    return p;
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
            if (n[0] == '.' || n.find('<') != std::string::npos) continue;
            if (readable(n)) p.html += "<li><a href=\"http://offline.local/" + n + "\">" + n + "</a></li>";
            else p.html += "<li>" + n + "</li>";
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
static int autoMode = 0;        // installer sans demander : 0 non (defaut), 1 au demarrage, 2 tout le temps
static bool autoMenu = false;   // menu deroulant de ce reglage ouvert
static long autoDone = 0;       // derniere version installee ainsi : jamais deux fois de suite (evite une boucle)
static float savedZoom = 1;     // zoom garde d'un lancement a l'autre
static int musicVolume = 3;     // 1 faible, 2 moyen, 3 fort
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
        if (l == "search=google") useGoogle = true;
        if (l == "search=duckduckgo") useGoogle = false;
        if (l == "apptheme=dark") darkUi = true;
        if (l == "pagetheme=dark") pageTheme = 1;
        if (l == "pagetheme=light") pageTheme = 2;
        if (l == "lang=fr") french = true;
        if (l == "music=on") savedMusic = 1;
        if (l == "music=off") savedMusic = 0;
        if (l == "autoupdate=on") autoMode = 1;
        if (l == "autoupdate=always") autoMode = 2;
        if (l.compare(0, 9, "autodone=") == 0) autoDone = atol(l.c_str() + 9);
        if (l.compare(0, 5, "zoom=") == 0) savedZoom = std::min(2.0f, std::max(0.75f, atoi(l.c_str() + 5) / 100.0f));
        if (l.compare(0, 7, "volume=") == 0) musicVolume = std::min(3, std::max(1, atoi(l.c_str() + 7)));
    }
}

namespace update {
static std::string available; // numero de la nouvelle version proposee, sinon vide
static std::string availableName; // son nom (b0.042-2), ou le numero a defaut
static int state = 0;         // 0 rien, 1 verification, 2 a jour, 3 echec, 4 installee
static std::string betaText();
}

static int settingsTab = 0;
static int musicSetting = -1; // -1 : pas encore demande, 0 : non, 1 : oui

static void saveSettings() {
    writeLines(settingsFile(), {useGoogle ? "search=google" : "search=duckduckgo", french ? "lang=fr" : "lang=en",
                               musicSetting == 1 ? "music=on" : musicSetting == 0 ? "music=off" : "music=ask",
                               darkUi ? "apptheme=dark" : "apptheme=light",
                               pageTheme == 1 ? "pagetheme=dark" : pageTheme == 2 ? "pagetheme=light" : "pagetheme=site",
                               autoMode == 2 ? "autoupdate=always" : autoMode == 1 ? "autoupdate=on" : "autoupdate=off",
                               "autodone=" + std::to_string(autoDone), "zoom=" + std::to_string((int) (savedZoom * 100)),
                               "volume=" + std::to_string(musicVolume)});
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
        const char *tabs[] = {tr("General", "Général"), tr("Language", "Langue"), tr("Data", "Données"), tr("Theme", "Thème"), tr("Update", "Mise à jour")};
        for (int i = 0; i < 5; i++)
            add(i * (width / 5), 80, width / 5 - 12, 70, tabs[i], "tab" + std::to_string(i), i == settingsTab ? 2 : 1);
        if (settingsTab == 0) {
            add(0, 190, width, 40, tr("Search engine", "Moteur de recherche"), "", 0);
            add(0, 240, width / 2 - 12, 70, "Google", "google", useGoogle ? 2 : 1);
            add(width / 2, 240, width / 2 - 12, 70, "DuckDuckGo", "ddg", useGoogle ? 1 : 2);
            add(0, 350, width, 40, tr("Background music", "Musique de fond"), "", 0);
            const char *levels[] = {tr("Off", "Non"), tr("Low", "Faible"), tr("Medium", "Moyen"), tr("High", "Fort")};
            for (int i = 0; i < 4; i++)
                add(i * (width / 4), 400, width / 4 - 12, 70, levels[i], i ? "vol" + std::to_string(i) : std::string("music0"),
                    i == (musicSetting == 1 ? musicVolume : 0) ? 2 : 1);
            add(0, 500, width, 40, "wwwiiu Ver. " APP_VERSION, "", 0);
        } else if (settingsTab == 4) {
            std::string status = !update::available.empty() ? std::string(tr("New version available: ", "Nouvelle version disponible : ")) + "Ver. " + update::availableName
                : update::state == 1 ? tr("Checking...", "Vérification...")
                : update::state == 2 ? tr("wwwiiu is up to date", "wwwiiu est à jour")
                : update::state == 3 ? tr("Could not check for updates", "Impossible de vérifier les mises à jour")
                : update::state == 4 ? tr("Updated: restart wwwiiu", "Mis à jour : relance wwwiiu") : "";
            add(0, 190, width, 40, std::string(tr("Installed version: ", "Version installée : ")) + "Ver. " APP_VERSION, "", 0);
            add(0, 250, width, 70, tr("Check for updates", "Rechercher une mise à jour"), "checkupdate", 1);
            add(0, 330, width, 40, status, "", 0);
            const char *modes[] = {tr("Off", "Non"), tr("At startup", "Au démarrage"), tr("Always", "Tout le temps")};
            add(0, 380, width, 70, std::string(tr("Automatic update: ", "Mise à jour auto : ")) + modes[autoMode] +
                (autoMenu ? "  ▲" : "  ▼"), "automenu", 1);
            if (autoMenu) { // le menu deroule prend la place de la cle beta
                for (int i = 0; i < 3; i++)
                    add(width / 4, 455 + i * 60, width / 2, 56, modes[i], "auto" + std::to_string(i), i == autoMode ? 2 : 1);
            } else {
                add(0, 470, width, 70, tr("Beta key", "Clé bêta"), "betakey", 1);
                add(0, 550, width, 40, update::betaText(), "", 0);
            }
        } else if (settingsTab == 3) {
            add(0, 190, width, 40, tr("Application theme", "Thème de l'application"), "", 0);
            add(0, 240, width / 2 - 12, 70, tr("Light", "Clair"), "applight", darkUi ? 1 : 2);
            add(width / 2, 240, width / 2 - 12, 70, tr("Dark", "Sombre"), "appdark", darkUi ? 2 : 1);
            add(0, 350, width, 40, tr("Page theme (applies to the next page)", "Thème des pages (dès la page suivante)"), "", 0);
            add(0, 400, width / 3 - 12, 70, tr("Site default", "Celui du site"), "page0", pageTheme == 0 ? 2 : 1);
            add(width / 3, 400, width / 3 - 12, 70, tr("Light", "Clair"), "page2", pageTheme == 2 ? 2 : 1);
            add(2 * (width / 3), 400, width / 3 - 12, 70, tr("Dark", "Sombre"), "page1", pageTheme == 1 ? 2 : 1);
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

// Page "Credits" : auteurs, puis le texte des licences (content/licenses.txt)
static Page credits() {
    Page p{"credits", std::string("<meta charset=utf-8><body style=padding:24px><h1>") + tr("Credits", "Crédits") + "</h1><p>" +
        tr("Idea and logo: ", "Idée et logo : ") + "<b>rule86ofinternet</b></p><p>" + tr("Music: ", "Musique : ") +
        "<b>KaisenKai</b></p><p>" + tr("All app code: ", "Tout le code de l'application : ") + "<b>Claude (Anthropic)</b></p><p>" + tr("Main funding (7-day Claude Pro trial): ", "Financement principal (essai Claude Pro de 7 jours) : ") +
        "<b>KatsuMaki01</b></p><h2>" + tr("Libraries", "Bibliothèques") + "</h2><ul>"
        "<li>litehtml : Yuri Kobets (tordex)</li><li>gumbo : Google</li>"
        "<li>QuickJS : Fabrice Bellard, Charlie Gordon, Ben Noordhuis, Saúl Ibarra Corretgé</li>"
        "<li>libcurl : Daniel Stenberg and contributors</li><li>Mbed TLS : Mbed TLS Contributors</li>"
        "<li>SDL2, SDL_ttf, SDL_image : Sam Lantinga and contributors</li>"
        "<li>FreeType : The FreeType Project</li><li>HarfBuzz : Google, Behdad Esfahbod and others</li>"
        "<li>libpng : The PNG Reference Library Authors</li>"
        "<li>libjpeg-turbo : D. R. Commander, Independent JPEG Group and others</li><li>libwebp : Google</li>"
        "<li>zlib : Jean-loup Gailly, Mark Adler</li><li>bzip2 : Julian Seward</li><li>brotli : The Brotli Authors</li>"
        "<li>wut, devkitPPC : devkitPro and contributors</li><li>Certificates : Mozilla, curl project</li></ul><h2>" +
        tr("Licenses", "Licences") + "</h2><pre style=\"white-space:pre-wrap;font-size:16px\">"};
    FILE *f = fopen("/vol/content/licenses.txt", "r");
    char buf[512];
    while (f && fgets(buf, sizeof buf, f))
        for (const char *c = buf; *c; c++) {
            if (*c == '<') p.html += "&lt;";
            else if (*c == '&') p.html += "&amp;";
            else p.html += *c;
        }
    if (f) fclose(f);
    p.html += "</pre>";
    return p;
}

// Navigation demandee par l'utilisateur : pages internes comprises
static Page navigate(const std::string &target) {
    if (target == "credits") return credits();
    if (target == "downloads") return downloads();
    if (target.compare(0, 5, "lire:") == 0) return openSaved(target.substr(5));
    if (target == "parametres") return Page{"parametres", ""};
    if (target == "workshop") return workshop("");
    if (target.compare(0, 18, "https://wbu.local/") == 0) return workshop(target.substr(18));
    logLine("page " + target.substr(0, target.find('?')));
    return load(target, true);
}

struct Button { SDL_Rect r; std::string label; };
static SDL_Renderer *ren;
static TTF_Font *font;
#include "view.h"

// Rectangle arrondi avec degrade vertical
static void rawGrad(SDL_Rect r, SDL_Color a, SDL_Color b, int rad) {
    for (int i = 0; i < r.h; i++) {
        float t = (float) i / r.h;
        int d = i < rad ? rad - i : i >= r.h - rad ? i - (r.h - rad - 1) : 0;
        int in = d ? rad - (int) SDL_sqrtf((float) (rad * rad - d * d)) : 0;
        SDL_SetRenderDrawColor(ren, a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                               a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
        SDL_RenderDrawLine(ren, r.x + in, r.y + i, r.x + r.w - 1 - in, r.y + i);
    }
}
// En theme sombre, les fonds clairs sont assombris
static SDL_Color shade(SDL_Color c) {
    if (!darkUi) return c;
    return {(Uint8) (c.r * 0.17f), (Uint8) (c.g * 0.18f), (Uint8) (c.b * 0.22f), c.a};
}
static void grad(SDL_Rect r, SDL_Color a, SDL_Color b, int rad) { rawGrad(r, shade(a), shade(b), rad); }

// Bouton brillant : bordure, degrade, reflet
static void glossy(SDL_Rect r, bool active) {
    int rad = r.h / 4;
    if (darkUi) {
        rawGrad(r, {80, 125, 170, 255}, {50, 85, 125, 255}, rad);
        SDL_Rect in = {r.x + 2, r.y + 2, r.w - 4, r.h - 4};
        if (active) rawGrad(in, {40, 130, 210, 255}, {20, 80, 145, 255}, rad - 2);
        else rawGrad(in, {58, 65, 78, 255}, {34, 39, 49, 255}, rad - 2);
        return;
    }
    grad(r, {90, 165, 215, 255}, {60, 130, 190, 255}, rad);
    SDL_Rect in = {r.x + 2, r.y + 2, r.w - 4, r.h - 4};
    if (active) grad(in, {255, 240, 170, 255}, {255, 195, 60, 255}, rad - 2);
    else grad(in, {250, 253, 255, 255}, {185, 222, 245, 255}, rad - 2);
    grad({r.x + 6, r.y + 4, r.w - 12, r.h / 2 - 4}, {255, 255, 255, 230}, {255, 255, 255, 70}, rad / 2);
}
static void bubble(int cx, int cy, int rad) {
    for (int y = -rad; y <= rad; y++) {
        int x = (int) SDL_sqrtf((float) (rad * rad - y * y));
        SDL_SetRenderDrawColor(ren, 255, 255, 255, (30 + 60 * (rad - y) / (2 * rad)) / (darkUi ? 5 : 1));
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
static SDL_Color INK = {30, 30, 35, 255}, BLUE = {20, 100, 190, 255};
static void applyTheme() {
    INK = darkUi ? SDL_Color{232, 234, 238, 255} : SDL_Color{30, 30, 35, 255};
    BLUE = darkUi ? SDL_Color{115, 185, 255, 255} : SDL_Color{20, 100, 190, 255};
}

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
    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
    thick(cx - 20, cy - 2, cx, cy - 19);
    thick(cx, cy - 19, cx + 20, cy - 2);
    thick(cx - 13, cy - 4, cx - 13, cy + 17);
    thick(cx + 13, cy - 4, cx + 13, cy + 17);
    thick(cx - 13, cy + 17, cx + 13, cy + 17);
}
static void reloadIcon(int cx, int cy) {
    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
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
        SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
        for (int i = 0; i < 10; i++) thick(px[i], py[i], px[(i + 1) % 10], py[(i + 1) % 10]);
    }
}

static bool inside(const SDL_Rect &r, int x, int y) {
    SDL_Point p = {x, y};
    return SDL_PointInRect(&p, &r);
}

static SDL_GameController *pad = nullptr;

// Pendant un chargement long : avancement, et B pour annuler
static bool showProgress(double done, double total, bool saving) {
    static Uint32 last = 0;
    SDL_PumpEvents(); // le bouton HOME reste actif
    if (pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B)) {
        SDL_FlushEvent(SDL_CONTROLLERBUTTONDOWN); // ce B ne doit pas revenir en arriere
        return true;
    }
    if (!saving || SDL_GetTicks() - last < 250) return false;
    last = SDL_GetTicks();
    char line[96];
    if (total > 0) snprintf(line, sizeof line, "%.1f / %.1f Mo   (B : %s)", done / 1048576, total / 1048576, tr("cancel", "annuler"));
    else snprintf(line, sizeof line, "%.1f Mo   (B : %s)", done / 1048576, tr("cancel", "annuler"));
    glossy({340, 300, 600, 120}, false);
    centered(tr("Downloading...", "Téléchargement..."), {340, 310, 600, 50}, INK);
    centered(line, {340, 360, 600, 50}, INK);
    SDL_RenderPresent(ren);
    return false;
}

#include "video.h"
#include "update.h"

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
    std::vector<Button> menu; // 10 entrees, de haut en bas
    for (int i = 0; i < 10; i++) menu.push_back({{16, 92 + i * 62, 268, 56}, ""});
    setupFolders();
    progressHook = showProgress;
    refreshAdblock();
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
    applyTheme();
    auto splash = [&](const char *text) { // ecran de chargement : logo et une ligne
        background();
        if (logo) {
            const SDL_Rect big = {560, 220, 160, 160};
            SDL_RenderCopy(ren, logo, nullptr, &big);
        }
        centered(text, {240, 420, 800, 60}, INK);
        SDL_RenderPresent(ren);
    };
    splash(tr("Loading...", "Chargement...")); // l'ecran de lancement de la console se retire des la premiere image
    update::check(true);
    // mise a jour automatique : faite ici, avant d'ouvrir l'application
    std::string bootNotice;
    long tried = 0; // version deja essayee : pas de nouvel essai automatique avant le prochain lancement
    if (autoMode > 0) {
        for (int i = 0; i < SDL_NumJoysticks() && !pad; i++)
            if (SDL_IsGameController(i)) pad = SDL_GameControllerOpen(i);
        while (update::state == 1) {
            SDL_PumpEvents();
            if (SDL_HasEvent(SDL_QUIT) || (pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B))) break;
            update::poll();
            splash(tr("Checking for updates... (B: skip)", "Recherche d'une mise à jour... (B : passer)"));
            SDL_Delay(16);
        }
        SDL_FlushEvent(SDL_CONTROLLERBUTTONDOWN);
        const long number = atol(update::available.c_str());
        if (number > 0 && number != autoDone) { // sinon on demande : la meme version revient apres installation
            tried = number;
            splash(tr("Updating...", "Mise à jour..."));
            bootNotice = update::install();
            if (update::state == 4) {
                autoDone = number;
                saveSettings();
            }
        }
    }
    Page page = update::restarting ? Page{HOME_URL, ""} : load(HOME_URL); // en relance, plus de certificats
    view.show(page);
    std::string videoUrl = page.url.compare(0, 4, "http") == 0 ? video::find(page.url, page.html) : ""; // video de la page
    if (page.url.compare(0, 4, "http") == 0) addHistory(page.url);
    bool menuOpen = false, fav = isFavorite(page.url);
    int scrollY = 0;
    std::vector<std::string> history;
    std::string address, next;
    int fingerX = 0, fingerY = 0, dragY = 0;
    bool typing = false, dragged = false, running = true, remember = true;
    bool touching = false; // un doigt est pose : sans lui, pas de glissement

    bool shot = false;
    std::string notice = bootNotice;
    Uint32 noticeEnd = bootNotice.empty() ? 0 : SDL_GetTicks() + 6000;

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
    float zoom = savedZoom;
    view.setZoom(zoom);
    std::map<std::string, int> scrolls; // position dans chaque page, retrouvee avec precedent / suivant
    bool restoring = false;
    bool reading = false; // mode lecture actif
    auto forward = [&]() {
        if (ahead.empty()) return;
        next = ahead.back();
        restoring = true;
        ahead.pop_back();
        goingForward = true;
    };
    auto back = [&]() {
        if (history.empty()) return;
        ahead.push_back(page.url);
        next = history.back();
        restoring = true;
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
    bool keyEntry = false; // le clavier saisit le code beta
    Uint32 keyboardClosed = 0; // moment ou le clavier a ete ferme
    const SDL_Rect videoButton = {1030, 632, 232, 72};
    auto playVideo = [&](const std::string &url) {
        if (speaker) SDL_PauseAudioDevice(speaker, 1); // pas de musique pendant une video
        uint32_t dim = 0, off = 0; // ni ecran assombri ni extinction automatique pendant la video
        IMIsDimEnabled(&dim);
        IMIsAPDEnabled(&off);
        IMDisableDim();
        IMDisableAPD();
        std::string error = video::play(url);
        if (dim) IMEnableDim();
        if (off) IMEnableAPD();
        if (!error.empty()) {
            notice = error;
            noticeEnd = SDL_GetTicks() + 4000;
        }
    };
    // Mode lecture : la meme page reduite a son texte et ses images ; un second appel revient a l'originale
    auto toggleReader = [&]() {
        if (reading) view.show(page);
        else {
            const std::string simple = page.url.compare(0, 4, "http") == 0 ? reader::extract(page.html) : "";
            if (simple.empty()) {
                notice = tr("Nothing to read on this page", "Rien à lire sur cette page");
                noticeEnd = SDL_GetTicks() + 2000;
                return;
            }
            view.show(Page{page.url, simple});
        }
        reading = !reading;
        scrollY = 0;
    };
    auto openField = [&]() {
        view.wantsText = false;
        typing = field = true;
        address.clear();
        SDL_WiiUSetSWKBDInitialText(view.fieldValue.c_str());
        SDL_StartTextInput();
    };
    auto answerInstall = [&](bool yes) {
        if (yes && !installSure && (isPlugin(installName) || isModule(installName))) {
            installSure = true; // il faut confirmer une deuxieme fois
            return;
        }
        if (yes) {
            notice = installApp() ? std::string(tr("Installed in ", "Installé dans ")) + installFolder(installName) : tr("Install failed", "Installation impossible");
            noticeEnd = SDL_GetTicks() + 3000;
            next = "downloads"; // la liste a change
            remember = false;
        }
        installSure = false;
        installFile.clear();
    };
    bool askUpdate = false; // fenetre "mettre a jour ?" affichee
    Uint32 lastCheck = SDL_GetTicks(); // mode "tout le temps" : on reverifie toutes les 5 minutes
    bool periodic = false;             // la verification vient de la minuterie : elle ne pose jamais de question
    auto answerUpdate = [&](bool yes) {
        askUpdate = false;
        if (!yes) { update::available.clear(); return; }
        notice = update::install();
        SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION);
        noticeEnd = SDL_GetTicks() + 6000;
    };
    auto tap = [&](int x, int y) {
        if (musicSetting < 0) { // question du premier lancement
            if (inside(yesButton, x, y)) chooseMusic(true);
            else if (inside(noButton, x, y)) chooseMusic(false);
            return;
        }
        if (askUpdate) {
            if (inside(yesButton, x, y)) answerUpdate(true);
            else if (inside(noButton, x, y)) answerUpdate(false);
            return;
        }
        if (!installFile.empty()) { // question "installer ?"
            if (inside(installSure ? noButton : yesButton, x, y)) answerInstall(true);
            else if (inside(installSure ? yesButton : noButton, x, y)) answerInstall(false);
            return;
        }
        if (!videoUrl.empty() && inside(videoButton, x, y)) { playVideo(videoUrl); return; }
        if (menuOpen && x < 300 && y >= 80) {
            const char *targets[] = {"accueil", "favoris", "historique", "", "", "workshop", "downloads", "parametres", "aide", "credits"};
            for (size_t i = 0; i < menu.size(); i++) {
                if (!inside(menu[i].r, x, y)) continue;
                if (i != 3 && i != 4) { next = targets[i]; continue; }
                menuOpen = false; // lecture et enregistrement agissent sur la page affichee
                view.setArea(0, 1280);
                if (i == 3) toggleReader();
                else {
                    const std::string file = page.url.compare(0, 4, "http") == 0 ? savePage(page) : "";
                    notice = file.empty() ? std::string(tr("Cannot save this page", "Impossible d'enregistrer cette page"))
                                          : std::string(tr("Saved: download/", "Enregistrée : download/")) + file.substr(0, 40);
                    noticeEnd = SDL_GetTicks() + 3000;
                }
                scroll(0);
            }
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
        else if (inside(reloadButton, x, y)) { clearCache(); next = page.url; remember = false; }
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
                    if (a.compare(0, 3, "tab") == 0) { settingsTab = a[3] - '0'; scrollY = 0; autoMenu = false; }
                    else if (a == "google" || a == "ddg") { useGoogle = a == "google"; saveSettings(); }
                    else if (a == "music0") chooseMusic(false);
                    else if (a.compare(0, 3, "vol") == 0) { musicVolume = a[3] - '0'; chooseMusic(true); }
                    else if (a == "applight" || a == "appdark") { darkUi = a == "appdark"; applyTheme(); saveSettings(); }
                    else if (a.compare(0, 4, "page") == 0) { pageTheme = a[4] - '0'; saveSettings(); }
                    else if (a == "checkupdate") { periodic = false; update::available.clear(); update::check(false); }
                    else if (a == "automenu") autoMenu = !autoMenu;
                    else if (a == "auto0" || a == "auto1" || a == "auto2") {
                        autoMode = a[4] - '0';
                        autoMenu = false;
                        saveSettings();
                        if (autoMode == 2 && update::state != 4) { // tout de suite, sans attendre 5 minutes
                            periodic = false;
                            lastCheck = SDL_GetTicks();
                            update::available.clear();
                            update::check(false);
                        }
                    }
                    else if (a == "betakey") { keyEntry = typing = true; address.clear(); SDL_WiiUSetSWKBDInitialText(""); SDL_StartTextInput(); }
        else if (a == "en" || a == "fr") { french = a == "fr"; saveSettings(); }
                    else if (a == "history" || a == "cookies" || a == "logs") {
                        std::string file = a == "history" ? histFile() : a == "cookies" ? cookieFile() : logFile();
                        remove(file.c_str());
                        if (a == "history") {
                            std::vector<std::string> kept;
                            for (const std::string &line : readLines(titlesFile()))
                                if (isFavorite(line.substr(0, line.find('\t')))) kept.push_back(line);
                            writeLines(titlesFile(), kept);
                        }
                        notice = tr("Cleared", "Effacé");
                        noticeEnd = SDL_GetTicks() + 1500;
                    } else { next = a; remember = false; }
                    return;
                }
                return;
            }
            next = view.click(x, y, scrollY);
            // fichiers de download : ouverts seulement depuis la page Telechargements
            if (next.compare(0, 21, "http://offline.local/") == 0)
                next = page.url == "downloads" ? "lire:" + next.substr(21) : "";
            if (view.wantsText) openField();
            // seule la page Workshop a le droit d'installer des addons
            if (next.compare(0, 18, "https://wbu.local/") == 0) { // jamais depuis une page web
                next.clear();
                pendingPost.clear();
            }
        }
    };

    while (running) {
        if (update::restarting) {
            SDL_Event quit;
            while (SDL_PollEvent(&quit))
                if (quit.type == SDL_QUIT) running = false;
            background();
            centered(notice, {140, 320, 1000, 80}, INK);
            SDL_RenderPresent(ren);
            SDL_Delay(16);
            continue;
        }
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) running = false;
            else if (e.type == SDL_TEXTINPUT && typing) address += e.text.text;
            else if (typing && e.type != SDL_CONTROLLERDEVICEADDED) continue;
            else if (e.type == SDL_CONTROLLERDEVICEADDED) pad = SDL_GameControllerOpen(e.cdevice.which);
            else if (e.type == SDL_FINGERDOWN) {
                fingerX = e.tfinger.x * 1280;
                touching = true;
                fingerY = dragY = e.tfinger.y * 720;
                dragged = false;
            } else if (e.type == SDL_FINGERMOTION) {
                int y = e.tfinger.y * 720;
                if (abs(y - fingerY) > 20) dragged = true;
                if (dragged && abs(y - dragY) >= 8) { scroll(dragY - y); dragY = y; }
            } else if (e.type == SDL_FINGERUP) {
                const int sx = (int) (e.tfinger.x * 1280) - fingerX, sy = (int) (e.tfinger.y * 720) - fingerY;
                const bool swipe = touching;
                touching = false;
                if (swipe && abs(sx) > 300 && abs(sy) < 90 && fingerY >= 80 && !askUpdate && installFile.empty() && musicSetting >= 0) {
                    if (sx > 0) back(); // glissement horizontal : precedente ou suivante
                    else forward();
                } else if (!dragged) tap(e.tfinger.x * 1280, e.tfinger.y * 720);
            } else if (e.type == SDL_CONTROLLERBUTTONDOWN) {
                int b = e.cbutton.button;
                if (musicSetting < 0) {
                    if (b == SDL_CONTROLLER_BUTTON_A) chooseMusic(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) chooseMusic(false);
                    continue;
                }
                if (askUpdate) {
                    if (b == SDL_CONTROLLER_BUTTON_A) answerUpdate(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) answerUpdate(false);
                    continue;
                }
                if (!installFile.empty()) {
                    if (b == (installSure ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_A)) answerInstall(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) answerInstall(false);
                    continue;
                }
                int dx = b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? -1 : 0;
                int dy = b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 0;
                if (b == SDL_CONTROLLER_BUTTON_LEFTSHOULDER || b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) {
                    zoom += b == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER ? 0.25f : -0.25f;
                    zoom = zoom < 0.75f ? 0.75f : zoom > 2 ? 2 : zoom;
                    view.setZoom(zoom);
                    scroll(0);
                    notice = "Zoom " + std::to_string((int) (zoom * 100)) + " %";
                    noticeEnd = SDL_GetTicks() + 1500;
                    savedZoom = zoom;
                    saveSettings();
                }
                {
                    scroll(dy * 200 + dx * 560);
                    if (b == SDL_CONTROLLER_BUTTON_LEFTSTICK) scroll(-(1 << 24));
                    if (b == SDL_CONTROLLER_BUTTON_RIGHTSTICK) scroll(1 << 24);
                    if (b == SDL_CONTROLLER_BUTTON_B) { if (menuOpen) menuOpen = false; else back(); view.setArea(menuOpen ? 300 : 0, menuOpen ? 980 : 1280); }
                    if (b == SDL_CONTROLLER_BUTTON_START) {
                        menuOpen = !menuOpen;
                        view.setArea(menuOpen ? 300 : 0, menuOpen ? 980 : 1280);
                    }
                    if (b == SDL_CONTROLLER_BUTTON_X) openKeyboard();
                    if (b == SDL_CONTROLLER_BUTTON_BACK) {
                        if (!videoUrl.empty()) playVideo(videoUrl);
                        else { toggleReader(); scroll(0); }
                    }
                }
            }
        }

        // Fin de saisie : OK (texte recu) ou clavier ferme
        if (typing && (!address.empty() || !SDL_IsScreenKeyboardShown(win))) {
            typing = false;
            SDL_StopTextInput();
            keyboardClosed = SDL_GetTicks();
            if (keyEntry) { // texte vide : clavier ferme ou code efface
                if (!address.empty()) {
                    update::stop(); // une verification en cours utiliserait l'ancien code
                    periodic = false;
                    update::setBetaKey(address);
                    update::available.clear();
                    update::check(false);
                }
                keyEntry = false;
            } else if (field) {
                if (!address.empty()) view.setText(address);
            } else if (!address.empty()) next = toUrl(address);
            field = false;
        }

        // Capture d'ecran : ZL + ZR ensemble
        if (pad) {
            static bool combo = false;
            bool both = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000 &&
                SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
            if (both && !combo) shot = true;
            combo = both;
        }

        // Defilement fluide avec le stick gauche
        if (pad && !typing) {
            int axis = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
            if (abs(axis) > 8000) scroll(axis / 1200);
            int fast = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
            if (abs(fast) > 8000) scroll(fast / 300);
        }

        background();
        if (!typing && next.empty()) {
            std::string url = view.update();
            static Uint32 lastScripted = 0; // pas de redirections en boucle
            if (!url.empty() && url != page.url && SDL_GetTicks() - lastScripted > 2000) {
                next = url;
                lastScripted = SDL_GetTicks();
            }
        }
        view.paint(scrollY);
        const int depth = view.maxScroll();
        if (depth > 0 && page.url != "parametres" && page.url != "workshop") { // barre de defilement
            const int seen = (int) (640 / zoom), thumb = std::max(40, 640 * seen / (seen + depth));
            const SDL_Rect bar = {1270, 80 + (640 - thumb) * std::min(scrollY, depth) / depth, 8, thumb};
            SDL_SetRenderDrawColor(ren, 120, 135, 155, 255);
            SDL_RenderFillRect(ren, &bar);
        }
        if (page.url == "parametres" || page.url == "workshop") {
            int x0 = menuOpen ? 300 : 0, w0 = menuOpen ? 980 : 1280;
            grad({x0, 80, w0, 640}, {244, 251, 255, 255}, {200, 230, 250, 255}, 0);
            for (const Widget &it : widgets(page.url, x0, w0, scrollY)) {
                if (it.kind == 0) { text(it.label, it.r.x, it.r.y + 4, INK); continue; }
                glossy(it.r, it.kind == 2);
                centered(it.label, it.r, INK);
                if (it.kind == 3) { // fleche de telechargement
                    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
                    int cx = it.r.x + 30, cy = it.r.y + 35;
                    thick(cx, cy - 18, cx, cy + 6); thick(cx - 10, cy - 4, cx, cy + 7);
                    thick(cx + 10, cy - 4, cx, cy + 7); thick(cx - 14, cy + 16, cx + 14, cy + 16);
                }
            }
        }
        grad({0, 0, 1280, 80}, {255, 255, 255, 255}, {170, 215, 245, 255}, 0);
        if (logo) SDL_RenderCopy(ren, logo, nullptr, &menuButton);
        for (const SDL_Rect &r : {backButton, forwardButton, reloadButton, httpsButton, addressBar, trashButton}) glossy(r, false);
        SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, history.empty() ? 80 : 255);
        thick(106, 40, 142, 40); thick(106, 40, 122, 24); thick(106, 40, 122, 56);
        SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, ahead.empty() ? 80 : 255);
        thick(228, 40, 192, 40); thick(228, 40, 212, 24); thick(228, 40, 212, 56);
        reloadIcon(308, 40);
        centered("://", httpsButton, BLUE);
        SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255); // poubelle
        thick(932, 27, 962, 27); thick(942, 21, 952, 21);
        thick(936, 30, 938, 58); thick(958, 30, 956, 58); thick(938, 58, 956, 58);
        thick(947, 34, 947, 52);
        glossy(starButton, false);
        starIcon(1030, 41, fav);
        if (!cleared && page.url.compare(0, 4, "http") == 0) text(page.url.substr(0, 30), addressBar.x + 14, addressBar.y + 15, INK);
        char date[16] = "";
        time_t now = time(nullptr);
        if (tm *local = localtime(&now)) strftime(date, sizeof date, "%d/%m/%Y", local);
        // mini-version (b0.042-5) : "TEST" en rouge a la place de la date
        if (strchr(APP_VERSION, '-')) centered("TEST", {1080, 8, 196, 32}, {220, 30, 30, 255});
        else centered(date, {1080, 8, 196, 32}, BLUE);
        centered("Ver. " APP_VERSION, {1080, 42, 196, 32}, BLUE);
        if (!videoUrl.empty()) {
            glossy(videoButton, true);
            centered(tr("Play video (-)", "Lire la vidéo (-)"), videoButton, INK);
        }
        if (menuOpen) {
            grad({0, 80, 300, 640}, {240, 250, 255, 255}, {170, 215, 245, 255}, 0);
            const char *names[] = {tr("Home", "Accueil"), tr("Favorites", "Favoris"), tr("History", "Historique"),
                reading ? tr("Original page", "Page d'origine") : tr("Reading mode", "Mode lecture"), tr("Save page", "Enregistrer"),
                "Add-ons", tr("Downloads", "Téléchargements"), tr("Settings", "Paramètres"), tr("Controls", "Commandes"), tr("Credits", "Crédits")};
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
        if (!installFile.empty()) {
            struct stat st;
            bool exists = stat(appPath(installName).c_str(), &st) == 0, risky = isPlugin(installName) || isModule(installName);
            const char *title = isPlugin(installName) ? tr("This is an Aroma plugin. Install it?", "C'est un plugin Aroma. L'installer ?")
                              : isModule(installName) ? tr("This is an Aroma module. Install it?", "C'est un module Aroma. L'installer ?")
                              : tr("This is a homebrew app. Install it?", "C'est une application homebrew. L'installer ?");
            grad({0, 80, 1280, 640}, {20, 40, 70, 180}, {20, 40, 70, 180}, 0);
            grad({140, 160, 1000, 360}, {245, 252, 255, 255}, installSure ? SDL_Color{255, 205, 150, 255} : SDL_Color{180, 220, 248, 255}, 28);
            centered(installSure ? tr("Are you really sure?", "Es-tu vraiment sûr ?") : title, {140, 180, 1000, 50}, INK);
            centered(installName.substr(0, 50), {140, 235, 1000, 40}, BLUE);
            if (installSure) {
                centered(tr("A bad file can stop the console from starting.", "Un mauvais fichier peut empêcher la console de démarrer."), {140, 290, 1000, 40}, INK);
                centered(tr("To fix it: delete it from the SD card on a PC.", "Pour réparer : supprime-le de la carte SD sur un PC."), {140, 335, 1000, 40}, INK);
            } else {
                centered(exists ? tr("It will replace the installed one.", "Il remplacera celui déjà installé.")
                                : tr("Only install files you trust.", "N'installe que des fichiers de confiance."), {140, 300, 1000, 40}, INK);
                if (risky) centered(tr("Active after restarting the console.", "Actif après un redémarrage de la console."), {140, 345, 1000, 40}, INK);
            }
            // 2e fenetre : "Oui" passe a droite
            SDL_Rect yes = installSure ? noButton : yesButton, no = installSure ? yesButton : noButton;
            glossy(yes, false);
            centered(installSure ? tr("Install (X)", "Installer (X)") : tr("Yes (A)", "Oui (A)"), yes, INK);
            glossy(no, false);
            centered(installSure ? tr("Cancel (B)", "Annuler (B)") : tr("No (B)", "Non (B)"), no, INK);
        }
        update::poll();
        // la question attend que les autres fenetres et le clavier soient fermes
        if (autoMode == 2 && update::state != 1 && update::state != 4 && update::available.empty() &&
            SDL_GetTicks() - lastCheck >= 5 * 60 * 1000) {
            lastCheck = SDL_GetTicks();
            periodic = true;
            update::check(false);
        }
        askUpdate = !update::available.empty() && musicSetting >= 0 && installFile.empty() && !typing;
        if (askUpdate && autoMode == 2) {
            const long number = atol(update::available.c_str());
            if (number != autoDone && number != tried) {
                tried = number;
                answerUpdate(true);
                if (update::state == 4) {
                    autoDone = number;
                    saveSettings();
                }
            } else if (periodic) { // deja essayee : on ne redemande pas toutes les 5 minutes
                update::available.clear();
                askUpdate = false;
            }
        }
        if (askUpdate) {
            grad({0, 80, 1280, 640}, {20, 40, 70, 180}, {20, 40, 70, 180}, 0);
            grad({240, 190, 800, 330}, {245, 252, 255, 255}, {180, 220, 248, 255}, 28);
            centered(tr("A new version is available", "Une nouvelle version est disponible"), {240, 220, 800, 50}, INK);
            centered("Ver. " APP_VERSION "  ->  Ver. " + update::availableName, {240, 280, 800, 40}, BLUE);
            centered(tr("Update now?", "Mettre à jour maintenant ?"), {240, 330, 800, 40}, INK);
            glossy(yesButton, false);
            centered(tr("Yes (A)", "Oui (A)"), yesButton, INK);
            glossy(noButton, false);
            centered(tr("Later (B)", "Plus tard (B)"), noButton, INK);
        }
        if (speaker) {
            bool play = musicSetting == 1 && !siteHasSound;
            static std::vector<Uint8> softer; // le morceau attenue
            static int mixed = 3;             // volume du son en attente
            if (mixed != musicVolume) {
                mixed = musicVolume;
                SDL_ClearQueuedAudio(speaker);
                softer.assign(mixed < 3 ? songSize : 0, 0);
                if (mixed < 3) SDL_MixAudioFormat(softer.data(), song, spec.format, songSize, mixed == 1 ? SDL_MIX_MAXVOLUME / 6 : SDL_MIX_MAXVOLUME / 2);
            }
            if (play && SDL_GetQueuedAudioSize(speaker) < songSize / 2) SDL_QueueAudio(speaker, mixed < 3 ? softer.data() : song, songSize);
            SDL_PauseAudioDevice(speaker, play ? 0 : 1);
        }
        SDL_RenderPresent(ren);

        // on laisse d'abord le clavier se retirer de l'ecran : le chargement bloque l'affichage
        Uint32 closing = SDL_GetTicks() - keyboardClosed;
        bool keyboardGone = !keyboardClosed || closing > 1500 || (closing > 500 && !SDL_IsScreenKeyboardShown(win));
        if (keyboardGone && video::isFile(next)) {
            keyboardClosed = 0;
            playVideo(next);
            restoring = false;
            next.clear();
            remember = true;
            goingForward = false;
        }
        if (!next.empty() && keyboardGone) {
            keyboardClosed = 0;
            glossy({440, 320, 400, 80}, false);
            centered(tr("Loading...", "Chargement..."), {440, 320, 400, 80}, INK);
            SDL_RenderPresent(ren);
            if (remember && next != page.url) {
                history.push_back(page.url);
                if (!goingForward) ahead.clear();
            }
            goingForward = false;
            scrolls[page.url] = reading ? 0 : scrollY;
            page = navigate(next);
            if (!installFile.empty()) SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION);
            next.clear();
            remember = true;
            view.show(page);
            reading = false;
            videoUrl = page.url.compare(0, 4, "http") == 0 ? video::find(page.url, page.html) : "";
            scrollY = restoring && scrolls.count(page.url) ? std::min(scrolls[page.url], view.maxScroll()) : 0;
            restoring = false;
            cleared = false;
            fav = isFavorite(page.url);
            if (page.url.compare(0, 4, "http") == 0) {
                addHistory(page.url);
                rememberTitle(page.url, reader::title(page.html));
            }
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
