// Mise a jour : au demarrage on lit update/version.txt ; si la version est plus recente, on propose
// de telecharger update/wwwiiu.wuhb. Rien n'est installe sans l'accord de l'utilisateur.
#include <coreinit/dynload.h>
#include <coreinit/mcp.h>
#include <mbedtls/sha256.h>
#include "signature.h"
#include <sysapp/launch.h>

namespace update {

static const char *SITE = "https://wwwiiu.18112012.xyz/update/";
static CURLM *multi = nullptr;
static CURL *easy = nullptr;
static std::string answer;

// "36" -> 36 ; 0 si ce n'est pas un numero de version
static long parse(const std::string &text) {
    if (text.empty() || text.size() > 6 || text.find_first_not_of("0123456789") != std::string::npos) return 0;
    return strtol(text.c_str(), nullptr, 10);
}

static std::string appsDir() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu";
    mkdir(dir.c_str(), 0777);
    dir += "/apps";
    mkdir(dir.c_str(), 0777);
    return dir;
}

// Module d'Aroma charge de lancer les .wuhb. On appelle directement ses fonctions (aucune bibliotheque ajoutee) :
// il sait quel fichier est en cours, le liberer pour qu'on puisse le remplacer, et le relancer.
struct Aroma {
    int32_t (*version)(uint32_t *) = nullptr;
    int32_t (*path)(char *, uint32_t) = nullptr;
    int32_t (*unmount)() = nullptr;
    int32_t (*launch)(const char *) = nullptr;
    bool ready = false;

    Aroma() {
        OSDynLoad_Module module = nullptr;
        if (OSDynLoad_Acquire("homebrew_rpx_loader", &module) != OS_DYNLOAD_OK) return;
        auto find = [&](const char *name, void *out) {
            return OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, name, (void **) out) == OS_DYNLOAD_OK;
        };
        uint32_t v = 0;
        ready = find("RL_GetVersion", &version) && version(&v) == 0 && v >= 2 && find("RL_GetPathOfRunningExecutable", &path) &&
                find("RL_UnmountCurrentRunningBundle", &unmount) && find("RL_LaunchHomebrew", &launch);
    }
    // chemin du .wuhb en cours, depuis la racine de la carte SD ; vide si inconnu
    std::string running() const {
        char buf[512] = {};
        if (!ready || path(buf, sizeof buf - 1) != 0) return "";
        std::string p = buf;
        while (!p.empty() && p[0] == '/') p.erase(0, 1);
        std::string end = p.size() > 5 ? p.substr(p.size() - 5) : "";
        for (char &c : end) c = tolower((unsigned char) c);
        return end == ".wuhb" ? p : "";
    }
};

static bool restarting = false; // le contenu de l'application est libere : il ne reste qu'a relancer

static void secure(CURL *c, const std::string &url) {
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_setopt(c, CURLOPT_CAINFO, "/vol/content/cacert.pem");
    curl_easy_setopt(c, CURLOPT_USERAGENT, "wwwiiu/" APP_VERSION);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https"); // jamais de http, meme apres redirection
    curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
}

// Code beta : garde sur la carte SD seulement, jamais dans le code ni dans le journal.
// Avec un code, l'application interroge /beta/ en envoyant le code et l'empreinte de la console ;
// le serveur lie le code a la premiere console qui s'en sert.
static const char *BETA = "https://wwwiiu.18112012.xyz/beta/";
enum { BETA_NONE, BETA_OK, BETA_USED, BETA_REFUSED, BETA_EMPTY, BETA_UNREACHABLE, BETA_NO_ID };
static int betaState = BETA_NONE;
static struct curl_slist *betaHeaders = nullptr;
static std::string base = SITE; // dossier d'ou vient la mise a jour
static bool betaChannel = false;
static long betaRemote = 0; // numero de la beta, compare ensuite a la version publique

static std::string keyFile() {
    if (!WHBMountSdCard()) return "";
    std::string dir = std::string(WHBGetSdCardMountPath()) + "/wiiu/wwwiiu/settings";
    mkdir(dir.c_str(), 0777);
    return dir + "/beta-key.txt";
}
// lettres et chiffres seulement : rien d'autre ne doit entrer dans un en-tete
static std::string cleanKey(std::string text) {
    if (text.compare(0, 4, "key:") == 0) text.erase(0, 4); // copie avec le prefixe de Cloudflare
    std::string key;
    for (unsigned char c : text)
        if (isalnum(c)) key += (char) c;
    return key.size() > 64 ? "" : key;
}
static std::string betaKey() {
    std::vector<std::string> lines = readLines(keyFile());
    return lines.empty() ? "" : cleanKey(lines[0]);
}
static void setBetaKey(const std::string &text) {
    const std::string key = cleanKey(text);
    if (key.empty()) remove(keyFile().c_str());
    else writeLines(keyFile(), {key});
}
// Empreinte de la console : SHA-256 de son numero de serie, qui n'est jamais envoye tel quel
static std::string deviceId() {
    static std::string id;
    if (!id.empty()) return id;
    const int handle = MCP_Open();
    if (handle < 0) return "";
    MCPSysProdSettings settings __attribute__((aligned(0x40))) = {};
    const bool read = MCP_GetSysProdSettings(handle, &settings) == 0;
    MCP_Close(handle);
    const std::string serial(settings.serial_id, strnlen(settings.serial_id, sizeof settings.serial_id));
    if (!read || serial.empty()) return "";
    const std::string text = "wwwiiu-beta:" +
                             std::string(settings.code_id, strnlen(settings.code_id, sizeof settings.code_id)) + serial;
    unsigned char hash[32];
    if (mbedtls_sha256_ret((const unsigned char *) text.data(), text.size(), hash, 0) != 0) return "";
    for (unsigned char b : hash) {
        id += "0123456789abcdef"[b >> 4];
        id += "0123456789abcdef"[b & 15];
    }
    return id;
}
// Etat du code, pour l'onglet Mise a jour
static std::string betaText() {
    if (betaKey().empty()) return "";
    switch (betaState) {
        case BETA_OK: return tr("Valid key", "Clé valide");
        case BETA_USED: return tr("Key already used on another Wii U", "Clé déjà utilisée sur une autre Wii U");
        case BETA_REFUSED: return tr("Invalid key", "Clé non valide");
        case BETA_EMPTY: return tr("Valid key: no beta yet", "Clé valide : pas encore de bêta");
        case BETA_UNREACHABLE: return tr("Beta server unreachable", "Serveur bêta injoignable");
        case BETA_NO_ID: return tr("Cannot identify this console", "Impossible d'identifier cette console");
        default: return tr("Key saved (empty entry to remove it)", "Clé enregistrée (saisie vide pour l'enlever)");
    }
}
// Onglet Testeur : envoie un rapport au canal beta. Il faut la cle : le serveur refuse les autres.
static std::string sendReport(const std::string &text) {
    const std::string key = betaKey(), device = key.empty() ? "" : deviceId();
    if (device.empty()) return tr("A beta key is needed (Update tab)", "Il faut une clé bêta (onglet Mise à jour)");
    CURL *c = curl_easy_init();
    if (!c) return tr("Sending failed", "Envoi impossible");
    struct curl_slist *headers = curl_slist_append(nullptr, ("X-Beta-Key: " + key).c_str());
    headers = curl_slist_append(headers, ("X-Beta-Device: " + device).c_str());
    headers = curl_slist_append(headers, "Content-Type: text/plain; charset=utf-8");
    std::string answer;
    secure(c, std::string(BETA) + "report");
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(c, CURLOPT_FAILONERROR, 0L);
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(c, CURLOPT_POSTFIELDSIZE, (long) text.size());
    curl_easy_setopt(c, CURLOPT_POSTFIELDS, text.c_str());
    curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(c, CURLOPT_WRITEDATA, &answer);
    const CURLcode res = curl_easy_perform(c);
    long status = 0;
    curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(c);
    curl_slist_free_all(headers);
    if (res == CURLE_OK && status == 200 && answer.compare(0, 2, "ok") == 0) return tr("Sent, thank you", "Envoyé, merci");
    if (res == CURLE_OK && status == 403) return tr("Key refused", "Clé refusée");
    return tr("Sending failed (server not ready?)", "Envoi impossible (serveur pas prêt ?)");
}

// reglages propres au canal beta : en-tetes, et aucune redirection (ils ne partent que vers le site)
static void channel(CURL *c) {
    if (!betaChannel) return;
    curl_easy_setopt(c, CURLOPT_HTTPHEADER, betaHeaders);
    curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
}

static void stop() {
    if (easy && multi) curl_multi_remove_handle(multi, easy);
    if (easy) curl_easy_cleanup(easy);
    if (multi) curl_multi_cleanup(multi);
    easy = nullptr;
    multi = nullptr;
}

static std::string naming; // version trouvee dont on lit encore le nom

// name.txt contient "43 b0.042-2" : numero puis nom. Le nom n'est pris que si le numero correspond
// (version.txt, lui, ne doit contenir que des chiffres : les anciennes versions refusent le reste).
static std::string nameFor(const std::string &text, const std::string &number) {
    if (text.size() > 64 || text.compare(0, number.size() + 1, number + " ") != 0) return "";
    std::string name;
    for (unsigned char c : text.substr(number.size() + 1)) {
        if (isalnum(c) || c == '.' || c == '-') name += (char) c;
        else if (!isspace(c)) return "";
    }
    return name.size() > 24 ? "" : name;
}

// Telecharge un petit fichier du canal en cours, sans bloquer
static bool fetch(const char *file) {
    answer.clear();
    multi = curl_multi_init();
    easy = curl_easy_init();
    if (!multi || !easy) { stop(); return false; }
    secure(easy, base + file);
    channel(easy);
    if (betaChannel) curl_easy_setopt(easy, CURLOPT_FAILONERROR, 0L); // on lit le motif du refus
    curl_easy_setopt(easy, CURLOPT_TIMEOUT, 10L);
    curl_easy_setopt(easy, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(easy, CURLOPT_WRITEDATA, &answer);
    curl_multi_add_handle(multi, easy);
    return true;
}

static void offer(const std::string &number, const std::string &name) {
    availableName = name.empty() ? number : name;
    available = number;
    state = 2;
    logLine("update available " + availableName + " (" + number + (betaChannel ? ", beta)" : ")"));
}

// Lance la verification sans bloquer le demarrage
static void check(bool startup, bool useBeta = true) {
    if (multi || state == 4) return;
    state = 1;
    naming.clear();
    const std::string dir = appsDir();
    if (startup && !dir.empty()) {
        remove((dir + "/wwwiiu.wuhb.old").c_str());
        const std::string current = Aroma().running();
        if (!current.empty()) remove((std::string(WHBGetSdCardMountPath()) + "/" + current + ".old").c_str());
    } // reste de la mise a jour precedente
    betaChannel = false;
    base = SITE;
    if (useBeta) {
        betaState = BETA_NONE;
        betaRemote = 0;
        const std::string key = betaKey(), device = key.empty() ? "" : deviceId();
        if (!key.empty() && device.empty()) betaState = BETA_NO_ID;
        if (!device.empty()) {
            curl_slist_free_all(betaHeaders);
            betaHeaders = curl_slist_append(nullptr, ("X-Beta-Key: " + key).c_str());
            betaHeaders = curl_slist_append(betaHeaders, ("X-Beta-Device: " + device).c_str());
            betaChannel = true;
            base = BETA;
        }
    }
    if (!fetch("version.txt")) state = 3;
}

// A appeler a chaque image
static void poll() {
    if (!multi) return;
    int running = 0;
    if (curl_multi_perform(multi, &running) == CURLM_OK && running) return;
    int left = 0;
    bool ok = false;
    while (CURLMsg *m = curl_multi_info_read(multi, &left))
        if (m->msg == CURLMSG_DONE) ok = m->data.result == CURLE_OK;
    long status = 0;
    curl_easy_getinfo(easy, CURLINFO_RESPONSE_CODE, &status);
    stop();
    if (!naming.empty()) { // reponse de name.txt ; sans elle, on affiche le numero
        const std::string number = naming;
        naming.clear();
        return offer(number, ok && status == 200 ? nameFor(answer, number) : "");
    }
    state = 3;
    std::string v;
    if (ok && answer.size() <= 64)
        for (unsigned char c : answer)
            if (!isspace(c)) v += c;
    long remote = parse(v), local = APP_BUILD;
    if (betaChannel) {
        if (status != 200) remote = 0;
        if (remote) betaState = BETA_OK;
        else if (v == "used") betaState = BETA_USED;
        else if (v == "unknown" || v == "invalid") betaState = BETA_REFUSED;
        else if (v == "empty") betaState = BETA_EMPTY;
        else betaState = BETA_UNREACHABLE;
        // on regarde toujours aussi la version publique : le plus grand numero l'emporte
        betaRemote = remote;
        state = 0;
        return check(false, false);
    }
    // beta seulement si elle est strictement plus recente que la version publique
    if (betaRemote > local && betaRemote > remote) {
        remote = betaRemote;
        v = std::to_string(betaRemote);
        betaChannel = true; // name.txt et install() passent par /beta/ avec la cle
        base = BETA;
    }
    betaRemote = 0;
    if (remote) state = 2;
    if (remote > local) {
        naming = v;
        state = 1;
        if (!fetch("name.txt")) {
            naming.clear();
            offer(v, "");
        }
    }
}

static size_t toFile(char *data, size_t size, size_t n, void *user) {
    return fwrite(data, 1, size * n, (FILE *) user) == size * n ? size * n : 0;
}
static int onFetch(void *, curl_off_t total, curl_off_t done, curl_off_t, curl_off_t) {
    return progressHook && progressHook((double) done, (double) total, true) ? 1 : 0;
}

// Telecharge et remplace wiiu/apps/wwwiiu.wuhb ; renvoie le message a afficher
static std::string install() {
    const std::string dir = appsDir(), version = available;
    available.clear();
    const std::string failed = tr("Update failed", "Échec de la mise à jour");
    if (dir.empty()) return failed;
    const Aroma aroma;
    const std::string root = WHBGetSdCardMountPath(), current = aroma.running();
    // on remplace le fichier reellement lance, sinon wiiu/apps/wwwiiu.wuhb
    const std::string relative = current.empty() ? "wiiu/apps/wwwiiu.wuhb" : current;
    const std::string target = root + "/" + relative, part = target + ".part", old = target + ".old";
    FILE *f = fopen(part.c_str(), "wb");
    char *buffer = bigBuffer(f);
    CURL *c = curl_easy_init();
    CURLcode res = CURLE_FAILED_INIT;
    if (f && c) {
        secure(c, base + "wwwiiu.wuhb");
        channel(c);
        fastNetwork(c);
        curl_easy_setopt(c, CURLOPT_PROXY, ""); // les mises a jour vont toujours en direct : un proxy en panne ne doit pas les bloquer
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
        curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 20L);
        curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, toFile);
        curl_easy_setopt(c, CURLOPT_WRITEDATA, f);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, onFetch);
        res = curl_easy_perform(c);
        logSpeed(c, "update speed");
    }
    if (c) curl_easy_cleanup(c);
    bool ok = f && fclose(f) == 0 && res == CURLE_OK;
    free(buffer);
    // un vrai fichier wuhb commence par "WUHB"
    char magic[4] = {};
    if (ok && (f = fopen(part.c_str(), "rb"))) {
        ok = fread(magic, 1, 4, f) == 4 && memcmp(magic, "WUHB", 4) == 0;
        fclose(f);
    } else ok = false;
    if (!ok) {
        remove(part.c_str());
        logLine("update " + version + " failed");
        return failed;
    }
    // signature : exigee (depuis la 1.0) ; les versions test peuvent la couper dans l'onglet Testeur
    if (ok && (!tester || requireSignature)) {
        std::string signature;
        CURL *s = curl_easy_init();
        if (s) {
            secure(s, base + "wwwiiu.sig");
            channel(s);
            curl_easy_setopt(s, CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(s, CURLOPT_WRITEFUNCTION, onData);
            curl_easy_setopt(s, CURLOPT_WRITEDATA, &signature);
            if (curl_easy_perform(s) != CURLE_OK) signature.clear();
            curl_easy_cleanup(s);
        }
        const bool genuine = signedUpdate(part, version, signature);
        logLine("update " + version + (genuine ? " : signature ok" : signature.empty() ? " : signature missing" : " : signature wrong"));
        if (!genuine) {
            remove(part.c_str());
            return signature.empty() ? tr("No signature: update refused", "Pas de signature : mise à jour refusée")
                                     : tr("Wrong signature: update refused", "Signature fausse : mise à jour refusée");
        }
    }
    struct stat st;
    bool present = stat(target.c_str(), &st) == 0, placed = false;
    // le fichier en cours doit etre libere avant de pouvoir etre remplace (le telechargement est fini :
    // apres ca, /vol/content et ses certificats ne sont plus disponibles)
    const bool unmounted = !current.empty() && aroma.unmount() == 0;
    remove(old.c_str());
    if (!present || rename(target.c_str(), old.c_str()) == 0) {
        placed = rename(part.c_str(), target.c_str()) == 0;
        if (!placed && present) rename(old.c_str(), target.c_str());
    }
    std::string message;
    if (placed) {
        logLine("update " + version + " installed : " + relative);
        state = 4;
        message = tr("Updated: restart wwwiiu", "Mis à jour : relance wwwiiu");
    } else {
        // remplacement impossible : on installe a cote
        const std::string other = "wwwiiu-" + version + ".wuhb";
        if (rename(part.c_str(), (dir + "/" + other).c_str()) != 0) message = failed;
        else {
            logLine("update " + version + " installed as " + other);
            state = 4;
            message = tr("Installed: wiiu/apps/", "Installée : wiiu/apps/") + other;
        }
    }
    if (unmounted) { // l'application ne peut plus continuer telle quelle : relance, ou retour au menu
        restarting = true;
        if (aroma.launch(relative.c_str()) == 0) return placed ? tr("Updated: restarting...", "Mis à jour : relance...") : message;
        logLine("update : relaunch failed");
        SYSLaunchMenu();
    }
    return message;
}
}
