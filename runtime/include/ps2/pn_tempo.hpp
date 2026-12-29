// [Projeto N] De onde vem cada quadro atrasado. Cada parte que pode segurar o jogo soma o seu tempo aqui, e quem marca o
// ritmo (host/pn_ritmo) olha o que cresceu entre um quadro e outro.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace pn_tempo {
enum Part { disc, textures, texture_memory, names, screen, submit, drawing, geometry, card, kParts };
inline std::atomic<std::uint64_t> g_us[kParts] = {};
inline std::atomic<float> g_card_ms{0.0f}, g_cut{0.0f};  // ultimo quadro medido na placa, e quanto o alivio esta tirando
inline std::atomic<std::uint32_t> g_tasks{0};             // tarefas mandadas a placa desde o comeco
inline void add(Part p, std::uint64_t us) { g_us[p].fetch_add(us, std::memory_order_relaxed); }
struct Scope {
    Part part;
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    explicit Scope(Part p) : part(p) {}
    ~Scope() { add(part, static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count())); }
    Scope(const Scope &) = delete;
};
}  // namespace pn_tempo
