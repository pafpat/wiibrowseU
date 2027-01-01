// Regles de securite du web pour les scripts : origine, requetes entre sites, cookies.
// Aucune dependance a la console : teste sur PC par tests/web-test.cpp.
#include <cstdio>
#include <curl/curl.h>
#include <mutex>
#include <string>
#include <vector>
#include "proxy.h"

namespace web {

static std::string part(CURLU *u, CURLUPart what, unsigned flags = 0) {
    char *p = nullptr;
    std::string out;
    if (!curl_url_get(u, what, &p, flags) && p) out = p;
    curl_free(p);
    return out;
}

// "https://hote:443" en minuscules ; "null" pour tout ce qui n'est pas une page web
static std::string origin(const std::string &url) {
    std::string out = "null";
    CURLU *u = curl_url();
    if (u && !curl_url_set(u, CURLUPART_URL, url.c_str(), 0)) {
        const std::string scheme = part(u, CURLUPART_SCHEME), host = part(u, CURLUPART_HOST),
                          port = part(u, CURLUPART_PORT, CURLU_DEFAULT_PORT);
        if ((scheme == "http" || scheme == "https") && !host.empty()) out = scheme + "://" + host + ":" + port;
        for (char &c : out) c = tolower((unsigned char) c);
    }
    curl_url_cleanup(u);
    return out;
}

// La valeur de l'en-tete "Origin" ne porte pas le port habituel
static std::string header(const std::string &from) {
    const bool https = from.compare(0, 6, "https:") == 0;
    const std::string usual = https ? ":443" : ":80";
    if (from.size() > usual.size() && from.compare(from.size() - usual.size(), usual.size(), usual) == 0)
        return from.substr(0, from.size() - usual.size());
    return from;
}

static size_t collect(char *data, size_t size, size_t n, void *user) {
    std::string *out = static_cast<std::string *>(user);
    if (out->size() + size * n > 2 * 1024 * 1024) return 0;
    out->append(data, size * n);
    return size * n;
}

// Ecrit les cookies de curl dans le fichier. curl ne doit pas le faire lui-meme (CURLOPT_COOKIEJAR) : il vide
// le fichier puis renomme un fichier temporaire par-dessus, ce que la Wii U refuse, et tout etait perdu.
// Rien a ecrire (liste vide) : le fichier est laisse tel quel.
// Le fichier de cookies est partage avec le fil qui charge les pages : tenir ce verrou pour le lire ou l'ecrire
static std::mutex cookieLock;
static std::vector<std::string> cookieLines(CURL *c) {
    std::vector<std::string> out;
    curl_slist *list = nullptr;
    if (curl_easy_getinfo(c, CURLINFO_COOKIELIST, &list) != CURLE_OK) return out;
    for (curl_slist *l = list; l; l = l->next) out.push_back(l->data);
    curl_slist_free_all(list);
    return out;
}
static void writeCookies(const std::vector<std::string> &lines, const std::string &file) {
    if (file.empty() || lines.empty()) return;
    std::lock_guard<std::mutex> held(cookieLock);
    if (FILE *f = fopen(file.c_str(), "w")) {
        fputs("# Netscape HTTP Cookie File\n", f);
        for (const std::string &l : lines) fprintf(f, "%s\n", l.c_str());
        fclose(f);
    }
}
static void saveCookies(CURL *c, const std::string &file) { writeCookies(cookieLines(c), file); }

// Methode et corps d'une requete de script, puis code et type de la reponse. Vers un autre site, seuls sortent
// GET, HEAD et les envois "simples" (ceux qu'un formulaire ferait), sans cookies ni en-tetes ajoutes : le reste
// demanderait une verification prealable qui n'est pas faite.
struct Request {
    std::string method = "GET", body, type, answerType;
    std::vector<std::string> headers; // "Nom: valeur", vers le site de la page seulement
    long status = 0;
};

// Requete d'un script (fetch, XMLHttpRequest), avec la regle des navigateurs : les cookies ne
// partent que vers le site de la page, et la reponse d'un autre site n'est lisible que s'il l'autorise
// (Access-Control-Allow-Origin). Les redirections sont suivies une a une pour appliquer la regle a chacune.
static bool fetch(const std::string &page, std::string url, const std::string &jar, const std::string &ca,
                  const std::string &agent, std::string &out, Request *request = nullptr) {
    std::string method = request ? request->method : "GET";
    const std::string from = origin(page);
    bool foreign = false; // une fois sorti du site, plus de cookies jusqu'a la fin
    for (int hop = 0; hop < 6; hop++) {
        const std::string to = origin(url);
        if (to == "null") return false;
        if (to != from || from == "null") foreign = true;
        const bool reads = method == "GET" || method == "HEAD";
        const std::string kind = request ? request->type.substr(0, request->type.find(';')) : "";
        const bool simple = method == "POST" && (kind.empty() || kind == "text/plain" || kind == "application/x-www-form-urlencoded" || kind == "multipart/form-data");
        if (foreign && !reads && !simple) return false;
        CURL *c = curl_easy_init();
        if (c) proxy::apply(c);
        if (!c) return false;
        out.clear();
        curl_slist *headers = nullptr;
        curl_easy_setopt(c, CURLOPT_URL, url.c_str());
        if (!ca.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, ca.c_str());
        curl_easy_setopt(c, CURLOPT_USERAGENT, agent.c_str());
        curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
        curl_easy_setopt(c, CURLOPT_TIMEOUT, 15L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, collect);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
        if (method == "HEAD") curl_easy_setopt(c, CURLOPT_NOBODY, 1L);
        else if (!reads) {
            curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long) request->body.size());
            curl_easy_setopt(c, CURLOPT_COPYPOSTFIELDS, request->body.c_str());
            if (method != "POST") curl_easy_setopt(c, CURLOPT_CUSTOMREQUEST, method.c_str());
            headers = curl_slist_append(headers, ("Content-Type: " + request->type).c_str());
        }
        if (foreign || !reads) headers = curl_slist_append(headers, ("Origin: " + header(from)).c_str());
        if (!foreign && request)
            for (const std::string &h : request->headers) headers = curl_slist_append(headers, h.c_str());
        if (from != "null") curl_easy_setopt(c, CURLOPT_REFERER, (header(from) + "/").c_str());
        if (headers) curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
        if (!foreign && !jar.empty()) {
            curl_easy_setopt(c, CURLOPT_COOKIEFILE, jar.c_str());
        }
        const bool sent = curl_easy_perform(c) == CURLE_OK;
        long code = 0;
        curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
        char *next = nullptr;
        curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &next);
        const std::string location = sent && code >= 300 && code < 400 && next ? next : "";
        bool allowed = !foreign;
        curl_header *h = nullptr;
        if (foreign && curl_easy_header(c, "Access-Control-Allow-Origin", 0, CURLH_HEADER, -1, &h) == CURLHE_OK)
            allowed = std::string(h->value) == "*" || std::string(h->value) == header(from);
        if (request) {
            char *kind = nullptr;
            curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &kind);
            request->answerType = kind ? kind : "";
            request->status = code;
        }
        if (code >= 301 && code <= 303 && method != "HEAD") method = "GET"; // comme les navigateurs
        if (!foreign && !jar.empty()) saveCookies(c, jar); // les cookies recus du site de la page
        curl_easy_cleanup(c);
        curl_slist_free_all(headers);
        if (!sent) break;
        if (location.empty()) {
            if (allowed) return true;
            break;
        }
        url = location;
    }
    out.clear();
    return false;
}

struct Cookie { std::string domain, path = "/", name, value; bool secure = false; long long expires = 2147483647; };

static std::string lower(std::string s) {
    for (char &c : s) c = tolower((unsigned char) c);
    return s;
}
static std::string trim(const std::string &s) {
    const size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? "" : s.substr(a, b - a + 1);
}
// "domain" est l'hote lui-meme ou un de ses parents
static bool domainMatch(std::string domain, const std::string &host) {
    if (!domain.empty() && domain[0] == '.') domain.erase(0, 1);
    return host == domain || (host.size() > domain.size() &&
        host.compare(host.size() - domain.size() - 1, std::string::npos, "." + domain) == 0);
}
static bool pathMatch(const std::string &cookie, const std::string &path) {
    return path.compare(0, cookie.size(), cookie) == 0 &&
           (path.size() == cookie.size() || (!cookie.empty() && cookie.back() == '/') || path[cookie.size()] == '/');
}

// Lit ce qu'un script ecrit dans document.cookie. false : refuse.
static bool parseCookie(const std::string &text, const std::string &host, bool https, long long now, Cookie &out) {
    size_t at = text.find(';');
    const std::string pair = text.substr(0, at);
    const size_t eq = pair.find('=');
    if (eq == std::string::npos || host.empty()) return false;
    out.name = trim(pair.substr(0, eq));
    out.value = trim(pair.substr(eq + 1));
    out.domain = host;
    while (at != std::string::npos) {
        const size_t end = text.find(';', ++at);
        const std::string item = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
        at = end;
        const size_t cut = item.find('=');
        const std::string key = lower(trim(item.substr(0, cut)));
        const std::string value = cut == std::string::npos ? "" : trim(item.substr(cut + 1));
        if (key == "secure") out.secure = true;
        else if (key == "path" && !value.empty() && value[0] == '/') out.path = value;
        else if (key == "max-age") out.expires = atoll(value.c_str()) > 0 ? now + atoll(value.c_str()) : 0;
        else if (key == "expires" && lower(value).find("1970") != std::string::npos) out.expires = 0;
        else if (key == "domain" && !value.empty()) {
            std::string domain = lower(value[0] == '.' ? value.substr(1) : value);
            if (domain == host) continue;
            // un domaine parent seulement, et jamais une extension seule (".com")
            if (domain.find('.') == std::string::npos || !domainMatch(domain, host)) return false;
            out.domain = "." + domain;
        }
    }
    if (out.secure && !https) return false;
    const std::string bad = "\t\r\n";
    return out.name.find_first_of(bad) == std::string::npos && out.value.find_first_of(bad) == std::string::npos &&
           out.path.find_first_of(bad) == std::string::npos && out.domain.find_first_of(bad) == std::string::npos;
}
}
