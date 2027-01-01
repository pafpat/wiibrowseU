// Mise en page HTML/CSS avec litehtml, dessin avec SDL
#include <litehtml.h>
#include "domtags.h"
#include <SDL_image.h>
#include <webp/decode.h>
#include <map>
#include "js.h"
#include "paint.h"
#include "webfont.h"

static int VX = 0, VW = 1280; // zone de la page
static int VH = 640, VY = 80; // hauteur et haut de la zone de page (le "viewport") : tout l.ecran sur la tele en mode asymetrique

class View : public litehtml::document_container {
    // Une police prete a l'emploi ; "back" : la police systeme, pour les caracteres qu'une police de site n'a pas
    struct Font { TTF_Font *main = nullptr, *back = nullptr; };
    std::map<std::string, Font> fonts;       // "adresse|taille|style" (adresse vide : police systeme)
    std::vector<webfont::Face> faces;        // @font-face de la page
    std::map<std::string, std::string> fontFiles; // polices recues ; FreeType les lit tant que la police vit
    size_t fontBytes = 0;
    Uint32 fontTime = 0, imageTime = 0;      // temps passe a attendre pour la page : au-dela d'une limite, on s'en passe
    size_t imageBytes = 0;
    std::vector<std::string> svgs;           // <svg> en ligne : litehtml les designe par leur numero + 1
    std::map<std::string, litehtml::uint_ptr> svgIds;
    std::map<std::string, SDL_Texture *> svgPictures, gradients;
    std::map<int, SDL_Texture *> canvasPictures; // une image par <canvas> dessine

    // Les canvas sont designes par un nombre impair (jamais une adresse de texture) : leur image peut changer
    // de taille sans que litehtml garde un pointeur perime
    static bool isCanvas(litehtml::uint_ptr id) { return id & 1; }
    // fond d'un <video> : quand la video est lue dans ce cadre, la page y est percee pour la montrer dessous,
    // et ce que le site pose par-dessus (ses boutons) reste devant
    static const litehtml::uint_ptr VIDEO_HOLE = 2;
    litehtml::position hole;
    bool holed = false;
    int drawScroll = 0;
    mutable litehtml::element::ptr videoElement;
    mutable Uint32 videoSought = 0;
    static const canvas::Canvas *canvasOf(int n) { return n > 0 && n <= (int) js::canvases.size() ? js::canvases[n - 1].get() : nullptr; }
    SDL_Texture *canvasTexture(int n) {
        const canvas::Canvas *cv = canvasOf(n);
        if (!cv) return nullptr;
        SDL_Texture *&t = canvasPictures[n];
        int w = 0, h = 0;
        if (t) SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
        if (!t || w != cv->w || h != cv->h) {
            if (t) SDL_DestroyTexture(t);
            t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, cv->w, cv->h);
            if (!t) return nullptr;
            SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
            SDL_UpdateTexture(t, nullptr, cv->pixels.data(), cv->w * 4);
        }
        return t;
    }
    // Texte d'un canvas, en masque : un octet de couverture par point
    canvas::Mask textMask(const std::string &text, float size, bool bold, bool italic) {
        canvas::Mask out;
        const int pixels = std::max(4, std::min(200, (int) (size + 0.5f))), style = (bold ? TTF_STYLE_BOLD : 0) | (italic ? TTF_STYLE_ITALIC : 0);
        Font &f = fonts["canvas|" + std::to_string(pixels) + "|" + std::to_string(style)];
        if (!f.main) f.main = systemFont(pixels, style);
        SDL_Surface *drawn = f.main ? TTF_RenderUTF8_Blended(f.main, text.c_str(), {255, 255, 255, 255}) : nullptr;
        SDL_Surface *sf = drawn ? SDL_ConvertSurfaceFormat(drawn, SDL_PIXELFORMAT_RGBA32, 0) : nullptr;
        SDL_FreeSurface(drawn);
        if (!sf) return out;
        out.w = sf->w;
        out.h = sf->h;
        out.ascent = TTF_FontAscent(f.main);
        out.alpha.resize((size_t) sf->w * sf->h);
        for (int y = 0; y < sf->h; y++)
            for (int x = 0; x < sf->w; x++) out.alpha[(size_t) y * sf->w + x] = ((const Uint8 *) sf->pixels)[y * sf->pitch + x * 4 + 3];
        SDL_FreeSurface(sf);
        return out;
    }
    // Les points d'une image (pour drawImage)
    static bool imagePixels(const std::string &url, std::vector<uint8_t> &rgba, int &w, int &h) {
        const std::string data = url.compare(0, 5, "data:") == 0 ? webfont::dataUrl(url) : url.compare(0, 4, "http") == 0 ? resource(url) : std::string();
        SDL_RWops *rw = data.empty() ? nullptr : SDL_RWFromConstMem(data.data(), data.size());
        SDL_Surface *loaded = rw ? IMG_Load_RW(rw, 1) : nullptr;
        SDL_Surface *sf = loaded && loaded->w <= 2048 && loaded->h <= 2048 ? SDL_ConvertSurfaceFormat(loaded, SDL_PIXELFORMAT_RGBA32, 0) : nullptr;
        SDL_FreeSurface(loaded);
        if (!sf) return false;
        w = sf->w;
        h = sf->h;
        rgba.resize((size_t) w * h * 4);
        for (int y = 0; y < h; y++) memcpy(&rgba[(size_t) y * w * 4], (const Uint8 *) sf->pixels + y * sf->pitch, (size_t) w * 4);
        SDL_FreeSurface(sf);
        return true;
    }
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
    int width() const { return fixedW ? fixedW : (int) (VW / zoom); }
    int height() const { return fixedH ? fixedH : (int) (VH / zoom); }
    std::map<std::string, SDL_Texture *> images;

    // Iframes : chaque cadre est un document a part, mis en page et dessine dans une image, sans scripts.
    // La page ne peut donc ni lire ni modifier son contenu. Toucher l'image ouvre le cadre.
    struct FrameInfo { std::string url; int w, h; };
    std::vector<FrameInfo> frameList;
    bool nested = false; // vue d'un cadre : pas de cadres dans les cadres
    int fixedW = 0, fixedH = 0;

    // valeur d'un attribut en pixels (0 : absente ou en pourcentage)
    static int pixels(const std::string &tag, const char *name) {
        size_t s = tag.find(std::string(" ") + name + "=");
        if (s == std::string::npos) return 0;
        s += strlen(name) + 2;
        if (s < tag.size() && (tag[s] == '"' || tag[s] == '\'')) s++;
        const int v = atoi(tag.c_str() + s);
        const size_t end = tag.find_first_not_of("0123456789", s);
        return end != std::string::npos && tag[end] == '%' ? 0 : v;
    }
    std::string frames(std::string html) {
        frameList.clear();
        std::string low = html;
        for (char &c : low) c = tolower((unsigned char) c);
        for (size_t i = low.find("<iframe"); i != std::string::npos; i = low.find("<iframe", i)) {
            size_t open = low.find('>', i);
            if (open == std::string::npos) break;
            size_t end = low.find("</iframe>", open);
            end = end == std::string::npos ? open + 1 : end + 9;
            std::string box, tag = low.substr(i, open - i);
            size_t s = tag.find(" src=");
            if (s != std::string::npos && s + 6 < tag.size() && (tag[s + 5] == '"' || tag[s + 5] == '\'')) {
                size_t a = i + s + 6, b = html.find(html[a - 1], a);
                std::string url = b < open ? resolve(base, html.substr(a, b - a)) : "";
                const int w = pixels(tag, "width"), h = pixels(tag, "height");
                const bool hidden = (w > 0 && w < 40) || (h > 0 && h < 40) || tag.find("display:none") != std::string::npos;
                if (!url.empty() && !hidden && !blocked(url) && url.find_first_of("\"<>") == std::string::npos) {
                    const std::string link = "<a href=\"" + url + "\" style=\"display:block;margin:8px 0\">";
                    if (!nested && frameList.size() < 3) {
                        const int fw = std::min(w ? w : 800, std::max(200, width() - 24)), fh = std::min(h ? h : 400, 600);
                        box = link + "<img src=\"wiiu-frame:" + std::to_string(frameList.size()) + "\" width=\"" + std::to_string(fw) +
                              "\" height=\"" + std::to_string(fh) + "\" style=\"display:block;border:1px solid #9ab\"></a>";
                        frameList.push_back({url, fw, fh});
                    } else
                        box = link + tr("Open frame: ", "Ouvrir le cadre : ") + url.substr(0, 70) + "</a>";
                }
            }
            html.replace(i, end - i, box);
            low.replace(i, end - i, box);
            i += box.size();
        }
        return html;
    }
    SDL_Texture *renderFrame(const FrameInfo &info) {
        const std::string html = resource(info.url);
        SDL_Texture *out = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, info.w, info.h);
        if (!out) return nullptr;
        {
            View child;
            child.nested = true;
            child.fontData = fontData;
            child.fontSize = fontSize;
            child.fixedW = info.w;
            child.fixedH = info.h;
            child.base = info.url;
            const char *css = adblock ? "ins.adsbygoogle, .adsbygoogle, .advertisement { display: none !important; }" : "";
            child.doc = litehtml::document::createFromString(child.frames(withoutNoscript(html)).c_str(), &child, litehtml::master_css, css);
            if (child.doc) child.doc->render(info.w);
            SDL_Texture *before = SDL_GetRenderTarget(ren);
            SDL_SetRenderTarget(ren, out);
            SDL_SetRenderDrawColor(ren, 255, 255, 255, 255);
            SDL_RenderClear(ren);
            litehtml::position clip(0, 0, info.w, info.h);
            if (child.doc) child.doc->draw(0, 0, 0, &clip);
            // rien a montrer (cadre fait par script) : on dit au moins ce que c'est
            if (!child.doc || (float) child.doc->height() < 20) {
                TTF_Font *any = nullptr;
                for (const auto &f : fonts) if (!any) any = f.second.back ? f.second.back : f.second.main;
                SDL_Surface *sf = any ? TTF_RenderUTF8_Blended(any,
                    (std::string(tr("Open frame: ", "Ouvrir le cadre : ")) + info.url.substr(0, 60)).c_str(), {20, 120, 200, 255}) : nullptr;
                if (sf) {
                    SDL_Texture *tx = SDL_CreateTextureFromSurface(ren, sf);
                    SDL_Rect d = {12, 12, sf->w, sf->h};
                    SDL_RenderCopy(ren, tx, nullptr, &d);
                    SDL_DestroyTexture(tx);
                    SDL_FreeSurface(sf);
                }
            }
            SDL_SetRenderTarget(ren, before);
            child.doc = nullptr; // avant les polices et les images qu'il utilise
            for (auto &img : child.images) SDL_DestroyTexture(img.second);
            child.closeFonts();
            child.dropDrawings();
        }
        return out;
    }

    // Images gardees d'une page a l'autre : les redecoder rend le changement d'onglet lent
    static std::map<std::string, SDL_Texture *> &kept() {
        static std::map<std::string, SDL_Texture *> all;
        return all;
    }
    static size_t weight(SDL_Texture *t) {
        int w = 0, h = 0;
        if (t) SDL_QueryTexture(t, nullptr, nullptr, &w, &h);
        return (size_t) w * h * 4;
    }
    void shelve() { // les images de la page quittee vont dans la reserve, 40 Mo au plus
        size_t total = 0;
        for (auto &old : kept()) total += weight(old.second);
        for (auto &img : images) {
            if (!img.second) continue;
            if (total + weight(img.second) > 40 * 1024 * 1024) { forgetImages(); total = 0; }
            SDL_Texture *&slot = kept()[img.first];
            if (slot) SDL_DestroyTexture(slot);
            else total += weight(img.second);
            slot = img.second;
        }
        images.clear();
        imageBytes = 0;
    }
    void closeFonts() {
        for (auto &font : fonts) {
            if (font.second.main) TTF_CloseFont(font.second.main);
            if (font.second.back) TTF_CloseFont(font.second.back);
        }
        fonts.clear();
    }
    // degrades et SVG dessines pour la page affichee
    void dropDrawings() {
        for (auto &t : gradients) SDL_DestroyTexture(t.second);
        for (auto &t : svgPictures) SDL_DestroyTexture(t.second);
        gradients.clear();
        svgPictures.clear();
        for (auto &t : canvasPictures) SDL_DestroyTexture(t.second);
        canvasPictures.clear();
        svgs.clear();
        svgIds.clear();
    }
    static std::string resolveFrom(const std::string &from, const std::string &url) { return resolve(from, url); }

    TTF_Font *systemFont(int size, int style) {
        TTF_Font *f = TTF_OpenFontRW(SDL_RWFromMem(fontData, fontSize), 1, size);
        if (f) TTF_SetFontStyle(f, style);
        return f;
    }
    // La police du site, telechargee a la premiere demande ; 2 Mo par fichier, 8 Mo et 6 s d'attente au plus
    const std::string *fontFile(const std::string &url) {
        auto found = fontFiles.find(url);
        if (found == fontFiles.end()) {
            std::string data;
            if (url.compare(0, 5, "data:") == 0) data = webfont::dataUrl(url);
            else if (fontTime < 6000 && fontBytes < 8 * 1024 * 1024) {
                const Uint32 from = SDL_GetTicks();
                data = resource(url);
                fontTime += SDL_GetTicks() - from;
            }
            if (data.size() > 2 * 1024 * 1024 || data.compare(0, 13, "<p class=err>") == 0) data.clear();
            fontBytes += data.size();
            found = fontFiles.emplace(url, data).first;
        }
        return found->second.empty() ? nullptr : &found->second;
    }

    // Polices dessinees avec une police de secours quand il manque un caractere
    static TTF_Font *choose(const Font *f, const char *t) {
        if (!f->back) return f->main;
        for (const unsigned char *p = (const unsigned char *) t; *p;) {
            Uint32 c = *p++;
            int more = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0;
            if (more) c &= 0x3f >> more;
            while (more-- && (*p & 0xc0) == 0x80) c = c << 6 | (*p++ & 0x3f);
            if (c > 32 && c != 0xa0 && !TTF_GlyphIsProvided32(f->main, c)) return f->back;
        }
        return f->main;
    }

    // --- coins arrondis et degrades : on dessine en pixels de l'image (zoom applique ici), sans trou entre les lignes
    template <class F> static void inPixels(F draw) {
        float sx = 1, sy = 1;
        SDL_RenderGetScale(ren, &sx, &sy);
        const bool had = SDL_RenderIsClipEnabled(ren);
        SDL_Rect logical = {0, 0, 0, 0}, outer = {-30000, -30000, 60000, 60000};
        if (had) SDL_RenderGetClipRect(ren, &logical);
        SDL_RenderSetScale(ren, 1, 1);
        if (had) SDL_RenderGetClipRect(ren, &outer);
        SDL_RenderSetClipRect(ren, nullptr);
        draw(sx, sy, outer);
        SDL_RenderSetScale(ren, sx, sy);
        SDL_RenderSetClipRect(ren, had ? &logical : nullptr);
    }
    static SDL_Rect device(const litehtml::position &p, float sx, float sy) {
        const int x = (int) lroundf((float) p.x * sx), y = (int) lroundf((float) p.y * sy);
        return {x, y, (int) lroundf(((float) p.x + (float) p.width) * sx) - x, (int) lroundf(((float) p.y + (float) p.height) * sy) - y};
    }
    static paint::Radii radii(const litehtml::border_radiuses &r, float sx, float sy, const SDL_Rect &box) {
        return paint::fit({(float) r.top_left_x * sx, (float) r.top_left_y * sy, (float) r.top_right_x * sx, (float) r.top_right_y * sy,
                           (float) r.bottom_right_x * sx, (float) r.bottom_right_y * sy, (float) r.bottom_left_x * sx,
                           (float) r.bottom_left_y * sy}, box.w, box.h);
    }
    static bool rounded(const litehtml::border_radiuses &r) { return paint::round(radii(r, 1, 1, {0, 0, 100000, 100000})); }
    // Decoupe "box" aux coins arrondis en bandes (une ligne dans les coins, un bloc au milieu) : draw(y, h, debut, fin)
    template <class F> static void bands(const SDL_Rect &box, const paint::Radii &r, const SDL_Rect &limit, F draw) {
        const int top = std::min(box.h, (int) std::ceil(std::max(r.tly, r.try_))),
                  bottom = std::min(box.h - top, (int) std::ceil(std::max(r.bly, r.bry)));
        auto row = [&](int j) {
            if (box.y + j < limit.y || box.y + j >= limit.y + limit.h) return;
            const paint::Span s = paint::span(j, box.w, box.h, r);
            draw(box.y + j, 1, box.x + s.left, box.x + s.right);
        };
        for (int j = 0; j < top; j++) row(j);
        const int from = std::max(box.y + top, limit.y), to = std::min(box.y + box.h - bottom, limit.y + limit.h);
        if (to > from) draw(from, to - from, (float) box.x, (float) (box.x + box.w));
        for (int j = box.h - bottom; j < box.h; j++) row(j);
    }
    // Bande unie, bords adoucis
    static void line(int y, int h, float from, float to, litehtml::web_color c, const SDL_Rect &limit) {
        auto put = [&](int x, int w, float cover) {
            SDL_Rect a = {x, y, w, h}, both;
            if (w <= 0 || cover <= 0.03f || !SDL_IntersectRect(&a, &limit, &both)) return;
            SDL_SetRenderDrawColor(ren, c.red, c.green, c.blue, (Uint8) (c.alpha * std::min(1.0f, cover)));
            SDL_RenderFillRect(ren, &both);
        };
        const int a = (int) std::ceil(from), b = (int) std::floor(to);
        if (a > b) { put(b, 1, to - from); return; }
        put(a - 1, 1, a - from);
        put(a, b - a, 1);
        put(b, 1, to - b);
    }
    static void fillRound(const litehtml::position &shape, const litehtml::border_radiuses &corners, const litehtml::position &zone,
                          litehtml::web_color c) {
        inPixels([&](float sx, float sy, const SDL_Rect &outer) {
            const SDL_Rect box = device(shape, sx, sy), wanted = device(zone, sx, sy);
            SDL_Rect limit;
            if (!SDL_IntersectRect(&wanted, &outer, &limit)) return;
            bands(box, radii(corners, sx, sy, box), limit, [&](int y, int h, float from, float to) { line(y, h, from, to, c, limit); });
        });
    }
    // Recopie "picture" (partie "src") a la place "where", visible seulement dans la forme aux coins arrondis
    static void copyShaped(SDL_Texture *picture, const SDL_Rect *src, const litehtml::position &where, const litehtml::position &shape,
                           const litehtml::border_radiuses &corners, const litehtml::position &zone) {
        inPixels([&](float sx, float sy, const SDL_Rect &outer) {
            const SDL_Rect box = device(shape, sx, sy), wanted = device(zone, sx, sy), d = device(where, sx, sy);
            SDL_Rect limit;
            if (!SDL_IntersectRect(&wanted, &outer, &limit)) return;
            bands(box, radii(corners, sx, sy, box), limit, [&](int y, int h, float from, float to) {
                SDL_Rect a = {(int) lroundf(from), y, (int) lroundf(to) - (int) lroundf(from), h}, both;
                if (a.w <= 0 || !SDL_IntersectRect(&a, &limit, &both)) return;
                SDL_RenderSetClipRect(ren, &both);
                SDL_RenderCopy(ren, picture, src, &d);
            });
            SDL_RenderSetClipRect(ren, nullptr);
        });
    }
    void gradient(const litehtml::background_layer &l, paint::Gradient g, const std::vector<litehtml::background_layer::color_point> &points,
                  const litehtml::clipping *clip_) {
        const int w = (int) ((float) l.clip_box.width + 0.5f), h = (int) ((float) l.clip_box.height + 0.5f);
        if (w <= 0 || h <= 0 || points.empty()) return;
        std::string key = std::to_string(g.kind) + " " + std::to_string(w) + "x" + std::to_string(h) + " " +
                          std::to_string((int) g.x0) + " " + std::to_string((int) g.y0) + " " + std::to_string((int) g.x1) + " " +
                          std::to_string((int) g.y1);
        for (const auto &p : points) {
            g.stops.push_back({p.offset, {p.color.red, p.color.green, p.color.blue, p.color.alpha}});
            key += " " + std::to_string((int) (p.offset * 1000)) + ":" +
                   std::to_string((unsigned) p.color.red << 24 | p.color.green << 16 | p.color.blue << 8 | p.color.alpha);
        }
        auto found = gradients.find(key);
        if (found == gradients.end()) {
            if (gradients.size() >= 64) {
                for (auto &t : gradients) SDL_DestroyTexture(t.second);
                gradients.clear();
            }
            int tw = 0, th = 0;
            paint::size(g, w, h, tw, th);
            std::vector<uint8_t> pixels((size_t) tw * th * 4);
            paint::fill(pixels.data(), tw, th, w, h, g);
            SDL_Texture *t = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STATIC, tw, th);
            if (t) {
                SDL_UpdateTexture(t, nullptr, pixels.data(), tw * 4);
                SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
                SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
            }
            found = gradients.emplace(key, t).first;
        }
        if (!found->second) return;
        Clip visible(clip_);
        copyShaped(found->second, nullptr, l.clip_box, l.border_box, l.border_radius, l.clip_box);
    }

    // Taille d'affichage d'une image, quand elle differe de la taille de sa texture
    static void logicalSize(SDL_Texture *t, int w, int h) {
        if (t && w > 0 && h > 0 && w < 65536 && h < 65536) SDL_SetTextureUserData(t, (void *) (uintptr_t) ((uintptr_t) w << 16 | h));
    }
    // Un SVG dessine a la taille voulue (0 : celle qu'il annonce)
    static SDL_Texture *vector(const std::string &svg, int w, int h) {
        SDL_RWops *rw = SDL_RWFromConstMem(svg.data(), svg.size());
        SDL_Surface *sf = rw ? IMG_LoadSizedSVG_RW(rw, w, h) : nullptr;
        if (rw) SDL_RWclose(rw);
        if (!sf) return nullptr;
        SDL_Texture *t = SDL_CreateTextureFromSurface(ren, sf);
        SDL_FreeSurface(sf);
        if (t) SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
        return t;
    }
    SDL_Texture *reuse(const std::string &key) {
        auto found = kept().find(key);
        if (found == kept().end()) return nullptr;
        SDL_Texture *t = found->second;
        kept().erase(found);
        return t;
    }
public:
    static void forgetImages() {
        for (auto &old : kept()) SDL_DestroyTexture(old.second);
        kept().clear();
    }
private:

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
        SDL_RWops *rw = SDL_RWFromConstMem(d.data(), d.size());
        if (!rw) return nullptr;
        if (IMG_isSVG(rw)) { // les petites icones sont dessinees plus grandes pour rester nettes
            SDL_RWclose(rw);
            int w = 0, h = 0;
            webfont::svgSize(d, w, h);
            if (w <= 0 || h <= 0) return vector(d, 0, 0);
            const int big = std::max(w, h);
            const float k = big > 1280 ? 1280.0f / big : big < 128 ? 3 : big < 512 ? 2 : 1;
            SDL_Texture *t = vector(d, std::max(1, (int) (w * k)), std::max(1, (int) (h * k)));
            logicalSize(t, w, h);
            return t;
        }
        SDL_Surface *sf = IMG_Load_RW(rw, 1);
        if (!sf) return nullptr;
        const int w = sf->w, h = sf->h;
        if (w > 1600 || h > 2400) { // une enorme image est reduite : elle prendrait des dizaines de Mo
            const float k = std::min(1600.0f / w, 2400.0f / h);
            SDL_Surface *from = SDL_ConvertSurfaceFormat(sf, SDL_PIXELFORMAT_RGBA32, 0),
                        *small = SDL_CreateRGBSurfaceWithFormat(0, std::max(1, (int) (w * k)), std::max(1, (int) (h * k)), 32, SDL_PIXELFORMAT_RGBA32);
            if (from && small) {
                SDL_SetSurfaceBlendMode(from, SDL_BLENDMODE_NONE);
                SDL_BlitScaled(from, nullptr, small, nullptr);
                std::swap(sf, small);
            }
            SDL_FreeSurface(from);
            SDL_FreeSurface(small);
        }
        SDL_Texture *t = SDL_CreateTextureFromSurface(ren, sf);
        if (t && (sf->w != w || sf->h != h)) logicalSize(t, w, h);
        SDL_FreeSurface(sf);
        return t;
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
    static SDL_Texture *picture(const std::string &data) { return decode(data); }
    bool wantsText = false; // un champ de texte vient d'etre touche
    std::string fieldValue;

    // Liste deroulante <select> : litehtml demande a l'application d'afficher les choix (main.cpp les dessine)
    struct Choice { std::string label; int index; bool disabled, selected, group; }; // group : titre d'<optgroup>
    std::vector<Choice> choices; // vide : pas de liste ouverte
    bool show_select_popup(const litehtml::element::ptr &el, const char *, const litehtml::select_control_data &data) override {
        choices.clear();
        selectElement = el;
        selectData = data;
        for (const auto &group : data.groups) {
            if (!group.label.empty()) choices.push_back({group.label, -1, true, false, true});
            for (const auto &o : group.options) choices.push_back({o.label, o.index, o.disabled || group.disabled, o.selected, false});
        }
        return !choices.empty();
    }
    void closeChoices() { choices.clear(); selectElement = nullptr; }
    void choose(int index) {
        if (!selectElement || index < 0) return closeChoices();
        std::vector<litehtml::element::ptr> options; // dans l'ordre de la page, comme les numeros de litehtml
        for (const auto &child : selectElement->children()) {
            const std::string tag = child->get_tagName() ? child->get_tagName() : "";
            if (tag == "option") options.push_back(child);
            else if (tag == "optgroup")
                for (const auto &o : child->children())
                    if (o->get_tagName() && !strcmp(o->get_tagName(), "option")) options.push_back(o);
        }
        // l'attribut suit le choix : sans lui, un restyle (scripts) reviendrait au choix d'origine
        for (int i = 0; i < (int) options.size(); i++) {
            if (i == index) options[i]->set_attr("selected", "");
            else options[i]->remove_attr("selected");
        }
        bool changed = false;
        for (auto &group : selectData.groups)
            for (auto &o : group.options) {
                if (o.selected != (o.index == index)) changed = true;
                o.selected = o.index == index;
            }
        const litehtml::element::ptr el = selectElement;
        el->update_focused(litehtml::control_data(selectData));
        closeChoices();
        drawn = -1;
        if (changed) js::changed(el); // evenements input et change de la page
    }
private:
    litehtml::element::ptr selectElement;
    litehtml::select_control_data selectData;
public:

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
        js::prepare(page.url);
        closeChoices();
        base = page.url;
        doc = nullptr;
        shelve();
        dropDrawings();
        faces.clear();
        fontTime = imageTime = 0;
        if (fontBytes > 6 * 1024 * 1024) { // les polices des pages precedentes prennent trop de place
            closeFonts();
            fontFiles.clear();
            fontBytes = 0;
        }
        if (page.url.compare(0, 4, "http") == 0) webfont::parse(webfont::styles(page.html), page.url, resolveFrom, faces);
        // cache les emplacements publicitaires les plus courants
        const char *hide = adblock ? "ins.adsbygoogle, .adsbygoogle, .ad-banner, .ad-container, .advertisement, "
            "[id^=\"google_ads\"], [id^=\"div-gpt-ad\"] { display: none !important; }" : "";
        if (page.url.compare(0, 4, "http") == 0) prefetch(page.url, page.html);
        // theme force : sur les sites selon le reglage, sur les pages internes comme l'application
        int theme = page.url.compare(0, 4, "http") == 0 ? pageTheme : darkUi ? 1 : 0;
        darkPage = theme == 1;
        std::string css = std::string(hide) + "canvas{display:inline-block}"
            "video{display:inline-block;width:640px;max-width:100%;height:360px;background-color:#101014;"
            "background-image:url(wiiu-video);background-size:100% 100%}video *{display:none}";
        holed = false;
        videoElement = nullptr;
        videoSought = 0;
        if (theme) {
            const char *back = darkPage ? "#15181d" : "#ffffff", *ink = darkPage ? "#e4e6eb" : "#1e1e23",
                       *link = darkPage ? "#7ab8ff" : "#0b57d0", *box = darkPage ? "#262b33" : "#f2f2f2";
            css += std::string("*{background-color:transparent !important;color:") + ink + " !important}"
                   "html,body{background-color:" + back + " !important}a,a *{color:" + link + " !important}"
                   "input,textarea,select,button{background-color:" + box + " !important}";
        }
        const std::string shownHtml = webfont::videoSizes(webfont::audioLinks(withoutNoscript(page.html), base, resolveFrom, tr("Play audio", "Écouter")));
        doc = litehtml::document::createFromString(frames(shownHtml).c_str(), this, litehtml::master_css, css);
        if (doc) doc->render(width());
        if (doc && page.url.compare(0, 4, "http") == 0) {
            js::textMask = [this](const std::string &t, float size, bool bold, bool italic) { return textMask(t, size, bold, italic); };
            js::imagePixels = imagePixels;
            js::run(doc, base, page.url, page.html);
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
        // la page de YouTube change sans cesse : la redessiner moins souvent, et pas du tout sous la video en plein ecran
        if (js::dirty && doc && !frozen && SDL_GetTicks() - last >= (js::bigStack ? 2000u : 200u)) {
            js::dirty = false;
            const std::string kept = base; // <base href> ne doit pas s'appliquer deux fois
            const auto redo = [&] {
                doc->restyle();
                base = kept;
                doc->render(width());
            };
            if (js::needsStack()) js::onStack(redo);
            else redo();
            drawn = -1;
            last = SDL_GetTicks();
        }
        for (auto &t : canvasPictures) { // un canvas deja affiche a ete redessine
            if (t.first > (int) js::canvases.size() || !js::canvases[t.first - 1]->dirty) continue;
            canvas::Canvas &cv = *js::canvases[t.first - 1];
            if (canvasTexture(t.first)) SDL_UpdateTexture(t.second, nullptr, cv.pixels.data(), cv.w * 4);
            cv.dirty = false;
            drawn = -1;
        }
        std::string url;
        url.swap(js::navigation);
        return url;
    }
    int maxScroll() const { int h = doc ? (int) (float) doc->height() : 0; return h > height() ? h - height() : 0; }

    // place de la page quand elle est avec le reste de l'interface, et mode plein ecran (tele)
    int areaX = 0, areaW = 1280;
    bool full = false;
    bool frozen = false; // la page est cachee par une video : inutile de la refaire
    int stripH = 0; // place prise en haut par la barre des onglets
    void place() {
        VX = full ? 0 : areaX;
        VW = full ? 1280 : areaW;
        VY = full ? 0 : 80;
        VH = full ? 720 : 640 - stripH;
        if (doc) doc->render(width());
        drawn = -1;
    }
    void setArea(int x, int w) {
        areaX = x;
        areaW = w;
        place();
    }
    void setStrip(int h) {
        if (h == stripH) return;
        stripH = h;
        place();
    }
    bool setFull(bool f) {
        if (f == full) return false;
        full = f;
        place();
        return true;
    }
    void setZoom(float z) {
        zoom = z;
        if (doc) doc->render(width());
        drawn = -1;
    }

    // Le premier <video> assez grand : sa place a l'ecran, et dans la page
    bool videoBox(int scroll, SDL_Rect &shown, litehtml::position &element) const {
        if (!doc || !doc->root()) return false;
        // chercher dans toute la page a chaque image la ralentirait : deux fois par seconde au plus
        if ((!videoElement || (float) videoElement->get_placement().width < 120) && SDL_GetTicks() - videoSought >= 500) {
            videoSought = SDL_GetTicks();
            videoElement = nullptr;
            for (const auto &e : doc->root()->select_all("video"))
                if ((float) e->get_placement().width >= 120) { videoElement = e; break; }
        }
        if (!videoElement) return false;
        const litehtml::position p = videoElement->get_placement();
        if ((float) p.width < 120) return false;
        element = p;
        shown = onScreen(p, scroll);
        if ((float) p.height < 70) shown.h = shown.w * 9 / 16; // hauteur donnee par le site de facon non calculee ici
        return true;
    }
    // le dernier toucher etait-il sur la video elle-meme (et non sur un bouton pose dessus) ?
    bool overVideo() const {
        if (!doc) return false;
        for (auto e = std::const_pointer_cast<litehtml::element>(doc->get_over_element()); e; e = e->parent())
            if (e->get_tagName() && !strcmp(e->get_tagName(), "video")) return true;
        return false;
    }
    void setHole(const litehtml::position *p) {
        if (!p && !holed) return;
        if (p && holed && (float) p->x == (float) hole.x && (float) p->y == (float) hole.y && (float) p->width == (float) hole.width && (float) p->height == (float) hole.height) return;
        holed = p != nullptr;
        if (p) hole = *p;
        drawn = -1;
    }

    void paint(int scroll) {
        if (!tex) tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGBA8888, SDL_TEXTUREACCESS_TARGET, 1280, 720);
        SDL_SetTextureBlendMode(tex, holed ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
        drawScroll = scroll;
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
        SDL_Rect part = {0, 0, VW, VH}, d = {VX, VY, VW, VH};
        SDL_RenderCopy(ren, tex, &part, &d);
    }
    // Recherche dans la page : les textes sont mis bout a bout, puis on retrouve ou est chaque occurrence
    struct Leaf { size_t at; litehtml::position box; };
    static void leaves(const litehtml::element::ptr &e, std::string &all, std::vector<Leaf> &out, int depth) {
        if (!e || depth > 200 || all.size() > 400000) return;
        const char *name = e->get_tagName();
        const std::string tag = name ? name : "";
        if (tag == "script" || tag == "style" || tag == "head" || tag == "title") return;
        if (!e->html_attributes() && e->children().empty()) { // texte ou espace
            std::string piece;
            e->get_text(piece);
            if (piece.empty()) return;
            const litehtml::position box = e->get_placement();
            if ((float) box.width <= 0 && piece.find_first_not_of(" \t\r\n") != std::string::npos) return; // cache
            for (char &c : piece) c = isspace((unsigned char) c) ? ' ' : tolower((unsigned char) c);
            out.push_back({all.size(), box});
            all += piece;
            return;
        }
        for (const auto &child : e->children()) leaves(child, all, out, depth + 1);
    }
    std::vector<litehtml::position> search(const std::string &wanted) const {
        std::vector<litehtml::position> hits;
        std::string needle = wanted, all;
        for (char &c : needle) c = tolower((unsigned char) c);
        if (!doc || needle.empty()) return hits;
        std::vector<Leaf> list;
        leaves(doc->root(), all, list, 0);
        size_t leaf = 0;
        for (size_t at = all.find(needle); at != std::string::npos && hits.size() < 500; at = all.find(needle, at + needle.size())) {
            while (leaf + 1 < list.size() && list[leaf + 1].at <= at) leaf++;
            litehtml::position box = list[leaf].box;
            for (size_t k = leaf + 1; k < list.size() && list[k].at < at + needle.size(); k++) // sur la meme ligne
                if ((float) list[k].box.y == (float) box.y && (float) list[k].box.width > 0)
                    box.width = list[k].box.x + list[k].box.width - box.x;
            hits.push_back(box);
        }
        return hits;
    }
    // ou se trouve ce rectangle de la page a l'ecran, et comment l'amener en vue
    SDL_Rect onScreen(const litehtml::position &p, int scroll) const {
        return {VX + (int) ((float) p.x * zoom), VY + (int) (((float) p.y - scroll) * zoom), (int) ((float) p.width * zoom), (int) ((float) p.height * zoom)};
    }
    int scrollFor(const litehtml::position &p) const {
        return std::max(0, std::min((int) (float) p.y - height() / 3, maxScroll()));
    }

    std::string click(int x, int y, int scroll) {
        clicked.clear();
        if (doc && x >= VX && x < VX + VW && y >= VY && y < VY + VH) {
            auto redraw = [](const litehtml::position &) {};
            int px = (int) ((x - VX) / zoom), py = (int) ((y - VY) / zoom);
            js::pointer(px, py + scroll);
            doc->on_lbutton_down(px, py + scroll, px, py, redraw);
            doc->on_lbutton_up(px, py + scroll, px, py, redraw);
            auto over = std::const_pointer_cast<litehtml::element>(doc->get_over_element());
            if (js::click(over)) { // la page a appele preventDefault()
                clicked.clear();
                pendingPost.clear();
                closeChoices();
            }
            // <summary> ouvre ou ferme son <details> : litehtml change l'attribut sans refaire la mise en page
            for (auto e = over; e; e = e->parent())
                if (e->get_tagName() && !strcmp(e->get_tagName(), "summary")) {
                    const std::string kept = base;
                    doc->restyle();
                    base = kept;
                    doc->render(width());
                    break;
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
        const bool bold = d.weight >= 600, italic = d.style == litehtml::font_style_italic;
        const int underline = (d.decoration_line & litehtml::text_decoration_line_underline) ? TTF_STYLE_UNDERLINE : 0;
        const int style = (bold ? TTF_STYLE_BOLD : 0) | (italic ? TTF_STYLE_ITALIC : 0) | underline;
        // la premiere famille fournie par la page et utilisable ; sinon la police de la console
        Font *f = nullptr;
        for (const std::string &family : webfont::families(d.family)) {
            const webfont::Face *face = webfont::pick(faces, family, d.weight, italic);
            if (!face) continue;
            // gras ou italique imites seulement si la police choisie ne l'est pas deja
            const int extra = (bold && face->high < 600 ? TTF_STYLE_BOLD : 0) | (italic && !face->italic ? TTF_STYLE_ITALIC : 0) | underline;
            for (const std::string &url : face->urls) {
                const std::string key = url + "|" + std::to_string(size) + "|" + std::to_string(extra);
                auto found = fonts.find(key);
                if (found != fonts.end()) { f = &found->second; break; }
                const std::string *data = fontFile(url);
                if (!data) continue;
                TTF_Font *made = TTF_OpenFontRW(SDL_RWFromConstMem(data->data(), data->size()), 1, size);
                if (!made) continue;
                TTF_SetFontStyle(made, extra);
                f = &fonts[key];
                f->main = made;
                f->back = systemFont(size, style);
                break;
            }
            if (f) break;
        }
        if (!f) {
            f = &fonts["|" + std::to_string(size) + "|" + std::to_string(style)];
            if (!f->main) f->main = systemFont(size, style);
        }
        if (!f->main) return 0;
        if (fm) {
            fm->font_size = size;
            fm->height = TTF_FontHeight(f->main);
            fm->ascent = TTF_FontAscent(f->main);
            fm->descent = -TTF_FontDescent(f->main);
            fm->x_height = fm->ascent / 2;
            fm->ch_width = size / 2;
        }
        return (litehtml::uint_ptr) f;
    }
    void delete_font(litehtml::uint_ptr) override {} // les polices restent en cache
    litehtml::pixel_t text_width(const char *t, litehtml::uint_ptr f) override {
        int w = 0, h = 0;
        if (f) TTF_SizeUTF8(choose((Font *) f, t), t, &w, &h);
        return w;
    }
    void draw_text(litehtml::uint_ptr, const char *t, const litehtml::draw_text_opt &o) override {
        if (!o.font || !*t || !o.color.alpha) return;
        Clip visible(o.clip);
        SDL_Surface *sf = TTF_RenderUTF8_Blended(choose((Font *) o.font, t), t,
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
        if (!c.alpha) return;
        if (rounded(l.border_radius)) fillRound(l.border_box, l.border_radius, l.clip_box, c);
        else fill(l.clip_box, c);
    }
    void draw_image(litehtml::uint_ptr, const litehtml::background_layer &l, litehtml::uint_ptr id,
                    const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (!id) return;
        if (id == VIDEO_HOLE) {
            if (!holed) return;
            const float ox = (float) l.border_box.x - (float) hole.x, oy = (float) l.border_box.y - ((float) hole.y - drawScroll);
            if (ox < -24 || ox > 24 || oy < -24 || oy > 24) return; // une autre video de la page
            const SDL_Rect r = rect(l.border_box);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_NONE);
            SDL_SetRenderDrawColor(ren, 0, 0, 0, 0);
            SDL_RenderFillRect(ren, &r);
            SDL_SetRenderDrawBlendMode(ren, SDL_BLENDMODE_BLEND);
            return;
        }
        SDL_Texture *t = isCanvas(id) ? canvasTexture(id >> 1) : (SDL_Texture *) id;
        if (!t) return;
        SDL_Rect clip = rect(l.clip_box), d = rect(l.origin_box), src = {0, 0, 0, 0};
        SDL_QueryTexture(t, nullptr, nullptr, &src.w, &src.h);
        if (l.repeat == litehtml::background_repeat_no_repeat && d.w > 0 && d.h > 0 && !isCanvas(id)) { // un canvas, lui, s'etire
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
        if (rounded(l.border_radius)) copyShaped(t, &src, l.origin_box, l.border_box, l.border_radius, l.clip_box);
        else SDL_RenderCopy(ren, t, &src, &d);
    }
    void draw_linear_gradient(litehtml::uint_ptr, const litehtml::background_layer &l,
                              const litehtml::background_layer::linear_gradient &g,
                              const litehtml::clipping *clip_) override {
        const float x = (float) l.clip_box.x, y = (float) l.clip_box.y;
        gradient(l, {paint::LINEAR, g.start.x - x, g.start.y - y, g.end.x - x, g.end.y - y, {}}, g.color_points, clip_);
    }
    void draw_radial_gradient(litehtml::uint_ptr, const litehtml::background_layer &l,
                              const litehtml::background_layer::radial_gradient &g, const litehtml::clipping *clip_) override {
        const float x = (float) l.clip_box.x, y = (float) l.clip_box.y;
        gradient(l, {paint::RADIAL, g.position.x - x, g.position.y - y, g.radius.x, g.radius.y, {}}, g.color_points, clip_);
    }
    void draw_conic_gradient(litehtml::uint_ptr, const litehtml::background_layer &l,
                             const litehtml::background_layer::conic_gradient &g, const litehtml::clipping *clip_) override {
        const float x = (float) l.clip_box.x, y = (float) l.clip_box.y;
        gradient(l, {paint::CONIC, g.position.x - x, g.position.y - y, g.angle, 0, {}}, g.color_points, clip_);
    }
    // <svg> en ligne : garde tel quel, dessine a sa taille d'affichage
    litehtml::uint_ptr svg_load(const char *code) override {
        const std::string svg = code ? code : "";
        if (svg.empty() || svg.size() > 300000) return 0;
        auto found = svgIds.find(svg);
        if (found != svgIds.end()) return found->second;
        if (svgs.size() >= 300) return 0;
        svgs.push_back(svg);
        return svgIds[svg] = svgs.size();
    }
    litehtml::size svg_size(litehtml::uint_ptr id) override {
        int w = 0, h = 0;
        if (id && id <= svgs.size()) webfont::svgSize(svgs[id - 1], w, h);
        litehtml::size sz;
        sz.width = w > 0 ? w : 300;
        sz.height = h > 0 ? h : 150;
        return sz;
    }
    void svg_draw(litehtml::uint_ptr, litehtml::uint_ptr id, const litehtml::position &p, const litehtml::web_color &color,
                  const litehtml::svg_paint &filled, const litehtml::clipping *clip_) override {
        if (!id || id > svgs.size()) return;
        float sx = 1, sy = 1;
        SDL_RenderGetScale(ren, &sx, &sy);
        const int w = std::min(1280, (int) ((float) p.width * sx + 0.5f)), h = std::min(1280, (int) ((float) p.height * sy + 0.5f));
        if (w <= 0 || h <= 0) return;
        auto hex = [](const litehtml::web_color &c) {
            char out[8];
            snprintf(out, sizeof out, "#%02x%02x%02x", c.red, c.green, c.blue);
            return std::string(out);
        };
        const std::string ink = hex(color), fill = filled.type == litehtml::svg_paint::paint_none ? "none" :
            filled.type == litehtml::svg_paint::paint_color ? hex(filled.color) : "";
        const std::string key = std::to_string(id) + " " + std::to_string(w) + "x" + std::to_string(h) + " " + ink + fill;
        auto found = svgPictures.find(key);
        if (found == svgPictures.end()) {
            if (svgPictures.size() >= 200) {
                for (auto &t : svgPictures) SDL_DestroyTexture(t.second);
                svgPictures.clear();
            }
            found = svgPictures.emplace(key, vector(webfont::svgColored(svgs[id - 1], ink, fill), w, h)).first;
        }
        if (!found->second) return;
        Clip visible(clip_);
        SDL_Rect d = rect(p);
        int tw = 0, th = 0; // l'image garde ses proportions, centree dans la place prevue
        SDL_QueryTexture(found->second, nullptr, nullptr, &tw, &th);
        const int dw = std::min(d.w, (int) (tw / sx + 0.5f)), dh = std::min(d.h, (int) (th / sy + 0.5f));
        d = {d.x + (d.w - dw) / 2, d.y + (d.h - dh) / 2, dw, dh};
        SDL_SetTextureAlphaMod(found->second, color.alpha);
        SDL_RenderCopy(ren, found->second, nullptr, &d);
    }
    void draw_combobox_marker(litehtml::uint_ptr, const litehtml::position &p, const litehtml::web_color &c,
                              const litehtml::clipping *clip_) override {
        Clip visible(clip_); // un chevron vers le bas
        SDL_SetRenderDrawColor(ren, c.red, c.green, c.blue, c.alpha);
        const int w = std::max(6, std::min((int) (float) p.width, (int) (float) p.height)), x = (int) (float) p.x + ((int) (float) p.width - w) / 2,
                  y = (int) (float) p.y + ((int) (float) p.height - w / 2) / 2;
        for (int i = 0; i < 2; i++) {
            SDL_RenderDrawLine(ren, x, y + i, x + w / 2, y + w / 2 + i);
            SDL_RenderDrawLine(ren, x + w / 2, y + w / 2 + i, x + w, y + i);
        }
    }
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
        if (method == "post") pendingPost = query, postTarget = url;
        else url = url.substr(0, url.find_first_of("?#")) + "?" + query;
        clicked = url;
    }
    void on_mouse_event(const litehtml::element::ptr &, litehtml::mouse_event) override {}
    void draw_borders(litehtml::uint_ptr, const litehtml::borders &b, const litehtml::position &p, bool,
                      const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (rounded(b.radius)) { roundBorders(b, p); return; }
        if ((float) b.top.width > 0 && b.top.style > litehtml::border_style_hidden)
            fill({p.x, p.y, p.width, b.top.width}, b.top.color);
        if ((float) b.bottom.width > 0 && b.bottom.style > litehtml::border_style_hidden)
            fill({p.x, p.y + p.height - b.bottom.width, p.width, b.bottom.width}, b.bottom.color);
        if ((float) b.left.width > 0 && b.left.style > litehtml::border_style_hidden)
            fill({p.x, p.y, b.left.width, p.height}, b.left.color);
        if ((float) b.right.width > 0 && b.right.style > litehtml::border_style_hidden)
            fill({p.x + p.width - b.right.width, p.y, b.right.width, p.height}, b.right.color);
    }
    // Bordures d'une boite arrondie : un anneau entre la forme exterieure et la forme interieure
    static void roundBorders(const litehtml::borders &b, const litehtml::position &p) {
        inPixels([&](float sx, float sy, const SDL_Rect &outer) {
            const SDL_Rect box = device(p, sx, sy);
            const paint::Radii r = radii(b.radius, sx, sy, box);
            auto thickness = [&](const litehtml::border &side, float scale) {
                return (float) side.width > 0 && side.style > litehtml::border_style_hidden
                           ? std::max(1, (int) lroundf((float) side.width * scale)) : 0;
            };
            const int left = thickness(b.left, sx), right = thickness(b.right, sx), top = thickness(b.top, sy), bottom = thickness(b.bottom, sy);
            if (!left && !right && !top && !bottom) return;
            const float w = std::max(0, box.w - left - right), h = std::max(0, box.h - top - bottom);
            const paint::Radii in = {std::max(0.0f, r.tlx - left), std::max(0.0f, r.tly - top), std::max(0.0f, r.trx - right),
                                     std::max(0.0f, r.try_ - top), std::max(0.0f, r.brx - right), std::max(0.0f, r.bry - bottom),
                                     std::max(0.0f, r.blx - left), std::max(0.0f, r.bly - bottom)};
            const int upper = std::min(box.h, std::max((int) std::ceil(std::max(r.tly, r.try_)), top)),
                      lower = std::min(box.h - upper, std::max((int) std::ceil(std::max(r.bly, r.bry)), bottom));
            auto row = [&](int j) {
                const int y = box.y + j;
                if (y < outer.y || y >= outer.y + outer.h) return;
                const paint::Span out = paint::span(j, box.w, box.h, r);
                if (j >= top && j < box.h - bottom) {
                    const paint::Span hole = paint::span(j - top, w, h, in);
                    if (left) line(y, 1, box.x + out.left, box.x + left + hole.left, b.left.color, outer);
                    if (right) line(y, 1, box.x + left + hole.right, box.x + out.right, b.right.color, outer);
                } else
                    line(y, 1, box.x + out.left, box.x + out.right, j < top ? b.top.color : b.bottom.color, outer);
            };
            for (int j = 0; j < upper; j++) row(j);
            for (int j = box.h - lower; j < box.h; j++) row(j);
            const int middle = box.h - upper - lower;
            if (left) line(box.y + upper, middle, box.x, box.x + left, b.left.color, outer);
            if (right) line(box.y + upper, middle, box.x + box.w - right, box.x + box.w, b.right.color, outer);
        });
    }
    void draw_list_marker(litehtml::uint_ptr, const litehtml::list_marker &m, const litehtml::clipping *clip_) override {
        Clip visible(clip_);
        if (m.marker_type == litehtml::list_style_type_disc) { // une pastille ronde
            const float half = (float) m.pos.width / 2;
            litehtml::border_radiuses r;
            r.top_left_x = r.top_left_y = r.top_right_x = r.top_right_y = half;
            r.bottom_right_x = r.bottom_right_y = r.bottom_left_x = r.bottom_left_y = half;
            fillRound(m.pos, r, m.pos, m.color);
        } else fill(m.pos, m.color);
    }
    litehtml::pixel_t pt_to_px(float pt) const override { return pt * 4 / 3; }
    litehtml::pixel_t get_default_font_size() const override { return 22; }
    const char *get_default_font_name() const override { return "wiiu"; }
    litehtml::uint_ptr load_image(const std::string &src, const std::string &from, bool) override {
        if (src == "wiiu-video") return VIDEO_HOLE;
        if (src.compare(0, 12, "wiiu-canvas:") == 0) return (litehtml::uint_ptr) atoi(src.c_str() + 12) << 1 | 1;
        if (src.compare(0, 11, "wiiu-frame:") == 0) { // image d.un cadre
            const size_t n = atoi(src.c_str() + 11);
            if (n >= frameList.size()) return 0;
            const FrameInfo &wanted = frameList[n];
            auto found = images.find("frame|" + wanted.url + "|" + std::to_string(wanted.w) + "x" + std::to_string(wanted.h));
            if (found == images.end()) {
                const FrameInfo &f = frameList[n];
                const std::string key = "frame|" + f.url + "|" + std::to_string(f.w) + "x" + std::to_string(f.h);
                SDL_Texture *t = reuse(key);
                found = images.emplace(key, t ? t : renderFrame(f)).first;
            }
            return (litehtml::uint_ptr) found->second;
        }
        const bool inlined = src.compare(0, 5, "data:") == 0; // image ecrite dans la page elle-meme
        std::string url = inlined ? "data:" + std::to_string(std::hash<std::string>()(src)) + ":" + std::to_string(src.size())
                                  : fullUrl(src.c_str(), from.c_str());
        if (url.empty()) return 0;
        auto found = images.find(url);
        if (found == images.end()) {
            // jusqu'a 150 images par page et 96 Mo ; une page tres lente n'attend pas plus de 12 s
            if (images.size() >= 150 || imageBytes >= 96 * 1024 * 1024) return 0;
            SDL_Texture *t = reuse(url);
            if (!t) {
                if (inlined) t = decode(webfont::dataUrl(src));
                else {
                    if (imageTime >= 12000) return 0;
                    const Uint32 start = SDL_GetTicks();
                    t = decode(resource(url));
                    imageTime += SDL_GetTicks() - start;
                }
            }
            imageBytes += weight(t);
            found = images.emplace(url, t).first;
        }
        return (litehtml::uint_ptr) found->second;
    }
    void get_image_size(litehtml::uint_ptr id, litehtml::size &sz) override {
        int w = 0, h = 0;
        if (id == VIDEO_HOLE) {
            w = 16;
            h = 9;
        } else if (isCanvas(id)) {
            if (const canvas::Canvas *cv = canvasOf(id >> 1)) { w = cv->w; h = cv->h; }
        } else if (id) {
            const uintptr_t shown = (uintptr_t) SDL_GetTextureUserData((SDL_Texture *) id);
            if (shown) { w = shown >> 16; h = shown & 0xffff; }
            else SDL_QueryTexture((SDL_Texture *) id, nullptr, nullptr, &w, &h);
        }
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
        webfont::parse(text, full, resolveFrom, faces);
    }
    void get_viewport(litehtml::position &c) const override { c = litehtml::position(0, 0, width(), height()); }
    // litehtml cache les balises <script> au DOM : en faire des balises ordinaires (non affichees par la feuille de base)
    litehtml::element::ptr create_element(const char *tag, const litehtml::string_map &,
                                          const litehtml::document::ptr &document) override {
        return domTag(tag, document);
    }
    void get_media_features(litehtml::media_features &m) const override {
        m.type = litehtml::media_type_screen;
        m.width = m.device_width = width();
        m.height = m.device_height = height();
        m.color = 8;
        m.resolution = 96;
    }
    void get_language(std::string &l, std::string &c) const override { l = "fr"; c = "FR"; }
};
