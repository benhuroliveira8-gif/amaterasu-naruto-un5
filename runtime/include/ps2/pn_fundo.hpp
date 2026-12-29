// [Projeto Amaterasu] Gravacoes que nao podem parar o jogo (F9): uma de cada vez, noutra linha de trabalho.
#pragma once
#include <functional>
#include <mutex>
#include <thread>

namespace pn_fundo {
inline std::mutex g_lock;
inline std::thread g_worker;
inline void wait() {  // antes de sair do programa e antes de ler um arquivo que pode estar sendo gravado
    const std::lock_guard<std::mutex> lock(g_lock);
    if (g_worker.joinable()) g_worker.join();
}
inline void run(std::function<void()> work) {
    const std::lock_guard<std::mutex> lock(g_lock);
    g_worker = std::thread([before = std::move(g_worker), work = std::move(work)]() mutable {
        if (before.joinable()) before.join();
        work();
    });
}
}
