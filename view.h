// Mise en page HTML/CSS avec litehtml, dessin avec SDL
#include <litehtml.h>
#include <SDL_image.h>
#include <webp/decode.h>
#include <map>
#include "js.h"

static int VX = 0, VW = 1280; // zone de la page
static const int VH = 640; // taille de la zone de page (le "viewport")

class View : public litehtml::document_container {
    std::map<std::pair<int, int>, TTF_Font *> fonts;
    litehtml::document::ptr doc;
    std::string base, clicked;
    SDL_Texture *tex = nullptr;
    int drawn = -1;
    bool darkPage = false;
    // Limite le dessin aux zones visibles des blocs "overflow: hidden", le temps d'un dessin
    struct Clip {
        Clip(const litehtml::clipping *clip) {
            if (!clip) return;
            SDL_Rect area = {-30000, -30000, 60000, 60000};
            litehtml::clipping::apply(clip, [&](const litehtml::clipping &c) {
                SDL_Rect r = rect(c.pos()), both;
                if (!c.clips_x()) { r.x = -30000; r.w = 60000; }
                if (!c.clips_y()) { r.y = -30000; r.h = 60000; }
                area = r.w > 0 && r.h > 0 && SDL_IntersectRect(&area, &r, &both) ? both : SDL_Rect{-10, -10, 1, 1};
            });
            SDL_RenderSetClipRect(ren, &area);
        }
        ~Clip() { SDL_RenderSetClipRect(ren, nullptr); }
    };
    float zoom = 1;
    int width() const { return (int) (VW / zoom); }
    int height() const { return (int) (VH / zoom); }
    std::map<std::string, SDL_Texture *> images;

    // Les iframes sont remplacees par un cadre cliquable qui ouvre leur contenu
    std::string frames(std::string html) {
        std::string low = html;
        for (char &c : low) c = tolower((unsigned char) c);
        for (size_t i = low.rfind("<iframe"); i != std::string::npos; i = i ? low.rfind("<iframe", i - 1) : std::string::npos) {
            size_t open = low.find('>', i);
            if (open == std::string::npos) continue;
            size_t end = low.find("</iframe>", open);
            end = end == std::string::npos ? open + 1 : end + 9;
            std::string box, tag = low.substr(i, open - i);
            size_t s = tag.find(" src=");
            if (s != std::string::npos && s + 6 < tag.size() && (tag[s + 5] == '"' || tag[s + 5] == '\'')) {
                size_t a = i + s + 6, b = html.find(html[a - 1], a);
                std::string url = b < open ? resolve(base, html.substr(a, b - a)) : "";
                if (!url.empty() && !blocked(url) && url.find_first_of("\"<>") == std::string::npos)
                    box = "<a href=\"" + url + "\" style=\"display:block;border:2px solid #1478c8;padding:16px;margin:8px 0\">" +
                          tr("Open frame: ", "Ouvrir le cadre : ") + url.substr(0, 70) + "</a>";
            }
            html.replace(i, end - i, box);
            low.replace(i, end - i, box);
        }
        return html;
    }

    static SDL_Texture *decode(const std::string &d) {
        if (d.size() > 12 && d.compare(0, 4, "RIFF") == 0 && d.compare(8, 4, "WEBP") == 0) {
            int w = 0, h = 0;
            uint8_t *px = WebPDecodeRGBA((const uint8_t *) d.data(), d.size(), &w, &h);
            if (!px) return nullptr;
            SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormatFrom(px, w, h, 32, w * 4, SDL_PIXELFORMAT_RGBA32);
            SDL_Texture *t = sf ? SDL_CreateTextureFromSurface(ren, sf) : nullptr;
            SDL_FreeSurface(sf);
            WebPFree(px);
            return t;
        }
        return IMG_LoadTexture_RW(ren, SDL_RWFromConstMem(d.data(), d.size()), 1);
    }

    std::string fullUrl(const char *src, const char *from) {
        std::string s = src ? src : "";
        if (s.compare(0, 4, "http") == 0) return s;
        return resolve(from && *from ? std::string(from) : base, s);
    }

    static SDL_Rect rect(const litehtml::position &p) {
        return {(int) p.x, (int) p.y, (int) (p.width + 0.5f), (int) (p.height + 0.5f)};
    }
    static void fill(const litehtml::position &p, litehtml::web_color c) {
        SDL_Rect r = rect(p);
        SDL_SetRenderDrawColor(ren, c.red, c.green, c.blue, c.alpha);
        SDL_RenderFillRect(ren, &r);
    }

public:
    bool wantsText = false; // un champ de texte vient d'etre touche
    std::string fieldValue;

    void setText(const std::string &t) {
        litehtml::text_control_data d;
        d.text = t;
        d.caret = d.selection_start = d.selection_end = t.size();
        d.caret_visible = false;
        if (doc) doc->update_focused(d, [](const litehtml::position &) {});
        if (doc) js::input(doc->get_focused_element(), t);
        drawn = -1;
    }
    void *fontData = nullptr;
    int fontSize = 0;

    // Retire les <noscript> (on execute les scripts), sauf ceux qui contiennent des images
    static std::string withoutNoscript(std::string html) {
        std::string low = html;
        for (char &c : low) c = tolower((unsigned char) c);
        for (size_t i = low.find("<noscript"); i != std::string::npos; i = low.find("<noscript", i)) {
            size_t end = low.find("</noscript>", i);
            if (end == std::string::npos) break;
            end += 11;
            if (low.substr(i, end - i).find("<img") != std::string::npos) { i = end; continue; }
            html.erase(i, end - i);
            low.erase(i, end - i);
        }
        return html;
    }
    void show(const Page &page) {
        js::stop(); // l'ancien moteur doit s'arreter avant l'ancienne page
        base = page.url;
        doc = nullptr;
        for (auto &img : images) SDL_DestroyTexture(img.second);
        images.clear();
        // cache les emplacements publicitaires les plus courants
        const char *hide = adblock ? "ins.adsbygoogle, .adsbygoogle, .ad-banner, .ad-container, .advertisement, "
            "[id^=\"google_ads\"], [id^=\"div-gpt-ad\"] { display: none !important; }" : "";
        if (page.url.compare(0, 4, "http") == 0) prefetch(page.url, page.html);
        // theme force : sur les sites selon le reglage, sur les pages internes comme l'application
        int theme = page.url.compare(0, 4, "http") == 0 ? pageTheme : darkUi ? 1 : 0;
        darkPage = theme == 1;
        std::string css = hide;
        if (theme) {
            const char *back = darkPage ? "#15181d" : "#ffffff", *ink = darkPage ? "#e4e6eb" : "#1e1e23",
                       *link = darkPage ? "#7ab8ff" : "#0b57d0", *box = darkPage ? "#262b33" : "#f2f2f2";
            css += std::string("*{background-color:transparent !important;color:") + ink + " !important}"
                   "html,body{background-color:" + back + " !important}a,a *{color:" + link + " !important}"
                   "input,textarea,select,button{background-color:" + box + " !important}";
        }
        doc = litehtml::document::createFromString(frames(withoutNoscript(page.html)).c_str(), this, litehtml::master_css, css);
        if (doc) doc->render(width());
        if (doc && page.url.compare(0, 4, "http") == 0) {
            js::run(doc, base, page.html);
            if (js::dirty) { // les scripts ont pu modifier la page
                const std::string kept = base;
                doc->restyle();
                base = kept;
            }
            js::dirty = false;
            doc->render(width());
        }
        drawn = -1;
    }
    // Fait avancer les scripts ; renvoie l'adresse demandee par un script, sinon rien
    std::string update() {
        js::tick();
        static Uint32 last = 0;
        if (js::dirty && doc && SDL_GetTicks() - last >= 200) {
            js::dirty = false;
            const std::string kept = base; // <base href> ne doit pas s'appliquer deux fois
            doc->restyle();
            base = kept;
            doc->render(width());
            drawn = -1;
            last = SDL_GetTicks();
        }
        std::string url;
        url.swap(js::navigation);
        return url;
    }
    int maxScroll() const { int h = doc ? (int) (float) doc->height() : 0; return h > height() ? h - height() : 0; }

    void setArea(int x, int w) {
        VX = x;
        VW = w;
        if (doc) doc->render(width());
        drawn = -1;
    }
    void setZoom(float z) {
        zoom = z;
        if (doc) doc->render(width());
        drawn = -1;
    }

    void paint(int scroll) {
        if (!tex) tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, 1280, VH);
        if (scroll != drawn) { // on ne redessine que si la page a bouge
            SDL_SetRenderTarget(ren, tex);
            if (darkPage) SDL_SetRenderDrawColor(ren, 21, 24, 29, 255);
            else SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
            SDL_RenderClear(ren);
            SDL_RenderSetScale(ren, zoom, zoom);
            litehtml::position clip(0, 0, width(), height());
            if (doc) doc->draw(0, 0, -scroll, &clip);
            SDL_RenderSetScale(ren, 1, 1);
            SDL_SetRenderTarget(ren, nullptr);
            drawn = scroll;
        }
        SDL_Rect part = {0, 0, VW, VH}, d = {VX, 80, VW, VH};
        SDL_RenderCopy(ren, tex, &part, &d);
    }
    std::string click(int x, int y, int scroll) {
        clicked.clear();
        if (doc && x >= VX && x < VX + VW && y >= 80 && y < 80 + VH) {
            auto redraw = [](const litehtml::position &) {};
            int px = (int) ((x - VX) / zoom), py = (int) ((y - 80) / zoom);
            doc->on_lbutton_down(px, py + scroll, px, py, redraw);
            doc->on_lbutton_up(px, py + scroll, px, py, redraw);
            auto over = std::const_pointer_cast<litehtml::element>(doc->get_over_element());
            if (js::click(over)) { // la page a appele preventDefault()
                clicked.clear();
                pendingPost.clear();
            }
            drawn = -1; // cases cochees, champ actif...
            if (auto e = doc->get_focused_element()) {
                std::string tag = e->get_tagName() ? e->get_tagName() : "";
                const char *a = e->get_attr("type");
                std::string type = a ? a : "text";
                if (clicked.empty() && (tag == "textarea" || (tag == "input" && (type == "text" || type == "search" ||
                        type == "email" || type == "password" || type == "url" || type == "tel" || type == "number")))) {
                    const char *v = e->get_attr("value");
                    fieldValue = v && type != "password" ? v : "";
                    wantsText = true;
                }
            }
        }
        return clicked;
    }

    litehtml::uint_ptr create_font(const litehtml::font_description &d, const litehtml::document *,
                                   litehtml::font_metrics *fm) override {
        int size = (float) d.size >= 1 ? (int) ((float) d.size + 0.5f) : 1;
        int style = (d.weight >= 600 ? TTF_STYLE_BOLD : 0) |
                    (d.style == litehtml::font_style_italic ? TTF_STYLE_ITALIC : 0) |
                    ((d.decoration_line & litehtml::text_decoration_line_underline) ? TTF_STYLE_UNDERLINE : 0);
        TTF_Font *&f = fonts[{size, style}];
        if (!f) {
            f = TTF_OpenFontRW(SDL_RWFromMem(fontData, fontSize), 1, size);
            if (f) TTF_SetFontStyle(f, style);
        }
        if (fm && f) {
            fm->font_size = size;
            fm->height = TTF_FontHeight(f);
            fm->ascent = TTF_FontAscent(f);
            fm->descent = -TTF_FontDescent(f);
            fm->x_height = fm->ascent / 2;
            fm->ch_width = size / 2;
        }
        return (litehtml::uint_ptr) f;
    }
    void delete_font(litehtml::uint_ptr) override {} // les polices restent en cache
    litehtml::pixel_t text_width(const char *t, litehtml::uint_ptr f) override {
        int w = 0, h = 0;
        if (f) TTF_SizeUTF8((TTF_Font *) f, t, &w, &h);
        return w;
    }
    void draw_text(litehtml::uint_ptr, const char *t, const litehtml::draw_text_opt &o) override {
        if (!o.font || !*t || !o.color.alpha) return;
        Clip visible(o.clip);
        SDL_Surface *sf = TTF_RenderUTF8_Blended((TTF_Font *) o.font, t,
                                                 {o.color.red, o.color.green, o.color.blue, o.color.alpha});
        if (!sf) return;
        SDL_Texture *tx = SDL_CreateTextureFromSurface(ren, sf);
        SDL_Rect d = {(int) o.pos.x, (int) o.pos.y, sf->w, sf->h};
        SDL_RenderCopy(ren, tx, nullptr, &d);
        SDL_DestroyTexture(tx);
        SDL_FreeSurface(sf);
    }
    void draw_solid_fill(litehtml::uint_ptr, const litehtml::background_layer &l, const litehtml::web_color &c,
                         const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (c.alpha) fill(l.clip_box, c);
    }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer &l, litehtml::uint_ptr id,
                    const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (!id) return;
        SDL_Texture *t = (SDL_Texture *) id;
        SDL_Rect clip = rect(l.clip_box), d = rect(l.origin_box), src = {0, 0, 0, 0};
        SDL_QueryTexture(t, nullptr, nullptr, &src.w, &src.h);
        if (l.repeat == litehtml::background_repeat_no_repeat && d.w > 0 && d.h > 0) {
            // recadrage au centre au lieu d'etirer l'image
            if ((long long) src.w * d.h > (long long) src.h * d.w) {
                int w = src.h * d.w / d.h;
                src.x = (src.w - w) / 2;
                src.w = w;
            } else {
                int h = src.w * d.h / d.w;
                src.y = (src.h - h) / 2;
                src.h = h;
            }
        }
        SDL_Rect outer, both;
        SDL_RenderGetClipRect(ren, &outer);
        if (outer.w > 0 && outer.h > 0) clip = SDL_IntersectRect(&clip, &outer, &both) ? both : SDL_Rect{-10, -10, 1, 1};
        SDL_RenderSetClipRect(ren, &clip);
        SDL_RenderCopy(ren, t, &src, &d);
    }
    // degrades simplifies : on prend la premiere couleur
    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer &l,
                              const litehtml::background_layer::linear_gradient &g,
                              const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (!g.color_points.empty()) fill(l.clip_box, g.color_points[0].color);
    }
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer &,
                              const litehtml::background_layer::radial_gradient &, const litehtml::clipping *) override {}
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer &,
                             const litehtml::background_layer::conic_gradient &, const litehtml::clipping *) override {}
    void draw_combobox_marker(litehtml::uint_ptr, const litehtml::position &p, const litehtml::web_color &c,
                              const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        fill(p, c); }
    void draw_checkbox(litehtml::uint_ptr, const litehtml::position &p, bool, bool,
                       const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        fill(p, litehtml::web_color(150, 150, 150)); }
    void draw_radio(litehtml::uint_ptr, const litehtml::position &p, bool, bool,
                    const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        fill(p, litehtml::web_color(150, 150, 150)); }
    // Envoi d'un formulaire (recherche, acceptation des cookies...)
    void on_submit(const litehtml::form_data &f) override {
        std::string url = f.action.empty() ? base : resolve(base, f.action), query;
        if (url.empty()) return;
        for (const auto &field : f.fields) {
            char *n = curl_easy_escape(nullptr, field.name.c_str(), field.name.size());
            char *v = curl_easy_escape(nullptr, field.value.c_str(), field.value.size());
            if (n && v) query += (query.empty() ? "" : "&") + std::string(n) + "=" + v;
            curl_free(n);
            curl_free(v);
        }
        std::string method = f.method;
        for (char &c : method) c = tolower((unsigned char) c);
        if (method == "post") pendingPost = query;
        else url = url.substr(0, url.find_first_of("?#")) + "?" + query;
        clicked = url;
    }
    void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}
    void draw_borders(litehtml::uint_ptr, const litehtml::borders &b, const litehtml::position &p, bool,
                      const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if ((float) b.top.width > 0 && b.top.style > litehtml::border_style_hidden)
            fill({p.x, p.y, p.width, b.top.width}, b.top.color);
        if ((float) b.bottom.width > 0 && b.bottom.style > litehtml::border_style_hidden)
            fill({p.x, p.y + p.height - b.bottom.width, p.width, b.bottom.width}, b.bottom.color);
        if ((float) b.left.width > 0 && b.left.style > litehtml::border_style_hidden)
            fill({p.x, p.y, b.left.width, p.height}, b.left.color);
        if ((float) b.right.width > 0 && b.right.style > litehtml::border_style_hidden)
            fill({p.x + p.width - b.right.width, p.y, b.right.width, p.height}, b.right.color);
    }
    void draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker &m, const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        fill(m.pos, m.color); }
    litehtml::pixel_t pt_to_px(float pt) const override { return pt * 4 / 3; }
    litehtml::pixel_t get_default_font_size() const override { return 22; }
    const char *get_default_font_name() const override { return "wiiu"; }
    litehtml::uint_ptr load_image(const std::string &src, const std::string &from, bool) override {
        std::string url = fullUrl(src.c_str(), from.c_str());
        if (url.empty()) return 0;
        auto found = images.find(url);
        if (found == images.end()) {
            if (images.size() >= 30) return 0;
            found = images.emplace(url, decode(resource(url))).first;
        }
        return (litehtml::uint_ptr) found->second;
    }
    void get_image_size(litehtml::uint_ptr id, litehtml::size &sz) override {
        int w = 0, h = 0;
        if (id) SDL_QueryTexture((SDL_Texture *) id, nullptr, nullptr, &w, &h);
        sz.width = w;
        sz.height = h;
    }
    void set_caption(const char *) override {}
    void set_base_url(const char *u) override { if (u && *u) base = std::string(u).compare(0, 4, "http") == 0 ? u : resolve(base, u); }
    void link(const litehtml::document::ptr &, const litehtml::element::ptr &) override {}
    void on_anchor_click(const char *u, const litehtml::element::ptr &) override {
        if (u && *u && *u != '#') clicked = std::string(u).compare(0, 4, "http") == 0 ? u : resolve(base, u);
    }
    void set_cursor(const char *) override {}
    void transform_text(std::string &t, litehtml::text_transform tt) override {
        if (tt == litehtml::text_transform_uppercase)
            for (char &c : t) c = toupper((unsigned char) c);
    }
    void import_css(std::string &text, const std::string &url, std::string &baseurl) override {
        std::string full = resolve(baseurl.empty() ? base : baseurl, url);
        if (full.empty()) return;
        text = resource(full);
        baseurl = full;
    }
    void get_viewport(litehtml::position &c) const override { c = litehtml::position(0, 0, width(), height()); }
    litehtml::element::ptr create_element(const char *, const litehtml::string_map &,
                                          const litehtml::document::ptr &) override { return nullptr; }
    void get_media_features(litehtml::media_features &m) const override {
        m.type = litehtml::media_type_screen;
        m.width = m.device_width = width();
        m.height = m.device_height = height();
        m.color = 8;
        m.resolution = 96;
    }
    void get_language(std::string &l, std::string &c) const override { l = "fr"; c = "FR"; }
};
