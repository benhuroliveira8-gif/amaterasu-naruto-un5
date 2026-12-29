#include "ps2/pn_fundo.hpp"
#include "window.hpp"
#include "pn_controle.hpp"
#include "pn_menu.hpp"
#include "pn_trovao.hpp"
#include "pn_capitulo.hpp"
#include "pn_heroes.hpp"
#include "pn_dialogo.hpp"
#include "pn_ritmo.hpp"
#include "ps2/pn_clima.hpp"
#include "../runtime/src/gs/gpu/pn_visual.hpp"
#include "pn_desempenho.hpp"

namespace pn_hd { void toggle_live(); bool live(); }  // [Projeto N] texturas HD (runtime/src/gs/pn_texhash.cpp)
namespace ps2::gs { void pn_mark(); }  // [Projeto N] F9: marca no log (runtime/src/gs/gs.cpp)

#include "ps2/system.hpp"

#include <SDL.h>
#include <SDL_syswm.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <psapi.h>
#else
#include <sys/resource.h>
#include <unistd.h>
#endif
#ifdef __APPLE__
#include <SDL_metal.h>
#include <mach/mach.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

namespace {

enum Button : std::uint16_t {
    kSelect = 1u << 0, kL3 = 1u << 1, kR3 = 1u << 2, kStart = 1u << 3,
    kUp = 1u << 4, kRight = 1u << 5, kDown = 1u << 6, kLeft = 1u << 7,
    kL2 = 1u << 8, kR2 = 1u << 9, kL1 = 1u << 10, kR1 = 1u << 11,
    kTriangle = 1u << 12, kCircle = 1u << 13, kCross = 1u << 14, kSquare = 1u << 15,
};

struct KeyBinding {
    SDL_Scancode key;
    std::uint16_t button;
};

constexpr KeyBinding kKeys[] = {
    {SDL_SCANCODE_UP, kUp},         {SDL_SCANCODE_DOWN, kDown},     {SDL_SCANCODE_LEFT, kLeft},
    {SDL_SCANCODE_RIGHT, kRight},   {SDL_SCANCODE_Z, kCross},       {SDL_SCANCODE_X, kCircle},
    {SDL_SCANCODE_A, kSquare},      {SDL_SCANCODE_S, kTriangle},    {SDL_SCANCODE_Q, kL1},
    {SDL_SCANCODE_W, kR1},          {SDL_SCANCODE_1, kL2},          {SDL_SCANCODE_2, kR2},
    {SDL_SCANCODE_RETURN, kStart},  {SDL_SCANCODE_BACKSPACE, kSelect},
};

struct PadBinding {
    SDL_GameControllerButton button;
    std::uint16_t mask;
};

constexpr PadBinding kPadButtons[] = {
    {SDL_CONTROLLER_BUTTON_A, kCross},          {SDL_CONTROLLER_BUTTON_B, kCircle},
    {SDL_CONTROLLER_BUTTON_X, kSquare},         {SDL_CONTROLLER_BUTTON_Y, kTriangle},
    {SDL_CONTROLLER_BUTTON_LEFTSHOULDER, kL1},  {SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, kR1},
    {SDL_CONTROLLER_BUTTON_LEFTSTICK, kL3},     {SDL_CONTROLLER_BUTTON_RIGHTSTICK, kR3},
    {SDL_CONTROLLER_BUTTON_BACK, kSelect},      {SDL_CONTROLLER_BUTTON_START, kStart},
    {SDL_CONTROLLER_BUTTON_DPAD_UP, kUp},       {SDL_CONTROLLER_BUTTON_DPAD_DOWN, kDown},
    {SDL_CONTROLLER_BUTTON_DPAD_LEFT, kLeft},   {SDL_CONTROLLER_BUTTON_DPAD_RIGHT, kRight},
};

SDL_Window *g_window = nullptr;
SDL_Renderer *g_renderer = nullptr;
SDL_Texture *g_texture = nullptr;
SDL_AudioDeviceID g_audio = 0;
// the keyboard drives the first controller port along with the first game controller, a second one is player 2
SDL_GameController *g_pads[2] = {};
void pn_hd_toggle() { ::pn_hd::toggle_live(); }
bool g_pn_stats = std::getenv("PN_INFO") != nullptr;  // [Projeto N] F3 mostra/esconde os detalhes no titulo
std::uint32_t g_tex_w = 0, g_tex_h = 0;
std::vector<std::uint32_t> g_pixels;
bool g_gpu_present = false;

bool create_renderer() {
    g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_ACCELERATED);
    if (!g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    return true;
}

bool attach_gpu() {
    if (std::getenv("PS2_SDL_RENDERER")) return false;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (!SDL_GetWindowWMInfo(g_window, &info)) return false;
    ps2::WindowTarget target;
    int w = 0, h = 0;
    SDL_GetWindowSizeInPixels(g_window, &w, &h);
    target.width = static_cast<std::uint32_t>(w);
    target.height = static_cast<std::uint32_t>(h);
#ifdef __APPLE__
    if (info.subsystem == SDL_SYSWM_COCOA) {
        SDL_MetalView view = SDL_Metal_CreateView(g_window);
        if (!view) return false;
        target.kind = ps2::WindowTarget::Metal;
        target.surface = SDL_Metal_GetLayer(view);
        SDL_Metal_GetDrawableSize(g_window, &w, &h);
        target.width = static_cast<std::uint32_t>(w);
        target.height = static_cast<std::uint32_t>(h);
        return target.surface && ps2::attach_window(target);
    }
#endif
    switch (info.subsystem) {
#if defined(_WIN32)
    case SDL_SYSWM_WINDOWS:
        target.kind = ps2::WindowTarget::Windows;
        target.display = info.info.win.hinstance;
        target.window = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(info.info.win.window));
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_X11)
    case SDL_SYSWM_X11:
        target.kind = ps2::WindowTarget::X11;
        target.display = info.info.x11.display;
        target.window = static_cast<std::uint64_t>(info.info.x11.window);
        break;
#endif
#if defined(SDL_VIDEO_DRIVER_WAYLAND)
    case SDL_SYSWM_WAYLAND:
        target.kind = ps2::WindowTarget::Wayland;
        target.display = info.info.wl.display;
        target.surface = info.info.wl.surface;
        break;
#endif
    default: return false;
    }
    return ps2::attach_window(target);
}

std::uint8_t axis(SDL_GameController *pad, SDL_GameControllerAxis a) { return pn_menu::pad_axis(pad, a); }  // [Projeto N] com zona morta

void rumble(int port) {
    static double last_strong[2] = {};
    static bool last_weak[2] = {};
    static Uint32 sent[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (!pad) return;
    const std::uint16_t motors = pn_menu::vibration() && !pn_menu::is_open() ? ps2::pad_rumble(port) : 0;  // [Projeto N]
    const double strong = (motors >> 8) < 16 ? 0.0 : std::sqrt((motors >> 8) / 255.0);
    const bool weak = motors & 1u;
    const Uint32 now = SDL_GetTicks();
    if (std::fabs(strong - last_strong[port]) <= 0.08 && weak == last_weak[port] && (!(strong > 0.0 || weak) || now - sent[port] < 100)) return;
    last_strong[port] = strong;
    last_weak[port] = weak;
    sent[port] = now;
    SDL_GameControllerRumble(pad, static_cast<Uint16>(strong * 65535.0), weak ? 0xFFFF : 0, strong > 0.0 || weak ? 200 : 0);
}

// a new controller takes the first free port, the second one plugs in player 2
void open_pad(int device) {
    const SDL_JoystickID id = SDL_JoystickGetDeviceInstanceID(device);
    for (SDL_GameController *pad : g_pads)
        if (pad && SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad)) == id) return;
    for (int port = 0; port < 2; ++port)
        if (!g_pads[port]) {
            g_pads[port] = SDL_GameControllerOpen(device);
            return;
        }
}

std::uint16_t g_latched[2] = {0, 0};  // [Projeto N] toques curtos pendentes

void poll_port(int port) {
    static bool plugged[2] = {};
    SDL_GameController *pad = g_pads[port];
    if (port > 0 && plugged[port] != (pad != nullptr)) {
        plugged[port] = pad != nullptr;
        ps2::set_pad_connected(port, plugged[port]);
    }
    std::uint16_t pressed = 0;
    std::uint8_t l2 = 0xFF, r2 = 0xFF;
    std::uint8_t lx = 0x80, ly = 0x80, rx = 0x80, ry = 0x80;
    if (port == 0 && pn_heroes::active()) {  // [Projeto N] o Heroes 3 esta aberto: os botoes sao dele
        std::uint16_t b = 0;
        if (!pn_menu::is_open()) {
            const Uint8 *keys = SDL_GetKeyboardState(nullptr);
            b = static_cast<std::uint16_t>(g_latched[0] | pn_menu::keyboard_buttons(keys));
            pn_menu::keyboard_sticks(keys, lx, ly, rx, ry);
            if (pad) {
                b |= pn_menu::pad_buttons(pad, l2, r2);
                if (lx == 0x80) lx = axis(pad, SDL_CONTROLLER_AXIS_LEFTX);
                if (ly == 0x80) ly = axis(pad, SDL_CONTROLLER_AXIS_LEFTY);
            }
        }
        pn_heroes::input(b, lx, ly);
        l2 = r2 = 0xFF; lx = ly = rx = ry = 0x80;
    }
    const bool menu = pn_heroes::active() || pn_menu::is_open() || pn_capitulo::scene() || pn_capitulo::navigating();  // [Projeto N] com o menu aberto (ou numa cena) o jogo nao recebe nada
    if (!menu) pressed |= g_latched[port];
    g_latched[port] = 0;
    if (port == 0 && !menu) {
        const Uint8 *keys = SDL_GetKeyboardState(nullptr);
        pressed |= pn_menu::keyboard_buttons(keys);  // [Projeto N] teclas do config.ini
        pn_menu::keyboard_sticks(keys, lx, ly, rx, ry);
    }
    if (pad && !menu) {
        pressed |= pn_menu::pad_buttons(pad, l2, r2);  // [Projeto N] botoes do config.ini
        if (lx == 0x80) lx = axis(pad, SDL_CONTROLLER_AXIS_LEFTX);
        if (ly == 0x80) ly = axis(pad, SDL_CONTROLLER_AXIS_LEFTY);
        if (rx == 0x80) rx = axis(pad, SDL_CONTROLLER_AXIS_RIGHTX);
        if (ry == 0x80) ry = axis(pad, SDL_CONTROLLER_AXIS_RIGHTY);
    }
    rumble(port);
    static std::uint64_t last[2] = {~0ull, ~0ull};
    const std::uint64_t state = pressed | (static_cast<std::uint64_t>(rx) << 16) | (static_cast<std::uint64_t>(ry) << 24) | (static_cast<std::uint64_t>(lx) << 32) |
                                (static_cast<std::uint64_t>(ly) << 40) | (static_cast<std::uint64_t>(l2) << 48) | (static_cast<std::uint64_t>(r2) << 56);
    if (state == last[port]) return;
    last[port] = state;
    ps2::set_pad_pressure(8, l2, port);
    ps2::set_pad_pressure(9, r2, port);
    ps2::set_pad_buttons(pressed, port);
    ps2::set_pad_axis(0, rx, port);
    ps2::set_pad_axis(1, ry, port);
    ps2::set_pad_axis(2, lx, port);
    ps2::set_pad_axis(3, ly, port);
}

bool g_quit = false;  // [Projeto N] janela fechada

// [Projeto N] fim do programa: abre de novo se o jogador pediu para reiniciar
pn_ritmo::Clock &game_clock();
[[noreturn]] void leave(int code) {
    game_clock().report();
    pn_heroes::shutdown();
    if (pn_menu::restart_wanted() && pn_menu::on_restart) pn_menu::on_restart();
    std::fflush(nullptr);
    pn_fundo::wait();  // um F9 ainda gravando
    std::_Exit(code);
}

void poll() {
    pn_menu::run_deferred();  // [Projeto N]
    pn_dialogo::poll();
    pn_ritmo::set_window(g_window);
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        if (e.type == SDL_QUIT) {
            pn_menu::save();
            ps2::halt("window closed");
            g_quit = true;
            pn_heroes::shutdown();
            pn_menu::release_pause();  // [Projeto N] com o menu aberto o jogo ficava parado e nunca terminava
        }
        if (pn_menu::process_event(e)) continue;  // [Projeto N] menu de configuracoes (F1/Esc/PS), F4, F11
        if (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_F3 && !e.key.repeat) g_pn_stats = !g_pn_stats;
        // [Projeto N] toque curto: guarda o botao ate o proximo quadro (o jogo le o controle uma vez por quadro)
        if (e.type == SDL_KEYDOWN && !e.key.repeat) g_latched[0] |= pn_menu::key_bits(e.key.keysym.scancode);
        if (e.type == SDL_CONTROLLERBUTTONDOWN)
            for (int p = 0; p < 2; ++p)
                if (g_pads[p] && e.cbutton.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(g_pads[p]))) g_latched[p] |= pn_menu::pad_bits(e.cbutton.button);
        if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED && g_gpu_present) {
            int w = 0, h = 0;
#ifdef __APPLE__
            SDL_Metal_GetDrawableSize(g_window, &w, &h);
#else
            SDL_GetWindowSizeInPixels(g_window, &w, &h);
#endif
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_WINDOWEVENT && g_gpu_present && (e.window.event == SDL_WINDOWEVENT_MINIMIZED || e.window.event == SDL_WINDOWEVENT_RESTORED)) {  // [Projeto N]
            int w = 0, h = 0;
            if (e.window.event == SDL_WINDOWEVENT_RESTORED) SDL_GetWindowSizeInPixels(g_window, &w, &h);
            ps2::resize_window(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h));
        }
        if (e.type == SDL_CONTROLLERDEVICEADDED) open_pad(e.cdevice.which);
        if (e.type == SDL_CONTROLLERDEVICEREMOVED)
            for (SDL_GameController *&pad : g_pads)
                if (pad && e.cdevice.which == SDL_JoystickInstanceID(SDL_GameControllerGetJoystick(pad))) {
                    SDL_GameControllerClose(pad);
                    pad = nullptr;
                }
    }
    pn_controle::test_pad();
    pn_heroes::tick();
    poll_port(0);
    poll_port(1);
    pn_menu::poll_hotkeys(g_pads[0], g_pads[1]);  // [Projeto N]
}

void show_pixels(const std::uint32_t *rgba, std::uint32_t w, std::uint32_t h) {
    if (w != g_tex_w || h != g_tex_h) {
        if (g_texture) SDL_DestroyTexture(g_texture);
        g_texture = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, static_cast<int>(w), static_cast<int>(h));
        SDL_RenderSetLogicalSize(g_renderer, static_cast<int>(w), static_cast<int>(w) * (ps2::g_options.widescreen ? 9 : 3) / (ps2::g_options.widescreen ? 16 : 4));
        g_tex_w = w;
        g_tex_h = h;
    }
    SDL_UpdateTexture(g_texture, nullptr, rgba, static_cast<int>(w * 4));
    SDL_RenderClear(g_renderer);
    SDL_RenderCopy(g_renderer, g_texture, nullptr, nullptr);
    SDL_RenderPresent(g_renderer);
}

void present() {
    if (g_gpu_present) {
        ps2::present_frame();
        return;
    }
    std::uint32_t w = 0, h = 0;
    if (ps2::display_frame(g_pixels, w, h)) show_pixels(g_pixels.data(), w, h);
}

constexpr Uint32 kAudioBytesPerMs = 48 * 4;

std::atomic<double> g_paced_ms{0.0};

struct PaceTimer {
    std::uint64_t start = SDL_GetPerformanceCounter();
    ~PaceTimer() {
        const double ms = static_cast<double>(SDL_GetPerformanceCounter() - start) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency());
        g_paced_ms.store(g_paced_ms.load() + ms);
    }
};

std::atomic<bool> g_pace_restart{false};

pn_ritmo::Clock &game_clock() { static pn_ritmo::Clock clock("UN5"); return clock; }

void pace() {
    const PaceTimer timer;
    if (pn_menu::is_open()) {  // [Projeto N] o som esta pausado: nao espera a fila esvaziar
        SDL_Delay(16);
        g_pace_restart = true;
        return;
    }
    pn_ritmo::Clock &clock = game_clock();
    const double hz = ps2::g_options.pal ? 50.0 : 60.0 / 1.001;
    const int speed = pn_menu::fast_speed();
    if (g_pace_restart.exchange(false)) clock.reset();
    clock.wait(hz * speed, speed == 1, [] { return ps2::halted() || pn_menu::is_open(); });
}

double process_cpu_seconds() {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0.0;
    auto secs = [](const FILETIME &t) {
        return static_cast<double>((static_cast<std::uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime) / 1e7;
    };
    return secs(kernel) + secs(user);
#else
    rusage usage{};
    getrusage(RUSAGE_SELF, &usage);
    return static_cast<double>(usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) + static_cast<double>(usage.ru_utime.tv_usec + usage.ru_stime.tv_usec) / 1e6;
#endif
}

double resident_mb() {
#ifdef __APPLE__
    mach_task_basic_info_data_t task{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&task), &count) != KERN_SUCCESS) return 0.0;
    return static_cast<double>(task.resident_size) / (1024.0 * 1024.0);
#endif
#ifdef _WIN32
    PROCESS_MEMORY_COUNTERS pmc{};
    if (!GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) return 0.0;
    return static_cast<double>(pmc.WorkingSetSize) / (1024.0 * 1024.0);
#else
    long pages = 0, resident = 0;
    if (std::FILE *f = std::fopen("/proc/self/statm", "r")) {
        if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2) resident = 0;
        std::fclose(f);
    }
    return static_cast<double>(resident) * static_cast<double>(sysconf(_SC_PAGESIZE)) / (1024.0 * 1024.0);
#endif
}

void show_speed() {
    static std::uint64_t start = 0, frames = 0;
    static double cpu_start = 0.0, gpu_start = 0.0, emu_start = 0.0, vu_start = 0.0, gs_start = 0.0;
    static std::uint64_t interpreted_start = 0;
    const auto emu_idle = [] { return ps2::thread_waited_ms(0) + g_paced_ms.load(); };
    const std::uint64_t now = SDL_GetPerformanceCounter();
    if (!start) {
        start = now;
        cpu_start = process_cpu_seconds();
        gpu_start = ps2::gpu_busy_ms();
        emu_start = emu_idle();
        vu_start = ps2::vu_thread_idle_ms();
        gs_start = ps2::thread_waited_ms(2);
        interpreted_start = ps2::vu1_interpreted_calls();
    }
    ++frames;
    const double seconds = static_cast<double>(now - start) / static_cast<double>(SDL_GetPerformanceFrequency());
    if (seconds < 1.0) return;
    const double cpu = process_cpu_seconds(), gpu = ps2::gpu_busy_ms(), emu = emu_idle(), vu = ps2::vu_thread_idle_ms(), gs = ps2::thread_waited_ms(2);
    const std::uint64_t interpreted = ps2::vu1_interpreted_calls();
    char title[256];
    const double queued = g_audio ? SDL_GetQueuedAudioSize(g_audio) / static_cast<double>(kAudioBytesPerMs) : 0.0;
    // [Projeto N] numero do quadro no titulo (para medir o ritmo do jogo por screenshot)
    std::snprintf(title, sizeof title, "UN5  q%llu  %.1f fps  CPU %.0f%%  GPU %.0f%%  idle emu %.0f%% vu %.0f%% gs %.0f%%  RAM %.0f MB  audio %.0f ms",
                  static_cast<unsigned long long>(ps2::frame_count()),
                  static_cast<double>(frames) / seconds, (cpu - cpu_start) / seconds * 100.0, (gpu - gpu_start) / (seconds * 10.0),
                  (emu - emu_start) / (seconds * 10.0), (vu - vu_start) / (seconds * 10.0), (gs - gs_start) / (seconds * 10.0), resident_mb(), queued);
    const double on_screen = ps2::gs::gpu::smooth_hz() > 0 && pn_desempenho::screen_fps() > 0.0 ? pn_desempenho::screen_fps() : static_cast<double>(frames) / seconds;
    if (!g_pn_stats) {
        const bool en = pn_menu::in_english();
        if (std::getenv("PN_TEX_HD"))
            std::snprintf(title, sizeof title, "Projeto Amaterasu Naruto UN5  -  %.0f fps  -  %s %s (F4)  (F3: %s, F11: %s)", on_screen,
                          en ? "HD textures" : "texturas HD", ::pn_hd::live() ? (en ? "on" : "ligadas") : (en ? "off" : "desligadas"), en ? "details" : "detalhes", en ? "fullscreen" : "tela cheia");
        else std::snprintf(title, sizeof title, "Projeto Amaterasu Naruto UN5  -  %.0f fps  (F3: %s, F11: %s)", on_screen, en ? "details" : "detalhes", en ? "fullscreen" : "tela cheia");
    }
    if (g_pn_stats && interpreted > interpreted_start) {
        const std::size_t used = std::strlen(title);
        std::snprintf(title + used, sizeof title - used, "  vu1 interpreted %.0f/s", static_cast<double>(interpreted - interpreted_start) / seconds);
    }
    SDL_SetWindowTitle(g_window, title);
    if (!pn_menu::paused() && pn_menu::fast_speed() == 1) {
        const auto busy = [&](double idle) { return std::clamp(100.0 - idle / (seconds * 10.0), 0.0, 100.0); };
        pn_desempenho::second({static_cast<double>(frames) / seconds, std::clamp((gpu - gpu_start) / (seconds * 10.0), 0.0, 100.0), busy(emu - emu_start), busy(vu - vu_start), busy(gs - gs_start), resident_mb()});
    }
    start = now;
    frames = 0;
    emu_start = emu;
    vu_start = vu;
    gs_start = gs;
    interpreted_start = interpreted;
    cpu_start = cpu;
    gpu_start = gpu;
}

// [Projeto N] 120/144 fps: mostra o quadro do meio que estiver na hora. Chamada tambem entre as fatias do trabalho da placa
std::uint64_t g_between_due = 0;
bool show_between() {
    static bool inside = false;
    if (inside || !ps2::gs::gpu::between_ready()) return false;
    const std::uint64_t step = SDL_GetPerformanceFrequency() / static_cast<std::uint64_t>(std::max(30, ps2::gs::gpu::smooth_hz())), now = SDL_GetPerformanceCounter();
    if (!g_between_due || now > g_between_due + step * 2 || g_between_due > now + step * 2) g_between_due = now;
    if (now < g_between_due) return false;
    if (!ps2::gs::gpu::between_room()) {  // a placa ainda nao terminou o anterior: pula este em vez de fazer fila
        g_between_due += step;
        pn_desempenho::between_late(99.0);
        return false;
    }
    pn_desempenho::between_late(static_cast<double>(now - g_between_due) * 1000.0 / static_cast<double>(SDL_GetPerformanceFrequency()));
    g_between_due += step;
    inside = true;
    ps2::gs::gpu::present_between();
    inside = false;
    pn_desempenho::shown();
    return true;
}

void on_vblank() {
    show_speed();
    poll();
    present();
    pace();
}

// [Projeto N] Som de chuva e trovao, feito aqui: ruido filtrado, sem gravacao nenhuma
void weather_sound(std::int16_t *to, std::size_t frames) {
    static std::uint32_t n = 0x12345678u;
    static float low[2] = {}, soft[2] = {}, deep[2] = {}, drop[2] = {}, swell = 0.0f, level = 0.0f;
    static unsigned heard = 0;
    float distance = 0.0f;
    const unsigned count = pn_clima::thunder(distance);
    const float goal = pn_clima::rain_sound();
    if (goal > 0.0f) pn_trovao::prepare();
    if (count != heard) heard = count, pn_trovao::strike(distance);
    if (goal <= 0.0f && level < 0.001f && !pn_trovao::sounding()) return;
    const auto noise = [&] { n ^= n << 13; n ^= n >> 17; n ^= n << 5; return static_cast<float>(static_cast<std::int32_t>(n)) / 2147483648.0f; };
    static std::vector<float> storm;
    storm.assign(frames * 2, 0.0f);
    const float before = level;
    for (std::size_t i = 0; i < frames; ++i) {
        level += (goal - level) * 0.00004f;
        swell += 0.0000105f;
        if (swell > 6.2831853f) swell -= 6.2831853f;
        const float power = level * (0.84f + 0.10f * std::sin(swell * 3.0f) + 0.06f * std::sin(swell * 11.0f));
        for (int c = 0; c < 2; ++c) {
            const float white = noise();
            if (noise() > 0.9994f) drop[c] = 0.3f + 0.7f * std::fabs(noise());  // pingos soltos, um lado de cada vez
            drop[c] *= 0.985f;
            low[c] += (white - low[c]) * 0.26f;
            soft[c] += (white - soft[c]) * 0.022f;
            deep[c] += (soft[c] - deep[c]) * 0.010f;
            storm[i * 2 + static_cast<std::size_t>(c)] = ((low[c] - soft[c]) * 1450.0f + (soft[c] - deep[c]) * 2700.0f + (white - low[c]) * drop[c] * 520.0f) * power;
        }
    }
    static std::vector<float> roar;
    roar.assign(frames * 2, 0.0f);
    pn_trovao::add(roar.data(), frames, 21000.0f * std::max({before, goal, 0.28f}));
    for (std::size_t i = 0; i < frames * 2; ++i) to[i] = static_cast<std::int16_t>(std::clamp(static_cast<float>(to[i]) + storm[i] + roar[i], -32768.0f, 32767.0f));
}

void queue_audio(const std::int16_t *samples, std::size_t frames) {
    if (pn_menu::is_open() || pn_menu::fast_speed() > 1) return;  // [Projeto N]
    static thread_local std::vector<std::int16_t> scaled;  // [Projeto N] volume / mudo do menu
    scaled.assign(samples, samples + frames * 2);
    weather_sound(scaled.data(), frames);
    pn_menu::scale_audio(scaled.data(), scaled.size());
    static pn_ritmo::Feed feed;
    feed.push(g_audio, scaled.data(), frames, 48000);
}

}

bool open_window(bool fullscreen) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_GAMECONTROLLER) != 0) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
#ifdef __APPLE__
    const Uint32 metal = std::getenv("PS2_SDL_RENDERER") ? 0u : SDL_WINDOW_METAL;
#else
    const Uint32 metal = 0u;
#endif
    const Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | metal | (fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0u);
    (void)fullscreen;
    const pn_menu::Config &pc = pn_menu::cfg();  // [Projeto N] tamanho, monitor e modo do config.ini
    g_window = SDL_CreateWindow("Projeto Amaterasu Naruto UN5", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, pc.window_w, pc.window_h,
                                SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | metal);
    if (!g_window) {
        std::fprintf(stderr, "SDL: %s\n", SDL_GetError());
        return false;
    }
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "linear");
    SDL_AudioSpec want{}, have{};
    want.freq = 48000;
    want.format = AUDIO_S16SYS;
    want.channels = 2;
    want.samples = 1024;
    g_audio = pn_menu::open_audio(want, have);  // [Projeto N] saida escolhida no menu
    pn_menu::set_audio(&g_audio);
    if (g_audio) {
        SDL_PauseAudioDevice(g_audio, 0);
        ps2::set_audio_sink(queue_audio);
    }
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) open_pad(i);
    pn_menu::place_window(g_window);  // [Projeto N] janela / tela cheia / tela cheia exclusiva, no monitor escolhido
    return true;
}

int run_window(const std::function<int()> &emulate) {
    ps2::init_graphics();
    g_gpu_present = attach_gpu();
    std::fprintf(stderr, "[window] %s\n", g_gpu_present ? "presenting through WebGPU" : "presenting through SDL");
    if (g_gpu_present) pn_menu::attach_gpu(g_window);  // [Projeto N] menu de configuracoes
    if (!g_gpu_present && !create_renderer()) return 1;
    if (g_gpu_present && pn_menu::want_launcher) {  // [Projeto N] tela inicial
        pn_menu::begin_launcher();
        while (!pn_menu::launcher_play()) {
            poll();
            if (g_quit) leave(0);
            pn_menu::draw_launcher();
            SDL_Delay(10);
        }
        if (pn_menu::end_launcher()) {
            SDL_Quit();
            leave(0);
        }
    }
    const bool threads = !std::getenv("PS2_ONE_THREAD") && !std::getenv("PS2_TIME") && ps2::g_options.frames_dir.empty();
    if (!threads) {
        ps2::g_options.on_vblank = on_vblank;
        return emulate();
    }
    ps2::g_options.on_vblank = [] {
        static unsigned skipped = 0;  // [Projeto N] no avanco rapido mostra so parte dos quadros (o VSync seguraria o jogo)
        const int speed = pn_menu::fast_speed();
        if (speed < 2 || ++skipped % static_cast<unsigned>(speed) == 0) ps2::post_present();
        pace();
        pn_menu::on_ee_vblank();
        while (pn_menu::paused() && !pn_menu::step_frame() && !ps2::halted()) {  // [Projeto N] jogo parado com o menu aberto
            SDL_Delay(5);
            g_pace_restart = true;
            pn_menu::on_ee_vblank();
        }
    };
    ps2::start_render_thread();
    if (!std::getenv("PS2_NO_VU_THREAD")) {
        ps2::start_vu_thread();
        std::thread([] { SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH); ps2::run_vu_thread(); }).detach();
    }
    pn_desempenho::prefer_speed();
    SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);  // [Projeto N] esta thread desenha: passa na frente de quem abre texturas
    ps2::gs::gpu::set_between_hook([] { show_between(); });
    std::atomic<bool> done{false};
    int result = 0;
    std::thread emulation([&] {
        SDL_SetThreadPriority(SDL_THREAD_PRIORITY_HIGH);
        result = emulate();
        done.store(true);
        ps2::wake_render_thread();
    });
    const std::function<void(const std::uint32_t *, std::uint32_t, std::uint32_t)> copy = show_pixels, none;
    Uint32 quit_at = 0;
    while (!done.load()) {
        poll();
        if (g_quit && !quit_at) quit_at = SDL_GetTicks();
        if (quit_at && SDL_GetTicks() - quit_at > 3000) {  // [Projeto N] nunca deixa o jogo preso depois de fechar
            std::fprintf(stderr, "[pn] o jogo nao terminou em 3 s: encerrando\n");
            leave(0);
        }
        int wait_ms = 4;
        ps2::gs::gpu::hold_smooth(pn_menu::is_open() || pn_menu::paused() || pn_heroes::active() || pn_menu::fast_speed() > 1);
        const bool smooth = g_gpu_present && ps2::gs::gpu::between_ready();
        if (smooth) {
            show_between();  // e segue: o jogo sempre anda um pouco entre dois quadros do meio
            wait_ms = 1;
            const std::uint64_t now = SDL_GetPerformanceCounter();
            if (g_between_due > now && g_between_due - now < SDL_GetPerformanceFrequency() / 700) {  // falta muito pouco: nao comeca outro pedaco
                pn_ritmo::sleep_until(g_between_due, nullptr);
                show_between();
            }
        }
        if (ps2::render_pending(g_gpu_present, g_gpu_present ? none : copy, show_speed, smooth ? 1.5 : 8.0) == ps2::Rendered::idle) {
            if (pn_heroes::active() && g_gpu_present) {  // uma apresentacao por quadro do Heroes 3, na hora em que ele fica pronto
                if (pn_heroes::wait_picture(pn_menu::is_open() ? 8u : 24u) || pn_menu::is_open()) pn_menu::draw_launcher();
            } else if (pn_menu::paused() && g_gpu_present) pn_menu::redraw_if_paused();  // [Projeto N] menu com o jogo parado
            else ps2::wait_render_work(wait_ms);
        }
    }
    emulation.join();
    SDL_Quit();
    leave(result);
}
