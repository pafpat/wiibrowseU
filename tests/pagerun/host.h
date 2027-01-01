// Ce que main.cpp fournit a js.h, en version PC (le reseau passe par libcurl, rien n'est affiche)
#pragma once
#include "SDL.h"
#include <curl/curl.h>
#include <dirent.h>
#include <litehtml.h>
#include "../../domtags.h"
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

#define APP_VERSION "b0.043-29"
struct Page { std::string url, html; };
static bool privateMode = false;
static void logLine(const std::string &s) { fprintf(stdout, "[log] %s\n", s.c_str()); fflush(stdout); }
static std::string resolve(const std::string &base, const std::string &ref) {
    std::string result;
    CURLU *u = curl_url();
    char *full = nullptr;
    if (u && !curl_url_set(u, CURLUPART_URL, base.c_str(), 0) && !curl_url_set(u, CURLUPART_URL, ref.c_str(), 0) &&
        !curl_url_get(u, CURLUPART_URL, &full, 0)) {
        result = full;
        curl_free(full);
    }
    curl_url_cleanup(u);
    return result.compare(0, 4, "http") == 0 ? result : "";
}
static std::string hostOf(const std::string &url) {
    size_t a = url.find("://");
    if (a == std::string::npos) return "";
    a += 3;
    return url.substr(a, url.find_first_of("/?#:", a) - a);
}
static size_t hostData(char *d, size_t s, size_t n, void *u) { ((std::string *) u)->append(d, s * n); return s * n; }
static std::string cookieFile() { return "/tmp/pagerun-cookies.txt"; }
// GET suivant les redirections ; "status" et "effective" facultatifs
static std::string hostGet(const std::string &url, const std::string &referer = "", long *status = nullptr, std::string *effective = nullptr) {
    static CURL *c = curl_easy_init();
    std::string out;
    curl_easy_reset(c);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
    curl_easy_setopt(c, CURLOPT_COOKIEFILE, cookieFile().c_str());
    curl_easy_setopt(c, CURLOPT_COOKIEJAR, cookieFile().c_str());
    if (!referer.empty()) curl_easy_setopt(c, CURLOPT_REFERER, referer.c_str());
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, hostData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &out);
    const CURLcode r = curl_easy_perform(c);
    long code = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
    char *e = nullptr;
    curl_easy_getinfo(c, CURLINFO_EFFECTIVE_URL, &e);
    if (effective) *effective = e ? e : url;
    if (status) *status = r == CURLE_OK ? code : 0;
    curl_easy_setopt(c, CURLOPT_COOKIELIST, "FLUSH");
    fprintf(stdout, "[net] %ld %zu %.150s\n", r == CURLE_OK ? code : 0, out.size(), url.c_str());
    fflush(stdout);
    return r == CURLE_OK ? out : std::string();
}
static std::string resource(const std::string &url) {
    static std::map<std::string, std::string> cache;
    auto f = cache.find(url);
    if (f != cache.end()) return f->second;
    std::string got = hostGet(url);
    // PAGERUN_SUB="ancien=>>nouveau" : retouche le code recu, sur le banc d'essai seulement, pour y poser des traces
    if (const char *sub = getenv("PAGERUN_SUB")) {
        const std::string rule = sub;
        const size_t arrow = rule.find("=>>");
        const size_t at = arrow == std::string::npos ? arrow : got.find(rule.substr(0, arrow));
        if (at != std::string::npos) got.replace(at, arrow, rule.substr(arrow + 3));
    }
    cache[url] = got;
    // PAGERUN_AT="ligne:colonne" : le code a l'endroit d'une erreur
    if (const char *at = getenv("PAGERUN_AT")) {
        size_t line = atoi(at), column = strchr(at, ':') ? atoi(strchr(at, ':') + 1) : 0, from = 0;
        for (size_t n = 1; n < line && from != std::string::npos; n++) from = got.find('\n', from) + 1;
        if (from + column < got.size()) fprintf(stdout, "[at] %.500s\n", got.substr(from + (column > 200 ? column - 200 : 0), 500).c_str());
    }
    // PAGERUN_GREP="texte" : montre le code recu autour de ce texte (pour comprendre ce qu'un script attend)
    if (const char *wanted = getenv("PAGERUN_GREP")) {
        int shown = 0;
        for (size_t at = got.find(wanted); at != std::string::npos && shown < 6; at = got.find(wanted, at + 1), shown++)
            fprintf(stdout, "[grep] %.700s\n\n", got.substr(at > 350 ? at - 350 : 0, 700).c_str());
    }
    return got;
}
static std::string readCookies(const std::string &) { return ""; }
static void writeCookie(const std::string &, const std::string &) {}
static std::string storageDir() { return "/tmp/pagerun-storage"; }
static std::string addonDir() { return "/nonexistent"; }
static bool validAddon(const std::string &) { return false; }
static bool blocked(const std::string &) { return false; }
static bool pageDialog(const std::string &, bool, const char * = nullptr) { return false; }
static const char *tr(const char *en, const char *) { return en; }
#include "../../web.h"
static bool scriptFetch(const std::string &page, const std::string &url, std::string &out, web::Request *request = nullptr) {
    const bool ok = web::fetch(page, url, cookieFile(), "", "wwwiiu/" APP_VERSION, out, request);
    fprintf(stdout, "[xhr] %s %zu %.150s\n", ok ? "ok" : "refused", out.size(), url.c_str());
    return ok;
}

// Une mise en page sans ecran : des polices imaginaires, pas d'images
struct HostView : litehtml::document_container {
    litehtml::uint_ptr create_font(const litehtml::font_description &d, const litehtml::document *, litehtml::font_metrics *m) override {
        const int size = (int) (float) d.size;
        if (m) { m->font_size = size; m->height = size; m->ascent = size * 3 / 4; m->descent = size / 4; m->x_height = size / 2; m->ch_width = size / 2; }
        return (litehtml::uint_ptr) (size ? size : 1);
    }
    void delete_font(litehtml::uint_ptr) override {}
    litehtml::pixel_t text_width(const char *t, litehtml::uint_ptr f) override { return (int) (strlen(t) * (int) f / 2); }
    void draw_text(litehtml::uint_ptr, const char *, const litehtml::draw_text_opt &) override {}
    litehtml::pixel_t pt_to_px(float pt) const override { return pt * 4 / 3; }
    litehtml::pixel_t get_default_font_size() const override { return 16; }
    const char *get_default_font_name() const override { return "x"; }
    void draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker &, const litehtml::clipping *) override {}
    litehtml::uint_ptr load_image(const std::string &, const std::string &, bool) override { return 0; }
    void get_image_size(litehtml::uint_ptr, litehtml::size &s) override { s.width = s.height = 0; }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer &, litehtml::uint_ptr, const litehtml::clipping *) override {}
    void draw_solid_fill(litehtml::uint_ptr, const litehtml::background_layer &, const litehtml::web_color &, const litehtml::clipping *) override {}
    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer &, const litehtml::background_layer::linear_gradient &, const litehtml::clipping *) override {}
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer &, const litehtml::background_layer::radial_gradient &, const litehtml::clipping *) override {}
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer &, const litehtml::background_layer::conic_gradient &, const litehtml::clipping *) override {}
    void draw_borders(litehtml::uint_ptr, const litehtml::borders &, const litehtml::position &, bool, const litehtml::clipping *) override {}
    void draw_combobox_marker(litehtml::uint_ptr, const litehtml::position &, const litehtml::web_color &, const litehtml::clipping *) override {}
    void draw_checkbox(litehtml::uint_ptr, const litehtml::position &, bool, bool, const litehtml::clipping *) override {}
    void draw_radio(litehtml::uint_ptr, const litehtml::position &, bool, bool, const litehtml::clipping *) override {}
    void set_caption(const char *) override {}
    void set_base_url(const char *) override {}
    void link(const litehtml::document::ptr &, const litehtml::element::ptr &) override {}
    void on_anchor_click(const char *, const litehtml::element::ptr &) override {}
    void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}
    void set_cursor(const char *) override {}
    void transform_text(std::string &, litehtml::text_transform) override {}
    void import_css(std::string &text, const std::string &url, std::string &baseurl) override {
        const std::string full = resolve(baseurl, url);
        text = full.empty() ? "" : resource(full);
        baseurl = full;
    }
    void get_viewport(litehtml::position &p) const override { p = litehtml::position(0, 0, 1280, 640); }
    litehtml::element::ptr create_element(const char *tag, const litehtml::string_map &, const std::shared_ptr<litehtml::document> &d) override {
        return domTag(tag, d);
    }
    void get_media_features(litehtml::media_features &m) const override {
        m.type = litehtml::media_type_screen; m.width = m.device_width = 1280; m.height = m.device_height = 640; m.color = 8; m.resolution = 96;
    }
    void get_language(std::string &l, std::string &c) const override { l = "fr"; c = "FR"; }
};
#include "../../js.h"
