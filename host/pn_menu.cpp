// [Projeto N] Menu de configuracoes dentro do jogo. Ver pn_menu.hpp.
#include "pn_menu.hpp"
#include "pn_capitulo.hpp"
#include "pn_heroes.hpp"
#include "pn_dialogo.hpp"
#include "pn_controle.hpp"
#include "pn_ui.hpp"
#include "versao.hpp"
#include "pn_desempenho.hpp"
#include "pn_rede.hpp"
#include "../runtime/src/gs/gpu/pn_visual.hpp"

#include "ps2/pn_clima.hpp"
#include "pn_ritmo.hpp"
#include "ps2/pn_modelo.hpp"
#include "ps2/pn_roupa.hpp"
#include "ps2/salvar.hpp"
#include "ps2/traducao.hpp"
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

#include <sys/stat.h>
#include <thread>
#include <ctime>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace pn_hd {
bool live();
void set_live(bool on);
void set_buttons(const std::string &map);
}
namespace ps2::gs {
bool present_again();
bool present_empty();
void pn_mark();
}
namespace ps2::gs::gpu {
void set_overlay(bool (*wants)(), void (*draw)(WGPUDevice, WGPUQueue, WGPUTextureFormat, WGPURenderPassEncoder, std::uint32_t, std::uint32_t));
void set_vsync(bool on);
void set_sharp_shadows(bool on);
void set_relief(bool on);
}

namespace ps2 { extern std::atomic<bool> g_story_ending; }
namespace ps2::ipu { bool playing(); }
namespace ps2::gs::hud {
void set_enabled(bool on);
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
bool g_first_time = false;      // sem escolha de qualidade ainda: vai pela placa de video
std::size_t g_phrases = 0;      // frases lidas de traducao/pt-br.txt
bool g_pack_found = false;
bool g_hd_available = false;  // pacote carregado nesta sessao (PN_TEX_HD)

SDL_Window *g_window = nullptr;
SDL_AudioDeviceID *g_audio = nullptr;
SDL_AudioSpec g_audio_want{};
std::atomic<bool> g_open{false};
bool g_imgui = false, g_imgui_gpu = false;
ImFont *g_font = nullptr, *g_font_bold = nullptr;
float g_scale = 0.0f;
Uint32 g_toast_until = 0;
std::string g_toast;
bool g_confirm_quit = false;
Uint32 g_last_again = 0, g_opened_at = 0;

// mudancas que mexem no jogo: feitas na thread do EE (pn_menu::on_ee_vblank)
std::mutex g_pending_mutex;
bool g_launcher = false, g_play = false;  // tela inicial, antes de o jogo comecar
std::atomic<int> g_step{0};       // quadros que o jogo roda com o menu aberto, para mostrar a mudanca
bool g_pending_wide = false, g_pending_audio = false;

enum class Capture { none, key, pad };
Capture g_capture = Capture::none;
int g_capture_action = -1;

const char *const kIniNames[kActions] = {"select", "l3", "r3", "start", "cima", "direita", "baixo", "esquerda",
                                         "l2", "r2", "l1", "r1", "triangulo", "bola", "cruz", "quadrado",
                                         "aesq_esquerda", "aesq_direita", "aesq_cima", "aesq_baixo",
                                         "adir_esquerda", "adir_direita", "adir_cima", "adir_baixo",
                                         "avanco_rapido", "salvar_estado", "carregar_estado"};
// Idioma do menu: 0 = o do Windows, 1 = portugues, 2 = ingles
bool english() {
    static const bool system_pt = [] {
        bool pt = false;
#ifdef _WIN32
        pt = PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_PORTUGUESE;
#else
        if (SDL_Locale *list = SDL_GetPreferredLocales()) {
            pt = list[0].language && std::strncmp(list[0].language, "pt", 2) == 0;
            SDL_free(list);
        }
#endif
        return pt;
    }();
    return g_cfg.language == 2 || (g_cfg.language == 0 && !system_pt);
}
const char *T(const char *pt, const char *en) { return english() ? en : pt; }

const char *action_name(int a) {
    static const char *const pt[kActions] = {"Select", "L3", "R3", "Start", "Direcional cima", "Direcional direita", "Direcional baixo", "Direcional esquerda",
                                             "L2", "R2", "L1", "R1", "Triângulo", "Bola", "Cruz (X)", "Quadrado",
                                             "Analógico esq. - esquerda", "Analógico esq. - direita", "Analógico esq. - cima", "Analógico esq. - baixo",
                                             "Analógico dir. - esquerda", "Analógico dir. - direita", "Analógico dir. - cima", "Analógico dir. - baixo",
                                             "Avanço rápido (segurar)", "Salvar neste ponto", "Carregar o ponto salvo"};
    static const char *const en[kActions] = {"Select", "L3", "R3", "Start", "D-pad up", "D-pad right", "D-pad down", "D-pad left",
                                             "L2", "R2", "L1", "R1", "Triangle", "Circle", "Cross (X)", "Square",
                                             "Left stick - left", "Left stick - right", "Left stick - up", "Left stick - down",
                                             "Right stick - left", "Right stick - right", "Right stick - up", "Right stick - down",
                                             "Fast forward (hold)", "Save state", "Load state"};
    return english() ? en[a] : pt[a];
}
bool has_pad(int a) { return a < kPadActions || a >= kFast; }
// ordem na tela
const int kOrder[kActions] = {14, 13, 15, 12, 10, 11, 8, 9, 1, 2, 3, 0, 4, 6, 7, 5, 16, 17, 18, 19, 20, 21, 22, 23, kFast, kSaveState, kLoadState};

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
    case SDL_CONTROLLER_BUTTON_A: return ps ? T("X (Cruz)", "X (Cross)") : "A";
    case SDL_CONTROLLER_BUTTON_B: return ps ? T("Bola", "Circle") : "B";
    case SDL_CONTROLLER_BUTTON_X: return ps ? T("Quadrado", "Square") : "X";
    case SDL_CONTROLLER_BUTTON_Y: return ps ? T("Triângulo", "Triangle") : "Y";
    case SDL_CONTROLLER_BUTTON_BACK: return ps ? "Create / Share" : "View";
    case SDL_CONTROLLER_BUTTON_GUIDE: return ps ? "PS" : "Guide";
    case SDL_CONTROLLER_BUTTON_START: return ps ? "Options" : "Menu";
    case SDL_CONTROLLER_BUTTON_LEFTSTICK: return ps ? "L3" : "LS";
    case SDL_CONTROLLER_BUTTON_RIGHTSTICK: return ps ? "R3" : "RS";
    case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return ps ? "L1" : "LB";
    case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return ps ? "R1" : "RB";
    case SDL_CONTROLLER_BUTTON_DPAD_UP: return T("Direcional cima", "D-pad up");
    case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return T("Direcional baixo", "D-pad down");
    case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return T("Direcional esquerda", "D-pad left");
    case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return T("Direcional direita", "D-pad right");
    case SDL_CONTROLLER_BUTTON_TOUCHPAD: return "Touchpad";
    case SDL_CONTROLLER_BUTTON_MISC1: return ps ? T("Microfone", "Mic") : "Share";
    default: return pad_ini_name(src);
    }
}

std::string key_label(int sc) {
    if (sc <= 0) return "-";
    switch (sc) {
    case SDL_SCANCODE_RETURN: return "Enter";
    case SDL_SCANCODE_UP: return T("Seta cima", "Up arrow");
    case SDL_SCANCODE_DOWN: return T("Seta baixo", "Down arrow");
    case SDL_SCANCODE_LEFT: return T("Seta esquerda", "Left arrow");
    case SDL_SCANCODE_RIGHT: return T("Seta direita", "Right arrow");
    case SDL_SCANCODE_SPACE: return T("Espaço", "Space");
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
    if (pn_heroes::active()) {  // no Heroes 3 so ha a imagem para guardar
        std::error_code ec;
        std::filesystem::create_directories("capturas", ec);
        const std::string name = "capturas/heroes3_" + std::to_string(static_cast<long long>(std::time(nullptr))) + ".bmp";
        toast(pn_heroes::photo(name) ? T("Foto do Heroes 3 salva na pasta capturas", "Heroes 3 picture saved in the \"capturas\" folder") : T("Não consegui salvar a foto", "Could not save the picture"), 3000);
        return;
    }
    std::fprintf(stderr, "[pn-marca] marcado pelo jogador (F9/menu)\n");
    std::fflush(stderr);
    ps2::gs::pn_mark();
    // estado completo do jogo (sempre o mesmo arquivo), para rodar de novo a cena do defeito
    std::error_code ec;
    std::filesystem::create_directories("capturas", ec);
    ps2::request_state_operation(false, "capturas/estado.bin", nullptr);
    toast(T("Captura salva na pasta capturas (e marcada no log)", "Screenshot saved in the \"capturas\" folder (and marked in the log)"), 3000);
    if (g_open.load()) ps2::gs::present_again();
}

// ---------------- salvar em qualquer ponto ----------------

std::atomic<int> g_state_result{0};  // 1 = salvou, 2 = nao salvou, 3 = carregou, 4 = nao carregou (vem da thread do jogo)
std::string slot_path(int slot) { return "estados/espaco" + std::to_string(slot) + ".sav"; }

std::string file_time(const std::string &path) {
    struct stat st {};
    if (stat(path.c_str(), &st) != 0) return {};
    const std::time_t t = st.st_mtime;
    char text[64];
    std::strftime(text, sizeof text, english() ? "%Y-%m-%d  %H:%M" : "%d/%m/%Y  %H:%M", std::localtime(&t));
    return text;
}

void state_done(bool loading, bool ok) { g_state_result.store(loading ? (ok ? 3 : 4) : (ok ? 1 : 2)); }

void state_op(bool loading, const std::string &path) {
    if (loading && file_time(path).empty()) {
        toast(T("Este espaço está vazio", "This slot is empty"));
        return;
    }
    if (ps2::request_state_operation(loading, path.c_str(), state_done) && g_open.load()) g_step = 3;  // com o menu aberto o jogo esta parado
}

void state_messages() {
    const int r = g_state_result.exchange(0);
    if (!r) return;
    const std::string slot = std::to_string(g_cfg.slot);
    if (r == 1) toast(T("Ponto salvo no espaço ", "State saved in slot ") + slot);
    if (r == 2) toast(T("Não foi possível salvar o ponto", "Could not save the state"), 4000);
    if (r == 3) toast(T("Ponto carregado", "State loaded"));
    if (r == 4) toast(T("Este ponto não pode ser carregado (arquivo estragado ou de outra versão)", "This state cannot be loaded (damaged or from another version)"), 5000);
}

// ---------------- copias do save ----------------

constexpr int kCopies = 10;
const char *const kCopyDir = "save/copias";
std::mutex g_copy_mutex;
std::vector<std::string> g_copies;  // da mais nova para a mais antiga
std::atomic<bool> g_copies_stale{true};
bool g_pending_card = false;

std::vector<std::string> list_copies() {
    std::vector<std::string> v;
    std::error_code ec;
    for (std::filesystem::directory_iterator it(kCopyDir, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string n = it->path().filename().string();
        if (n.size() == 27 && n.compare(0, 4, "un5_") == 0 && n.compare(23, 4, ".ps2") == 0) v.push_back(n);
    }
    std::sort(v.rbegin(), v.rend());
    return v;
}

void copy_card() {
    std::lock_guard<std::mutex> lock(g_copy_mutex);
    std::error_code ec;
    if (!std::filesystem::exists(g_cfg.memcard, ec)) return;
    std::filesystem::create_directories(kCopyDir, ec);
    const std::time_t t = std::time(nullptr);
    char name[64];
    std::strftime(name, sizeof name, "un5_%Y-%m-%d_%H-%M-%S.ps2", std::localtime(&t));
    std::filesystem::copy_file(g_cfg.memcard, std::string(kCopyDir) + "/" + name, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec) std::fprintf(stderr, "[pn] copia do save falhou: %s\n", ec.message().c_str());
    const auto all = list_copies();
    for (std::size_t i = kCopies; i < all.size(); ++i) std::filesystem::remove(std::string(kCopyDir) + "/" + all[i], ec);
    g_copies_stale = true;
}

std::atomic<bool> g_card_saved{false};
void card_saved() {  // chamado pela thread do jogo logo depois de gravar o cartao
    g_card_saved = true;
    if (g_cfg.backup) std::thread(copy_card).detach();
}

void restore_copy(const std::string &name) {
    copy_card();  // o save atual tambem fica guardado
    std::error_code ec;
    {
        std::lock_guard<std::mutex> lock(g_copy_mutex);
        const std::string temporary = g_cfg.memcard + ".novo";
        std::filesystem::copy_file(std::string(kCopyDir) + "/" + name, temporary, std::filesystem::copy_options::overwrite_existing, ec);
        if (!ec) std::filesystem::rename(temporary, g_cfg.memcard, ec);
    }
    if (ec) {
        toast(T("Não foi possível restaurar a cópia", "Could not restore the backup"), 4000);
        return;
    }
    if (!g_launcher) {
        std::lock_guard<std::mutex> lock(g_pending_mutex);
        g_pending_card = true;
    }
    toast(T("Save restaurado. Volte ao título e carregue o jogo.", "Save restored. Go back to the title screen and load the game."), 6000);
}

// ---------------- aplicar ----------------


// Trocar a janela ou o vsync mexe na superficie da GPU: nunca no meio do desenho do menu. Fica pedido e roda em run_deferred().
bool g_want_pack = false;       // escolher a pasta das texturas HD
bool g_want_display = false, g_want_resize = false, g_want_vsync = false;
std::atomic<bool> g_restart{false};

// nomes como 0123456789abcdef-00005a53.png (o hash da textura vem primeiro)
bool is_texture_pack(const std::string &dir) {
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

std::uint32_t video_bits(const Config &c) { return (c.edge_aa == 1 ? 1u : c.edge_aa == 2 ? 4u : 0u) | (c.fine_downscale ? 2u : 0u) | (static_cast<std::uint32_t>(c.crt) << 3); }
void apply_edge_aa() { ps2::set_video_options(video_bits(g_cfg)); }

void apply_look(const Config &c) {
    ps2::gs::gpu::Look l;
    l.brightness = static_cast<float>(c.brightness) * 0.004f;
    l.contrast = 1.0f + static_cast<float>(c.contrast) * 0.01f;
    l.saturation = 1.0f + static_cast<float>(c.saturation) * 0.015f;
    l.warmth = static_cast<float>(c.warmth) * 0.02f;
    l.video = c.video_sharp ? 0.8f : 0.0f;
    ps2::gs::gpu::set_look(l);
}
// Tudo o que muda na hora, sem reiniciar. Com o jogo parado no menu, quem chama deixa rodar alguns quadros (g_step).
// 120, 144 ou a taxa do monitor: os quadros do meio sao criados (gs/gpu/pn_quadros.cpp)
void apply_rate(int choice) {
    if (std::getenv("PN_QUADROS")) return;
    const int screen = pn_ritmo::refresh();
    ps2::gs::gpu::set_smooth(choice == 1 ? 120 : choice == 2 ? 144 : choice == 3 ? std::clamp(screen > 0 ? screen : 120, 60, 360) : 0);
}
void apply_picture(const Config &c) {
    ps2::set_video_options(video_bits(c));
    apply_look(c);
    const auto part = [](int v) { return static_cast<std::uint32_t>(v * 255 / 100); };
    ps2::gs::gpu::set_scene_effects(part(c.glow) | (part(c.corner) << 8) | (part(c.rim) << 16));
    ps2::gs::gpu::set_aniso(c.aniso);
    ps2::gs::gpu::set_sharp_shadows(c.sharp_shadows);
    pn_clima::set_options(c.climate, c.climate_light, c.climate_wind, c.climate_fights);
    pn_roupa::set_options(c.cloth, c.cloth_force);
    ps2::pn_modelo::set_level(c.model);
    ps2::pn_modelo::set_light(c.real_light);
    ps2::pn_modelo::set_material(c.material);
    pn_clima::set_rain(c.rain);
    pn_clima::set_grass(c.grass);
    pn_clima::set_water(c.water);
    pn_clima::set_golden(c.golden);
    apply_rate(c.screen_rate);
    ps2::gs::gpu::set_relief(c.relief);
    if (g_hd_available) pn_hd::set_live(c.hd);
}

// ---------------- qualidade: Leve, Equilibrado, Maximo ----------------

int screen_scale() {
    SDL_DisplayMode dm{};
    return SDL_GetDesktopDisplayMode(std::clamp(g_cfg.monitor, 0, std::max(0, SDL_GetNumVideoDisplays() - 1)), &dm) == 0 && dm.h > 0 ? std::clamp((dm.h + 447) / 448, 1, 5) : 3;
}
void preset(Config &c, int level) {  // o visual melhorado e as cores sao gosto de cada um: so o Leve desliga
    c.scale = level == 0 ? 1 : level == 1 ? 2 : std::max(3, screen_scale());
    c.edge_aa = level;
    c.fine_downscale = level > 0;
    c.sharp_shadows = level > 0;
    c.aniso = level > 0;
    if (level == 0) c.glow = c.corner = c.rim = 0, c.crt = 0;
}
int preset_of(const Config &c) {
    for (int i = 0; i < 3; ++i) {
        Config t = c;
        preset(t, i);
        if (t.scale == c.scale && t.edge_aa == c.edge_aa && t.fine_downscale == c.fine_downscale && t.sharp_shadows == c.sharp_shadows && t.aniso == c.aniso && t.glow == c.glow && t.corner == c.corner && t.rim == c.rim) return i;
    }
    return -1;
}
double target_fps() { return g_start_hz60 ? 60.0 / 1.001 : 50.0; }

// O jogo esta pesado: desliga o que custa mais, uma coisa por vez (so com "Ajuste automatico" ligado)
void tune() {
    static Uint32 at = 0;
    static bool told = false;
    const Uint32 now = SDL_GetTicks();
    if (now - at < 1000) return;
    at = now;
    if (g_cfg.screen_rate == 3) apply_rate(3);  // a janela pode ter ido para outro monitor
    if (g_launcher || paused() || fast_speed() > 1 || !pn_desempenho::struggling(target_fps())) return;
    const char *what = nullptr;
    if (g_cfg.auto_tune) {
        if (!g_cfg.relief) {  // o mais barato primeiro: nao tira nenhum efeito
            g_cfg.relief = true;
            ps2::gs::gpu::set_relief(true);
            save();
            pn_desempenho::reset();
            toast(T("O jogo estava pesado: liguei \"Segurar os 60 quadros\"", "The game was running slowly: turned on \"Hold 60 fps\""), 6000);
            return;
        }
        if (g_cfg.screen_rate) g_cfg.screen_rate = 0, what = T("os quadros extras (voltou para 60)", "the extra frames (back to 60)");
        else if (g_cfg.climate && g_cfg.grass && pn_clima::showing()) g_cfg.grass = false, what = T("a grama 3D", "the 3D grass");
        else if (g_cfg.climate && g_cfg.water && pn_clima::showing()) g_cfg.water = false, what = T("a água espelhada", "the mirror water");
        else if (g_cfg.model > 1) g_cfg.model = 1, what = T("os personagens arredondados", "the rounder characters");
        else if (g_cfg.climate && pn_clima::showing()) g_cfg.climate = false, what = T("o clima dos cenários", "the scenery weather");
        else if (g_cfg.glow || g_cfg.corner || g_cfg.rim) g_cfg.glow = g_cfg.corner = g_cfg.rim = 0, what = T("o visual melhorado", "the enhanced visuals");
        else if (g_cfg.edge_aa == 2) g_cfg.edge_aa = 1, what = T("o SMAA (ficou a suavização rápida)", "SMAA (fast smoothing is on)");
        else if (g_cfg.aniso) g_cfg.aniso = false, what = T("o chão nítido", "sharp floors");
        else if (g_cfg.sharp_shadows || g_cfg.fine_downscale || g_cfg.edge_aa) g_cfg.sharp_shadows = g_cfg.fine_downscale = false, g_cfg.edge_aa = 0, what = T("a suavização e as sombras definidas", "smoothing and sharp shadows");
    }
    if (what) {
        apply_picture(g_cfg);
        save();
        pn_desempenho::reset();
        toast(std::string(T("O jogo estava pesado: desliguei ", "The game was running slowly: turned off ")) + what, 6000);
    } else if (!told && preset_of(g_cfg) != 0) {
        told = true;
        toast(T("O jogo está pesado neste PC. Em F1 > Desempenho, escolha Leve.", "The game is running slowly on this PC. In F1 > Performance, choose Light."), 9000);
    }
}

// ---------------- antes e depois ----------------
// Guarda o momento, roda alguns quadros com a opcao desligada e guarda a imagem; volta ao mesmo momento e roda com ela ligada.
enum Item { kAll, kHd, kFloor, kSmooth, kShadow, kGlow, kCorner, kRim, kColor, kItems };
struct Compare {
    bool on = false;
    int phase = 0, item = kAll;
    float split = 0.5f;
    Uint32 since = 0;
    bool file = false;
} g_cmp;
std::atomic<int> g_cmp_result{0};
const char *const kCmpState = "estados/comparar.sav";

Config compare_side(int item, bool after) {
    Config c = g_cfg;
    const bool all = item == kAll;
    const auto pick = [&](auto &value, auto off, auto on) { value = after ? on : off; };
    if (item == kHd) pick(c.hd, false, true);
    if (item == kFloor) pick(c.aniso, false, true);
    if (item == kSmooth) pick(c.edge_aa, 0, g_cfg.edge_aa ? g_cfg.edge_aa : 2);
    if (item == kShadow) pick(c.sharp_shadows, false, true);
    if (item == kGlow) pick(c.glow, 0, g_cfg.glow ? g_cfg.glow : 60);
    if (item == kCorner) pick(c.corner, 0, g_cfg.corner ? g_cfg.corner : 50);
    if (item == kRim) pick(c.rim, 0, g_cfg.rim ? g_cfg.rim : 60);
    const bool plain = !g_cfg.brightness && !g_cfg.contrast && !g_cfg.saturation && !g_cfg.warmth;
    if (item == kColor && after && plain) c.contrast = 8, c.saturation = 12;
    if (item == kColor && !after) c.brightness = c.contrast = c.saturation = c.warmth = 0;
    if (all && !after) {
        c.hd = c.aniso = c.sharp_shadows = false;
        c.glow = c.corner = c.rim = c.edge_aa = c.crt = 0;
    }
    return c;
}
void compare_done(bool loading, bool ok) { g_cmp_result = ok ? 1 : (loading ? 3 : 2); }
void compare_go(int phase) { g_cmp.phase = phase; g_cmp.since = SDL_GetTicks(); }
void compare_start(int item) {
    ps2::gs::gpu::set_split(-1.0f);
    g_cmp.item = item;
    const bool first = !g_cmp.on;
    g_cmp.on = true;
    compare_go(first ? 1 : 3);
}
void compare_stop(const char *why = nullptr) {
    g_cmp.on = false;
    g_cmp.phase = 0;
    ps2::gs::gpu::set_split(-1.0f);
    apply_picture(g_cfg);
    g_step = 6;
    if (why) toast(why, 4000);
}
void compare_cleanup() {  // o ponto guardado ocupa uns 50 MB: so vale enquanto a comparacao esta aberta
    if (g_cmp.on || !g_cmp.file) return;
    std::error_code ec;
    if (std::filesystem::remove(kCmpState, ec) || !ec) g_cmp.file = false;
}
void compare_run() {
    if (!g_cmp.on) return;
    if (!g_open.load()) { compare_stop(); return; }
    const Uint32 now = SDL_GetTicks(), waited = now - g_cmp.since;
    const auto request = [&](bool loading, int next) {
        g_cmp_result = 0;
        if (!ps2::request_state_operation(loading, kCmpState, compare_done)) return;
        g_step = 3;
        compare_go(next);
    };
    const auto rendered = [&] { return g_step.load() <= 0 && waited > 150; };
    switch (g_cmp.phase) {
    case 1: { std::error_code ec; std::filesystem::create_directories("estados", ec); g_cmp.file = true; request(false, 2); break; }
    case 2: if (const int r = g_cmp_result.load()) { if (r == 1) compare_go(3); else compare_stop(T("Não consegui guardar este momento para comparar", "Could not keep this moment to compare")); } break;
    case 3: if (rendered()) request(true, 4); break;
    case 4: if (g_cmp_result.load() && rendered()) { apply_picture(compare_side(g_cmp.item, false)); g_step = 10; compare_go(5); } break;
    case 5: if (rendered() && waited > 400) { ps2::gs::gpu::keep_before(); compare_go(6); } break;
    case 6: if (ps2::gs::gpu::before_ready()) request(true, 7); break;
    case 7: if (g_cmp_result.load() && rendered()) { apply_picture(compare_side(g_cmp.item, true)); g_step = 10; compare_go(8); } break;
    case 8: if (rendered() && waited > 400) compare_go(9); break;
    default: {
        const Config b = compare_side(g_cmp.item, false);
        std::uint32_t bits = video_bits(b);
        if (bits & 4u) bits = (bits & ~4u) | 1u;  // o SMAA so existe para a imagem de agora; a rapida e quase igual
        if (g_cmp.item != kColor && g_cmp.item != kAll) bits |= 256u;
        ps2::gs::gpu::set_split(g_cmp.split, bits);
        break;
    }
    }
    if (g_cmp.phase < 9 && waited > 15000) compare_stop(T("A comparação demorou demais e foi cancelada", "The comparison took too long and was cancelled"));
}

// ---------------- reiniciar no mesmo lugar ----------------
std::atomic<int> g_resume{0};  // 1 = pedido, 2 = guardou, 3 = nao deu
const char *const kResumeState = "estados/continuar.sav";
void restart_here() {
    std::error_code ec;
    std::filesystem::create_directories("estados", ec);
    g_resume = 1;
    if (g_launcher || pn_heroes::active() || !ps2::request_state_operation(false, kResumeState, [](bool, bool ok) { g_resume = ok ? 2 : 3; })) g_resume = 3;
    else g_step = 3;
}

// ---------------- fim da historia: convite para o Heroes 3 ----------------
bool g_invite = false;
void watch_ending() {
    static int phase = 0;
    static Uint32 at = 0;
    const Uint32 now = SDL_GetTicks();
    if (g_cfg.ending_seen || !pn_heroes::available() || pn_heroes::active()) return;
    if (static const bool test = std::getenv("PN_FIM") != nullptr; test && !phase) ps2::g_story_ending = true;
    if (phase == 0 && ps2::g_story_ending.load() && ps2::ipu::playing()) phase = 1, at = now, g_card_saved = false;
    if (phase == 1 && !ps2::ipu::playing() && !paused()) {
        if (now - at < 3000) { phase = 0; ps2::g_story_ending = false; return; }  // so passou por ele
        phase = 2, at = now;
    }
    // depois dos creditos o jogo pede para salvar: o convite espera o save (ou um minuto)
    if (phase == 2 && !paused() && ((g_card_saved.load() && now - at > 6000) || now - at > 60000)) {
        phase = 3;
        g_cfg.ending_seen = true;
        g_invite = true;
        toggle();
    }
}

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
                                SDL_SCANCODE_4, SDL_SCANCODE_6, SDL_SCANCODE_8, SDL_SCANCODE_5,
                                SDL_SCANCODE_TAB, SDL_SCANCODE_F5, SDL_SCANCODE_F8};
    const int pads[kPadActions] = {SDL_CONTROLLER_BUTTON_BACK, SDL_CONTROLLER_BUTTON_LEFTSTICK, SDL_CONTROLLER_BUTTON_RIGHTSTICK, SDL_CONTROLLER_BUTTON_START,
                                   SDL_CONTROLLER_BUTTON_DPAD_UP, SDL_CONTROLLER_BUTTON_DPAD_RIGHT, SDL_CONTROLLER_BUTTON_DPAD_DOWN, SDL_CONTROLLER_BUTTON_DPAD_LEFT,
                                   kPadLT, kPadRT, SDL_CONTROLLER_BUTTON_LEFTSHOULDER, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER,
                                   SDL_CONTROLLER_BUTTON_Y, SDL_CONTROLLER_BUTTON_B, SDL_CONTROLLER_BUTTON_A, SDL_CONTROLLER_BUTTON_X};
    std::copy(std::begin(keys), std::end(keys), key);
    std::fill(std::begin(pad), std::end(pad), kPadNone);
    std::copy(std::begin(pads), std::end(pads), pad);
    vibration = true;
    deadzone = 10;
}

Config &cfg() { return g_cfg; }

void load() {
    std::ifstream f(config_path());
    g_first_time = true;
    if (!f) { g_cfg.ptbr = !english(); return; }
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
    if (!kv.count("textos_ptbr")) g_cfg.ptbr = !english();  // primeira vez: ligado no Windows em portugues
    flag("textos_ptbr", g_cfg.ptbr);
    flag("salvar_direto", g_cfg.direct_save);
    num("suavizacao", g_cfg.edge_aa, 0, 2);
    num("filtro_tv", g_cfg.crt, 0, 2);
    flag("sombras_definidas", g_cfg.sharp_shadows);
    flag("clima", g_cfg.climate);
    num("clima_luz", g_cfg.climate_light, 0, 100);
    num("clima_vento", g_cfg.climate_wind, 0, 100);
    flag("clima_lutas", g_cfg.climate_fights);
    flag("roupa", g_cfg.cloth);
    num("roupa_forca", g_cfg.cloth_force, 10, 100);
    num("personagens", g_cfg.model, 1, 3);
    flag("luz_realista", g_cfg.real_light);
    flag("materiais", g_cfg.material);
    num("chuva", g_cfg.rain, 0, 2);
    flag("grama", g_cfg.grass);
    flag("agua", g_cfg.water);
    flag("luz_dourada", g_cfg.golden);
    num("quadros_tela", g_cfg.screen_rate, 0, 3);
    flag("segurar_60", g_cfg.relief);
    flag("interface_proporcional", g_cfg.hud_ratio);
    num("botoes_na_tela", g_cfg.buttons, 0, 2);
    num("idioma", g_cfg.language, 0, 2);
    num("velocidade_avanco", g_cfg.fast_speed, 2, 5);
    flag("avanco_alterna", g_cfg.fast_toggle);
    num("espaco", g_cfg.slot, 1, kSlots);
    flag("copiar_save", g_cfg.backup);
    flag("reducao_fina", g_cfg.fine_downscale);
    flag("mostrar_fps", g_cfg.show_fps);
    flag("chao_nitido", g_cfg.aniso);
    num("brilho_golpes", g_cfg.glow, 0, 100);
    num("sombra_cantos", g_cfg.corner, 0, 100);
    num("luz_contorno", g_cfg.rim, 0, 100);
    num("cor_brilho", g_cfg.brightness, -50, 50);
    num("cor_contraste", g_cfg.contrast, -50, 50);
    num("cor_saturacao", g_cfg.saturation, -50, 50);
    num("cor_temperatura", g_cfg.warmth, -50, 50);
    flag("videos_nitidos", g_cfg.video_sharp);
    flag("ajuste_automatico", g_cfg.auto_tune);
    int tuned = 0;
    num("ajuste_versao", tuned, 0, 99);
    // a teste11 tinha um passo repetido que pesava em todas as cenas, e o ajuste automatico desligou efeitos por causa dele: volta tudo uma vez
    if (tuned < 13 && g_cfg.auto_tune) g_cfg.relief = true;  // zero engasgo: so age quando a cena nao cabe no tempo
    if (tuned < 12 && g_cfg.auto_tune) g_cfg.grass = g_cfg.water = g_cfg.relief = true, g_cfg.model = 3;
    num("tema", g_cfg.theme, 0, pn_ui::kThemeCount - 1);
    flag("discord", g_cfg.discord);
    flag("avisar_versao", g_cfg.news);
    flag("fim_visto", g_cfg.ending_seen);
    g_first_time = !kv.count("resolucao_interna");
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
        if (has_pad(i))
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
    f << "textos_ptbr=" << g_cfg.ptbr << "\n";
    f << "salvar_direto=" << g_cfg.direct_save << "\n";
    f << "suavizacao=" << g_cfg.edge_aa << "\n";
    f << "filtro_tv=" << g_cfg.crt << "\n";
    f << "sombras_definidas=" << g_cfg.sharp_shadows << "\n";
    f << "clima=" << g_cfg.climate << "\n";
    f << "clima_luz=" << g_cfg.climate_light << "\n";
    f << "clima_vento=" << g_cfg.climate_wind << "\n";
    f << "clima_lutas=" << g_cfg.climate_fights << "\n";
    f << "roupa=" << g_cfg.cloth << "\n";
    f << "roupa_forca=" << g_cfg.cloth_force << "\n";
    f << "personagens=" << g_cfg.model << "\n";
    f << "luz_realista=" << g_cfg.real_light << "\n";
    f << "materiais=" << g_cfg.material << "\n";
    f << "chuva=" << g_cfg.rain << "\n";
    f << "grama=" << g_cfg.grass << "\n";
    f << "agua=" << g_cfg.water << "\n";
    f << "luz_dourada=" << g_cfg.golden << "\n";
    f << "quadros_tela=" << g_cfg.screen_rate << "\n";
    f << "segurar_60=" << g_cfg.relief << "\n";
    f << "ajuste_versao=13\n";
    f << "interface_proporcional=" << g_cfg.hud_ratio << "\n";
    f << "botoes_na_tela=" << g_cfg.buttons << "\n";
    f << "idioma=" << g_cfg.language << "\n";
    f << "velocidade_avanco=" << g_cfg.fast_speed << "\n";
    f << "avanco_alterna=" << g_cfg.fast_toggle << "\n";
    f << "espaco=" << g_cfg.slot << "\n";
    f << "copiar_save=" << g_cfg.backup << "\n";
    f << "reducao_fina=" << g_cfg.fine_downscale << "\n";
    f << "mostrar_fps=" << g_cfg.show_fps << "\n";
    f << "chao_nitido=" << g_cfg.aniso << "\n";
    f << "brilho_golpes=" << g_cfg.glow << "\n";
    f << "sombra_cantos=" << g_cfg.corner << "\n";
    f << "luz_contorno=" << g_cfg.rim << "\n";
    f << "cor_brilho=" << g_cfg.brightness << "\n";
    f << "cor_contraste=" << g_cfg.contrast << "\n";
    f << "cor_saturacao=" << g_cfg.saturation << "\n";
    f << "cor_temperatura=" << g_cfg.warmth << "\n";
    f << "videos_nitidos=" << g_cfg.video_sharp << "\n";
    f << "ajuste_automatico=" << g_cfg.auto_tune << "\n";
    f << "tema=" << g_cfg.theme << "\n";
    f << "discord=" << g_cfg.discord << "\n";
    f << "avisar_versao=" << g_cfg.news << "\n";
    f << "fim_visto=" << g_cfg.ending_seen << "\n";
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
        toast(T("Não foi possível salvar o config.ini", "Could not save config.ini"), 4000);
    }
}

// Janela do Windows para mostrar onde esta o pacote. So aceita uma pasta que tenha texturas com nome do PCSX2.
void choose_pack() {
    pn_dialogo::folder(g_window, english() ? L"HD texture pack folder (already extracted)" : L"Pasta do pacote de texturas HD (j\u00e1 extra\u00edda)", [](const std::filesystem::path &p) {
        if (p.empty()) return;
        std::string path;
        try { path = p.string(); } catch (const std::exception &) {}  // nome com letras fora da pagina de codigo do Windows
        if (path.empty() || !is_texture_pack(path)) {
            toast(T("Essa pasta não tem texturas no formato do PCSX2", "That folder has no textures in the PCSX2 format"), 5000);
            return;
        }
        g_cfg.pack = path;
        g_cfg.hd = true;
        g_pack_found = true;
        save();
        toast(T("Texturas HD escolhidas", "HD textures selected"), 4000);
    });
}

void run_deferred() {
    state_messages();
    compare_run();
    compare_cleanup();
    tune();
    watch_ending();
    if (const int r = g_resume.load(); r > 1) {
        g_resume = 0;
        if (r == 2) set_env("AMATERASU_CONTINUAR", kResumeState);
        save();
        g_restart = true;
        SDL_Event quit{};
        quit.type = SDL_QUIT;
        SDL_PushEvent(&quit);
    }
    if (static Uint32 at = 0; SDL_GetTicks() - at > 2000) {
        at = SDL_GetTicks();
        pn_rede::discord(g_cfg.discord, pn_heroes::active() ? "Ultimate Ninja Heroes 3" : "Ultimate Ninja 5",
                         g_launcher || g_open.load() ? T("No menu", "In the menu") : pn_heroes::active() ? T("Na expansão da história", "In the story expansion") : T("Jogando no PC", "Playing on PC"));
    }
    if (static bool told = false; !told && !g_launcher) {
        if (const std::string v = pn_rede::newer_version(); !v.empty()) {
            told = true;
            toast(std::string(T("Saiu a versão ", "Version ")) + v + T(" do Amaterasu. Veja em F1.", " of Amaterasu is out. See F1."), 7000);
        }
    }
    if (g_want_pack) {
        g_want_pack = false;
        choose_pack();
    }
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
    toast(T("F1: configurações", "F1: settings"), 5000);
    return false;
}

void apply_startup(bool rate_from_args, bool patches_from_args) {
    g_start_scale = g_cfg.scale;
    g_start_hz60 = g_cfg.hz60;
    std::error_code ec;
    g_pack_found = std::filesystem::is_directory(g_cfg.pack, ec);
    g_start_pack = g_cfg.pack;
    if (g_first_time && !std::getenv("PS2_SCALE")) set_env("PN_AUTO", "1");  // a placa decide (attach_gpu le o resultado)
    else if (!std::getenv("PS2_SCALE")) set_env("PS2_SCALE", std::to_string(g_cfg.scale));
    else g_start_scale = g_cfg.scale = std::clamp(std::atoi(std::getenv("PS2_SCALE")), 1, 5);
    if (const char *hd = std::getenv("PN_TEX_HD"); hd && *hd) {
        g_hd_available = true;  // veio do .bat: fica ligado
    } else if (g_pack_found) {
        set_env("PN_TEX_HD", g_cfg.pack);
        g_hd_available = true;
        pn_hd::set_live(g_cfg.hd);
    }
    g_phrases = ps2::traducao::load("traducao/pt-br.txt");
    if (std::filesystem::exists("traducao/anotar.txt", ec)) ps2::traducao::collect_missing("traducao/faltando.txt");
    ps2::traducao::set_enabled(g_phrases && g_cfg.ptbr);
    ps2::salvar::set_enabled(g_cfg.direct_save);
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
    apply_picture(g_cfg);
    ps2::gs::hud::set_enabled(g_cfg.hud_ratio);
    if (g_cfg.news) pn_rede::check_version();
    ps2::g_options.on_memcard_saved = card_saved;
    if (g_cfg.backup && list_copies().empty()) copy_card();
}

// ---------------- janela e audio ----------------

void place_window(SDL_Window *window) {
    g_window = window;
    SDL_DisplayMode dm{};
    if (SDL_GetDesktopDisplayMode(display_index(), &dm) == 0) ps2::gs::gpu::set_screen_lines(dm.h);
    do_apply_display(true);
}

SDL_AudioDeviceID open_audio(const SDL_AudioSpec &want, SDL_AudioSpec &have) {
    g_audio_want = want;
    SDL_AudioDeviceID d = 0;
    if (!g_cfg.audio_device.empty()) d = SDL_OpenAudioDevice(g_cfg.audio_device.c_str(), 0, &want, &have, 0);
    if (!d) d = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    return d;
}

bool in_english() { return english(); }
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

namespace {
bool pad_down(SDL_GameController *pad, int src) {
    if (!pad || src == kPadNone) return false;
    if (src == kPadLT || src == kPadRT) return SDL_GameControllerGetAxis(pad, src == kPadLT ? SDL_CONTROLLER_AXIS_TRIGGERLEFT : SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 8000;
    return src >= 0 && src < SDL_CONTROLLER_BUTTON_MAX && SDL_GameControllerGetButton(pad, static_cast<SDL_GameControllerButton>(src));
}
std::atomic<bool> g_fast{false};
}

// Botoes na tela: o simbolo de cada acao vira a letra do botao do controle de Xbox que a faz (segue o mapeamento)
void update_buttons(SDL_GameController *pad) {
    static int seen = 0;  // ultimo controle ligado: 0 nenhum, 1 PlayStation, 2 Xbox e parecidos
    if (pad) {
        const SDL_GameControllerType t = SDL_GameControllerGetType(pad);
        seen = t == SDL_CONTROLLER_TYPE_PS3 || t == SDL_CONTROLLER_TYPE_PS4 || t == SDL_CONTROLLER_TYPE_PS5 ? 1 : 2;
    }
    std::string map;
    if ((g_cfg.buttons ? g_cfg.buttons : seen) == 2) {
        const int action[] = {13, 12, 15, 14, 10, 11, 8, 9, 2};  // bola, triangulo, quadrado, X, L1, R1, L2, R2, R3
        map = "132045679";
        for (int i = 0; i < 9; ++i) {
            switch (g_cfg.pad[action[i]]) {
            case SDL_CONTROLLER_BUTTON_A: map[i] = '0'; break;
            case SDL_CONTROLLER_BUTTON_B: map[i] = '1'; break;
            case SDL_CONTROLLER_BUTTON_X: map[i] = '2'; break;
            case SDL_CONTROLLER_BUTTON_Y: map[i] = '3'; break;
            case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: map[i] = '4'; break;
            case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: map[i] = '5'; break;
            case kPadLT: map[i] = '6'; break;
            case kPadRT: map[i] = '7'; break;
            case SDL_CONTROLLER_BUTTON_LEFTSTICK: map[i] = '8'; break;
            case SDL_CONTROLLER_BUTTON_RIGHTSTICK: map[i] = '9'; break;
            default: break;
            }
        }
    }
    pn_hd::set_buttons(map);
}

// Avanco rapido e atalhos de salvar/carregar: uma vez por volta da janela
void poll_hotkeys(SDL_GameController *first, SDL_GameController *second) {
    static bool was[kActions] = {};
    update_buttons(first ? first : second);
    const Uint8 *keys = SDL_GetKeyboardState(nullptr);
    for (const int a : {kFast, kSaveState, kLoadState}) {
        const bool down = !g_open.load() && g_capture == Capture::none &&
                          ((g_cfg.key[a] > 0 && keys[g_cfg.key[a]]) || pad_down(first, g_cfg.pad[a]) || pad_down(second, g_cfg.pad[a]));
        const bool pressed = down && !was[a];
        was[a] = down;
        if (a == kFast) {
            if (g_open.load()) g_fast = false;
            else if (g_cfg.fast_toggle) { if (pressed) g_fast = !g_fast.load(); }
            else g_fast = down;
        } else if (pressed) {
            if (pn_heroes::active()) pn_heroes::state(a == kLoadState, g_cfg.slot);
            else if (pn_capitulo::running()) toast(T("No capítulo extra o avanço já é guardado sozinho", "The extra chapter keeps your progress by itself"));
            else state_op(a == kLoadState, slot_path(g_cfg.slot));
        }
    }
}
int fast_speed() { return pn_capitulo::navigating() ? 5 : g_fast.load(std::memory_order_relaxed) ? g_cfg.fast_speed : 1; }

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
bool paused() { return g_open.load() || pn_capitulo::scene() || pn_heroes::active(); }

void toggle() {
    if (g_launcher) return;
    const bool now = !g_open.load();
    g_open.store(now);
    if (now) g_opened_at = SDL_GetTicks();
    g_capture = Capture::none;
    g_confirm_quit = false;
    if (g_audio && *g_audio) SDL_PauseAudioDevice(*g_audio, now ? 1 : 0);
    if (!now) save();
    SDL_ShowCursor(g_cfg.display_mode == 0 || now ? SDL_ENABLE : SDL_DISABLE);
}

void apply_pending();
void on_ee_vblank() {
    apply_pending();
    if (!g_open.load()) pn_capitulo::on_vblank();
}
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
    if (g_pending_card) {
        g_pending_card = false;
        ps2::reload_memory_card();
    }
    if (g_pending_audio) {
        g_pending_audio = false;
        reopen_audio();
        pn_heroes::sound_changed();
    }
}

namespace {

using pn_ui::Kind;
using pn_ui::Row;

void restart_note(bool changed) {
    if (changed && !g_launcher) pn_ui::text(T("Vale ao reiniciar o jogo", "Applies after restarting the game"), 14.0f, pn_ui::kAccent);
}

void quit_program(bool restart) {
    save();
    if (restart) g_restart = true;
    SDL_Event quit{};
    quit.type = SDL_QUIT;
    SDL_PushEvent(&quit);
}

void toggle_hd() {
    if (!g_hd_available) return;
    g_cfg.hd = !g_cfg.hd;
    pn_hd::set_live(g_cfg.hd);
    toast(g_cfg.hd ? T("Texturas HD: ligadas", "HD textures: on") : T("Texturas HD: desligadas", "HD textures: off"));
}

// Pergunta no meio da tela. true = confirmou
bool confirm(const char *id, const char *title, const char *body, const char *yes, const char *no = nullptr) {
    bool result = false;
    const std::string name = std::string(title) + "###" + id;
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(420.0f * g_scale, 0), ImVec2(560.0f * g_scale, FLT_MAX));
    if (ImGui::BeginPopupModal(name.c_str(), nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) {
        ImGui::PushTextWrapPos(520.0f * g_scale);
        ImGui::TextUnformatted(body);
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (pn_ui::button(yes, Kind::primary)) { result = true; ImGui::CloseCurrentPopup(); }
        ImGui::SameLine();
        if (pn_ui::button(no ? no : T("Cancelar", "Cancel")) || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    return result;
}

enum Page { kHome, kHeroes, kGraphics, kPerformance, kDisplay, kAudio, kControls, kSaves, kAbout, kPages };
int g_page = kHome, g_page_wanted = -1, g_focus = -1, g_enter = 0;  // g_enter: passos para levar o destaque ao primeiro item da pagina

void hd_toggle() {
    if (g_hd_available) {
        Row r(T("Texturas HD", "HD textures"), T("F4 liga e desliga durante o jogo", "F4 toggles them while playing"));
        if (pn_ui::toggle("hd", &g_cfg.hd)) { pn_hd::set_live(g_cfg.hd); g_step = 6; }
    } else {
        Row r(T("Texturas HD", "HD textures"), g_pack_found ? T("Reinicie o jogo para carregar", "Restart the game to load them") : T("Pacote não encontrado", "Pack not found"));
        ImGui::BeginDisabled();
        bool off = false;
        pn_ui::toggle("hd", &off);
        ImGui::EndDisabled();
    }
}
void portuguese_toggle() {
    Row r(T("UN5 em português", "UN5 in Portuguese"), g_phrases ? T("Deixe o idioma do jogo em ESPANHOL", "Set the game's language to SPANISH") : T("Falta o arquivo traducao/pt-br.txt", "Missing file traducao/pt-br.txt"));
    ImGui::BeginDisabled(!g_phrases);
    if (pn_ui::toggle("ptbr", &g_cfg.ptbr)) ps2::traducao::set_enabled(g_cfg.ptbr);
    ImGui::EndDisabled();
}

// Cartao grande da pagina inicial. O desenho do fundo e nosso (faixas), nada do jogo.
void game_card(const char *id, float width, float height, ImU32 color, const char *over, const char *title, const char *body, const std::function<void()> &buttons) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(22.0f * g_scale, 20.0f * g_scale));
    ImGui::BeginChild(id, ImVec2(width, height), ImGuiChildFlags_Borders | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    ImDrawList *d = ImGui::GetWindowDrawList();
    const ImVec2 a = ImGui::GetWindowPos(), b(a.x + width, a.y + height);
    const auto tint = [&](float k) { ImVec4 v = ImGui::ColorConvertU32ToFloat4(color); v.w = k; return ImGui::GetColorU32(v); };
    d->PushClipRect(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), true);
    const int first = d->VtxBuffer.Size;
    d->AddRectFilled(ImVec2(a.x + 1, a.y + 1), ImVec2(b.x - 1, b.y - 1), tint(0.30f), ImGui::GetStyle().ChildRounding);
    for (int i = first; i < d->VtxBuffer.Size; ++i) {  // mais forte no canto de baixo, a direita
        ImDrawVert &v = d->VtxBuffer[i];
        const float t = std::clamp(((v.pos.x - a.x) / width + (v.pos.y - a.y) / height) * 0.5f, 0.0f, 1.0f), alpha = static_cast<float>(v.col >> IM_COL32_A_SHIFT) * (0.08f + 0.92f * t * t);
        v.col = (v.col & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha) << IM_COL32_A_SHIFT);
    }
    for (int i = 0; i < 4; ++i) {
        const float x = b.x - (0.13f + 0.13f * static_cast<float>(i)) * width, t = (26.0f - 5.0f * static_cast<float>(i)) * g_scale, lean = height * 0.45f;
        d->AddQuadFilled(ImVec2(x, a.y), ImVec2(x + t, a.y), ImVec2(x + t - lean, b.y), ImVec2(x - lean, b.y), tint(0.10f - 0.02f * static_cast<float>(i)));
    }
    d->PopClipRect();
    pn_ui::chip(over, color);
    pn_ui::text(title, 25.0f, pn_ui::kText, true);
    pn_ui::text(body, 15.5f, IM_COL32(196, 201, 214, 255));
    ImGui::SetCursorPosY(height - 20.0f * g_scale - (ImGui::GetFontSize() + 16.0f * g_scale));
    buttons();
    ImGui::EndChild();
}

void page_home() {
    const bool expansion = pn_heroes::available(), inside = pn_heroes::active();
    const float gap = ImGui::GetStyle().ItemSpacing.x + 4.0f * g_scale, full = ImGui::GetContentRegionAvail().x, w = expansion ? (full - gap) * 0.5f : full, h = 252.0f * g_scale;
    game_card("un5", w, h, pn_ui::kAccent, inside ? T("PAUSADO", "PAUSED") : T("JOGO PRINCIPAL", "MAIN GAME"), "Ultimate Ninja 5",
              T("O jogo de PS2 rodando direto no PC, com 60 quadros, tela larga e texturas em HD.", "The PS2 game running natively on PC, with 60 fps, widescreen and HD textures."), [&] {
                  if (g_launcher) { if (pn_ui::button(T("Jogar agora", "Play now"), Kind::primary)) g_play = true; }
                  else if (inside) { if (pn_ui::button(T("Voltar ao UN5", "Return to UN5"), Kind::primary)) pn_heroes::leave(); }
                  else if (pn_ui::button(T("Continuar jogando", "Resume"), Kind::primary)) toggle();
              });
    if (expansion) {
        ImGui::SameLine(0, gap);
        game_card("h3", w, h, pn_ui::kBlue, T("EXPANSÃO DO MODO HISTÓRIA", "STORY MODE EXPANSION"), "Ultimate Ninja Heroes 3",
                  T("A história do UN5 continua aqui: Hidan e Kakuzu, a Aldeia da Lua e o caminho do Sasuke até o Itachi.", "UN5's story goes on here: Hidan and Kakuzu, the Hidden Moon Village and Sasuke's road to Itachi."), [&] {
                      const bool ready = pn_heroes::ready(), saved = pn_heroes::has_saved();
                      if (!g_launcher) {
                          if (inside) { if (pn_ui::button(T("Continuar jogando", "Resume"), Kind::primary)) toggle(); }
                          else if (ready) { if (pn_ui::button(saved ? T("Continuar a expansão", "Continue the expansion") : T("Abrir a expansão", "Open the expansion"), Kind::primary)) pn_heroes::open(saved); }
                          else if (pn_ui::button(T("Preparar", "Set up"), Kind::primary)) g_page_wanted = kHeroes;
                          ImGui::SameLine();
                      }
                      if (pn_ui::button(T("Saiba mais", "Learn more"))) g_page_wanted = kHeroes;
                  });
    }
    ImGui::Dummy(ImVec2(0, 2.0f * g_scale));
    if (const std::string v = pn_rede::newer_version(); !v.empty()) {
        pn_ui::begin_card("versao");
        const std::string title = std::string(T("Saiu a versão ", "Version ")) + v + T("", " is out");
        Row r(title.c_str(), T("Baixe e extraia por cima da pasta do Amaterasu", "Download it and extract it over the Amaterasu folder"), 0.36f);
        if (pn_ui::button(T("Ver no GitHub", "See on GitHub"), Kind::primary, ImVec2(-FLT_MIN, 0))) pn_desempenho::open_page(pn_rede::kReleases);
        pn_ui::end_card();
    }
    pn_ui::begin_card("rapido", T("Ajustes rápidos", "Quick settings"));
    hd_toggle();
    portuguese_toggle();
    { Row r(T("Volume", "Volume")); ImGui::SliderInt("##volume", &g_cfg.volume, 0, 100, "%d%%"); }
    { Row r(T("Mostrar os quadros por segundo", "Show frames per second")); pn_ui::toggle("fps", &g_cfg.show_fps); }
    pn_ui::end_card();
}

int g_theme_wanted = -1;  // o tema troca entre dois quadros, nunca no meio do desenho

void quality_row() {
    Row r(T("Qualidade", "Quality"), T("Leve é para vídeo integrado e PC antigo", "Light is for integrated graphics and older PCs"), 0.5f);
    const char *names[] = {T("Leve", "Light"), T("Equilibrado", "Balanced"), T("Máximo", "Maximum")};
    int i = preset_of(g_cfg);
    if (pn_ui::segments("nivel", &i, names, 3)) {
        preset(g_cfg, i);
        apply_picture(g_cfg);
        pn_desempenho::reset();
        g_step = 6;
    }
    restart_note(g_cfg.scale != g_start_scale);
}

std::string system_text() {
    const ps2::gs::gpu::Card card = ps2::gs::gpu::card();
    const pn_desempenho::Summary s = pn_desempenho::summary(target_fps());
    const auto h = pn_desempenho::history();
    SDL_DisplayMode dm{};
    SDL_GetDesktopDisplayMode(display_index(), &dm);
    char t[900];
    std::snprintf(t, sizeof t,
                  "Placa de video: %s%s\nTela: %dx%d %d Hz\nResolucao interna: %dx\nTexturas HD: %s, %llu MB em uso, %llu MB reservados\n"
                  "Ultimos segundos: %.1f de %.1f quadros por segundo, %.1f%% atrasados, pior quadro %.0f ms\n"
                  "Ocupacao: placa %.0f%%, jogo %.0f%%, geometria %.0f%%, desenho %.0f%%\nMemoria do jogo: %.0f MB\nQuadros guardados: %zu\nExpansao Heroes 3: %s\n",
                  card.name.c_str(), card.integrated ? " (integrada)" : "", dm.w, dm.h, dm.refresh_rate, static_cast<int>(card.scale), g_cfg.hd && g_hd_available ? "ligadas" : "desligadas",
                  static_cast<unsigned long long>(card.textures >> 20), static_cast<unsigned long long>(card.reserved >> 20), s.fps, s.target, s.late_percent, s.worst_ms, s.load.gpu, s.load.game, s.load.geometry,
                  s.load.drawing, s.load.memory_mb, h.size(), pn_heroes::active() ? "aberta" : pn_heroes::ready() ? "preparada" : "nao preparada");
    return std::string("Projeto Amaterasu " AMATERASU_VERSAO "\n") + pn_desempenho::machine() + t;
}

void page_performance() {
    const ps2::gs::gpu::Card card = ps2::gs::gpu::card();
    const pn_desempenho::Summary s = pn_desempenho::summary(target_fps());
    pn_ui::begin_card("agora", T("Agora", "Right now"));
    if (pn_heroes::active()) pn_ui::text(T("Esta página mede o Ultimate Ninja 5. As opções do Heroes 3 ficam na página dele.", "This page measures Ultimate Ninja 5. Heroes 3 has its own options page."), 16.0f, pn_ui::kText);
    else if (!s.ready) pn_ui::text(T("Jogue por alguns segundos e volte aqui: o painel mostra como o jogo está rodando.", "Play for a few seconds and come back: this panel shows how the game is running."), 16.0f, pn_ui::kText);
    else {
        const bool good = s.heavy == pn_desempenho::Heavy::nothing;
        pn_ui::text(good ? T("Rodando bem", "Running well") : s.heavy == pn_desempenho::Heavy::gpu ? T("A placa de vídeo não está dando conta", "The graphics card can't keep up") : T("O processador não está dando conta", "The processor can't keep up"), 21.0f, good ? pn_ui::kGreen : pn_ui::kAccent, true);
        pn_ui::text(good ? T("Seu PC tem folga para o que está ligado.", "Your PC has room for what is turned on.")
                         : s.heavy == pn_desempenho::Heavy::gpu ? T("Escolha uma qualidade menor aqui embaixo. A resolução interna é o que mais pesa.", "Pick a lower quality below. Internal resolution weighs the most.")
                                                                : T("Feche outros programas e, em notebook, use o carregador. O ritmo de 50 Hz também alivia.", "Close other programs and, on a laptop, plug in the charger. The 50 Hz speed also helps."), 15.0f, pn_ui::kDim);
        const auto h = pn_desempenho::history();
        if (h.size() > 2) {  // tempo de cada quadro: a linha e o alvo
            const float w = ImGui::GetContentRegionAvail().x, height = 74.0f * g_scale, top = static_cast<float>(3000.0 / s.target);
            const ImVec2 a = ImGui::GetCursorScreenPos();
            ImDrawList *d = ImGui::GetWindowDrawList();
            d->AddRectFilled(a, ImVec2(a.x + w, a.y + height), IM_COL32(15, 17, 24, 255), 8.0f * g_scale);
            const float aim = a.y + height * (1.0f - static_cast<float>(1000.0 / s.target) / top);
            d->AddLine(ImVec2(a.x, aim), ImVec2(a.x + w, aim), IM_COL32(255, 255, 255, 46), 1.0f);
            const float bar = w / 240.0f;
            for (std::size_t i = 0; i < h.size(); ++i) {
                const float x = a.x + bar * static_cast<float>(240 - h.size() + i), v = std::min(h[i] / top, 1.0f);
                d->AddRectFilled(ImVec2(x, a.y + height * (1.0f - v)), ImVec2(x + std::max(1.0f, bar - 1.0f), a.y + height), h[i] > 1300.0 / s.target ? IM_COL32(236, 92, 84, 255) : pn_ui::kGreen);
            }
            ImGui::Dummy(ImVec2(w, height));
            pn_ui::note(T("Cada barra é um quadro. Verde: no tempo certo. Vermelho: atrasou.", "Each bar is a frame. Green: on time. Red: late."));
        }
        char t[96];
        const auto line = [&](const char *name, const char *help, const char *format, double a, double b = 0) { std::snprintf(t, sizeof t, format, a, b); Row r(name, help, 0.32f); ImGui::AlignTextToFramePadding(); ImGui::TextUnformatted(t); };
        line(T("Quadros por segundo", "Frames per second"), nullptr, T("%.0f de %.0f", "%.0f of %.0f"), s.fps, s.target);
        line(T("Quadros atrasados", "Late frames"), T("Até 1% não se percebe", "Up to 1% goes unnoticed"), "%.1f%%", s.late_percent);
        if (s.load.gpu > 0.5) line(T("Placa de vídeo ocupada", "Graphics card in use"), card.name.c_str(), "%.0f%%", s.load.gpu);
        line(T("Processador ocupado", "Processor in use"), T("A parte mais cheia: perto de 100% é o limite", "The busiest part: near 100% is the limit"), "%.0f%%", std::max({s.load.game, s.load.geometry, s.load.drawing}));
        if (card.reserved > (64u << 20)) line(T("Memória das texturas HD", "HD texture memory"), nullptr, "%.0f MB", static_cast<double>(card.reserved) / 1048576.0);
    }
    pn_ui::end_card();

    pn_ui::begin_card("ajuste", T("Deixar mais leve", "Make it lighter"));
    quality_row();
    if (g_cfg.scale != g_start_scale && !g_launcher) {
        Row r(T("A resolução muda ao reiniciar", "Resolution changes after a restart"), T("Você volta para este mesmo ponto", "You return to this same point"), 0.36f);
        if (pn_ui::button(T("Reiniciar agora", "Restart now"), Kind::primary, ImVec2(-FLT_MIN, 0))) restart_here();
    }
    if (static std::uint64_t kept = ~0ull; g_hd_available) {  // texturas ja abertas uma vez, guardadas em cache_hd
        std::error_code ec;
        static Uint32 at = 0;
        if (kept == ~0ull || SDL_GetTicks() - at > 5000) {
            at = SDL_GetTicks(), kept = 0;
            for (std::filesystem::directory_iterator it("cache_hd", ec), end; !ec && it != end; it.increment(ec)) kept += it->file_size(ec);
        }
        char t[96];
        std::snprintf(t, sizeof t, T("%.0f MB na pasta cache_hd. Abrem bem mais rápido", "%.0f MB in the cache_hd folder. They open much faster"), static_cast<double>(kept) / 1048576.0);
        Row r(T("Texturas HD já preparadas", "Prepared HD textures"), t, 0.32f);
        ImGui::BeginDisabled(!kept);
        if (pn_ui::button(T("Apagar", "Delete"), Kind::normal, ImVec2(-FLT_MIN, 0))) {
            std::vector<std::filesystem::path> files;
            for (std::filesystem::directory_iterator it("cache_hd", ec), end; !ec && it != end; it.increment(ec)) if (it->path().extension() == ".pnh") files.push_back(it->path());
            for (const auto &f : files) std::filesystem::remove(f, ec);
            kept = ~0ull;
        }
        ImGui::EndDisabled();
    }
    { Row r(T("Ajuste automático", "Automatic adjustment"), T("Desliga efeitos sozinho quando o jogo pesar", "Turns effects off by itself when the game slows down")); pn_ui::toggle("auto", &g_cfg.auto_tune); }
    { Row r(T("Mostrar os quadros por segundo", "Show frames per second")); pn_ui::toggle("fps2", &g_cfg.show_fps); }
    pn_ui::end_card();

    static std::string report;
    pn_ui::begin_card("relato", T("Relatar um problema", "Report a problem"));
    pn_ui::note(T("Junta em um .zip o registro do jogo, suas configurações e os dados do PC. Não leva nada do jogo nem o seu nome de usuário. Nada é enviado sozinho.",
                  "Puts the game's log, your settings and your PC's details in a .zip. It includes nothing from the game and not your user name. Nothing is sent by itself."));
    if (pn_ui::button(T("Preparar relato", "Prepare report"), Kind::primary)) {
        report = pn_desempenho::write_report(system_text());
        toast(report.empty() ? T("Não consegui gravar o relato", "Could not write the report") : T("Relato pronto, na pasta relatos", "Report ready, in the \"relatos\" folder"), 4000);
    }
    if (!report.empty()) {
        ImGui::SameLine();
        if (pn_ui::button(T("Mostrar o arquivo", "Show the file"))) pn_desempenho::show_file(report);
        ImGui::SameLine();
        if (pn_ui::button(T("Abrir o GitHub", "Open GitHub"))) pn_desempenho::open_page("https://github.com/benhuroliveira8-gif/amaterasu-naruto-un5/issues/new");
        pn_ui::note(T("Arraste o .zip para o texto do relato e conte o que aconteceu.", "Drag the .zip into the report text and tell us what happened."));
    }
    pn_ui::end_card();
}

// Barra da comparacao: o jogo aparece inteiro, dividido por uma linha que o jogador arrasta
void draw_compare(float w, float h) {
    static const char *const pt[kItems] = {"Tudo", "Texturas HD", "Chão nítido", "Suavização", "Sombras definidas", "Brilho dos golpes", "Sombra nos cantos", "Luz de contorno", "Cores"};
    static const char *const en[kItems] = {"Everything", "HD textures", "Sharp floors", "Smoothing", "Sharp shadows", "Attack glow", "Corner shadows", "Rim light", "Colors"};
    const bool ready = g_cmp.phase == 9;
    ImGuiIO &io = ImGui::GetIO();
    ImDrawList *d = ImGui::GetBackgroundDrawList();
    const float aspect = g_cfg.widescreen ? 16.0f / 9.0f : 4.0f / 3.0f, vw = std::min(w, h * aspect), left = (w - vw) * 0.5f;
    if (ready) {
        if (ImGui::IsMouseDown(ImGuiMouseButton_Left) && !io.WantCaptureMouse) g_cmp.split = (io.MousePos.x - left) / vw;
        const float move = io.DeltaTime * 0.45f;
        if (ImGui::IsKeyDown(ImGuiKey_LeftArrow) || ImGui::IsKeyDown(ImGuiKey_GamepadDpadLeft)) g_cmp.split -= move;
        if (ImGui::IsKeyDown(ImGuiKey_RightArrow) || ImGui::IsKeyDown(ImGuiKey_GamepadDpadRight)) g_cmp.split += move;
        if (const float s = pn_controle::axis(SDL_CONTROLLER_AXIS_RIGHTX); s != 0.0f) g_cmp.split += s * move * 1.6f;
        if (ImGui::IsKeyDown(ImGuiKey_GamepadL2)) g_cmp.split = 0.98f;  // segurar L2: so o antes. R2: so o depois
        if (ImGui::IsKeyDown(ImGuiKey_GamepadR2)) g_cmp.split = 0.02f;
        if (ImGui::IsKeyReleased(ImGuiKey_GamepadL2) || ImGui::IsKeyReleased(ImGuiKey_GamepadR2)) g_cmp.split = 0.5f;
        g_cmp.split = std::clamp(g_cmp.split, 0.02f, 0.98f);
        const float x = left + vw * g_cmp.split, y = h * 0.09f, px = 17.0f * g_scale;
        const auto tag = [&](const char *t, bool on_left) {
            const ImVec2 size = (g_font_bold ? g_font_bold : g_font)->CalcTextSizeA(px, 9999.0f, 0.0f, t);
            const float pad = 9.0f * g_scale, x0 = on_left ? x - size.x - pad * 3 : x + pad;
            d->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + size.x + pad * 2, y + size.y + pad), IM_COL32(12, 13, 19, 215), 7.0f * g_scale);
            d->AddText(g_font_bold ? g_font_bold : g_font, px, ImVec2(x0 + pad, y + pad * 0.5f), on_left ? pn_ui::kText : pn_ui::kAccent, t);
        };
        tag(T("ANTES", "BEFORE"), true);
        tag(T("DEPOIS", "AFTER"), false);
    }
    const float bw = std::min(w * 0.94f, 860.0f * g_scale);
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h - 22.0f * g_scale), ImGuiCond_Always, ImVec2(0.5f, 1.0f));
    ImGui::SetNextWindowSize(ImVec2(bw, 0), ImGuiCond_Always);
    ImGui::Begin("##comparar", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoNav);
    int next = -1;
    const auto step = [&](int by) { int i = g_cmp.item; do i = (i + by + kItems) % kItems; while (i == kHd && !g_hd_available); next = i; };
    ImGui::BeginDisabled(!ready);
    if (pn_ui::button("<", Kind::normal, ImVec2(44.0f * g_scale, 0))) step(-1);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(230.0f * g_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f * g_scale, 8.0f * g_scale));
    if (ImGui::BeginCombo("##item", T(pt[g_cmp.item], en[g_cmp.item]))) {
        for (int i = 0; i < kItems; ++i) if ((i != kHd || g_hd_available) && ImGui::Selectable(T(pt[i], en[i]), i == g_cmp.item)) next = i;
        ImGui::EndCombo();
    }
    ImGui::PopStyleVar();
    ImGui::SameLine();
    if (pn_ui::button(">", Kind::normal, ImVec2(44.0f * g_scale, 0))) step(1);
    ImGui::EndDisabled();
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", ready ? (pn_controle::any() ? T("Direcional move a linha. L1 / R1 trocam", "D-pad moves the line. L1 / R1 switch") : T("Arraste a linha ou use as setas", "Drag the line or use the arrows")) : T("Preparando a comparação...", "Preparing the comparison..."));
    const float back = 116.0f * g_scale;
    ImGui::SameLine(ImGui::GetWindowWidth() - back - ImGui::GetStyle().WindowPadding.x);
    const bool leave = pn_ui::button(T("Voltar", "Back"), Kind::primary, ImVec2(back, 0));
    if (ready && (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false))) step(1);
    if (ready && (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false))) step(-1);
    ImGui::End();
    if (next >= 0 && next != g_cmp.item) compare_start(next);
    if (leave || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceLeft, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadStart, false)) compare_stop();
}

void page_graphics() {
    if (!g_launcher && (g_cfg.scale != g_start_scale || g_cfg.hz60 != g_start_hz60 || g_cfg.pack != g_start_pack)) {
        pn_ui::begin_card("reinicio");
        {
            Row r(T("Há mudanças esperando o jogo reiniciar", "Some changes need a restart"), T("Você volta para este mesmo ponto", "You return to this same point"), 0.36f);
            if (pn_ui::button(T("Reiniciar agora", "Restart now"), Kind::primary, ImVec2(-FLT_MIN, 0))) ImGui::OpenPopup("###reiniciar");
            if (confirm("reiniciar", T("Reiniciar o jogo?", "Restart the game?"), T("O jogo fecha, abre de novo e volta para este mesmo ponto. Leva alguns segundos.", "The game closes, opens again and returns to this same point. It takes a few seconds."), T("Reiniciar", "Restart"))) restart_here();
        }
        pn_ui::end_card();
    }
    pn_ui::begin_card("qualidade", T("Qualidade", "Quality"));
    quality_row();
    if (!g_launcher && !pn_heroes::active()) {
        Row r(T("Antes e depois", "Before and after"), T("Mostra o jogo com e sem cada opção, lado a lado", "Shows the game with and without each option, side by side"), 0.36f);
        if (pn_ui::button(T("Comparar", "Compare"), Kind::normal, ImVec2(-FLT_MIN, 0))) compare_start(kAll);
    }
    pn_ui::end_card();

    pn_ui::begin_card("nitidez", T("Nitidez", "Sharpness"));
    {
        SDL_DisplayMode dm{};
        std::string help;
        if (SDL_GetDesktopDisplayMode(display_index(), &dm) == 0 && dm.h > 0) {
            char t[96];
            std::snprintf(t, sizeof t, T("Seu monitor: %d x %d, ideal %dx", "Your monitor: %d x %d, best %dx"), dm.w, dm.h, std::clamp((dm.h + 447) / 448, 1, 5));
            help = t;
        }
        Row r(T("Resolução interna", "Internal resolution"), help.empty() ? nullptr : help.c_str(), 0.5f);
        const char *scales[] = {T("1x  -  como no PS2", "1x  -  same as PS2"), "2x  -  720p", "3x  -  1080p", "4x  -  1440p", "5x  -  4K"};
        int s = g_cfg.scale - 1;
        if (ImGui::Combo("##escala", &s, scales, 5)) g_cfg.scale = s + 1;
        restart_note(g_cfg.scale != g_start_scale);
    }
    hd_toggle();
#ifdef _WIN32
    {
        Row r(T("Pasta das texturas HD", "HD texture folder"), T("Pacote do yamijpg (GBAtemp), já extraído", "yamijpg's pack (GBAtemp), already extracted"), 0.5f);
        ImGui::BeginDisabled(pn_dialogo::open());
        if (pn_ui::button(T("Escolher pasta...", "Choose folder..."), Kind::normal, ImVec2(-FLT_MIN, 0))) g_want_pack = true;
        ImGui::EndDisabled();
        restart_note(g_cfg.pack != g_start_pack);
    }
#endif
    {
        Row r(T("Suavização de bordas", "Anti-aliasing"), nullptr, 0.5f);
        const char *smooth[] = {T("Desligada", "Off"), T("Rápida", "Fast"), "SMAA"};
        if (pn_ui::segments("aa", &g_cfg.edge_aa, smooth, 3)) apply_edge_aa();
    }
    { Row r(T("Redução de alta qualidade", "High-quality downscale"), T("Bordas mais lisas em 3x, 4x e 5x", "Smoother edges at 3x, 4x and 5x")); if (pn_ui::toggle("reducao", &g_cfg.fine_downscale)) apply_edge_aa(); }
    {
        Row r(T("Chão e paredes nítidos", "Sharp floors and walls"), T("Texturas vistas de longe, sem borrar nem tremer", "Textures seen from afar, without blur or shimmer"));
        if (pn_ui::toggle("chao", &g_cfg.aniso)) { ps2::gs::gpu::set_aniso(g_cfg.aniso); g_step = 6; }
    }
    { Row r(T("Vídeos mais nítidos", "Sharper videos"), T("Abertura e cenas em vídeo do disco", "The opening and the disc's video scenes")); if (pn_ui::toggle("videos", &g_cfg.video_sharp)) apply_look(g_cfg); }
    {
        Row r(T("Sombras definidas", "Sharp shadows"), T("Desligado: borradas, como no PS2", "Off: blurry, same as PS2"));
        if (pn_ui::toggle("sombras", &g_cfg.sharp_shadows)) { ps2::gs::gpu::set_sharp_shadows(g_cfg.sharp_shadows); g_step = 6; }
    }
    {
        Row r(T("Segurar os 60 quadros", "Hold 60 frames"), T("Se a placa não der conta, suaviza por um instante só as partes mais pesadas da cena", "When the graphics card can't keep up, softens only the heaviest parts of the scene for a moment"));
        if (pn_ui::toggle("segurar60", &g_cfg.relief)) ps2::gs::gpu::set_relief(g_cfg.relief);
    }
    pn_ui::end_card();

    pn_ui::begin_card("visual", T("Visual melhorado", "Enhanced visuals"));
    pn_ui::note(T("Só muda a cena. Barras de vida e textos ficam como são. Tudo pode ser desligado.", "Only the scene changes. Health bars and text stay the same. Everything can be turned off."));
    {
        bool all = g_cfg.glow || g_cfg.corner || g_cfg.rim;
        Row r(T("Ligar tudo", "Turn everything on"), T("Brilho, sombra e luz na medida sugerida", "Glow, shadow and light at the suggested level"));
        if (pn_ui::toggle("visual", &all)) { g_cfg.glow = all ? 60 : 0; g_cfg.corner = all ? 45 : 0; g_cfg.rim = all ? 60 : 0; apply_picture(g_cfg); g_step = 6; }
    }
    const auto strength = [](const char *name, const char *help, const char *id, int *v) {
        Row r(name, help, 0.5f);
        if (ImGui::SliderInt(id, v, 0, 100, *v ? "%d%%" : T("desligado", "off"))) { apply_picture(g_cfg); g_step = 6; }
    };
    strength(T("Brilho dos golpes", "Attack glow"), T("Chakra, fogo, raios e Rasengan", "Chakra, fire, lightning and Rasengan"), "##glow", &g_cfg.glow);
    strength(T("Sombra nos cantos", "Corner shadows"), T("Dá profundidade ao cenário", "Gives the scenery depth"), "##canto", &g_cfg.corner);
    strength(T("Luz de contorno", "Rim light"), T("Destaca os personagens do fundo. Em teste", "Lifts characters off the background. Experimental"), "##luz", &g_cfg.rim);
    pn_ui::end_card();

    pn_ui::begin_card("clima", T("Clima dos cenários", "Scenery weather"));
    pn_ui::note(T("Cada lugar tem o seu: vila, mata, deserto, sala, gruta e noite.", "Each place has its own: village, forest, desert, room, cave and night."));
    {
        Row r(T("Ligado", "On"), T("Sol com raios, névoa, folhas, areia, poeira e vaga-lumes", "Sun rays, haze, leaves, sand, dust and fireflies"));
        if (pn_ui::toggle("clima", &g_cfg.climate)) { pn_clima::set_options(g_cfg.climate, g_cfg.climate_light, g_cfg.climate_wind, g_cfg.climate_fights); g_step = 6; }
    }
    if (g_cfg.climate) {
        const auto amount = [](const char *name, const char *help, const char *id, int *v) {
            Row r(name, help, 0.5f);
            if (ImGui::SliderInt(id, v, 0, 100, *v ? "%d%%" : T("desligado", "off"))) { pn_clima::set_options(g_cfg.climate, g_cfg.climate_light, g_cfg.climate_wind, g_cfg.climate_fights); g_step = 6; }
        };
        amount(T("Luz e névoa", "Light and haze"), T("Sol, raios e a cor de fim de tarde", "Sun, rays and the late afternoon color"), "##climaluz", &g_cfg.climate_light);
        amount(T("Vento", "Wind"), T("Quantas folhas e quanta areia voam", "How many leaves and how much sand blow by"), "##climavento", &g_cfg.climate_wind);
        {
            const char *tones[] = {T("Natural", "Natural"), T("Dourada", "Golden")};
            int tone = g_cfg.golden;
            Row late(T("Cor da luz", "Light color"), T("Dourada: fim de tarde, com feixes de sol largos e pontos de luz no ar", "Golden: late afternoon, with broad sunbeams and floating specks of light"), 0.5f);
            if (pn_ui::segments("cordaluz", &tone, tones, 2)) { g_cfg.golden = tone != 0; pn_clima::set_golden(g_cfg.golden); g_step = 6; }
        }
        {
            Row r(T("Grama 3D", "3D grass"), T("Folhas de verdade no chão verde, balançando com o vento. Precisa de resolução 2x ou mais para cobrir os pés", "Real blades on green ground, swaying in the wind. Needs 2x resolution or more to cover the feet"));
            if (pn_ui::toggle("grama", &g_cfg.grass)) { pn_clima::set_grass(g_cfg.grass); g_step = 6; }
        }
        {
            Row r(T("Água espelhada", "Mirror water"), T("Lagos e rios com ondas e reflexo, e chakra azul nos pés de quem anda sobre a água. Precisa de resolução 2x ou mais para refletir os personagens", "Lakes and rivers with waves and reflections, and blue chakra under the feet of whoever walks on water. Needs 2x resolution or more to reflect the characters"));
            if (pn_ui::toggle("agua", &g_cfg.water)) { pn_clima::set_water(g_cfg.water); g_step = 6; }
        }
        {
            const char *names[] = {T("Desligada", "Off"), T("Dinâmica", "Dynamic"), T("Sempre", "Always")};
            Row wet(T("Chuva", "Rain"), T("Dinâmica: faz sol, as nuvens fecham, chove com raios e trovões e o céu abre de novo. No deserto nunca chove", "Dynamic: sunshine, clouds roll in, rain with lightning and thunder, then it clears. It never rains in the desert"), 0.5f);
            if (pn_ui::segments("chuva", &g_cfg.rain, names, 3)) { pn_clima::set_rain(g_cfg.rain); g_step = 6; }
        }
        Row r(T("Também nas lutas", "In fights too"), T("Desligue se quiser a luta com a luz original", "Turn off to keep the original light in fights"));
        if (pn_ui::toggle("climalutas", &g_cfg.climate_fights)) { pn_clima::set_options(g_cfg.climate, g_cfg.climate_light, g_cfg.climate_wind, g_cfg.climate_fights); g_step = 6; }
    }
    pn_ui::end_card();

    pn_ui::begin_card("personagens", T("Personagens", "Characters"));
    {
        const char *names[] = {T("Originais", "Original"), T("Redondos", "Rounder"), T("Mais redondos", "Roundest")};
        int i = g_cfg.model - 1;
        Row r(T("Modelos", "Models"), T("Rosto, braços e roupa sem as quinas do PS2, com sombra mais lisa. Pesa mais no processador", "Faces, arms and clothes without the PS2 corners, with smoother shading. Uses more CPU"), 0.5f);
        if (pn_ui::segments("personagens", &i, names, 3)) { g_cfg.model = i + 1; ps2::pn_modelo::set_level(g_cfg.model); g_step = 6; }
    }
    {
        Row r(T("Luz realista", "Realistic light"), T("Volume, brilho e passagem suave da sombra. Desligada: a sombra chapada de desenho, como no PS2", "Volume, shine and soft shadow edges. Off: the flat cartoon shadow, as on PS2"));
        if (pn_ui::toggle("luzreal", &g_cfg.real_light)) { ps2::pn_modelo::set_light(g_cfg.real_light); g_step = 6; }
    }
    if (g_cfg.real_light) {
        Row r(T("Materiais", "Materials"), T("Pano com trama e dobras, fios no cabelo, pele macia, couro e metal que reflete o céu", "Woven cloth with folds, hair strands, soft skin, leather and metal that reflects the sky"));
        if (pn_ui::toggle("materiais", &g_cfg.material)) { ps2::pn_modelo::set_material(g_cfg.material); g_step = 6; }
    }
    pn_ui::end_card();

    pn_ui::begin_card("roupa", T("Física da roupa", "Cloth physics"));
    {
        Row r(T("Ligada", "On"), T("Faixa, cabelo preso, cachecol e abas da roupa balançam com o vento e o movimento", "Headbands, ponytails, scarves and loose cloth sway with the wind and movement"));
        if (pn_ui::toggle("roupa", &g_cfg.cloth)) { pn_roupa::set_options(g_cfg.cloth, g_cfg.cloth_force); g_step = 6; }
    }
    if (g_cfg.cloth) {
        Row r(T("Força", "Strength"), T("Quanto o pano balança", "How much the cloth moves"), 0.5f);
        if (ImGui::SliderInt("##roupaforca", &g_cfg.cloth_force, 10, 100, "%d%%")) { pn_roupa::set_options(g_cfg.cloth, g_cfg.cloth_force); g_step = 6; }
    }
    pn_ui::end_card();

    pn_ui::begin_card("cores", T("Cores", "Colors"));
    {
        Row r(T("Estilo", "Style"), nullptr, 0.5f);
        static constexpr int look[3][4] = {{0, 0, 0, 0}, {0, 8, 12, 0}, {-2, 14, -8, 10}};  // original, vivo, cinema
        int i = -1;
        for (int k = 0; k < 3; ++k) if (g_cfg.brightness == look[k][0] && g_cfg.contrast == look[k][1] && g_cfg.saturation == look[k][2] && g_cfg.warmth == look[k][3]) i = k;
        const char *names[] = {"Original", T("Vivo", "Vivid"), T("Cinema", "Cinema")};
        if (pn_ui::segments("estilo", &i, names, 3)) { g_cfg.brightness = look[i][0]; g_cfg.contrast = look[i][1]; g_cfg.saturation = look[i][2]; g_cfg.warmth = look[i][3]; apply_look(g_cfg); }
    }
    const auto slide = [](const char *name, const char *id, int *v) { Row r(name, nullptr, 0.5f); if (ImGui::SliderInt(id, v, -50, 50, *v ? "%+d" : "0")) apply_look(g_cfg); };
    slide(T("Brilho", "Brightness"), "##cb", &g_cfg.brightness);
    slide(T("Contraste", "Contrast"), "##cc", &g_cfg.contrast);
    slide(T("Saturação", "Saturation"), "##cs", &g_cfg.saturation);
    slide(T("Temperatura", "Warmth"), "##ct", &g_cfg.warmth);
    pn_ui::end_card();

    pn_ui::begin_card("formato", T("Formato e estilo", "Shape and style"));
    {
        Row r(T("Tela larga (16:9)", "Widescreen (16:9)"), T("Correção do ElHecht, da comunidade do PCSX2", "ElHecht's patch, from the PCSX2 community"));
        if (pn_ui::toggle("16x9", &g_cfg.widescreen)) {
            { std::lock_guard<std::mutex> lock(g_pending_mutex); g_pending_wide = true; }
            g_step = 6;
            fit_window_aspect();
        }
    }
    {
        Row r(T("Interface sem esticar em 16:9", "Unstretched interface in 16:9"), T("Barras de vida, retratos, mapa e textos", "Health bars, portraits, map and text"));
        ImGui::BeginDisabled(!g_cfg.widescreen);
        if (pn_ui::toggle("interface", &g_cfg.hud_ratio)) { ps2::gs::hud::set_enabled(g_cfg.hud_ratio); g_step = 6; }
        ImGui::EndDisabled();
    }
    {
        Row r(T("Filtro de TV antiga", "Old TV filter"), nullptr, 0.5f);
        const char *tubes[] = {T("Desligado", "Off"), T("Linhas", "Scanlines"), T("Tubo", "CRT")};
        if (pn_ui::segments("tv", &g_cfg.crt, tubes, 3)) apply_edge_aa();
    }
    {
        Row r(T("Botões mostrados na tela", "On-screen buttons"), nullptr, 0.5f);
        const char *pads[] = {T("Automático", "Automatic"), "PlayStation", "Xbox"};
        if (pn_ui::segments("botoes", &g_cfg.buttons, pads, 3)) g_step = 6;
    }
    {
        Row r(T("Ritmo do jogo", "Game speed"), T("50 Hz é o da versão europeia; 60 Hz é mais fluido e ~20% mais rápido", "50 Hz is the European speed; 60 Hz is smoother and ~20% faster"), 0.5f);
        const char *rates[] = {"60 Hz", "50 Hz"};
        int i = g_cfg.hz60 ? 0 : 1;
        if (pn_ui::segments("ritmo", &i, rates, 2)) g_cfg.hz60 = i == 0;
        restart_note(g_cfg.hz60 != g_start_hz60);
    }
    pn_ui::end_card();

    pn_ui::begin_card("idioma", T("Menu e idioma", "Menu and language"));
    {
        Row r(T("Cor do menu", "Menu color"), nullptr, 0.5f);
        const pn_ui::Theme &now = pn_ui::kThemes[g_cfg.theme];
        if (ImGui::BeginCombo("##tema", T(now.pt, now.en))) {
            for (int i = 0; i < pn_ui::kThemeCount; ++i) {
                const ImVec2 at = ImGui::GetCursorScreenPos();
                if (ImGui::Selectable((std::string("     ") + T(pn_ui::kThemes[i].pt, pn_ui::kThemes[i].en)).c_str(), i == g_cfg.theme)) g_theme_wanted = g_cfg.theme = i;
                ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(at.x + 9.0f * g_scale, at.y + ImGui::GetTextLineHeight() * 0.5f), 6.0f * g_scale, pn_ui::kThemes[i].accent);
            }
            ImGui::EndCombo();
        }
    }
    portuguese_toggle();
    {
        Row r("Menu", nullptr, 0.5f);
        const char *languages[] = {T("Automático", "Automatic"), "Português", "English"};
        pn_ui::segments("idioma", &g_cfg.language, languages, 3);
    }
    pn_ui::end_card();
}

void page_display() {
    const int displays = std::max(1, SDL_GetNumVideoDisplays());
    const int disp = display_index();
    pn_ui::begin_card("tela");
    {
        Row r(T("Modo de exibição", "Display mode"), T("F11 troca durante o jogo", "F11 switches while playing"), 0.5f);
        const char *modes[] = {T("Janela", "Window"), T("Tela cheia", "Fullscreen")};
        if (pn_ui::segments("modo", &g_cfg.display_mode, modes, 2)) apply_display(true);
    }
    {
        Row r("Monitor", nullptr, 0.5f);
        const std::string current = std::to_string(disp + 1) + ": " + (SDL_GetDisplayName(disp) ? SDL_GetDisplayName(disp) : "monitor");
        if (ImGui::BeginCombo("##monitor", current.c_str())) {
            for (int i = 0; i < displays; ++i) {
                SDL_DisplayMode dm{};
                SDL_GetDesktopDisplayMode(i, &dm);
                const std::string name = std::to_string(i + 1) + ": " + (SDL_GetDisplayName(i) ? SDL_GetDisplayName(i) : "monitor") + "  (" + std::to_string(dm.w) + " x " + std::to_string(dm.h) + ")";
                if (ImGui::Selectable(name.c_str(), i == disp)) { g_cfg.monitor = i; apply_display(true); }
            }
            ImGui::EndCombo();
        }
    }
    {
        Row r(T("Resolução", "Resolution"), nullptr, 0.5f);
        SDL_DisplayMode desk{};
        SDL_GetDesktopDisplayMode(disp, &desk);
        if (g_cfg.display_mode == 0) {
            // tamanhos de janela que cabem no monitor, na proporcao da imagem
            const std::string cur = std::to_string(g_cfg.window_w) + " x " + std::to_string(g_cfg.window_h);
            if (ImGui::BeginCombo("##janela", cur.c_str())) {
                for (const int h : {480, 600, 720, 768, 864, 900, 960, 1080, 1200, 1440, 1600, 2160}) {
                    const int w = g_cfg.widescreen ? h * 16 / 9 : h * 4 / 3;
                    if (w > desk.w || h > desk.h - 40) continue;
                    const std::string name = std::to_string(w) + " x " + std::to_string(h);
                    if (ImGui::Selectable(name.c_str(), w == g_cfg.window_w && h == g_cfg.window_h)) { g_cfg.window_w = w; g_cfg.window_h = h; apply_display(true); }
                }
                ImGui::EndCombo();
            }
        } else {
            ImGui::AlignTextToFramePadding();
            ImGui::Text(T("A do monitor: %d x %d, %d Hz", "Same as the monitor: %d x %d, %d Hz"), desk.w, desk.h, desk.refresh_rate);
        }
    }
    {
        const char *names[] = {"60", "120", "144", T("Do monitor", "Monitor")};
        Row r(T("Quadros por segundo", "Frames per second"), T("Acima de 60, o jogo cria os quadros do meio e o movimento fica mais liso. O controle responde cerca de 0,03 s mais tarde", "Above 60, in-between frames are created and motion gets smoother. Controls respond about 0.03 s later"), 0.5f);
        if (pn_ui::segments("quadros", &g_cfg.screen_rate, names, 4)) apply_rate(g_cfg.screen_rate);
    }
    if (const int hz = pn_ritmo::refresh(); g_cfg.screen_rate && hz > 0 && hz < (g_cfg.screen_rate == 2 ? 143 : g_cfg.screen_rate == 1 ? 119 : 75)) {
        char text[200];
        std::snprintf(text, sizeof text, T("Este monitor está em %d Hz no Windows e só mostra %d quadros por segundo. Se ele aceitar mais, mude em Configurações > Tela > Tela avançada.", "This monitor is set to %d Hz in Windows and only shows %d frames per second. If it supports more, change it in Settings > Display > Advanced display."), hz, hz);
        pn_ui::note(text);
    }
    { Row r(T("Sincronização vertical (VSync)", "Vertical sync (VSync)"), T("A imagem não rasga; os quadros acompanham a tela", "No tearing; frames follow the screen")); if (pn_ui::toggle("vsync", &g_cfg.vsync)) apply_vsync(); }
    { Row r(T("Mostrar os quadros por segundo", "Show frames per second")); pn_ui::toggle("fps", &g_cfg.show_fps); }
    pn_ui::end_card();
}

void page_audio() {
    pn_ui::begin_card("audio");
    { Row r(T("Volume geral", "Master volume"), T("Vale para o UN5 e para a expansão", "For UN5 and the expansion"), 0.5f); ImGui::SliderInt("##volume", &g_cfg.volume, 0, 100, "%d%%"); }
    { Row r(T("Sem som", "Mute")); pn_ui::toggle("mudo", &g_cfg.mute); }
    {
        Row r(T("Saída de áudio", "Audio output"), nullptr, 0.5f);
        const auto pick = [](const std::string &name) {
            g_cfg.audio_device = name;
            std::lock_guard<std::mutex> lock(g_pending_mutex);
            g_pending_audio = true;
        };
        const std::string cur = g_cfg.audio_device.empty() ? std::string(T("Padrão do sistema", "System default")) : g_cfg.audio_device;
        if (ImGui::BeginCombo("##saida", cur.c_str())) {
            if (ImGui::Selectable(T("Padrão do sistema", "System default"), g_cfg.audio_device.empty())) pick("");
            for (int i = 0; i < SDL_GetNumAudioDevices(0); ++i)
                if (const char *n = SDL_GetAudioDeviceName(i, 0); n && ImGui::Selectable(n, g_cfg.audio_device == n)) pick(n);
            ImGui::EndCombo();
        }
    }
    if (!g_launcher) pn_ui::note(T("O som fica pausado enquanto este menu está aberto.", "Sound is paused while this menu is open."));
    pn_ui::end_card();
}

void page_controls() {
    pn_ui::begin_card("controle");
    { Row r(T("Vibração", "Vibration")); pn_ui::toggle("vibra", &g_cfg.vibration); }
    { Row r(T("Zona morta dos analógicos", "Stick dead zone"), T("Aumente se o personagem anda sozinho", "Raise it if the character moves on its own"), 0.5f); ImGui::SliderInt("##zona", &g_cfg.deadzone, 0, 40, "%d%%"); }
    std::string pads;
    int found = 0;
    for (int i = 0; i < SDL_NumJoysticks(); ++i)
        if (SDL_IsGameController(i)) ++found, pads += (found > 1 ? "\n" : "") + std::string(T("Jogador ", "Player ")) + std::to_string(found) + ": " + (SDL_GameControllerNameForIndex(i) ? SDL_GameControllerNameForIndex(i) : "controle");
    { Row r(T("Conectados", "Connected"), nullptr, 0.5f); ImGui::AlignTextToFramePadding(); ImGui::TextWrapped("%s", found ? pads.c_str() : T("Nenhum (usando o teclado)", "None (using the keyboard)")); }
    pn_ui::end_card();

    pn_ui::begin_card("mapa", T("Botões", "Buttons"));
    pn_ui::note(T("Escolha um item e aperte a tecla ou o botão que quer usar. Esc cancela.", "Pick an entry, then press the key or button you want. Esc cancels."));
    if (ImGui::BeginTable("##mapa", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn(T("Comando", "Action"), ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableSetupColumn(T("Teclado", "Keyboard"), ImGuiTableColumnFlags_WidthStretch, 0.30f);
        ImGui::TableSetupColumn(T("Controle", "Controller"), ImGuiTableColumnFlags_WidthStretch, 0.30f);
        ImGui::TableHeadersRow();
        for (const int a : kOrder) {
            ImGui::PushID(a);
            ImGui::TableNextRow();
            ImGui::TableSetColumnIndex(0);
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(action_name(a));
            ImGui::TableSetColumnIndex(1);
            const bool cap_key = g_capture == Capture::key && g_capture_action == a;
            if (ImGui::Button(((cap_key ? std::string(T("aperte uma tecla...", "press a key...")) : key_label(g_cfg.key[a])) + "##t").c_str(), ImVec2(-FLT_MIN, 0))) { g_capture = Capture::key; g_capture_action = a; }
            ImGui::TableSetColumnIndex(2);
            if (has_pad(a)) {
                const bool cap_pad = g_capture == Capture::pad && g_capture_action == a;
                if (ImGui::Button(((cap_pad ? std::string(T("aperte no controle...", "press a button...")) : pad_label(g_cfg.pad[a])) + "##c").c_str(), ImVec2(-FLT_MIN, 0))) { g_capture = Capture::pad; g_capture_action = a; }
            } else {
                ImGui::AlignTextToFramePadding();
                ImGui::TextDisabled("%s", a < 20 ? T("analógico esquerdo", "left stick") : T("analógico direito", "right stick"));
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (pn_ui::button(T("Restaurar o padrão", "Restore defaults"))) g_cfg.default_controls();
    pn_ui::end_card();
}

void page_saves() {
    static int confirm_copy = -1, confirm_slot = 0;
    if (!g_launcher && !pn_heroes::active()) {
        pn_ui::begin_card("estados", T("Salvar em qualquer ponto", "Save anywhere"));
        for (int i = 1; i <= kSlots; ++i) {
            const std::string when = file_time(slot_path(i)), name = T("Espaço ", "Slot ") + std::to_string(i);
            Row r(name.c_str(), when.empty() ? T("Vazio", "Empty") : when.c_str(), 0.55f);
            const float w = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
            if (pn_ui::button(T("Salvar", "Save"), Kind::normal, ImVec2(w, 0))) {
                g_cfg.slot = i;
                if (when.empty()) state_op(false, slot_path(i));
                else confirm_slot = i;
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(when.empty());
            if (pn_ui::button(T("Carregar", "Load"), g_cfg.slot == i && !when.empty() ? Kind::primary : Kind::normal, ImVec2(w, 0))) { g_cfg.slot = i; toggle(); state_op(true, slot_path(i)); }
            ImGui::EndDisabled();
        }
        const std::string undo = file_time("estados/desfazer.sav");
        ImGui::BeginDisabled(undo.empty());
        if (pn_ui::button(T("Desfazer o último carregamento", "Undo the last load"))) { toggle(); state_op(true, "estados/desfazer.sav"); }
        ImGui::EndDisabled();
        const std::string keys = std::string(T("F5 salva e F8 carrega o espaço ", "F5 saves and F8 loads slot ")) + std::to_string(g_cfg.slot) +
                                 T(". Continue salvando também dentro do jogo: versões novas podem não abrir pontos antigos.", ". Keep saving inside the game too: new versions may not open old states.");
        pn_ui::note(keys.c_str());
        if (confirm_slot && !ImGui::IsPopupOpen("###trocar")) ImGui::OpenPopup("###trocar");
        const std::string body = std::string(T("O ponto do espaço ", "The state in slot ")) + std::to_string(confirm_slot) + T(" será trocado pelo de agora.", " will be replaced by the current one.");
        const bool ok = confirm("trocar", T("Trocar o que está salvo?", "Overwrite this slot?"), body.c_str(), T("Trocar", "Overwrite"));
        if (ok) state_op(false, slot_path(confirm_slot));
        if (ok || !ImGui::IsPopupOpen("###trocar")) confirm_slot = 0;
        pn_ui::end_card();
    }
    if (pn_heroes::active()) {
        pn_ui::begin_card("estadosh3", T("Salvar na expansão", "Saving in the expansion"));
        {
            Row r(T("Espaço usado por F5 e F8", "Slot used by F5 and F8"), nullptr, 0.5f);
            const char *names[] = {"1", "2", "3", "4", "5"};
            int i = g_cfg.slot - 1;
            if (pn_ui::segments("vaga", &i, names, kSlots)) g_cfg.slot = i + 1;
        }
        pn_ui::note(T("F5 salva e F8 carrega durante o Heroes 3. Os espaços dele são separados dos do UN5.", "F5 saves and F8 loads while playing Heroes 3. Its slots are separate from UN5's."));
        pn_ui::end_card();
    }
    pn_ui::begin_card("cartao", T("Salvar dentro do UN5", "Saving inside UN5"));
    {
        Row r(T("Salvar e carregar direto", "Save and load directly"), T("\"Carregar jogo\" abre o último save; o ponto de luz do mapa salva na hora", "\"Load Game\" opens your latest save; the light on the map saves at once"));
        if (pn_ui::toggle("direto", &g_cfg.direct_save)) ps2::salvar::set_enabled(g_cfg.direct_save);
    }
    pn_ui::note(T("Desligue para escolher entre os três espaços do memory card, como no PS2.", "Turn it off to pick one of the three memory card slots, as on the PS2."));
    pn_ui::end_card();

    pn_ui::begin_card("avanco", T("Avanço rápido", "Fast forward"));
    { Row r(T("Velocidade", "Speed"), nullptr, 0.5f); const char *names[] = {"2x", "3x", "4x", "5x"}; int i = g_cfg.fast_speed - 2; if (pn_ui::segments("vel", &i, names, 4)) g_cfg.fast_speed = i + 2; }
    { const std::string key = std::string(T("Tecla: ", "Key: ")) + key_label(g_cfg.key[kFast]); Row r(T("Apertar uma vez liga e desliga", "Press once to toggle"), key.c_str()); pn_ui::toggle("alterna", &g_cfg.fast_toggle); }
    pn_ui::end_card();

    pn_ui::begin_card("copias", T("Cópias do memory card do UN5", "UN5 memory card backups"));
    { Row r(T("Copiar a cada vez que o jogo salva", "Back up every time the game saves"), T("Guarda as 10 últimas, na pasta save/copias", "Keeps the last 10, in the save/copias folder")); pn_ui::toggle("copias", &g_cfg.backup); }
    if (g_copies_stale.exchange(false)) g_copies = list_copies();
    for (int i = 0; i < static_cast<int>(g_copies.size()); ++i) {
        const std::string &n = g_copies[static_cast<std::size_t>(i)];  // un5_AAAA-MM-DD_HH-MM-SS.ps2
        const std::string when = english() ? n.substr(4, 10) + "  " + n.substr(15, 2) + ":" + n.substr(18, 2) + ":" + n.substr(21, 2)
                                           : n.substr(12, 2) + "/" + n.substr(9, 2) + "/" + n.substr(4, 4) + "  " + n.substr(15, 2) + ":" + n.substr(18, 2) + ":" + n.substr(21, 2);
        Row r(when.c_str(), nullptr, 0.32f);
        if (pn_ui::button(T("Restaurar", "Restore"), Kind::normal, ImVec2(-FLT_MIN, 0))) confirm_copy = i;
    }
    if (confirm_copy >= 0 && !ImGui::IsPopupOpen("###restaurar")) ImGui::OpenPopup("###restaurar");
    const bool ok = confirm("restaurar", T("Restaurar esta cópia?", "Restore this backup?"), T("O save atual também será guardado como cópia, então dá para voltar atrás.", "The current save is backed up too, so you can go back."), T("Restaurar", "Restore"));
    if (ok && confirm_copy < static_cast<int>(g_copies.size())) restore_copy(std::string(g_copies[static_cast<std::size_t>(confirm_copy)]));
    if (ok || !ImGui::IsPopupOpen("###restaurar")) confirm_copy = -1;
    pn_ui::end_card();
}

void page_about() {
    pn_ui::begin_card("projeto", "Projeto Amaterasu");
    pn_ui::text(T("Porte de fã, gratuito, feito para quem tem o próprio jogo. Nenhum arquivo do jogo vem junto. Naruto Shippuden e os jogos Ultimate Ninja pertencem aos seus donos; este projeto não tem ligação com eles.",
                  "A free fan port for people who own the games. No game files are included. Naruto Shippuden and the Ultimate Ninja games belong to their owners; this project is not affiliated with them."), 16.0f, pn_ui::kText);
    pn_ui::note(T("Versão " AMATERASU_VERSAO, "Version " AMATERASU_VERSAO));
    { Row r(T("Avisar quando sair uma versão nova", "Tell me when a new version is out"), T("Pergunta ao GitHub ao abrir o jogo; não envia nada seu", "Asks GitHub when the game opens; sends nothing about you")); pn_ui::toggle("novidade", &g_cfg.news); }
    if (pn_rede::discord_possible()) { Row r(T("Mostrar no Discord", "Show on Discord"), T("Seus amigos veem que você está jogando", "Your friends see that you are playing")); pn_ui::toggle("discord", &g_cfg.discord); }
    pn_ui::end_card();
    pn_ui::begin_card("teclas", T("Teclas", "Keys"));
    pn_ui::note(T("F1 ou Esc  -  este menu (no controle: L3 + R3 juntos, botão PS ou Guide)\nF4  -  texturas HD do UN5\nF5 e F8  -  salvar e carregar o ponto\nF9  -  foto da tela, na pasta capturas\nF11  -  janela ou tela cheia\nNo controle, dentro do menu: L3 liga as texturas HD, R3 mostra os quadros, Select tira a foto",
                  "F1 or Esc  -  this menu (controller: L3 + R3 together, PS or Guide button)\nF4  -  UN5 HD textures\nF5 and F8  -  save and load state\nF9  -  screenshot, in the \"capturas\" folder\nF11  -  window or fullscreen\nOn a controller, inside the menu: L3 toggles HD textures, R3 shows the frame rate, Select takes the screenshot"));
    if (!g_launcher && pn_ui::button(T("Tirar foto (F9)", "Take a screenshot (F9)"))) mark_problem();
    pn_ui::end_card();
    pn_ui::begin_card("creditos", T("Créditos", "Credits"));
    pn_ui::note(T("Motor do UN5: PS2 Web Recomp (licença MIT), com mudanças nossas.\nExpansão: PPSSPP, de Henrik Rydgård e colaboradores (GPL 2.0 ou posterior, ppsspp.org), com mudanças nossas.\n"
                  "Interface: Dear ImGui, de Omar Cornut (MIT). Janela, som e controles: SDL2.\nTela larga: ElHecht. Texturas HD do UN5: yamijpg. Texturas HD do Heroes 3: MESKH4H4.\nTexturas refeitas: rede do Real-ESRGAN, de Xintao Wang e outros (BSD-3).\nAs licenças completas estão na pasta creditos.",
                  "UN5 engine: PS2 Web Recomp (MIT license), with our changes.\nExpansion: PPSSPP, by Henrik Rydgård and contributors (GPL 2.0 or later, ppsspp.org), with our changes.\n"
                  "Interface: Dear ImGui, by Omar Cornut (MIT). Window, sound and controllers: SDL2.\nWidescreen: ElHecht. UN5 HD textures: yamijpg. Heroes 3 HD textures: MESKH4H4.\nUpscaled textures: Real-ESRGAN network, by Xintao Wang and others (BSD-3).\nFull licenses are in the \"creditos\" folder."));
    pn_ui::end_card();
}

struct PageInfo { pn_ui::Icon icon; const char *pt, *en, *pt_sub, *en_sub; };
const PageInfo kInfo[kPages] = {
    {pn_ui::Icon::home, "Início", "Home", "", ""},
    {pn_ui::Icon::scroll, "Expansão Heroes 3", "Heroes 3 expansion", "", ""},
    {pn_ui::Icon::picture, "Gráficos", "Graphics", "Imagem do Ultimate Ninja 5", "Ultimate Ninja 5 picture"},
    {pn_ui::Icon::gauge, "Desempenho", "Performance", "Como o jogo está rodando neste PC", "How the game is running on this PC"},
    {pn_ui::Icon::screen, "Tela", "Display", "Vale para o UN5 e para a expansão", "For UN5 and the expansion"},
    {pn_ui::Icon::sound, "Áudio", "Audio", "", ""},
    {pn_ui::Icon::pad, "Controles", "Controls", "Os mesmos botões valem para o UN5 e para a expansão", "The same buttons work in UN5 and in the expansion"},
    {pn_ui::Icon::save, "Salvar", "Saves", "", ""},
    {pn_ui::Icon::info, "Sobre", "About", "", ""}};

bool page_visible(int p) { return p != kHeroes || pn_heroes::available(); }

bool side_item(int p) {
    using namespace pn_ui;
    const float h = 42.0f * g_scale, w = ImGui::GetContentRegionAvail().x;
    ImGui::PushID(p);
    const bool pressed = ImGui::InvisibleButton("pagina", ImVec2(w, h), ImGuiButtonFlags_EnableNav);
    if (g_focus == p) { pn_ui::focus_last(); g_focus = -1; }
    if (g_page == p && ImGui::IsWindowAppearing()) ImGui::SetItemDefaultFocus();
    static int focused = -1;
    bool pick = pressed;
    if (ImGui::IsItemFocused()) { if (focused != p && ImGui::GetIO().NavVisible) pick = true; focused = p; }
    else if (focused == p) focused = -1;
    const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
    ImDrawList *d = ImGui::GetWindowDrawList();
    const bool sel = g_page == p, hot = ImGui::IsItemHovered();
    if (sel || hot) d->AddRectFilled(a, b, ImGui::GetColorU32(sel ? ((pn_ui::kAccent & 0x00FFFFFFu) | (34u << 24)) : IM_COL32(255, 255, 255, 12)), 9.0f * g_scale);
    if (sel) d->AddRectFilled(ImVec2(a.x, a.y + h * 0.25f), ImVec2(a.x + 3.5f * g_scale, b.y - h * 0.25f), ImGui::GetColorU32(kAccent), 2.0f * g_scale);
    const ImU32 col = ImGui::GetColorU32(sel ? kAccent : hot ? kText : IM_COL32(186, 191, 205, 255));
    icon(d, kInfo[p].icon, ImVec2(a.x + 24.0f * g_scale, (a.y + b.y) * 0.5f), 8.5f * g_scale, col);
    ImFont *f = sel && bold ? bold : font;
    const float px = 16.5f * g_scale;
    d->AddText(f, px, ImVec2(a.x + 46.0f * g_scale, (a.y + b.y - px) * 0.5f - 1.0f * g_scale), sel ? ImGui::GetColorU32(kText) : col, T(kInfo[p].pt, kInfo[p].en));
    ImGui::PopID();
    return pick;
}

void draw_menu(float w, float h) {
    const float k = g_launcher ? 1.0f : std::min(1.0f, static_cast<float>(SDL_GetTicks() - g_opened_at) / 140.0f), ease = 1.0f - (1.0f - k) * (1.0f - k);
    ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), g_launcher ? IM_COL32(11, 12, 18, 255) : IM_COL32(4, 5, 9, static_cast<int>(170.0f * ease)));
    const ImVec2 size(std::min(w * 0.94f, 1120.0f * g_scale), std::min(h * 0.92f, 660.0f * g_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, ease);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0, 0));
    ImGui::SetNextWindowPos(ImVec2(w * 0.5f, h * 0.5f + (1.0f - ease) * 14.0f * g_scale), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(size, ImGuiCond_Always);
    ImGui::Begin("##configuracoes", nullptr, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const bool popup = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup), busy = popup || g_capture != Capture::none || ImGui::IsAnyItemActive();
    static bool was_busy = false;  // o mesmo toque que fecha uma lista ou solta um controle deslizante nao vale tambem para o menu
    const bool free = !busy && !was_busy;
    was_busy = busy;

    // L1 / R1 (ou Page Up / Page Down) trocam de pagina
    int step = 0;
    if (free && (ImGui::IsKeyPressed(ImGuiKey_GamepadR1, false) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false))) step = 1;
    if (free && (ImGui::IsKeyPressed(ImGuiKey_GamepadL1, false) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false))) step = -1;
    if (static Uint32 seen = 0; seen != g_opened_at) {  // aberto pelo controle: ja comeca com o destaque na pagina atual
        seen = g_opened_at;
        if (pn_controle::any()) { g_focus = g_page; ImGui::SetNavCursorVisible(true); }
    }
    // os outros botoes do controle
    const auto tap = [&](ImGuiKey k) { return free && ImGui::IsKeyPressed(k, false); };
    if (tap(ImGuiKey_GamepadFaceUp)) g_page_wanted = g_focus = kHome;
    if (tap(ImGuiKey_GamepadFaceLeft) && !g_launcher && !pn_heroes::active()) compare_start(kAll);
    if (tap(ImGuiKey_GamepadBack) && !g_launcher) mark_problem();
    static Uint32 opened = 0;
    static bool loose = false;  // L3 + R3 abriram o menu: so valem como atalho depois de soltar os dois
    if (opened != g_opened_at) opened = g_opened_at, loose = false;
    if (!ImGui::IsKeyDown(ImGuiKey_GamepadL3) && !ImGui::IsKeyDown(ImGuiKey_GamepadR3)) loose = true;
    if (loose && tap(ImGuiKey_GamepadL3)) toggle_hd();
    if (loose && tap(ImGuiKey_GamepadR3)) { g_cfg.show_fps = !g_cfg.show_fps; toast(g_cfg.show_fps ? T("Quadros por segundo: ligado", "Frames per second: on") : T("Quadros por segundo: desligado", "Frames per second: off")); }
    if (tap(ImGuiKey_GamepadStart)) { if (g_launcher) g_play = true; else toggle(); }
    if (step) { int p = g_page; do p = (p + step + kPages) % kPages; while (!page_visible(p)); g_page_wanted = g_focus = p; }

    // ---- lateral
    const float side = 232.0f * g_scale;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, pn_ui::kSide);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 14.0f * g_scale);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(14.0f * g_scale, 18.0f * g_scale));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f * g_scale, 3.0f * g_scale));
    ImGui::BeginChild("##lateral", ImVec2(side, 0), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor();
    ImGui::Indent(8.0f * g_scale);
    pn_ui::text("AMATERASU", 21.0f, pn_ui::kAccent, true);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() - 5.0f * g_scale);
    pn_ui::text("Naruto UN5", 14.0f, pn_ui::kDim);
    ImGui::Unindent(8.0f * g_scale);
    ImGui::Dummy(ImVec2(0, 10.0f * g_scale));
    // Com o destaque dentro da pagina, subir e descer ficam nela. Bola / B ou a seta para a esquerda voltam para ca
    const bool inside = !ImGui::IsWindowFocused() && ImGui::GetIO().NavVisible && g_focus < 0;
    static unsigned left_from = 0;  // esquerda sem nada para la: volta para a lista de paginas
    if (left_from && inside && left_from == pn_ui::focused()) g_focus = g_page;
    left_from = inside && free && (ImGui::IsKeyPressed(ImGuiKey_LeftArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadLeft, false)) ? pn_ui::focused() : 0;
    bool close = free && ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false);  // Bola / B: sai da pagina; na lista, volta ao jogo
    if (close && inside) g_focus = g_page, close = false;
    for (int p = 0; p < kPages; ++p) {
        if (!page_visible(p)) continue;
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav, g_enter || (inside && p != g_focus));
        const bool picked = side_item(p);
        ImGui::PopItemFlag();
        if (picked) {
            if (p == g_page && !g_enter && ImGui::IsItemFocused() && ImGui::GetIO().NavVisible && (ImGui::IsKeyPressed(ImGuiKey_GamepadFaceDown, false) || ImGui::IsKeyPressed(ImGuiKey_Enter, false))) g_enter = 5;  // X / A na pagina ja aberta: entra nela
            g_page_wanted = p;
        }
    }
    if (!g_enter && !popup && ImGui::IsWindowFocused() && ImGui::GetIO().NavVisible && (ImGui::IsKeyPressed(ImGuiKey_RightArrow, false) || ImGui::IsKeyPressed(ImGuiKey_GamepadDpadRight, false))) g_enter = 5;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, inside || g_enter);
    const float bh = ImGui::GetFontSize() + 16.0f * g_scale, sp = 6.0f * g_scale;
    ImGui::SetCursorPosY(size.y - 18.0f * g_scale - bh * 2 - sp);
    if (g_launcher) { if (pn_ui::button(T("Jogar agora", "Play now"), Kind::primary, ImVec2(-FLT_MIN, bh))) g_play = true; }
    else if (pn_ui::button(T("Voltar ao jogo", "Back to game"), Kind::primary, ImVec2(-FLT_MIN, bh))) toggle();
    ImGui::SetCursorPosY(size.y - 18.0f * g_scale - bh);
    if (pn_ui::button(g_launcher ? T("Sair", "Quit") : T("Sair do jogo", "Quit game"), Kind::quiet, ImVec2(-FLT_MIN, bh))) { if (g_launcher) quit_program(false); else g_confirm_quit = true; }
    if (g_confirm_quit) { ImGui::OpenPopup("###sair"); g_confirm_quit = false; }
    if (confirm("sair", T("Sair do jogo?", "Quit the game?"), T("O que não foi salvo no memory card do UN5 será perdido. A expansão guarda o ponto sozinha.", "Anything not saved to UN5's memory card will be lost. The expansion keeps its point by itself."), T("Sair", "Quit"))) quit_program(false);
    ImGui::PopItemFlag();
    ImGui::EndChild();
    ImGui::SameLine(0, 0);

    // ---- pagina
    if (g_page_wanted >= 0 && g_page_wanted != g_page) { g_page = g_page_wanted; ImGui::SetNextWindowScroll(ImVec2(0, 0)); }
    g_page_wanted = -1;
    ImGui::PushStyleColor(ImGuiCol_ChildBg, IM_COL32(0, 0, 0, 0));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(26.0f * g_scale, 20.0f * g_scale));
    const float foot = 34.0f * g_scale;
    ImGui::BeginChild("##pagina", ImVec2(0, size.y - foot), ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_NavFlattened);
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();
    const PageInfo &info = kInfo[g_page];
    if (g_enter) {  // passa por um ponto invisivel no alto da pagina e desce para o primeiro item
        if (g_enter == 5) ImGui::SetScrollY(0);
        const ImVec2 here = ImGui::GetCursorPos();
        ImGui::InvisibleButton("##entrada", ImVec2(40.0f * g_scale, 1.0f), ImGuiButtonFlags_EnableNav);
        if (g_enter == 5) pn_ui::focus_last();
        ImGui::SetCursorPos(here);
        if (g_enter == 3) ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, true);
        if (g_enter == 1) ImGui::GetIO().AddKeyEvent(ImGuiKey_DownArrow, false);
        --g_enter;
    }
    if (!popup) {  // analogico direito rola; L2 e R2 pulam quase uma tela
        float move = pn_controle::axis(SDL_CONTROLLER_AXIS_RIGHTY) * 1100.0f * g_scale * ImGui::GetIO().DeltaTime;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadR2)) move += ImGui::GetWindowHeight() * 0.7f;
        if (ImGui::IsKeyPressed(ImGuiKey_GamepadL2)) move -= ImGui::GetWindowHeight() * 0.7f;
        if (move != 0.0f) ImGui::SetScrollY(std::clamp(ImGui::GetScrollY() + move, 0.0f, ImGui::GetScrollMaxY()));
    }
    pn_ui::page_title(g_page == kHome ? T("Bem-vindo de volta", "Welcome back") : T(info.pt, info.en), T(info.pt_sub, info.en_sub));
    switch (g_page) {
    case kHome: page_home(); break;
    case kHeroes: pn_heroes::tab(g_launcher); break;
    case kGraphics: page_graphics(); break;
    case kPerformance: page_performance(); break;
    case kDisplay: page_display(); break;
    case kAudio: page_audio(); break;
    case kControls: page_controls(); break;
    case kSaves: page_saves(); break;
    default: page_about(); break;
    }
    ImGui::EndChild();

    // ---- rodape
    const ImVec2 at(ImGui::GetWindowPos().x + side + 26.0f * g_scale, ImGui::GetWindowPos().y + size.y - foot + 8.0f * g_scale);
    ImDrawList *d = ImGui::GetWindowDrawList();
    std::string keys = T("F1  fechar      Page Up / Page Down  mudar de página      F9  foto da tela", "F1  close      Page Up / Page Down  change page      F9  screenshot");
    if (pn_controle::any()) {
        const bool ps = playstation_names();
        const auto add = [&](const char *sony, const char *other, const char *what) { keys += std::string(ps ? sony : other) + "  " + what + "      "; };
        keys.clear();
        add("X", "A", T("escolher", "select"));
        add(T("Bola", "Circle"), "B", T("voltar", "back"));
        add(T("Quadrado", "Square"), "X", T("comparar", "compare"));
        add(T("Triângulo", "Triangle"), "Y", T("início", "home"));
        add("L1 R1", "LB RB", T("página", "page"));
        add("L2 R2", "LT RT", T("rolar", "scroll"));
        add("Options", "Menu", T("jogar", "play"));
    }
    d->AddText(g_font, 13.0f * g_scale, at, ImGui::GetColorU32(pn_ui::kDim), keys.c_str());
    const ImVec2 v = g_font->CalcTextSizeA(13.0f * g_scale, 9999.0f, 0.0f, AMATERASU_VERSAO);
    d->AddText(g_font, 13.0f * g_scale, ImVec2(ImGui::GetWindowPos().x + size.x - 26.0f * g_scale - v.x, at.y), ImGui::GetColorU32(pn_ui::kDim), AMATERASU_VERSAO);

    // fim da historia do UN5: ela continua no Heroes 3
    if (g_invite) { g_invite = false; ImGui::OpenPopup("###convite"); }
    if (confirm("convite", T("A história continua", "The story goes on"),
                pn_heroes::ready() ? T("Você terminou a história do Ultimate Ninja 5. Ela segue no Ultimate Ninja Heroes 3: Hidan e Kakuzu, a Aldeia da Lua e o caminho do Sasuke até o Itachi.\n\nQuer continuar agora? O UN5 fica guardado aqui, e você pode abrir a expansão depois pelo F1.",
                                       "You finished Ultimate Ninja 5's story. It goes on in Ultimate Ninja Heroes 3: Hidan and Kakuzu, the Hidden Moon Village and Sasuke's road to Itachi.\n\nContinue now? UN5 stays right here, and you can open the expansion later from F1.")
                                   : T("Você terminou a história do Ultimate Ninja 5. Ela segue no Ultimate Ninja Heroes 3, com a sua própria cópia de PSP.\n\nQuer ver como preparar a expansão?",
                                       "You finished Ultimate Ninja 5's story. It goes on in Ultimate Ninja Heroes 3, using your own PSP copy.\n\nWant to see how to set up the expansion?"),
                pn_heroes::ready() ? T("Continuar a história", "Continue the story") : T("Ver como", "Show me"), T("Agora não", "Not now"))) {
        if (pn_heroes::ready()) pn_heroes::open(pn_heroes::has_saved());
        else g_page_wanted = kHeroes;
    }

    if (close && !g_launcher) toggle();
    ImGui::End();
    ImGui::PopStyleVar();
}

void draw_corner(float w) {
    const int fast = fast_speed();
    std::string text;
    if (g_cfg.show_fps) text += std::to_string(static_cast<int>(ImGui::GetIO().Framerate + 0.5f)) + " fps\n";
    if (fast > 1 && !pn_capitulo::navigating()) text += ">> " + std::to_string(fast) + "x\n";
    if (SDL_GetTicks() < g_toast_until) text += g_toast + "\n";
    if (text.empty()) return;
    text.pop_back();
    // desenhado por cima de tudo: com o menu aberto, o aviso ficava escondido atras dele
    ImDrawList *d = ImGui::GetForegroundDrawList();
    const ImVec2 size = ImGui::CalcTextSize(text.c_str());
    const float pad = 9.0f * g_scale, x1 = w - 12.0f * g_scale, y0 = 12.0f * g_scale;
    const ImVec2 a(x1 - size.x - 2 * pad, y0), b(x1, y0 + size.y + 1.4f * pad);
    d->AddRectFilled(a, b, IM_COL32(16, 16, 20, g_open.load() ? 235 : 150), 6.0f * g_scale);
    d->AddText(ImVec2(a.x + pad, a.y + 0.7f * pad), IM_COL32(240, 240, 240, 255), text.c_str());
}

bool overlay_wants() {
    using ps2::salvar::Aviso;
    switch (ps2::salvar::take_notice()) {
    case Aviso::salvando: toast(T("Salvando...", "Saving..."), 15000); break;
    case Aviso::salvou: toast(T("Jogo salvo", "Game saved"), 2500); break;
    case Aviso::carregando: toast(T("Carregando o último save...", "Loading your latest save..."), 15000); break;
    case Aviso::carregou: toast(T("Último save carregado", "Latest save loaded"), 2500); break;
    case Aviso::parou: g_toast_until = 0; break;
    default: break;
    }
    return g_imgui && (g_open.load() || pn_capitulo::wants() || pn_heroes::active() || g_cfg.show_fps || fast_speed() > 1 || SDL_GetTicks() < g_toast_until);
}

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
        pn_ui::apply_style(scale);
    }
    ImGui_ImplWGPU_NewFrame();
    ImGui_ImplSDL2_NewFrame();
    pn_controle::stick_moves(g_open.load() && g_capture == Capture::none);
    ImGui::NewFrame();
    pn_capitulo::draw(static_cast<float>(width), static_cast<float>(height), g_font, g_font_bold, g_scale);
    pn_heroes::draw(static_cast<float>(width), static_cast<float>(height));
    if (g_theme_wanted >= 0) { pn_ui::set_theme(g_theme_wanted); g_theme_wanted = -1; }
    if (g_open.load() && g_cmp.on) draw_compare(static_cast<float>(width), static_cast<float>(height));
    else if (g_open.load()) draw_menu(static_cast<float>(width), static_cast<float>(height));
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
    pn_ui::set_theme(g_cfg.theme);
    if (std::getenv("PN_AUTO")) {  // primeira vez neste PC
        const ps2::gs::gpu::Card card = ps2::gs::gpu::card();
        preset(g_cfg, card.integrated || card.software ? 0 : 2);
        g_cfg.scale = g_start_scale = static_cast<int>(card.scale);
        g_cfg.auto_tune = true;
        apply_picture(g_cfg);
        save();
        std::fprintf(stderr, "[pn] qualidade escolhida pela placa: %s, %dx\n", card.integrated || card.software ? "leve" : "maximo", g_cfg.scale);
    }
    const char *windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    std::error_code ec;
    if (std::filesystem::exists(fonts + "segoeui.ttf", ec)) g_font = io.Fonts->AddFontFromFileTTF((fonts + "segoeui.ttf").c_str(), 20.0f);
    if (std::filesystem::exists(fonts + "segoeuib.ttf", ec)) g_font_bold = io.Fonts->AddFontFromFileTTF((fonts + "segoeuib.ttf").c_str(), 20.0f);
    if (!g_font) g_font = io.Fonts->AddFontDefault();
    io.FontDefault = g_font;
    pn_ui::font = g_font;
    pn_ui::bold = g_font_bold;
    if (!ImGui_ImplSDL2_InitForOther(window)) return;
    ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);  // qualquer controle ligado mexe no menu
    pn_ui::plain_navigation();
    g_imgui = true;
    pn_capitulo::english = english;
    pn_capitulo::volume = [] { return g_cfg.mute ? 0.0f : static_cast<float>(g_cfg.volume) / 100.0f; };
    pn_capitulo::toast = [](const std::string &t) { toast(t, 6000); };
    pn_capitulo::close_menu = [] { if (g_open.load()) toggle(); };
    pn_heroes::english = english;
    pn_heroes::volume = pn_capitulo::volume;
    pn_heroes::menu_open = [] { return g_open.load(); };
    pn_heroes::speed = [] { return g_fast.load(std::memory_order_relaxed) ? g_cfg.fast_speed : 1; };
    pn_heroes::toast = pn_capitulo::toast;
    pn_heroes::close_menu = pn_capitulo::close_menu;
    pn_heroes::window = [] { return g_window; };
    pn_heroes::open_audio = [](const SDL_AudioSpec &want, SDL_AudioSpec &have) {
        SDL_AudioDeviceID d = 0;
        if (!g_cfg.audio_device.empty()) d = SDL_OpenAudioDevice(g_cfg.audio_device.c_str(), 0, &want, &have, 0);
        return d ? d : SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    };
    ps2::gs::gpu::set_overlay(overlay_wants, overlay_draw);
    apply_vsync();
    toast(pn_controle::any() ? T("F1 ou L3 + R3: configurações e expansão da história", "F1 or L3 + R3: settings and story expansion") : T("F1: configurações e expansão da história", "F1: settings and story expansion"), 7000);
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
        if (g_cmp.on && (sc == SDL_SCANCODE_F1 || sc == SDL_SCANCODE_ESCAPE)) { compare_stop(); return true; }
        if (sc == SDL_SCANCODE_F1 || (sc == SDL_SCANCODE_ESCAPE && !(g_open && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)))) {
            if (g_imgui) toggle();
            return true;
        }
        if (sc == SDL_SCANCODE_F9) {
            mark_problem();
            return true;
        }
        if (sc == SDL_SCANCODE_F4 && g_hd_available) {
            toggle_hd();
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
    if (e.type == SDL_CONTROLLERBUTTONDOWN) {
        const auto b = e.cbutton.button;
        bool open = b == SDL_CONTROLLER_BUTTON_GUIDE || b == SDL_CONTROLLER_BUTTON_TOUCHPAD;
        // L3 e R3 juntos abrem o menu em qualquer controle (o botao do meio costuma ser do Windows ou do Steam)
        if (!g_open.load() && (b == SDL_CONTROLLER_BUTTON_LEFTSTICK || b == SDL_CONTROLLER_BUTTON_RIGHTSTICK))
            if (SDL_GameController *pad = SDL_GameControllerFromInstanceID(e.cbutton.which))
                open = SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_LEFTSTICK) && SDL_GameControllerGetButton(pad, SDL_CONTROLLER_BUTTON_RIGHTSTICK);
        if (open) {
            if (g_cmp.on) compare_stop();
            else if (g_imgui) toggle();
            return true;
        }
    }
    // controle ligado ou desligado com o menu fechado: o menu tambem precisa saber
    if (g_imgui && !g_open.load() && (e.type == SDL_CONTROLLERDEVICEADDED || e.type == SDL_CONTROLLERDEVICEREMOVED)) ImGui_ImplSDL2_ProcessEvent(&e);
    if (!g_imgui) return false;
    if (!g_open.load() && pn_capitulo::scene()) {
        std::uint16_t bits = 0;
        if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) bits = key_bits(e.key.keysym.scancode);
        if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) bits = pad_bits(e.cbutton.button);
        if (pn_capitulo::process_event(e, (bits >> 14) & 1, (bits >> 3) & 1)) return true;
    }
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
    if (!paused()) return;
    const Uint32 now = SDL_GetTicks();
    if (now - g_last_again < 16u) return;
    g_last_again = now;
    ps2::gs::present_again();
}

}  // namespace pn_menu
