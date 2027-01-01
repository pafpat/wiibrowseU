// Fils des WebSocket et des Web Workers. Une page quittee ne doit pas figer l'ecran : les fils sont
// prevenus, puis recueillis quand ils ont fini (reap), sauf a la fermeture (reap(true)).
// Aucune dependance a la console : main.cpp remplace "spawn" et "join" pour donner plus de pile.
#pragma once
#include <atomic>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

namespace threads {

static std::function<void *(std::function<void()>)> spawn = [](std::function<void()> f) -> void * { return new std::thread(f); };
static std::function<void(void *)> join = [](void *t) {
    std::thread *thread = (std::thread *) t;
    thread->join();
    delete thread;
};

struct Running {
    std::atomic<bool> stop{false}, finished{false};
    void *handle = nullptr;
};
static std::vector<std::shared_ptr<Running>> dying;

static void start(const std::shared_ptr<Running> &what, std::function<void()> work) {
    what->handle = spawn([what, work] {
        work();
        what->finished = true;
    });
    if (!what->handle) what->finished = true;
}
static void reap(bool wait = false) {
    for (size_t i = dying.size(); i-- > 0;)
        if (wait || dying[i]->finished) {
            if (dying[i]->handle) join(dying[i]->handle);
            dying.erase(dying.begin() + i);
        }
}
static void drop(const std::shared_ptr<Running> &what) {
    what->stop = true;
    dying.push_back(what);
}
}
