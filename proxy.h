// Serveur proxy choisi par l'utilisateur : toute connexion de wwwiiu passe par lui (sauf les mises a jour).
// S'il ne repond pas, la connexion echoue : jamais de repli en direct.
#pragma once
#include <curl/curl.h>
#include <mutex>
#include <string>

namespace proxy {

static std::mutex lock; // l'adresse est lue par les fils de chargement, de telechargement, de video...
static std::string address;
static bool enabled = false;

// Adresse saisie -> forme complete ; "" si elle n'est pas acceptable
static std::string normalize(std::string s) {
    while (!s.empty() && (s.back() == ' ' || s.back() == '/')) s.pop_back();
    while (!s.empty() && s[0] == ' ') s.erase(0, 1);
    if (s.empty() || s.size() > 300 || s.find_first_of(" \t\r\n\"<>") != std::string::npos) return "";
    const size_t at = s.find("://");
    std::string scheme = at == std::string::npos ? "http" : s.substr(0, at), rest = at == std::string::npos ? s : s.substr(at + 3);
    for (char &c : scheme) c = tolower((unsigned char) c);
    if (scheme == "socks5") scheme = "socks5h"; // les noms de sites sont resolus par le proxy, pas par le reseau local
    if ((scheme != "http" && scheme != "https" && scheme != "socks5h" && scheme != "socks4a") || rest.empty() || rest.find('/') != std::string::npos) return "";
    return scheme + "://" + rest;
}
// Pour l'ecran : le mot de passe est masque
static std::string shown(const std::string &url) {
    const size_t at = url.rfind('@'), start = url.find("://");
    if (at == std::string::npos || start == std::string::npos) return url;
    const size_t colon = url.find(':', start + 3);
    return colon != std::string::npos && colon < at ? url.substr(0, colon + 1) + "***" + url.substr(at) : url;
}
static bool active() {
    std::lock_guard<std::mutex> held(lock);
    return enabled && !address.empty();
}
static void apply(CURL *c) {
    std::lock_guard<std::mutex> held(lock);
    // "" : aucun, meme si l'environnement en propose un
    curl_easy_setopt(c, CURLOPT_PROXY, enabled ? address.c_str() : "");
}
// Reponse de /cdn-cgi/trace : "cle=valeur" par ligne
static std::string field(const std::string &trace, const std::string &name) {
    const size_t at = ("\n" + trace).find("\n" + name + "=");
    if (at == std::string::npos) return "";
    const size_t from = at + name.size() + 1;
    return trace.substr(from, trace.find('\n', from) - from);
}
}
