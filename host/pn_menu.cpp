// [Projeto N] Menu de configuracoes dentro do jogo. Ver pn_menu.hpp.
#include "pn_menu.hpp"
#include "versao.hpp"

#include "ps2/memory.hpp"
#include "ps2/state_request.hpp"
#include "ps2/system.hpp"
#include "ps2/video.hpp"

#include "../third_party/imgui/imgui.h"
#include "../third_party/imgui/backends/imgui_impl_sdl2.h"
#include "../third_party/imgui/backends/imgui_impl_wgpu.h"

#include <webgpu/webgpu.h>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <SDL_syswm.h>
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace pn_hd {
bool live();
void set_live(bool on);
}
namespace ps2::gs {
bool present_again();
bool present_empty();
void pn_mark();
}
namespace ps2::gs::gpu {
void set_overlay(bool (*wants)(), void (*draw)(WGPUDevice, WGPUQueue, WGPUTextureFormat, WGPURenderPassEncoder, std::uint32_t, std::uint32_t));
void set_vsync(bool on);
}

namespace pn_menu {
namespace {

// Patch de 16:9 do ElHecht (repositorio de patches do PCSX2, SLES-55605_C071D4C1.pnach):
// escala X da camera 1,0 -> 0,75, escrita a cada quadro.
constexpr std::uint32_t kWideAddr = 0x00B3EF14u;
constexpr std::uint32_t kWideValue = 0x3F400000u;
constexpr std::uint32_t kWideOriginal = 0x3F800000u;

Config g_cfg;
std::string g_start_pack;       // pacote HD carregado nesta sessao
int g_start_scale = 3;
bool g_start_hz60 = true;
bool g_pack_found = false;
bool g_hd_available = false;  // pacote carregado nesta sessao (PN_TEX_HD)

SDL_Window *g_window = nullptr;
SDL_AudioDeviceID *g_audio = nullptr;
SDL_AudioSpec g_audio_want{};
std::atomic<bool> g_open{false};
bool g_imgui = false, g_imgui_gpu = false;
ImFont *g_font = nullptr, *g_font_bold = nullptr;
float g_scale = 0.0f;
ImGuiStyle g_base_style;
Uint32 g_toast_until = 0;
std::string g_toast;
bool g_confirm_quit = false;
Uint32 g_last_again = 0;

// mudancas que mexem no jogo: feitas na thread do EE (pn_menu::on_ee_vblank)
std::mutex g_pending_mutex;
bool g_pending_wide = false, g_pending_audio = false;

enum class Capture { none, key, pad };
Capture g_capture = Capture::none;
int g_capture_action = -1;

const char *const kIniNames[kActions] = {"select", "l3", "r3", "start", "cima", "direita", "baixo", "esquerda",
                                         "l2", "r2", "l1", "r1", "triangulo", "bola", "cruz", "quadrado",
                                         "aesq_esquerda", "aesq_direita", "aesq_cima", "aesq_baixo",
                                         "adir_esquerda", "adir_direita", "adir_cima", "adir_baixo"};
const char *const kNames[kActions] = {"Select", "L3", "R3", "Start", "Direcional cima", "Direcional direita", "Direcional baixo", "Direcional esquerda",
                                      "L2", "R2", "L1", "R1", "Tri\xc3\xa2ngulo", "Bola", "Cruz (X)", "Quadrado",
                                      "Anal\xc3\xb3gico esq. - esquerda", "Anal\xc3\xb3gico esq. - direita", "Anal\xc3\xb3gico esq. - cima", "Anal\xc3\xb3gico esq. - baixo",
                                      "Anal\xc3\xb3gico dir. - esquerda", "Anal\xc3\xb3gico dir. - direita", "Anal\xc3\xb3gico dir. - cima", "Anal\xc3\xb3gico dir. - baixo"};
// ordem na tela
const int kOrder[kActions] = {14, 13, 15, 12, 10, 11, 8, 9, 1, 2, 3, 0, 4, 6, 7, 5, 16, 17, 18, 19, 20, 21, 22, 23};

// main() ja mudou para a pasta do exe. Um caminho completo aqui quebraria em pastas com acento (o SDL usa UTF-8).
std::string base_dir() { return {}; }

std::string config_path() { return base_dir() + "config.ini"; }

void set_env(const char *name, const std::string &value) {
#ifdef _WIN32
    _putenv_s(name, value.c_str());
#else
    setenv(name, value.c_str(), 1);
#endif
}

std::string pad_ini_name(int src) {
    if (src == kPadLT) return "lefttrigger";
    if (src == kPadRT) return "righttrigger";
    if (src < 0 || src >= SDL_CONTROLLER_BUTTON_MAX) return "nenhum";
    const char *n = SDL_GameControllerGetStringForButton(static_cast<SDL_GameControllerButton>(src));
    return n ? n : "nenhum";
}

int pad_from_ini(const std::string &s) {
    if (s == "lefttrigger") return kPadLT;
    if (s == "righttrigger") return kPadRT;
    const SDL_GameControllerButton b = SDL_GameControllerGetButtonFromString(s.c_str());
    return b == SDL_CONTROLLER_BUTTON_INVALID ? kPadNone : static_cast<int>(b);
}

bool playstation_names() {
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) {
            const SDL_GameControllerType t = SDL_GameControllerTypeForIndex(i);
            return t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5;
        }
    return true;
}

std::string pad_label(int src) {
    const bool ps = playstation_names();
    switch (src) {
    case kPadNone: return "-";
    case kPadLT: return ps ? "L2" : "LT";
    case kPadRT: return ps ? "R2" : "RT";
    case SDL_CONTROLLER_BUTTON_A: return ps ? "X (Cruz)" : "A";
    case SDL_CONTROLLER_BUTTON_B: return ps ? "Bola" : "B";
    case SDL_CONTROLLER_BUTTON_X: return ps ? "Quadrado" : "X";
    case SDL_CONTROLLER_BUTTON_Y: return ps ? "Tri\xc3\xa2ngulo" : "Y";
    case SDL_CONTROLLER_BUTTON_BACK: return ps ? "Create / Share" : "View";
    case SDL_CONTROLLER_BUTTON_GUIDE: return ps ? "PS" : "Guide";
    case SDL_CONTROLLER_BUTTON_START: return ps ? "Options" : "Menu";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ps ? "L3" : "LS";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ps ? "R3" : "RS";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ps ? "L1" : "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ps ? "R1" : "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return "Direcional cima";
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return "Direcional baixo";
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return "Direcional esquerda";
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return "Direcional direita";
    case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touchpad";
    case SDL_CONTROLLER_BUTTON_MISC1: return ps ? "Microfone" : "Share";
    default: return pad_ini_name(src);
    }
}

std::string key_label(int sc) {
    if (sc <= 0) return "-";
    switch (sc) {
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_UP: return "Seta cima";
    case SDL_SCANCODE_DOWN: return "Seta baixo";
    case SDL_SCANCODE_LEFT: return "Seta esquerda";
    case SDL_SCANCODE_RIGHT: return "Seta direita";
    case SDL_SCANCODE_SPACE: return "Espa\xc3\xa7o";
    case SDL_SCANCODE_ESCAPE: return "Esc";
    default: break;
    }
    const char *n = SDL_GetScancodeName(static_cast<SDL_Scancode>(sc));
    return n && *n ? n : "?";
}

void toast(const std::string &text, Uint32 ms = 2000) {
    g_toast = text;
    g_toast_until = SDL_GetTicks() + ms;
}

// F9 / botao do menu: registradores de video no log + captura da imagem do jogo (pasta capturas)
void mark_problem() {
    std::fprintf(stderr, "[pn-marca] marcado pelo jogador (F9/menu)\n");
    std::fflush(stderr);
    ps2::gs::pn_mark();
    // estado completo do jogo (sempre o mesmo arquivo), para rodar de novo a cena do defeito
    std::error_code ec;
    std::filesystem::create_directories("capturas", ec);
    ps2::request_state_operation(false, "capturas/estado.bin", nullptr);
    toast("Captura salva na pasta capturas (e marcada no log)", 3000);
    if (g_open.load()) ps2::gs::present_again();
}

// ---------------- aplicar ----------------

// Trocar a janela ou o vsync mexe na superficie da GPU: nunca no meio do desenho do menu. Fica pedido e roda em run_deferred().
bool g_want_pack = false;       // escolher a pasta das texturas HD
bool g_want_display = false, g_want_resize = false, g_want_vsync = false;
std::atomic<int> g_step{0};       // quadros que o jogo roda com o menu aberto, para mostrar a mudanca
std::atomic<bool> g_restart{false};
bool g_launcher = false, g_play = false;  // tela inicial, antes de o jogo comecar

// nomes como 0123456789abcdef-00005a53.png (o hash da textura vem primeiro)
[[maybe_unused]] bool is_texture_pack(const std::string &dir) {
    std::error_code ec;
    int found = 0;
    for (std::filesystem::recursive_directory_iterator it(dir, ec), end; !ec && it != end && found < 20; it.increment(ec)) {
        const std::string name = it->path().filename().string();
        const std::size_t dash = name.find('-');
        if (dash != std::string::npos && dash >= 8 && dash <= 16 && name.find_first_not_of("0123456789abcdefABCDEF") == dash) ++found;
    }
    return found >= 20;
}

void apply_vsync() { g_want_vsync = true; }

void apply_edge_aa() { ps2::set_video_options(g_cfg.edge_aa ? 1u : 0u); }

int display_index() { return std::clamp(g_cfg.monitor, 0, std::max(0, SDL_GetNumVideoDisplays() - 1)); }

void apply_display(bool resize) {
    g_want_display = true;
    g_want_resize = g_want_resize || resize;
}

void do_apply_display(bool resize) {
    if (!g_window) return;
    const int disp = display_index();
    if (g_cfg.display_mode == 0) {
        SDL_SetWindowFullscreen(g_window, 0);
        if (resize) {
            SDL_SetWindowSize(g_window, std::max(320, g_cfg.window_w), std::max(240, g_cfg.window_h));
            SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED_DISPLAY(disp), SDL_WINDOWPOS_CENTERED_DISPLAY(disp));
        }
    } else {
        if (SDL_GetWindowDisplayIndex(g_window) != disp) {
            SDL_SetWindowFullscreen(g_window, 0);
            SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED_DISPLAY(disp), SDL_WINDOWPOS_CENTERED_DISPLAY(disp));
        }
        SDL_SetWindowFullscreen(g_window, SDL_WINDOW_FULLSCREEN_DESKTOP);
    }
    SDL_ShowCursor(g_cfg.display_mode == 0 || g_open ? SDL_ENABLE : SDL_DISABLE);
}

void fit_window_aspect() {
    if (!g_window || g_cfg.display_mode != 0) return;
    g_cfg.window_w = g_cfg.widescreen ? g_cfg.window_h * 16 / 9 : g_cfg.window_h * 4 / 3;
    apply_display(true);
}

void reopen_audio() {
    if (!g_audio) return;
    if (*g_audio) SDL_CloseAudioDevice(*g_audio);
    SDL_AudioSpec have{};
    *g_audio = open_audio(g_audio_want, have);
    if (*g_audio) SDL_PauseAudioDevice(*g_audio, g_open ? 1 : 0);
}

}  // namespace

// ---------------- configuracao ----------------

Config::Config() { default_controls(); }

void Config::default_controls() {
    const int keys[kActions] = {SDL_SCANCODE_BACKSPACE, SDL_SCANCODE_C, SDL_SCANCODE_V, SDL_SCANCODE_RETURN,
                                SDL_SCANCODE_UP, SDL_SCANCODE_RIGHT, SDL_SCANCODE_DOWN, SDL_SCANCODE_LEFT,
                                SDL_SCANCODE_1, SDL_SCANCODE_2, SDL_SCANCODE_Q, SDL_SCANCODE_W,
                                SDL_SCANCODE_S, SDL_SCANCODE_X, SDL_SCANCODE_Z, SDL_SCANCODE_A,
                                SDL_SCANCODE_J, SDL_SCANCODE_L, SDL_SCANCODE_I, SDL_SCANCODE_K,
                                SDL_SCANCODE_4, SDL_SCANCODE_6, SDL_SCANCODE_8, SDL_SCANCODE_5};
    const int pads[kPadActions] = {SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_START,
                                   SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
                                   kPadLT, kPadRT, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
                                   SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X};
    std::copy(std::begin(keys), std::end(keys), key);
    std::copy(std::begin(pads), std::end(pads), pad);
    vibration = true;
    deadzone = 10;
}

Config &cfg() { return g_cfg; }

void load() {
    std::ifstream f(config_path());
    if (!f) return;
    std::map<std::string, std::string> kv;
    for (std::string line; std::getline(f, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] == '#' || line[0] == ';' || line[0] == '[') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        kv[line.substr(0, eq)] = line.substr(eq + 1);
    }
    const auto num = [&](const char *k, int &out, int lo, int hi) {
        if (auto it = kv.find(k); it != kv.end()) out = std::clamp(std::atoi(it->second.c_str()), lo, hi);
    };
    const auto flag = [&](const char *k, bool &out) {
        if (auto it = kv.find(k); it != kv.end()) out = it->second == "1" || it->second == "sim";
    };
    const auto text = [&](const char *k, std::string &out) {
        if (auto it = kv.find(k); it != kv.end()) out = it->second;
    };
    num("resolucao_interna", g_cfg.scale, 1, 5);
    flag("texturas_hd", g_cfg.hd);
    flag("tela_16x9", g_cfg.widescreen);
    flag("ritmo_60hz", g_cfg.hz60);
    flag("suavizacao", g_cfg.edge_aa);
    flag("mostrar_fps", g_cfg.show_fps);
    num("modo_tela", g_cfg.display_mode, 0, 1);  // o antigo 2 (exclusiva) prendia a janela na barra de tarefas
    num("monitor", g_cfg.monitor, 0, 16);
    num("janela_largura", g_cfg.window_w, 320, 16384);
    num("janela_altura", g_cfg.window_h, 240, 16384);
    num("tela_cheia_largura", g_cfg.fs_w, 0, 16384);
    num("tela_cheia_altura", g_cfg.fs_h, 0, 16384);
    num("tela_cheia_hz", g_cfg.fs_hz, 0, 1000);
    flag("vsync", g_cfg.vsync);
    num("volume", g_cfg.volume, 0, 100);
    flag("mudo", g_cfg.mute);
    text("saida_audio", g_cfg.audio_device);
    flag("vibracao", g_cfg.vibration);
    num("zona_morta", g_cfg.deadzone, 0, 50);
    text("disco", g_cfg.disc);
    {
        std::error_code ec;
        const std::string local = "jogo\\un5.iso";
        if (!std::filesystem::exists(g_cfg.disc, ec) && std::filesystem::exists(local, ec)) g_cfg.disc = local;
    }
    text("memory_card", g_cfg.memcard);
    text("pacote_texturas", g_cfg.pack);
    for (int i = 0; i < kActions; ++i) {
        if (auto it = kv.find(std::string("tecla_") + kIniNames[i]); it != kv.end()) {
            const SDL_Scancode sc = it->second == "nenhuma" ? SDL_SCANCODE_UNKNOWN : SDL_GetScancodeFromName(it->second.c_str());
            g_cfg.key[i] = static_cast<int>(sc);
        }
        if (i < kPadActions)
            if (auto it = kv.find(std::string("controle_") + kIniNames[i]); it != kv.end()) g_cfg.pad[i] = pad_from_ini(it->second);
    }
}

void save() {
    static std::string last;
    std::ostringstream f;
    f << "# Projeto Amaterasu Naruto UN5 - configuracoes (feito pelo menu F1; pode editar aqui tambem)\n";
    f << "[graficos]\n";
    f << "resolucao_interna=" << g_cfg.scale << "\n";
    f << "texturas_hd=" << g_cfg.hd << "\n";
    f << "tela_16x9=" << g_cfg.widescreen << "\n";
    f << "ritmo_60hz=" << g_cfg.hz60 << "\n";
    f << "suavizacao=" << g_cfg.edge_aa << "\n";
    f << "mostrar_fps=" << g_cfg.show_fps << "\n";
    f << "[tela]\n";
    f << "modo_tela=" << g_cfg.display_mode << "\n";
    f << "monitor=" << g_cfg.monitor << "\n";
    f << "janela_largura=" << g_cfg.window_w << "\n";
    f << "janela_altura=" << g_cfg.window_h << "\n";
    f << "tela_cheia_largura=" << g_cfg.fs_w << "\n";
    f << "tela_cheia_altura=" << g_cfg.fs_h << "\n";
    f << "tela_cheia_hz=" << g_cfg.fs_hz << "\n";
    f << "vsync=" << g_cfg.vsync << "\n";
    f << "[audio]\n";
    f << "volume=" << g_cfg.volume << "\n";
    f << "mudo=" << g_cfg.mute << "\n";
    f << "saida_audio=" << g_cfg.audio_device << "\n";
    f << "[controles]\n";
    f << "vibracao=" << g_cfg.vibration << "\n";
    f << "zona_morta=" << g_cfg.deadzone << "\n";
    for (int i = 0; i < kActions; ++i) {
        const char *n = g_cfg.key[i] > 0 ? SDL_GetScancodeName(static_cast<SDL_Scancode>(g_cfg.key[i])) : "";
        f << "tecla_" << kIniNames[i] << "=" << (n && *n ? n : "nenhuma") << "\n";
    }
    for (int i = 0; i < kPadActions; ++i) f << "controle_" << kIniNames[i] << "=" << pad_ini_name(g_cfg.pad[i]) << "\n";
    f << "[jogo]\n";
    f << "disco=" << g_cfg.disc << "\n";
    f << "memory_card=" << g_cfg.memcard << "\n";
    f << "pacote_texturas=" << g_cfg.pack << "\n";
    if (f.str() == last) return;
    std::ofstream out(config_path(), std::ios::trunc);
    out << f.str();
    out.close();
    if (out) last = f.str();
    else {
        std::fprintf(stderr, "[pn-menu] nao consegui gravar %s\n", config_path().c_str());
        toast("N\xc3\xa3o foi poss\xc3\xadvel salvar o config.ini", 4000);
    }
}

#ifdef _WIN32
// Janela do Windows para mostrar onde esta o pacote. So aceita uma pasta que tenha texturas com nome do PCSX2.
void choose_pack() {
    HWND owner = nullptr;
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    if (g_window && SDL_GetWindowWMInfo(g_window, &info)) owner = info.info.win.window;
    BROWSEINFOW browse{};
    browse.hwndOwner = owner;
    browse.lpszTitle = L"Escolha a pasta do pacote de texturas HD (j\u00e1 extra\u00edda)";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    LPITEMIDLIST item = SHBrowseForFolderW(&browse);
    char path[MAX_PATH] = "";
    const bool ok = item && SHGetPathFromIDListA(item, path);
    if (item) CoTaskMemFree(item);
    if (!ok) return;
    if (!is_texture_pack(path)) {
        toast("Essa pasta n\xc3\xa3o tem texturas no formato do PCSX2", 5000);
        return;
    }
    g_cfg.pack = path;
    g_cfg.hd = true;
    g_pack_found = true;
    save();
    toast("Texturas HD escolhidas", 4000);
}
#endif

void run_deferred() {
#ifdef _WIN32
    if (g_want_pack) {
        g_want_pack = false;
        choose_pack();
    }
#endif
    if (g_want_display) {
        const bool resize = g_want_resize;
        g_want_display = g_want_resize = false;
        do_apply_display(resize);
    }
    if (g_want_vsync) {
        g_want_vsync = false;
        ps2::gs::gpu::set_vsync(g_cfg.vsync);
    }
}

bool step_frame() {
    int n = g_step.load();
    while (n > 0)
        if (g_step.compare_exchange_weak(n, n - 1)) return true;
    return false;
}

void (*on_restart)() = nullptr;
bool want_launcher = false;
bool restart_wanted() { return g_restart.load(); }
void release_pause() {
    g_open.store(false);
    if (g_audio && *g_audio) SDL_PauseAudioDevice(*g_audio, 0);  // senao o jogo espera a fila de som para sempre
}

void begin_launcher() {
    g_launcher = true;
    g_open.store(true);
    g_toast_until = 0;
    if (g_audio && *g_audio) SDL_PauseAudioDevice(*g_audio, 1);
    SDL_ShowCursor(SDL_ENABLE);
}

bool launcher_play() { return g_play; }

void draw_launcher() { ps2::gs::present_empty(); }

// Fim da tela inicial: aplica o que ainda da para mudar; true = precisa abrir o exe de novo (resolucao interna)
bool end_launcher() {
    save();
    g_launcher = false;
    g_open.store(false);
    if (g_cfg.scale != g_start_scale || g_cfg.pack != g_start_pack) {
        g_restart = true;
        return true;
    }
    ps2::g_options.pal = !g_cfg.hz60;
    ps2::g_options.rate_forced = true;
    g_start_hz60 = g_cfg.hz60;
    if (g_audio && *g_audio) SDL_PauseAudioDevice(*g_audio, 0);
    SDL_ShowCursor(g_cfg.display_mode == 0 ? SDL_ENABLE : SDL_DISABLE);
    toast("F1: configura\xc3\xa7\xc3\xb5" "es", 5000);
    return false;
}

void apply_startup(bool rate_from_args, bool patches_from_args) {
    g_start_scale = g_cfg.scale;
    g_start_hz60 = g_cfg.hz60;
    std::error_code ec;
    g_pack_found = std::filesystem::is_directory(g_cfg.pack, ec);
    g_start_pack = g_cfg.pack;
    if (!std::getenv("PS2_SCALE")) set_env("PS2_SCALE", std::to_string(g_cfg.scale));
    else g_start_scale = g_cfg.scale = std::clamp(std::atoi(std::getenv("PS2_SCALE")), 1, 5);
    if (const char *hd = std::getenv("PN_TEX_HD"); hd && *hd) {
        g_hd_available = true;  // veio do .bat: fica ligado
    } else if (g_pack_found) {
        set_env("PN_TEX_HD", g_cfg.pack);
        g_hd_available = true;
        pn_hd::set_live(g_cfg.hd);
    }
    if (!rate_from_args) {
        ps2::g_options.pal = !g_cfg.hz60;
        ps2::g_options.rate_forced = true;
    } else {
        g_start_hz60 = g_cfg.hz60 = !ps2::g_options.pal;
    }
    if (!patches_from_args && g_cfg.widescreen) {
        ps2::g_options.widescreen = true;
        ps2::g_options.patches.push_back({1, 4, kWideAddr, kWideValue});
    } else if (patches_from_args) {
        g_cfg.widescreen = ps2::g_options.widescreen;
    }
    apply_edge_aa();
}

// ---------------- janela e audio ----------------

void place_window(SDL_Window *window) {
    g_window = window;
    do_apply_display(true);
}

SDL_AudioDeviceID open_audio(const SDL_AudioSpec &want, SDL_AudioSpec &have) {
    g_audio_want = want;
    SDL_AudioDeviceID d = 0;
    if (!g_cfg.audio_device.empty()) d = SDL_OpenAudioDevice(g_cfg.audio_device.c_str(), 0, &want, &have, 0);
    if (!d) d = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    return d;
}

void set_audio(SDL_AudioDeviceID *device) { g_audio = device; }

void scale_audio(std::int16_t *samples, std::size_t count) {
    if (g_cfg.mute || g_cfg.volume <= 0) {
        std::memset(samples, 0, count * sizeof *samples);
        return;
    }
    if (g_cfg.volume >= 100) return;
    // curva de volume perceptiva (quadratica)
    const int gain = g_cfg.volume * g_cfg.volume * 256 / 10000;
    for (std::size_t i = 0; i < count; ++i) samples[i] = static_cast<std::int16_t>((samples[i] * gain) >> 8);
}

bool audio_silent() { return g_cfg.mute || g_cfg.volume <= 0; }

// ---------------- entrada ----------------

std::uint16_t keyboard_buttons(const Uint8 *keys) {
    std::uint16_t pressed = 0;
    for (int i = 0; i < kPadActions; ++i)
        if (g_cfg.key[i] > 0 && keys[g_cfg.key[i]]) pressed |= static_cast<std::uint16_t>(1u << i);
    return pressed;
}

void keyboard_sticks(const Uint8 *keys, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry) {
    const auto down = [&](int action) { return g_cfg.key[action] > 0 && keys[g_cfg.key[action]]; };
    if (down(16)) lx = 0x00;
    if (down(17)) lx = 0xFF;
    if (down(18)) ly = 0x00;
    if (down(19)) ly = 0xFF;
    if (down(20)) rx = 0x00;
    if (down(21)) rx = 0xFF;
    if (down(22)) ry = 0x00;
    if (down(23)) ry = 0xFF;
}

std::uint16_t pad_buttons(SDL_GameController *pad, std::uint8_t &l2, std::uint8_t &r2) {
    std::uint16_t pressed = 0;
    for (int i = 0; i < kPadActions; ++i) {
        const int src = g_cfg.pad[i];
        if (src == kPadLT || src == kPadRT) {
            const int v = SDL_GameControllerGetAxis(pad, src == kPadLT ? SDL_CONTROLLER_AXIS_TRIGGERLEFT : SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
            if (v <= 2000) continue;
            pressed |= static_cast<std::uint16_t>(1u << i);
            const std::uint8_t pressure = static_cast<std::uint8_t>(std::max(1, v * 255 / 32767));
            if (i == 8) l2 = pressure;
            if (i == 9) r2 = pressure;
        } else if (src >= 0 && src < SDL_CONTROLLER_BUTTON_MAX && SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(src))) {
            pressed |= static_cast<std::uint16_t>(1u << i);
        }
    }
    return pressed;
}

std::uint8_t pad_axis(SDL_GameController *pad, SDL_GameControllerAxis a) {
    int v = SDL_GameControllerGetAxis(pad, a);
    const int dz = g_cfg.deadzone * 32767 / 100;
    if (std::abs(v) < dz) v = 0;
    return static_cast<std::uint8_t>(std::clamp((v + 32768) >> 8, 0, 255));
}

bool vibration() { return g_cfg.vibration; }

std::uint16_t key_bits(int scancode) {
    std::uint16_t bits = 0;
    for (int i = 0; i < kPadActions; ++i)
        if (g_cfg.key[i] > 0 && g_cfg.key[i] == scancode) bits |= static_cast<std::uint16_t>(1u << i);
    return bits;
}

std::uint16_t pad_bits(int button) {
    std::uint16_t bits = 0;
    for (int i = 0; i < kPadActions; ++i)
        if (g_cfg.pad[i] == button) bits |= static_cast<std::uint16_t>(1u << i);
    return bits;
}

// ---------------- menu ----------------

bool is_open() { return g_open.load(); }
bool paused() { return g_open.load(); }

void toggle() {
    if (g_launcher) return;
    const bool now = !g_open.load();
    g_open.store(now);
    g_capture = Capture::none;
    g_confirm_quit = false;
    if (g_audio && *g_audio) SDL_PauseAudioDevice(*g_audio, now ? 1 : 0);
    if (!now) save();
    SDL_ShowCursor(g_cfg.display_mode == 0 || now ? SDL_ENABLE : SDL_DISABLE);
}

void apply_pending();
void on_ee_vblank() { apply_pending(); }
void apply_pending() {
    std::lock_guard<std::mutex> lock(g_pending_mutex);
    if (g_pending_wide) {
        g_pending_wide = false;
        auto &v = ps2::g_options.patches;
        v.erase(std::remove_if(v.begin(), v.end(), [](const ps2::Patch &p) { return p.address == kWideAddr; }), v.end());
        if (g_cfg.widescreen) v.push_back({1, 4, kWideAddr, kWideValue});
        else ps2::slow_st32(kWideAddr, kWideOriginal);
        ps2::g_options.widescreen = g_cfg.widescreen;
    }
    if (g_pending_audio) {
        g_pending_audio = false;
        reopen_audio();
    }
}

namespace {

void setup_style(float scale) {
    ImGuiStyle &st = ImGui::GetStyle();
    st = g_base_style;
    st.ScaleAllSizes(scale);
    st.FontScaleMain = scale;
}

void make_base_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 10.0f;
    st.ChildRounding = 8.0f;
    st.FrameRounding = 6.0f;
    st.PopupRounding = 6.0f;
    st.GrabRounding = 6.0f;
    st.TabRounding = 6.0f;
    st.WindowPadding = ImVec2(18, 16);
    st.FramePadding = ImVec2(10, 6);
    st.ItemSpacing = ImVec2(10, 9);
    st.WindowBorderSize = 1.0f;
    st.FontSizeBase = 20.0f;
    const ImVec4 orange(0.96f, 0.52f, 0.13f, 1.0f), orange_dim(0.80f, 0.40f, 0.08f, 1.0f);
    ImVec4 *c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.09f, 0.11f, 0.97f);
    c[ImGuiCol_ChildBg] = ImVec4(0.12f, 0.12f, 0.14f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.11f, 0.11f, 0.13f, 0.99f);
    c[ImGuiCol_Border] = ImVec4(0.30f, 0.30f, 0.34f, 0.8f);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.17f, 0.20f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.24f, 0.22f, 0.22f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.30f, 0.24f, 0.20f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.12f, 0.14f, 1.0f);
    c[ImGuiCol_CheckMark] = orange;
    c[ImGuiCol_SliderGrab] = orange_dim;
    c[ImGuiCol_SliderGrabActive] = orange;
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.20f, 0.23f, 1.0f);
    c[ImGuiCol_ButtonHovered] = orange_dim;
    c[ImGuiCol_ButtonActive] = orange;
    c[ImGuiCol_Header] = ImVec4(0.24f, 0.20f, 0.17f, 1.0f);
    c[ImGuiCol_HeaderHovered] = orange_dim;
    c[ImGuiCol_HeaderActive] = orange;
    c[ImGuiCol_Tab] = ImVec4(0.15f, 0.15f, 0.17f, 1.0f);
    c[ImGuiCol_TabHovered] = orange_dim;
    c[ImGuiCol_TabSelected] = ImVec4(0.86f, 0.44f, 0.10f, 1.0f);
    c[ImGuiCol_TabSelectedOverline] = orange;
    c[ImGuiCol_NavCursor] = orange;
    c[ImGuiCol_Separator] = ImVec4(0.28f, 0.28f, 0.32f, 1.0f);
    c[ImGuiCol_TableRowBgAlt] = ImVec4(1.0f, 1.0f, 1.0f, 0.03f);
    g_base_style = st;
}

void restart_note(bool changed) {
    if (!changed || g_launcher) return;
    ImGui::SameLine();
    ImGui::TextColored(ImVec4(0.98f, 0.70f, 0.30f, 1.0f), "(vale ao reiniciar o jogo)");
}

void hint(const char *text) {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.62f, 0.66f, 1.0f));
    ImGui::TextWrapped("%s", text);
    ImGui::PopStyleColor();
}

bool begin_rows(const char *id) {
    if (!ImGui::BeginTable(id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) return false;
    ImGui::TableSetupColumn("nome", ImGuiTableColumnFlags_WidthStretch, 0.42f);
    ImGui::TableSetupColumn("valor", ImGuiTableColumnFlags_WidthStretch, 0.58f);
    return true;
}

void row(const char *label) {
    ImGui::TableNextRow();
    ImGui::TableSetColumnIndex(0);
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(label);
    ImGui::TableSetColumnIndex(1);
    ImGui::SetNextItemWidth(-FLT_MIN);
}

void tab_graphics() {
    if (begin_rows("##graficos")) {
        row("Resolu\xc3\xa7\xc3\xa3o interna");
        // altura da imagem do jogo: 448 linhas x escala; escolha a que passa da altura do seu monitor
        const char *scales[] = {"1x  -  448p (como no PS2)", "2x  -  896p (HD 720p)", "3x  -  1344p (Full HD 1080p)", "4x  -  1792p (2K / 1440p)", "5x  -  2240p (4K / 2160p)"};
        int s = g_cfg.scale - 1;
        if (ImGui::Combo("##escala", &s, scales, 5)) g_cfg.scale = s + 1;
        restart_note(g_cfg.scale != g_start_scale);

        {
            SDL_DisplayMode dm{};
            if (SDL_GetDesktopDisplayMode(display_index(), &dm) == 0 && dm.h > 0) {
                const int best = std::clamp((dm.h + 447) / 448, 1, 5);
                ImGui::TableNextRow();
                ImGui::TableSetColumnIndex(1);
                ImGui::TextDisabled("Seu monitor: %d x %d  ->  ideal: %dx", dm.w, dm.h, best);
            }
        }

        row("Texturas HD");
        if (!g_hd_available) {
            ImGui::BeginDisabled();
            bool off = false;
            ImGui::Checkbox("##hd", &off);
            ImGui::EndDisabled();
            ImGui::SameLine();
            ImGui::TextDisabled(g_pack_found ? "(reinicie o jogo para carregar)" : "(pacote n\xc3\xa3o encontrado)");
        } else if (ImGui::Checkbox("##hd", &g_cfg.hd)) {
            pn_hd::set_live(g_cfg.hd);
            g_step = 6;
        }
#ifdef _WIN32
        ImGui::SameLine();
        if (ImGui::Button("Escolher pasta...")) g_want_pack = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Mostre a pasta do pacote de texturas, j\xc3\xa1 extra\xc3\xad" "da");
#endif
        restart_note(g_cfg.pack != g_start_pack);

        row("Tela 16:9 (widescreen)");
        if (ImGui::Checkbox("##16x9", &g_cfg.widescreen)) {
            {
                std::lock_guard<std::mutex> lock(g_pending_mutex);
                g_pending_wide = true;
            }
            g_step = 6;
            fit_window_aspect();
        }

        row("Suaviza\xc3\xa7\xc3\xa3o de bordas");
        if (ImGui::Checkbox("##aa", &g_cfg.edge_aa)) apply_edge_aa();

        row("Ritmo do jogo");
        const char *rates[] = {"60 Hz  (mais fluido, ~20% mais r\xc3\xa1pido)", "50 Hz  (ritmo da vers\xc3\xa3o europeia)"};
        int r = g_cfg.hz60 ? 0 : 1;
        if (ImGui::Combo("##ritmo", &r, rates, 2)) g_cfg.hz60 = r == 0;
        restart_note(g_cfg.hz60 != g_start_hz60);

        row("Mostrar FPS na tela");
        ImGui::Checkbox("##fps", &g_cfg.show_fps);
        ImGui::EndTable();
    }
    if (!g_launcher && (g_cfg.scale != g_start_scale || g_cfg.hz60 != g_start_hz60 || g_cfg.pack != g_start_pack)) {
        ImGui::Spacing();
        if (ImGui::Button("  Reiniciar o jogo agora para aplicar  ")) ImGui::OpenPopup("Reiniciar o jogo?");
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Reiniciar o jogo?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted("O que n\xc3\xa3o foi salvo no memory card do jogo ser\xc3\xa1 perdido.");
        ImGui::Spacing();
        if (ImGui::Button("  Reiniciar  ")) {
            save();
            g_restart = true;
            SDL_Event quit{};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("  Cancelar  ")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::Spacing();
    hint("A tela 16:9 usa o patch de widescreen do ElHecht (comunidade do PCSX2): mostra mais cen\xc3\xa1rio dos lados, "
         "mas o HUD fica um pouco esticado. F4 liga/desliga as texturas HD durante o jogo. Texturas HD: pacote do yamijpg (GBAtemp).");
}

void tab_display() {
    const int displays = std::max(1, SDL_GetNumVideoDisplays());
    const int disp = display_index();
    if (begin_rows("##tela")) {
        row("Monitor");
        std::string current = std::to_string(disp + 1) + ": " + (SDL_GetDisplayName(disp) ? SDL_GetDisplayName(disp) : "monitor");
        if (ImGui::BeginCombo("##monitor", current.c_str())) {
            for (int i = 0; i < displays; ++i) {
                SDL_DisplayMode dm{};
                SDL_GetDesktopDisplayMode(i, &dm);
                const std::string name = std::to_string(i + 1) + ": " + (SDL_GetDisplayName(i) ? SDL_GetDisplayName(i) : "monitor") + "  (" +
                                         std::to_string(dm.w) + " x " + std::to_string(dm.h) + ")";
                if (ImGui::Selectable(name.c_str(), i == disp)) {
                    g_cfg.monitor = i;
                    apply_display(true);
                }
            }
            ImGui::EndCombo();
        }

        row("Modo de exibi\xc3\xa7\xc3\xa3o");
        const char *modes[] = {"Janela", "Tela cheia"};
        if (ImGui::Combo("##modo", &g_cfg.display_mode, modes, 2)) apply_display(true);

        row("Resolu\xc3\xa7\xc3\xa3o");
        SDL_DisplayMode desk{};
        SDL_GetDesktopDisplayMode(disp, &desk);
        if (g_cfg.display_mode == 0) {
            // tamanhos de janela que cabem no monitor, na proporcao da imagem
            std::vector<std::pair<int, int>> sizes;
            for (const int h : {480, 600, 720, 768, 864, 900, 960, 1080, 1200, 1440, 1600, 2160}) {
                const int w = g_cfg.widescreen ? h * 16 / 9 : h * 4 / 3;
                if (w <= desk.w && h <= desk.h - 40) sizes.emplace_back(w, h);
            }
            const std::string cur = std::to_string(g_cfg.window_w) + " x " + std::to_string(g_cfg.window_h);
            if (ImGui::BeginCombo("##janela", cur.c_str())) {
                for (const auto &[w, h] : sizes) {
                    const std::string name = std::to_string(w) + " x " + std::to_string(h);
                    if (ImGui::Selectable(name.c_str(), w == g_cfg.window_w && h == g_cfg.window_h)) {
                        g_cfg.window_w = w;
                        g_cfg.window_h = h;
                        apply_display(true);
                    }
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::Text("A do monitor: %d x %d", desk.w, desk.h);
        }

        row("Sincroniza\xc3\xa7\xc3\xa3o vertical (VSync)");
        if (ImGui::Checkbox("##vsync", &g_cfg.vsync)) apply_vsync();
        ImGui::EndTable();
    }
    ImGui::Spacing();
    hint("F11 alterna entre janela e tela cheia. Com VSync ligado a imagem n\xc3\xa3o rasga, mas pode ter um pouco mais de atraso.");
}

void tab_audio() {
    if (begin_rows("##audio")) {
        row("Volume geral");
        ImGui::SliderInt("##volume", &g_cfg.volume, 0, 100, "%d%%");

        row("Sem som (mudo)");
        ImGui::Checkbox("##mudo", &g_cfg.mute);

        row("Sa\xc3\xad" "da de \xc3\xa1udio");
        const std::string cur = g_cfg.audio_device.empty() ? std::string("Padr\xc3\xa3o do sistema") : g_cfg.audio_device;
        if (ImGui::BeginCombo("##saida", cur.c_str())) {
            if (ImGui::Selectable("Padr\xc3\xa3o do sistema", g_cfg.audio_device.empty())) {
                g_cfg.audio_device.clear();
                std::lock_guard<std::mutex> lock(g_pending_mutex);
                g_pending_audio = true;
            }
            for (int i = 0; i < SDL_GetNumAudioDevices(0); ++i) {
                const char *n = SDL_GetAudioDeviceName(i, 0);
                if (!n) continue;
                if (ImGui::Selectable(n, g_cfg.audio_device == n)) {
                    g_cfg.audio_device = n;
                    std::lock_guard<std::mutex> lock(g_pending_mutex);
                    g_pending_audio = true;
                }
            }
            ImGui::EndCombo();
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    if (!g_launcher) hint("O som do jogo fica pausado enquanto este menu est\xc3\xa1 aberto.");
}

void tab_controls() {
    if (ImGui::BeginTable("##opcoes_controle", 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX)) {
        ImGui::TableSetupColumn("nome", ImGuiTableColumnFlags_WidthStretch, 0.42f);
        ImGui::TableSetupColumn("valor", ImGuiTableColumnFlags_WidthStretch, 0.58f);
        row("Vibra\xc3\xa7\xc3\xa3o do controle");
        ImGui::Checkbox("##vibra", &g_cfg.vibration);
        row("Zona morta dos anal\xc3\xb3gicos");
        ImGui::SliderInt("##zona", &g_cfg.deadzone, 0, 40, "%d%%");
        row("Controles conectados");
        int found = 0;
        for (int i = 0; i < SDL_NumJoysticks(); ++i)
            if (SDL_IsGameController(i)) {
                if (found++) ImGui::TableSetColumnIndex(1);
                ImGui::AlignTextToFramePadding();
                ImGui::Text("Jogador %d: %s", found, SDL_GameControllerNameForIndex(i) ? SDL_GameControllerNameForIndex(i) : "controle");
            }
        if (!found) {
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("nenhum (usando o teclado)");
        }
        ImGui::EndTable();
    }
    ImGui::Spacing();
    hint("Clique (ou aperte X/A) num bot\xc3\xa3o da lista e depois aperte a tecla ou o bot\xc3\xa3o do controle que quer usar. Esc cancela.");
    const float table_h = ImGui::GetContentRegionAvail().y - ImGui::GetFrameHeightWithSpacing() * 1.2f;
    if (ImGui::BeginTable("##mapa", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_PadOuterX,
                          ImVec2(0, std::max(table_h, ImGui::GetFrameHeight() * 4)))) {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Comando do PS2", ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableSetupColumn("Teclado", ImGuiTableColumnFlags_WidthStretch, 0.30f);
        ImGui::TableSetupColumn("Controle", ImGuiTableColumnFlags_WidthStretch, 0.30f);
        ImGui::TableHeadersRow();
        for (const int a : kOrder) {
            ImGui::PushID(a);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(kNames[a]);
            ImGui::TableSetColumnIndex(1);
            const bool cap_key = g_capture == Capture::key && g_capture_action == a;
            if (ImGui::Button(cap_key ? "aperte uma tecla..." : key_label(g_cfg.key[a]).c_str(), ImVec2(-FLT_MIN, 0))) {
                g_capture = Capture::key;
                g_capture_action = a;
            }
            ImGui::TableSetColumnIndex(2);
            if (a < kPadActions) {
                const bool cap_pad = g_capture == Capture::pad && g_capture_action == a;
                if (ImGui::Button(cap_pad ? "aperte no controle..." : pad_label(g_cfg.pad[a]).c_str(), ImVec2(-FLT_MIN, 0))) {
                    g_capture = Capture::pad;
                    g_capture_action = a;
                }
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled(a < 20 ? "anal\xc3\xb3gico esquerdo" : "anal\xc3\xb3gico direito");
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (ImGui::Button("Restaurar controles padr\xc3\xa3o")) g_cfg.default_controls();
}

void draw_menu(float w, float h) {
    // fundo escurecido por cima do jogo
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), g_launcher ? IM_COL32(24, 20, 18, 255) : IM_COL32(0, 0, 0, 150));
    const float mw = std::min(w * 0.92f, std::max(h * 1.25f, 640.0f * g_scale)), mh = std::min(h * 0.9f, h * 0.86f);
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(mw, w * 0.96f), mh), ImGuiCond_Always);
    ImGui::Begin("##configuracoes", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings);
    if (g_font_bold) ImGui::PushFont(g_font_bold, 0.0f);
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.52f, 0.13f, 1.0f));
    ImGui::SetWindowFontScale(1.35f);
    ImGui::TextUnformatted("Configura\xc3\xa7\xc3\xb5" "es");
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopStyleColor();
    if (g_font_bold) ImGui::PopFont();
    ImGui::SameLine();
    ImGui::TextDisabled("  Projeto Amaterasu Naruto UN5  -  porte de f\xc3\xa3 para PC  -  " AMATERASU_VERSAO);
    ImGui::Separator();
    const float footer = ImGui::GetFrameHeightWithSpacing() + ImGui::GetStyle().ItemSpacing.y * 2;
    ImGui::BeginChild("##conteudo", ImVec2(0, -footer), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground);
    if (ImGui::BeginTabBar("##abas")) {
        if (ImGui::BeginTabItem("  Gr\xc3\xa1" "ficos  ")) {
            tab_graphics();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("  Tela  ")) {
            tab_display();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("  \xc3\x81udio  ")) {
            tab_audio();
            ImGui::EndTabItem();
        }
        if (ImGui::BeginTabItem("  Controles  ")) {
            tab_controls();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::EndChild();
    ImGui::Separator();
    if (g_launcher) {
        const float bw = ImGui::GetFontSize() * 9.0f;
        if (ImGui::Button("Salvar", ImVec2(bw, 0))) {
            save();
            toast("Configura\xc3\xa7\xc3\xb5" "es salvas", 2500);
        }
        ImGui::SameLine();
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.44f, 0.10f, 1.0f));
        if (ImGui::Button("Jogar agora", ImVec2(bw * 1.4f, 0))) g_play = true;
        ImGui::PopStyleColor();
        const float ew = ImGui::CalcTextSize("  Sair  ").x + ImGui::GetStyle().FramePadding.x * 2;
        ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ew);
        if (ImGui::Button("  Sair  ")) {
            SDL_Event quit{};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);
        }
        ImGui::End();
        return;
    }
    if (ImGui::Button("  Salvar e voltar ao jogo  ")) toggle();
    ImGui::SameLine();
    if (ImGui::Button("  Captura (F9)  ")) mark_problem();
    if (ImGui::IsItemHovered()) ImGui::SetTooltip("Salva a imagem do jogo na pasta capturas, para mostrar um defeito");
    const float quit_w = ImGui::CalcTextSize("  Sair do jogo  ").x + ImGui::GetStyle().FramePadding.x * 2;
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - quit_w);
    if (ImGui::Button("  Sair do jogo  ")) g_confirm_quit = true;
    if (g_confirm_quit) {
        ImGui::OpenPopup("Sair do jogo?");
        g_confirm_quit = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (ImGui::BeginPopupModal("Sair do jogo?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings)) {
        ImGui::TextUnformatted("O que n\xc3\xa3o foi salvo no memory card do jogo ser\xc3\xa1 perdido.");
        ImGui::Spacing();
        if (ImGui::Button("  Sair  ")) {
            save();
            SDL_Event quit{};
            quit.type = SDL_QUIT;
            SDL_PushEvent(&quit);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("  Cancelar  ") || ImGui::IsKeyPressed(ImGuiKey_Escape)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    // Bola / B fora de qualquer item ativo: volta ao jogo
    if (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) && !ImGui::IsAnyItemActive() && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup) && g_capture == Capture::none)
        toggle();
    ImGui::End();
}

void draw_corner(float w) {
    const Uint32 now = SDL_GetTicks();
    const bool show_toast = now < g_toast_until;
    if (!g_cfg.show_fps && !show_toast) return;
    ImGui::SetNextWindowPos(ImVec2(w - 12.0f * g_scale, 12.0f * g_scale), ImGuiCond_Always, ImVec2(1.0f, 0.0f));
    ImGui::SetNextWindowBgAlpha(0.55f);
    ImGui::Begin("##canto", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings |
                                         ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    if (g_cfg.show_fps) ImGui::Text("%.0f fps", ImGui::GetIO().Framerate);
    if (show_toast) ImGui::TextUnformatted(g_toast.c_str());
    ImGui::End();
}

bool overlay_wants() { return g_imgui && (g_open.load() || g_cfg.show_fps || SDL_GetTicks() < g_toast_until); }

void overlay_draw(WGPUDevice device, WGPUQueue, WGPUTextureFormat format, WGPURenderPassEncoder pass, std::uint32_t width, std::uint32_t height) {
    if (!g_imgui_gpu) {
        ImGui_ImplWGPU_InitInfo info;
        info.Device = device;
        info.NumFramesInFlight = 3;
        info.RenderTargetFormat = format;
        info.DepthStencilFormat = WGPUTextureFormat_Undefined;
        if (!ImGui_ImplWGPU_Init(&info)) {
            g_imgui = false;
            return;
        }
        g_imgui_gpu = true;
    }
    const float scale = std::clamp(static_cast<float>(height) / 720.0f, 0.75f, 3.0f);
    if (std::fabs(scale - g_scale) > 0.01f) {
        g_scale = scale;
        setup_style(scale);
    }
    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    if (g_open.load()) draw_menu(static_cast<float>(width), static_cast<float>(height));
    if (g_open.load() && !g_launcher && !ImGui::IsAnyItemActive()) save();  // grava assim que a opcao muda
    draw_corner(static_cast<float>(width));
    ImGui::Render();
    ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), pass);
}

}  // namespace

void attach_gpu(SDL_Window *window) {
    g_window = window;
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    make_base_style();
    const char *windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    std::error_code ec;
    if (std::filesystem::exists(fonts + "segoeui.ttf", ec)) g_font = io.Fonts->AddFontFromFileTTF((fonts + "segoeui.ttf").c_str(), 20.0f);
    if (std::filesystem::exists(fonts + "segoeuib.ttf", ec)) g_font_bold = io.Fonts->AddFontFromFileTTF((fonts + "segoeuib.ttf").c_str(), 20.0f);
    if (!g_font) g_font = io.Fonts->AddFontDefault();
    io.FontDefault = g_font;
    if (!ImGui_ImplSDL2_InitForOther(window)) return;
    g_imgui = true;
    ps2::gs::gpu::set_overlay(overlay_wants, overlay_draw);
    apply_vsync();
    toast("F1: configura\xc3\xa7\xc3\xb5" "es (gr\xc3\xa1" "ficos, tela, \xc3\xa1udio, controles)", 7000);
}

bool process_event(const SDL_Event &e) {
    // captura de tecla / botao para o mapeamento
    if (g_capture != Capture::none) {
        if (e.type == SDL_KEYDOWN && !e.key.repeat) {
            if (e.key.keysym.scancode == SDL_SCANCODE_ESCAPE) g_capture = Capture::none;
            else if (g_capture == Capture::key) {
                g_cfg.key[g_capture_action] = static_cast<int>(e.key.keysym.scancode);
                g_capture = Capture::none;
            }
            return true;
        }
        if (g_capture == Capture::pad && e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button != SDL_CONTROLLER_BUTTON_GUIDE) {
            g_cfg.pad[g_capture_action] = e.cbutton.button;
            g_capture = Capture::none;
            return true;
        }
        if (g_capture == Capture::pad && e.type == SDL_CONTROLLERAXISMOTION && e.caxis.value > 20000 &&
            (e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT || e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERRIGHT)) {
            g_cfg.pad[g_capture_action] = e.caxis.axis == SDL_CONTROLLER_AXIS_TRIGGERLEFT ? kPadLT : kPadRT;
            g_capture = Capture::none;
            return true;
        }
        if (e.type == SDL_KEYUP || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERAXISMOTION) return true;
    }
    if (e.type == SDL_KEYDOWN && !e.key.repeat) {
        const SDL_Scancode sc = e.key.keysym.scancode;
        if (sc == SDL_SCANCODE_F1 || (sc == SDL_SCANCODE_ESCAPE && !(g_open && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)))) {
            if (g_imgui) toggle();
            return true;
        }
        if (sc == SDL_SCANCODE_F9) {
            mark_problem();
            return true;
        }
        if (sc == SDL_SCANCODE_F4 && g_hd_available) {
            g_cfg.hd = !g_cfg.hd;
            pn_hd::set_live(g_cfg.hd);
            toast(g_cfg.hd ? "Texturas HD: ligadas" : "Texturas HD: desligadas");
            save();
            return true;
        }
        if (sc == SDL_SCANCODE_F11) {
            g_cfg.display_mode = g_cfg.display_mode == 0 ? 1 : 0;
            apply_display(true);
            save();
            return true;
        }
    }
    if (e.type == SDL_CONTROLLERBUTTONDOWN && (e.cbutton.button == SDL_CONTROLLER_BUTTON_GUIDE || e.cbutton.button == SDL_CONTROLLER_BUTTON_TOUCHPAD)) {
        if (g_imgui) toggle();
        return true;
    }
    if (!g_imgui) return false;
    if (g_open.load()) {
        ImGui_ImplSDL2_ProcessEvent(&e);
        switch (e.type) {
        case SDL_KEYDOWN: case SDL_KEYUP: case SDL_TEXTINPUT: case SDL_MOUSEMOTION: case SDL_MOUSEBUTTONDOWN: case SDL_MOUSEBUTTONUP:
        case SDL_MOUSEWHEEL: case SDL_CONTROLLERBUTTONDOWN: case SDL_CONTROLLERBUTTONUP: case SDL_CONTROLLERAXISMOTION:
            return true;
        default: return false;
        }
    }
    // menu fechado: so eventos de janela/foco para o ImGui (sem acumular teclas)
    if (e.type == SDL_WINDOWEVENT) ImGui_ImplSDL2_ProcessEvent(&e);
    return false;
}

// redesenha o ultimo quadro com o menu enquanto o jogo esta pausado (~60 vezes por segundo)
void redraw_if_paused() {
    if (!g_open.load()) return;
    const Uint32 now = SDL_GetTicks();
    if (now - g_last_again < 16) return;
    g_last_again = now;
    ps2::gs::present_again();
}

}  // namespace pn_menu
