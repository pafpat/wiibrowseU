// Memoire reseau fournie par l'application (somemopt) : sans elle, la console donne peu de place aux
// donnees recues et le debit reste bas. A utiliser avec l'option SO_RUSRBUF sur chaque connexion.
#include <malloc.h>
#include <nn/nets2/somemopt.h>
#include <thread>

extern "C" void socket_lib_finish();

namespace netmem {
static const uint32_t SIZE = 3 * 1024 * 1024; // le maximum accepte
static void *buffer = nullptr;
static std::thread worker;

static void start() {
    buffer = memalign(0x40, SIZE);
    if (!buffer) return;
    // cet appel ne rend la main qu'a la fermeture du reseau : il lui faut son propre fil
    worker = std::thread([] { somemopt(SOMEMOPT_REQUEST_INIT, buffer, SIZE, SOMEMOPT_FLAGS_BIG_BUFFERS); });
}
// a la toute fin : fermer le reseau libere le fil
static void stop() {
    if (!worker.joinable()) return;
    socket_lib_finish();
    worker.join();
    free(buffer);
}
}
