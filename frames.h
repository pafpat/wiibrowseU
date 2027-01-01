// Cadres (<iframe>) avec leurs scripts, a l'essai (onglet Testeur). Inclus a la fin du namespace js.
// Chaque cadre a son document et son moteur. L'etat "de la page" (les variables de js.h) est echange avec
// celui du cadre le temps d'y executer du code : on n'entre jamais dans un cadre depuis un autre.

struct FrameHost { // fourni par view.h (ou le banc d'essai)
    // recupere la page d'un cadre ; false si le site refuse d'etre mis en cadre
    std::function<bool(const std::string &url, const std::string &referer, std::string &html, std::string &final)> fetch;
    // met la page en forme ; l'objet rendu est garde tant que le cadre vit
    std::function<std::shared_ptr<void>(const std::string &html, const std::string &url, litehtml::document::ptr &document)> make;
    // le document a change : le redessiner
    std::function<void(void *view, bool restyle)> changed;
};
static FrameHost frameHost;

struct Frame {
    int id = 0, parent = 0;
    litehtml::element::ptr element; // la balise <iframe> dans le document parent
    std::string url;
    std::shared_ptr<void> view;
    bool loaded = false, failed = false;
    // l'etat echange avec les variables de la page
    litehtml::document::ptr doc;
    std::string base, address, navigation;
    std::vector<litehtml::element::ptr> nodes;
    Uint32 deadline = 0;
    JSRuntime *rt = nullptr;
    JSContext *ctx = nullptr;
    bool dirty = false, gesture = false;
    std::vector<VideoRequest> videoRequests;
    std::vector<std::unique_ptr<canvas::Canvas>> canvases;
    std::vector<Placed> placed;
    std::map<std::string, Pixels> pictures;
    size_t pictureBytes = 0;
    int dialogs = 0, modules = 0;
};
static std::vector<std::unique_ptr<Frame>> frames;
static int frameIds = 0;

struct Message { int target, source; std::string origin, wanted; std::vector<uint8_t> data; int tries; };
static std::vector<Message> messages;

static Frame *frameById(int id) {
    for (auto &f : frames)
        if (f->id == id) return f.get();
    return nullptr;
}
static void exchange(Frame &f) {
    std::swap(doc, f.doc);
    base.swap(f.base);
    address.swap(f.address);
    navigation.swap(f.navigation);
    nodes.swap(f.nodes);
    std::swap(deadline, f.deadline);
    std::swap(rt, f.rt);
    std::swap(ctx, f.ctx);
    std::swap(dirty, f.dirty);
    std::swap(gesture, f.gesture);
    videoRequests.swap(f.videoRequests);
    canvases.swap(f.canvases);
    placed.swap(f.placed);
    pictures.swap(f.pictures);
    std::swap(pictureBytes, f.pictureBytes);
    std::swap(dialogs, f.dialogs);
    std::swap(modules, f.modules);
}
// Execute "work" dans le cadre ; sans effet si l'on est deja dans un cadre
template <class F> static void inFrame(Frame &f, F work) {
    if (currentFrame) return;
    exchange(f);
    currentFrame = f.id;
    work();
    currentFrame = 0;
    exchange(f);
}

static void dropFrame(size_t index) {
    Frame &f = *frames[index];
    const int id = f.id;
    inFrame(f, [] { stop(); });
    frames.erase(frames.begin() + index);
    for (size_t i = frames.size(); i-- > 0;)
        if (i < frames.size() && frames[i]->parent == id) dropFrame(i);
}
static void dropFrames() {
    while (!frames.empty()) dropFrame(frames.size() - 1);
    messages.clear();
}

static bool attached(litehtml::element::ptr e, const litehtml::document::ptr &d) {
    if (!d) return false;
    for (int depth = 0; e && depth < 400; depth++, e = e->parent())
        if (e == d->root()) return true;
    return false;
}

static void load(Frame &f) {
    f.loaded = true;
    std::string html, final = f.url;
    const Frame *up = frameById(f.parent);
    // le site du cadre sait qui l'affiche (origine de la page parente, comme dans un navigateur)
    const std::string parentAddress = up ? up->address : address;
    std::string referer = web::origin(parentAddress);
    referer = referer == "null" ? "" : web::header(referer) + "/";
    if (!frameHost.fetch || !frameHost.make || !frameHost.fetch(f.url, referer, html, final)) {
        f.failed = true;
        return;
    }
    litehtml::document::ptr made;
    f.view = frameHost.make(html, final, made);
    if (!f.view || !made) {
        f.failed = true;
        return;
    }
    f.url = final;
    f.doc = made; // garde meme sans script : le cadre s'affiche
    const std::string from = referer;
    inFrame(f, [&] {
        frameReferrer = from;
        run(made, final, final, html);
        if (!doc) doc = made; // run() rend le document quand la page n'a pas de script
    });
    logLine("frame " + std::to_string(f.id) + " : " + hostOf(final));
}

// Les balises <iframe> du document courant : en ouvre les nouvelles, ferme celles qui ont disparu
static void syncFrames(const litehtml::document::ptr &d, int parent, int depth) {
    if (!d || !d->root()) return;
    std::vector<litehtml::element::ptr> found;
    for (const auto &e : d->root()->select_all("iframe")) found.push_back(e);
    for (size_t i = frames.size(); i-- > 0;) {
        if (i >= frames.size() || frames[i]->parent != parent) continue;
        const Frame &f = *frames[i];
        const char *src = f.element->get_attr("src");
        if (!attached(f.element, d) || !src || resolve(parent ? frameById(parent)->base : base, src) .empty()) dropFrame(i);
    }
    for (const auto &e : found) {
        const char *src = e->get_attr("src");
        if (!src || !*src || frames.size() >= 4 || depth > 2) continue;
        bool known = false;
        for (const auto &f : frames) known = known || f->element == e;
        if (known) continue;
        const Frame *up = frameById(parent);
        const std::string url = resolve(up ? up->base : base, src);
        if (url.empty() || blocked(url) || url.find("wbu.local") != std::string::npos) continue;
        auto f = std::make_unique<Frame>();
        f->id = ++frameIds;
        f->parent = parent;
        f->element = e;
        f->url = url;
        frames.push_back(std::move(f));
    }
}

static void traceMessage(JSContext *c, const char *way, JSValueConst data) { // banc d'essai
    JSValue json = JS_JSONStringify(c, data, JS_UNDEFINED, JS_UNDEFINED);
    logLine(std::string(way) + " : " + str(c, json).substr(0, 260));
    JS_FreeValue(c, json);
}

// window.postMessage entre la page et ses cadres : les valeurs sont copiees d'un moteur a l'autre
static JSValue toFrame(JSContext *c, JSValueConst, int, JSValueConst *a) {
    const litehtml::element::ptr e = node(c, a[0]);
    int target = 0;
    for (const auto &f : frames)
        if (e && f->element == e) target = f->id;
    if (!target && e) { // le cadre vient d'etre ajoute : il est ouvert maintenant
        syncFrames(doc, currentFrame, currentFrame ? 1 : 0);
        for (const auto &f : frames)
            if (f->element == e) target = f->id;
    }
    if (!target || messages.size() > 200) return JS_UNDEFINED;
    size_t size = 0;
    uint8_t *bytes = JS_WriteObject(c, &size, a[1], JS_WRITE_OBJ_REFERENCE);
    if (!bytes) return JS_EXCEPTION;
    if (verbose) traceMessage(c, "page -> frame", a[1]);
    messages.push_back({target, currentFrame, web::header(web::origin(address)), str(c, a[2]), std::vector<uint8_t>(bytes, bytes + size), 0});
    js_free(c, bytes);
    return JS_UNDEFINED;
}
static int currentParent = 0; // parent du cadre ou l'on execute du code
static JSValue toParent(JSContext *c, JSValueConst, int, JSValueConst *a) {
    if (!currentFrame || messages.size() > 200) return JS_UNDEFINED;
    size_t size = 0;
    uint8_t *bytes = JS_WriteObject(c, &size, a[0], JS_WRITE_OBJ_REFERENCE);
    if (!bytes) return JS_EXCEPTION;
    if (verbose) traceMessage(c, "frame -> page", a[0]);
    messages.push_back({currentParent, currentFrame, web::header(web::origin(address)), str(c, a[1]), std::vector<uint8_t>(bytes, bytes + size), 0});
    js_free(c, bytes);
    return JS_UNDEFINED;
}

// Remet un message au document courant ; "from" : la balise du cadre emetteur (0 : le parent)
static void receive(const Message &m, const litehtml::element::ptr &from) {
    if (!ctx) return;
    if (!m.wanted.empty() && m.wanted != "*" && m.wanted != "/" && web::origin(m.wanted) != web::origin(address)) return;
    JSValue data = JS_ReadObject(ctx, m.data.data(), m.data.size(), JS_READ_OBJ_REFERENCE);
    if (JS_IsException(data)) { JS_FreeValue(ctx, JS_GetException(ctx)); return; }
    JSValue args[3] = {data, JS_NewString(ctx, m.origin.c_str()), JS_NewInt32(ctx, from ? idOf(from) : 0)};
    call("__incoming", 3, args);
    pending();
}
static void deliverMessages() {
    std::vector<Message> due;
    due.swap(messages);
    for (Message &m : due) {
        Frame *source = frameById(m.source), *target = frameById(m.target);
        if (m.source && !source) continue;
        const litehtml::element::ptr from = source && source->parent == m.target ? source->element : nullptr;
        if (!m.target) receive(m, from);
        else if (target) {
            if (!target->loaded) { // pas encore charge : au tour suivant
                if (++m.tries < 300) messages.push_back(std::move(m));
                continue;
            }
            currentParent = target->parent;
            inFrame(*target, [&] { receive(m, from); });
        }
    }
}

// A appeler apres les minuteurs de la page : ouvre les cadres, les fait avancer et porte leurs messages
static void tickFrames() {
    if (!framesOn || currentFrame) return;
    syncFrames(doc, 0, 0);
    for (size_t i = 0; i < frames.size(); i++) {
        Frame &f = *frames[i];
        if (!f.loaded) {
            load(f);
            if (!f.failed) { // "load" sur la balise, dans son document
                const litehtml::element::ptr element = f.element;
                Frame *up = frameById(f.parent);
                auto fire = [&] { if (ctx) { eval("__dispatch(" + std::to_string(idOf(element)) + ", 'load');", 1000); pending(); } };
                if (up) { currentParent = up->parent; inFrame(*up, fire); }
                else fire();
            }
            break; // un cadre charge par tour
        }
        if (f.failed) continue;
        const int id = f.id;
        currentParent = f.parent;
        litehtml::document::ptr document;
        bool changed = false;
        inFrame(f, [&] {
            if (ctx) {
                deliver();
                eval("__tick();", 150);
                pending();
            }
            document = doc;
            changed = dirty;
            dirty = false;
        });
        if (changed && f.view && frameHost.changed) frameHost.changed(f.view.get(), true);
        syncFrames(document, id, 1);
    }
    deliverMessages();
}
// Un toucher dans un cadre ; "work" s'execute dans le cadre (mise en page et clic)
static void touchFrame(int id, const std::function<void(void *view)> &work) {
    Frame *f = frameById(id);
    if (!f || !f->view) return;
    currentParent = f->parent;
    inFrame(*f, [&] { work(f->view.get()); });
}
