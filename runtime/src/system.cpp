#include "dmac.hpp"
#include "gs/gif.hpp"
#include "vif.hpp"
#include "vu_micro.hpp"
#include "gs/gs.hpp"
#include "ps2/pn_fundo.hpp"
#include "gs/queue.hpp"
#include "hw.hpp"
#include "iop/iop.hpp"
#include "iop/sif.hpp"
#include "iop/sio2.hpp"
#include "iop/spu2.hpp"
#include "ipu/ipu.hpp"
#include "ps2/disc.hpp"
#include "kernel.hpp"
#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "ps2/state.hpp"
#include "ps2/state_request.hpp"
#include "pn_estado.hpp"
#include "pn_arco.hpp"
#include "ps2/pn_clima.hpp"
#include "ps2/system.hpp"
#include "ps2/salvar.hpp"
#include "ps2/video.hpp"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <cstdlib>
#include <iterator>
#include <mutex>
#include <stdexcept>
#include <vector>

namespace ps2 {

Cpu g_cpu;
Options g_options;

namespace {

constexpr std::int64_t kMaxSlice = 20000;

struct Event {
    int id;
    std::uint64_t at;
    std::function<void()> action;
};

std::uint64_t g_base = 0;
std::int64_t g_given = 0;
std::vector<Event> g_events;
bool g_halted = false;
std::string g_halt_reason;
std::uint64_t g_frames = 0;
std::uint64_t g_iop_synced = 0;
bool g_state_request = false;
bool g_resumed = false;
std::atomic<int> g_state_operation{0};
std::mutex g_state_mutex;
std::string g_state_path;
void (*g_state_complete)(bool, bool) = nullptr;

std::atomic<std::uint32_t> g_video_options{0};

std::uint64_t next_event_time() {
    std::uint64_t t = UINT64_MAX;
    for (const Event &e : g_events) t = std::min(t, e.at);
    return t;
}

void run_due_events() {
    sync_iop();
    for (;;) {
        const std::uint64_t t = now();
        auto it = std::min_element(g_events.begin(), g_events.end(), [](const Event &a, const Event &b) { return a.at < b.at; });
        if (it == g_events.end() || it->at > t) return;
        auto action = std::move(it->action);
        g_events.erase(it);
        action();
    }
}

void refill(Cpu &c) {
    const std::uint64_t t = now(), next = next_event_time();
    std::int64_t slice = kMaxSlice;
    if (next != UINT64_MAX) slice = std::clamp<std::int64_t>(static_cast<std::int64_t>(next - std::min(next, t)), 1, kMaxSlice);
    set_budget(c, slice);
}

std::uint64_t frame_cycles() { return kEeClock / (g_options.pal ? 50u : 60u); }

void dump_frame() {
    std::vector<std::uint32_t> rgba;
    std::uint32_t w = 0, h = 0;
    if (!gs::display(rgba, w, h)) return;
    char name[512];
    std::snprintf(name, sizeof name, "%s/frame_%05llu.ppm", g_options.frames_dir.c_str(), static_cast<unsigned long long>(g_frames));
    std::FILE *f = std::fopen(name, "wb");
    if (!f) return;
    std::fprintf(f, "P6\n%u %u\n255\n", w, h);
    for (std::uint32_t p : rgba) {
        const std::uint8_t px[3] = {static_cast<std::uint8_t>(p), static_cast<std::uint8_t>(p >> 8), static_cast<std::uint8_t>(p >> 16)};
        std::fwrite(px, 1, 3, f);
    }
    std::fclose(f);
}

void apply_presses() {
    // Once the last press is over the pad is left alone, so the web page's live input works after a scripted start.
    std::uint64_t last = 0;
    for (const Press &p : g_options.presses) last = std::max<std::uint64_t>(last, p.frame + p.frames);
    if (!g_options.presses.empty() && g_frames <= last) {
        std::uint16_t mask = 0;
        std::uint8_t stick = 0;
        for (const Press &p : g_options.presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) {
                mask |= p.buttons;
                stick |= p.stick;
            }
        iop::sio2::set_buttons(0, mask);
        iop::sio2::set_axis(0, 2, (stick & 4u) ? 0x00 : (stick & 8u) ? 0xFF : 0x80);
        iop::sio2::set_axis(0, 3, (stick & 1u) ? 0x00 : (stick & 2u) ? 0xFF : 0x80);
    }
    if (!g_options.axis_presses.empty()) {
        // Outside a hold the stick rests; within one it takes the given tilt.
        std::uint8_t axes[4] = {0x80, 0x80, 0x80, 0x80};
        for (const AxisPress &p : g_options.axis_presses)
            if (g_frames >= p.frame && g_frames < p.frame + p.frames) axes[p.axis] = p.value;
        for (int a = 0; a < 4; ++a) iop::sio2::set_axis(0, a, axes[a]);
    }
}

void time_frames() {
    static const char *spec = std::getenv("PS2_TIME");
    if (!spec) return;
    static const std::uint64_t from = (spec[0] == '+' ? g_frames : 0) + std::strtoull(spec + (spec[0] == '+'), nullptr, 10);
    static const std::uint64_t count = std::strchr(spec, ',') ? std::strtoull(std::strchr(spec, ',') + 1, nullptr, 10) : 500;
    static std::chrono::steady_clock::time_point start;
    if (g_frames == from) {
        gs::flush_and_wait();
        start = std::chrono::steady_clock::now();
    } else if (g_frames == from + count) {
        gs::flush_and_wait();
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        std::fprintf(stderr, "[time] frames %llu-%llu: %.2f ms per frame\n", static_cast<unsigned long long>(from), static_cast<unsigned long long>(from + count), ms / static_cast<double>(count));
    }
}

void apply_patches(bool boot) {
    for (const Patch &p : g_options.patches) {
        if (boot ? p.place == 1 : p.place == 0) continue;
        if (!boot && p.bytes == 4 && g_frames % 600 == 0) {  // [Projeto N] diagnostico: o que o jogo deixou ali antes do patch
            const std::uint32_t before = ld32(p.address);
            if (before != static_cast<std::uint32_t>(p.value))
                std::fprintf(stderr, "[patch] quadro %llu: %08x tinha %08x -> %08x\n", static_cast<unsigned long long>(g_frames), p.address, before, static_cast<std::uint32_t>(p.value));
        }
        switch (p.bytes) {
        case 1: st8(p.address, static_cast<std::uint8_t>(p.value)); break;
        case 2: st16(p.address, static_cast<std::uint16_t>(p.value)); break;
        case 4: st32(p.address, static_cast<std::uint32_t>(p.value)); break;
        default: st64(p.address, p.value); break;
        }
    }
}

// [Projeto N] Busca de contadores regressivos na RAM (PN_BUSCA_TEMPO=1).
// A cada 300 quadros compara a RAM com a de 300 quadros antes e anota palavras de 32 ou 16 bits
// que cairam ~300 (contagem em quadros) ou floats que cairam ~5 ou ~6 (contagem em segundos).
// Mantem so os candidatos que continuam caindo; serve para medir o ritmo do relogio da luta.
static void pn_busca_tempo() {
    static const bool on = std::getenv("PN_BUSCA_TEMPO") != nullptr;
    if (!on || g_frames % 300 != 0) return;
    static std::vector<std::uint8_t> prev;
    static std::vector<std::uint32_t> cand;  // endereco | (tipo << 30): 0 = u32, 1 = u16, 2 = float
    static bool have_cand = false;
    std::vector<std::uint8_t> cur(g_ram, g_ram + kRamSize);
    if (!prev.empty()) {
        auto u32 = [](const std::vector<std::uint8_t> &m, std::uint32_t a) { std::uint32_t v; std::memcpy(&v, &m[a], 4); return v; };
        auto u16 = [](const std::vector<std::uint8_t> &m, std::uint32_t a) { std::uint16_t v; std::memcpy(&v, &m[a], 2); return static_cast<std::uint32_t>(v); };
        auto f32 = [](const std::vector<std::uint8_t> &m, std::uint32_t a) { float v; std::memcpy(&v, &m[a], 4); return v; };
        auto test = [&](std::uint32_t c) {
            const std::uint32_t a = c & 0x3FFFFFFFu, t = c >> 30;
            if (t == 2) {
                const float p = f32(prev, a), q = f32(cur, a), d = p - q;
                return q > 0.5f && q < 400.0f && ((d > 4.6f && d < 5.4f) || (d > 5.6f && d < 6.4f) || (d > 2.3f && d < 3.2f));
            }
            const std::uint32_t p = t == 0 ? u32(prev, a) : u16(prev, a), q = t == 0 ? u32(cur, a) : u16(cur, a);
            return q > 0 && q < 40000 && p > q && p - q >= 296 && p - q <= 304;
        };
        std::vector<std::uint32_t> next;
        if (!have_cand) {
            for (std::uint32_t a = 0; a < kRamSize; a += 4) {
                if (test(a)) next.push_back(a);
                if (test(a | (2u << 30))) next.push_back(a | (2u << 30));
            }
            for (std::uint32_t a = 0; a < kRamSize; a += 2)
                if (test(a | (1u << 30))) next.push_back(a | (1u << 30));
            have_cand = !next.empty();
        } else {
            // continua candidato se caiu ~300 de novo ou se ficou parado (o relogio para nas cenas de golpe especial)
            for (std::uint32_t c : cand) {
                const std::uint32_t a = c & 0x3FFFFFFFu, t = c >> 30;
                const bool same = t == 2 ? f32(prev, a) == f32(cur, a) : (t == 0 ? u32(prev, a) == u32(cur, a) : u16(prev, a) == u16(cur, a));
                if (test(c) || same) next.push_back(c);
            }
            if (next.empty()) have_cand = false;  // perdeu todos: recomeca na proxima comparacao
        }
        cand = next;
        std::fprintf(stderr, "[pn-tempo] quadro %llu: %zu candidatos\n", static_cast<unsigned long long>(g_frames), cand.size());
        for (std::size_t i = 0; i < cand.size() && i < 24; ++i) {
            const std::uint32_t a = cand[i] & 0x3FFFFFFFu, t = cand[i] >> 30;
            if (t == 2) std::fprintf(stderr, "[pn-tempo]   %08X f32 %.3f\n", a, static_cast<double>(f32(cur, a)));
            else std::fprintf(stderr, "[pn-tempo]   %08X %s %u\n", a, t == 0 ? "u32" : "u16", t == 0 ? u32(cur, a) : u16(cur, a));
        }
    }
    prev.swap(cur);
}

void vblank() {
    ++g_frames;
    pn_busca_tempo();
    time_frames();
    apply_presses();
    salvar::tick();
    apply_patches(false);
    pn_arco::on_vblank();  // [Projeto N]
    pn_clima::on_vblank();
    if (g_options.on_vblank) g_options.on_vblank();
    iop::sio2::flush_cards();
    if (g_options.trace_iop_modules && g_frames % 25 == 0) std::fprintf(stderr, "[frame] %llu prims %llu\n", static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(gs::primitives_drawn()));
    if (!g_options.frames_dir.empty() && g_options.frame_every && g_frames % g_options.frame_every == 0) dump_frame();
    hw::vblank_start();
    iop::vblank(true);
    schedule(hw::kEventVblankEnd + 100, now() + hblank_cycles() * 22u, [] { iop::vblank(false); });
    kernel::on_vblank_start();
    if (g_options.max_frames && g_frames >= g_options.max_frames) halt("frame limit reached");
    if (g_options.save_state_frame && g_frames == g_options.save_state_frame) g_state_request = true;
    schedule(hw::kEventVblank, now() + frame_cycles(), vblank);
}

void idle(Cpu &c) {
    std::uint64_t next = next_event_time();
    if (next == UINT64_MAX && iop::idle()) {
        halt("deadlock: every thread waits and no event is pending");
        return;
    }
    next = std::min(next, now() + kEeClock / 2000);
    g_base = std::max(now(), next);
    g_given = 0;
    c.budget = 0;
    run_due_events();
}

}

void save_context(const Cpu &c, ThreadContext &t) {
    std::memcpy(t.r, c.r, sizeof t.r);
    t.hi = c.hi;
    t.lo = c.lo;
    t.sa = c.sa;
    t.pc = c.pc & ~kUnwind;
    std::memcpy(t.f, c.f, sizeof t.f);
    t.facc = c.facc;
    t.fcr31 = c.fcr31;
}

void load_context(Cpu &c, const ThreadContext &t) {
    std::memcpy(c.r, t.r, sizeof t.r);
    c.hi = t.hi;
    c.lo = t.lo;
    c.sa = t.sa;
    c.pc = t.pc;
    std::memcpy(c.f, t.f, sizeof t.f);
    c.facc = t.facc;
    c.fcr31 = t.fcr31;
}

std::uint64_t now() { return g_base + static_cast<std::uint64_t>(g_given - g_cpu.budget); }

std::uint64_t hblank_cycles() { return frame_cycles() * 2u / (g_options.pal ? 625u : 525u); }

void set_budget(Cpu &c, std::int64_t cycles) {
    g_base = now();
    g_given = cycles;
    c.budget = static_cast<std::int32_t>(cycles);
}

void schedule(int event, std::uint64_t at, std::function<void()> action) {
    g_events.erase(std::remove_if(g_events.begin(), g_events.end(), [&](const Event &e) { return e.id == event; }), g_events.end());
    g_events.push_back({event, at, std::move(action)});
}

std::uint64_t scheduled_at(int event) {
    for (const Event &e : g_events)
        if (e.id == event) return e.at;
    return UINT64_MAX;
}

bool preempt(Cpu &c) {
    run_due_events();
    refill(c);
    return g_halted || g_state_request || g_state_operation.load(std::memory_order_relaxed) || kernel::must_unwind();
}

void halt(const std::string &reason) {
    if (!g_halted) std::fprintf(stderr, "[ee] halted: %s\n", reason.c_str());
    g_halted = true;
    g_halt_reason = reason;
}

bool halted() { return g_halted; }
const std::string &halt_reason() { return g_halt_reason; }

bool request_state_operation(bool loading, const char *path, void (*complete)(bool, bool)) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    if (g_state_operation.load(std::memory_order_acquire)) return false;
    g_state_path = path;
    g_state_complete = complete;
    g_state_operation.store(loading ? 2 : 1, std::memory_order_release);
    return true;
}

void set_video_options(std::uint32_t options) { g_video_options.store(options, std::memory_order_relaxed); }
std::uint32_t video_options() { return g_video_options.load(std::memory_order_relaxed); }

namespace {

constexpr char kStateMagic[8] = {'P', 'S', '2', 'S', 'T', 'A', 'T', 'E'};
// Version 7 adds the retained INTC latch and i.Link PHY register state.
constexpr std::uint32_t kStateVersion = 8;

std::function<void()> event_action(int id, std::uint64_t at) {
    if (id == hw::kEventVblank) return vblank;
    if (id == hw::kEventVblankEnd + 100) return [] { iop::vblank(false); };
    if (id >= hw::kEventCount) return kernel::alarm_action(id - hw::kEventCount);
    return hw::event_action(id, at);
}

std::atomic<std::uint32_t> g_vu_fence{0};

void sync_vu_thread() {
    if (!gs::queue::vu_active()) return;
    const std::uint32_t seen = g_vu_fence.load();
    gs::queue::vu().post(gs::queue::kVuFence, 0, 0, nullptr, 0);
    while (g_vu_fence.load() == seen) gs::queue::wait(g_vu_fence, seen);
}

void machine_state(state::Stream &s) {
    char magic[8];
    std::memcpy(magic, kStateMagic, sizeof magic);
    s.bytes(magic, sizeof magic);
    std::uint32_t version = kStateVersion;
    s.pod(version);
    if (std::memcmp(magic, kStateMagic, sizeof magic) != 0) throw std::runtime_error("not a state file");
    if (version != kStateVersion && !(s.loading() && version >= 2 && version < kStateVersion)) throw std::runtime_error("state file from another version");
    s.set_version(version);
    s.tag("ee");
    s.pod(g_cpu);
    s.bytes(g_ram, kRamSize);
    s.bytes(g_spr, kScratchpadSize);
    s.pod(g_base);
    s.pod(g_given);
    s.pod(g_frames);
    s.pod(g_iop_synced);
    s.pod(g_options.pal);
    s.vec(g_events, [&s](Event &e) {
        s.pod(e.id);
        s.pod(e.at);
        if (s.loading()) e.action = event_action(e.id, e.at);
    });
    kernel::state(s);
    hw::state(s);
    dmac::state(s);
    sync_vu_thread();
    vif::state(s);
    vu::state(s);
    ipu::state(s);
    gs::state(s);
    gif::state(s);
    iop::state(s);
    sif::state(s);
    if (s.version() >= 8) {
        std::string program = active_program();
        s.str(program);
        if (s.loading() && !select_program(program)) throw std::runtime_error("state saved in " + program + ", which this build did not translate");
    } else if (s.loading()) {
        select_program("");
    }
    s.tag("end");
}

}

bool save_state(const std::string &path) {
    try {
        state::Writer w;
        static std::size_t last = 0;
        w.out.reserve(last + (last >> 4));  // crescer aos poucos copiava tudo varias vezes
        machine_state(w);
        last = w.out.size();
        if (pn_estado::is_save(path)) {  // [Projeto N] salvar em qualquer ponto
            if (!pn_estado::write(path, w.out, iop::sio2::card_print())) throw std::runtime_error("cannot write " + path);
            std::fprintf(stderr, "[state] saved frame %llu to %s\n", static_cast<unsigned long long>(g_frames), path.c_str());
            return true;
        }
        if (path == "capturas/estado.bin") {  // F9: o jogo segue enquanto o disco grava
            const std::uint64_t frame = g_frames;
            pn_fundo::run([data = std::move(w.out), path, frame] {
                std::ofstream out(path, std::ios::binary);
                out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
                std::fprintf(stderr, out ? "[state] saved frame %llu to %s (%zu KB)\n" : "[state] cannot save: %llu %s %zu\n", static_cast<unsigned long long>(frame), path.c_str(), data.size() >> 10);
                std::fflush(stderr);
            });
            return true;
        }
        std::ofstream out(path, std::ios::binary);
        out.write(reinterpret_cast<const char *>(w.out.data()), static_cast<std::streamsize>(w.out.size()));
        if (!out) throw std::runtime_error("cannot write " + path);
        std::fprintf(stderr, "[state] saved frame %llu to %s (%zu KB)\n", static_cast<unsigned long long>(g_frames), path.c_str(), w.out.size() >> 10);
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot save: %s\n", e.what());
        return false;
    }
}

bool load_state(const std::uint8_t *data, std::size_t size) {
    try {
        state::Reader r(data, size);
        machine_state(r);
        g_resumed = true;
        std::fprintf(stderr, "[state] loaded frame %llu\n", static_cast<unsigned long long>(g_frames));
        return true;
    } catch (const std::exception &e) {
        std::fprintf(stderr, "[state] cannot load: %s\n", e.what());
        return false;
    }
}

bool g_state_intact = false;  // [Projeto N] a leitura falhou antes de mexer no jogo

void reload_memory_card() { iop::sio2::reload_card(); }

bool load_state(const std::string &path) {
    pn_fundo::wait();
    g_state_intact = false;
    if (pn_estado::is_save(path)) {  // [Projeto N]
        std::vector<std::uint8_t> raw;
        std::uint64_t card = 0;
        std::string why;
        if (!pn_estado::read(path, raw, card, why)) {
            std::fprintf(stderr, "[state] %s: %s\n", path.c_str(), why.c_str());
            g_state_intact = true;
            return false;
        }
        // guarda o ponto atual, para o "desfazer" do menu
        const std::size_t slash = path.find_last_of("/\\");
        const std::string undo = (slash == std::string::npos ? std::string() : path.substr(0, slash + 1)) + "desfazer.sav";
        if (undo != path && g_frames > 0 && path.find("capitulo_") == std::string::npos && path.find("comparar.sav") == std::string::npos) save_state(undo);  // capitulo extra e comparacao nao gastam o "desfazer"
        const bool pal = g_options.pal;
        if (!load_state(raw.data(), raw.size())) return false;
        g_options.pal = pal;  // o ritmo e o do menu, nao o de quando salvou
        if (card != iop::sio2::card_print()) iop::sio2::card_swapped();
        return true;
    }
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "[state] cannot open %s\n", path.c_str());
        return false;
    }
    const std::vector<std::uint8_t> data{std::istreambuf_iterator<char>(in), {}};
    return load_state(data.data(), data.size());
}

std::uint64_t frame_count() { return g_frames; }

bool load_elf_data(const std::vector<std::uint8_t> &data, std::uint32_t &entry) {
    if (data.size() < 52 || std::memcmp(data.data(), "\x7f" "ELF", 4) != 0) return false;
    const auto u32 = [&](std::size_t o) { std::uint32_t v; std::memcpy(&v, data.data() + o, 4); return v; };
    const auto u16 = [&](std::size_t o) { std::uint16_t v; std::memcpy(&v, data.data() + o, 2); return v; };
    entry = u32(24);
    const std::uint32_t phoff = u32(28);
    for (std::uint32_t i = 0; i < u16(44); ++i) {
        const std::size_t ph = phoff + i * u16(42);
        if (u32(ph) != 1) continue;
        const std::uint32_t offset = u32(ph + 4), filesz = u32(ph + 16), memsz = u32(ph + 20);
        if (offset + filesz > data.size() || filesz > memsz) return false;
        if (const std::uint32_t at = u32(ph + 8); (at >> 14) == (kScratchpadBase >> 14)) {
            const std::uint32_t start = at & (kScratchpadSize - 1);
            if (start + memsz > kScratchpadSize) return false;
            std::memcpy(g_spr + start, data.data() + offset, filesz);
            std::memset(g_spr + start + filesz, 0, memsz - filesz);
            continue;
        }
        const std::uint32_t vaddr = physical(u32(ph + 8));
        if (vaddr + memsz > kRamSize) {
            if (!filesz) continue;
            return false;
        }
        std::memcpy(g_ram + vaddr, data.data() + offset, filesz);
        watch_span(vaddr, filesz, "boot:load_exec");
        std::memset(g_ram + vaddr + filesz, 0, memsz - filesz);
    }
    return true;
}

bool load_elf(const std::string &path, std::uint32_t &entry) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return false;
    return load_elf_data(std::vector<std::uint8_t>{std::istreambuf_iterator<char>(file), {}}, entry);
}

std::uint32_t write_args(const std::vector<std::string> &args) {
    std::uint32_t argv = 0x00000800u, payload = argv + 4u * static_cast<std::uint32_t>(args.size() + 1);
    for (std::size_t i = 0; i < args.size(); ++i) {
        store<std::uint32_t>(g_ram + argv + 4 * i, payload);
        std::memcpy(g_ram + payload, args[i].c_str(), args[i].size() + 1);
        payload += static_cast<std::uint32_t>(args[i].size() + 1);
    }
    store<std::uint32_t>(g_ram + argv + 4 * args.size(), 0);
    return argv;
}

bool load_exec(Cpu &c, const std::string &path, const std::vector<std::string> &args) {
    if (kernel::in_handler()) {
        std::fprintf(stderr, "[ee] LoadExecPS2 from an interrupt handler is not supported\n");
        return false;
    }
    std::string name = path.substr(path.find_last_of(":\\/") == std::string::npos ? 0 : path.find_last_of(":\\/") + 1);
    name = name.substr(0, name.find(';'));
    for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
    const auto file = disc::find(path);
    if (!file || file->directory) {
        std::fprintf(stderr, "[ee] LoadExecPS2: %s is not on the disc\n", path.c_str());
        return false;
    }
    if (!select_program(name)) {
        std::fprintf(stderr, "[ee] LoadExecPS2: this build has no translation of %s; port.sh translates every executable on the disc\n", name.c_str());
        return false;
    }
    std::vector<std::uint8_t> data(static_cast<std::size_t>(file->size + disc::kSector - 1) / disc::kSector * disc::kSector);
    if (!disc::read(file->sector, static_cast<std::uint32_t>(data.size() / disc::kSector), data.data())) {
        std::fprintf(stderr, "[ee] LoadExecPS2: cannot read %s\n", path.c_str());
        return false;
    }
    data.resize(file->size);
    kernel::reset();
    std::uint32_t entry = 0;
    if (!load_elf_data(data, entry)) {
        std::fprintf(stderr, "[ee] LoadExecPS2: %s is not an executable\n", path.c_str());
        return false;
    }
    std::vector<std::string> guest_args{path};
    guest_args.insert(guest_args.end(), args.begin(), args.end());
    const std::int64_t budget = c.budget;
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), write_args(guest_args));
    c.budget = budget;
    if (active_program().empty()) apply_patches(true);
    std::fprintf(stderr, "[ee] LoadExecPS2: running %s from 0x%08X\n", name.c_str(), entry);
    c.pc |= kUnwind;
    return true;
}

void sync_iop() {
    const std::uint64_t t = now();
    if (t > g_iop_synced) {
        iop::run(t - g_iop_synced);
        g_iop_synced = t;
    }
    sif::pump();
}

void request_iop_sync() {
    if (g_cpu.budget > 64) set_budget(g_cpu, 64);
}

void boot(std::uint32_t entry, const std::vector<std::string> &args) {
    init_watch();
    hw::reset();
    kernel::reset();
    if (!g_options.disc_path.empty() && !disc::open(g_options.disc_path))
        std::fprintf(stderr, "[ee] cannot open disc image %s\n", g_options.disc_path.c_str());
    {  // [Projeto N] capitulo extra: arco.pn ao lado do jogo (feito a partir do disco de PSP do jogador)
        const char *arco = std::getenv("PN_ARCO");
        if (pn_arco::load(arco ? arco : "arco.pn")) g_options.interpret = true;  // o construtor dos personagens novos nao esta no codigo traduzido
    }
    iop::set_trace(g_options.trace_iop_modules, g_options.trace_iop_hle);
    iop::reset();
    std::vector<std::string> guest_args = args;
    if (!guest_args.empty() && guest_args[0].find(':') == std::string::npos) {
        std::string name = guest_args[0].substr(guest_args[0].find_last_of("/\\") + 1);
        for (char &ch : name) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));
        guest_args[0] = "cdrom0:\\" + name + ";1";
    }
    kernel::start_main_thread(entry, 0, static_cast<std::uint32_t>(guest_args.size()), write_args(guest_args));
    apply_patches(true);
    schedule(hw::kEventVblank, frame_cycles(), vblank);
}

int run() {
    Cpu &c = g_cpu;
    if (!g_resumed) set_budget(c, kMaxSlice);
    while (!g_halted) {
        if (const int operation = g_state_operation.load(std::memory_order_acquire)) {
            // Request fields stay immutable until completion; never serialize
            // from the browser thread while the emulated CPUs are running.
            const bool loading = operation == 2;
            const bool success = loading ? load_state(g_state_path) : save_state(g_state_path);
            const auto complete = g_state_complete;
            g_state_operation.store(0, std::memory_order_release);
            if (complete) complete(loading, success);
            // A malformed state may have partially replaced machine memory.
            if (loading && !success && !g_state_intact) halt("Quick load failed. Reload the player to continue safely.");
            if (g_halted) break;
        }
        if (g_state_request) {
            g_state_request = false;
            save_state(g_options.save_state_path);
        }
        c.pc &= ~kUnwind;
        run_due_events();
        kernel::service(c);
        if (g_halted) break;
        if (c.pc == kIdle) {
            idle(c);
            continue;
        }
        if (c.budget <= 0) refill(c);
        dispatch(c, 0, 0);
    }
    kernel::dump();
    iop::dump();
    sif::dump();
    if (const char *peek = std::getenv("PS2_PEEK")) {
        std::uint32_t at = 0, len = 0;
        if (std::sscanf(peek, "%x,%x", &at, &len) == 2)
            for (std::uint32_t i = 0; i < len; i += 16) {
                std::fprintf(stderr, "[peek] %08X:", at + i);
                for (std::uint32_t j = 0; j < 16 && i + j < len; j += 4) std::fprintf(stderr, " %08X", ld32(at + i + j));
                std::fprintf(stderr, "\n");
            }
    }
    if (const char *path = std::getenv("PS2_DUMP")) {
        if (std::FILE *f = std::fopen(path, "wb")) {
            std::fwrite(g_ram, 1, kRamSize, f);
            std::fwrite(iop::ram_ptr(0), 1, iop::kRamSize, f);
            std::fwrite(iop::spu2::ram(), 2, 1u << 20, f);
            std::fclose(f);
        }
    }
    gs::stats();
    ipu::stats();
    if (const char *path = std::getenv("PS2_DUMP_AUDIO")) iop::spu2::dump_audio(path);
    if (std::getenv("PS2_TRACE_SPU2")) iop::spu2::dump_voices();
    dmac::stats();
    gif::stats();
    vif::stats();
    std::fprintf(stderr, "[ee] stopped after %llu frames, %llu cycles: %s\n",
                 static_cast<unsigned long long>(g_frames), static_cast<unsigned long long>(now()), g_halt_reason.c_str());
    return 0;
}

bool display_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::display(rgba, width, height); }
bool attach_window(const WindowTarget &t) { return gs::attach_window(static_cast<int>(t.kind), t.display, t.window, t.surface, t.selector, t.width, t.height); }
void resize_window(std::uint32_t width, std::uint32_t height) { gs::resize_window(width, height); }
bool present_frame() { return gs::present(); }
void init_graphics() { gs::init(); }
void start_render_thread() { gs::start_thread(); }
void start_vu_thread() { gs::queue::vu().start(32u << 20); }

std::atomic<double> g_vu_idle_ms{0.0};

void flush_vu_thread() { sync_vu_thread(); }
double vu_thread_idle_ms() { return g_vu_idle_ms.load(); }
double thread_waited_ms(int role) { return gs::queue::waited_ms(static_cast<gs::queue::Role>(role)); }
std::uint64_t vu1_interpreted_calls() { return vu::interpreted_calls(); }

void run_vu_thread() {
    gs::queue::role() = gs::queue::Role::Vu;
    gs::queue::Ring &in = gs::queue::vu();
    for (;;) {
        gs::queue::Header h;
        const std::uint8_t *payload = nullptr;
        while (in.peek(h, payload)) {
            switch (h.type) {
            case gs::queue::kVif1: vif::transfer(1, payload, h.arg0); break;
            case gs::queue::kVif1Write: vif::write(1, h.arg0, h.arg1); break;
            case gs::queue::kGif: gif::transfer(static_cast<int>(h.arg0), payload, h.arg1); break;
            case gs::queue::kPath3Idle: gif::vif1_idle(); break;
            case gs::queue::kGifReset:
                gif::drop_held();
                gs::queue::render().post(gs::queue::kGifReset, h.arg0, h.arg1, payload, h.bytes);
                break;
            case gs::queue::kVuReset:
                vif::reset_vu_side();
                vu::reset();
                break;
            case gs::queue::kVuFence:
                g_vu_fence.fetch_add(1);
                gs::queue::notify(g_vu_fence);
                break;
            default: gs::queue::render().post(static_cast<gs::queue::Type>(h.type), h.arg0, h.arg1, payload, h.bytes); break;
            }
            in.pop(h);
        }
        const auto start = std::chrono::steady_clock::now();
        in.wait_for_work(50);
        g_vu_idle_ms.store(g_vu_idle_ms.load() + std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
}
void post_present() { gs::post_present(); }

Rendered render_pending(bool surface, const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> &copy,
                        const std::function<void()> &before_present, double budget_ms) {
    static std::vector<std::uint32_t> frame;
    return gs::render_pending([&](const gs::DisplayRegs &regs) {
        if (before_present) before_present();
        if (surface) {
            gs::present(regs);
            if (!copy) return;
        }
        std::uint32_t width = 0, height = 0;
        if (copy && gs::copy_frame(regs, frame, width, height)) copy(frame.data(), width, height);
    }, budget_ms);
}

void wait_render_work(int timeout_ms) { gs::queue::render().wait_for_work(timeout_ms); }
void wake_render_thread() { gs::queue::render().wake(); }
bool copy_frame(std::vector<std::uint32_t> &rgba, std::uint32_t &width, std::uint32_t &height) { return gs::copy_frame(rgba, width, height); }

bool parse_press(const std::string &spec, Press &press) {
    static const char *const kNames[16] = {"select", "l3", "r3", "start", "up", "right", "down", "left",
                                           "l2", "r2", "l1", "r1", "triangle", "circle", "cross", "square"};
    const auto colon = spec.find(':');
    if (colon == std::string::npos) return false;
    press.frame = std::strtoull(spec.c_str(), nullptr, 10);
    std::string rest = spec.substr(colon + 1);
    press.frames = 6;
    const auto second = rest.find(':');
    if (second != std::string::npos) {
        press.frames = static_cast<std::uint32_t>(std::strtoul(rest.c_str() + second + 1, nullptr, 10));
        rest = rest.substr(0, second);
    }
    press.buttons = 0;
    press.stick = 0;
    static const char *const kStick[4] = {"lup", "ldown", "lleft", "lright"};
    std::size_t start = 0;
    while (start <= rest.size()) {
        const auto plus = rest.find('+', start);
        const std::string name = rest.substr(start, plus == std::string::npos ? std::string::npos : plus - start);
        int bit = -1;
        for (int i = 0; i < 16; ++i)
            if (name == kNames[i]) bit = i;
        int axis = -1;
        for (int i = 0; i < 4; ++i)
            if (name == kStick[i]) axis = i;
        if (bit < 0 && axis < 0) return false;
        if (bit >= 0) press.buttons |= static_cast<std::uint16_t>(1u << bit);
        else press.stick |= static_cast<std::uint8_t>(1u << axis);
        if (plus == std::string::npos) break;
        start = plus + 1;
    }
    return true;
}

bool load_patches(const std::string &path) {
    // Formato do motor: "<lugar> <endereco hex> <bytes> <valor hex>" (lugar 0 = so no boot, 1 = a cada vblank).
    // [Projeto N] Tambem le linhas de .pnach do PCSX2 (patch=<0|1|2>,EE,<endereco>,<byte|short|word|double|extended>,<valor>),
    // ignora comentarios/cabecalhos, e "gsaspectratio=16:9" liga a imagem em 16:9.
    std::FILE *f = std::fopen(path.c_str(), "r");
    if (!f) return false;
    char line[512];
    std::size_t loaded = 0;
    while (std::fgets(line, sizeof line, f)) {
        char *p = line;
        while (*p == ' ' || *p == '\t') ++p;
        if (std::strncmp(p, "gsaspectratio=16:9", 18) == 0) {
            g_options.widescreen = true;
            continue;
        }
        if (std::strncmp(p, "patch=", 6) == 0) {
            unsigned when = 0;
            char cpu[8] = {}, type[16] = {};
            unsigned long address = 0;
            unsigned long long value = 0;
            if (std::sscanf(p + 6, "%u,%7[^,],%lx,%15[^,],%llx", &when, cpu, &address, type, &value) != 5 || std::strcmp(cpu, "EE") != 0) {
                std::fprintf(stderr, "[patch] linha ignorada: %s", p);
                continue;
            }
            std::uint8_t bytes = 0;
            if (std::strcmp(type, "byte") == 0) bytes = 1;
            else if (std::strcmp(type, "short") == 0) bytes = 2;
            else if (std::strcmp(type, "word") == 0) bytes = 4;
            else if (std::strcmp(type, "double") == 0) bytes = 8;
            else if (std::strcmp(type, "extended") == 0) {
                const unsigned code = static_cast<unsigned>(address >> 28);
                bytes = code == 0 ? 1 : code == 1 ? 2 : code == 2 ? 4 : 0;
                address &= 0x01FFFFFFu;
            }
            if (!bytes) {
                std::fprintf(stderr, "[patch] tipo nao suportado: %s", p);
                continue;
            }
            address &= 0x01FFFFFFu;
            // PCSX2: 0 = uma vez ao carregar, 1 = continuamente (a cada vsync), 2 = os dois
            if (when == 0 || when == 2) g_options.patches.push_back({0, bytes, static_cast<std::uint32_t>(address), value}), ++loaded;
            if (when == 1 || when == 2) g_options.patches.push_back({1, bytes, static_cast<std::uint32_t>(address), value}), ++loaded;
            continue;
        }
        unsigned place = 0, bytes = 0;
        unsigned long address = 0;
        unsigned long long value = 0;
        if (std::sscanf(p, "%u %lx %u %llx", &place, &address, &bytes, &value) == 4) {
            g_options.patches.push_back({static_cast<std::uint8_t>(place), static_cast<std::uint8_t>(bytes), static_cast<std::uint32_t>(address), value});
            ++loaded;
        }
    }
    std::fclose(f);
    std::fprintf(stderr, "[patch] %s: %zu escrita(s)%s\n", path.c_str(), loaded, g_options.widescreen ? ", imagem 16:9" : "");
    return true;
}

bool parse_axis(const std::string &spec, AxisPress &press) {
    static const char *const kNames[4] = {"rx", "ry", "lx", "ly"};
    std::size_t at = 0;
    const auto field = [&](std::string &out) {
        const auto colon = spec.find(':', at);
        if (colon == std::string::npos) return false;
        out = spec.substr(at, colon - at);
        at = colon + 1;
        return true;
    };
    std::string frame, axis, value;
    if (!field(frame) || !field(axis)) return false;
    const auto tail = spec.find(':', at);
    value = spec.substr(at, tail == std::string::npos ? std::string::npos : tail - at);
    press.frame = std::strtoull(frame.c_str(), nullptr, 10);
    press.axis = -1;
    for (int i = 0; i < 4; ++i)
        if (axis == kNames[i]) press.axis = i;
    if (press.axis < 0) return false;
    press.value = static_cast<std::uint8_t>(std::strtoul(value.c_str(), nullptr, 0));
    press.frames = 6;
    if (tail != std::string::npos) press.frames = static_cast<std::uint32_t>(std::strtoul(spec.c_str() + tail + 1, nullptr, 10));
    return press.frame || press.frames;
}

double gpu_busy_ms() { return gs::gpu_busy_ms(); }

#ifdef __EMSCRIPTEN__
EM_ASYNC_JS(void, ps2_browser_yield, (), {
    if (!Module.yieldPort) {
        const channel = new MessageChannel();
        Module.yieldWaiters = [];
        channel.port1.onmessage = () => Module.yieldWaiters.shift()();
        Module.yieldPort = channel.port2;
    }
    await new Promise((resolve) => { Module.yieldWaiters.push(resolve); Module.yieldPort.postMessage(0); });
});
void browser_yield() { ps2_browser_yield(); }
#else
void browser_yield() {}
#endif

std::uint64_t frames_run() { return g_frames; }
std::uint64_t primitives_drawn() { return gs::primitives_drawn(); }
void set_pad_buttons(std::uint16_t pressed, int pad) { iop::sio2::set_buttons(pad, pressed); }
void set_pad_axis(int axis, std::uint8_t value, int pad) { iop::sio2::set_axis(pad, axis, value); }
void set_pad_pressure(int button, std::uint8_t value, int pad) { iop::sio2::set_pressure(pad, button, value); }
void set_pad_connected(int pad, bool connected) { iop::sio2::set_connected(pad, connected); }
std::uint16_t pad_rumble(int pad) { return iop::sio2::rumble(pad); }
void set_audio_sink(std::function<void(const std::int16_t *, std::size_t)> sink) { iop::spu2::set_sink(std::move(sink)); }

}
