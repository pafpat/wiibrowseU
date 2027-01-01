// Fonctions natives de la deuxieme partie du DOM, et modules JavaScript (inclus dans namespace js).
static JSValue nodesOf(JSContext *c, JSValueConst, int, JSValueConst *a) { // tous les noeuds, textes compris
    JSValue arr = JS_NewArray(c);
    uint32_t n = 0;
    if (auto e = node(c, a[0]))
        for (auto &child : e->children()) JS_SetPropertyUint32(c, arr, n++, JS_NewInt32(c, idOf(child)));
    return arr;
}
static JSValue newText(JSContext *c, JSValueConst, int, JSValueConst *a) {
    if (nodes.size() >= 20000) return JS_NewInt32(c, 0);
    return JS_NewInt32(c, idOf(std::make_shared<litehtml::el_text>(str(c, a[0]).c_str(), doc)));
}
// __insert(enfant, parent, avant) : avant 0 = a la fin
static JSValue insert(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto child = node(c, a[0]), parent = node(c, a[1]), before = node(c, a[2]);
    if (!child || !parent || child == before) return JS_UNDEFINED;
    for (auto p = parent; p; p = p->parent())
        if (p == child) return JS_UNDEFINED;
    if (auto old = child->parent()) old->removeChild(child);
    std::vector<litehtml::element::ptr> after;
    if (before && before->parent() == parent) {
        bool found = false;
        for (auto &e : parent->children())
            if (found || (found = e == before)) after.push_back(e);
    }
    for (auto &e : after) parent->removeChild(e);
    parent->appendChild(child);
    for (auto &e : after) parent->appendChild(e);
    dirty = true;
    return JS_UNDEFINED;
}
static JSValue namesOf(JSContext *c, JSValueConst, int, JSValueConst *a) {
    JSValue arr = JS_NewArray(c);
    uint32_t n = 0;
    if (auto e = node(c, a[0]))
        if (const auto *attributes = e->html_attributes())
            for (const auto &x : *attributes) JS_SetPropertyUint32(c, arr, n++, JS_NewString(c, x.first.c_str()));
    return arr;
}
static JSValue removeAttr(JSContext *c, JSValueConst, int, JSValueConst *a) {
    auto e = node(c, a[0]);
    const std::string name = str(c, a[1]);
    if (!e || !e->html_attributes() || !e->get_attr(name.c_str())) return JS_UNDEFINED;
    if (name == "class" || name == "id") e->set_attr(name.c_str(), ""); // vide d'abord les caches du moteur
    auto *attributes = const_cast<litehtml::attributes_list *>(e->html_attributes());
    for (size_t i = attributes->size(); i-- > 0;)
        if ((*attributes)[i].first == name) attributes->erase(attributes->begin() + i);
    dirty = true;
    return JS_UNDEFINED;
}
static JSValue rectOf(JSContext *c, JSValueConst, int, JSValueConst *a) { // place dans la page
    litehtml::position p;
    if (auto e = node(c, a[0])) p = e->get_placement();
    const float values[] = {(float) p.x, (float) p.y, (float) p.width, (float) p.height};
    JSValue arr = JS_NewArray(c);
    for (uint32_t i = 0; i < 4; i++) JS_SetPropertyUint32(c, arr, i, JS_NewFloat64(c, values[i]));
    return arr;
}
static bool bytesOf(JSContext *c, JSValueConst v, std::string &out); // jslive.h
// __request(methode, adresse, corps, type, en-tetes) -> [code, type, texte, octets] ou null
static JSValue request(JSContext *c, JSValueConst, int, JSValueConst *a) {
    web::Request r;
    r.method = str(c, a[0]);
    for (char &ch : r.method) ch = toupper((unsigned char) ch);
    std::string url = safeUrl(str(c, a[1])), body;
    bytesOf(c, a[2], r.body); // texte ou octets
    // en-tetes de la page, sans ceux que seul le navigateur a le droit de poser
    const std::string extra = str(c, a[4]);
    for (size_t at = 0; at < extra.size() && r.headers.size() < 30;) {
        size_t end = extra.find('\n', at);
        if (end == std::string::npos) end = extra.size();
        const std::string line = extra.substr(at, end - at);
        at = end + 1;
        std::string name = line.substr(0, line.find(':'));
        for (char &ch : name) ch = tolower((unsigned char) ch);
        if (name.empty() || line.find('\r') != std::string::npos || name == "host" || name == "cookie" || name == "origin" || name == "referer" ||
            name == "user-agent" || name == "content-length" || name == "connection" || name == "content-type" ||
            name.compare(0, 4, "sec-") == 0 || name.compare(0, 6, "proxy-") == 0) continue;
        r.headers.push_back(line);
    }
    r.type = str(c, a[3]);
    if (verbose) logLine("request " + r.method + " " + url.substr(0, 180));
    if (r.method.empty() || r.method.size() > 10 || r.method.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZ") != std::string::npos ||
        r.type.find_first_of("\r\n") != std::string::npos || url.empty() || !scriptFetch(address, url, body, &r)) return JS_NULL;
    if (verbose) logLine("   reponse " + std::to_string(r.status) + " " + body.substr(0, 420));
    if (verbose && url.find("videoplayback") != std::string::npos) { // banc d'essai : debut de la reponse, en hexadecimal
        std::string hex, text;
        for (size_t i = 0; i < body.size() && i < 220; i++) {
            char two[4];
            snprintf(two, sizeof two, "%02x ", (unsigned char) body[i]);
            hex += two;
            text += body[i] >= 32 && body[i] < 127 ? body[i] : '.';
        }
        logLine("   " + std::to_string(body.size()) + " octets : " + hex + " | " + text);
    }
    JSValue arr = JS_NewArray(c);
    JS_SetPropertyUint32(c, arr, 0, JS_NewInt32(c, r.status));
    JS_SetPropertyUint32(c, arr, 1, JS_NewString(c, r.answerType.c_str()));
    JS_SetPropertyUint32(c, arr, 2, JS_NewStringLen(c, body.data(), body.size()));
    JS_SetPropertyUint32(c, arr, 3, JS_NewArrayBufferCopy(c, (const uint8_t *) body.data(), body.size()));
    return arr;
}

// Modules (<script type=module>, import) : chaque module est designe par son adresse complete
static int modules = 0;
static char *moduleName(JSContext *c, const char *from, const char *name, void *) {
    std::string full = resolve(from && strncmp(from, "http", 4) == 0 ? std::string(from) : base, name);
    if (full.find("wbu.local") != std::string::npos) full.clear();
    return js_strdup(c, full.empty() ? name : full.c_str());
}
static JSModuleDef *compileModule(JSContext *c, const std::string &name, const std::string &code) {
    JSValue f = JS_Eval(c, code.c_str(), code.size(), name.c_str(), JS_EVAL_TYPE_MODULE | JS_EVAL_FLAG_COMPILE_ONLY);
    if (JS_IsException(f)) return nullptr;
    JSModuleDef *m = (JSModuleDef *) JS_VALUE_GET_PTR(f);
    JSValue meta = JS_GetImportMeta(c, m);
    JS_SetPropertyStr(c, meta, "url", JS_NewString(c, name.c_str()));
    JS_FreeValue(c, meta);
    JS_FreeValue(c, f);
    return m;
}
static JSModuleDef *loadModule(JSContext *c, const char *name, void *) {
    if (strncmp(name, "http", 4) != 0 || ++modules > 150) {
        JS_ThrowReferenceError(c, "module introuvable : %s", name);
        return nullptr;
    }
    deadline = SDL_GetTicks() + 5000; // le telechargement ne compte pas comme temps d'execution
    return compileModule(c, name, resource(name));
}

// alert() et confirm() : une fenetre qui attend la reponse. Trois par page au plus.
static int dialogs = 0;
static JSValue dialog(JSContext *c, JSValueConst, int, JSValueConst *a) {
    if (++dialogs > 3) return JS_FALSE;
    const bool yes = pageDialog(str(c, a[1]), JS_ToBool(c, a[0]) > 0);
    deadline = SDL_GetTicks() + 1000; // l'attente ne compte pas comme temps d'execution
    return JS_NewBool(c, yes);
}
