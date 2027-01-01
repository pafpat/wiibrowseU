// Test PC de downloads.h (reseau requis) :
//   g++ -std=c++17 -O1 -Wall -o /tmp/downloads-test tests/downloads-test.cpp -lcurl -pthread && /tmp/downloads-test
#include <cstring>
#include "../downloads.h"

static int failed = 0;
static void expect(bool ok, const char *what) {
    printf("%s %s\n", ok ? "ok   " : "ECHEC", what);
    failed += !ok;
}
static std::string read(const std::string &file) {
    std::string out;
    FILE *f = fopen(file.c_str(), "rb");
    char buf[65536];
    for (size_t n; f && (n = fread(buf, 1, sizeof buf, f));) out.append(buf, n);
    if (f) fclose(f);
    return out;
}
static void write(const std::string &file, const std::string &data) {
    FILE *f = fopen(file.c_str(), "wb");
    fwrite(data.data(), 1, data.size(), f);
    fclose(f);
}
static std::vector<dl::Job> waitFor(dl::Queue &q, size_t count) {
    std::vector<dl::Job> all;
    for (int i = 0; i < 600 && all.size() < count; i++) {
        for (const dl::Job &j : q.takeEnded()) all.push_back(j);
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    return all;
}

int main() {
    const std::string dir = "/tmp/dl-test", list = dir + "/list.txt";
    mkdir(dir.c_str(), 0777);
    for (const char *f : {"cacert.pem", "2-cacert.pem", "page.html", "cacert.pem.part", "page.html.part", "list.txt", "x.bin", "x.bin.part"})
        remove((dir + "/" + f).c_str());
    const std::string big = "https://curl.se/ca/cacert.pem";
    std::string whole;
    {
        dl::Queue q;
        q.agent = "wwwiiu-test";
        q.open(dir, list, "");
        std::thread worker([&] { q.run(); });
        expect(q.add(big, "cacert.pem", "", false) == "cacert.pem", "ajoute");
        std::vector<dl::Job> done = waitFor(q, 1);
        whole = read(dir + "/cacert.pem");
        expect(done.size() == 1 && done[0].state == dl::DONE && whole.size() > 100000 && done[0].total == (long long) whole.size(), "telecharge en entier");
        expect(read(dir + "/cacert.pem.part").empty() && q.snapshot().empty(), "plus de morceau ni de file");

        // reprise : un morceau deja la
        remove((dir + "/cacert.pem").c_str());
        write(dir + "/cacert.pem.part", whole.substr(0, 50000));
        write(list, std::to_string(whole.size()) + "\t" + big + "\tcacert.pem\tcacert.pem\n");
        q.stop();
        worker.join();
    }
    {
        dl::Queue q;
        q.agent = "wwwiiu-test";
        q.open(dir, list, "");
        std::vector<dl::Job> jobs = q.snapshot();
        expect(jobs.size() == 1 && jobs[0].state == dl::PAUSED && jobs[0].done == 50000, "retrouve en pause au lancement");
        std::thread worker([&] { q.run(); });
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        expect(q.snapshot()[0].state == dl::PAUSED, "reste en pause sans demande");
        q.resume(jobs[0].id);
        expect(waitFor(q, 1).size() == 1 && read(dir + "/cacert.pem") == whole, "reprise : fichier identique");

        // meme nom deja pris
        expect(q.add(big + "?2", "cacert.pem", "", true) == "2-cacert.pem", "autre nom si le fichier existe");
        waitFor(q, 1);
        expect(read(list).empty(), "navigation privee : rien dans la liste");

        // fichier change sur le serveur depuis le debut : on recommence
        write(dir + "/page.html.part", "debris");
        write(list, "999999\thttps://example.com/\tpage.html\tpage.html\n");
        q.stop();
        worker.join();
    }
    {
        dl::Queue q;
        q.agent = "wwwiiu-test";
        q.open(dir, list, "");
        std::thread worker([&] { q.run(); });
        q.resume(q.snapshot()[0].id);
        std::vector<dl::Job> done = waitFor(q, 1);
        const std::string got = read(dir + "/page.html");
        expect(done.size() == 1 && done[0].state == dl::DONE && got.find("debris") == std::string::npos && got.find("Example Domain") != std::string::npos,
               "fichier change : recommence");

        // erreur du serveur, puis annulation
        q.add("https://curl.se/introuvable-wwwiiu.bin", "x.bin", "", false);
        std::vector<dl::Job> bad = waitFor(q, 1);
        expect(bad.size() == 1 && bad[0].state == dl::FAILED && bad[0].error == "HTTP 404", "erreur 404 signalee");
        q.cancel(q.snapshot()[0].id);
        expect(q.snapshot().empty() && read(list).empty(), "annule et oublie");
        q.stop();
        worker.join();
    }
    printf("%d echec(s)\n", failed);
    return failed ? 1 : 0;
}
