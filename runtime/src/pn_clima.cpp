#include "ps2/pn_clima.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>

#include "gs/queue.hpp"
#include "ps2/memory.hpp"
#include "ps2/system.hpp"

namespace pn_clima {
namespace {

constexpr std::uint32_t kCutscene = 0x00617EEC;  // cena de conversa: ponteiro; o nome do cenario fica em +0x68
constexpr std::uint32_t kBattle = 0x00617D00, kArena = 0x00617F04, kUltimate = 0x00617E2C;  // luta: ponteiros; numero do cenario em +0x98 (byte) e em +0x0C
constexpr std::uint32_t kView = 0x00B3ED20;    // matriz da camera (vetor linha, 4x4)
constexpr std::uint32_t kEye = 0x00B3EEE0;     // posicao da camera
constexpr std::uint32_t kScale = 0x00B3EDE0;   // escala da projecao: x em [0], y em [5]

const bool g_test = std::getenv("PN_CLIMA") != nullptr;  // testes sem o menu
std::atomic<bool> g_on{g_test}, g_fights{true};
const int g_start = g_test && std::atoi(std::getenv("PN_CLIMA")) > 1 ? std::atoi(std::getenv("PN_CLIMA")) : 70;  // PN_CLIMA=100: tudo no maximo
std::atomic<int> g_light{g_start}, g_wind{g_start};
std::atomic<int> g_rain_mode{std::getenv("PN_CHUVA") ? std::atoi(std::getenv("PN_CHUVA")) : 0};
std::atomic<float> g_sound{0.0f}, g_soaked{0.0f}, g_cloud{0.0f}, g_flash{0.0f}, g_near{0.0f};
std::atomic<unsigned> g_thunder{0};
std::atomic<float> g_level{-1.0e9f};  // altura da agua
struct Foot { std::uint32_t id = 0; float at[3] = {}; float ground = 0.0f; float time = -1.0e9f; };
std::array<Foot, 24> g_feet;  // so a thread do jogo mexe
std::atomic<float> g_damp{0.0f};  // chao molhado
std::atomic<bool> g_showing{false}, g_ultimate{false};
std::atomic<std::uint32_t> g_kind{none};  // vale tambem com o clima desligado: a roupa usa o vento
std::mutex g_prints_mutex;
std::array<Print, 160> g_prints = [] { std::array<Print, 160> a{}; for (Print &p : a) p.born = -1e9f; return a; }();
std::size_t g_next_print = 0;
float g_time = 0.0f;  // so a thread do jogo mexe
Scene g_history[4];
unsigned g_at = 0;

// Numeros: 0 a 999 mapas do modo historia; 1000 + n cenarios de luta; 2000 + n cenarios que so existem nas cenas (scene/pNNN)
constexpr int kFight = 1000, kStudio = 2000;

Kind kind_fight(int n) {
    switch (n) {
    case 1: case 11: case 23: case 24: return village;
    case 2: case 12: case 18: return desert;
    case 3: case 6: case 8: case 9: case 14: case 19: return forest;
    case 4: case 21: return cave;
    case 10: case 16: return night;
    case 20: return room;
    default: return field;
    }
}
Kind kind_studio(int n) { return n == 5 || n == 402 ? field : room; }  // 5 e 402 tem ceu; os outros sao salas

Kind kind_of(int map) {
    if (map < 0) return none;
    if (map >= kStudio) return kind_studio(map - kStudio);
    if (map >= kFight) return kind_fight(map - kFight);
    switch (map) {
    case 0: case 2: case 3: case 10: case 11: return village;
    case 6: case 7: case 9: case 12: case 16: case 18: case 19: case 200: case 201: case 203: case 204: case 302: return forest;
    case 112: case 400: case 401: case 402: case 403: return field;
    case 100: case 102: case 103: case 104: case 105: case 107: case 108: case 110: case 111: return desert;
    case 13: case 202: case 301: return night;
    default: return map >= 700 ? cave : room;
    }
}

// "adv/stage/sNNN" -> NNN, ou -1
int number_at(std::uint32_t at) {
    if (at < 0x100000 || at > 0x01FFFF00) return -1;
    const char *p = reinterpret_cast<const char *>(ps2::g_ram + at);
    if (std::memcmp(p, "adv/stage/s", 11) != 0) return -1;
    for (int i = 11; i < 14; ++i)
        if (p[i] < '0' || p[i] > '9') return -1;
    return p[14] ? -1 : (p[11] - '0') * 100 + (p[12] - '0') * 10 + (p[13] - '0');
}

// O nome do mapa em que se anda fica num bloco da memoria do jogo que muda de lugar (num jogo novo, por exemplo, e outro).
// Bloco em uso: cabecalho de 16 bytes com 03 01 em +2, depois 01 00 e o texto, seguido de "ccs".
bool is_field(std::uint32_t at) {
    const std::uint8_t *p = ps2::g_ram + at;
    return p[-14] == 3 && p[-13] == 1 && p[0] == 1 && p[1] == 0 && std::memcmp(p + 17, "ccs", 4) == 0 && number_at(at + 2) >= 0;
}

int field_map() {
    static std::uint32_t found = 0;
    static int wait = 0;
    if (found && is_field(found)) return number_at(found + 2);
    found = 0;
    if (wait-- > 0) return -1;
    wait = 15;
    constexpr std::uint32_t from = 0x00A80000, to = 0x01000000;
    for (std::uint32_t at = from; at < to; at += 16) {
        std::uint32_t head;
        std::memcpy(&head, ps2::g_ram + at, 4);
        if (head == 0x64610001u && is_field(at)) {  // 01 00 'a' 'd'
            found = at;
            return number_at(at + 2);
        }
    }
    return -1;
}

std::uint32_t word(std::uint32_t at) {
    std::uint32_t v = 0;
    if (at >= 0x100000 && at < 0x01FFFFF0) std::memcpy(&v, ps2::g_ram + at, 4);
    return v;
}

int current_map(bool &cutscene) {
    cutscene = false;
    const std::uint32_t arena = word(kArena), battle = word(kBattle);
    if (arena && battle) {
        const std::uint32_t n = word(arena + 0x0C);
        if (n < 24 && battle < 0x01FFF000 && ps2::g_ram[battle + 0x98] == n) return kFight + static_cast<int>(n) + 1;
    }
    std::uint32_t object;
    std::memcpy(&object, ps2::g_ram + kCutscene, 4);
    cutscene = object >= 0x100000 && object < 0x01FFF000;
    if (cutscene) {
        const char *p = reinterpret_cast<const char *>(ps2::g_ram + object + 0x68);
        if (std::memcmp(p, "scene/p", 7) == 0) return kStudio + std::atoi(p + 7);
        return number_at(object + 0x68);
    }
    return field_map();
}

// Altura da agua, medida na profundidade da cena. Tudo o que fica abaixo dela esta debaixo d'agua
float water_level(int map) {
    switch (map) {
    case 13: return -101.0f;            // o lago do modo historia: anda-se em cima
    case 403: return -1046.0f;          // o rio
    case kFight + 13: return 0.0f;      // debaixo da ponte: a luta e em cima da agua
    case kFight + 15: return -3.0f;
    case kFight + 5: return -8.0f;
    default: return -1.0e9f;
    }
}

float g_heading = 0.0f;  // para onde a camera olha
std::uint32_t dice() {
    static std::uint32_t n = std::getenv("PN_TEMPO") ? 12345u : static_cast<std::uint32_t>(std::time(nullptr)) | 1u;
    n ^= n << 13, n ^= n >> 17, n ^= n << 5;
    return n;
}
float chance() { return static_cast<float>(dice() & 0xFFFFu) / 65535.0f; }

// O tempo corre sozinho, como la fora: sol, as nuvens fecham, garoa, chuva com raios, para de chover, o ceu abre e o chao seca.
// O relogio e um so para o jogo todo: trocar de lugar nao recomeca nada. No deserto o ceu segue limpo.
void weather(Scene &s, int map) {
    constexpr float dt = 1.0f / 60.0f;
    enum Phase { sun, closing, starting, pouring, ending, opening };
    static int phase = sun;
    static float left = 50.0f, whole = 50.0f;  // a primeira virada vem cedo
    static float rain = 0.0f, cloud = 0.0f, wet = 0.0f, soaked = 0.0f;
    static bool outdoors = false, dry_land = false, first = true;
    const int mode = g_rain_mode.load(std::memory_order_relaxed);
    static const char *const test = std::getenv("PN_TEMPO");  // testes: fase com que o jogo abre (0 a 5)
    if (first) {
        first = false;
        if (test) phase = std::atoi(test), whole = 20.0f, left = whole * (1.0f - static_cast<float>(std::atof(test) - phase));
    }
    left -= dt;
    if (left <= 0.0f) {
        phase = (phase + 1) % 6;
        const float c = chance();
        whole = phase == sun ? 170.0f + 160.0f * c : phase == closing ? 45.0f + 20.0f * c : phase == starting ? 22.0f : phase == pouring ? 90.0f + 110.0f * c : phase == ending ? 24.0f : 50.0f + 20.0f * c;
        left = whole;
        static const char *const names[] = {"sol", "nuvens fechando", "comecou a chover", "chuva", "chuva passando", "ceu abrindo"};
        if (mode == 1) std::fprintf(stderr, "[tempo] %s\n", names[phase]);
    }
    const float done = 1.0f - left / whole, ease = done * done * (3.0f - 2.0f * done);
    float want_cloud = phase == sun ? 0.0f : phase == closing ? ease : phase == opening ? 1.0f - ease : 1.0f;
    float want_rain = phase == starting ? ease : phase == pouring ? 0.82f + 0.18f * std::sin(left * 0.21f) : phase == ending ? 1.0f - ease : 0.0f;
    if (mode == 0) want_cloud = want_rain = 0.0f;
    if (mode == 2) want_cloud = want_rain = 1.0f;
    static bool fresh = true;  // ao abrir o jogo no meio de uma fase, comeca nela
    const float quick = fresh ? 1.0f : 0.02f;
    cloud += (want_cloud - cloud) * quick;
    rain += (want_rain - rain) * quick;
    if (fresh && (mode == 2 || test)) wet = rain;
    fresh = false;
    if (rain < 0.004f) rain = 0.0f;
    if (cloud < 0.004f) cloud = 0.0f;
    wet = std::clamp(wet + (rain > wet ? rain * dt / 14.0f : -dt / 85.0f), 0.0f, 1.0f);

    const bool open = s.kind == village || s.kind == forest || s.kind == field || s.kind == night;
    if (map >= 0 && (open || s.kind == desert)) outdoors = true, dry_land = s.kind == desert;
    else if (s.kind != none) outdoors = false;
    const bool falls = open && rain > 0.0f;
    soaked = std::clamp(soaked + (falls ? rain * dt / 11.0f : -dt / (s.kind == desert ? 18.0f : 55.0f)), 0.0f, 1.0f);
    if (test && open && rain > 0.9f && soaked < 0.5f) soaked = 1.0f;

    // raios: um clarao de dois pulsos curtos; o trovao chega depois, conforme a distancia
    static float next = std::getenv("PN_TEMPO") ? 0.25f : 6.0f, since = 99.0f, wait = -1.0f, near = 0.0f, side = 0.0f;
    if (open && rain > 0.6f) next -= dt;
    since += dt;
    if (next <= 0.0f) {
        next = 9.0f + 20.0f * chance();
        since = 0.0f;
        near = chance();
        wait = 0.35f + (1.0f - near) * 3.4f;
        side = g_heading + (chance() - 0.5f) * 1.1f;
    }
    if (wait >= 0.0f && (wait -= dt) < 0.0f) {
        g_near.store(near, std::memory_order_relaxed);
        g_thunder.fetch_add(1, std::memory_order_relaxed);
    }
    const auto pulse = [&](float at, float width) { const float q = (since - at) / width; return q < 0.0f ? 0.0f : std::exp(-q); };
    const float flash = open ? (0.75f * pulse(0.0f, 0.09f) + 0.60f * pulse(0.16f, 0.16f)) * (0.45f + 0.55f * near) : 0.0f;

    if (s.kind == none && g_ultimate.load(std::memory_order_relaxed)) {  // golpe definitivo: o som continua, o resto e do jogo
        g_flash.store(0.0f, std::memory_order_relaxed);
        return;
    }
    s.rain = open ? rain : 0.0f;
    s.cloud = open ? cloud : 0.0f;
    s.wet = open ? wet : 0.0f;
    s.flash = flash > 0.01f ? std::min(flash, 1.0f) : 0.0f;
    s.bolt = side;
    if (s.fight == 2 && s.cloud > 0.5f) s.fight = 1;
    const bool playing = map >= 0 && !dry_land;
    g_sound.store(open ? rain : playing && s.kind == room && !outdoors ? rain * 0.28f : 0.0f, std::memory_order_relaxed);
    g_soaked.store(soaked, std::memory_order_relaxed);
    g_cloud.store(s.cloud, std::memory_order_relaxed);
    g_flash.store(s.flash, std::memory_order_relaxed);
    g_damp.store(s.wet, std::memory_order_relaxed);
}

void read(std::uint32_t at, void *to, std::size_t n) { std::memcpy(to, ps2::g_ram + at, n); }

}  // namespace

void set_options(bool on, int light, int wind, bool fights) {
    g_fights.store(fights);
    g_on.store(on || g_test);
    g_light.store(light);
    g_wind.store(wind);
}
std::atomic<bool> g_grass{std::getenv("PN_GRAMA") != nullptr};
std::atomic<bool> g_golden{std::getenv("PN_OURO") != nullptr};
void set_golden(bool on) { g_golden.store(on || std::getenv("PN_OURO")); }
bool golden() { return g_golden.load(std::memory_order_relaxed); }
std::atomic<bool> g_water{std::getenv("PN_SEM_AGUA") == nullptr};
void set_water(bool on) { g_water.store(on); }
void set_grass(bool on) { g_grass.store(on || std::getenv("PN_GRAMA")); }
float grass() { return g_grass.load(std::memory_order_relaxed) ? 1.0f : 0.0f; }
void set_rain(int mode) { if (!std::getenv("PN_CHUVA")) g_rain_mode.store(mode); }
float rain_sound() { return g_sound.load(std::memory_order_relaxed); }
float soaked() { return !g_showing.load(std::memory_order_relaxed) ? 0.0f : g_soaked.load(std::memory_order_relaxed); }
float cloudy() { return !g_showing.load(std::memory_order_relaxed) ? 0.0f : g_cloud.load(std::memory_order_relaxed); }
float flash() { return !g_showing.load(std::memory_order_relaxed) ? 0.0f : g_flash.load(std::memory_order_relaxed); }
unsigned thunder(float &near) {
    near = g_near.load(std::memory_order_relaxed);
    return g_thunder.load(std::memory_order_relaxed);
}
float light() { return static_cast<float>(g_light.load(std::memory_order_relaxed)) / 100.0f; }
float wind() { return static_cast<float>(g_wind.load(std::memory_order_relaxed)) / 100.0f; }

std::array<float, 3> breeze(float t, const std::array<float, 3> &at) {
    static constexpr float power[] = {60.0f, 270.0f, 230.0f, 430.0f, 300.0f, 60.0f, 170.0f, 0.0f};
    const float gust = 0.72f + 0.30f * std::sin(t * 0.55f + at[0] * 0.0011f) + 0.18f * std::sin(t * 1.7f + at[1] * 0.0017f);
    const float blow = power[g_kind.load(std::memory_order_relaxed) & 7u] * gust * wind() / 0.7f * (1.0f + 0.45f * cloudy()) * (1.0f - 0.35f * soaked());  // antes da chuva venta mais; pano molhado pesa
    return {0.86f * blow, 0.51f * blow, 0.0f};
}

void foot_at(std::uint32_t id, const float *at, float ground) {
    Foot *slot = &g_feet[0];
    for (Foot &f : g_feet) {
        if (f.id == id) { slot = &f; break; }
        if (f.time < slot->time) slot = &f;
    }
    *slot = {id, {at[0], at[1], at[2]}, ground, g_time};
}
void step_on(const float *foot, const float *front, bool left) {
    const bool puddles = g_damp.load(std::memory_order_relaxed) > 0.15f || std::fabs(foot[2] - g_level.load(std::memory_order_relaxed)) < 12.0f;  // na poca o passo levanta agua
    if ((g_kind.load(std::memory_order_relaxed) != desert && !puddles) || !g_on.load(std::memory_order_relaxed)) return;
    const std::lock_guard<std::mutex> lock(g_prints_mutex);
    for (Print &p : g_prints) {  // o mesmo pe parado no mesmo lugar nao carimba de novo, nem fica soltando respingo na poca
        const float dx = p.at[0] - foot[0], dy = p.at[1] - foot[1], dz = p.at[2] - foot[2];
        if (p.born > -1000.0f && dx * dx + dy * dy + dz * dz < 15.0f * 15.0f) {
            const bool still = !puddles || g_time - p.seen < 0.35f;
            p.seen = g_time;
            if (still) return;
        }
    }
    static const bool log = std::getenv("PN_PES") != nullptr;
    if (log) std::fprintf(stderr, "[pe] %.0f %.0f %.1f frente %.2f %.2f t %.2f\n", foot[0], foot[1], foot[2], front[0], front[1], g_time);
    g_prints[g_next_print++ % g_prints.size()] = {{foot[0], foot[1], foot[2]}, {front[0], front[1]}, g_time, left ? -1.0f : 1.0f, g_time};
}
std::size_t prints(Print *to, std::size_t room) {
    const std::lock_guard<std::mutex> lock(g_prints_mutex);
    std::size_t n = 0;
    for (const Print &p : g_prints)
        if (p.born > -1000.0f && n < room) to[n++] = p;
    return n;
}

bool sandy() { return g_showing.load(std::memory_order_relaxed) && (g_level.load(std::memory_order_relaxed) > -1.0e8f || g_kind.load(std::memory_order_relaxed) == desert || g_damp.load(std::memory_order_relaxed) > 0.15f); }  // chao em que o passo conta: areia ou agua
bool ultimate() { return g_ultimate.load(std::memory_order_relaxed); }

bool showing() { return g_showing.load(std::memory_order_relaxed); }

void on_vblank() {
    static int clear = 0, ground = -1;
    static float time = 0.0f;
    bool cutscene = false;
    int map = current_map(cutscene);
    static const int force = [] { const char *v = std::getenv("PN_CLIMA_LUTA"); return v ? std::atoi(v) : 0; }();  // testes
    if (force && map >= kFight && map < kStudio) map = kFight + force;
    static int told = -1;
    if (map >= 0 && map != told) {
        static const char *const names[] = {"sem clima", "vila", "mata", "deserto", "campo", "gruta", "noite", "sala"};
        std::fprintf(stderr, "[clima] %s %d%s: %s\n", map >= kStudio ? "cena" : map >= kFight ? "luta" : "mapa", map % 1000, cutscene ? " (cena)" : "", names[kind_of(map)]);
        told = map;
    }
    Scene s;
    s.kind = kind_of(map);
    s.fight = map >= kFight && map < kStudio ? (map == kFight + 13 ? 2u : 1u) : 0u;  // 2: o cenario ja tem o sol dele
    g_kind.store(s.kind, std::memory_order_relaxed);
    const bool special = s.fight && word(kUltimate) != 0;
    g_ultimate.store(special, std::memory_order_relaxed);
    if (special || !g_on.load(std::memory_order_relaxed) || (s.fight && !g_fights.load(std::memory_order_relaxed))) s.kind = none;
    g_showing.store(s.kind != none, std::memory_order_relaxed);
    s.bed = map == kFight + 11 ? -30.0f : -1.0e9f;
    s.water = g_water.load(std::memory_order_relaxed) ? water_level(map) : -1.0e9f;
    g_level.store(s.kind == none ? -1.0e9f : s.water, std::memory_order_relaxed);
    if (map == 13) s.turf = -80.0f;  // o lago: as folhas de vitoria-regia ficam em -95
    weather(s, map);
    if (s.kind == none) {
        if (clear <= 0) return;
        --clear;  // o desenho usa a camera do quadro anterior: um aviso so deixaria o clima antigo preso na tela
    } else {
        time += 1.0f / 60.0f;
        g_time = time;
        if (map != ground) {  // outro mapa: as pegadas ficam para tras
            ground = map;
            const std::lock_guard<std::mutex> lock(g_prints_mutex);
            for (Print &p : g_prints) p.born = -1e9f;
        }
        float m[16];
        read(kView, m, sizeof m);
        for (int axis = 0; axis < 3; ++axis) {
            float length = 0.0f;
            for (int i = 0; i < 3; ++i) s.view[axis][i] = m[i * 4 + axis], length += m[i * 4 + axis] * m[i * 4 + axis];
            if (!(std::fabs(length - 1.0f) < 0.01f)) return;  // camera ainda nao montada
        }
        read(kEye, s.eye, sizeof s.eye);
        read(kScale, &s.scale[0], 4);
        read(kScale + 20, &s.scale[1], 4);
        if (!(s.scale[0] > 50.0f && s.scale[0] < 5000.0f && s.scale[1] > 50.0f && s.scale[1] < 5000.0f)) return;
        g_heading = std::atan2(s.view[2][1], s.view[2][0]);
        if (s.water > -1.0e8f)
            for (const Foot &f : g_feet) {
                if (time - f.time > 0.10f || f.time > time || std::fabs(f.ground - s.water) > 6.0f || s.feet_count >= 6) continue;
                float *to = s.feet[s.feet_count++];
                to[0] = f.at[0], to[1] = f.at[1], to[2] = f.at[2], to[3] = f.at[2] - s.water;
            }
        s.strength = 1.0f;
        s.time = time;
        clear = 4;
    }
    if (ps2::gs::queue::active()) ps2::gs::queue::post(ps2::gs::queue::kAir, 0, 0, &s, sizeof s);
    else take(&s);
}

void take(const void *scene) { std::memcpy(&g_history[++g_at % 4], scene, sizeof(Scene)); }

const Scene &scene() {
    static const unsigned late = [] { const char *v = std::getenv("PN_CLIMA_ATRASO"); return v ? static_cast<unsigned>(std::atoi(v)) & 3u : 1u; }();
    return g_history[(g_at - late) % 4];
}

}  // namespace pn_clima
