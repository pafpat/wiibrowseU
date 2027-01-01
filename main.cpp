#include <curl/curl.h>
#include <SDL.h>
#include <SDL_ttf.h>
#include <coreinit/memory.h>
#include <whb/sdcard.h>
#include "logo.h"
#include "reader.h"
#include "web.h"
#include "mse.h"
#include <coreinit/energysaver.h>
#include <sys/stat.h>
#include <ctime>
#include <malloc.h>
#include <sys/socket.h>
#include "netmem.h"
#include "downloads.h"
#include "github.h"
#include <functional>
#include <memory>
#include <set>
static dl::Queue downloadQueue; // file d'attente des telechargements (voir downloads.h)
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

#define APP_VERSION "1.0" // affichee ; a augmenter a chaque mise a jour
#define APP_BUILD 88          // compteur de version.txt : +1 a chaque mise a jour, meme apres la 1.0
static const char *HOME_URL = "accueil";
static size_t MAX_PAGE = 2 * 1024 * 1024; // 8 Mo avec YouTube a l'essai (son lecteur depasse 2 Mo)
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
    std::string u;
    while (f && fgets(buf, sizeof buf, f)) {
        u += buf;
        // ligne plus longue que le tampon : on attend la suite
        if (!u.empty() && u.back() != '\n' && !feof(f) && u.size() < 64 * 1024) continue;
        while (!u.empty() && (u.back() == '\n' || u.back() == '\r')) u.pop_back();
        if (!u.empty()) out.push_back(u);
        u.clear();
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

// Noms donnes aux favoris (favorites.txt reste une simple liste d'adresses, lisible par les anciennes versions)
static std::string favNamesFile() {
    const std::string f = favFile();
    return f.empty() ? f : f.substr(0, f.rfind('/')) + "/favnames.txt";
}
static std::map<std::string, std::string> favNames() {
    std::map<std::string, std::string> out;
    for (const std::string &line : readLines(favNamesFile())) {
        const size_t tab = line.find('\t');
        if (tab != std::string::npos) out[line.substr(0, tab)] = line.substr(tab + 1);
    }
    return out;
}
static bool favDirty = true; // la liste gardee en memoire pour l'affichage est a relire
static void nameFavorite(const std::string &url, const std::string &name) { // nom vide : on l'oublie
    std::map<std::string, std::string> names = favNames();
    std::string clean;
    for (char c : name)
        if (c != '<' && c != '>' && c != '\t' && c != '\n' && c != '\r' && c != '"') clean += c;
    if (clean.empty()) names.erase(url);
    else names[url] = clean;
    std::vector<std::string> lines;
    for (const auto &n : names) lines.push_back(n.first + "\t" + n.second);
    writeLines(favNamesFile(), lines);
    favDirty = true;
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
    else nameFavorite(url, "");
    favDirty = true;
    return writeLines(favFile(), kept);
}
static bool privateMode = false; // navigation privee : ni historique, ni titres, ni adresses dans le journal ; cookies a part, effaces


static void addHistory(const std::string &url) {
    if (privateMode) return;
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
    for (const auto &named : favNames()) out[named.first] = named.second; // le nom choisi passe avant le titre
    return out;
}
static void rememberTitle(const std::string &url, const std::string &title) {
    if (privateMode || title.empty() || url.size() > 1800) return;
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
static Page downloads(const std::string &message = "");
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
    if (privateMode && msg.find("://") != std::string::npos) return; // navigation privee : aucune adresse, d'ou qu'elle vienne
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
static std::string postTarget;  // ... et seulement a cette adresse
// Le formulaire en attente, s'il est bien destine a la page demandee ; sinon il est oublie
static std::string takePost(const std::string &target) {
    std::string out;
    if (target == postTarget) out.swap(pendingPost);
    pendingPost.clear();
    return out;
}
static std::string cookieFile();
static bool scriptFetch(const std::string &page, const std::string &url, std::string &out, web::Request *request = nullptr);
static std::string storageDir();
static bool pageDialog(const std::string &message, bool choice, const char *title = nullptr); // alert() et confirm() des sites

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
static std::string pathOf(const std::string &url) {
    const size_t a = url.find("://");
    const size_t slash = a == std::string::npos ? std::string::npos : url.find('/', a + 3);
    if (slash == std::string::npos) return "/";
    return url.substr(slash, url.find_first_of("?#", slash) - slash);
}
// Ce que document.cookie laisse voir : le bon site, le bon dossier, et les cookies "Secure" en https seulement
static std::string readCookies(const std::string &url) {
    std::string out, host = hostOf(url), path = pathOf(url);
    const bool https = url.compare(0, 6, "https:") == 0;
    FILE *f = fopen(cookieFile().c_str(), "r");
    char buf[8192];
    while (f && fgets(buf, sizeof buf, f)) {
        if (buf[0] == '#') continue; // commentaires et cookies HttpOnly, caches aux scripts
        std::vector<std::string> c = cookieFields(buf);
        if (c.size() != 7 || !web::pathMatch(c[2], path) || (c[3] == "TRUE" && !https)) continue;
        const bool here = c[1] == "TRUE" ? web::domainMatch(c[0], host) : c[0] == host;
        const long long expires = atoll(c[4].c_str());
        if (here && (expires == 0 || expires > (long long) time(nullptr)))
            out += (out.empty() ? "" : "; ") + c[5] + "=" + c[6];
    }
    if (f) fclose(f);
    return out;
}
static void writeCookie(const std::string &url, const std::string &text) {
    web::Cookie cookie;
    const std::string host = hostOf(url), file = cookieFile();
    if (file.empty() || !web::parseCookie(text, host, url.compare(0, 6, "https:") == 0, time(nullptr), cookie)) return;
    std::string kept;
    FILE *f = fopen(file.c_str(), "r");
    char buf[8192];
    bool protectedCookie = false;
    while (f && fgets(buf, sizeof buf, f)) {
        std::vector<std::string> c = cookieFields(buf);
        const bool httpOnly = c.size() == 7 && c[0].compare(0, 10, "#HttpOnly_") == 0;
        const std::string domain = httpOnly ? c[0].substr(10) : c.size() == 7 ? c[0] : "";
        const bool same = c.size() == 7 && domain == cookie.domain && c[2] == cookie.path && c[5] == cookie.name;
        if (same && httpOnly) protectedCookie = true; // un script ne remplace pas un cookie HttpOnly
        if (!same || httpOnly) kept += buf;
    }
    if (f) fclose(f);
    if (protectedCookie) return;
    if (cookie.expires > 0)
        kept += cookie.domain + (cookie.domain[0] == '.' ? "\tTRUE\t" : "\tFALSE\t") + cookie.path +
                (cookie.secure ? "\tTRUE\t" : "\tFALSE\t") + std::to_string(cookie.expires) + "\t" + cookie.name + "\t" + cookie.value + "\n";
    std::lock_guard<std::mutex> held(web::cookieLock); // le fil de chargement lit ce fichier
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
    return dir + (privateMode ? "/private.txt" : "/cookies.txt");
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
// Fichier propose par un site : on demande avant de le mettre dans la file
static std::string offerUrl, offerName, offerJar;
static long long offerSize = 0;
static bool offerSecret = false;
static std::string audioWanted; // son a lire dans le navigateur (adresse ou fichier de la carte SD)
static bool installSure = false; // deuxieme fenetre (plugins et modules)
static std::vector<gh::Entry> installZip; // fichiers a sortir d'un zip ; vide : installFile est le fichier lui-meme
static int installReplaced = 0;           // combien existent deja sur la carte
static bool installBusy = false;          // le zip se deballe apres avoir affiche "Installation..."
static bool githubOn = true;              // onglet Testeur : installer depuis GitHub
static bool useGithub() { return githubOn && strchr(APP_VERSION, '-') != nullptr; } // a l'essai : versions test seulement

static bool endsWith(const std::string &url, const char *ext) {
    std::string path = url.substr(0, url.find_first_of("?#")), end = ext;
    // "https://badapple.mov" : ce ".mov" est le nom du site, pas une extension de fichier
    const size_t host = path.find("://");
    if (host != std::string::npos && path.find('/', host + 3) == std::string::npos) return false;
    for (char &c : path) c = tolower((unsigned char) c);
    return path.size() > end.size() && path.compare(path.size() - end.size(), end.size(), end) == 0;
}
// plugins (.wps) et modules (.wms) d'Aroma : ils tournent avec le systeme, double confirmation
static bool isPlugin(const std::string &name) { return endsWith(name, ".wps"); }
static bool isModule(const std::string &name) { return endsWith(name, ".wms"); }
// "99_autoboot.rpx" : un module de demarrage d'Aroma (nom numerote), pas une application
static bool isSetup(const std::string &name) {
    return endsWith(name, ".rpx") && name.size() > 7 && isdigit((unsigned char) name[0]) && isdigit((unsigned char) name[1]) && name[2] == '_';
}
static bool isApp(const std::string &url) {
    return endsWith(url, ".wuhb") || endsWith(url, ".rpx") || isPlugin(url) || isModule(url);
}
static const char *installFolder(const std::string &name) {
    return isPlugin(name) ? "wiiu/environments/aroma/plugins" :
           isModule(name) ? "wiiu/environments/aroma/modules" : isSetup(name) ? "wiiu/environments/aroma/modules/setup" : "wiiu/apps";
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
static int netBig = -1; // la memoire reseau en plus est-elle acceptee ? (note dans le journal)
static bool netOn = true; // onglet Testeur : memoire reseau en plus
static bool requireSignature = true; // refuser une mise a jour non signee (versions test)
static bool pointerOn = true;    // stick droit : pointeur a l'ecran, A pour cliquer
static bool restoreTabs = true;  // retrouver ses onglets au lancement
static int tuneSocket(void *, curl_socket_t s, curlsocktype) {
    const int on = 1, size = 256 * 1024;
    setsockopt(s, SOL_SOCKET, SO_WINSCALE, &on, sizeof on);
    setsockopt(s, SOL_SOCKET, SO_TCPSACK, &on, sizeof on);
    const bool big = netOn && setsockopt(s, SOL_SOCKET, SO_RUSRBUF, &on, sizeof on) == 0; // memoire de netmem.h
    netBig = big;
    setsockopt(s, SOL_SOCKET, SO_RCVBUF, &size, sizeof size);
    return CURL_SOCKOPT_OK; // un reglage refuse n'empeche pas de telecharger
}
static void fastNetwork(CURL *c) {
    proxy::apply(c); // toute connexion passe par le proxy choisi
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
    if (netBig >= 0) logLine(netBig ? "network memory : used" : "network memory : refused");
    curl_off_t bytes = 0, speed = 0;
    curl_easy_getinfo(c, CURLINFO_SIZE_DOWNLOAD_T, &bytes);
    curl_easy_getinfo(c, CURLINFO_SPEED_DOWNLOAD_T, &speed);
    logLine(std::string(what) + " : " + std::to_string((long long) bytes / 1024) + " KB, " +
            std::to_string((long long) speed / 1024) + " KB/s");
}

// Reception d'une reponse : en memoire, ou dans wiiu/wwwiiu/download si ce n'est pas une page
struct Sink {
    CURL *curl = nullptr;
    bool visit = false, decided = false, saving = false, failed = false, cancelled = false;
    bool queueable = false, queued = false; // telechargement confie a la file d'attente
    std::string body, disposition, name, file, original;
    FILE *f = nullptr;
    char *buffer = nullptr;
    std::atomic<bool> *stop = nullptr; // chargement en arriere-plan : annulation...
    std::atomic<float> *part = nullptr; // ...et avancement, lus par le fil principal
    long long length = -1; // taille annoncee d'un fichier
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
    curl_off_t length = -1;
    curl_easy_getinfo(s->curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
    s->length = length;
    std::string name;
    // (un formulaire envoye ne peut pas etre redemande : il est recu tout de suite, comme avant)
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
    if (s->queueable) {
        s->queued = true;
        s->original = name;
        return;
    }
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
    if (s->queued) return 0; // on arrete ici : la file d'attente redemandera le fichier
    if (!s->f || fwrite(data, 1, size * n, s->f) != size * n) { s->failed = true; return 0; }
    return size * n;
}

static int onProgress(void *user, curl_off_t total, curl_off_t done, curl_off_t, curl_off_t) {
    Sink *s = static_cast<Sink *>(user);
    if (s->stop) { // dans le fil de chargement : rien a l'ecran d'ici
        if (s->part && total > 0) *s->part = 0.6f * done / total;
        if (*s->stop) s->cancelled = true;
    } else if (progressHook && progressHook((double) done, (double) total, s->saving)) s->cancelled = true;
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
        {"(-)", "Play the video of the page", "Lire la vidéo de la page"},
        {"L / R", "Zoom out / in (remembered)", "Zoom arrière / avant (mémorisé)"},
        // {"Y", "Two-screen mode: site on the TV, remote on the GamePad", "Mode asymétrique : site sur la télé, télécommande sur le GamePad"}, // mode mis de cote
        {"ZL + ZR", "Screenshot to the SD card", "Capture d'écran sur la carte SD"},
        {"ZL / ZR", "Previous / next tab (ZR held + touch a link: new tab)", "Onglet précédent / suivant (ZR maintenu + lien : nouvel onglet)"},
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

// Une page demandee. Le reseau (transfer) peut se faire dans le fil de chargement ; la suite (finish), toujours
// dans le fil principal.
struct Fetch {
    std::string target, url, post, jar; // target : ce qui a ete demande ; url : l'adresse reellement demandee
    std::string referer;
    bool visit = false;
    Sink sink;
    CURLcode code = CURLE_OK;
    std::string effective, mime;
    std::vector<std::string> cookies;
    long long bytes = 0, speed = 0;
    // chargement en arriere-plan
    bool background = false;
    std::atomic<bool> cancel{false}, done{false};
    std::atomic<float> progress{0};
    std::set<std::string> known; // ressources deja en memoire au depart
    std::map<std::string, std::string> resources;
    // ce qu'il faudra faire a l'arrivee
    int tab = 0;
    bool keep = true, forward = false, restoring = false, wasBack = false, wasForward = false;
};

// La partie reseau : n'utilise que ce que contient "f", pour pouvoir tourner dans un autre fil
static void transfer(CURL *curl, Fetch &f) {
    Sink &sink = f.sink;
    std::string &body = sink.body;
    sink.visit = f.visit;
    sink.queueable = f.post.empty();
    if (f.background) {
        sink.stop = &f.cancel;
        sink.part = &f.progress;
    }
    curl_easy_reset(curl);
    if (!f.post.empty()) curl_easy_setopt(curl, CURLOPT_COPYPOSTFIELDS, f.post.c_str());
    curl_easy_setopt(curl, CURLOPT_URL, f.url.c_str());
    curl_easy_setopt(curl, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    if (!f.referer.empty()) curl_easy_setopt(curl, CURLOPT_REFERER, f.referer.c_str());
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    { // cookies : lus avant la requete, enregistres a la fin par le fil principal
        std::lock_guard<std::mutex> held(web::cookieLock);
        curl_easy_setopt(curl, CURLOPT_COOKIEFILE, f.jar.c_str());
        curl_easy_setopt(curl, CURLOPT_COOKIELIST, "RELOAD");
    }
    sink.curl = curl;
    fastNetwork(curl);
    if (f.visit) { // un gros fichier peut prendre longtemps : on coupe seulement si plus rien n'arrive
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
    f.code = curl_easy_perform(curl);
    if (sink.saving) {
        curl_off_t bytes = 0, speed = 0;
        curl_easy_getinfo(curl, CURLINFO_SIZE_DOWNLOAD_T, &bytes);
        curl_easy_getinfo(curl, CURLINFO_SPEED_DOWNLOAD_T, &speed);
        f.bytes = bytes;
        f.speed = speed;
    }
    char *effective = nullptr, *type = nullptr;
    f.effective = curl_easy_getinfo(curl, CURLINFO_EFFECTIVE_URL, &effective) == CURLE_OK && effective ? effective : f.url;
    curl_easy_getinfo(curl, CURLINFO_CONTENT_TYPE, &type);
    f.mime = type ? type : "";
    for (char &c : f.mime) c = tolower((unsigned char) c);
    if (f.mime.find("text/html") != std::string::npos && f.mime.find("8859-1") != std::string::npos) {
        std::string converted;
        for (unsigned char c : body) converted += utf8(c);
        body.swap(converted);
    }
    if (f.visit) f.cookies = web::cookieLines(curl);
    curl_easy_setopt(curl, CURLOPT_COOKIELIST, "ALL"); // puis oublies : le fichier reste la reference
    curl_easy_reset(curl);
}

// Ce qu'on affiche une fois la reponse arrivee (fil principal). Un fichier confie a la file d'attente
// (sink.queued) n'est pas traite ici : l'appelant demande d'abord quoi en faire.
static Page finish(Fetch &f) {
    Sink &sink = f.sink;
    std::string &body = sink.body;
    const std::string &url = f.url;
    const CURLcode res = f.code;
    Page page;
    page.url = f.effective.empty() ? url : f.effective;
    if (f.visit) web::writeCookies(f.cookies, f.jar); // cookies ecrits sur la carte, pas a chaque image (voir web.h)
    if (sink.queued) return page;
    if (sink.saving) { // fichier recu avec la page (reponse a un formulaire) : garde seulement s'il est complet
        bool ok = sink.f && fclose(sink.f) == 0 && res == CURLE_OK && !sink.failed;
        free(sink.buffer);
        if (ok) ok = rename((sink.file + ".part").c_str(), sink.file.c_str()) == 0;
        if (!ok && !sink.file.empty()) remove((sink.file + ".part").c_str());
        logLine("download speed : " + std::to_string(f.bytes / 1024) + " KB, " + std::to_string(f.speed / 1024) + " KB/s");
        if (!privateMode) logLine("download " + sink.name + (ok ? " ok" : " failed"));
        if (ok && isApp(sink.original)) {
            installFile = sink.file;
            installName = sink.original;
        }
        return downloads(ok ? tr("Downloaded: ", "Téléchargé : ") + sink.name
                            : sink.cancelled ? std::string(tr("Download cancelled", "Téléchargement annulé"))
                                             : std::string(tr("Download failed", "Échec du téléchargement")));
    }
    if (res != CURLE_OK && !privateMode) logLine("error " + url.substr(0, url.find('?')) + " : " + curl_easy_strerror(res));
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
    if (f.visit && useGithub()) {
        const std::string asked = direct(f.target);
        const gh::Route r = gh::route(asked);
        if (url.compare(0, 29, "https://api.github.com/repos/") == 0 && r.kind > gh::REPO) { // la reponse de l'API, en page
            page.url = asked;
            page.html = gh::page(r, body, french);
            return page;
        }
        const gh::Route shown = gh::route(page.url);
        if (shown.kind == gh::REPO && f.mime.find("html") != std::string::npos) gh::banner(shown, body, french);
    }
    page.html = body;
    return page;
}

static Page load(const std::string &target, bool visit) {
    if (target.find("wbu.local") != std::string::npos) return Page{target, ""};
    if (target == "accueil") return homePage();
    if (target == "aide") return helpPage();
    if (target == "favoris") { favDirty = true; return Page{"favoris", ""}; } // page a boutons : gerer les favoris
    if (target == "proxy") return Page{"proxy", ""};
    if (target == "historique") {
        std::vector<std::string> h = readLines(histFile());
        return listPage("historique", tr("History", "Historique"), std::vector<std::string>(h.rbegin(), h.rend()));
    }
    Fetch f;
    f.target = target;
    f.url = direct(target);
    if (visit && useGithub()) f.url = gh::direct(f.url);
    if (blocked(f.url)) return Page{f.url, ""};
    f.visit = visit;
    if (visit) f.post.swap(pendingPost); // la page demandee seulement : une image chargee entre-temps ne doit pas le prendre
    f.jar = cookieFile();
    static CURL *shared = nullptr; // reutilise les connexions deja ouvertes (pas de nouvelle negociation TLS)
    if (!shared) shared = curl_easy_init();
    if (!shared) return Page{f.url, "<p class=err>Erreur : initialisation de curl</p>"};
    transfer(shared, f);
    return finish(f);
}

// Images, styles et scripts deja recus, pour ne pas les redemander a chaque page
static std::map<std::string, std::string> cache;
static size_t cacheSize = 0;
static const size_t MAX_CACHE = 24 * 1024 * 1024;

static void clearCache() {
    cache.clear();
    cacheSize = 0;
}
static void remember(const std::string &url, const std::string &body) {
    if (cache.count(url)) return;
    if (cacheSize + body.size() > MAX_CACHE) clearCache();
    cache[url] = body; // vide : la ressource n'existe pas, inutile de la redemander
    cacheSize += body.size();
}
static std::string resource(const std::string &url) {
    auto found = cache.find(url);
    if (found != cache.end()) return found->second;
    std::string body = load(url).html;
    if (body.compare(0, 13, "<p class=err>") != 0) remember(url, body);
    return body;
}

// Adresses des images, feuilles de style et scripts d'une page, sauf celles qu'on a deja
static std::vector<std::string> resourcesOf(const std::string &base, const std::string &html,
                                            const std::function<bool(const std::string &)> &have) {
    std::vector<std::string> urls;
    std::string low = html;
    for (char &c : low) c = tolower((unsigned char) c);
    for (size_t i = low.find('<'); i != std::string::npos && urls.size() < 160; i = low.find('<', i + 1)) {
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
        if (url.empty() || url.find("wbu.local") != std::string::npos || blocked(url) || have(url)) continue;
        if (std::find(urls.begin(), urls.end(), url) == urls.end()) urls.push_back(url);
    }
    return urls;
}

// Telecharge des ressources en parallele. "out" recoit celles qui sont finies (vide : echec).
static void fetchAll(CURLM *multi, const std::vector<std::string> &urls, const std::string &jar,
                     std::map<std::string, std::string> &out, const std::atomic<bool> *stop, std::atomic<float> *part) {
    if (urls.empty()) return;
    std::vector<std::string> bodies(urls.size());
    std::vector<CURL *> jobs;
    for (size_t i = 0; i < urls.size(); i++) {
        CURL *c = curl_easy_init();
        if (!c) break;
        proxy::apply(c);
        curl_easy_setopt(c, CURLOPT_URL, urls[i].c_str());
        curl_easy_setopt(c, CURLOPT_CAINFO, "/vol/content/cacert.pem");
        curl_easy_setopt(c, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        {
            std::lock_guard<std::mutex> held(web::cookieLock);
            curl_easy_setopt(c, CURLOPT_COOKIEFILE, jar.c_str());
            curl_easy_setopt(c, CURLOPT_COOKIELIST, "RELOAD");
        }
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 12L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &bodies[i]);
        curl_easy_setopt(c, CURLOPT_PRIVATE, (char *) (uintptr_t) i);
        curl_multi_add_handle(multi, c);
        jobs.push_back(c);
    }
    int active = 1;
    const Uint32 end = SDL_GetTicks() + 12000;
    while (active && SDL_GetTicks() < end) {
        if (curl_multi_perform(multi, &active) != CURLM_OK) break;
        if (active) curl_multi_wait(multi, nullptr, 0, 50, nullptr);
        if (part && !jobs.empty()) *part = 0.6f + 0.4f * (jobs.size() - active) / jobs.size();
        if (stop) {
            if (*stop) break;
        } else if (progressHook && progressHook(0, 0, false)) break;
    }
    int left = 0;
    while (CURLMsg *m = curl_multi_info_read(multi, &left)) {
        if (m->msg != CURLMSG_DONE) continue;
        char *index = nullptr;
        long code = 0;
        curl_easy_getinfo(m->easy_handle, CURLINFO_PRIVATE, &index);
        curl_easy_getinfo(m->easy_handle, CURLINFO_RESPONSE_CODE, &code);
        const size_t i = (size_t) (uintptr_t) index;
        if (i < urls.size()) out[urls[i]] = m->data.result == CURLE_OK && code == 200 ? bodies[i] : std::string();
    }
    for (CURL *c : jobs) {
        curl_multi_remove_handle(multi, c);
        curl_easy_cleanup(c);
    }
}

// Telecharge les ressources d'une page avant la mise en forme
static void prefetch(const std::string &base, const std::string &html) {
    static CURLM *multi = nullptr; // garde les connexions ouvertes d'une page a l'autre
    if (!multi) {
        multi = curl_multi_init();
        if (!multi) return;
        curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 6L);
    }
    std::map<std::string, std::string> got;
    fetchAll(multi, resourcesOf(base, html, [](const std::string &u) { return cache.count(u) > 0; }), cookieFile(), got, nullptr, nullptr);
    for (const auto &r : got) remember(r.first, r.second);
}

// Le fil de chargement : une page a la fois ; une nouvelle demande remplace celle qui attendait
static std::mutex loadLock;
static std::shared_ptr<Fetch> loadSlot;
static std::atomic<bool> loadQuit{false};
static int loadWorker(void *) {
    CURL *easy = curl_easy_init(); // gardes d'une page a l'autre : les connexions restent ouvertes
    CURLM *multi = curl_multi_init();
    if (multi) curl_multi_setopt(multi, CURLMOPT_MAX_TOTAL_CONNECTIONS, 6L);
    while (!loadQuit) {
        std::shared_ptr<Fetch> f;
        {
            std::lock_guard<std::mutex> held(loadLock);
            f.swap(loadSlot);
        }
        if (!f) { SDL_Delay(10); continue; }
        if (!easy || !multi) f->code = CURLE_FAILED_INIT;
        else if (!f->cancel) {
            transfer(easy, *f);
            if (!f->cancel && !f->sink.saving && f->code == CURLE_OK && f->mime.find("html") != std::string::npos)
                fetchAll(multi, resourcesOf(f->effective, f->sink.body, [&](const std::string &u) { return f->known.count(u) > 0; }),
                         f->jar, f->resources, &f->cancel, &f->progress);
        }
        f->done = true;
    }
    if (multi) curl_multi_cleanup(multi);
    if (easy) curl_easy_cleanup(easy);
    return 0;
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

// Page a boutons (voir widgets) ; "message" s'affiche en bas de l'ecran a son ouverture
static std::string downloadNotice;
static bool filesDirty = true; // la liste des fichiers gardee en memoire est a relire
static Page downloads(const std::string &message) {
    downloadNotice = message;
    filesDirty = true;
    return Page{"downloads", ""};
}
// Fichiers termines, les plus recents d'abord
static const std::vector<std::string> &downloadedFiles() {
    static std::vector<std::string> files;
    if (!filesDirty) return files;
    filesDirty = false;
    files.clear();
    const std::string dir = downloadDir();
    std::vector<std::pair<time_t, std::string>> found;
    if (DIR *folder = dir.empty() ? nullptr : opendir(dir.c_str())) {
        while (dirent *e = readdir(folder)) {
            const std::string n = e->d_name;
            if (n.empty() || n[0] == '.' || endsWith("x/" + n, ".part") || n.find('<') != std::string::npos) continue;
            struct stat st;
            if (stat((dir + "/" + n).c_str(), &st) == 0 && !S_ISDIR(st.st_mode)) found.push_back({st.st_mtime, n});
        }
        closedir(folder);
    }
    std::sort(found.rbegin(), found.rend());
    for (size_t i = 0; i < found.size() && i < 200; i++) files.push_back(found[i].second);
    return files;
}
// Les favoris affiches par la page de gestion : relus seulement apres un changement
struct Favorite { std::string url, name; };
static const std::vector<Favorite> &favoriteList() {
    static std::vector<Favorite> list;
    if (!favDirty) return list;
    favDirty = false;
    list.clear();
    const std::map<std::string, std::string> names = titles();
    for (const std::string &url : readLines(favFile())) {
        const auto found = names.find(url);
        const size_t at = url.find("://");
        list.push_back({url, found != names.end() && !found->second.empty() ? found->second
                                 : at == std::string::npos ? url : url.substr(at + 3)});
    }
    return list;
}
// Monter ou descendre un favori, le supprimer (step 0), ou les ranger par nom (index -1)
static void arrangeFavorites(int index, int step) {
    std::vector<std::string> urls = readLines(favFile());
    if (index < 0) {
        std::map<std::string, std::string> names;
        for (const Favorite &f : favoriteList()) {
            std::string key = f.name;
            for (char &c : key) c = tolower((unsigned char) c);
            names[f.url] = key;
        }
        std::stable_sort(urls.begin(), urls.end(), [&](const std::string &a, const std::string &b) { return names[a] < names[b]; });
    } else if (index >= (int) urls.size()) return;
    else if (!step) {
        nameFavorite(urls[index], "");
        urls.erase(urls.begin() + index);
    } else if (index + step >= 0 && index + step < (int) urls.size()) std::swap(urls[index], urls[index + step]);
    writeLines(favFile(), urls);
    favDirty = true;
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
static bool autoPlay = false;   // lancer la video d'une page sans appuyer sur un bouton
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
        if (l == "autoplay=on") autoPlay = true;
        if (l == "netmemory=off") netOn = false;
        if (l == "github=off") githubOn = false;
        if (l == "signed=off") requireSignature = false;
        if (l == "pointer=off") pointerOn = false;
        if (l == "tabs=forget") restoreTabs = false;
        if (l.compare(0, 6, "proxy=") == 0) proxy::address = proxy::normalize(l.substr(6));
        if (l == "proxyon=on" && strchr(APP_VERSION, '-')) proxy::enabled = true; // a l'essai : versions test seulement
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
static std::string confirmAction; // suppression a confirmer par un second appui
static int musicSetting = -1; // -1 : pas encore demande, 0 : non, 1 : oui
// l.onglet Testeur n.existe que sur les versions test (un tiret dans le nom)
static const bool tester = strchr(APP_VERSION, '-') != nullptr;
// l'identifiant de la video d'une adresse YouTube, sinon ""
static std::string youtubeId(const std::string &url) {
    const std::string host = hostOf(url);
    size_t at = std::string::npos;
    if (host == "youtu.be") at = url.find("youtu.be/") + 9;
    else if (host == "www.youtube.com" || host == "youtube.com" || host == "m.youtube.com") {
        for (const char *key : {"/watch?v=", "&v=", "/shorts/", "/embed/"}) {
            const size_t found = url.find(key);
            if (found != std::string::npos) { at = found + strlen(key); break; }
        }
    }
    if (at == std::string::npos || at >= url.size()) return "";
    const std::string id = url.substr(at, url.find_first_of("?&#/", at) - at);
    for (char c : id)
        if (!isalnum((unsigned char) c) && c != '-' && c != '_') return "";
    return id.size() == 11 ? id : "";
}
static std::string reportStatus;

static void saveSettings() {
    writeLines(settingsFile(), {useGoogle ? "search=google" : "search=duckduckgo", french ? "lang=fr" : "lang=en",
                               musicSetting == 1 ? "music=on" : musicSetting == 0 ? "music=off" : "music=ask",
                               darkUi ? "apptheme=dark" : "apptheme=light",
                               pageTheme == 1 ? "pagetheme=dark" : pageTheme == 2 ? "pagetheme=light" : "pagetheme=site",
                               autoMode == 2 ? "autoupdate=always" : autoMode == 1 ? "autoupdate=on" : "autoupdate=off",
                               "autodone=" + std::to_string(autoDone), "zoom=" + std::to_string((int) (savedZoom * 100)),
                               "volume=" + std::to_string(musicVolume), autoPlay ? "autoplay=on" : "autoplay=off", netOn ? "netmemory=on" : "netmemory=off", requireSignature ? "signed=on" : "signed=off", pointerOn ? "pointer=on" : "pointer=off", restoreTabs ? "tabs=restore" : "tabs=forget",
                               githubOn ? "github=on" : "github=off", "proxy=" + proxy::address, proxy::enabled ? "proxyon=on" : "proxyon=off"});
}

// Elements des ecrans a boutons (reglages, add-ons, favoris, telechargements).
// kind : 0 texte, 1 bouton, 2 bouton choisi, 3 installer, 4 barre d'avancement (label : de 0 a 1)
struct Widget { SDL_Rect r; std::string label, action; int kind; };
static bool widgetPage(const std::string &url) { return url == "parametres" || url == "workshop" || url == "favoris" || url == "downloads" || url == "proxy"; }
static std::string proxyStatus; // resultat du dernier essai du proxy
static std::string megabytes(long long bytes) {
    char out[24];
    snprintf(out, sizeof out, "%.1f", bytes / 1048576.0);
    return out;
}

static std::vector<Widget> widgets(const std::string &url, int x, int w, int scroll) {
    std::vector<Widget> out;
    int left = x + 40, width = w - 80;
    auto add = [&](int dx, int y, int ww, int h, const std::string &label, const std::string &action, int kind) {
        out.push_back({{left + dx, 80 + y - scroll, ww, h}, label, action, kind});
    };
    if (url == "parametres") {
        add(0, 24, width, 40, tr("Settings", "Paramètres"), "", 0);
        const char *tabs[] = {tr("General", "Général"), tr("Language", "Langue"), tr("Data", "Données"), tr("Theme", "Thème"), tr("Update", "Mise à jour")};
        const int count = tester ? 6 : 5;
        if (tester) add(5 * (width / 6), 80, width / 6 - 12, 70, tr("Tester", "Testeur"), "tab5", settingsTab == 5 ? 2 : 1);
        for (int i = 0; i < 5; i++)
            add(i * (width / count), 80, width / count - 12, 70, tabs[i], "tab" + std::to_string(i), i == settingsTab ? 2 : 1);
        if (settingsTab == 0) {
            add(0, 190, width, 40, tr("Search engine", "Moteur de recherche"), "", 0);
            add(0, 240, width / 2 - 12, 70, "Google", "google", useGoogle ? 2 : 1);
            add(width / 2, 240, width / 2 - 12, 70, "DuckDuckGo", "ddg", useGoogle ? 1 : 2);
            add(0, 350, width, 40, tr("Background music", "Musique de fond"), "", 0);
            const char *levels[] = {tr("Off", "Non"), tr("Low", "Faible"), tr("Medium", "Moyen"), tr("High", "Fort")};
            for (int i = 0; i < 4; i++)
                add(i * (width / 4), 400, width / 4 - 12, 70, levels[i], i ? "vol" + std::to_string(i) : std::string("music0"),
                    i == (musicSetting == 1 ? musicVolume : 0) ? 2 : 1);
            add(0, 490, width, 70, std::string(tr("Play videos automatically: ", "Lecture automatique des vidéos : ")) +
                (autoPlay ? tr("Yes", "Oui") : tr("No", "Non")), "autoplay", autoPlay ? 2 : 1);
            add(0, 575, width, 40, "wwwiiu Ver. " APP_VERSION, "", 0);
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
        } else if (settingsTab == 5 && tester) {
            add(0, 190, width, 40, tr("Features being tried out", "Fonctions à l'essai"), "", 0);
            const int half = width / 2 - 12;
            add(0, 240, half, 70, std::string(tr("Network memory: ", "Mémoire réseau : ")) + (netOn ? tr("Yes", "Oui") : tr("No", "Non")), "netmem", netOn ? 2 : 1);
            add(width / 2, 240, half, 70, std::string(tr("Stick pointer: ", "Pointeur au stick : ")) + (pointerOn ? tr("Yes", "Oui") : tr("No", "Non")), "pointer", pointerOn ? 2 : 1);
            add(0, 320, half, 55, std::string(tr("Signed updates only: ", "MàJ signées : ")) + (requireSignature ? tr("Yes", "Oui") : tr("No", "Non")), "signed", requireSignature ? 2 : 1);
            add(width / 2, 320, half, 55, std::string(tr("Reopen tabs: ", "Rouvrir les onglets : ")) + (restoreTabs ? tr("Yes", "Oui") : tr("No", "Non")), "restore", restoreTabs ? 2 : 1);
            add(0, 385, half, 55, tr("Send my test data", "Envoyer mes données de test"), "report", 1);
            add(width / 2, 385, half, 55, std::string(tr("Proxy: ", "Proxy : ")) + (proxy::enabled && !proxy::address.empty() ? tr("On", "Activé") : tr("Off", "Désactivé")), "proxy", proxy::enabled && !proxy::address.empty() ? 2 : 1);
            add(0, 445, width, 40, reportStatus, "", 0);
            add(0, 500, width, 40, tr("Sent: log (site names only), version, settings.", "Envoyé : journal (noms des sites seulement), version, réglages."), "", 0);
            add(0, 545, width, 40, tr("Never: cookies, history, favorites.", "Jamais : cookies, historique, favoris."), "", 0);
            add(0, 595, half, 55, std::string(tr("YouTube (very experimental): ", "YouTube (très expérimental) : ")) + (mse::trial ? tr("On", "Activé") : tr("Off", "Désactivé")), "youtube", mse::trial ? 2 : 1);
            add(width / 2, 595, half, 55, std::string(tr("GitHub install: ", "Installer de GitHub : ")) + (githubOn ? tr("Yes", "Oui") : tr("No", "Non")), "github", githubOn ? 2 : 1);
        } else {
            add(0, 200, width, 70, tr("Clear history", "Effacer l'historique"), "history", 1);
            add(0, 290, width, 70, tr("Clear cookies", "Effacer les cookies"), "cookies", 1);
            add(0, 380, width, 70, tr("Clear logs", "Effacer les journaux"), "logs", 1);
        }
    } else if (url == "proxy") {
        add(0, 24, width, 40, tr("Proxy server", "Serveur proxy"), "", 0);
        add(0, 72, width, 40, tr("Pages, videos and downloads of wwwiiu go through it (not the console, not updates).", "Les pages, vidéos et téléchargements de wwwiiu passent par lui (pas la console, ni les mises à jour)."), "", 0);
        add(0, 116, width, 40, tr("Being tried out, no guarantee: this does NOT make you protected or anonymous.", "À l'essai, sans garantie : cela ne te rend PAS protégé ni anonyme."), "", 0);
        add(0, 152, width, 40, tr("The proxy sees which sites you visit, and everything sent over http.", "Le proxy voit les sites que tu visites, et tout ce qui passe en http."), "", 0);
        add(0, 210, width, 70, proxy::address.empty() ? std::string(tr("Type the address (socks5://, http:// or https://)", "Saisir l'adresse (socks5://, http:// ou https://)")) : proxy::shown(proxy::address), "proxyaddress", 1);
        add(0, 295, width / 2 - 12, 70, std::string(tr("Proxy: ", "Proxy : ")) + (proxy::enabled ? tr("On", "Activé") : tr("Off", "Désactivé")), "proxyon", proxy::enabled ? 2 : 1);
        add(width / 2, 295, width / 2 - 12, 70, tr("Test: which country?", "Tester : quel pays ?"), "proxytest", 1);
        add(0, 385, width, 40, proxyStatus, "", 0);
        add(0, 460, width / 2 - 12, 60, tr("Back to settings", "Retour aux paramètres"), "parametres", 1);
    } else if (url == "favoris") {
        const std::vector<Favorite> &list = favoriteList();
        add(0, 30, width - 260, 40, tr("Favorites", "Favoris"), "", 0);
        if (list.empty()) add(0, 100, width, 40, tr("Touch the star to add the current page.", "Touche l'étoile pour ajouter la page affichée."), "", 0);
        else add(width - 240, 16, 240, 56, tr("Sort by name", "Trier par nom"), "favsort", 1);
        const int room = width - 4 * 84;
        for (size_t i = 0; i < list.size(); i++) {
            const int y = 90 + (int) i * 72;
            const std::string n = std::to_string(i);
            add(0, y, room, 62, list[i].name, "favgo:" + n, 1);
            add(room + 8, y, 76, 62, "▲", "favup:" + n, 1);
            add(room + 92, y, 76, 62, "▼", "favdown:" + n, 1);
            add(room + 176, y, 76, 62, "Aa", "favname:" + n, 1);
            const bool sure = confirmAction == "favdel:" + n;
            add(room + 260, y, 76, 62, sure ? tr("Sure?", "Sûr ?") : "X", "favdel:" + n, sure ? 2 : 1);
        }
    } else if (url == "downloads") {
        add(0, 24, width, 40, tr("Downloads", "Téléchargements"), "", 0);
        add(0, 64, width, 40, "wiiu/wwwiiu/download", "", 0);
        int y = 120;
        for (const dl::Job &j : downloadQueue.snapshot()) {
            const std::string id = std::to_string(j.id);
            const double part = j.total > 0 ? std::min(1.0, (double) j.done / j.total) : 0;
            const std::string size = megabytes(j.done) + (j.total > 0 ? " / " + megabytes(j.total) : "") + tr(" MB", " Mo") +
                                     (j.total > 0 ? "  (" + std::to_string((int) (part * 100)) + " %)" : "");
            const std::string status = j.state == dl::ACTIVE ? size
                : j.state == dl::WAITING ? std::string(tr("Waiting  ", "En attente  ")) + size
                : j.state == dl::PAUSED ? std::string(tr("Paused  ", "En pause  ")) + size
                : std::string(tr("Failed: ", "Échec : ")) + (j.error == "write" ? std::string(tr("cannot write to the SD card", "écriture impossible sur la carte SD"))
                      : j.error == "page" ? std::string(tr("the link no longer gives the file", "le lien ne donne plus le fichier")) : j.error);
            const bool stopped = j.state == dl::PAUSED || j.state == dl::FAILED;
            add(0, y, width - 370, 36, j.name.substr(0, 60), "", 0);
            add(0, y + 34, width - 370, 36, status.substr(0, 60), "", 0);
            add(0, y + 76, width - 370, 12, std::to_string(part), "", 4);
            add(width - 350, y + 12, 180, 66, stopped ? tr("Resume", "Reprendre") : "Pause", (stopped ? "dlresume:" : "dlpause:") + id, stopped ? 2 : 1);
            const bool sure = confirmAction == "dlcancel:" + id;
            add(width - 160, y + 12, 160, 66, sure ? tr("Sure?", "Sûr ?") : tr("Cancel", "Annuler"), "dlcancel:" + id, sure ? 2 : 1);
            y += 108;
        }
        const std::vector<std::string> &files = downloadedFiles();
        if (files.empty() && y == 120) add(0, y, width, 40, tr("Nothing yet.", "Rien pour l'instant."), "", 0);
        if (!files.empty()) {
            add(0, y + 8, width, 40, tr("Finished files (touch to open or install)", "Fichiers terminés (touche pour ouvrir ou installer)"), "", 0);
            y += 56;
        }
        for (size_t i = 0; i < files.size(); i++, y += 68) {
            const std::string n = std::to_string(i);
            add(0, y, width - 110, 60, files[i], "dlopen:" + n, 1);
            const bool sure = confirmAction == "dldel:" + n;
            add(width - 100, y, 100, 60, sure ? tr("Sure?", "Sûr ?") : "X", "dldel:" + n, sure ? 2 : 1);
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
        "<li>qrcodegen : Project Nayuki</li><li>nanosvg (SDL_image) : Mikko Mononen</li>"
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
    if (target == "favoris") return load(target);
    if (target.compare(0, 5, "lire:") == 0) return openSaved(target.substr(5));
    if (target == "parametres") return Page{"parametres", ""};
    if (target == "workshop") return workshop("");
    if (target.compare(0, 18, "https://wbu.local/") == 0) return workshop(target.substr(18));
    if (!privateMode) logLine("page " + target.substr(0, target.find('?')));
    return load(target, true);
}

struct Button { SDL_Rect r; std::string label; };
static SDL_Renderer *ren;
static TTF_Font *font;
// Requete d'un script : voir web.h pour la regle (cookies et lecture reserves au site de la page)
static bool scriptFetch(const std::string &page, const std::string &url, std::string &out, web::Request *request) {
    if (blocked(url)) return false;
    return web::fetch(page, url, cookieFile(), "/vol/content/cacert.pem", "wwwiiu/" APP_VERSION, out, request);
}

// Dossier du localStorage des sites
static std::string storageDir() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/wwwiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/storage";
    mkdir(dir.c_str(), 0777);
    return dir;
}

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

// Place a l'ecran de la liste deroulante d'un site : DROP_ROWS lignes au plus, fleches si elle est plus longue
static const int DROP_ROWS = 8;
struct DropBox {
    SDL_Rect frame, up, down;
    int first, rows, y;
    bool more;
    SDL_Rect row(int i) const { return {frame.x + 12, y + i * 60, frame.w - 24, 56}; }
};
static DropBox dropBox(int count, int top) {
    DropBox b;
    b.more = count > DROP_ROWS;
    b.rows = std::min(count, DROP_ROWS);
    b.first = std::max(0, std::min(top, count - DROP_ROWS));
    const int h = b.rows * 60 + 20 + (b.more ? 112 : 0);
    b.frame = {240, (720 - h) / 2, 800, h};
    b.y = b.frame.y + 12 + (b.more ? 56 : 0);
    b.up = {b.frame.x + 12, b.frame.y + 12, b.frame.w - 24, 50};
    b.down = {b.frame.x + 12, b.frame.y + h - 62, b.frame.w - 24, 50};
    return b;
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

// Fine barre bleue sous la barre du haut pendant le chargement d'une page
static Uint32 loadingSince = 0;
static int stripNow = 0; // hauteur de la barre des onglets
static void loadingBar(double part) {
    const SDL_Rect track = {0, 80 + stripNow, 1280, 5}, done = {0, 80 + stripNow, (int) (1280 * std::min(1.0, std::max(0.0, part))), 5};
    SDL_SetRenderDrawColor(ren, 205, 225, 245, 255);
    SDL_RenderFillRect(ren, &track);
    SDL_SetRenderDrawColor(ren, 20, 120, 235, 255);
    SDL_RenderFillRect(ren, &done);
    SDL_RenderPresent(ren);
}

// Pendant un chargement long : avancement, et B pour annuler
static bool showProgress(double done, double total, bool saving) {
    static Uint32 last = 0;
    SDL_PumpEvents(); // le bouton HOME reste actif
    if (pad && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_B)) {
        SDL_FlushEvent(SDL_CONTROLLERBUTTONDOWN); // ce B ne doit pas revenir en arriere
        return true;
    }
    if (!saving) { // chargement d'une page : la barre avance avec ce qui est recu, ou doucement
        static Uint32 drawn = 0;
        if (SDL_GetTicks() - drawn >= 150) {
            drawn = SDL_GetTicks();
            const double part = total > 0 ? done / total : std::min(1.0, (drawn - loadingSince) / 12000.0);
            loadingBar(0.15 + 0.6 * part);
        }
        return false;
    }
    if (SDL_GetTicks() - last < 250) return false;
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

// Petit bouton "telecharger" : une fleche vers le bas posee sur un trait
static void downloadButton(const SDL_Rect &r) {
    glossy(r, false);
    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
    const int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    thick(cx, cy - 18, cx, cy + 6);
    thick(cx - 10, cy - 4, cx, cy + 7);
    thick(cx + 10, cy - 4, cx, cy + 7);
    thick(cx - 14, cy + 16, cx + 14, cy + 16);
}

#include "video.h"
#include "audio.h"
#include "update.h"

// Garder le son ou la video en cours de lecture
static void keepFile(const std::string &url, const char *extension) {
    std::string name = safeName(audio::nameOf(url));
    if (name.find('.') == std::string::npos) name += extension;
    const std::string made = downloadQueue.add(url, name, cookieFile(), privateMode);
    downloadNotice = std::string(tr("Added to downloads: ", "Ajouté aux téléchargements : ")) + made;
}

static std::string fitWidth(const std::string &s, int room); // panels.h

// La video a l'ecran : dans le cadre que la page lui reserve, dans un cadre flottant si la page n'en a pas,
// ou en plein ecran. La lecture elle-meme est dans video.h.
struct Stage {
    bool full = false, box = false;
    SDL_Rect rect = {192, 90, 896, 504}; // place a l'ecran hors plein ecran
    SDL_Texture *texture = nullptr;
    int w = 0, h = 0;
    Uint32 touched = 0, savedAt = 0, ticked = 0;
    bool kept = false, paused = false, started = false;
};
static Stage stage;
// les commandes s'affichent au toucher, et tant que la video n'avance pas
static bool controlsShown() { return stage.paused || video::current->phase != 1 || SDL_GetTicks() - stage.touched < 3000; }
static SDL_Rect videoIcon(const SDL_Rect &area, int n) { return {area.x + area.w - (n + 1) * 74 - 4, area.y + 8, 66, 54}; } // 0 fermer, 1 garder, 2 plein ecran
static bool keepable() { return !stage.kept && !video::streamed(video::current->url); }
static void uploadVideo() {
    video::Playback &v = *video::current;
    std::lock_guard<std::mutex> held(v.lock);
    if (!v.fresh || v.width <= 0) return;
    if (!stage.texture || stage.w != v.width || stage.h != v.height) {
        if (stage.texture) SDL_DestroyTexture(stage.texture);
        stage.texture = SDL_CreateTexture(ren, SDL_PIXELFORMAT_NV12, SDL_TEXTUREACCESS_STREAMING, v.width, v.height);
        stage.w = v.width;
        stage.h = v.height;
    }
    if (stage.texture) SDL_UpdateNVTexture(stage.texture, nullptr, v.y.data(), v.pitch, v.uv.data(), v.pitch);
    v.fresh = false;
}
static void drawPicture(const SDL_Rect &area) {
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
    SDL_RenderFillRect(ren, &area);
    if (!stage.texture || stage.w <= 0 || stage.h <= 0) return;
    const float ratio = std::min((float) area.w / stage.w, (float) area.h / stage.h);
    const SDL_Rect where = {area.x + (area.w - (int) (stage.w * ratio)) / 2, area.y + (area.h - (int) (stage.h * ratio)) / 2,
                            (int) (stage.w * ratio), (int) (stage.h * ratio)};
    SDL_RenderCopy(ren, stage.texture, nullptr, &where);
}
static void drawVideoControls(const SDL_Rect &area) {
    video::Playback &v = *video::current;
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    const int cx = area.x + area.w / 2, cy = area.y + area.h / 2;
    if (v.phase == 0 || v.waiting) {
        const SDL_Rect box = {cx - 150, cy - 30, 300, 60};
        glossy(box, true);
        centered(tr("Loading...", "Chargement..."), box, INK);
    } else if (stage.paused) {
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 200);
        const SDL_Rect left = {cx - 22, cy - 28, 16, 56}, right = {cx + 8, cy - 28, 16, 56};
        SDL_RenderFillRect(ren, &left);
        SDL_RenderFillRect(ren, &right);
    }
    if (!controlsShown()) return;
    const SDL_Rect close = videoIcon(area, 0), save = videoIcon(area, 1), full = videoIcon(area, 2);
    glossy(close, false);
    centered("X", close, INK);
    if (keepable()) downloadButton(save);
    glossy(full, false);
    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255); // quatre coins
    for (int sx : {-1, 1})
        for (int sy : {-1, 1}) {
            const int x = full.x + full.w / 2 + sx * 17, y = full.y + full.h / 2 + sy * 13, in = stage.full ? -1 : 1;
            thick(x, y, x - sx * 9 * in, y);
            thick(x, y, x, y - sy * 8 * in);
        }
    if (SDL_GetTicks() - stage.savedAt < 2500 && stage.savedAt) {
        const SDL_Rect toast = {area.x + 12, area.y + 70, 380, 56};
        glossy(toast, true);
        centered(tr("Added to downloads", "Ajouté aux téléchargements"), toast, INK);
    }
    const float length = v.duration;
    if (length > 0) { // avancement
        const SDL_Rect track = {area.x + 12, area.y + area.h - 14, area.w - 24, 6},
                       done = {track.x, track.y, (int) (track.w * std::min(1.0f, v.position / length)), 6};
        SDL_SetRenderDrawColor(ren, 255, 255, 255, 110);
        SDL_RenderFillRect(ren, &track);
        SDL_SetRenderDrawColor(ren, 20, 120, 235, 255);
        SDL_RenderFillRect(ren, &done);
    }
}

// La barre du lecteur audio, en bas de l'ecran
static const SDL_Rect playerBar = {0, 650, 1280, 70}, playerPlay = {12, 656, 96, 58},
    playerClose = {1078, 656, 84, 58}, playerSave = {1176, 656, 92, 58};
static std::string minutes(float seconds) {
    char out[16];
    snprintf(out, sizeof out, "%d:%02d", (int) seconds / 60, (int) seconds % 60);
    return out;
}
static void drawPlayer() {
    const audio::State &s = *audio::state;
    const int phase = s.phase;
    grad(playerBar, {255, 255, 255, 255}, {170, 215, 245, 255}, 0);
    SDL_SetRenderDrawColor(ren, 90, 165, 215, 255);
    SDL_RenderDrawLine(ren, 0, playerBar.y, 1280, playerBar.y);
    glossy(playerPlay, false);
    SDL_SetRenderDrawColor(ren, BLUE.r, BLUE.g, BLUE.b, 255);
    const int cx = playerPlay.x + playerPlay.w / 2, cy = playerPlay.y + playerPlay.h / 2;
    if (s.paused || phase >= audio::FINISHED) { // triangle "lecture"
        for (int y = -16; y <= 16; y++) SDL_RenderDrawLine(ren, cx - 9, cy + y, cx - 9 + (16 - abs(y)) * 3 / 2, cy + y);
    } else { // deux traits "pause"
        const SDL_Rect left = {cx - 12, cy - 15, 8, 30}, right = {cx + 4, cy - 15, 8, 30};
        SDL_RenderFillRect(ren, &left);
        SDL_RenderFillRect(ren, &right);
    }
    const float length = s.duration, at = phase == audio::FINISHED && length > 0 ? length : (float) s.position;
    const std::string when = phase == audio::LOADING ? std::string(tr("Loading...", "Chargement..."))
        : phase == audio::FAILED ? std::string(tr("Cannot play this sound", "Impossible de lire ce son"))
        : minutes(at) + (length > 0 ? " / " + minutes(length) : "");
    text(fitWidth(s.name, 620), 128, 656, INK);
    int w = 0, h = 0;
    TTF_SizeUTF8(font, when.c_str(), &w, &h);
    text(when, 1060 - w, 656, BLUE);
    const SDL_Rect track = {128, 700, 932, 6}, done = {128, 700, length > 0 ? (int) (932 * std::min(1.0f, at / length)) : 0, 6};
    SDL_SetRenderDrawColor(ren, 175, 200, 225, 255);
    SDL_RenderFillRect(ren, &track);
    SDL_SetRenderDrawColor(ren, 20, 120, 235, 255);
    SDL_RenderFillRect(ren, &done);
    glossy(playerClose, false);
    centered("X", playerClose, INK);
    if (!s.saved && s.source.compare(0, 4, "http") == 0) downloadButton(playerSave);
}

// Enregistre l'image affichee sur la carte SD
// Apercu de la video d'une page : son image et un bouton lecture au milieu
static void videoCard(const SDL_Rect &r, SDL_Texture *picture) {
    SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    const SDL_Rect frame = {r.x - 3, r.y - 3, r.w + 6, r.h + 6};
    SDL_RenderFillRect(ren, &frame);
    SDL_SetRenderDrawColor(ren, 20, 20, 24, 255);
    SDL_RenderFillRect(ren, &r);
    int w = 0, h = 0;
    if (picture && SDL_QueryTexture(picture, nullptr, nullptr, &w, &h) == 0 && w > 0 && h > 0) {
        const float ratio = std::min((float) r.w / w, (float) r.h / h);
        const SDL_Rect where = {r.x + (r.w - (int) (w * ratio)) / 2, r.y + (r.h - (int) (h * ratio)) / 2, (int) (w * ratio), (int) (h * ratio)};
        SDL_RenderCopy(ren, picture, nullptr, &where);
    }
    const int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
    SDL_SetRenderDrawColor(ren, 0, 0, 0, 170);
    for (int y = -36; y <= 36; y++) { // pastille ronde
        const int half = (int) SDL_sqrtf((float) (36 * 36 - y * y));
        SDL_RenderDrawLine(ren, cx - half, cy + y, cx + half, cy + y);
    }
    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
    for (int y = -18; y <= 18; y++) // triangle "lecture"
        SDL_RenderDrawLine(ren, cx - 10, cy + y, cx - 10 + (18 - abs(y)) * 3 / 2, cy + y);
}

static bool screenshot() {
    if (!WHBMountSdCard()) return false;
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/screenshots";
    mkdir(dir.c_str(), 0777);
    std::string file = dir + "/wwwiiu-" + std::to_string((long long) time(nullptr)) + ".bmp";
    SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormat(0, 1280, 720, 32, SDL_PIXELFORMAT_ARGB8888);
    if (!sf) return false;
    SDL_Rect shifted;
    SDL_RenderGetViewport(ren, &shifted);
    SDL_RenderSetViewport(ren, nullptr);
    bool ok = SDL_RenderReadPixels(ren, nullptr, SDL_PIXELFORMAT_ARGB8888, sf->pixels, sf->pitch) == 0
        && SDL_SaveBMP(sf, file.c_str()) == 0;
    SDL_RenderSetViewport(ren, &shifted);
    SDL_FreeSurface(sf);
    return ok;
}
// Ce que les sites voient de nous avec le reglage actuel (demande au site de wwwiiu, derriere Cloudflare)
static std::string testProxy() {
    CURL *c = curl_easy_init();
    if (!c) return "";
    std::string body;
    proxy::apply(c);
    curl_easy_setopt(c, CURLOPT_URL, "https://wwwiiu.18112012.xyz/cdn-cgi/trace");
    curl_easy_setopt(c, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
    const CURLcode code = curl_easy_perform(c);
    curl_easy_cleanup(c);
    const std::string country = proxy::field(body, "loc");
    if (code != CURLE_OK || country.empty())
        return std::string(proxy::active() ? tr("The proxy does not answer: ", "Le proxy ne répond pas : ") : tr("No answer: ", "Pas de réponse : ")) + curl_easy_strerror(code);
    return std::string(tr("Sites see you in: ", "Les sites te voient en : ")) + country.substr(0, 4) + "  (IP " + proxy::field(body, "ip").substr(0, 45) + ")" +
           (country == "FR" ? tr(" - still France", " - toujours la France") : "") + (proxy::active() ? "" : tr(" - direct", " - en direct"));
}
// Le rapport de test : les adresses du journal sont reduites au nom du site
static std::string testReport() {
    std::string out = std::string("wwwiiu " APP_VERSION " (") + std::to_string(APP_BUILD) + ")\n" +
        (french ? "fr" : "en") + ", zoom " + std::to_string((int) (savedZoom * 100)) + ", netmemory " + (netOn ? "on" : "off") +
        ", autoplay " + (autoPlay ? "on" : "off") + "\n\n";
    std::vector<std::string> lines = readLines(logFile());
    const size_t first = lines.size() > 400 ? lines.size() - 400 : 0;
    for (size_t i = first; i < lines.size(); i++) {
        std::string line = lines[i];
        for (size_t at = line.find("://"); at != std::string::npos; at = line.find("://", at + 3)) {
            const size_t path = line.find_first_of("/?#", at + 3);
            if (path == std::string::npos) break;
            const size_t end = line.find(' ', path);
            line.erase(path, end == std::string::npos ? std::string::npos : end - path);
        }
        const size_t name = line.find(" download "); // les noms de fichiers ne partent pas
        if (name != std::string::npos && line.find("speed") == std::string::npos) line = line.substr(0, name) + " download " + (line.find(" ok") != std::string::npos ? "ok" : "failed");
        const size_t installed = line.find(" install ");
        if (installed != std::string::npos) line = line.substr(0, installed) + " install " + (line.find(" ok") != std::string::npos ? "ok" : "failed");
        out += line.substr(0, 200) + "\n";
    }
    return out;
}

// Fenetre d'un site (alert / confirm) : elle attend A, B ou un toucher
static bool pageDialog(const std::string &message, bool choice, const char *title) {
    std::vector<std::string> lines; // coupe aux espaces, sans couper un caractere UTF-8
    for (size_t at = 0; at < message.size() && lines.size() < 5;) {
        size_t end = std::min(message.size(), at + 52);
        const size_t newline = message.find('\n', at);
        if (newline != std::string::npos && newline < end) end = newline;
        else if (end < message.size()) {
            const size_t space = message.rfind(' ', end);
            if (space != std::string::npos && space > at + 20) end = space;
            else while (end > at + 1 && ((unsigned char) message[end] & 0xc0) == 0x80) end--;
        }
        lines.push_back(message.substr(at, end - at));
        at = end < message.size() && (message[end] == '\n' || message[end] == ' ') ? end + 1 : end;
    }
    SDL_Texture *target = SDL_GetRenderTarget(ren);
    SDL_SetRenderTarget(ren, nullptr);
    SDL_RenderSetViewport(ren, nullptr);
    SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION);
    const SDL_Rect yes = {360, 480, 260, 80}, no = {660, 480, 260, 80}, only = {510, 480, 260, 80};
    bool answer = false, open = true;
    while (open) {
        SDL_Event e;
        while (open && SDL_PollEvent(&e)) {
            if (e.type == SDL_QUIT) { SDL_PushEvent(&e); open = false; }
            else if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_A) { answer = true; open = false; }
            else if (e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_B) open = false;
            else if (e.type == SDL_FINGERUP) {
                const SDL_Point p = {(int) (e.tfinger.x * 1280), (int) (e.tfinger.y * 720)};
                if (SDL_PointInRect(&p, choice ? &yes : &only)) { answer = true; open = false; }
                else if (choice && SDL_PointInRect(&p, &no)) open = false;
            }
        }
        grad({240, 140, 800, 450}, {245, 252, 255, 255}, {180, 220, 248, 255}, 28);
        centered(title ? title : tr("This site says:", "Ce site dit :"), {240, 160, 800, 40}, BLUE);
        for (size_t i = 0; i < lines.size(); i++) centered(lines[i], {240, 220 + (int) i * 46, 800, 44}, INK);
        glossy(choice ? yes : only, false);
        centered(choice ? tr("Yes (A)", "Oui (A)") : "OK (A)", choice ? yes : only, INK);
        if (choice) {
            glossy(no, false);
            centered(tr("No (B)", "Non (B)"), no, INK);
        }
        SDL_RenderPresent(ren);
        SDL_Delay(30);
    }
    SDL_SetRenderTarget(ren, target);
    return answer;
}

#include "panels.h"
#include "qr.h"
#include "asym.h"


int main() {
    SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER);
    TTF_Init();
    netmem::start();
    // fils des WebSocket et des Web Workers : la pile par defaut est trop petite pour TLS et QuickJS
    threads::spawn = [](std::function<void()> work) -> void * {
        auto *copy = new std::function<void()>(std::move(work));
        SDL_Thread *t = SDL_CreateThreadWithStackSize([](void *p) {
            std::unique_ptr<std::function<void()>> f((std::function<void()> *) p);
            (*f)();
            return 0;
        }, "web", 384 * 1024, copy);
        if (!t) delete copy;
        return t;
    };
    threads::join = [](void *t) { SDL_WaitThread((SDL_Thread *) t, nullptr); };
    curl_global_init(CURL_GLOBAL_DEFAULT);
    SDL_Window *win = SDL_CreateWindow("wwwiiu", 0, 0, 1280, 720, 0);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    screenFlags = windowFlags(win);
    if (screenFlags) plainFlags = *screenFlags;
    logLine(screenFlags ? "asym : disponible" : "asym : indisponible");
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
    for (int i = 0; i < 10; i++) menu.push_back({{16, 86 + i * 58, 268, 52}, ""});
    setupFolders();
    progressHook = showProgress;
    refreshAdblock();
    blocked("http://wwwiiu.invalid/"); // lit blocklist.txt maintenant, avant le fil de chargement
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
    video::device = speaker; // le son des videos passe par le meme peripherique
    video::deviceSpec = spec;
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
    std::string videoPoster; // image de son apercu
    bool startVideo = false; // lecture automatique en attente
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
    std::vector<Tab> tabs(1); // tabs[current] n'est a jour que lorsqu'on le quitte
    size_t current = 0;
    int tabCounter = 0;
    std::shared_ptr<Fetch> pending;          // page en cours de chargement
    bool backing = false, forwarding = false; // la prochaine page vient de "precedent" ou "suivant"
    // precedent / suivant interrompu : l'historique avait deja avance, on le remet
    auto undo = [&](const Fetch &f) {
        for (size_t i = 0; i < tabs.size(); i++) {
            if (tabs[i].id != f.tab) continue;
            std::vector<std::string> &h = i == current ? history : tabs[i].history, &a = i == current ? ahead : tabs[i].ahead;
            if (f.wasBack) { h.push_back(f.target); if (!a.empty()) a.pop_back(); }
            if (f.wasForward) a.push_back(f.target);
        }
    };
    auto cancelLoad = [&]() {
        if (!pending) return;
        pending->cancel = true;
        undo(*pending);
        pending.reset();
    };
    auto loadingHere = [&]() { return pending && pending->tab == tabs[current].id; };
    auto forward = [&]() {
        if (loadingHere()) cancelLoad();
        if (ahead.empty()) return;
        forwarding = true;
        next = ahead.back();
        restoring = true;
        ahead.pop_back();
        goingForward = true;
    };
    auto back = [&]() {
        if (loadingHere()) { cancelLoad(); return; } // pendant un chargement : arreter
        if (history.empty()) return;
        backing = true;
        ahead.push_back(page.url);
        next = history.back();
        restoring = true;
        history.pop_back();
        remember = false;
    };
    int strip = 0; // hauteur de la barre des onglets ; tout le reste est decale d'autant
    auto scroll = [&](int n) {
        scrollY += n;
        int max = view.maxScroll();
        if (audio::state && max > 0) max += playerBar.h;
        for (const Widget &it : widgets(page.url, 0, 980, 0))
            if (it.r.y + it.r.h - (700 - strip) > max) max = it.r.y + it.r.h - (700 - strip);
        if (scrollY > max) scrollY = max;
        if (scrollY < 0) scrollY = 0;
    };
    bool field = false; // le clavier remplit un champ de la page
    bool keyEntry = false; // le clavier saisit le code beta
    bool proxyEntry = false; // le clavier saisit l'adresse du proxy
    Uint32 keyboardClosed = 0; // moment ou le clavier a ete ferme
    SDL_Rect videoButton = {3, 83, 1274, 634}; // apercu de la video, sur toute la page
    SDL_Rect previewClose = {1180, 96, 84, 64};
    std::string closedPreview; // video dont l'apercu a ete ferme
    Panel panel;
    std::vector<litehtml::position> hits; // recherche dans la page
    size_t hit = 0;
    std::string needle;
    bool findEntry = false;
    int laidOut = -1; // la mise en page a change : les positions trouvees sont a recalculer
    bool rHeld = false, triggerUsed = false; // ZR maintenu en touchant un lien : nouvel onglet
    bool asym = false;            // Y : site sur la tele, telecommande sur le GamePad
    int curX = 640, curY = 360;   // pointeur sur la tele
    int lastX = 0, lastY = 0;     // doigt sur le pave tactile
    bool pointing = false;
    std::string curTitle, curIcon;
    std::string qrUrl; // QR code affiche (vide : aucun)
    std::vector<Tab> normalTabs; // mis de cote pendant la navigation privee
    size_t normalCurrent = 0;
    int ptrX = 640, ptrY = 400;
    Uint32 ptrShown = 0; // dernier mouvement du pointeur (0 : cache)
    auto stopVideo = [&]() {
        if (!video::current) return;
        video::stop();
        if (stage.texture) SDL_DestroyTexture(stage.texture);
        stage = Stage();
        view.setHole(nullptr);
        js::videoState = js::VideoState();
    };
    // la video se lit dans la page (full : en plein ecran), pendant que le reste continue
    auto playVideo = [&](const std::string &url, bool full) {
        audio::stop(); // un seul son a la fois
        stopVideo();
        if (speaker) SDL_PauseAudioDevice(speaker, 1); // pas de musique pendant une video
        stage.full = full;
        stage.touched = SDL_GetTicks();
        video::start(url);
    };
    auto videoPause = [&](bool paused) {
        if (!video::current || stage.paused == paused) return;
        stage.paused = video::current->paused = paused;
        stage.touched = SDL_GetTicks();
        js::videoState.paused = paused;
        js::videoEvent(paused ? "pause" : "play");
    };
    auto videoFull = [&](bool full) {
        if (!video::current || stage.full == full) return;
        stage.full = full;
        stage.touched = SDL_GetTicks();
        js::videoState.full = full;
        js::videoEvent("fullscreenchange");
    };
    // un des boutons de la video a-t-il ete touche ?
    auto videoIconTap = [&](const SDL_Rect &area, int x, int y) {
        if (inside(videoIcon(area, 0), x, y)) stopVideo();
        else if (inside(videoIcon(area, 1), x, y) && keepable()) {
            keepFile(video::current->url, ".mp4");
            stage.kept = true;
            stage.savedAt = SDL_GetTicks();
        } else if (inside(videoIcon(area, 2), x, y)) videoFull(!stage.full);
        else return false;
        return true;
    };
    // ce que les scripts de la page ont demande a la video ; true : ils ont demande quelque chose
    auto videoAsked = [&]() {
        std::vector<js::VideoRequest> requests;
        requests.swap(js::videoRequests);
        for (const js::VideoRequest &r : requests) {
            const bool source = r.url.compare(0, 4, "mse:") == 0; // YouTube a l'essai : la video a ete demandee en l'ouvrant
            const bool web = source || r.url.compare(0, 4, "http") == 0, allowed = r.gesture || autoPlay || (source && mse::trial); // sinon, comme un navigateur : pas sans un toucher
            if (r.op == "source") {
                if (web && !video::current && video::isFile(r.url)) videoUrl = r.url;
            } else if (r.op == "pause") videoPause(true);
            else if (r.op == "exit") videoFull(false);
            else if (r.op == "play" || r.op == "full") {
                if (video::current) {
                    if (r.op == "play") videoPause(false);
                } else if (allowed) {
                    const std::string url = web ? r.url : videoUrl;
                    if (!url.empty()) playVideo(url, source); // YouTube : en plein ecran
                }
                if (r.op == "full") videoFull(true);
            }
        }
        return !requests.empty();
    };
    bool dropOpen = false; // liste deroulante d'un site : ligne pointee et premiere ligne affichee
    int dropAt = 0, dropTop = 0;
    auto openField = [&]() {
        view.wantsText = false;
        typing = field = true;
        address.clear();
        SDL_WiiUSetSWKBDInitialText(view.fieldValue.c_str());
        SDL_StartTextInput();
    };
    // un zip : on regarde ce qu'il contient d'installable, puis on demande
    auto askZip = [&](const std::string &path, const std::string &name) {
        std::string error;
        if (!gh::list(path, installZip, error) || installZip.empty()) {
            notice = error == "locked" ? tr("This zip has a password", "Ce zip a un mot de passe")
                     : error == "big" ? tr("This zip is too big", "Ce zip est trop gros")
                     : !error.empty() ? tr("Unreadable zip", "Zip illisible") : tr("Nothing to install in this zip", "Rien à installer dans ce zip");
            noticeEnd = SDL_GetTicks() + 3000;
            installZip.clear();
            return;
        }
        installFile = path;
        installName = name;
        installReplaced = 0;
        struct stat st;
        if (WHBMountSdCard())
            for (const gh::Entry &e : installZip)
                if (stat((std::string(WHBGetSdCardMountPath()) + "/" + e.target).c_str(), &st) == 0) installReplaced++;
    };
    auto risky = [&]() { // touche au demarrage de la console : double confirmation
        for (const gh::Entry &e : installZip)
            if (gh::lower(e.target).compare(0, 18, "wiiu/environments/") == 0) return true; // la carte SD ignore la casse
        return installZip.empty() && (isPlugin(installName) || isModule(installName) || isSetup(installName));
    };
    auto answerInstall = [&](bool yes) {
        if (yes && !installSure && risky()) {
            installSure = true; // il faut confirmer une deuxieme fois
            return;
        }
        if (yes && !installZip.empty()) {
            installBusy = true;
            return;
        }
        if (yes) {
            notice = installApp() ? std::string(tr("Installed in ", "Installé dans ")) + installFolder(installName) : tr("Install failed", "Installation impossible");
            noticeEnd = SDL_GetTicks() + 3000;
            filesDirty = true; // la liste des telechargements a change ; on reste sur la page en cours
        }
        installSure = false;
        installFile.clear();
        installZip.clear();
    };
    // Telechargements en arriere-plan : un fil a part, qui continue pendant les chargements de pages et les videos
    downloadQueue.ca = "/vol/content/cacert.pem";
    downloadQueue.agent = "wwwiiu/" APP_VERSION;
    downloadQueue.setup = fastNetwork;
    {
        const std::string s = settingsFile();
        if (!s.empty()) downloadQueue.open(downloadDir(), s.substr(0, s.rfind('/')) + "/downloads.txt", cookieFile());
    }
    SDL_Thread *downloader = nullptr, *pageLoader = nullptr;
    auto startDownloads = [&]() {
        if (!pageLoader) {
            loadQuit = false;
            pageLoader = SDL_CreateThreadWithStackSize(loadWorker, "pages", 256 * 1024, nullptr);
        }
        if (downloader) return;
        downloadQueue.restart();
        // la negociation https demande plus de pile qu'un fil n'en a par defaut
        downloader = SDL_CreateThreadWithStackSize([](void *) { downloadQueue.run(); return 0; }, "downloads", 256 * 1024, nullptr);
    };
    auto stopDownloads = [&]() {
        cancelLoad();
        audio::stop();
        stopVideo();
        if (pageLoader) {
            loadQuit = true;
            SDL_WaitThread(pageLoader, nullptr);
            pageLoader = nullptr;
            loadSlot.reset();
        }
        if (!downloader) return;
        downloadQueue.stop();
        SDL_WaitThread(downloader, nullptr);
        downloader = nullptr;
        downloadQueue.finish();
    };
    startDownloads();
    uint32_t sleepBefore = 0;
    bool keptAwake = false; // extinction automatique suspendue pendant un telechargement ou une video
    bool dimOff = false;
    uint32_t dimBefore = 0;
    double downloading = -1; // avancement du telechargement en cours (-1 : aucun)
    bool renameEntry = false; // le clavier renomme un favori
    std::string renameUrl;
    bool askUpdate = false; // fenetre "mettre a jour ?" affichee
    Uint32 lastCheck = SDL_GetTicks(); // mode "tout le temps" : on reverifie toutes les 5 minutes
    bool periodic = false;             // la verification vient de la minuterie : elle ne pose jamais de question
    auto answerUpdate = [&](bool yes) {
        askUpdate = false;
        if (!yes) { update::available.clear(); return; }
        stopDownloads(); // la mise a jour libere les fichiers de l'application (certificats compris)
        notice = update::install();
        if (!update::restarting) startDownloads();
        SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION);
        noticeEnd = SDL_GetTicks() + 6000;
    };
    auto findBar = [&]() {
        panel = Panel();
        panel.kind = PANEL_FIND;
        const std::string count = hits.empty() ? std::string(tr("not found", "introuvable"))
                                               : std::to_string(hit + 1) + " / " + std::to_string(hits.size());
        panel.items.push_back({{280, 590, 90, 66}, "<", "prev", 1});
        panel.items.push_back({{378, 590, 524, 66}, fit(needle, 24) + " : " + count, "find", 1});
        panel.items.push_back({{910, 590, 90, 66}, ">", "next", 1});
        panel.items.push_back({{1008, 590, 90, 66}, "X", "close", 1});
    };
    auto showHit = [&](int step) {
        if (!hits.empty()) {
            hit = (hit + hits.size() + step) % hits.size();
            scrollY = view.scrollFor(hits[hit]);
        }
        findBar();
    };
    auto closeMenu = [&]() {
        if (!menuOpen) return;
        menuOpen = false;
        view.setArea(0, 1280);
        scroll(0);
    };
    auto setAsym = [&](bool on) {
        if (on && !screenFlags) {
            notice = tr("Two-screen mode unavailable", "Mode asymétrique indisponible");
            noticeEnd = SDL_GetTicks() + 2500;
            return;
        }
        asym = on;
        pointing = false;
        curX = 640;
        curY = 360;
        useScreen(on ? GAMEPAD_ONLY_SCREEN : BOTH_SCREENS);
        if (!on) view.setFull(false);
    };
    auto setZoomTo = [&](float wanted) {
        zoom = wanted < 0.75f ? 0.75f : wanted > 2 ? 2 : wanted;
        view.setZoom(zoom);
        scroll(0);
        notice = "Zoom " + std::to_string((int) (zoom * 100)) + " %";
        noticeEnd = SDL_GetTicks() + 1500;
        savedZoom = zoom;
        saveSettings();
    };
    auto movePointer = [&](int dx, int dy) {
        curX = std::max(0, std::min(1279, curX + dx));
        const int y = curY + dy;
        curY = std::max(0, std::min(719, y));
        if (y != curY) scroll(y - curY); // pousser contre un bord fait defiler
    };
    auto remoteAction = [&](const std::string &action) {
        if (action == "up") scroll(-500);
        else if (action == "down") scroll(500);
        else if (action == "zoomin") setZoomTo(zoom + 0.25f);
        else if (action == "zoomout") setZoomTo(zoom - 0.25f);
        else if (action == "tools") panel = toolsPanel();
        else if (action == "video") { if (!videoUrl.empty()) playVideo(videoUrl, false); }
        else if (action == "leave") setAsym(false);
    };
    // a faire des que la page affichee change
    auto pageShown = [&]() {
        stopVideo();
        qrUrl.clear();
        panel = Panel();
        confirmAction.clear();
        videoUrl = page.url.compare(0, 4, "http") == 0 && !js::bigStack ? video::find(page.url, page.html) : "";
        closedPreview.clear();
        if (videoUrl.empty()) video::preview.reset();
        videoPoster = videoUrl.empty() ? "" : video::poster(page.url, page.html);
        cleared = false;
        curTitle = reader::title(page.html);
        curIcon = iconRef(page);
        fav = isFavorite(page.url);
    };
    auto storeTab = [&]() {
        scrolls[page.url] = scrollY;
        const int id = tabs[current].id;
        tabs[current] = Tab{page, history, ahead, scrolls, scrollY, reader::title(page.html), iconRef(page)};
        tabs[current].id = id;
    };
    auto loadTab = [&](size_t i) {
        current = i;
        const Tab tab = tabs[i];
        page = tab.page;
        history = tab.history;
        ahead = tab.ahead;
        scrolls = tab.scrolls;
        next.clear();
        pendingPost.clear();
        view.show(page);
        pageShown();
        startVideo = false;
        restoring = false;
        goingForward = false;
        remember = true;
        scrollY = std::min(tab.scrollY, view.maxScroll());
        notice = std::string(tr("Tab ", "Onglet ")) + std::to_string(i + 1) + " / " + std::to_string(tabs.size());
        noticeEnd = SDL_GetTicks() + 1200;
        if (page.html.empty() && !widgetPage(page.url) && !loadingHere()) { // onglet retrouve, pas encore charge
            next = page.url;
            remember = false;
        }
    };
    auto switchTab = [&](int step) {
        if (tabs.size() < 2) return;
        storeTab();
        loadTab((current + tabs.size() + step) % tabs.size());
    };
    auto newTab = [&](const std::string &url) {
        if (tabs.size() >= MAX_TABS) {
            notice = tr("4 tabs at most", "4 onglets au plus");
            noticeEnd = SDL_GetTicks() + 2000;
            return;
        }
        storeTab();
        tabs.push_back(Tab());
        tabs.back().id = ++tabCounter;
        current = tabs.size() - 1;
        history.clear();
        ahead.clear();
        scrolls.clear();
        if (url.compare(0, 4, "http") == 0) { // onglet vide le temps du chargement
            page = Page{url, ""};
            view.show(page);
            pageShown();
            scrollY = 0;
        }
        next = url;
        remember = false;
    };
    auto closeTab = [&](size_t i) {
        if (tabs.size() < 2 || i >= tabs.size()) return;
        if (pending && pending->tab == tabs[i].id) cancelLoad();
        if (i != current) storeTab();
        tabs.erase(tabs.begin() + i);
        if (i == current) loadTab(std::min(i, tabs.size() - 1));
        else if (i < current) current--;
    };
    const std::string tabsFile = [] {
        const std::string s = settingsFile();
        return s.empty() ? s : s.substr(0, s.rfind('/')) + "/tabs.txt";
    }();
    auto saveSession = [&]() {
        if (privateMode || tabsFile.empty()) return;
        std::vector<std::string> lines = {std::to_string(current)};
        for (size_t i = 0; i < tabs.size(); i++) {
            const std::string &url = i == current ? page.url : tabs[i].page.url;
            lines.push_back(url.compare(0, 4, "http") == 0 && url.size() < 1800 ? url : "accueil");
        }
        writeLines(tabsFile, lines);
    };
    auto togglePrivate = [&]() {
        cancelLoad();
        audio::stop();
        if (!privateMode) {
            storeTab();
            saveSession();
            normalTabs = tabs;
            normalCurrent = current;
            privateMode = true;
            remove(cookieFile().c_str()); // le fichier a part
            js::forgetPrivate();
            tabs.assign(1, Tab());
            tabs[0].id = ++tabCounter;
            current = 0;
            history.clear();
            ahead.clear();
            scrolls.clear();
            next = "accueil";
            remember = false;
            notice = tr("Private browsing: nothing is kept", "Navigation privée : rien n'est gardé");
        } else {
            remove(cookieFile().c_str());
            privateMode = false;
            js::forgetPrivate();
            clearCache();
            View::forgetImages();
            tabs = normalTabs;
            loadTab(std::min(normalCurrent, tabs.size() - 1));
            notice = tr("Private browsing closed", "Navigation privée fermée");
        }
        noticeEnd = SDL_GetTicks() + 2500;
    };
    auto runPanel = [&](const std::string action) {
        if (action == "prev") showHit(-1);
        else if (action == "next") showHit(1);
        else if (action == "close") panel = Panel();
        else if (action == "find") {
            panel = Panel();
            closeMenu();
            findEntry = typing = true;
            address.clear();
            SDL_WiiUSetSWKBDInitialText(needle.c_str());
            SDL_StartTextInput();
        } else if (action == "qr") {
            panel = Panel();
            closeMenu();
            if (page.url.compare(0, 4, "http") == 0) qrUrl = page.url;
            else {
                notice = tr("No web page to share", "Aucune page web à partager");
                noticeEnd = SDL_GetTicks() + 2000;
            }
        } else if (action == "save") {
            panel = Panel();
            closeMenu();
            const std::string file = page.url.compare(0, 4, "http") == 0 ? savePage(page) : "";
            notice = file.empty() ? std::string(tr("Cannot save this page", "Impossible d'enregistrer cette page"))
                                  : std::string(tr("Saved: download/", "Enregistrée : download/")) + file.substr(0, 40);
            noticeEnd = SDL_GetTicks() + 3000;
        } else if (action == "type") {
            panel = Panel();
            openKeyboard();
        } else if (action.compare(0, 3, "go:") == 0) {
            panel = Panel();
            closeMenu();
            next = action.substr(3);
        }
    };
    // boutons de la manette quand un panneau est ouvert ; true : le bouton est pris
    auto panelButton = [&](int b) {
        if (panel.kind == PANEL_FIND) {
            if (b == SDL_CONTROLLER_BUTTON_DPAD_LEFT) showHit(-1);
            else if (b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT || b == SDL_CONTROLLER_BUTTON_A) showHit(1);
            else if (b == SDL_CONTROLLER_BUTTON_B) panel = Panel();
            else return false;
            return true;
        }
        const int n = panel.items.size();
        if (b == SDL_CONTROLLER_BUTTON_DPAD_UP) panel.choice = (panel.choice + n - 1) % n;
        else if (b == SDL_CONTROLLER_BUTTON_DPAD_DOWN) panel.choice = (panel.choice + 1) % n;
        else if (b == SDL_CONTROLLER_BUTTON_A) runPanel(panel.items[panel.choice].action);
        else if (b == SDL_CONTROLLER_BUTTON_X) runPanel("type");
        else if (b == SDL_CONTROLLER_BUTTON_B) panel = Panel();
        else { panel = Panel(); return false; }
        return true;
    };
    auto answerOffer = [&](bool yes) {
        if (yes) {
            const std::string name = downloadQueue.add(offerUrl, offerName, offerJar, offerSecret);
            downloadNotice = std::string(tr("Added to downloads: ", "Ajouté aux téléchargements : ")) + name;
        }
        offerUrl.clear();
    };
    auto tap = [&](int x, int y) {
        if (!qrUrl.empty()) { qrUrl.clear(); return; }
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
        if (!offerUrl.empty()) { // question "telecharger ?"
            if (inside(yesButton, x, y)) answerOffer(true);
            else if (inside(noButton, x, y)) answerOffer(false);
            return;
        }
        if (!installFile.empty()) { // question "installer ?"
            if (inside(installSure ? noButton : yesButton, x, y)) answerInstall(true);
            else if (inside(installSure ? yesButton : noButton, x, y)) answerInstall(false);
            return;
        }
        if (!view.choices.empty()) { // liste deroulante d'un site
            const int sy = y + strip;
            const DropBox box = dropBox((int) view.choices.size(), dropTop);
            if (!inside(box.frame, x, sy)) view.closeChoices();
            else if (box.more && inside(box.up, x, sy)) dropTop -= box.rows;
            else if (box.more && inside(box.down, x, sy)) dropTop += box.rows;
            else
                for (int i = 0; i < box.rows; i++)
                    if (inside(box.row(i), x, sy) && !view.choices[box.first + i].disabled) {
                        view.choose(view.choices[box.first + i].index);
                        break;
                    }
            return;
        }
        if (video::current && stage.full) { // la video couvre tout, barre des onglets comprise
            const SDL_Rect all = {0, 0, 1280, 720};
            const bool shown = controlsShown();
            stage.touched = SDL_GetTicks();
            if (!(shown && videoIconTap(all, x, y + strip))) videoPause(!stage.paused);
            return;
        }
        if (audio::state && y + strip >= playerBar.y) { // barre du lecteur audio
            const int sy = y + strip;
            if (inside(playerPlay, x, sy)) audio::toggle();
            else if (inside(playerClose, x, sy)) audio::stop();
            else if (inside(playerSave, x, sy) && !audio::state->saved && audio::state->source.compare(0, 4, "http") == 0) {
                keepFile(audio::state->source, ".mp3");
                audio::state->saved = true;
            }
            return;
        }
        if (panel.kind != PANEL_NONE) {
            for (const Widget &it : panel.items)
                if (inside(it.r, x, y)) { runPanel(it.action); return; }
            if (panel.kind != PANEL_FIND) { panel = Panel(); return; } // toucher a cote ferme le panneau
        }
        if (strip && y < 0) { // barre des onglets
            const int n = tabs.size(), sy = y + strip;
            panel = Panel();
            for (int i = 0; i < n; i++) {
                const StripPlace at = stripPlace(i, n);
                if (n > 1 && inside(at.close, x, sy)) { closeTab(i); return; }
                if (inside(at.tab, x, sy)) {
                    if (i != (int) current) { storeTab(); loadTab(i); }
                    return;
                }
            }
            if (n < (int) MAX_TABS && inside(stripPlus(n), x, sy)) newTab("accueil");
            return;
        }
        const bool remote = asym && page.url.compare(0, 4, "http") == 0;
        bool toggleAfter = false;
        if (video::current) {
            const Uint32 now = SDL_GetTicks();
            if (!menuOpen && inside(stage.rect, x, y)) {
                const bool shown = controlsShown();
                stage.touched = now;
                if (shown && videoIconTap(stage.rect, x, y)) return;
                if (!stage.box) { videoPause(!stage.paused); return; }
                toggleAfter = true; // d'abord la page : ses propres boutons sont par-dessus la video
            }
        }
        if (!video::current && !videoUrl.empty() && videoUrl != closedPreview && !menuOpen && !remote) {
            if (inside(previewClose, x, y)) { closedPreview = videoUrl; video::preview.reset(); return; }
            if (inside(videoButton, x, y)) { playVideo(videoUrl, false); return; }
        }
        if (menuOpen && x < 300 && y >= 80) {
            const char *targets[] = {"accueil", "favoris", "historique", "", "", "workshop", "downloads", "parametres", "aide", "credits"};
            for (size_t i = 0; i < menu.size(); i++) {
                if (!inside(menu[i].r, x, y)) continue;
                if (i == 4) { panel = toolsPanel(); return; }
                if (i != 3) { next = targets[i]; confirmAction.clear(); continue; }
                closeMenu(); // a la place du mode lecture : navigation privee
                togglePrivate();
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
        else if (inside(reloadButton, x, y)) { clearCache(); View::forgetImages(); next = page.url; remember = false; }
        else if (inside(starButton, x, y)) {
            if (page.url.compare(0, 4, "http") == 0) {
                bool ok = toggleFavorite(page.url);
                fav = isFavorite(page.url);
                notice = !ok ? tr("Favorite failed", "Échec du favori") : fav ? tr("Added to favorites", "Favori ajouté") : tr("Removed from favorites", "Favori retiré");
                noticeEnd = SDL_GetTicks() + 2000;
            }
        }
        else if (inside(addressBar, x, y)) {
            const Panel found = addressPanel("");
            if (found.items.size() > 1) panel = found;
            else openKeyboard();
        }
        else {
            if (widgetPage(page.url)) {
                for (const Widget &it : widgets(page.url, menuOpen ? 300 : 0, menuOpen ? 980 : 1280, scrollY)) {
                    if (it.action.empty() || y < 80 || !inside(it.r, x, y)) continue;
                    const std::string a = it.action; // copie : agir peut changer la liste affichee
                    const std::string confirmed = confirmAction;
                    confirmAction.clear();
                    const size_t colon = a.find(':');
                    const std::string verb = a.substr(0, colon);
                    const int item = colon == std::string::npos ? -1 : atoi(a.c_str() + colon + 1);
                    if (verb == "favsort") { arrangeFavorites(-1, 0); return; }
                    if (verb == "favgo" || verb == "favup" || verb == "favdown" || verb == "favname" || verb == "favdel") {
                        const std::vector<Favorite> &list = favoriteList();
                        if (item < 0 || item >= (int) list.size()) return;
                        if (verb == "favgo") next = list[item].url;
                        else if (verb == "favup") arrangeFavorites(item, -1);
                        else if (verb == "favdown") arrangeFavorites(item, 1);
                        else if (verb == "favname") {
                            renameUrl = list[item].url;
                            renameEntry = typing = true;
                            address.clear();
                            SDL_WiiUSetSWKBDInitialText(list[item].name.c_str());
                            SDL_StartTextInput();
                        } else if (confirmed == a) arrangeFavorites(item, 0);
                        else confirmAction = a;
                        return;
                    }
                    if (verb == "dlpause") { downloadQueue.pause(item); return; }
                    if (verb == "dlresume") { downloadQueue.resume(item); return; }
                    if (verb == "dlcancel") {
                        if (confirmed == a) downloadQueue.cancel(item);
                        else confirmAction = a;
                        return;
                    }
                    if (verb == "dlopen" || verb == "dldel") {
                        const std::vector<std::string> &files = downloadedFiles();
                        if (item < 0 || item >= (int) files.size()) return;
                        const std::string name = files[item], path = downloadDir() + "/" + name;
                        if (verb == "dldel") {
                            if (confirmed == a) { remove(path.c_str()); filesDirty = true; }
                            else confirmAction = a;
                        } else if (readable(name)) next = "lire:" + name;
                        else if (audio::isName("x/" + name)) audioWanted = path;
                        else if (isApp("x/" + name)) { installFile = path; installName = name; }
                        else if (useGithub() && gh::endsWith(name, ".zip")) askZip(path, name);
                        else {
                            notice = tr("The console cannot open this file", "La console ne peut pas ouvrir ce fichier");
                            noticeEnd = SDL_GetTicks() + 2500;
                        }
                        return;
                    }
                    if (a.compare(0, 3, "tab") == 0) { settingsTab = a[3] - '0'; scrollY = 0; autoMenu = false; }
                    else if (a == "google" || a == "ddg") { useGoogle = a == "google"; saveSettings(); }
                    else if (a == "autoplay") { autoPlay = !autoPlay; saveSettings(); }
                    else if (a == "music0") chooseMusic(false);
                    else if (a.compare(0, 3, "vol") == 0) { musicVolume = a[3] - '0'; chooseMusic(true); }
                    else if (a == "applight" || a == "appdark") { darkUi = a == "appdark"; applyTheme(); saveSettings(); }
                    else if (a.compare(0, 4, "page") == 0) { pageTheme = a[4] - '0'; saveSettings(); }
                    else if (a == "checkupdate") { periodic = false; update::available.clear(); update::check(false); }
                    else if (a == "netmem") { netOn = !netOn; netBig = -1; saveSettings(); }
                    else if (a == "signed") { requireSignature = !requireSignature; saveSettings(); }
                    else if (a == "pointer") { pointerOn = !pointerOn; saveSettings(); }
                    else if (a == "github") { githubOn = !githubOn; saveSettings(); }
                    else if (a == "restore") { restoreTabs = !restoreTabs; saveSettings(); }
                    else if (a == "report") { reportStatus = update::sendReport(testReport()); notice = reportStatus; noticeEnd = SDL_GetTicks() + 3000; }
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
                    else if (a == "proxy") { proxyStatus.clear(); next = "proxy"; }
                    else if (a == "youtube") { // pas enregistre : eteint au prochain lancement
                        mse::trial = !mse::trial && tester &&
                            pageDialog(tr("Opens YouTube links in YouTube's official embedded player. Very experimental: the screen freezes while loading (maybe a minute), it may fail or crash. Turn it on?",
                                          "Ouvre les liens YouTube dans le lecteur intégré officiel de YouTube. Très expérimental : l'écran se fige pendant le chargement (peut-être une minute), cela peut échouer ou planter. L'activer ?"), true, tr("YouTube: trial", "YouTube : essai"));
                        MAX_PAGE = mse::trial ? 8 * 1024 * 1024 : 2 * 1024 * 1024;
                        clearCache();
                    }
                    else if (a == "proxyaddress") { proxyEntry = typing = true; address.clear(); SDL_WiiUSetSWKBDInitialText(proxy::address.c_str()); SDL_StartTextInput(); }
                    else if (a == "proxyon") {
                        const bool wanted = !proxy::enabled && !proxy::address.empty() && tester &&
                            pageDialog(tr("The proxy is being tried out. It does not protect you: the proxy owner can see which sites you visit, and everything sent over http. Turn it on?",
                                          "Le proxy est à l'essai. Il ne te protège pas : son propriétaire peut voir les sites que tu visites, et tout ce qui passe en http. L'activer ?"), true, tr("Proxy: warning", "Proxy : attention"));
                        { std::lock_guard<std::mutex> held(proxy::lock); proxy::enabled = wanted; }
                        proxyStatus = proxy::address.empty() ? tr("Type an address first", "Saisis d'abord une adresse") : "";
                        clearCache();
                        saveSettings();
                    } else if (a == "proxytest") {
                        notice = tr("Testing...", "Essai en cours...");
                        splash(notice.c_str());
                        proxyStatus = testProxy();
                        noticeEnd = 0;
                    }
                    else if (a == "betakey") { keyEntry = typing = true; address.clear(); SDL_WiiUSetSWKBDInitialText(""); SDL_StartTextInput(); }
        else if (a == "en" || a == "fr") { french = a == "fr"; saveSettings(); }
                    else if (a == "history" || a == "cookies" || a == "logs") {
                        if (a == "cookies") js::forget(); // le localStorage des sites part avec les cookies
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
            if (remote) { // x, y touchent le GamePad : on clique ou est le pointeur de la tele
                for (const Widget &it : remoteButtons(!videoUrl.empty()))
                    if (inside(it.r, x, y)) {
                        remoteAction(it.action);
                        return;
                    }
                if (!inside(trackpad, x, y)) return;
                x = curX;
                y = curY;
            }
            next = view.click(x, y, scrollY);
            const bool byPage = videoAsked();
            if (toggleAfter && !byPage && next.empty() && video::current && view.overVideo()) videoPause(!stage.paused);
            // fichiers de download : ouverts seulement depuis la page Telechargements
            if (next.compare(0, 21, "http://offline.local/") == 0)
                next = page.url == "downloads" ? "lire:" + next.substr(21) : "";
            if (rHeld && next.compare(0, 4, "http") == 0 && pendingPost.empty() && !video::isFile(next) && !audio::isName(next) &&
                next.find("#wiiu-audio") == std::string::npos) { // un son ou une video se lisent sur place
                const std::string url = next;
                next.clear();
                triggerUsed = true;
                newTab(url);
            }
            if (view.wantsText) openField();
            // seule la page Workshop a le droit d'installer des addons
            if (next.compare(0, 18, "https://wbu.local/") == 0) { // jamais depuis une page web
                next.clear();
                pendingPost.clear();
            }
        }
    };

    // la page demandee est la : on la met dans l'onglet affiche
    auto arrive = [&](const Page &made, const std::string &target, bool keep, bool wentForward, bool restore) {
        if (keep && target != page.url) {
            history.push_back(page.url);
            if (!wentForward) ahead.clear();
        }
        scrolls[page.url] = scrollY;
        page = made;
        view.show(page);
        pageShown();
        startVideo = autoPlay && !restore && !videoUrl.empty(); // pas au retour en arriere
        scrollY = restore && scrolls.count(page.url) ? std::min(scrolls[page.url], view.maxScroll()) : 0;
        if (page.url.compare(0, 4, "http") == 0) {
            addHistory(page.url);
            rememberTitle(page.url, reader::title(page.html));
        }
        saveSession();
    };
    // reponse recue par le fil de chargement
    auto received = [&]() {
        std::shared_ptr<Fetch> f = pending;
        pending.reset();
        size_t at = 0;
        while (at < tabs.size() && tabs[at].id != f->tab) at++;
        size_t extra = 0;
        for (const auto &r : f->resources) extra += r.second.size();
        if (cacheSize + extra > MAX_CACHE) clearCache();
        for (const auto &r : f->resources) ::remember(r.first, r.second); // (une variable locale s'appelle aussi "remember")
        const Page made = finish(*f);
        const bool file = f->sink.queued || f->sink.saving;
        if (f->sink.queued) { // un son ou une video se lisent ici ; pour le reste on demande
            if (audio::isType(f->mime)) audioWanted = f->url;
            else if (f->mime.compare(0, 9, "video/mp4") == 0 || f->mime.compare(0, 15, "video/quicktime") == 0) next = "video:" + f->url;
            else {
                offerUrl = f->url;
                offerName = f->sink.original;
                offerJar = f->jar;
                offerSize = f->sink.length;
                offerSecret = privateMode;
            }
        }
        if (at >= tabs.size()) return; // onglet ferme entre-temps
        if (file) { // on reste sur la page ; un onglet encore vide montre les telechargements
            undo(*f);
            if (at == current && page.html.empty() && page.url.compare(0, 4, "http") == 0)
                arrive(Page{"downloads", ""}, "downloads", false, false, false);
            return;
        }
        if (at == current) {
            loadingBar(0.9); // il reste la mise en forme
            arrive(made, f->target, f->keep, f->forward, f->restoring);
            return;
        }
        Tab &t = tabs[at]; // arrivee dans un onglet en arriere-plan : mis en forme quand on y reviendra
        if (f->keep && f->target != t.page.url) {
            t.history.push_back(t.page.url);
            if (!f->forward) t.ahead.clear();
        }
        t.scrollY = f->restoring && t.scrolls.count(made.url) ? t.scrolls[made.url] : 0;
        t.page = made;
        t.title = reader::title(made.html);
        t.icon = iconRef(made);
        if (made.url.compare(0, 4, "http") == 0) {
            addHistory(made.url);
            rememberTitle(made.url, t.title);
        }
        saveSession();
    };
    remove((cookieFile().substr(0, cookieFile().rfind('/')) + "/private.txt").c_str()); // reste d'une session privee
    if (restoreTabs && !tabsFile.empty()) {
        const std::vector<std::string> saved = readLines(tabsFile);
        if (saved.size() >= 2) {
            const std::map<std::string, std::string> names = titles();
            tabs.clear();
            for (size_t i = 1; i < saved.size() && tabs.size() < MAX_TABS; i++) {
                Tab t;
                t.page = Page{saved[i], ""};
                t.id = ++tabCounter;
                const auto name = names.find(saved[i]);
                if (name != names.end()) t.title = name->second;
                if (saved[i].compare(0, 4, "http") == 0) t.icon = resolve(saved[i], "/favicon.ico");
                tabs.push_back(t);
            }
            current = std::min<size_t>(std::max(0, atoi(saved[0].c_str())), tabs.size() - 1);
            if (tabs[current].page.url != "accueil") {
                page = tabs[current].page;
                view.show(page);
                pageShown();
                next = page.url;
                remember = false;
            }
            // efface jusqu'au prochain chargement reussi : une page qui plante ne bloque pas les lancements
            writeLines(tabsFile, {});
        }
    }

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
                fingerY = dragY = ((int) (e.tfinger.y * 720) - strip);
                pointing = asym && page.url.compare(0, 4, "http") == 0 && panel.kind == PANEL_NONE && !menuOpen && inside(trackpad, fingerX, fingerY);
                lastX = fingerX;
                lastY = fingerY;
                dragged = false;
            } else if (e.type == SDL_FINGERMOTION) {
                int y = ((int) (e.tfinger.y * 720) - strip);
                const int x = e.tfinger.x * 1280;
                if (abs(y - fingerY) > 20 || (pointing && abs(x - fingerX) > 20)) dragged = true;
                if (pointing) {
                    if (dragged) { movePointer((x - lastX) * 3 / 2, (y - lastY) * 3 / 2); lastX = x; lastY = y; }
                    continue;
                }
                if (!view.choices.empty()) { // le doigt fait defiler la liste
                    if (abs(y - dragY) >= 60) { dropTop += (dragY - y) / 60; dragY = y; }
                    continue;
                }
                if (dragged && abs(y - dragY) >= 8) { scroll(dragY - y); dragY = y; }
            } else if (e.type == SDL_FINGERUP) {
                const int sx = (int) (e.tfinger.x * 1280) - fingerX, sy = (int) (((int) (e.tfinger.y * 720) - strip)) - fingerY;
                const bool swipe = touching;
                touching = false;
                if (swipe && !pointing && view.choices.empty() && abs(sx) > 300 && abs(sy) < 90 && fingerY >= 80 && !askUpdate && !(video::current && stage.full) && offerUrl.empty() && installFile.empty() && musicSetting >= 0) {
                    if (sx > 0) back(); // glissement horizontal : precedente ou suivante
                    else forward();
                } else if (!dragged) tap(e.tfinger.x * 1280, ((int) (e.tfinger.y * 720) - strip));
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
                if (!offerUrl.empty()) {
                    if (b == SDL_CONTROLLER_BUTTON_A) answerOffer(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) answerOffer(false);
                    continue;
                }
                if (!installFile.empty()) {
                    if (b == (installSure ? SDL_CONTROLLER_BUTTON_X : SDL_CONTROLLER_BUTTON_A)) answerInstall(true);
                    if (b == SDL_CONTROLLER_BUTTON_B) answerInstall(false);
                    continue;
                }
                int dx = b == SDL_CONTROLLER_BUTTON_DPAD_RIGHT ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_LEFT ? -1 : 0;
                int dy = b == SDL_CONTROLLER_BUTTON_DPAD_DOWN ? 1 : b == SDL_CONTROLLER_BUTTON_DPAD_UP ? -1 : 0;
                if (!qrUrl.empty()) { qrUrl.clear(); continue; }
                if (!view.choices.empty()) { // haut / bas : choisir, A : valider, B : fermer
                    const int count = view.choices.size();
                    if (b == SDL_CONTROLLER_BUTTON_B) view.closeChoices();
                    else if (b == SDL_CONTROLLER_BUTTON_A && !view.choices[dropAt].disabled) view.choose(view.choices[dropAt].index);
                    else if (dy || dx) {
                        const int step = dy ? dy : dx * DROP_ROWS;
                        int to = std::max(0, std::min(count - 1, dropAt + step));
                        while (view.choices[to].disabled && to + (step < 0 ? -1 : 1) >= 0 && to + (step < 0 ? -1 : 1) < count) to += step < 0 ? -1 : 1;
                        if (!view.choices[to].disabled) dropAt = to;
                        dropTop = std::max(std::min(dropTop, dropAt), dropAt - DROP_ROWS + 1);
                    }
                    continue;
                }
                if (video::current && stage.full) { // plein ecran : A pause, B reduit ou arrete, X garde
                    if (b == SDL_CONTROLLER_BUTTON_A) videoPause(!stage.paused);
                    if (b == SDL_CONTROLLER_BUTTON_B) { if (stage.box) videoFull(false); else stopVideo(); }
                    if (b == SDL_CONTROLLER_BUTTON_X && keepable()) {
                        keepFile(video::current->url, ".mp4");
                        stage.kept = true;
                        stage.savedAt = stage.touched = SDL_GetTicks();
                    }
                    continue;
                }
                if (panel.kind != PANEL_NONE && panelButton(b)) continue;
                if (ASYM_ENABLED && b == SDL_CONTROLLER_BUTTON_Y && !typing) { setAsym(!asym); continue; }
                if (b == SDL_CONTROLLER_BUTTON_A && pointerOn && ptrShown && SDL_GetTicks() - ptrShown < 5000 && !typing) {
                    ptrShown = SDL_GetTicks();
                    tap(ptrX, ptrY - strip);
                    continue;
                }
                if (b == SDL_CONTROLLER_BUTTON_A && asym && !menuOpen && page.url.compare(0, 4, "http") == 0) {
                    tap(trackpad.x + 1, trackpad.y + 1);
                    continue;
                }
                if (b == SDL_CONTROLLER_BUTTON_A && video::current) { videoPause(!stage.paused); continue; }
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
                        if (video::current) videoFull(!stage.full);
                        else if (!videoUrl.empty()) playVideo(videoUrl, false);
                    }
                }
            }
        }

        // Fin de saisie : OK (texte recu) ou clavier ferme
        if (typing && (!address.empty() || !SDL_IsScreenKeyboardShown(win))) {
            typing = false;
            SDL_StopTextInput();
            keyboardClosed = SDL_GetTicks();
            if (proxyEntry) { // texte vide : rien ne change
                if (!address.empty()) {
                    const std::string made = proxy::normalize(address);
                    if (made.empty()) proxyStatus = tr("Address not accepted", "Adresse refusée");
                    else {
                        { std::lock_guard<std::mutex> held(proxy::lock); proxy::address = made; }
                        proxyStatus = proxy::enabled ? tr("Saved. Test it to see the country.", "Enregistrée. Teste pour voir le pays.")
                                                     : tr("Saved. Turn the proxy on to use it.", "Enregistrée. Active le proxy pour t'en servir.");
                        clearCache();
                        saveSettings();
                    }
                }
                proxyEntry = false;
            } else if (renameEntry) { // texte vide : rien ne change
                if (!address.empty()) nameFavorite(renameUrl, address);
                renameEntry = false;
            } else if (keyEntry) { // texte vide : clavier ferme ou code efface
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
            } else if (findEntry) {
                if (!address.empty()) {
                    needle = address;
                    hits = view.search(needle);
                    hit = 0;
                    laidOut = view.maxScroll();
                    showHit(0);
                }
            } else if (!address.empty()) {
                // un simple mot qui ressemble a une page deja vue : on propose avant de chercher
                if (address.find_first_of(" ./:") == std::string::npos && address.size() > 1 && !suggestions(address, 1).empty()) panel = addressPanel(address);
                else next = toUrl(address);
            }
            findEntry = false;
            field = false;
        }

        // ZL ou ZR seul (au relachement) : onglet precedent ou suivant ; les deux : capture d'ecran
        if (pad) {
            static bool combo = false, lHeld = false;
            const bool l = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000,
                       r = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000;
            const bool both = l && r;
            if (both && !combo) shot = true;
            combo = both;
            if (both) triggerUsed = true;
            const bool free = !typing && !askUpdate && installFile.empty() && musicSetting >= 0 && next.empty();
            if (free && !triggerUsed && lHeld && !l && !r) switchTab(-1);
            if (free && !triggerUsed && rHeld && !r && !l) switchTab(1);
            lHeld = l;
            rHeld = r;
            if (!l && !r) triggerUsed = false;
        }

        // Defilement fluide avec le stick gauche
        if (pad && !typing && view.choices.empty()) {
            int axis = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_LEFTY);
            if (abs(axis) > 8000) scroll(axis / 1200);
            int fast = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
            if (asym && page.url.compare(0, 4, "http") == 0) { // stick droit : le pointeur
                const int across = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
                movePointer(abs(across) > 7000 ? across / 2200 : 0, abs(fast) > 7000 ? fast / 2200 : 0);
            } else if (pointerOn) { // stick droit : le pointeur ; pousser au bord fait defiler
                const int across = SDL_GameControllerGetAxis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
                const int dx = abs(across) > 7000 ? across / 2000 : 0, dy = abs(fast) > 7000 ? fast / 2000 : 0;
                if (dx || dy) {
                    ptrShown = SDL_GetTicks();
                    ptrX = std::max(0, std::min(1279, ptrX + dx));
                    if ((dy > 0 && ptrY + dy > 719) || (dy < 0 && ptrY + dy < strip + 82 && ptrY >= strip + 82 && scrollY > 0)) scroll(dy * 2);
                    else ptrY = std::max(0, std::min(719, ptrY + dy));
                }
            } else if (abs(fast) > 8000) scroll(fast / 300);
        }

        background();
        SDL_RenderSetViewport(ren, nullptr);
        strip = stripNow = STRIP;
        view.setStrip(strip);
        videoButton = {3, 83, 1274, 634 - strip};
        const bool web = page.url.compare(0, 4, "http") == 0, remote = asym && web;
        if (view.setFull(remote)) scroll(0);
        // image de la video de la page (tiree de la video, sinon celle du site)
        const bool card = !video::current && !videoUrl.empty() && videoUrl != closedPreview && !menuOpen;
        previewClose = {1180, 96, 84, 64};
        { // l'apercu prend la place du <video> de la page, quand elle en a un
            SDL_Rect box;
            litehtml::position element;
            if (card && web && view.videoBox(scrollY, box, element)) {
                videoButton = box;
                previewClose = {box.x + box.w - 92, box.y + 8, 84, 64};
            }
        }
        if (video::current) {
            video::Playback &v = *video::current;
            const Uint32 now = SDL_GetTicks();
            uploadVideo();
            if (!stage.started && v.phase == 1) {
                stage.started = true;
                js::videoState = {true, stage.paused, stage.full, v.position, v.duration};
                js::videoEvent("loadedmetadata");
                js::videoEvent("playing");
            }
            if (v.phase == 2) { // finie, ou impossible a lire
                const std::string error = v.error;
                stopVideo();
                js::videoEvent("ended");
                if (!error.empty()) {
                    notice = error;
                    noticeEnd = now + 4000;
                }
            } else {
                js::videoState = {true, stage.paused, stage.full, v.position, v.duration};
                if (stage.started && !stage.paused && now - stage.ticked > (js::bigStack ? 1000u : 250u)) {
                    stage.ticked = now;
                    js::videoEvent("timeupdate");
                }
            }
        }
        view.frozen = js::bigStack && video::current && stage.full;
        if (video::current && !stage.full) {
            SDL_Rect box;
            litehtml::position element;
            stage.box = web && view.videoBox(scrollY, box, element);
            stage.rect = stage.box ? box : SDL_Rect{192, 90, 896, 504};
            view.setHole(stage.box && box.h >= (int) (float) element.height - 2 && (float) element.height >= 70 ? &element : nullptr);
        } else view.setHole(nullptr);
        SDL_Texture *shown = nullptr;
        if (card) {
            const bool isMp4 = video::isFile(videoUrl) && videoUrl.find(".m3u8") == std::string::npos && videoUrl.find(".mpd") == std::string::npos;
            if (isMp4 && videoPoster.empty()) video::preview.update(videoUrl);
            shown = isMp4 && videoPoster.empty() ? video::preview.picture : nullptr;
            if (!shown && !videoPoster.empty()) shown = (SDL_Texture *) view.load_image(videoPoster, "", false);
        }
        if (panel.kind == PANEL_FIND && laidOut != view.maxScroll()) { // zoom ou fenetre changee
            laidOut = view.maxScroll();
            hits = view.search(needle);
            if (hit >= hits.size()) hit = 0;
        }
        auto highlight = [&]() {
            if (panel.kind != PANEL_FIND) return;
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            for (size_t i = 0; i < hits.size(); i++) {
                const SDL_Rect r = view.onScreen(hits[i], scrollY);
                if (r.y < VY || r.y > 720) continue;
                SDL_SetRenderDrawColor(ren, 255, i == hit ? 130 : 220, 0, i == hit ? 150 : 90);
                SDL_RenderFillRect(ren, &r);
            }
        };
        // Mode asymetrique : d'abord la tele (pas pendant la saisie, le clavier s'y dessinerait)
        if (asym && !typing) {
            useScreen(TV_DRAWING);
            background(); // le rendu de la page a change de cible
            if (remote) {
                view.paint(scrollY);
                highlight();
                if (card) videoCard({3, 3, 1274, 714}, shown);
                // le pointeur
                SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
                for (int i = 0; i < 26; i++) SDL_RenderDrawLine(ren, curX, curY + i, curX + i * 2 / 3 + 2, curY + i);
                SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
                for (int i = 3; i < 23; i++) SDL_RenderDrawLine(ren, curX + 2, curY + i, curX + i * 2 / 3, curY + i);
            } else {
                if (logo) {
                    const SDL_Rect big = {560, 220, 160, 160};
                    SDL_RenderCopy(ren, logo, nullptr, &big);
                }
                centered(tr("The menus are on the GamePad", "Les menus sont sur le GamePad"), {0, 420, 1280, 60}, INK);
            }
            if (shot) {
                notice = screenshot() ? tr("Screenshot saved", "Capture enregistrée") : tr("Screenshot failed", "Échec de la capture");
                noticeEnd = SDL_GetTicks() + 2000;
                shot = false;
            }
            SDL_RenderPresent(ren);
        }
        if (asym) {
            useScreen(GAMEPAD_ONLY_SCREEN);
            background();
        }
        if (!typing && next.empty()) {
            std::string url = view.update();
            videoAsked();
            if (pending) url.clear(); // un script ne remplace pas la page qu'on est en train de charger
            static Uint32 lastScripted = 0; // pas de redirections en boucle
            if (!url.empty() && url != page.url && SDL_GetTicks() - lastScripted > 2000) {
                next = url;
                lastScripted = SDL_GetTicks();
            }
        }
        const SDL_Rect below = {0, strip, 1280, 720 - strip};
        if (strip) SDL_RenderSetViewport(ren, &below);
        const SDL_Rect pageArea = {0, 80, 1280, 640 - strip};
        const bool inPage = video::current && !stage.full && stage.box;
        if (inPage) { // la video d'abord : la page, percee a cet endroit, se dessine par-dessus
            SDL_RenderSetClipRect(ren, &pageArea);
            drawPicture(stage.rect);
            SDL_RenderSetClipRect(ren, nullptr);
        }
        if (!remote) view.paint(scrollY); // apres le decalage : la page doit etre la ou le doigt la cherche
        const int depth = view.maxScroll();
        if (remote) { // telecommande a la place de la page
            glossy(trackpad, false);
            centered(fit(reader::title(page.html), 60), {trackpad.x, trackpad.y + 30, trackpad.w, 40}, BLUE);
            centered(tr("Slide to move the pointer on the TV, touch to click", "Glisse pour bouger le pointeur sur la télé, touche pour cliquer"), {trackpad.x, 360, trackpad.w, 40}, INK);
            centered(tr("Left stick: scroll. Right stick: pointer. A: click.", "Stick gauche : défiler. Stick droit : pointeur. A : cliquer."), {trackpad.x, 410, trackpad.w, 40}, INK);
            for (const Widget &it : remoteButtons(!videoUrl.empty())) { glossy(it.r, false); centered(it.label, it.r, INK); }
        }
        if (!remote && depth > 0 && !widgetPage(page.url)) { // barre de defilement
            const int seen = (int) ((640 - strip) / zoom), thumb = std::max(40, (640 - strip) * seen / (seen + depth));
            const SDL_Rect bar = {1270, 80 + (640 - strip - thumb) * std::min(scrollY, depth) / depth, 8, thumb};
            SDL_SetRenderDrawColor(ren, 120, 135, 155, 255);
            SDL_RenderFillRect(ren, &bar);
        }
        if (widgetPage(page.url)) {
            int x0 = menuOpen ? 300 : 0, w0 = menuOpen ? 980 : 1280;
            grad({x0, 80, w0, 640}, {244, 251, 255, 255}, {200, 230, 250, 255}, 0);
            for (const Widget &it : widgets(page.url, x0, w0, scrollY)) {
                if (it.r.y > 720 || it.r.y + it.r.h < 0) continue; // hors de l'ecran
                if (it.kind == 0) { text(it.label, it.r.x, it.r.y + 4, INK); continue; }
                if (it.kind == 4) { // avancement
                    const SDL_Rect filled = {it.r.x, it.r.y, (int) (it.r.w * atof(it.label.c_str())), it.r.h};
                    SDL_SetRenderDrawColor(ren, 205, 225, 245, 255);
                    SDL_RenderFillRect(ren, &it.r);
                    SDL_SetRenderDrawColor(ren, 40, 170, 90, 255);
                    SDL_RenderFillRect(ren, &filled);
                    continue;
                }
                glossy(it.r, it.kind == 2);
                centered(fitWidth(it.label, it.r.w - 16), it.r, INK);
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
        if (privateMode) {
            const SDL_Rect tint = {addressBar.x + 4, addressBar.y + 4, addressBar.w - 8, addressBar.h - 8};
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ren, 110, 60, 170, 70);
            SDL_RenderFillRect(ren, &tint);
            text(tr("Private", "Privé"), addressBar.x + addressBar.w - 90, addressBar.y + 15, {110, 40, 170, 255});
        }
        const std::string shownUrl = loadingHere() ? pending->target : page.url;
        if (!cleared && shownUrl.compare(0, 4, "http") == 0) {
            // cadenas ferme et vert en https (certificat verifie), ouvert et rouge sinon
            const bool safe = shownUrl.compare(0, 8, "https://") == 0;
            const int x = addressBar.x + 14, y = addressBar.y + addressBar.h / 2;
            if (safe) SDL_SetRenderDrawColor(ren, 30, 140, 70, 255);
            else SDL_SetRenderDrawColor(ren, 205, 60, 60, 255);
            const SDL_Rect body = {x, y - 2, 18, 14};
            SDL_RenderFillRect(ren, &body);
            thick(x + 4, y - 3, x + 4, y - 10);
            thick(x + 4, y - 10, x + 13, y - 10);
            if (safe) thick(x + 13, y - 10, x + 13, y - 3);
            text(shownUrl.substr(0, privateMode ? 23 : 28), addressBar.x + 42, addressBar.y + 15, INK);
        }
        if (proxy::active()) text("proxy", addressBar.x + addressBar.w - 78, addressBar.y + (privateMode ? 34 : 15), {30, 140, 70, 255});
        char date[16] = "";
        time_t now = time(nullptr);
        if (tm *local = localtime(&now)) strftime(date, sizeof date, "%d/%m/%Y", local);
        // mini-version (b0.042-5) : "TEST" en rouge a la place de la date
        if (strchr(APP_VERSION, '-')) centered("TEST", {1080, 8, 196, 32}, {220, 30, 30, 255});
        else centered(date, {1080, 8, 196, 32}, BLUE);
        centered("Ver. " APP_VERSION, {1080, 42, 196, 32}, BLUE);
        if (downloading >= 0) { // fine ligne verte : un telechargement avance
            const SDL_Rect done = {0, 77, std::max(24, (int) (1280 * downloading)), 3};
            SDL_SetRenderDrawColor(ren, 40, 170, 90, 255);
            SDL_RenderFillRect(ren, &done);
        }
        if (loadingHere()) { // barre bleue : la page arrive
            const double waited = std::min(1.0, (SDL_GetTicks() - loadingSince) / 8000.0);
            const double part = 0.08 + 0.8 * std::max<double>(pending->progress, 0.5 * waited);
            const SDL_Rect track = {0, 80, 1280, 5}, done = {0, 80, (int) (1280 * std::min(1.0, part)), 5};
            SDL_SetRenderDrawColor(ren, 205, 225, 245, 255);
            SDL_RenderFillRect(ren, &track);
            SDL_SetRenderDrawColor(ren, 20, 120, 235, 255);
            SDL_RenderFillRect(ren, &done);
        }
        if (video::current && !stage.full) {
            SDL_RenderSetClipRect(ren, &pageArea);
            if (!stage.box) drawPicture(stage.rect); // la page n'a pas de cadre : la video flotte devant
            drawVideoControls(stage.rect);
            SDL_RenderSetClipRect(ren, nullptr);
        }
        // apercu plein ecran
        if (card && !remote) {
            videoCard(videoButton, shown);
            glossy(previewClose, false);
            centered("X", previewClose, INK);
        }
        if (menuOpen) {
            grad({0, 80, 300, 640}, {240, 250, 255, 255}, {170, 215, 245, 255}, 0);
            const char *names[] = {tr("Home", "Accueil"), tr("Favorites", "Favoris"), tr("History", "Historique"),
                privateMode ? tr("Leave private", "Quitter le privé") : tr("Private browsing", "Navigation privée"), tr("Tools  >", "Outils  >"),
                "Add-ons", tr("Downloads", "Téléchargements"), tr("Settings", "Paramètres"), tr("Controls", "Commandes"), tr("Credits", "Crédits")};
            for (size_t i = 0; i < menu.size(); i++) menu[i].label = names[i];
            if (downloading > 0) menu[6].label += " " + std::to_string((int) (downloading * 100)) + " %";
            for (const Button &b : menu) { glossy(b.r, false); centered(b.label, b.r, INK); }
        }
        if (!remote) highlight();
        drawPanel(panel);
        if (!qrUrl.empty()) drawQr(qrUrl);
        if (strip) { // barre des onglets, au-dessus de tout le reste
            SDL_RenderSetViewport(ren, nullptr);
            grad({0, 0, 1280, STRIP}, {150, 190, 225, 255}, {185, 215, 240, 255}, 0);
            const int n = tabs.size();
            for (int i = 0; i < n; i++) {
                const StripPlace at = stripPlace(i, n);
                const bool mine = i == (int) current;
                glossy(at.tab, mine);
                const std::string &ref = mine ? curIcon : tabs[i].icon;
                SDL_Texture *icon = iconOf(ref);
                const SDL_Rect mark = {at.tab.x + 10, at.tab.y + (at.tab.h - 24) / 2, 24, 24};
                if (icon) SDL_RenderCopy(ren, icon, nullptr, &mark);
                // titre centre entre l'icone et la croix
                const int left = icon ? 40 : 8;
                const SDL_Rect place = {at.tab.x + left, at.tab.y, at.tab.w - left - (n > 1 ? 52 : 8), at.tab.h};
                const bool busy = pending && pending->tab == tabs[i].id;
                centered(fitWidth(busy ? std::string(tr("Loading...", "Chargement...")) : tabName(mine ? curTitle : tabs[i].title, mine ? page.url : tabs[i].page.url), place.w - 4), place, INK);
                if (n > 1) { // le dernier onglet ne se ferme pas
                    const int cx = at.close.x + at.close.w / 2, cy = at.close.y + at.close.h / 2;
                    const SDL_Rect dot = {cx - 17, cy - 17, 34, 34};
                    SDL_SetRenderDrawColor(ren, 205, 60, 60, 255);
                    SDL_RenderFillRect(ren, &dot);
                    SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
                    thick(cx - 9, cy - 9, cx + 9, cy + 9);
                    thick(cx - 9, cy + 9, cx + 9, cy - 9);
                }
            }
            if (n < (int) MAX_TABS) {
                glossy(stripPlus(n), false);
                centered("+", stripPlus(n), INK);
            }
            SDL_RenderSetViewport(ren, &below);
        }
        if (view.choices.empty()) dropOpen = false;
        else { // liste deroulante d'un site, par-dessus tout
            const int count = view.choices.size();
            if (!dropOpen) { // elle vient de s'ouvrir : sur le choix actuel
                dropOpen = true;
                dropAt = 0;
                for (int i = 0; i < count; i++)
                    if (view.choices[i].selected) dropAt = i;
                dropTop = dropAt - DROP_ROWS / 2;
            }
            dropTop = std::max(0, std::min(dropTop, count - DROP_ROWS));
            if (strip) SDL_RenderSetViewport(ren, nullptr);
            const DropBox box = dropBox(count, dropTop);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 110);
            const SDL_Rect veil = {0, 0, 1280, 720};
            SDL_RenderFillRect(ren, &veil);
            grad(box.frame, {240, 250, 255, 255}, {170, 215, 245, 255}, 12);
            if (box.more) {
                glossy(box.up, false);
                centered(box.first > 0 ? "^  ^  ^" : "-", box.up, INK);
                glossy(box.down, false);
                centered(box.first + box.rows < count ? "v  v  v" : "-", box.down, INK);
            }
            for (int i = 0; i < box.rows; i++) {
                const View::Choice &c = view.choices[box.first + i];
                const SDL_Rect r = box.row(i);
                if (!c.group) glossy(r, box.first + i == dropAt);
                const std::string label = fitWidth(c.selected ? "> " + c.label : c.label, r.w - 40);
                if (c.group) text(label, r.x + 8, r.y + 12, BLUE);
                else centered(label, r, c.disabled ? SDL_Color{130, 135, 145, 255} : INK);
            }
            if (strip) SDL_RenderSetViewport(ren, &below);
        }
        if (shot) {
            notice = screenshot() ? tr("Screenshot saved", "Capture enregistrée") : tr("Screenshot failed", "Échec de la capture");
            noticeEnd = SDL_GetTicks() + 2000;
            shot = false;
        } else if (SDL_GetTicks() < noticeEnd) {
            const int low = (audio::state ? 530 : 600) - strip; // au-dessus du lecteur
            glossy({190, low, 900, 70}, true);
            centered(notice, {190, low, 900, 70}, INK);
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
        if (!offerUrl.empty()) {
            grad({0, 80, 1280, 640}, {20, 40, 70, 180}, {20, 40, 70, 180}, 0);
            grad({240, 190, 800, 330}, {245, 252, 255, 255}, {180, 220, 248, 255}, 28);
            centered(tr("A file is offered. Download it?", "Un fichier est proposé. Le télécharger ?"), {240, 215, 800, 50}, INK);
            centered(fit(offerName, 55), {240, 275, 800, 40}, BLUE);
            centered((offerSize > 0 ? megabytes(offerSize) + tr(" MB  -  ", " Mo  -  ") : std::string()) + fit(hostOf(offerUrl), 40), {240, 325, 800, 40}, INK);
            glossy(yesButton, false);
            centered(tr("Yes (A)", "Oui (A)"), yesButton, INK);
            glossy(noButton, false);
            centered(tr("No (B)", "Non (B)"), noButton, INK);
        }
        if (!installFile.empty()) {
            struct stat st;
            const bool zip = !installZip.empty(), danger = risky();
            bool exists = !zip && stat(appPath(installName).c_str(), &st) == 0;
            const std::string question = std::string(tr("Install from this zip: ", "Installer depuis ce zip : ")) + std::to_string(installZip.size()) +
                                         tr(" file(s)?", " fichier(s) ?");
            const char *title = zip ? question.c_str()
                              : isSetup(installName) ? tr("This is an Aroma startup module. Install it?", "C'est un module de démarrage d'Aroma. L'installer ?")
                              : isPlugin(installName) ? tr("This is an Aroma plugin. Install it?", "C'est un plugin Aroma. L'installer ?")
                              : isModule(installName) ? tr("This is an Aroma module. Install it?", "C'est un module Aroma. L'installer ?")
                              : tr("This is a homebrew app. Install it?", "C'est une application homebrew. L'installer ?");
            grad({0, 80, 1280, 640}, {20, 40, 70, 180}, {20, 40, 70, 180}, 0);
            grad({140, 160, 1000, 360}, {245, 252, 255, 255}, installSure ? SDL_Color{255, 205, 150, 255} : SDL_Color{180, 220, 248, 255}, 28);
            centered(installSure ? tr("Are you really sure?", "Es-tu vraiment sûr ?") : title, {140, 180, 1000, 50}, INK);
            centered(installName.substr(0, 50), {140, 235, 1000, 40}, BLUE);
            if (installSure) {
                centered(tr("A bad file can stop the console from starting.", "Un mauvais fichier peut empêcher la console de démarrer."), {140, 290, 1000, 40}, INK);
                centered(tr("To fix it: delete it from the SD card on a PC.", "Pour réparer : supprime-le de la carte SD sur un PC."), {140, 335, 1000, 40}, INK);
            } else if (zip) {
                const size_t shown = installZip.size() > 3 ? 2 : installZip.size();
                for (size_t i = 0; i < shown; i++) {
                    std::string target = installZip[i].target;
                    if (target.size() > 64) target = "..." + target.substr(target.size() - 61);
                    centered(target, {140, 278 + (int) i * 36, 1000, 36}, INK);
                }
                if (shown < installZip.size())
                    centered("+ " + std::to_string(installZip.size() - shown) + tr(" more", " autres"), {140, 350, 1000, 36}, INK);
                if (installReplaced)
                    centered(std::to_string(installReplaced) + tr(" already there: will be replaced", " déjà présents : seront remplacés"), {140, 482, 1000, 34}, INK);
            } else {
                centered(exists ? tr("It will replace the installed one.", "Il remplacera celui déjà installé.")
                                : tr("Only install files you trust.", "N'installe que des fichiers de confiance."), {140, 300, 1000, 40}, INK);
                if (danger) centered(tr("Active after restarting the console.", "Actif après un redémarrage de la console."), {140, 345, 1000, 40}, INK);
            }
            // 2e fenetre : "Oui" passe a droite
            SDL_Rect yes = installSure ? noButton : yesButton, no = installSure ? yesButton : noButton;
            glossy(yes, false);
            centered(installSure ? tr("Install (X)", "Installer (X)") : tr("Yes (A)", "Oui (A)"), yes, INK);
            glossy(no, false);
            centered(installSure ? tr("Cancel (B)", "Annuler (B)") : tr("No (B)", "Non (B)"), no, INK);
        }
        downloading = -1;
        for (const dl::Job &j : downloadQueue.snapshot())
            if (j.state == dl::ACTIVE) downloading = j.total > 0 ? std::min(1.0, (double) j.done / j.total) : 0;
        if ((video::current != nullptr) != dimOff) { // l'ecran ne s'assombrit pas pendant une video
            dimOff = video::current != nullptr;
            if (dimOff) { IMIsDimEnabled(&dimBefore); IMDisableDim(); }
            else if (dimBefore) IMEnableDim();
        }
        if ((downloading >= 0 || video::current) != keptAwake) {
            keptAwake = downloading >= 0 || video::current;
            if (keptAwake) { IMIsAPDEnabled(&sleepBefore); IMDisableAPD(); }
            else if (sleepBefore) IMEnableAPD();
        }
        if (!downloadNotice.empty()) {
            notice.swap(downloadNotice);
            downloadNotice.clear();
            noticeEnd = SDL_GetTicks() + 3000;
        }
        for (const dl::Job &j : downloadQueue.takeEnded()) {
            const bool ok = j.state == dl::DONE;
            if (!j.secret) logLine("download " + j.name + (ok ? " ok" : " failed"));
            filesDirty = true;
            notice = std::string(ok ? tr("Downloaded: ", "Téléchargé : ") : tr("Download failed: ", "Échec du téléchargement : ")) + j.name;
            noticeEnd = SDL_GetTicks() + 4000;
            if (ok && isApp("x/" + j.original) && installFile.empty()) { // application : on propose de l'installer
                installFile = downloadDir() + "/" + j.name;
                installName = j.original;
            } else if (ok && useGithub() && installFile.empty() && gh::endsWith(j.original, ".zip") &&
                       (j.url.compare(0, 19, "https://github.com/") == 0 || j.url.find(".githubusercontent.com/") != std::string::npos))
                askZip(downloadDir() + "/" + j.name, j.original);
        }
        update::poll();
        // la question attend que les autres fenetres et le clavier soient fermes
        if (autoMode == 2 && update::state != 1 && update::state != 4 && update::available.empty() &&
            SDL_GetTicks() - lastCheck >= 5 * 60 * 1000) {
            lastCheck = SDL_GetTicks();
            periodic = true;
            update::check(false);
        }
        askUpdate = !update::available.empty() && musicSetting >= 0 && installFile.empty() && offerUrl.empty() && !typing;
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
        if (speaker && !audio::busy() && !video::current) { // la musique attend tant qu'un son est en cours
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
        // SDL recalcule la position du doigt d'apres la zone de dessin : elle doit couvrir tout l'ecran quand on lit les touches
        SDL_RenderSetViewport(ren, nullptr);
        if (audio::state) drawPlayer();
        if (video::current && stage.full) {
            drawPicture({0, 0, 1280, 720});
            drawVideoControls({0, 0, 1280, 720});
        }
        if (pointerOn && ptrShown && SDL_GetTicks() - ptrShown < 5000) { // le pointeur, par-dessus tout
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 255);
            for (int i = 0; i < 28; i++) SDL_RenderDrawLine(ren, ptrX, ptrY + i, ptrX + i * 2 / 3 + 2, ptrY + i);
            SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
            for (int i = 3; i < 25; i++) SDL_RenderDrawLine(ren, ptrX + 2, ptrY + i, ptrX + i * 2 / 3, ptrY + i);
        }
        if (installBusy) { // le deballage bloque l'affichage : on previent d'abord
            grad({240, 280, 800, 140}, {245, 252, 255, 255}, {180, 220, 248, 255}, 28);
            centered(tr("Installing... do not turn off the console", "Installation... n'éteins pas la console"), {240, 320, 800, 50}, INK);
        }
        SDL_RenderPresent(ren);
        if (installBusy) {
            const bool ok = WHBMountSdCard() && gh::install(installFile, installZip, WHBGetSdCardMountPath());
            logLine(std::string("zip install ") + (ok ? "ok" : "failed"));
            notice = ok ? std::to_string(installZip.size()) + tr(" file(s) installed", " fichier(s) installé(s)") +
                              (risky() ? tr(": restart the console", " : redémarre la console") : "")
                        : std::string(tr("Install failed", "Installation impossible"));
            noticeEnd = SDL_GetTicks() + 5000;
            installBusy = installSure = false;
            installFile.clear();
            installZip.clear();
            filesDirty = true;
        }

        // on laisse d'abord le clavier se retirer de l'ecran : le chargement bloque l'affichage
        Uint32 closing = SDL_GetTicks() - keyboardClosed;
        bool keyboardGone = !keyboardClosed || closing > 1500 || (closing > 500 && !SDL_IsScreenKeyboardShown(win));
        // lecture automatique : apres un premier affichage de la page
        if (startVideo && next.empty() && keyboardGone && !askUpdate && installFile.empty() && musicSetting >= 0) {
            startVideo = false;
            if (!videoUrl.empty()) playVideo(videoUrl, false);
        }
        if (keyboardGone && (next.compare(0, 6, "video:") == 0 || video::isFile(next))) {
            keyboardClosed = 0;
            playVideo(next.compare(0, 6, "video:") == 0 ? next.substr(6) : next, true);
            next.clear();
            restoring = false;
            remember = true;
            goingForward = backing = forwarding = false;
        }
        // un son : lu dans le navigateur, sans quitter la page
        if (keyboardGone && !next.empty() && (next.compare(0, 6, "audio:") == 0 || next.find("#wiiu-audio") != std::string::npos ||
                                              (next.compare(0, 4, "http") == 0 && audio::isName(next)))) {
            keyboardClosed = 0;
            audioWanted = next.compare(0, 6, "audio:") == 0 ? next.substr(6) : next.substr(0, next.find("#wiiu-audio"));
            next.clear();
            restoring = false;
            remember = true;
            goingForward = backing = forwarding = false;
        }
        if (!audioWanted.empty()) {
            stopVideo();
            audio::start(audioWanted, cookieFile());
            audioWanted.clear();
        }
        if (!next.empty() && keyboardGone) {
            keyboardClosed = 0;
            const bool web = next.compare(0, 4, "http") == 0 && next.find("wbu.local") == std::string::npos && !blocked(direct(next));
            if (web || loadingHere()) cancelLoad(); // un seul chargement a la fois
            const std::string target = next;
            next.clear();
            if (web) { // dans le fil de chargement : la page actuelle reste utilisable
                auto f = std::make_shared<Fetch>();
                f->target = target;
                f->url = direct(target);
                if (useGithub()) f->url = gh::direct(f->url);
                const std::string clip = mse::trial ? youtubeId(f->url) : "";
                if (!clip.empty()) { // le lecteur integre officiel de YouTube, en disant qui l'affiche
                    f->url = "https://www.youtube.com/embed/" + clip + "?autoplay=1";
                    f->referer = mse::APP_PAGE;
                    pendingPost.clear(); // rien d'un formulaire ne part vers le lecteur
                }
                f->visit = f->background = true;
                f->post = takePost(target);
                f->jar = cookieFile();
                for (const auto &c : cache) f->known.insert(c.first);
                f->tab = tabs[current].id;
                f->keep = remember;
                f->forward = goingForward;
                f->restoring = restoring;
                f->wasBack = backing;
                f->wasForward = forwarding;
                pending = f;
                loadingSince = SDL_GetTicks();
                if (!privateMode) logLine("page " + target.substr(0, target.find('?')));
                std::lock_guard<std::mutex> held(loadLock);
                loadSlot = f;
            } else { // page de l'application : tout de suite
                const Page made = navigate(target);
                if (!installFile.empty()) SDL_FlushEvents(SDL_CONTROLLERAXISMOTION, SDL_FINGERMOTION);
                arrive(made, target, remember, goingForward, restoring);
            }
            remember = true;
            goingForward = restoring = backing = forwarding = false;
        }
        if (pending && pending->done && !typing) received();
    }

    video::preview.reset();
    saveSession();
    audio::stop();
    stopVideo();
    stopDownloads();
    js::stop();
    threads::reap(true); // avant curl_global_cleanup
    if (keptAwake && sleepBefore) IMEnableAPD();
    if (dimOff && dimBefore) IMEnableDim();
    if (privateMode) remove(cookieFile().c_str());
    if (speaker) SDL_CloseAudioDevice(speaker);
    SDL_FreeWAV(song);
    curl_global_cleanup();
    TTF_CloseFont(font);
    TTF_Quit();
    SDL_DestroyRenderer(ren);
    SDL_DestroyWindow(win);
    SDL_Quit();
    netmem::stop();
    return 0;
}
