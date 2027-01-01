// File d'attente des telechargements : un a la fois, en arriere-plan, repris la ou il s'etait arrete.
// run() est la boucle d'un fil a part ; les autres fonctions peuvent etre appelees pendant qu'elle tourne.
// Aucune dependance a la console : teste sur PC par tests/downloads-test.cpp.
#include <curl/curl.h>
#include <sys/stat.h>
#include <malloc.h>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace dl {

enum State { WAITING, ACTIVE, PAUSED, FAILED, DONE };

struct Job {
    int id = 0;
    std::string url, name, original, jar; // name : fichier dans download ; original : nom propose par le site
    State state = WAITING;
    long long done = 0, total = 0;
    std::string error;
    bool secret = false; // navigation privee : jamais notee dans la liste gardee
    int tries = 0;
};

class Queue {
    std::mutex lock;
    std::vector<Job> jobs, ended;
    std::atomic<bool> quit{false};
    std::atomic<int> stopId{0}, stopWhy{0}; // 1 : pause, 2 : annulation
    int nextId = 1;
    std::string dir, list;

    static long long sizeOf(const std::string &file) {
        struct stat st;
        return stat(file.c_str(), &st) == 0 ? (long long) st.st_size : 0;
    }
    static bool exists(const std::string &file) {
        struct stat st;
        return stat(file.c_str(), &st) == 0;
    }
    bool taken(const std::string &name, int self) { // appele avec le verrou
        for (const Job &j : jobs)
            if (j.id != self && j.name == name) return true;
        return exists(dir + "/" + name) || exists(dir + "/" + name + ".part");
    }
    std::string unique(const std::string &name, int self) {
        std::string out = name;
        for (int i = 2; i < 100 && taken(out, self); i++) out = std::to_string(i) + "-" + name;
        return out;
    }
    Job *find(int id) {
        for (Job &j : jobs)
            if (j.id == id) return &j;
        return nullptr;
    }
    void erase(int id) {
        for (size_t i = 0; i < jobs.size(); i++)
            if (jobs[i].id == id) { jobs.erase(jobs.begin() + i); return; }
    }
    void save() { // appele avec le verrou
        FILE *f = list.empty() ? nullptr : fopen(list.c_str(), "w");
        if (!f) return;
        for (const Job &j : jobs)
            if (!j.secret) fprintf(f, "%lld\t%s\t%s\t%s\n", j.total, j.url.c_str(), j.name.c_str(), j.original.c_str());
        fclose(f);
    }

    struct Transfer {
        Queue *queue;
        CURL *curl;
        int id;
        long long from, expected;
        FILE *f;
        bool writeFailed, changed;
    };
    static size_t receive(char *data, size_t size, size_t n, void *user) {
        Transfer *t = (Transfer *) user;
        if (fwrite(data, 1, size * n, t->f) != size * n) { t->writeFailed = true; return 0; }
        return size * n;
    }
    static int progress(void *user, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t) {
        Transfer *t = (Transfer *) user;
        Queue *q = t->queue;
        if (q->quit || q->stopId == t->id) return 1;
        long code = 0;
        curl_easy_getinfo(t->curl, CURLINFO_RESPONSE_CODE, &code);
        if (code != 200 && code != 206) return 0; // redirection : sa taille n'est pas celle du fichier
        // le fichier du site a change depuis le debut : la suite ne collerait pas au morceau deja recu
        if (t->from > 0 && total > 0 && t->expected > 0 && t->from + (long long) total != t->expected) {
            t->changed = true;
            return 1;
        }
        std::lock_guard<std::mutex> held(q->lock);
        if (Job *j = q->find(t->id)) {
            j->done = t->from + (long long) now;
            if (total > 0) j->total = t->from + (long long) total;
        }
        return 0;
    }

    void transfer(Job job) {
        const std::string part = dir + "/" + job.name + ".part";
        bool again = true;
        CURLcode result = CURLE_OK;
        std::string type;
        long code = 0;
        Transfer t{this, nullptr, job.id, 0, job.total, nullptr, false, false};
        for (int round = 0; again && round < 2; round++) {
            again = false;
            t.from = sizeOf(part);
            t.changed = false;
            t.f = fopen(part.c_str(), t.from > 0 ? "ab" : "wb");
            if (!t.f) { t.writeFailed = true; break; }
            char *buffer = (char *) memalign(0x40, 256 * 1024);
            if (buffer) setvbuf(t.f, buffer, _IOFBF, 256 * 1024);
            CURL *c = t.curl = curl_easy_init();
            curl_easy_setopt(c, CURLOPT_URL, job.url.c_str());
            if (!ca.empty()) curl_easy_setopt(c, CURLOPT_CAINFO, ca.c_str());
            curl_easy_setopt(c, CURLOPT_USERAGENT, agent.c_str());
            curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
            curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "http,https");
            curl_easy_setopt(c, CURLOPT_REDIR_PROTOCOLS_STR, "http,https");
            if (!job.jar.empty()) curl_easy_setopt(c, CURLOPT_COOKIEFILE, job.jar.c_str()); // lus seulement
            curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 15L);
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 100L);
            curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 30L);
            curl_easy_setopt(c, CURLOPT_FAILONERROR, 1L);
            curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(c, CURLOPT_RESUME_FROM_LARGE, (curl_off_t) t.from);
            curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, receive);
            curl_easy_setopt(c, CURLOPT_WRITEDATA, &t);
            curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
            curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, progress);
            curl_easy_setopt(c, CURLOPT_XFERINFODATA, &t);
            if (setup) setup(c);
            result = curl_easy_perform(c);
            char *kind = nullptr;
            curl_easy_getinfo(c, CURLINFO_CONTENT_TYPE, &kind);
            type = kind ? kind : "";
            curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
            curl_easy_cleanup(c);
            if (fclose(t.f) != 0) t.writeFailed = true;
            free(buffer);
            // le serveur ne sait pas reprendre, ou le fichier a change : on recommence du debut
            if (t.from > 0 && (result == CURLE_RANGE_ERROR || code == 416 || t.changed) && !quit && stopId != job.id) {
                remove(part.c_str());
                t.expected = 0;
                again = true;
            }
        }
        std::string low = job.name;
        for (char &c : low) c = tolower((unsigned char) c);
        // une page web (erreur, connexion) a la place du fichier attendu
        const bool page = result == CURLE_OK && type.find("text/html") != std::string::npos && low.find(".htm") == std::string::npos;
        bool wait = false;
        {
            std::lock_guard<std::mutex> held(lock);
            Job *j = find(job.id);
            if (!j) return;
            const bool stopped = stopId == job.id;
            const int why = stopped ? stopWhy.load() : 0;
            if (stopped) stopId = 0;
            if (why == 2) {
                remove(part.c_str());
                erase(job.id);
            } else if (result == CURLE_OK && !t.writeFailed && !page) {
                std::string name = j->name;
                if (exists(dir + "/" + name)) name = unique(name, j->id);
                if (rename(part.c_str(), (dir + "/" + name).c_str()) == 0) {
                    Job over = *j;
                    over.name = name;
                    over.state = DONE;
                    over.done = over.total = sizeOf(dir + "/" + name);
                    ended.push_back(over);
                    erase(job.id);
                } else {
                    j->state = FAILED;
                    j->error = "write";
                }
            } else if (why == 1 || quit) {
                j->state = PAUSED;
            } else {
                if (page) remove(part.c_str()); // une page d'erreur ou de connexion a la place du fichier
                j->error = t.writeFailed ? "write" : page ? "page" : code >= 400 ? "HTTP " + std::to_string(code) : curl_easy_strerror(result);
                j->done = sizeOf(part);
                // coupure reseau : deux nouveaux essais, qui reprennent ou on en etait
                if (!t.writeFailed && !page && code < 400 && ++j->tries < 3) { j->state = WAITING; wait = true; }
                else {
                    j->state = FAILED;
                    ended.push_back(*j);
                }
            }
            save();
        }
        for (int i = 0; wait && i < 30 && !quit; i++) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

public:
    std::string ca, agent;
    std::function<void(CURL *)> setup; // reglages reseau en plus

    // dossier des fichiers, liste gardee d'un lancement a l'autre (les telechargements y reviennent en pause)
    void open(const std::string &folder, const std::string &file, const std::string &jar) {
        std::lock_guard<std::mutex> held(lock);
        dir = folder;
        list = file;
        FILE *f = fopen(file.c_str(), "r");
        char line[4096];
        while (f && fgets(line, sizeof line, f)) {
            std::vector<std::string> field(1);
            for (const char *p = line; *p && *p != '\n' && *p != '\r'; p++)
                if (*p == '\t') field.push_back("");
                else field.back() += *p;
            if (field.size() != 4 || field[1].compare(0, 4, "http") != 0 || field[2].empty() || field[2].find('/') != std::string::npos ||
                field[2][0] == '.') continue;
            Job j;
            j.id = nextId++;
            j.total = atoll(field[0].c_str());
            j.url = field[1];
            j.name = field[2];
            j.original = field[3];
            j.jar = jar;
            j.state = PAUSED;
            j.done = sizeOf(dir + "/" + j.name + ".part");
            jobs.push_back(j);
        }
        if (f) fclose(f);
    }

    // Renvoie le nom du fichier qui sera cree
    std::string add(const std::string &url, const std::string &name, const std::string &jar, bool secret) {
        std::lock_guard<std::mutex> held(lock);
        for (Job &j : jobs) // deja dans la file : on la relance au lieu de la doubler
            if (j.url == url) {
                if (j.state == PAUSED || j.state == FAILED) { j.state = WAITING; j.tries = 0; }
                return j.name;
            }
        Job j;
        j.id = nextId++;
        j.url = url;
        j.original = name;
        j.name = unique(name, j.id);
        j.jar = jar;
        j.secret = secret;
        jobs.push_back(j);
        save();
        return j.name;
    }
    void pause(int id) {
        std::lock_guard<std::mutex> held(lock);
        Job *j = find(id);
        if (!j) return;
        if (j->state == ACTIVE) { stopWhy = 1; stopId = id; }
        else if (j->state == WAITING) j->state = PAUSED;
    }
    void resume(int id) {
        std::lock_guard<std::mutex> held(lock);
        Job *j = find(id);
        if (j && (j->state == PAUSED || j->state == FAILED)) { j->state = WAITING; j->tries = 0; j->error.clear(); }
    }
    void cancel(int id) {
        std::lock_guard<std::mutex> held(lock);
        Job *j = find(id);
        if (!j) return;
        if (j->state == ACTIVE) { stopWhy = 2; stopId = id; return; }
        remove((dir + "/" + j->name + ".part").c_str());
        erase(id);
        save();
    }
    std::vector<Job> snapshot() {
        std::lock_guard<std::mutex> held(lock);
        return jobs;
    }
    // Ce qui vient de se terminer (reussi ou abandonne), une seule fois
    std::vector<Job> takeEnded() {
        std::lock_guard<std::mutex> held(lock);
        std::vector<Job> out;
        out.swap(ended);
        return out;
    }

    void run() {
        while (!quit) {
            Job job;
            {
                std::lock_guard<std::mutex> held(lock);
                for (Job &j : jobs)
                    if (j.state == WAITING) {
                        j.state = ACTIVE;
                        j.error.clear();
                        if (stopId == j.id) stopId = 0;
                        job = j;
                        break;
                    }
            }
            if (job.id) transfer(job);
            else std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
    // Demande a run() de finir ; ce qui etait en cours reste en pause, avec son morceau
    void stop() { quit = true; }
    void restart() { quit = false; } // avant de relancer un fil
    void finish() { // apres la fin du fil
        std::lock_guard<std::mutex> held(lock);
        for (const Job &j : jobs) // navigation privee : le morceau deja recu ne reste pas sur la carte
            if (j.secret) remove((dir + "/" + j.name + ".part").c_str());
        save();
    }
};
}
