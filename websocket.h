// WebSocket des scripts, avec ceux de libcurl : un fil par connexion, les messages passent par deux files.
// Aucune dependance a la console : teste sur PC par tests/websocket-test.cpp.
#pragma once
#include <curl/curl.h>
#include <chrono>
#include <deque>
#include <mutex>
#include <string>
#include "threads.h"
#include "proxy.h"

namespace ws {

enum Type { OPENED, MESSAGE, CLOSED, FAILED };
struct Event { int id; Type type; std::string data; bool binary; int code; };

static const size_t LIMIT = 4 * 1024 * 1024; // un message, et ce qui attend d'etre envoye

struct Socket : threads::Running {
    int id = 0;
    std::string url, origin, protocols, ca, agent;
    std::function<void(CURL *)> setup; // cookies du site, ajoutes par l'application
    std::mutex lock; // protege ce qui suit
    std::deque<std::pair<std::string, bool>> outgoing; // contenu, binaire
    size_t waiting = 0;
    std::deque<Event> events;
    int closeCode = 0; // fermeture demandee par la page
    std::string closeReason;
    bool over = false; // l'evenement de fermeture est parti
};

static void push(Socket &s, Type type, const std::string &data = "", bool binary = false, int code = 0) {
    std::lock_guard<std::mutex> held(s.lock);
    s.events.push_back({s.id, type, data, binary, code});
    if (type == CLOSED) s.over = true;
}
static bool sendAll(Socket &s, CURL *c, const char *data, size_t size, unsigned flags) {
    size_t done = 0;
    for (int idle = 0; !s.stop && idle < 2000;) {
        size_t sent = 0;
        const CURLcode r = curl_ws_send(c, data + done, size - done, &sent, 0, flags);
        done += sent;
        if (r == CURLE_OK && done >= size) return true;
        if (r != CURLE_OK && r != CURLE_AGAIN) return false;
        if (!sent) { idle++; std::this_thread::sleep_for(std::chrono::milliseconds(5)); }
    }
    return false;
}
static std::string closing(int code, const std::string &reason) {
    std::string out;
    out += (char) (code >> 8);
    out += (char) code;
    return out + reason.substr(0, 120);
}
static int abortConnect(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return ((Socket *) user)->stop ? 1 : 0; }

static void run(Socket &s) {
    CURL *c = curl_easy_init();
    if (c) proxy::apply(c);
    curl_slist *headers = nullptr;
    int code = 1006; // connexion coupee sans dire au revoir
    std::string reason;
    if (c) {
        curl_easy_setopt(c, CURLOPT_URL, s.url.c_str());
        curl_easy_setopt(c, CURLOPT_CONNECT_ONLY, 2L);
        if (!s.ca.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, s.ca.c_str());
        curl_easy_setopt(c, CURLOPT_USERAGENT, s.agent.c_str());
        curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
        curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
        curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
        curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, abortConnect);
        curl_easy_setopt(c, CURLOPT_XFERINFODATA, &s);
        if (!s.origin.empty()) headers = curl_slist_append(headers, ("Origin: " + s.origin).c_str());
        if (!s.protocols.empty()) headers = curl_slist_append(headers, ("Sec-WebSocket-Protocol: " + s.protocols).c_str());
        curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
        if (s.setup) s.setup(c);
    }
    if (!c || curl_easy_perform(c) != CURLE_OK) push(s, FAILED);
    else {
        push(s, OPENED);
        std::string message;
        bool binary = false, sentClose = false;
        auto closeBy = std::chrono::steady_clock::now();
        char buf[16384];
        while (!s.stop) {
            std::pair<std::string, bool> next;
            bool have = false;
            int wanted = 0;
            std::string why;
            {
                std::lock_guard<std::mutex> held(s.lock);
                if (!s.outgoing.empty()) {
                    next.swap(s.outgoing.front());
                    s.outgoing.pop_front();
                    s.waiting -= next.first.size();
                    have = true;
                } else if (s.closeCode && !sentClose) {
                    wanted = s.closeCode;
                    why = s.closeReason;
                }
            }
            if (have && !sendAll(s, c, next.first.data(), next.first.size(), next.second ? CURLWS_BINARY : CURLWS_TEXT)) break;
            if (wanted) {
                const std::string body = closing(wanted, why);
                sentClose = true;
                closeBy = std::chrono::steady_clock::now() + std::chrono::seconds(2);
                code = wanted;
                reason = why;
                if (!sendAll(s, c, body.data(), body.size(), CURLWS_CLOSE)) break;
            }
            if (sentClose && std::chrono::steady_clock::now() > closeBy) break;
            size_t n = 0;
            const struct curl_ws_frame *meta = nullptr;
            bool full = false;
            {
                std::lock_guard<std::mutex> held(s.lock);
                full = s.events.size() > 500; // la page ne suit pas : on attend
            }
            const CURLcode r = full ? CURLE_AGAIN : curl_ws_recv(c, buf, sizeof buf, &n, &meta);
            if (r == CURLE_AGAIN) {
                if (!have) std::this_thread::sleep_for(std::chrono::milliseconds(10));
                continue;
            }
            if (r != CURLE_OK || !meta) break;
            if (meta->flags & CURLWS_CLOSE) {
                if (n >= 2) {
                    code = (unsigned char) buf[0] << 8 | (unsigned char) buf[1];
                    reason.assign(buf + 2, n - 2);
                } else code = 1005;
                if (!sentClose) sendAll(s, c, buf, n, CURLWS_CLOSE);
                break;
            }
            if (meta->flags & CURLWS_PING) { sendAll(s, c, buf, n, CURLWS_PONG); continue; }
            if (meta->flags & CURLWS_PONG) continue;
            if (meta->flags & (CURLWS_TEXT | CURLWS_BINARY)) binary = (meta->flags & CURLWS_BINARY) != 0;
            if (message.size() + n > LIMIT) { code = 1009; break; }
            message.append(buf, n);
            if (!meta->bytesleft && !(meta->flags & CURLWS_CONT)) {
                push(s, MESSAGE, message, binary);
                message.clear();
            }
        }
    }
    push(s, CLOSED, reason, false, code);
    if (headers) curl_slist_free_all(headers);
    if (c) curl_easy_cleanup(c);
}

static std::vector<std::shared_ptr<Socket>> sockets;
static int lastId = 0;

// renvoie l'identifiant de la connexion, 0 s'il y en a deja quatre
static int open(const std::string &url, const std::string &origin, const std::function<void(CURL *)> &setup, const std::string &protocols,
                const std::string &ca, const std::string &agent) {
    if (sockets.size() >= 4 || url.find_first_of("\r\n ") != std::string::npos || protocols.find_first_of("\r\n") != std::string::npos) return 0;
    auto s = std::make_shared<Socket>();
    s->id = ++lastId;
    s->url = url;
    s->origin = origin;
    s->setup = setup;
    s->protocols = protocols;
    s->ca = ca;
    s->agent = agent;
    sockets.push_back(s);
    Socket *raw = s.get(); // la liste (puis threads::dying) garde la connexion tant que le fil tourne
    threads::start(s, [raw] { run(*raw); });
    return s->id;
}
static bool send(int id, const std::string &data, bool binary) {
    for (auto &s : sockets)
        if (s->id == id) {
            std::lock_guard<std::mutex> held(s->lock);
            if (s->over || s->waiting + data.size() > LIMIT) return false;
            s->outgoing.push_back({data, binary});
            s->waiting += data.size();
            return true;
        }
    return false;
}
static void close(int id, int code, const std::string &reason) {
    for (auto &s : sockets)
        if (s->id == id) {
            std::lock_guard<std::mutex> held(s->lock);
            s->closeCode = code;
            s->closeReason = reason;
        }
}
// Les evenements arrives ; les connexions terminees sont oubliees
static std::vector<Event> take() {
    std::vector<Event> out;
    for (size_t i = 0; i < sockets.size();) {
        Socket &s = *sockets[i];
        bool done = false;
        {
            std::lock_guard<std::mutex> held(s.lock);
            while (!s.events.empty() && out.size() < 100) {
                out.push_back(s.events.front());
                s.events.pop_front();
            }
            done = s.over && s.events.empty();
        }
        if (done) {
            threads::drop(sockets[i]);
            sockets.erase(sockets.begin() + i);
        } else i++;
    }
    return out;
}
static void drop(int id) {
    for (size_t i = 0; i < sockets.size(); i++)
        if (sockets[i]->id == id) {
            threads::drop(sockets[i]);
            sockets.erase(sockets.begin() + i);
            return;
        }
}
static void stopAll() {
    for (auto &s : sockets) threads::drop(s);
    sockets.clear();
}
}
