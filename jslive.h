// Fonctions natives de jslive.js.h : canvas, images, WebSocket, Web Workers (inclus dans namespace js).
static std::vector<std::unique_ptr<canvas::Canvas>> canvases; // identifiant = position + 1
struct Pixels { int w = 0, h = 0; std::vector<uint8_t> rgba; };
static std::map<std::string, Pixels> pictures; // images dessinees dans les canvas
static size_t pictureBytes = 0;
// fournis par view.h, qui a les polices et le decodeur d'images
static std::function<canvas::Mask(const std::string &text, float size, bool bold, bool italic)> textMask;
static std::function<bool(const std::string &url, std::vector<uint8_t> &rgba, int &w, int &h)> imagePixels;

static canvas::Canvas *canvasAt(JSContext *c, JSValueConst v) {
    int32_t id = 0;
    JS_ToInt32(c, &id, v);
    return id > 0 && id <= (int) canvases.size() ? canvases[id - 1].get() : nullptr;
}
// Change une declaration de l'attribut style (les autres sont gardees)
static void styleProperty(const litehtml::element::ptr &e, const std::string &name, const std::string &value) {
    const char *old = e->get_attr("style");
    const std::string style = old ? old : "";
    std::string out;
    for (size_t at = 0; at < style.size();) {
        size_t end = style.find(';', at);
        if (end == std::string::npos) end = style.size();
        const std::string part = style.substr(at, end - at);
        at = end + 1;
        std::string key = part.substr(0, part.find(':'));
        key.erase(std::remove_if(key.begin(), key.end(), [](char ch) { return isspace((unsigned char) ch); }), key.end());
        if (!key.empty() && key != name) out += part + ";";
    }
    out += name + ":" + value;
    e->set_attr("style", out.c_str());
    dirty = true;
}
struct Placed { litehtml::element::ptr element; bool width = false, height = false; }; // ce qu'on a impose a la balise
static std::vector<Placed> placed;

// __cvnew(element) : prepare le canvas et le rend visible a sa place (une image de fond)
static JSValue canvasNew(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto e = node(c, a[0]);
    if (!e || !e->get_tagName() || strcmp(e->get_tagName(), "canvas") != 0 || canvases.size() >= 16) return JS_NewInt32(c, 0);
    const char *wa = e->get_attr("width"), *ha = e->get_attr("height");
    const int w = wa && atoi(wa) > 0 ? atoi(wa) : 300, h = ha && atoi(ha) > 0 ? atoi(ha) : 150;
    size_t total = (size_t) std::min(w, 1280) * std::min(h, 1280);
    for (const auto &other : canvases) total += (size_t) other->w * other->h;
    if (total > 6 * 1024 * 1024) return JS_NewInt32(c, 0);
    canvases.emplace_back(new canvas::Canvas(w, h));
    const int id = canvases.size();
    Placed p;
    p.element = e;
    const litehtml::position box = e->get_placement();
    p.width = (float) box.width < 1;
    p.height = (float) box.height < 1;
    if (p.width) { styleProperty(e, "width", std::to_string(canvases.back()->w) + "px"); styleProperty(e, "max-width", "100%"); }
    if (p.height) styleProperty(e, "height", std::to_string(canvases.back()->h) + "px");
    styleProperty(e, "background-image", "url(wiiu-canvas:" + std::to_string(id) + ")");
    styleProperty(e, "background-repeat", "no-repeat");
    styleProperty(e, "background-size", "100% 100%");
    placed.push_back(p);
    return JS_NewInt32(c, id);
}
// Les octets d'un texte, d'un ArrayBuffer ou d'un tableau type
static bool bytesOf(JSContext *c, JSValueConst v, std::string &out) {
    if (JS_IsString(v)) { out = str(c, v); size_t n = 0; const char *s = JS_ToCStringLen(c, &n, v); if (s) { out.assign(s, n); JS_FreeCString(c, s); } return true; }
    size_t size = 0;
    if (uint8_t *data = JS_GetArrayBuffer(c, &size, v)) { out.assign((const char *) data, size); return true; }
    JS_FreeValue(c, JS_GetException(c)); // ce n'etait pas un ArrayBuffer
    size_t offset = 0, length = 0, each = 0;
    JSValue buffer = JS_GetTypedArrayBuffer(c, v, &offset, &length, &each);
    if (JS_IsException(buffer)) { JS_FreeValue(c, JS_GetException(c)); return false; }
    uint8_t *data = JS_GetArrayBuffer(c, &size, buffer);
    const bool ok = data && offset + length <= size;
    if (ok) out.assign((const char *) data + offset, length);
    else JS_FreeValue(c, JS_GetException(c));
    JS_FreeValue(c, buffer);
    return ok;
}
static const Pixels *pictureAt(const std::string &url) {
    auto found = pictures.find(url);
    if (found == pictures.end()) {
        if (pictures.size() >= 100 || pictureBytes > 48 * 1024 * 1024 || !imagePixels) return nullptr;
        Pixels p;
        const Uint32 from = SDL_GetTicks();
        if (!imagePixels(url, p.rgba, p.w, p.h)) p = Pixels();
        deadline += SDL_GetTicks() - from; // le telechargement n'est pas du temps d'execution
        pictureBytes += p.rgba.size();
        found = pictures.emplace(url, std::move(p)).first;
    }
    return found->second.rgba.empty() ? nullptr : &found->second;
}
// __image(adresse) -> [largeur, hauteur] ou null
static JSValue image(JSContext *c, JSValueConst, int, JSValueConst *a) {
    const Pixels *p = pictureAt(str(c, a[0]));
    if (!p) return JS_NULL;
    JSValue arr = JS_NewArray(c);
    JS_SetPropertyUint32(c, arr, 0, JS_NewInt32(c, p->w));
    JS_SetPropertyUint32(c, arr, 1, JS_NewInt32(c, p->h));
    return arr;
}

// __cv(canvas, operation, arguments...)
static JSValue canvasCall(JSContext *c, JSValueConst, int argc, JSValueConst *a) {
    canvas::Canvas *cv = argc > 1 ? canvasAt(c, a[0]) : nullptr;
    if (!cv) return JS_UNDEFINED;
    const std::string op = str(c, a[1]);
    a += 2;
    argc -= 2;
    auto num = [&](int i) { double v = 0; if (i < argc && JS_ToFloat64(c, &v, a[i])) v = NAN; return (float) v; };
    auto finite = [&](int n) {
        if (argc < n) return false;
        for (int i = 0; i < n; i++)
            if (!std::isfinite(num(i))) return false;
        return true;
    };
    auto text = [&](int i) { return i < argc ? str(c, a[i]) : std::string(); };
    canvas::State &s = cv->state;
    if (op == "save") cv->save();
    else if (op == "restore") cv->restore();
    else if (op == "reset") cv->resize(cv->w, cv->h);
    else if (op == "beginPath") cv->beginPath();
    else if (op == "closePath") cv->closePath();
    else if (op == "moveTo" && finite(2)) cv->moveTo(num(0), num(1));
    else if (op == "lineTo" && finite(2)) cv->lineTo(num(0), num(1));
    else if (op == "rect" && finite(4)) cv->rect(num(0), num(1), num(2), num(3));
    else if (op == "roundRect" && finite(5)) cv->roundRect(num(0), num(1), num(2), num(3), num(4));
    else if (op == "arc" && finite(5) && num(2) >= 0) cv->arc(num(0), num(1), num(2), num(3), num(4), argc > 5 && JS_ToBool(c, a[5]) > 0);
    else if (op == "ellipse" && finite(7)) cv->ellipse(num(0), num(1), num(2), num(3), num(4), num(5), num(6), argc > 7 && JS_ToBool(c, a[7]) > 0);
    else if (op == "arcTo" && finite(5)) cv->arcTo(num(0), num(1), num(2), num(3), num(4));
    else if (op == "bezierCurveTo" && finite(6)) cv->bezier(num(0), num(1), num(2), num(3), num(4), num(5));
    else if (op == "quadraticCurveTo" && finite(4)) cv->quadratic(num(0), num(1), num(2), num(3));
    else if (op == "fill") cv->fill(argc > 0 && JS_ToBool(c, a[0]) > 0);
    else if (op == "stroke") cv->stroke();
    else if (op == "clip") cv->clip(argc > 0 && JS_ToBool(c, a[0]) > 0);
    else if (op == "fillRect" && finite(4)) cv->fillRect(num(0), num(1), num(2), num(3));
    else if (op == "strokeRect" && finite(4)) cv->strokeRect(num(0), num(1), num(2), num(3));
    else if (op == "clearRect" && finite(4)) cv->clearRect(num(0), num(1), num(2), num(3));
    else if (op == "translate" && finite(2)) s.m = s.m.then({1, 0, 0, 1, num(0), num(1)});
    else if (op == "scale" && finite(2)) s.m = s.m.then({num(0), 0, 0, num(1), 0, 0});
    else if (op == "rotate" && finite(1)) s.m = s.m.then({std::cos(num(0)), std::sin(num(0)), -std::sin(num(0)), std::cos(num(0)), 0, 0});
    else if (op == "transform" && finite(6)) s.m = s.m.then({num(0), num(1), num(2), num(3), num(4), num(5)});
    else if (op == "setTransform" && finite(6)) s.m = {num(0), num(1), num(2), num(3), num(4), num(5)};
    else if (op == "getTransform") {
        const float v[] = {s.m.a, s.m.b, s.m.c, s.m.d, s.m.e, s.m.f};
        JSValue arr = JS_NewArray(c);
        for (uint32_t i = 0; i < 6; i++) JS_SetPropertyUint32(c, arr, i, JS_NewFloat64(c, v[i]));
        return arr;
    } else if (op == "set") {
        const std::string name = text(0), value = text(1);
        const float v = num(1);
        if (name == "fillStyle" || name == "strokeStyle") {
            paint::Rgba color;
            if (!canvas::parseColor(value, color)) return JS_FALSE;
            canvas::Style &style = name == "fillStyle" ? s.fill : s.stroke;
            style = canvas::Style();
            style.color = color;
        } else if (name == "lineWidth") { if (!(v > 0) || !std::isfinite(v)) return JS_FALSE; s.lineWidth = std::min(v, 1000.0f); }
        else if (name == "globalAlpha") { if (!(v >= 0 && v <= 1)) return JS_FALSE; s.alpha = v; }
        else if (name == "font") canvas::parseFont(value, s.fontSize, s.bold, s.italic);
        else if (name == "textAlign") s.align = value == "center" ? 1 : value == "right" || value == "end" ? 2 : 0;
        else if (name == "textBaseline") s.baseline = value == "top" || value == "hanging" ? 1 : value == "middle" ? 2 : value == "bottom" || value == "ideographic" ? 3 : 0;
        else if (name == "globalCompositeOperation") s.composite = value == "destination-out" ? 1 : value == "lighter" ? 2 : 0;
        else if (name == "lineCap") s.cap = value == "round" ? 1 : value == "square" ? 2 : 0;
        return JS_TRUE;
    } else if (op == "gradient") { // quel style, genre, 6 nombres, puis des paires position / couleur
        canvas::Style &style = text(0) == "fillStyle" ? s.fill : s.stroke;
        style = canvas::Style();
        style.kind = (int) num(1);
        for (int i = 0; i < 6; i++) style.g[i] = std::isfinite(num(2 + i)) ? num(2 + i) : 0;
        for (int i = 8; i + 1 < argc && style.stops.size() < 64; i += 2) {
            paint::Rgba color;
            const float at = num(i);
            if (std::isfinite(at) && canvas::parseColor(text(i + 1), color)) style.stops.push_back({at, color});
        }
        std::stable_sort(style.stops.begin(), style.stops.end(), [](const paint::Stop &x, const paint::Stop &y) { return x.at < y.at; });
    } else if (op == "fillText" || op == "strokeText" || op == "measureText") {
        const std::string value = text(0).substr(0, 200);
        if (!textMask || value.empty()) return JS_NewInt32(c, 0);
        const canvas::Mask mask = textMask(value, s.fontSize, s.bold, s.italic);
        if (op == "measureText") return JS_NewInt32(c, mask.w);
        if (std::isfinite(num(1)) && std::isfinite(num(2))) cv->text(mask, num(1), num(2), op == "fillText" ? s.fill : s.stroke, num(3));
    } else if (op == "drawImage" || op == "drawCanvas") {
        canvas::Image source;
        std::vector<uint8_t> copy;
        if (op == "drawImage") {
            if (const Pixels *p = pictureAt(text(0))) source = {p->w, p->h, p->rgba.data()};
        } else if (const canvas::Canvas *from = argc ? canvasAt(c, a[0]) : nullptr) {
            if (from == cv) copy = from->pixels; // un canvas recopie sur lui-meme
            source = {from->w, from->h, from == cv ? copy.data() : from->pixels.data()};
        }
        a++;
        argc--;
        if (source.rgba && argc >= 8 && finite(8)) cv->drawImage(source, num(0), num(1), num(2), num(3), num(4), num(5), num(6), num(7));
        else if (source.rgba && argc >= 4 && finite(4)) cv->drawImage(source, 0, 0, source.w, source.h, num(0), num(1), num(2), num(3));
        else if (source.rgba && finite(2)) cv->drawImage(source, 0, 0, source.w, source.h, num(0), num(1), source.w, source.h);
    } else if (op == "getImageData" && finite(4)) {
        const int w = (int) num(2), h = (int) num(3);
        if (w <= 0 || h <= 0 || (long long) w * h > 1280 * 1280) return JS_NULL;
        std::vector<uint8_t> out((size_t) w * h * 4);
        cv->getPixels((int) num(0), (int) num(1), w, h, out.data());
        return JS_NewArrayBufferCopy(c, out.data(), out.size());
    } else if (op == "putImageData" && argc >= 5) {
        std::string data;
        const int w = (int) num(1), h = (int) num(2);
        if (w > 0 && h > 0 && (long long) w * h <= 1280 * 1280 && bytesOf(c, a[0], data) && data.size() >= (size_t) w * h * 4)
            cv->putPixels((const uint8_t *) data.data(), w, h, (int) num(3), (int) num(4));
    } else if (op == "size" && finite(2)) {
        const int before = cv->w, high = cv->h;
        cv->resize((int) num(0), (int) num(1)); // efface, meme a taille egale (les jeux s'en servent)
        for (size_t i = 0; i < canvases.size(); i++)
            if (canvases[i].get() == cv && (cv->w != before || cv->h != high)) { // la taille imposee a la balise suit
                if (placed[i].width) styleProperty(placed[i].element, "width", std::to_string(cv->w) + "px");
                if (placed[i].height) styleProperty(placed[i].element, "height", std::to_string(cv->h) + "px");
            }
    }
    return JS_UNDEFINED;
}

static std::map<int, int> socketOwner, workerOwner; // identifiant -> cadre qui l'a ouvert
// __wsopen(adresse, protocoles) -> identifiant, 0 si refuse
static JSValue socketOpen(JSContext *c, JSValueConst, int, JSValueConst *a) {
    const std::string url = str(c, a[0]);
    const bool secure = url.compare(0, 6, "wss://") == 0;
    if ((!secure && url.compare(0, 5, "ws://") != 0) || url.find("wbu.local") != std::string::npos) return JS_NewInt32(c, 0);
    const std::string asWeb = (secure ? "https://" : "http://") + url.substr(secure ? 6 : 5);
    if (blocked(asWeb) || (!secure && address.compare(0, 8, "https://") == 0)) return JS_NewInt32(c, 0); // pas de contenu mixte
    std::string origin = web::origin(address);
    origin = origin == "null" ? "" : web::header(origin);
    std::function<void(CURL *)> cookies;
    if (hostOf(asWeb) == hostOf(address)) { // les cookies ne partent que vers le site de la page
        const std::string jar = cookieFile();
        cookies = [jar](CURL *h) {
            std::lock_guard<std::mutex> held(web::cookieLock);
            curl_easy_setopt(h, CURLOPT_COOKIEFILE, jar.c_str());
            curl_easy_setopt(h, CURLOPT_COOKIELIST, "RELOAD");
        };
    }
    const int id = ws::open(url, origin, cookies, str(c, a[1]), "/vol/content/cacert.pem", "wwwiiu/" APP_VERSION);
    if (id) socketOwner[id] = currentFrame;
    return JS_NewInt32(c, id);
}
static JSValue socketSend(JSContext *c, JSValueConst, int, JSValueConst *a) {
    int32_t id = 0;
    JS_ToInt32(c, &id, a[0]);
    std::string data;
    if (bytesOf(c, a[1], data)) ws::send(id, data, JS_ToBool(c, a[2]) > 0);
    return JS_UNDEFINED;
}
static JSValue socketClose(JSContext *c, JSValueConst, int, JSValueConst *a) {
    int32_t id = 0, code = 1000;
    JS_ToInt32(c, &id, a[0]);
    JS_ToInt32(c, &code, a[1]);
    ws::close(id, code >= 1000 && code < 5000 ? code : 1000, str(c, a[2]));
    return JS_UNDEFINED;
}

// __wkstart(adresse, code ou null, module) -> identifiant, 0 si refuse
static JSValue workerStart(JSContext *c, JSValueConst, int, JSValueConst *a) {
    const std::string url = str(c, a[0]), page = address, agent = "wwwiiu/" APP_VERSION;
    std::string code;
    if (JS_IsString(a[1])) code = str(c, a[1]);
    else {
        if (web::origin(url) == "null" || web::origin(url) != web::origin(page) || blocked(url)) return JS_NewInt32(c, 0);
        const Uint32 from = SDL_GetTicks();
        code = resource(url);
        deadline += SDL_GetTicks() - from;
    }
    if (code.empty() || code.compare(0, 13, "<p class=err>") == 0) return JS_NewInt32(c, 0);
    // importScripts() et fetch() du worker : le site de la page seulement, sans cookies
    const workers::Loader load = [page, url, agent](const std::string &ref, std::string &out) {
        const std::string full = resolve(url, ref);
        return !full.empty() && web::origin(full) == web::origin(page) && web::fetch(page, full, "", "/vol/content/cacert.pem", agent, out);
    };
    const int id = workers::start(code, url, JS_ToBool(c, a[2]) > 0, load);
    if (id) workerOwner[id] = currentFrame;
    return JS_NewInt32(c, id);
}
static JSValue workerPost(JSContext *c, JSValueConst, int, JSValueConst *a) {
    int32_t id = 0;
    JS_ToInt32(c, &id, a[0]);
    return workers::send(id, c, a[1]) ? JS_UNDEFINED : JS_EXCEPTION;
}
static JSValue workerStop(JSContext *c, JSValueConst, int, JSValueConst *a) {
    int32_t id = 0;
    JS_ToInt32(c, &id, a[0]);
    workers::terminate(id);
    return JS_UNDEFINED;
}

// __digest("SHA-256", octets) -> ArrayBuffer, ou null
static JSValue digestOf(JSContext *c, JSValueConst, int, JSValueConst *a) {
    std::string data;
    if (!bytesOf(c, a[1], data) || data.size() > 16 * 1024 * 1024) return JS_NULL;
    const std::string out = sha::digest(str(c, a[0]), data);
    return out.empty() ? JS_NULL : JS_NewArrayBufferCopy(c, (const uint8_t *) out.data(), out.size());
}

// __mse(operation, tampon, valeur) : Media Source (mse.h)
static JSValue mediaSource(JSContext *c, JSValueConst, int argc, JSValueConst *a) {
    const std::string op = str(c, a[0]);
    int32_t id = 0;
    if (argc > 1) JS_ToInt32(c, &id, a[1]);
    if (op == "reset") mse::reset();
    else if (op == "supported") return JS_NewBool(c, argc > 2 && mse::supported(str(c, a[2])));
    else if (op == "add") return JS_NewInt32(c, mse::add());
    else if (op == "append" && argc > 2) {
        std::string data;
        const bool ok = bytesOf(c, a[2], data) && mse::append(id, data);
        if (verbose) logLine("mse append " + std::to_string(id) + " : " + std::to_string(data.size()) + (ok ? " ok" : " refuse"));
        return JS_NewBool(c, ok);
    } else if (op == "end") {
        std::lock_guard<std::mutex> held(mse::state.lock);
        mse::state.ended = true;
    } else if (op == "offset" && argc > 2) {
        double v = 0;
        JS_ToFloat64(c, &v, a[2]);
        if (std::isfinite(v)) mse::offset(id, v);
    } else if (op == "range") {
        double start = 0, end = 0;
        if (!mse::range(id, start, end)) return JS_NULL;
        JSValue arr = JS_NewArray(c);
        JS_SetPropertyUint32(c, arr, 0, JS_NewFloat64(c, start));
        JS_SetPropertyUint32(c, arr, 1, JS_NewFloat64(c, end));
        return arr;
    }
    return JS_UNDEFINED;
}

// Messages arrives des connexions et des workers : remis aux objets de la page
static void call(const char *name, int argc, JSValue *argv) {
    JSValue global = JS_GetGlobalObject(ctx), f = JS_GetPropertyStr(ctx, global, name);
    deadline = SDL_GetTicks() + 1000;
    JSValue result = JS_Call(ctx, f, JS_UNDEFINED, argc, argv);
    if (JS_IsException(result)) JS_FreeValue(ctx, JS_GetException(ctx));
    JS_FreeValue(ctx, result);
    JS_FreeValue(ctx, f);
    JS_FreeValue(ctx, global);
    for (int i = 0; i < argc; i++) JS_FreeValue(ctx, argv[i]);
}
static void deliver() {
    for (const ws::Event &e : ws::take()) {
        const int type = e.type == ws::OPENED ? 0 : e.type == ws::MESSAGE ? 1 : e.type == ws::CLOSED ? 2 : 3;
        JSValue args[4] = {JS_NewInt32(ctx, e.id), JS_NewInt32(ctx, type),
                           e.binary ? JS_NewArrayBufferCopy(ctx, (const uint8_t *) e.data.data(), e.data.size())
                                    : JS_NewStringLen(ctx, e.data.data(), e.data.size()),
                           JS_NewInt32(ctx, e.code)};
        call("__wsevent", 4, args);
    }
    for (const workers::Event &e : workers::take()) {
        JSValue data = e.type == workers::MESSAGE ? JS_ReadObject(ctx, e.data.data(), e.data.size(), JS_READ_OBJ_REFERENCE)
                                                  : JS_NewString(ctx, e.text.c_str());
        if (JS_IsException(data)) { JS_FreeValue(ctx, JS_GetException(ctx)); continue; }
        JSValue args[3] = {JS_NewInt32(ctx, e.id), JS_NewInt32(ctx, e.type == workers::MESSAGE ? 0 : 1), data};
        call("__wkevent", 3, args);
    }
}
// Page quittee : connexions coupees, workers arretes, images oubliees
static void stopLive() {
    for (auto it = socketOwner.begin(); it != socketOwner.end();)
        if (it->second == currentFrame) { ws::drop(it->first); it = socketOwner.erase(it); }
        else ++it;
    for (auto it = workerOwner.begin(); it != workerOwner.end();)
        if (it->second == currentFrame) { workers::terminate(it->first); it = workerOwner.erase(it); }
        else ++it;
    canvases.clear();
    placed.clear();
    pictures.clear();
    pictureBytes = 0;
}
static bool lively() { return !canvases.empty() || !ws::sockets.empty() || !workers::list.empty(); }
