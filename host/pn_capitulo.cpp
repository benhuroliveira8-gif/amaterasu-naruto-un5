#include "pn_capitulo.hpp"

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
#include <sstream>
#include <vector>

#include "../runtime/src/pn_arco.hpp"
#include "imgui.h"
#include "imgui_internal.h"
#include "ps2/memory.hpp"
#include "ps2/state_request.hpp"
#include "ps2/system.hpp"

namespace pn_capitulo {
bool (*english)() = [] { return false; };
float (*volume)() = [] { return 1.0f; };
void (*toast)(const std::string &) = [](const std::string &) {};
void (*close_menu)() = [] {};

namespace {
const char *T(const char *pt, const char *en) { return english() ? en : pt; }

// ---------------- roteiro ----------------
struct Line { char op; std::vector<std::string> a; int i(std::size_t n) const { return n < a.size() ? std::atoi(a[n].c_str()) : 0; } };
std::vector<Line> g_script;
struct Part { std::size_t at; std::string pt, en; };
std::vector<Part> g_parts;

void parse() {
    static bool done = false;
    if (done) return;
    done = true;
    const std::string text = pn_arco::chapter_script();
    std::istringstream in(text);
    for (std::string s; std::getline(in, s);) {
        if (s.empty()) continue;
        Line l;
        l.op = s[0];
        for (std::size_t p = 1; p < s.size() && s[p] == '\t';) {
            const std::size_t q = std::min(s.find('\t', p + 1), s.size());
            l.a.push_back(s.substr(p + 1, q - p - 1));
            p = q;
        }
        if (l.op == 'P') g_parts.push_back({g_script.size(), l.a.at(0), l.a.size() > 1 ? l.a[1] : l.a[0]});
        g_script.push_back(std::move(l));
    }
}

// ---------------- progresso ----------------
const char *const kSave = "save/capitulo.ini";
std::size_t g_reached = 0;      // linha mais avancada (inicio de parte ou luta)
std::size_t g_resume = 0;       // onde continuar
bool g_finished = false;
int g_voice = 0;                // 0 = japones, 1 = ingles, 2 = sem voz
bool g_subs_en = false;
std::atomic<bool> g_naruto{true};  // Naruto do Heroes 3 nas lutas do capitulo
bool g_loaded = false;

void load_progress() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream f(kSave);
    for (std::string s; std::getline(f, s);) {
        const auto e = s.find('=');
        if (e == std::string::npos) continue;
        const std::string k = s.substr(0, e);
        const int v = std::atoi(s.c_str() + e + 1);
        if (k == "avanco" && v >= 0) g_reached = static_cast<std::size_t>(v);
        if (k == "continuar" && v >= 0) g_resume = static_cast<std::size_t>(v);
        if (k == "terminou") g_finished = v != 0;
        if (k == "voz") g_voice = std::clamp(v, 0, 2);
        if (k == "legenda_ingles") g_subs_en = v != 0;
        if (k == "naruto_heroes3") g_naruto = v != 0;
    }
    if (g_reached >= g_script.size()) g_reached = 0;
    if (g_resume >= g_script.size()) g_resume = 0;
}
void save_progress() {
    std::error_code ec;
    std::filesystem::create_directories("save", ec);
    std::ofstream f(kSave);
    f << "avanco=" << g_reached << "\ncontinuar=" << g_resume << "\nterminou=" << g_finished << "\nvoz=" << g_voice << "\nlegenda_ingles=" << g_subs_en << "\nnaruto_heroes3=" << g_naruto.load() << "\n";
}

// ---------------- som ----------------
struct Pcm { std::vector<std::int16_t> s; unsigned rate = 22050, ch = 1, loop = 0; double at = 0; bool on = false, looped = false; };
SDL_AudioDeviceID g_dev = 0;
std::mutex g_mix;  // o misturador roda na thread do SDL
Pcm g_music, g_say;
float g_music_gain = 0.0f, g_music_goal = 0.0f;
std::string g_music_name;

Pcm decode(const std::string &name) {
    static const int step[89] = {7,8,9,10,11,12,13,14,16,17,19,21,23,25,28,31,34,37,41,45,50,55,60,66,73,80,88,97,107,118,130,143,157,173,190,209,230,253,279,307,337,371,408,449,494,544,598,658,724,796,876,963,1060,1166,1282,1411,1552,1707,1878,2066,2272,2499,2749,3024,3327,3660,4026,4428,4871,5358,5894,6484,7132,7845,8630,9493,10442,11487,12635,13899,15289,16818,18500,20350,22385,24623,27086,29794,32767};
    static const int next[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    Pcm p;
    pn_arco::Sound s;
    if (!pn_arco::sound(name, s)) return p;
    p.rate = s.rate; p.ch = s.channels; p.loop = s.loop;
    p.s.resize(static_cast<std::size_t>(s.samples) * s.channels);
    int v[2] = {0, 0}, x[2] = {0, 0};
    for (std::size_t i = 0; i < p.s.size(); ++i) {
        const int c = static_cast<int>(i % s.channels), q = (s.data[i >> 1] >> (i & 1 ? 4 : 0)) & 15, st = step[x[c]];
        int d = st >> 3;
        if (q & 4) d += st;
        if (q & 2) d += st >> 1;
        if (q & 1) d += st >> 2;
        v[c] = std::clamp(v[c] + (q & 8 ? -d : d), -32768, 32767);
        x[c] = std::clamp(x[c] + next[q & 7], 0, 88);
        p.s[i] = static_cast<std::int16_t>(v[c]);
    }
    p.on = !p.s.empty();
    return p;
}

void add(Pcm &p, float gain, float &l, float &r, double out_rate) {
    if (!p.on) return;
    const std::size_t n = p.s.size() / p.ch, i = static_cast<std::size_t>(p.at);
    if (i + 1 >= n) {
        if (p.looped) p.at = p.loop; else p.on = false;
        return;
    }
    const float f = static_cast<float>(p.at - static_cast<double>(i));
    const float a = p.s[i * p.ch] * (1 - f) + p.s[(i + 1) * p.ch] * f;
    const float b = p.ch > 1 ? p.s[i * p.ch + 1] * (1 - f) + p.s[(i + 1) * p.ch + 1] * f : a;
    l += a * gain; r += b * gain;
    p.at += p.rate / out_rate;
}

void SDLCALL mix(void *, Uint8 *out, int len) {
    std::lock_guard<std::mutex> lock(g_mix);
    auto *o = reinterpret_cast<std::int16_t *>(out);
    const float vol = volume();
    for (int i = 0; i < len / 4; ++i) {
        const float duck = g_say.on ? 0.55f : 1.0f;  // a musica abaixa enquanto alguem fala
        g_music_gain += std::clamp(g_music_goal * duck - g_music_gain, -0.00003f, 0.00003f);
        if (g_music_goal == 0.0f && g_music_gain <= 0.0f) g_music.on = false;
        float l = 0, r = 0;
        add(g_music, g_music_gain, l, r, 48000);
        add(g_say, 1.0f, l, r, 48000);
        o[2 * i] = static_cast<std::int16_t>(std::clamp(l * vol, -32768.0f, 32767.0f));
        o[2 * i + 1] = static_cast<std::int16_t>(std::clamp(r * vol, -32768.0f, 32767.0f));
    }
}

void open_sound() {
    if (g_dev) return;
    SDL_AudioSpec want{}, have{};
    want.freq = 48000; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024; want.callback = mix;
    g_dev = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (g_dev) SDL_PauseAudioDevice(g_dev, 0);
}
void music(const std::string &name) {
    if (name == g_music_name) return;
    Pcm p;
    if (name != "-") p = decode(name);
    std::lock_guard<std::mutex> lock(g_mix);
    g_music_name = name;
    if (name == "-" || !p.on) { g_music_goal = 0.0f; return; }
    p.looped = true;
    g_music = std::move(p);
    g_music_gain = 0.0f;
    g_music_goal = 0.42f;
}
void say(int n) {
    Pcm p;
    if (n >= 0 && g_voice < 2) p = decode((g_voice ? "e" : "j") + std::to_string(n));
    std::lock_guard<std::mutex> lock(g_mix);
    g_say = std::move(p);
}
bool saying() { std::lock_guard<std::mutex> lock(g_mix); return g_say.on; }
void silence() { music("-"); say(-1); g_music_name.clear(); }

// ---------------- imagens ----------------
struct Tex { ImTextureData *t = nullptr; int w = 0, h = 0, used = 0; };
std::map<std::string, Tex> g_tex;
int g_draw_count = 0;

Tex *texture(const std::string &name) {
    Tex &t = g_tex[name];
    t.used = g_draw_count;
    if (t.t) return &t;
    std::vector<std::uint8_t> rgba;
    if (!pn_arco::image(name, t.w, t.h, rgba)) { g_tex.erase(name); return nullptr; }
    t.t = IM_NEW(ImTextureData)();
    t.t->Create(ImTextureFormat_RGBA32, t.w, t.h);
    std::memcpy(t.t->GetPixels(), rgba.data(), rgba.size());
    t.t->UseColors = true;
    t.t->SetStatus(ImTextureStatus_WantCreate);
    ImGui::RegisterUserTexture(t.t);
    return &t;
}
void drop_textures(bool all) {  // solta as que nao aparecem ha um tempo
    for (auto it = g_tex.begin(); it != g_tex.end();) {
        Tex &t = it->second;
        if (t.t->Status == ImTextureStatus_Destroyed) {
            ImGui::UnregisterUserTexture(t.t);
            IM_DELETE(t.t);
            it = g_tex.erase(it);
            continue;
        }
        if ((all || g_draw_count - t.used > 1200) && t.t->Status == ImTextureStatus_OK) { t.t->UnusedFrames = 10; t.t->SetStatus(ImTextureStatus_WantDestroy); }
        ++it;
    }
}

// ---------------- palco (coordenadas do PSP: 480 x 272, posicao = centro da imagem) ----------------
struct Actor {
    int slot; std::string image; int layer;  // 0 = fundo, 1 = personagem, 2 = arte por cima
    float x, y, tx, ty, speed = 0, a = 1, ta = 1, fade = 0, shake = 0, shake_t = 0;
};
std::vector<Actor> g_stage;
float g_black = 1, g_black_to = 1, g_black_step = 0, g_white = 0, g_white_step = 0, g_wait = 0;

Actor *actor(int slot) { for (Actor &a : g_stage) if (a.slot == slot) return &a; return nullptr; }

// ---------------- andamento ----------------
enum class St { idle, keep, scene, base, load, nav, fight, end_fight, retry, restore, wait_title };
std::atomic<St> g_state{St::idle};
std::size_t g_at = 0;            // proxima linha do roteiro
bool g_talk = false;
std::string g_who, g_pt, g_en;
float g_shown = 0;               // letras ja escritas
int g_after = 0;                 // quadros desde o fim da voz
bool g_auto = false;
std::atomic<bool> g_press{false}, g_skip{false}, g_hold{false};
struct Fight { unsigned v[5]; std::string pt, en, art[3]; } g_fight{};  // art = fundo, jogador, inimigo
std::atomic<Uint32> g_load_at{0};
int g_ticks = 0;                 // vblanks no estado atual
int g_timer_at = 0;
bool g_won = false;
std::atomic<int> g_op{0};        // resultado de salvar/carregar ponto: 1 = ok, 2 = erro
bool g_asked = false;            // o motor so aceita um pedido por vez (um F9 na cena ocupa a vaga): insiste ate aceitar
std::atomic<bool> g_ready{false};  // na escolha de personagem da Luta Livre
int g_ready_ticks = 0;
std::atomic<int> g_order{0};     // pedido vindo do menu: 1 = comecar em g_from, 2 = sair
std::atomic<std::size_t> g_from{0};
int g_title_ticks = 0;
std::string g_title_pt, g_title_en;
int g_choice = 0;

void go(St s) {
    static const char *const names[] = {"fora", "guardar", "cena", "falta luta livre", "carregar", "caminho", "luta", "fim da luta", "derrota", "voltar", "?"};
    std::fprintf(stderr, "[capitulo] %s (linha %zu)\n", names[static_cast<int>(s)], g_at);
    std::fflush(stderr);
    if (s != St::scene) g_hold = false;
    g_ticks = 0;
    g_asked = false;
    if (s == St::load) g_load_at = SDL_GetTicks();
    g_state.store(s);
}
void op_done(bool, bool ok) { g_op.store(ok ? 1 : 2); }
// Pede para salvar ou carregar e devolve o resultado: 0 = ainda nao, 1 = ok, 2 = erro.
int state_step(bool loading, const std::string &path) {
    if (!g_asked) {
        g_op = 0;
        g_asked = ps2::request_state_operation(loading, path.c_str(), op_done);
        if (!g_asked && g_ticks % 60 == 30) std::fprintf(stderr, "[capitulo] esperando a vez de %s\n", loading ? "carregar" : "salvar");
        return 0;
    }
    return g_op.load();
}
std::string base_path() { char b[64]; std::snprintf(b, sizeof b, "estados/capitulo_%08x.sav", pn_arco::version()); return b; }
const char *const kBack = "estados/capitulo_volta.sav";
bool has_base() { std::error_code ec; return std::filesystem::exists(base_path(), ec); }

std::uint32_t get(std::uint32_t a) { std::uint32_t v = 0; if (a + 4 <= ps2::kRamSize) std::memcpy(&v, ps2::g_ram + a, 4); return v; }
float getf(std::uint32_t a) { float v = 0; if (a + 4 <= ps2::kRamSize) std::memcpy(&v, ps2::g_ram + a, 4); return v; }
constexpr std::uint32_t kP1 = 0x8ed410, kP2 = 0x8ed40c, kOrder = 0x617d00, kClockType = 0x01cb35d0;
bool heap(std::uint32_t p) { return p >= 0x00928000 && p < ps2::kRamSize - 0x1000 && p % 4 == 0; }

int clock_left() {  // cronometro da luta: objeto {tipo, tempo, tempo}
    if (!g_timer_at || get(g_timer_at) != kClockType) {
        g_timer_at = 0;
        if (g_ticks % 30 != 7) return 99;
        for (std::uint32_t a = 0x00d00000; a < 0x01000000; a += 4)
            if (get(a) == kClockType && get(a + 4) >= 1 && get(a + 4) <= 99 && get(a + 8) <= 99) { g_timer_at = static_cast<int>(a); break; }
        if (!g_timer_at) return 99;
    }
    return static_cast<int>(get(g_timer_at + 4));
}

void reach(std::size_t line) {
    g_resume = line;
    if (line > g_reached) g_reached = line;
    save_progress();
}

void clear_stage() { g_stage.clear(); g_black = g_black_to = 1; g_white = 0; g_wait = 0; g_talk = false; }

// refaz o que ja estava em cena quando se entra no meio (depois de uma luta o PSP recomeca do zero, entao so a musica precisa disso)
void enter(std::size_t line) {
    clear_stage();
    g_at = line;
    std::string m = "-";
    for (std::size_t i = 0; i < line; ++i) if (g_script[i].op == 'A') m = g_script[i].a.at(0);
    if (line && g_script[line].op != 'L') music(m);
    open_sound();
}

void next_lines() {  // executa ate precisar esperar
    for (int guard = 0; guard < 400 && g_at < g_script.size(); ++guard) {
        const Line &l = g_script[g_at++];
        switch (l.op) {
        case 'P': {
            reach(g_at - 1);
            clear_stage();
            g_title_pt = l.a.at(0); g_title_en = l.a.size() > 1 ? l.a[1] : l.a[0];
            g_title_ticks = 150;
            say(-1); music("-");
            return;
        }
        case 'B': case 'T': case 'G': {
            const int slot = l.i(0), layer = l.op == 'B' ? 0 : l.op == 'T' ? 1 : 2;
            g_stage.erase(std::remove_if(g_stage.begin(), g_stage.end(), [&](const Actor &a) { return a.slot == slot || layer == 0; }  /* o fundo novo cobre tudo o que veio antes */), g_stage.end());
            const float x = static_cast<float>(l.i(2)), y = static_cast<float>(l.i(3));
            const Actor a{slot, l.a.at(1), layer, x, y, x, y};
            g_stage.push_back(a);  // como no PSP: quem foi criado por ultimo fica na frente
            break;
        }
        case 'M': if (Actor *a = actor(l.i(0))) { a->tx = static_cast<float>(l.i(1)); a->ty = static_cast<float>(l.i(2)); a->speed = std::max(1, l.i(3)) / 10.0f; } break;
        case 'I': if (Actor *a = actor(l.i(0))) { a->a = 0; a->ta = 1; a->fade = 1.0f / std::max(1, l.i(1)); } break;
        case 'O': if (Actor *a = actor(l.i(0))) { a->ta = 0; a->fade = 1.0f / std::max(1, l.i(1)); } break;
        case 'X': g_stage.erase(std::remove_if(g_stage.begin(), g_stage.end(), [&](const Actor &a) { return a.slot == l.i(0); }), g_stage.end()); break;
        case 'R': if (Actor *a = actor(l.i(0))) { a->shake = static_cast<float>(l.i(1)); a->shake_t = static_cast<float>(l.i(2)); } break;
        case 'E': g_black_to = 0; g_black_step = 1.0f / std::max(1, l.i(0)); break;
        case 'S': g_black_to = 1; g_black_step = 1.0f / std::max(1, l.i(0)); g_wait = static_cast<float>(l.i(0)) + 2; return;
        case 'C': g_white = 1; g_white_step = 1.0f / std::max(1, l.i(0)); break;
        case 'A': music(l.a.at(0)); break;
        case 'Z': clear_stage(); break;
        case 'W': g_wait = static_cast<float>(std::min(l.i(0), 120)); return;
        case 'F':
            g_who = l.a.at(0); g_pt = l.a.at(2); g_en = l.a.size() > 3 ? l.a[3] : g_pt;
            g_talk = true; g_shown = 0; g_after = 0;
            say(l.i(1));
            return;
        case 'L':
            if (std::getenv("PN_CAP_PULA")) break;  // teste: so as cenas
            for (int i = 0; i < 5; ++i) g_fight.v[i] = static_cast<unsigned>(l.i(static_cast<std::size_t>(i)));
            g_fight.pt = l.a.at(5); g_fight.en = l.a.size() > 6 ? l.a[6] : l.a[5];
            for (std::size_t i = 0; i < 3; ++i) g_fight.art[i] = l.a.size() > 7 + i ? l.a[7 + i] : std::string();
            reach(g_at - 1);
            say(-1); music("-");
            clear_stage();
            go(has_base() ? St::load : St::base);
            return;
        default: break;
        }
    }
    if (g_at >= g_script.size()) {
        g_finished = true;
        g_resume = 0;
        save_progress();
        silence();
        go(St::restore);
        toast(T("Fim do capítulo. Obrigado por jogar!", "End of the chapter. Thanks for playing!"));
    }
}

const std::string &spoken() { return g_subs_en || english() ? g_en : g_pt; }

void step_scene(float dt) {  // dt em quadros de 1/60 s (o PSP contava a 30 por segundo: metade)
    const float f = dt * 0.5f * (g_hold.load() ? 6.0f : 1.0f);
    for (Actor &a : g_stage) {
        const float dx = a.tx - a.x, dy = a.ty - a.y, d = std::sqrt(dx * dx + dy * dy);
        if (d > 0.01f && a.speed > 0) { const float m = std::min(d, a.speed * f); a.x += dx / d * m; a.y += dy / d * m; }
        if (a.fade > 0) a.a = a.ta > a.a ? std::min(a.ta, a.a + a.fade * f) : std::max(a.ta, a.a - a.fade * f);
        if (a.shake_t > 0) a.shake_t -= f;
    }
    g_black = g_black_to > g_black ? std::min(g_black_to, g_black + g_black_step * f) : std::max(g_black_to, g_black - g_black_step * f);
    if (g_white > 0) g_white = std::max(0.0f, g_white - g_white_step * f);
    if (g_title_ticks > 0) {
        g_title_ticks -= static_cast<int>(std::max(1.0f, f * 2));
        if (g_press.exchange(false)) g_title_ticks = 0;
        return;
    }
    if (g_talk) {
        const std::string &t = spoken();
        g_shown += dt * (g_hold.load() ? 6.0f : 0.75f);
        const bool full = g_shown >= static_cast<float>(t.size());
        const bool voice = saying();
        g_after = full && !voice ? g_after + 1 : 0;
        const bool go_on = g_press.exchange(false);
        if (go_on && !full) { g_shown = static_cast<float>(t.size()); return; }
        if (go_on || (g_hold.load() && full) || (g_auto && g_after > 45)) { g_talk = false; say(-1); g_wait = 0; next_lines(); }
        return;
    }
    if (g_press.exchange(false)) g_wait = std::min(g_wait, 8.0f);  // Cruz encurta as pausas
    g_wait -= f;
    if (g_wait <= 0) next_lines();
}

void skip_part() {  // Start: pula direto para a proxima luta ou parte
    say(-1);
    g_talk = false;
    g_title_ticks = 0;
    while (g_at < g_script.size() && g_script[g_at].op != 'P' && g_script[g_at].op != 'L') ++g_at;
    g_wait = 0;
    next_lines();
}

}  // namespace

bool available() { parse(); load_progress(); return !g_parts.empty(); }
bool running() { return g_state.load() != St::idle; }
bool scene() { const St s = g_state.load(); return s == St::scene || s == St::retry || s == St::base; }
bool navigating() { const St s = g_state.load(); return s == St::keep || s == St::load || s == St::nav || s == St::restore; }
bool wants() { return running(); }

std::uint16_t auto_buttons() {  // Cruz a cada 24 quadros enquanto o jogo passa pelas telas de escolha
    if (g_state.load() != St::nav) return 0;
    return g_ticks > 10 && g_ticks % 24 < 4 ? static_cast<std::uint16_t>(1u << 14) : 0;
}

bool process_event(const SDL_Event &e, bool confirm, bool skip) {
    if (!scene()) return false;
    const bool down = e.type == SDL_KEYDOWN || e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_MOUSEBUTTONDOWN;
    const bool up = e.type == SDL_KEYUP || e.type == SDL_CONTROLLERBUTTONUP || e.type == SDL_MOUSEBUTTONUP;
    if (!down && !up) return e.type == SDL_CONTROLLERAXISMOTION;
    if (e.type == SDL_KEYDOWN && e.key.repeat) return true;
    if (e.type == SDL_MOUSEBUTTONDOWN || e.type == SDL_MOUSEBUTTONUP) confirm = true;
    if (e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) {
        const SDL_Scancode s = e.key.keysym.scancode;
        if (s == SDL_SCANCODE_RETURN || s == SDL_SCANCODE_SPACE) { confirm = true; skip = false; }
        if (s == SDL_SCANCODE_BACKSPACE) skip = true;
    }
    if (g_state.load() == St::retry && down) {
        const bool move = (e.type == SDL_KEYDOWN && (e.key.keysym.scancode == SDL_SCANCODE_UP || e.key.keysym.scancode == SDL_SCANCODE_DOWN)) ||
                          (e.type == SDL_CONTROLLERBUTTONDOWN && (e.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_UP || e.cbutton.button == SDL_CONTROLLER_BUTTON_DPAD_DOWN));
        if (move) g_choice ^= 1;
    }
    if (confirm && down) { g_press.store(true); }
    if (skip && down) g_skip.store(true);
    if ((e.type == SDL_CONTROLLERBUTTONDOWN && e.cbutton.button == SDL_CONTROLLER_BUTTON_Y) || (e.type == SDL_KEYDOWN && e.key.keysym.scancode == SDL_SCANCODE_A)) g_auto = !g_auto;
    if (e.type == SDL_CONTROLLERBUTTONDOWN || e.type == SDL_CONTROLLERBUTTONUP) if (e.cbutton.button == SDL_CONTROLLER_BUTTON_RIGHTSHOULDER) g_hold.store(down);
    if ((e.type == SDL_KEYDOWN || e.type == SDL_KEYUP) && (e.key.keysym.scancode == SDL_SCANCODE_LCTRL || e.key.keysym.scancode == SDL_SCANCODE_RCTRL)) g_hold.store(down);
    return true;
}

void on_vblank() {
    if (!pn_arco::active()) return;
    pn_arco::chapter_files(running() && g_naruto.load());
    if (scene()) {  // jogo parado: so o pedido de sair interessa
        if (g_order.load() == 2) { g_order = 0; silence(); go(St::restore); }
        return;
    }
    // Escolha de personagem da Luta Livre: modo 2 e a ordem de luta ainda zerada.
    const std::uint32_t s = get(kOrder);
    if (heap(s) && get(s + 0xC) == 2 && get(s + 0x4C) == 0 && get(s + 0x74) == 0 && get(s + 0x58) == 0 && get(s + 0x68) == 0x24) ++g_ready_ticks; else g_ready_ticks = 0;
    g_ready.store(g_ready_ticks > 90);
    if (const char *t = std::getenv("PN_CAPITULO")) {  // teste: comeca na linha dada assim que der
        static bool once = false;
        if (!once && available() && (has_base() || g_ready.load())) { once = true; g_from = static_cast<std::size_t>(std::atoi(t)); g_order = 1; }
    }
    const int order = g_order.exchange(0);
    if (order == 1 && available()) {
        std::error_code ec;
        std::filesystem::create_directories("estados", ec);
        if (!running()) go(St::keep);
        return;
    }
    if (order == 2 && running()) { silence(); go(St::restore); }
    ++g_ticks;
    switch (g_state.load()) {
    case St::keep:
        if (!state_step(false, kBack)) break;
        if (g_op.load() == 2) { toast(T("Não foi possível preparar o capítulo (disco cheio?)", "Could not prepare the chapter (disk full?)")); go(St::idle); break; }
        if (!has_base() && g_ready.load()) { std::error_code ec; std::filesystem::copy_file(kBack, base_path(), ec); }
        enter(std::min(g_from.load(), g_script.size() - 1));
        go(St::scene);
        break;
    case St::load:
        if (!state_step(true, base_path())) break;
        if (g_op.load() == 2) {  // feito por outra versao do programa: pede para passar de novo pela Luta Livre
            std::error_code ec;
            std::filesystem::remove(base_path(), ec);
            toast(T("O ponto do capítulo é de outra versão. Entre de novo em Luta Livre e continue pelo F1.", "The chapter point is from another version. Enter Free Battle again and continue from F1."));
            silence();
            go(St::restore);
            break;
        }
        for (const std::uint32_t a : {kP1, kP2}) std::memset(ps2::g_ram + a, 0, 4);
        g_timer_at = 0;
        go(St::nav);
        break;
    case St::nav: {
        // toques no relogio do jogo: em 5x a janela pode desenhar menos vezes do que o toque dura
        ps2::set_pad_buttons(auto_buttons(), 0);
        pn_arco::order(g_fight.v[0], g_fight.v[1], g_fight.v[2], g_fight.v[3], g_fight.v[4]);
        const std::uint32_t a = get(kP1), b = get(kP2);
        if (heap(a) && heap(b) && getf(a + 0x6C) > 0.98f && getf(b + 0x6C) > 0.98f) { std::fprintf(stderr, "[capitulo] luta em %d quadros\n", g_ticks); ps2::set_pad_buttons(0, 0); go(St::fight); }
        if (g_ticks > 60 * 90) { toast(T("A luta não abriu. Tente de novo pelo F1.", "The fight did not open. Try again from F1.")); silence(); go(St::restore); }
        break;
    }
    case St::fight: {
        const std::uint32_t a = get(kP1), b = get(kP2);
        if (!heap(a) || !heap(b)) break;
        static const char *const test = std::getenv("PN_CAP_VENCE");  // teste: 1 = vence sozinho, 0 = perde
        if (test && g_ticks == 240) std::memset(ps2::g_ram + (std::atoi(test) ? b : a) + 0x6C, 0, 4);
        const float me = getf(a + 0x6C), it = getf(b + 0x6C);
        const bool over = g_ticks > 200 && clock_left() == 0;
        if (g_ticks > 60 && (me <= 0.0f || it <= 0.0f || over)) {
            g_won = it <= 0.0f || (over && me > it);
            std::fprintf(stderr, "[capitulo] fim da luta: %s (%.2f x %.2f, tempo %d)\n", g_won ? "venceu" : "perdeu", me, it, clock_left());
            go(St::end_fight);
        }
        break;
    }
    case St::end_fight:
        if (g_ticks < 170) break;  // deixa a queda aparecer
        if (g_won) { clear_stage(); open_sound(); go(St::scene); }
        else { g_choice = 0; g_press = false; go(St::retry); }
        break;
    case St::restore:
        if (g_ticks == 1) ps2::set_pad_buttons(0, 0);
        if (state_step(true, kBack)) go(St::idle);
        break;
    default: break;
    }
}

namespace {
// Texto com contorno, quebrado na largura pedida
void outlined(ImDrawList *d, ImFont *font, float size, ImVec2 p, ImU32 color, const char *a, const char *b, float wrap, float o) {
    const ImU32 k = IM_COL32(0, 0, 0, 190);
    d->AddText(font, size, ImVec2(p.x + o, p.y + o), k, a, b, wrap);
    d->AddText(font, size, p, color, a, b, wrap);
}
std::size_t cut_utf8(const std::string &t, float shown) {
    std::size_t n = std::min(t.size(), static_cast<std::size_t>(std::max(0.0f, shown)));
    while (n < t.size() && (static_cast<unsigned char>(t[n]) & 0xC0) == 0x80) ++n;
    return n;
}
}

void draw(float w, float h, ImFont *font, ImFont *bold, float scale) {
    ++g_draw_count;
    if (g_draw_count % 60 == 0) drop_textures(!running());
    const St st = g_state.load();
    if (st == St::fight && g_ticks < 24) {  // a tela de carregamento some aos poucos
        ImGui::GetBackgroundDrawList()->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(10, 8, 8, 255 - g_ticks * 255 / 24));
        return;
    }
    if (st == St::idle || st == St::fight || st == St::end_fight) return;
    if (!bold) bold = font;
    ImDrawList *d = ImGui::GetBackgroundDrawList();
    d->AddRectFilled(ImVec2(0, 0), ImVec2(w, h), IM_COL32(0, 0, 0, 255));
    const float s = std::min(w / 480.0f, h / 272.0f), ox = (w - 480 * s) / 2, oy = (h - 272 * s) / 2;
    static Uint64 before = 0;
    const Uint64 now = SDL_GetPerformanceCounter();
    float dt = before ? static_cast<float>(static_cast<double>(now - before) * 60.0 / static_cast<double>(SDL_GetPerformanceFrequency())) : 1.0f;
    before = now;
    dt = std::clamp(dt, 0.0f, 4.0f);
    const ImU32 orange = IM_COL32(245, 133, 33, 255);
    auto center = [&](ImFont *f, float size, float y, ImU32 c, const std::string &t) {
        const ImVec2 z = f->CalcTextSizeA(size, FLT_MAX, 0, t.c_str());
        outlined(d, f, size, ImVec2((w - z.x) / 2, y), c, t.c_str(), nullptr, 0, 2 * scale);
    };
    if (st == St::scene) {
        if (g_skip.exchange(false)) skip_part();
        if (g_state.load() == St::scene) step_scene(dt);
        d->PushClipRect(ImVec2(ox, oy), ImVec2(ox + 480 * s, oy + 272 * s), true);
        for (const Actor &a : g_stage) {
            Tex *t = texture(a.image);
            if (!t || a.a <= 0) continue;
            float x = a.x, y = a.y;
            if (a.shake_t > 0) { x += a.shake * std::sin(a.shake_t * 2.9f); y += a.shake * 0.5f * std::cos(a.shake_t * 3.7f); }
            const ImVec2 p(ox + (x - t->w / 2.0f) * s, oy + (y - t->h / 2.0f) * s);
            d->AddImage(t->t->GetTexRef(), p, ImVec2(p.x + t->w * s, p.y + t->h * s), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, static_cast<int>(a.a * 255)));
        }
        if (g_white > 0) d->AddRectFilled(ImVec2(ox, oy), ImVec2(ox + 480 * s, oy + 272 * s), IM_COL32(255, 255, 255, static_cast<int>(g_white * 255)));
        if (g_black > 0) d->AddRectFilled(ImVec2(ox, oy), ImVec2(ox + 480 * s, oy + 272 * s), IM_COL32(0, 0, 0, static_cast<int>(g_black * 255)));
        d->PopClipRect();
        if (g_title_ticks > 0) {
            const float a = std::min({1.0f, g_title_ticks / 25.0f, (150 - g_title_ticks) / 25.0f});
            const int al = static_cast<int>(std::max(0.0f, a) * 255);
            std::size_t n = 0;
            while (n + 1 < g_parts.size() && g_parts[n + 1].at < g_at) ++n;
            center(font, h * 0.032f, h * 0.41f, IM_COL32(200, 196, 190, al), std::string(T("Parte ", "Part ")) + std::to_string(n + 1) + " / " + std::to_string(g_parts.size()));
            center(bold, h * 0.075f, h * 0.455f, IM_COL32(245, 133, 33, al), english() ? g_title_en : g_title_pt);
        }
        if (g_talk) {
            const std::string &t = spoken();
            const float size = h * 0.040f, bx = ox + 480 * s * 0.07f, bw = 480 * s * 0.86f, bh = h * 0.205f, by = oy + 272 * s - bh - h * 0.03f, r = 10 * scale;
            d->AddRectFilled(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(18, 15, 14, 224), r);
            d->AddRect(ImVec2(bx, by), ImVec2(bx + bw, by + bh), IM_COL32(245, 133, 33, 150), r, 0, 1.5f * scale);
            const ImVec2 nz = bold->CalcTextSizeA(size, FLT_MAX, 0, g_who.c_str());
            const float nx = bx + 18 * scale, ny = by - nz.y * 0.62f;
            d->AddRectFilled(ImVec2(nx, ny), ImVec2(nx + nz.x + 28 * scale, ny + nz.y * 1.24f), orange, 6 * scale);
            d->AddText(bold, size, ImVec2(nx + 14 * scale, ny + nz.y * 0.12f), IM_COL32(24, 16, 10, 255), g_who.c_str());
            const std::size_t n = cut_utf8(t, g_shown);
            // quebra pelo texto inteiro, para as palavras nao pularem de linha enquanto aparecem
            const float wrap = bw - 48 * scale;
            float y = by + nz.y * 0.85f;
            for (const char *p = t.c_str(), *e = p + t.size(), *stop = p + n; p < e && p < stop;) {
                const char *q = font->CalcWordWrapPosition(size, p, e, wrap);
                if (q == p) ++q;
                outlined(d, font, size, ImVec2(bx + 24 * scale, y), IM_COL32(250, 246, 240, 255), p, std::min(q, stop), 0, 1.5f * scale);
                y += size * 1.22f;
                p = q;
                while (p < e && *p == ' ') ++p;
            }
            if (n >= t.size()) {
                const float k = std::sin(static_cast<float>(SDL_GetTicks()) / 180.0f) * 2 * scale, cx = bx + bw - 24 * scale, cy = by + bh - 20 * scale + k;
                d->AddTriangleFilled(ImVec2(cx - 7 * scale, cy - 5 * scale), ImVec2(cx + 7 * scale, cy - 5 * scale), ImVec2(cx, cy + 6 * scale), orange);
            }
            const std::string help = std::string(T("Start/Backspace: pular   R1/Ctrl: acelerar   Triângulo/A: automático", "Start/Backspace: skip   R1/Ctrl: fast   Triangle/A: auto")) + (g_auto ? T(" (ligado)", " (on)") : "");
            const float hs = h * 0.021f;
            const ImVec2 hz = font->CalcTextSizeA(hs, FLT_MAX, 0, help.c_str());
            d->AddText(font, hs, ImVec2(ox + 480 * s - hz.x - 14 * scale, oy + 10 * scale), IM_COL32(255, 255, 255, 120), help.c_str());
        }
        return;
    }
    if (st == St::retry) {
        center(bold, h * 0.085f, h * 0.28f, orange, T("Derrota", "Defeated"));
        center(font, h * 0.036f, h * 0.40f, IM_COL32(210, 206, 200, 255), english() ? g_fight.en : g_fight.pt);
        const char *o[2] = {T("Tentar de novo", "Try again"), T("Parar por aqui (continua depois pelo F1)", "Stop here (continue later from F1)")};
        for (int i = 0; i < 2; ++i) center(i == g_choice ? bold : font, h * 0.044f, h * (0.54f + 0.075f * i), i == g_choice ? orange : IM_COL32(230, 226, 220, 255), i == g_choice ? std::string("> ") + o[i] + " <" : o[i]);
        if (g_press.exchange(false)) { if (g_choice == 0) go(St::load); else { silence(); go(St::restore); } }
        return;
    }
    if (st == St::base) {  // ainda nao passou pela Luta Livre
        center(bold, h * 0.05f, h * 0.36f, orange, T("Falta um passo antes da primeira luta", "One step left before the first fight"));
        center(font, h * 0.034f, h * 0.47f, IM_COL32(230, 226, 220, 255), T("Entre uma vez em Luta Livre, até a escolha de personagem.", "Enter Free Battle once, up to the character select screen."));
        center(font, h * 0.034f, h * 0.52f, IM_COL32(230, 226, 220, 255), T("Depois abra o F1 e escolha Continuar na página Capítulo extra.", "Then open F1 and choose Continue on the Extra chapter page."));
        center(font, h * 0.03f, h * 0.64f, IM_COL32(180, 176, 170, 255), T("Aperte Cruz para voltar ao jogo", "Press Cross to return to the game"));
        if (g_press.exchange(false)) { silence(); go(St::restore); }
        return;
    }
    if (st == St::load || st == St::nav) {
        // Tela de carregamento: o lugar e os dois lutadores, com as artes das cenas. Sem as artes, so o texto.
        const float t = std::min(1.0f, static_cast<float>(SDL_GetTicks() - g_load_at) / 450.0f), ease = 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t);
        d->PushClipRect(ImVec2(ox, oy), ImVec2(ox + 480 * s, oy + 272 * s), true);
        auto put = [&](const std::string &name, float x, float bottom, float zoom, ImU32 tint) {
            Tex *a = name.empty() ? nullptr : texture(name);
            if (!a) return;
            const float iw = static_cast<float>(a->w) * zoom, ih = static_cast<float>(a->h) * zoom;
            const ImVec2 p(ox + (x - iw / 2) * s, oy + (bottom - ih) * s);
            d->AddImage(a->t->GetTexRef(), p, ImVec2(p.x + iw * s, p.y + ih * s), ImVec2(0, 0), ImVec2(1, 1), tint);
        };
        put(g_fight.art[0], 240, 136 + 256, 1.0f, IM_COL32(105, 100, 110, 255));
        put(g_fight.art[1], 118 - 150 * (1 - ease), 280, 1.0f, IM_COL32(255, 255, 255, static_cast<int>(255 * ease)));
        put(g_fight.art[2], 362 + 150 * (1 - ease), 280, 1.0f, IM_COL32(255, 255, 255, static_cast<int>(255 * ease)));
        const ImU32 clear = IM_COL32(10, 8, 8, 0), dark = IM_COL32(10, 8, 8, 245);
        d->AddRectFilledMultiColor(ImVec2(ox, oy + 168 * s), ImVec2(ox + 480 * s, oy + 225 * s), clear, clear, dark, dark);
        d->AddRectFilled(ImVec2(ox, oy + 225 * s), ImVec2(ox + 480 * s, oy + 272 * s), dark);
        d->PopClipRect();
        center(font, h * 0.030f, oy + 202 * s, IM_COL32(222, 216, 208, 255), T("Próxima luta", "Next fight"));
        center(bold, h * 0.070f, oy + 211 * s, orange, english() ? g_fight.en : g_fight.pt);
        const float bw = 480 * s * 0.30f, x = (w - bw) / 2, y = oy + 246 * s, k = std::fmod(static_cast<float>(SDL_GetTicks()) / 1200.0f, 1.0f);
        d->AddRectFilled(ImVec2(x, y), ImVec2(x + bw, y + 4 * scale), IM_COL32(60, 52, 46, 255), 2 * scale);
        const float a = std::clamp(k * 1.4f - 0.4f, 0.0f, 1.0f), b = std::min(1.0f, k * 1.4f);
        d->AddRectFilled(ImVec2(x + bw * a, y), ImVec2(x + bw * b, y + 4 * scale), orange, 2 * scale);
        if (SDL_GetTicks() - g_load_at > 25000) center(font, h * 0.026f, oy + 254 * s, IM_COL32(200, 194, 186, 255), T("Está demorando. F1 > Capítulo extra > Sair do capítulo volta ao jogo.", "This is taking long. F1 > Extra chapter > Leave returns to the game."));
    }
}

void tab() {
    if (!available()) return;
    ImGui::Spacing();
    ImGui::TextWrapped("%s", T("A história de Hidan e Kakuzu, contada depois do fim do modo história. Cenas, vozes e músicas vêm do seu Ultimate Ninja Heroes 3; as lutas usam o jogo.",
                               "The story of Hidan and Kakuzu, told after the end of story mode. Scenes, voices and music come from your Ultimate Ninja Heroes 3; the fights use the game."));
    ImGui::Spacing();
    auto start = [](std::size_t line) { g_from = line; g_order = 1; close_menu(); };
    const bool base = has_base() || g_ready.load();
    if (running()) {
        if (ImGui::Button(T("  Sair do capítulo  ", "  Leave the chapter  "))) { g_order = 2; close_menu(); }
        ImGui::TextWrapped("%s", T("O jogo volta para onde estava antes de começar. O avanço no capítulo fica guardado.", "The game returns to where it was before. Your progress in the chapter is kept."));
    } else {
        ImGui::BeginDisabled(!base);
        if (g_resume > 0 && g_resume < g_script.size() && ImGui::Button(T("  Continuar  ", "  Continue  "))) start(g_resume);
        if (g_resume > 0) ImGui::SameLine();
        if (ImGui::Button(g_resume || g_finished ? T("  Começar do início  ", "  Start over  ") : T("  Começar  ", "  Start  "))) start(0);
        ImGui::EndDisabled();
        if (!base) ImGui::TextWrapped("%s", T("Na primeira vez, entre em Luta Livre, até a escolha de personagem, e volte aqui. É desse ponto que o capítulo abre as lutas.",
                                              "The first time, enter Free Battle up to the character select screen and come back here. The chapter opens its fights from that point."));
        else ImGui::TextWrapped("%s", T("O seu jogo não é alterado: ao sair ou terminar, tudo volta para onde estava.", "Your game is not changed: when you leave or finish, everything returns to where it was."));
    }
    ImGui::Spacing();
    ImGui::SeparatorText(T("Vozes e legendas", "Voices and subtitles"));
    const char *v[3] = {T("Japonês", "Japanese"), T("Inglês", "English"), T("Sem voz", "No voice")};
    for (int i = 0; i < 3; ++i) { if (i) ImGui::SameLine(); if (ImGui::RadioButton(v[i], g_voice == i)) { g_voice = i; save_progress(); } }
    if (!english() && ImGui::Checkbox("Legendas em inglês", &g_subs_en)) save_progress();
    if (pn_arco::has_chapter_files()) {
        ImGui::Spacing();
        ImGui::SeparatorText(T("Lutadores", "Fighters"));
        bool n = g_naruto.load();
        if (ImGui::Checkbox(T("Lutadores do Heroes 3 no capítulo", "Heroes 3 fighters in the chapter"), &n)) { g_naruto = n; save_progress(); }
        ImGui::TextWrapped("%s", T("Vale a partir da próxima luta. Fora do capítulo, todos continuam os do UN5.", "Applies from the next fight. Outside the chapter everyone stays as in UN5."));
    }
    ImGui::Spacing();
    ImGui::SeparatorText(T("Partes já vistas", "Parts already seen"));
    ImGui::BeginDisabled(!base || running());
    for (std::size_t i = 0; i < g_parts.size(); ++i) {
        const bool open = g_finished || g_parts[i].at <= g_reached;
        const std::string name = std::to_string(i + 1) + ". " + (open ? (english() ? g_parts[i].en : g_parts[i].pt) : std::string("???")) + "##p" + std::to_string(i);
        ImGui::BeginDisabled(!open);
        if (ImGui::Selectable(name.c_str(), false, 0, ImVec2(ImGui::GetContentRegionAvail().x * 0.48f, 0))) start(g_parts[i].at);
        ImGui::EndDisabled();
        if (i % 2 == 0 && i + 1 < g_parts.size()) ImGui::SameLine(ImGui::GetContentRegionAvail().x * 0.5f);
    }
    ImGui::EndDisabled();
}

}  // namespace pn_capitulo
