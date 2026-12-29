// O raio e um caminho torto de alguns quilometros que esquenta de uma vez. Cada pedaco dele solta um estouro curto (onda em N), e o
// som de cada um chega numa hora diferente, porque uns estao mais longe: dai o estalo seco no comeco e o ronco que rola depois.
// O ar come os agudos no caminho, e os morros devolvem ecos. Modelo de A. A. Few, 1969.
#include "pn_trovao.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

namespace pn_trovao {
namespace {
constexpr float kRate = 48000.0f, kSound = 340.0f;
constexpr int kSounds = 6;  // dos mais longes aos mais perto
std::array<std::vector<float>, kSounds> g_sounds;  // estereo
std::atomic<int> g_ready{0};
std::atomic<bool> g_started{false};
struct Voice { int sound = -1; std::size_t at = 0; float gain = 0.0f; };
std::array<Voice, 3> g_voices;

struct Dice {
    std::uint32_t n;
    float one() { n ^= n << 13; n ^= n >> 17; n ^= n << 5; return static_cast<float>(n) / 4294967296.0f; }
    float both() { return one() * 2.0f - 1.0f; }
    float bell() { return (both() + both() + both()) * 0.58f; }
};

std::vector<float> make(int which) {
    Dice d{0x9E3779B9u * static_cast<std::uint32_t>(which + 3)};
    for (int i = 0; i < 20; ++i) d.one();
    const float away = std::array<float, kSounds>{5200.0f, 3600.0f, 2300.0f, 1300.0f, 620.0f, 210.0f}[static_cast<std::size_t>(which)];
    const float seconds = 13.0f;
    const auto total = static_cast<std::size_t>(seconds * kRate);
    // faixas de distancia: cada uma perde os agudos conforme o caminho no ar
    constexpr int kBands = 10;
    std::array<std::vector<float>, kBands> left, right;
    for (int b = 0; b < kBands; ++b) left[static_cast<std::size_t>(b)].assign(total, 0.0f), right[static_cast<std::size_t>(b)].assign(total, 0.0f);
    float nearest = 1e9f;
    struct Piece { float x, y, z, dx, dy, dz, size; };
    std::vector<Piece> pieces;
    const auto channel = [&](float x, float y, float z, float vx, float vy, float vz, float length, float size) {
        float px = vx, py = vy, pz = vz;
        for (float gone = 0.0f; gone < length && z > 0.0f;) {
            const float step = 6.0f + 10.0f * d.one();
            // torto em todas as escalas: a cada passo muda um pouco, e de vez em quando muda muito
            const float bend = d.one() < 0.07f ? 1.5f : 0.42f;
            px = px * 0.86f + vx * 0.14f + d.bell() * bend, py = py * 0.86f + vy * 0.14f + d.bell() * bend, pz = pz * 0.86f + vz * 0.14f + d.bell() * bend;
            const float l = std::max(std::sqrt(px * px + py * py + pz * pz), 0.2f);
            pieces.push_back({x, y, z, px / l, py / l, pz / l, size * (0.35f + 1.3f * d.one() * d.one())});
            x += px / l * step, y += py / l * step, z += pz / l * step, gone += step;
        }
    };
    // do chao para cima, e depois quase deitado dentro da nuvem: e a parte deitada que faz o ronco comprido
    const float turn = d.one() * 6.2832f;
    channel(away * std::cos(turn), away * std::sin(turn), 5.0f, d.both() * 0.25f, d.both() * 0.25f, 1.0f, 2600.0f, 1.0f);
    const Piece top = pieces.back();
    for (int i = 0; i < 3; ++i) {
        const float a = d.one() * 6.2832f;
        channel(top.x, top.y, top.z, std::cos(a), std::sin(a), 0.10f * d.both(), 1600.0f + 1800.0f * d.one(), 0.75f);
    }
    for (int i = 0; i < 7; ++i) {  // galhos
        const Piece from = pieces[static_cast<std::size_t>(d.one() * 140.0f)];
        channel(from.x, from.y, from.z, d.both(), d.both(), 0.5f * d.both(), 150.0f + 450.0f * d.one(), 0.40f);
    }
    for (const Piece &p : pieces) nearest = std::min(nearest, std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z));
    const int strokes = which >= 3 ? 3 : 2;  // o mesmo caminho descarrega mais de uma vez, com uns 50 ms entre elas
    float when = 0.0f, power = 1.0f;
    for (int s = 0; s < strokes; ++s) {
        for (const Piece &p : pieces) {
            const float r = std::max(std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z), 40.0f);
            const float facing = std::fabs(p.x * p.dx + p.y * p.dy + p.z * p.dz) / r;  // o estouro sai de lado, nao na ponta
            const float loud = p.size * power * (1.08f - facing) * (nearest / r);
            const float start = ((r - nearest) / kSound + when + 0.004f * d.one()) * kRate;
            const float fine = d.one();
            const float width = (0.0006f + 0.0042f * fine * fine + 0.0000013f * r) * kRate;  // curto de perto, esticado pelo caminho
            const int band = std::min(kBands - 1, static_cast<int>(std::log2(r / 40.0f) * 1.25f));
            const float side = 0.5f + 0.42f * p.x / r;
            const auto first = static_cast<std::size_t>(start);
            const auto count = static_cast<std::size_t>(width);
            if (first + count + 2 >= total) continue;
            float *l = left[static_cast<std::size_t>(band)].data() + first, *q = right[static_cast<std::size_t>(band)].data() + first;
            const auto late = static_cast<std::size_t>(12.0f * std::fabs(p.x / r));
            for (std::size_t i = 0; i < count; ++i) {
                const float t = static_cast<float>(i) / width, wave = (1.0f - 2.0f * t) * loud;
                l[i + (p.x > 0.0f ? late : 0)] += wave * std::sqrt(1.0f - side);
                q[i + (p.x > 0.0f ? 0 : late)] += wave * std::sqrt(side);
            }
        }
        when += 0.045f + 0.06f * d.one(), power *= 0.55f;
    }
    std::vector<float> out(total * 2, 0.0f);
    for (int b = 0; b < kBands; ++b) {
        const float r = 40.0f * std::exp2((static_cast<float>(b) + 0.5f) / 1.25f);
        const float cut = std::clamp(2600000.0f / (r + 100.0f), 420.0f, 11000.0f), k = 1.0f - std::exp(-6.2832f * cut / kRate);
        for (int c = 0; c < 2; ++c) {
            const std::vector<float> &in = c ? right[static_cast<std::size_t>(b)] : left[static_cast<std::size_t>(b)];
            float one = 0.0f, two = 0.0f;
            for (std::size_t i = 0; i < total; ++i) {
                one += (in[i] - one) * k, two += (one - two) * k;
                out[i * 2 + static_cast<std::size_t>(c)] += two;
            }
        }
    }
    // ecos dos morros e das nuvens: chegam depois, mais graves e espalhados
    const std::vector<float> dry = out;
    for (int e = 0; e < 16; ++e) {
        const float later = 0.12f + 3.4f * d.one() * d.one() + 0.10f * static_cast<float>(e), gain = 0.42f * std::exp(-later * 0.62f) * (0.6f + 0.6f * d.one());
        const float k = 1.0f - std::exp(-6.2832f * (520.0f / (1.0f + later)) / kRate), pan = 0.5f + 0.4f * d.both();
        const auto shift = static_cast<std::size_t>(later * kRate) * 2;
        float low = 0.0f;
        for (std::size_t i = shift; i + 1 < out.size(); i += 2) {
            low += ((dry[i - shift] + dry[i - shift + 1]) * 0.5f - low) * k;
            out[i] += low * gain * (1.0f - pan) * 2.0f, out[i + 1] += low * gain * pan * 2.0f;
        }
    }
    // o ouvido guarda o corpo do som entre 40 e 150 Hz: reforca de leve, e corta o que caixa nenhuma toca
    float peak = 0.0f, slow[2] = {}, slow2[2] = {}, body[2] = {}, body2[2] = {};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const std::size_t c = i & 1u;
        slow[c] += (out[i] - slow[c]) * 0.0072f;  // tira abaixo de uns 50 Hz
        const float w = out[i] - slow[c];
        slow2[c] += (w - slow2[c]) * 0.0060f;
        const float v = w - slow2[c];
        body[c] += (v - body[c]) * 0.018f, body2[c] += (body[c] - body2[c]) * 0.018f;
        out[i] = v + body2[c] * 0.7f;
        peak = std::max(peak, std::fabs(out[i]));
    }
    // compressao: o ronco tem que se ouvir junto do estalo, como de verdade
    float hold = 0.0f;
    for (std::size_t i = 0; i < total; ++i) {
        const float now = std::max(std::fabs(out[i * 2]), std::fabs(out[i * 2 + 1])) / std::max(peak, 1e-6f);
        hold = std::max(now, hold - hold * 0.000045f);
        const float ease = std::pow(std::max(hold, 0.004f), away > 1000.0f ? -0.40f : -0.24f);
        const float t = static_cast<float>(i) / kRate, end = std::clamp((seconds - t) / 4.0f, 0.0f, 1.0f), begin = std::min(1.0f, t * 700.0f);
        for (std::size_t c = 0; c < 2; ++c) out[i * 2 + c] = std::tanh(out[i * 2 + c] / peak * ease * 1.5f) * 0.80f * end * end * begin;
    }
    return out;
}
}  // namespace

void prepare() {
    if (g_started.exchange(true)) return;
    std::thread([] {
        for (int i = 0; i < kSounds; ++i) {
            g_sounds[static_cast<std::size_t>(i)] = make(i);
            g_ready.store(i + 1, std::memory_order_release);
        }
        if (const char *folder = std::getenv("PN_TROVAO"))  // teste: guarda os sons em arquivos
            for (int i = 0; i < kSounds; ++i)
                if (std::FILE *f = std::fopen((std::string(folder) + "/trovao" + std::to_string(i) + ".f32").c_str(), "wb")) {
                    std::fwrite(g_sounds[static_cast<std::size_t>(i)].data(), 4, g_sounds[static_cast<std::size_t>(i)].size(), f);
                    std::fclose(f);
                }
    }).detach();
}

void strike(float near) {
    const int ready = g_ready.load(std::memory_order_acquire);
    if (!ready) return;
    const int which = std::clamp(static_cast<int>(near * static_cast<float>(kSounds)), 0, ready - 1);
    Voice *to = &g_voices[0];
    for (Voice &v : g_voices)
        if (v.sound < 0 || v.at > to->at) to = &v;
    *to = {which, 0, 0.42f + 0.58f * near};
}

bool sounding() {
    for (const Voice &v : g_voices)
        if (v.sound >= 0) return true;
    return false;
}

void add(float *stereo, std::size_t frames, float volume) {
    for (Voice &v : g_voices) {
        if (v.sound < 0) continue;
        const std::vector<float> &s = g_sounds[static_cast<std::size_t>(v.sound)];
        const std::size_t count = std::min(frames * 2, s.size() - v.at);
        for (std::size_t i = 0; i < count; ++i) stereo[i] += s[v.at + i] * v.gain * volume;
        v.at += count;
        if (v.at >= s.size()) v.sound = -1;
    }
}
}  // namespace pn_trovao
