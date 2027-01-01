// Juste ce que js.h demande a SDL, pour le banc d'essai sur PC
#pragma once
#include <chrono>
#include <cstdint>
#include <thread>
typedef uint32_t Uint32;
static inline Uint32 SDL_GetTicks() {
    static const auto start = std::chrono::steady_clock::now();
    return (Uint32) std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
}
static inline void SDL_Delay(Uint32 ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
