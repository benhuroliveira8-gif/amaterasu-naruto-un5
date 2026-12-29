// [Projeto N] Ver pn_ritmo.hpp.
#include "pn_ritmo.hpp"
#include "pn_desempenho.hpp"
#include "ps2/pn_tempo.hpp"
#include "ps2/system.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>

namespace pn_ritmo {
namespace {

std::atomic<int> g_refresh{0};       // Hz do monitor onde a janela esta
std::atomic<bool> g_primary{true};   // o Windows so diz a hora exata do monitor principal

double freq() { static const double f = static_cast<double>(SDL_GetPerformanceFrequency()); return f; }

// Periodo da tela e a hora de uma varredura (em contagens do relogio). false = nao da para saber.
bool display_phase(double &period, std::uint64_t &vblank) {
#ifdef _WIN32
    if (!g_primary.load(std::memory_order_relaxed)) return false;
    using Fn = HRESULT(WINAPI *)(HWND, DWM_TIMING_INFO *);
    static const Fn get = [] { const HMODULE m = LoadLibraryW(L"dwmapi.dll"); return m ? reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(m, "DwmGetCompositionTimingInfo"))) : nullptr; }();
    if (!get) return false;
    DWM_TIMING_INFO t{};
    t.cbSize = sizeof t;
    if (get(nullptr, &t) != S_OK || !t.qpcRefreshPeriod || !t.qpcVBlank) return false;
    period = static_cast<double>(t.qpcRefreshPeriod);
    vblank = t.qpcVBlank;
    const double hz = freq() / period;
    return hz > 45.0 && hz < 600.0;
#else
    (void)period; (void)vblank;
    return false;
#endif
}

}  // namespace

void set_window(SDL_Window *window) {
    static Uint32 at = 0;
    const Uint32 now = SDL_GetTicks();
    if (at && now - at < 1500) return;
    at = now ? now : 1;
    const int d = SDL_GetWindowDisplayIndex(window);
    SDL_DisplayMode m{};
    if (d >= 0 && SDL_GetCurrentDisplayMode(d, &m) == 0) g_refresh = m.refresh_rate;
    g_primary = d == 0;
}

int refresh() { return g_refresh.load(); }

void sleep_until(std::uint64_t target, bool (*stop)()) {
    const double f = freq();
#ifdef _WIN32
    static thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
#endif
    for (;;) {
        const std::uint64_t now = SDL_GetPerformanceCounter();
        if (now >= target || (stop && stop())) return;
        const double ms = static_cast<double>(target - now) * 1000.0 / f;
#ifdef _WIN32
        if (timer && ms > 0.8) {
            LARGE_INTEGER due;
            due.QuadPart = -static_cast<LONGLONG>(std::min(ms - 0.6, 8.0) * 10000.0);
            if (SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(timer, 20); continue; }
        }
#endif
        if (ms > 2.2) SDL_Delay(1);
        else if (ms > 0.3) SDL_Delay(0);
        // o resto e girando: a espera do sistema nao tem essa precisao
    }
}

void Clock::wait(double hz, bool lock, bool (*stop)()) {
    const double f = freq();
    double step = f / hz, phase = 0.0;
    if (lock) {
        double p = 0.0;
        std::uint64_t v = 0;
        if (display_phase(p, v)) {
            const double n = std::max(1.0, std::round(step / p));
            if (std::fabs(p * n / step - 1.0) < 0.012) {  // 59,94 em tela de 60, 120, 240 Hz...: anda junto com ela
                step = p * n;
                if (next_) {  // o quadro comeca ~3 ms depois da varredura: sobra tempo para desenhar ate a proxima
                    double off = std::fmod(static_cast<double>(static_cast<std::int64_t>(next_ - v)) - f * 0.003, p);
                    if (off > p * 0.5) off -= p;
                    if (off < -p * 0.5) off += p;
                    phase = -std::clamp(off * 0.05, -f * 0.00025, f * 0.00025);
                }
            }
        }
    }
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (!next_ || static_cast<double>(static_cast<std::int64_t>(next_ - now)) > step * 4.0) next_ = now;
    next_ = static_cast<std::uint64_t>(static_cast<double>(next_) + step + phase);
    const double late = static_cast<double>(static_cast<std::int64_t>(now - next_));
    if (late > step * 3.0) next_ = now;  // parou por muito tempo: nao corre atras
    if (late < 0.0) sleep_until(next_, stop);
    note(std::max(0.0, late * 1000.0 / f));
}

// Um quadro atrasou: o que mais cresceu desde o quadro anterior leva a culpa. Vai para o log, para o relato do jogador dizer a causa.
constexpr const char *kBlame[] = {"disco", "texturas novas", "memoria de textura", "nomes de textura", "tela/placa", "envio a placa", "desenho", "geometria", "placa de video", "jogo"};
void Clock::blame(double ms, bool late) {
    static_assert(pn_tempo::kParts == 9);
    double spent[10] = {};
    for (int i = 0; i < pn_tempo::kParts; ++i) {
        const std::uint64_t now = pn_tempo::g_us[i].load(std::memory_order_relaxed);
        spent[i] = static_cast<double>(now - seen_us_[i]) / 1000.0;
        seen_us_[i] = now;
    }
    double waited[3];
    for (int i = 0; i < 3; ++i) {
        const double now = ps2::thread_waited_ms(i);
        waited[i] = now - seen_wait_[i];
        seen_wait_[i] = now;
    }
    const std::uint32_t tasks = pn_tempo::g_tasks.load() - seen_tasks_;
    seen_tasks_ += tasks;
    if (!late) return;
    if (ms > 21.0 && shown_ < 8) {  // alguns exemplos por minuto, com tudo o que se sabe
        ++shown_;
        std::fprintf(stderr, "[travada] %.0f ms | placa %.1f ms, tarefas %u, alivio %.0f%% | tela %.1f, envio %.1f, nomes %.1f, texturas %.1f, memoria %.1f, disco %.1f | espera: jogo %.0f, geometria %.0f, desenho %.0f\n", ms,
                     static_cast<double>(pn_tempo::g_card_ms.load()), tasks, static_cast<double>(pn_tempo::g_cut.load()) * 100.0, spent[pn_tempo::screen], spent[pn_tempo::submit], spent[pn_tempo::names], spent[pn_tempo::textures],
                     spent[pn_tempo::texture_memory], spent[pn_tempo::disc], waited[0], waited[1], waited[2]);
    }
    // o jogo esperou pelas outras threads? entao foi quem menos descansou; senao, foi o proprio jogo
    double known = 0.0;
    for (int i = 0; i < pn_tempo::kParts; ++i) known = std::max(known, spent[i]);
    if (known < ms * 0.25) {
        if (waited[0] < ms * 0.25) spent[9] = ms;
        else if (waited[2] <= waited[1]) spent[pn_tempo::drawing] = ms;
        else spent[pn_tempo::geometry] = ms;
    }
    const auto who = static_cast<std::size_t>(std::max_element(spent, spent + 10) - spent);
    ++blames_[who];
    costs_[who] = std::max(costs_[who], ms);
}

void Clock::note(double late_ms) {
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (last_) {
        const double ms = static_cast<double>(now - last_) * 1000.0 / freq();
        if (ms < 1000.0) {  // mais que isso foi pausa ou tela de carregamento
            const std::lock_guard<std::mutex> lock(mutex_);
            times_.push_back(static_cast<float>(ms));
            worst_ = std::max(worst_, ms);
            pn_desempenho::frame(ms, late_ms > 4.0);
        }
        if (late_ms > 4.0) ++late_;
        blame(ms, late_ms > 4.0 && ms < 1000.0);
    }
    last_ = now;
    if (!log_at_) log_at_ = now;
    // sessoes curtas tambem precisam da medida: 15 s, mais 15 s, e depois uma por minuto (e ao fechar o jogo)
    if (static_cast<double>(now - log_at_) > freq() * (reports_ < 2 ? 15.0 : 60.0)) report();
}

void Clock::report() {
    const std::lock_guard<std::mutex> lock(mutex_);
    log_at_ = SDL_GetPerformanceCounter();
    ++reports_;
    shown_ = 0;
    if (times_.size() > 30) {  // num PC lento, 15 segundos rendem poucos quadros
        std::vector<float> t = times_;
        std::sort(t.begin(), t.end());
        double sum = 0.0;
        for (const float x : t) sum += x;
        const auto at = [&](double q) { return static_cast<double>(t[std::min(t.size() - 1, static_cast<std::size_t>(q * static_cast<double>(t.size())))]); };
        std::fprintf(stderr, "[ritmo] %s: %zu quadros, media %.2f fps, 99%% ate %.1f ms, 99,9%% ate %.1f ms, pior %.1f ms, atrasados %u, tela %d Hz%s%s\n", name_, t.size(),
                     1000.0 * static_cast<double>(t.size()) / sum, at(0.99), at(0.999), worst_, late_, g_refresh.load(), g_primary.load() ? "" : " (secundaria)", pn_desempenho::log_line().c_str());
        std::string why;
        for (std::size_t i = 0; i < std::size(kBlame); ++i)
            if (blames_[i]) {
                char part[80];
                std::snprintf(part, sizeof part, "%s%s %u (ate %.0f ms)", why.empty() ? "" : " | ", kBlame[i], blames_[i], costs_[i]);
                why += part;
            }
        if (!why.empty()) std::fprintf(stderr, "[atrasos] %s\n", why.c_str());
    }
    std::fill(std::begin(blames_), std::end(blames_), 0u);
    std::fill(std::begin(costs_), std::end(costs_), 0.0);
    times_.clear();
    late_ = 0;
    worst_ = 0.0;
}

void Feed::push(SDL_AudioDeviceID device, const std::int16_t *s, std::size_t frames, int rate) {
    if (!device || !frames) return;
    const double target = rate * 0.060, queued = SDL_GetQueuedAudioSize(device) / 4.0;
    if (queued > rate * 0.5) return;  // o som parou de tocar (saida desligada): nao acumula
    if (queued < 1.0) {               // comecou agora ou secou: um pouco de silencio na frente, para nao secar de novo
        static const std::vector<std::int16_t> quiet(static_cast<std::size_t>(48000 * 0.05) * 2, 0);
        SDL_QueueAudio(device, quiet.data(), static_cast<Uint32>(static_cast<std::size_t>(rate * 0.05) * 4));
        level_ = -1.0;
    }
    if (level_ < 0.0) level_ = target;
    level_ += (queued - level_) * std::min(1.0, static_cast<double>(frames) / (rate * 0.4));
    const double step = 1.0 + std::clamp((level_ - target) / target * 0.008, -0.005, 0.005);
    in_.assign(tail_, tail_ + 8);
    in_.insert(in_.end(), s, s + frames * 2);
    out_.clear();
    // curva cubica (Catmull-Rom) entre as amostras 1 e 2 de cada grupo de 4
    while (pos_ < static_cast<double>(frames)) {
        const auto i = static_cast<std::size_t>(pos_);
        const float t = static_cast<float>(pos_ - static_cast<double>(i));
        for (std::size_t c = 0; c < 2; ++c) {
            const float a = in_[i * 2 + c], b = in_[i * 2 + 2 + c], d = in_[i * 2 + 4 + c], e = in_[i * 2 + 6 + c];
            const float v = b + 0.5f * t * (d - a + t * (2.0f * a - 5.0f * b + 4.0f * d - e + t * (3.0f * (b - d) + e - a)));
            out_.push_back(static_cast<std::int16_t>(std::clamp(std::lround(v), -32768l, 32767l)));
        }
        pos_ += step;
    }
    pos_ -= static_cast<double>(frames);
    std::memcpy(tail_, in_.data() + in_.size() - 8, sizeof tail_);
    SDL_QueueAudio(device, out_.data(), static_cast<Uint32>(out_.size() * 2));
}

}  // namespace pn_ritmo
