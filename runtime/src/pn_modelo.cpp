// [Projeto N] Modelos mais redondos.
// O jogo manda cada vertice dos personagens com posicao, normal e ossos. Aqui a pose e refeita, cada triangulo vira uma
// superficie curva (triangulos PN: a curva de uma aresta so depende das duas pontas, por isso as emendas nao abrem) e
// sai para o GS um pacote com mais triangulos. Sombreado, contorno e textura seguem os do jogo.
#include "pn_modelo.hpp"

#include "gs/gif.hpp"
#include "gs/gs.hpp"
#include "ps2/pn_modelo.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "ps2/pn_clima.hpp"
#include "ps2/pn_roupa.hpp"

namespace ps2::pn_modelo {

namespace {

struct V3 {
    float x = 0, y = 0, z = 0;
};
V3 operator+(V3 a, V3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
V3 operator-(V3 a, V3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
V3 operator*(V3 a, float k) { return {a.x * k, a.y * k, a.z * k}; }
float dot(V3 a, V3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }

struct Q {
    union {
        float f[4];
        std::int32_t i[4];
        std::uint32_t u[4];
    };
};

struct Point {
    V3 p, n;
    float w = 0;                  // distancia
    Q out[4];                     // como o programa do jogo escreveu
    float dx = 0, dy = 0, dz = 0; // sobra entre a nossa conta e a tela do jogo (arredondamento)
    V3 base;                      // cor do vertice antes da nossa luz
    V3 push;                      // quanto o pano saiu do lugar, ja somado em p
    float thick = 0;              // espessura do contorno
    std::uint32_t name = 0;       // o ponto no modelo parado: nao muda com a pose
    bool good = false;
    float spin = 1.0f;           // para que lado gira o triangulo que termina aqui, como o jogo marca
    bool cut = false;             // comeco de tira: nao fecha triangulo
};

std::atomic<bool> g_real{std::getenv("PN_LUZ") != nullptr};
std::atomic<bool> g_rich{std::getenv("PN_MATERIAL") != nullptr};
std::atomic<int> g_level{std::getenv("PN_MODELO") ? std::max(1, std::min(4, std::atoi(std::getenv("PN_MODELO")))) : 1};

struct Family {
    std::uint32_t hash, pc;
    bool rigid;    // sem o sinal, um osso so
    bool outline;
};
constexpr Family kFamilies[] = {
    {0x100FC1A0u, 0x0A58u, true, false},
    {0xD6416A0Du, 0x0470u, false, false},
    {0x2D0D95D0u, 0x2258u, true, true},
    {0xFC4AD0B4u, 0x1EF0u, false, true},
    {0x1E8D5457u, 0x0050u, false, false},  // o primeiro pedaco de cada personagem
    {0x2E5588A1u, 0x1B00u, false, true},
};

const Family *g_family = nullptr;
std::vector<Point> g_now;
Point g_tail[2][2];  // os dois ultimos vertices do pacote anterior, por passada
Q g_view[4], g_light;  // luz: direcao e claridade minima
bool g_soft = false;     // luz realista neste personagem
float g_wet = 0.0f;      // roupa e cabelo molhados
float g_cloud = 0.0f, g_flash = 0.0f;
V3 g_eye;                // olho da camera, no espaco dos vertices
V3 g_right, g_down, g_front;  // camera no espaco dos vertices
bool g_fine = false;          // material ponto a ponto neste pedaco
std::array<pn_roupa::Joint, 160> g_joints, g_world_joints;
std::size_t g_joint_count = 0;
std::uint64_t g_joint_frame = 0;
pn_roupa::Camera g_joint_camera;
Q g_joint_view[4];
std::uint8_t g_close[40];     // juntas perto deste pedaco
std::size_t g_close_count = 0;
std::mutex g_look_mutex;
Look g_look;
std::uint32_t g_top = 0;
bool g_followed[2] = {};  // o programa anterior foi nosso e dessa mesma passada
bool g_joined = false;  // continua a tira do pacote anterior
std::vector<Q> g_packet;
std::unordered_map<std::uint64_t, V3> g_weld;  // normal de cada ponto do modelo neste quadro
std::uint64_t g_weld_frame = 0;
std::array<pn_roupa::Tube, 96> g_tubes;  // pecas de roupa de todos os personagens neste quadro
std::array<pn_roupa::Tube, 96> g_world_tubes;
pn_roupa::Camera g_camera;
Q g_tube_view[4];
std::size_t g_tube_count = 0;
std::uint64_t g_tube_frame = 0;

// alguns pontos partilhados vem com normais um pouco diferentes de cada lado; a primeira vale para todos
void weld(Point &v) {
    const auto cell = [](float x) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(x * 32.0f)) & 0x1FFFFF); };
    V3 &n = g_weld.try_emplace(cell(v.p.x) | (cell(v.p.y) << 21) | (cell(v.p.z) << 42), v.n).first->second;
    if (dot(n, v.n) > 0.85f) v.n = n;
}

// Empurra o vertice com a peca de roupa em que ele esta. A conta so depende do lugar, entao pontos partilhados andam juntos e nada abre
V3 cloth_push(V3 p, const std::uint8_t *near, std::size_t count) {
    V3 sum{};
    float total = 0.0f;
    for (std::size_t i = 0; i < count; ++i) {
        const pn_roupa::Tube &t = g_tubes[near[i]];
        const V3 a{t.a[0], t.a[1], t.a[2]}, along = V3{t.b[0], t.b[1], t.b[2]} - a, d = p - a;
        const float l = dot(along, along), s = dot(d, along) / l;
        if (s <= 0.0f || s >= 0.85f) continue;
        const V3 off = d - along * s;
        const float r = std::sqrt(dot(off, off)) / t.wide;
        if (r > 1.4f) continue;
        // cresce ate a barra e acaba antes do tornozelo e do pulso: pe, sandalia e mao nunca saem do lugar da animacao
        const float k = s < 0.0f ? 0.0f : s < 0.58f ? s / 0.58f : std::max(0.0f, 1.0f - (s - 0.58f) / 0.27f), hem = k * k * (3.0f - 2.0f * k);
        const float inside = r < 0.95f ? 1.0f : std::max(0.0f, 1.0f - (r - 0.95f) / 0.45f);
        const float w = hem * inside * inside;
        sum = sum + V3{t.push[0], t.push[1], t.push[2]} * w;
        total += w;
    }
    return total > 1.0f ? sum * (1.0f / total) : sum;
}

Q at(const std::uint8_t *mem, std::uint32_t q) {
    Q v;
    std::memcpy(&v, mem + (q & 1023u) * 16, 16);
    return v;
}

struct Bone {
    Q r[4];
    V3 point(V3 p) const { return turn(p) + V3{r[3].f[0], r[3].f[1], r[3].f[2]}; }
    V3 turn(V3 p) const {
        return {p.x * r[0].f[0] + p.y * r[1].f[0] + p.z * r[2].f[0], p.x * r[0].f[1] + p.y * r[1].f[1] + p.z * r[2].f[1],
                p.x * r[0].f[2] + p.y * r[1].f[2] + p.z * r[2].f[2]};
    }
};

Bone bone(const std::uint8_t *mem, std::uint32_t q) {
    Bone b;
    for (std::uint32_t i = 0; i < 4; ++i) b.r[i] = at(mem, q + i);
    return b;
}

bool unit(V3 &v) {
    const float l = dot(v, v);
    if (!(l > 1e-12f)) return false;
    v = v * (1.0f / std::sqrt(l));
    return true;
}

// tela em 1/16 de ponto, como sai do ftoi4
float project(V3 p, float (&s)[3]) {
    float c[4];
    for (int i = 0; i < 4; ++i) c[i] = p.x * g_view[0].f[i] + p.y * g_view[1].f[i] + p.z * g_view[2].f[i] + g_view[3].f[i];
    const float k = 16.0f / c[3];
    for (int i = 0; i < 3; ++i) s[i] = c[i] * k;
    return c[3];
}

// meio-termo entre as pontas: quina de verdade (normais muito abertas) fica quina
float keep(V3 a, V3 b) {
    const float t = std::max(0.0f, std::min(1.0f, (dot(a, b) - 0.05f) / 0.6f));
    return t * t * (3.0f - 2.0f * t);
}

constexpr int kMax = 4;

float area(const Q *a, const Q *b, const Q *c) {
    return static_cast<float>(b[3].i[0] - a[3].i[0]) * static_cast<float>(c[3].i[1] - a[3].i[1]) - static_cast<float>(c[3].i[0] - a[3].i[0]) * static_cast<float>(b[3].i[1] - a[3].i[1]);
}

// Luz realista no lugar da sombra chapada: claridade do ceu e do chao, sol com passagem suave, brilho e luz de contorno.
// Sai como cor do vertice (128 = cor da textura), que os muitos triangulos do modelo arredondado deixam lisa.
V3 relight(V3 at, V3 n) {
    V3 eye = g_eye - at;
    if (!unit(eye)) eye = n;
    const V3 sun{-g_light.f[0], -g_light.f[1], -g_light.f[2]};  // o jogo guarda para onde a sombra cai
    V3 key = sun * 0.72f + eye * 0.42f + V3{0.0f, 0.0f, 0.22f};  // luz de estudio: puxada para a camera, para o rosto nao ficar cortado pela sombra
    if (!unit(key)) key = sun;
    const float ndl = dot(n, key), ndv = std::max(0.0f, dot(n, eye));
    const auto smooth = [](float a, float b, float x) {
        const float t = std::max(0.0f, std::min(1.0f, (x - a) / (b - a)));
        return t * t * (3.0f - 2.0f * t);
    };
    const float dry = 1.0f - g_cloud, up = 0.5f + 0.5f * n.z;
    const float lit = smooth(-0.22f, 0.52f, ndl), pass = lit * (1.0f - lit) * 4.0f;
    // sombra quente e viva (nunca cinza), claro quase neutro; por cima dela so um pouco de volume
    const V3 shadow{0.74f, 0.67f, 0.70f}, bright{1.00f, 0.98f, 0.95f};
    V3 c = shadow * (1.0f - lit) + bright * lit;
    c = c + V3{0.060f, 0.004f, -0.014f} * (pass * (0.4f + 0.6f * dry));
    c = c * (0.93f + 0.07f * up + 0.05f * std::max(0.0f, ndl));
    c = V3{c.x * (1.0f - 0.10f * g_cloud), c.y * (1.0f - 0.07f * g_cloud), c.z * (1.0f - 0.02f * g_cloud)};
    c = V3{c.x * (1.0f - 0.20f * g_wet), c.y * (1.0f - 0.18f * g_wet), c.z * (1.0f - 0.14f * g_wet)};
    if (g_wet > 0.02f) {  // so molhado brilha
        V3 half = sun + eye;
        if (unit(half)) {
            const float h = std::max(0.0f, dot(n, half)), h2 = h * h, h4 = h2 * h2, h8 = h4 * h4, h16 = h8 * h8;
            c = c + V3{0.95f, 0.98f, 1.0f} * (g_wet * 0.38f * h16 * h16);
        }
    }
    const float e = 1.0f - ndv;
    c = c + V3{0.50f, 0.50f, 0.52f} * (e * e * e * (0.16f + 0.30f * up * lit + 0.22f * g_wet));  // fio de luz no contorno
    c = c + V3{0.40f, 0.45f, 0.56f} * (g_flash * (0.5f + 0.5f * up));
    return c;
}
void paint(Q &color, V3 at, V3 n, V3 base) {
    const V3 l = relight(at, n);
    color.i[0] = static_cast<std::int32_t>(std::min(255.0f, base.x * l.x));
    color.i[1] = static_cast<std::int32_t>(std::min(255.0f, base.y * l.y));
    color.i[2] = static_cast<std::int32_t>(std::min(255.0f, base.z * l.z));
}

float shade(V3 n) { return std::max(0.0f, n.x * g_light.f[0] + n.y * g_light.f[1] + n.z * g_light.f[2]) + g_light.f[3]; }

// ---- Material ponto a ponto. A cor do vertice leva a normal vista da camera (r, g), a luz do sol (b) e o tipo de material (a);
// a nevoa, que os personagens nao usam, leva uma posicao: ao longo do braco ou da perna, ou em volta da cabeca.
enum Part : std::uint32_t { body = 1, hair = 2, face = 3, brow = 4, palm = 5, sole = 6, limb = 7 };
struct Kind {
    std::uint32_t code = 0;      // parte + 8 x dobra
    const pn_roupa::Joint *joint = nullptr;
    V3 origin, across;           // cabelo: atravessado aos fios
};
V3 vec(const float *f) { return {f[0], f[1], f[2]}; }

Kind part_of(V3 c) {
    Kind best{body, nullptr};
    float nearest = 1.0f;
    for (std::size_t i = 0; i < g_close_count; ++i) {
        const pn_roupa::Joint &j = g_joints[g_close[i]];
        const V3 d = c - vec(j.at);
        const float up = dot(d, vec(j.up)), front = dot(d, vec(j.front)), far = dot(d, d), across = std::sqrt(std::max(0.0f, far - up * up));
        switch (j.kind) {
        case pn_roupa::Joint::head: {
            if (up < -4.0f || up > 48.0f || far > 46.0f * 46.0f) break;
            const float side = std::sqrt(std::max(0.0f, far - up * up - front * front));
            if (std::sqrt(front * front + side * side) > (up < 1.5f ? 8.5f : up < 6.0f ? 11.0f : 13.5f) + std::max(0.0f, up - 4.0f) * 1.3f) break;  // gola e ombro
            const std::uint32_t which = front > 3.0f && up < 9.0f && side < 8.0f ? face : front > 2.0f && up >= 5.0f && up < 19.0f && side < 9.0f ? brow : hair;
            return {which, &j};
        }
        case pn_roupa::Joint::hand:
            if (const float r = std::sqrt(far) / 11.0f; up > -1.5f && r < nearest) nearest = r, best = {palm, &j};
            break;
        case pn_roupa::Joint::foot:
            if (const float r = std::sqrt(far) / 17.0f; up > -5.0f && r < nearest) nearest = r * 0.5f, best = {sole, &j};
            break;
        case pn_roupa::Joint::elbow:
        case pn_roupa::Joint::knee: {
            const bool knee = j.kind == pn_roupa::Joint::knee;
            const float r = std::max(across / (knee ? 15.0f : 11.0f), std::fabs(up) / (knee ? 30.0f : 21.0f));
            if (r < nearest) nearest = r, best = {limb | static_cast<std::uint32_t>(std::lround(j.bend * 15.0f)) * 8u, &j};
            break;
        }
        case pn_roupa::Joint::hip:
            if (best.code == body && up < 8.0f && up > -16.0f && far < 26.0f * 26.0f && front < 2.0f) best = {body | 15u * 8u, nullptr};
            break;
        }
    }
    return best;
}

// O triangulo guarda o material que teve na maioria das poses: ao virar a cabeca, a gola nao vira cabelo nem pisca
struct Vote { std::uint8_t count[8] = {}, now = 0; };
std::unordered_map<std::uint32_t, Vote> g_votes;

Kind settle(std::uint32_t name, V3 c) {
    const Kind seen = part_of(c);
    if (!g_joint_count) return seen;  // ainda sem ossos (primeiro quadro): nao vale voto
    const std::uint32_t bag = body | 15u * 8u, id = seen.code == bag ? 0u : seen.code & 7u;
    if (g_votes.size() > 150000) g_votes.clear();
    const auto [it, fresh] = g_votes.try_emplace(name);
    Vote &v = it->second;
    if (fresh) v.now = static_cast<std::uint8_t>(id);
    if (v.count[id] >= 250)
        for (std::uint8_t &n : v.count) n /= 2;
    ++v.count[id];
    if (v.count[id] > v.count[v.now] + 40) v.now = static_cast<std::uint8_t>(id);
    if (v.now == id) return seen;
    if (v.now == 0) return {bag, nullptr};
    if (v.now == body) return {body, nullptr};
    const pn_roupa::Joint *found = nullptr;
    float least = 60.0f * 60.0f;
    for (std::size_t i = 0; i < g_close_count; ++i) {
        const pn_roupa::Joint &j = g_joints[g_close[i]];
        const bool fits = v.now == palm ? j.kind == pn_roupa::Joint::hand : v.now == sole ? j.kind == pn_roupa::Joint::foot : v.now == limb ? j.kind == pn_roupa::Joint::elbow || j.kind == pn_roupa::Joint::knee : j.kind == pn_roupa::Joint::head;
        if (!fits) continue;
        const V3 d = c - vec(j.at);
        if (const float l = dot(d, d); l < least) least = l, found = &j;
    }
    if (!found) return seen;
    return {v.now | (v.now == limb ? static_cast<std::uint32_t>(std::lround(found->bend * 15.0f)) * 8u : 0u), found};
}

// Para onde correm os fios neste triangulo: numa mecha comprida, da base para a ponta; no resto, do alto da cabeca para fora
void comb(Kind &k, const V3 (&p)[3], V3 centre) {
    const auto cross = [](V3 a, V3 b) { return V3{a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; };
    V3 face_way = cross(p[1] - p[0], p[2] - p[0]);
    k.origin = centre;
    if (!unit(face_way)) return;
    float least = 1e30f, most = 0.0f;
    int tip = 0;
    for (int i = 0; i < 3; ++i) {
        const V3 e = p[(i + 2) % 3] - p[(i + 1) % 3];  // lado oposto ao vertice i
        const float l = dot(e, e);
        if (l < least) least = l, tip = i;
        most = std::max(most, l);
    }
    V3 along = p[tip] - (p[(tip + 1) % 3] + p[(tip + 2) % 3]) * 0.5f;
    if (most < least * 3.2f) along = centre - vec(k.joint->at) - vec(k.joint->up) * 26.0f;
    along = along - face_way * dot(along, face_way);
    if (!unit(along)) return;
    k.across = cross(face_way, along);
}

std::uint32_t place_on(const Kind &k, V3 p) {
    if (!k.joint) return 1u;
    const V3 d = p - vec(k.joint->at), up = vec(k.joint->up), front = vec(k.joint->front);
    const std::uint32_t part = k.code & 7u;
    float v;
    if (part == hair) {
        v = 128.0f + dot(p - k.origin, k.across) * 8.0f;
    } else if (part == limb) v = 128.0f + dot(d, up) * 4.0f;
    else v = 128.0f + dot(d, up) * 5.0f;
    return static_cast<std::uint32_t>(std::max(1.0f, std::min(255.0f, v + 0.5f)));
}

void encode(Q *g, const Kind &k, V3 at, V3 n) {
    V3 eye = g_eye - at;
    if (!unit(eye)) eye = n;
    V3 r = g_right - eye * dot(g_right, eye);
    unit(r);
    V3 d = g_down - eye * dot(g_down, eye) - r * dot(g_down, r);
    unit(d);
    float x = dot(n, r), y = dot(n, d);
    if (dot(n, eye) < 0.0f) {  // virou para tras na beira: fica de lado
        const float l = std::sqrt(x * x + y * y);
        if (l > 1e-4f) x /= l, y /= l;
    }
    const V3 sun{-g_light.f[0], -g_light.f[1], -g_light.f[2]};
    V3 key = sun * 0.72f + eye * 0.42f + V3{0.0f, 0.0f, 0.22f};
    if (!unit(key)) key = sun;
    const auto byte = [](float v) { return static_cast<std::int32_t>(std::max(0.0f, std::min(255.0f, 127.5f + v * 127.5f + 0.5f))); };
    g[2].i[0] = byte(x), g[2].i[1] = byte(y), g[2].i[2] = byte(dot(n, key));
    g[2].i[3] = static_cast<std::int32_t>(128u + k.code);
    g[3].u[3] = (g[3].u[3] & 0x8000u) | (place_on(k, at) << 4) | 0x5A5A0000u;
}

bool plain(const Point &v, V3 tint) {  // um tom so (o do mapa) e opaco: personagem sumindo fica com a luz de antes
    return std::fabs(v.base.x - tint.x) < 1.5f && std::fabs(v.base.y - tint.y) < 1.5f && std::fabs(v.base.z - tint.z) < 1.5f && v.out[2].i[3] >= 126 && v.out[2].i[3] <= 128;
}
std::uint32_t g_other = 0;  // triangulos deste pacote que ficaram com a luz de antes

void emit(const Point *t[3], int level, bool outline, const int (&edge)[3]) {
    const V3 p[3] = {t[0]->p, t[1]->p, t[2]->p}, n[3] = {t[0]->n, t[1]->n, t[2]->n};
    // pontos de controle das arestas: e[a][b] = ponto perto de a na aresta a-b
    V3 e[3][3];
    for (int a = 0; a < 3; ++a)
        for (int b = 0; b < 3; ++b)
            if (a != b) e[a][b] = (p[a] * 2.0f + p[b] - n[a] * (dot(p[b] - p[a], n[a]) * keep(n[a], n[b]))) * (1.0f / 3.0f);
    const V3 mid = (e[0][1] + e[0][2] + e[1][0] + e[1][2] + e[2][0] + e[2][1]) * (1.0f / 6.0f), flat = (p[0] + p[1] + p[2]) * (1.0f / 3.0f);
    const V3 centre = mid + (mid - flat) * 0.5f;
    const float iq[3] = {t[0]->out[1].f[2], t[1]->out[1].f[2], t[2]->out[1].f[2]};
    // normal no meio de cada aresta (curva como a superficie) e se a sombra do jogo e mesmo a conta que conhecemos
    V3 half[3];
    for (int a = 0; a < 3; ++a) {
        const int b = (a + 1) % 3;
        const V3 d = p[b] - p[a], sum = n[a] + n[b];
        const float l = dot(d, d);
        half[a] = l > 1e-9f ? sum - d * (dot(d, sum) * keep(n[a], n[b]) / l) : sum;
        if (!unit(half[a])) half[a] = n[a];
    }
    const bool lit = !outline && std::fabs(shade(n[0]) - t[0]->out[0].f[1]) < 0.03f && std::fabs(shade(n[1]) - t[1]->out[0].f[1]) < 0.03f &&
                     std::fabs(shade(n[2]) - t[2]->out[0].f[1]) < 0.03f;
    const bool fine = g_fine && !outline && plain(*t[0], t[0]->base) && plain(*t[1], t[0]->base) && plain(*t[2], t[0]->base);
    const auto tone = [](float v) { return static_cast<std::uint32_t>(std::max(0.0f, std::min(255.0f, v + 0.5f))); };
    const std::uint32_t tint[2] = {(tone(t[0]->base.x) | (tone(t[0]->base.y) << 8)) << 16, tone(t[0]->base.z) << 16};
    Kind kind = fine ? settle(t[0]->name * 3u ^ t[1]->name * 5u ^ t[2]->name * 7u, flat) : Kind{};
    if ((kind.code & 7u) == hair) comb(kind, p, flat);
    if (!fine) ++g_other;
    Q grid[kMax + 1][kMax + 1][4];
    const float step = 1.0f / static_cast<float>(level);
    for (int i = 0; i <= level; ++i)
        for (int j = 0; j <= level - i; ++j) {
            Q *g = grid[i][j];
            const int corner = i == level ? 1 : j == level ? 2 : (i | j) == 0 ? 0 : -1;
            if (corner >= 0) {
                std::memcpy(g, t[corner]->out, sizeof t[corner]->out);
                g[3].u[3] = 0x8000u;
                if (fine) encode(g, kind, p[corner], n[corner]);
                continue;
            }
            const float b[3] = {1.0f - static_cast<float>(i + j) * step, static_cast<float>(i) * step, static_cast<float>(j) * step};
            V3 at = p[0] * (b[0] * b[0] * b[0]) + p[1] * (b[1] * b[1] * b[1]) + p[2] * (b[2] * b[2] * b[2]) + centre * (6.0f * b[0] * b[1] * b[2]);
            for (int a = 0; a < 3; ++a)
                for (int c = 0; c < 3; ++c)
                    if (a != c) at = at + e[a][c] * (3.0f * b[a] * b[a] * b[c]);
            V3 m = n[0] * (b[0] * b[0]) + n[1] * (b[1] * b[1]) + n[2] * (b[2] * b[2]) + half[0] * (2.0f * b[0] * b[1]) + half[1] * (2.0f * b[1] * b[2]) + half[2] * (2.0f * b[2] * b[0]);
            const bool turned = unit(m);
            if (outline && turned) at = at + m * (b[0] * t[0]->thick + b[1] * t[1]->thick + b[2] * t[2]->thick);
            float s[3];
            const float w = project(at, s);
            s[0] += b[0] * t[0]->dx + b[1] * t[1]->dx + b[2] * t[2]->dx;
            s[1] += b[0] * t[0]->dy + b[1] * t[1]->dy + b[2] * t[2]->dy;
            s[2] += b[0] * t[0]->dz + b[1] * t[1]->dz + b[2] * t[2]->dz;
            for (int k = 0; k < 4; ++k) {
                g[0].f[k] = 0;
                g[1].f[k] = 0;
                g[2].i[k] = 0;
            }
            if (!outline) {
                // sombra do desenho (linear) e textura (com perspectiva)
                for (int k = 0; k < 2; ++k) {
                    g[0].f[k] = b[0] * t[0]->out[0].f[k] + b[1] * t[1]->out[0].f[k] + b[2] * t[2]->out[0].f[k];
                    float uv = 0;
                    for (int c = 0; c < 3; ++c) uv += b[c] * t[c]->out[1].f[k] / iq[c];
                    g[1].f[k] = uv / w;
                }
                if (g_soft && turned) g[0].f[1] = g_light.f[3];
                else if (lit && turned) g[0].f[1] = shade(m);
                g[0].f[2] = 1.0f;
                g[1].f[2] = 1.0f / w;
                for (int k = 0; k < 4; ++k)
                    g[2].i[k] = static_cast<std::int32_t>(b[0] * static_cast<float>(t[0]->out[2].i[k]) + b[1] * static_cast<float>(t[1]->out[2].i[k]) +
                                                          b[2] * static_cast<float>(t[2]->out[2].i[k]) + 0.5f);
                if (g_soft && turned && !fine) paint(g[2], at, m, t[0]->base * b[0] + t[1]->base * b[1] + t[2]->base * b[2]);
            }
            g[3].i[0] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[0]))));
            g[3].i[1] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[1]))));
            g[3].i[2] = static_cast<std::int32_t>(std::max(0.0f, s[2]));
            g[3].u[3] = 0x8000u;
            if (fine) encode(g, kind, at, turned ? m : n[0]);
        }
    // aresta com menos divisoes que o miolo: os pontos dela ficam em cima da linha que o vizinho desenha
    for (int k = 0; k < 3; ++k) {
        const int n = edge[k];
        if (n >= level) continue;
        const auto on_edge = [&](float x, float (&s)[3]) {  // ponto da curva desta aresta, na tela
            const int a = k, c = (k + 1) % 3;
            if (x < 1e-4f || x > 1.0f - 1e-4f) {
                for (int i = 0; i < 3; ++i) s[i] = static_cast<float>(t[x < 0.5f ? a : c]->out[3].i[i]);
                return;
            }
            const float u = 1.0f - x;
            V3 at = p[a] * (u * u * u) + p[c] * (x * x * x) + e[a][c] * (3.0f * u * u * x) + e[c][a] * (3.0f * u * x * x);
            V3 m = t[a]->n * (u * u) + t[c]->n * (x * x) + half[a] * (2.0f * u * x);
            if (outline && unit(m)) at = at + m * (u * t[a]->thick + x * t[c]->thick);
            project(at, s);
            s[0] = std::floor(s[0] + u * t[a]->dx + x * t[c]->dx), s[1] = std::floor(s[1] + u * t[a]->dy + x * t[c]->dy), s[2] += u * t[a]->dz + x * t[c]->dz;
        };
        for (int q = 1; q < level; ++q) {
            const float x = static_cast<float>(q) * step, along = x * static_cast<float>(n), low = std::floor(along + 1e-4f), part = along - low;
            if (part < 1e-3f) continue;
            float s0[3], s1[3];
            on_edge(low / static_cast<float>(n), s0), on_edge((low + 1.0f) / static_cast<float>(n), s1);
            Q &g = k == 0 ? grid[q][0][3] : k == 1 ? grid[level - q][q][3] : grid[0][level - q][3];
            g.i[0] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::round(s0[0] + (s1[0] - s0[0]) * part))));
            g.i[1] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::round(s0[1] + (s1[1] - s0[1]) * part))));
            g.i[2] = static_cast<std::int32_t>(std::max(0.0f, s0[2] + (s1[2] - s0[2]) * part));
        }
    }
    const float side = t[2]->spin;
    // uma tira por fileira: os dois primeiros vertices nao desenham
    for (int i = 0; i < level; ++i) {
        int count = 0, shown = 0;
        const std::size_t row = g_packet.size();
        const Q *seen[2] = {};
        const auto put = [&](const Q *g) {
            const std::size_t old = g_packet.size();
            g_packet.insert(g_packet.end(), g, g + 4);
            if (fine) g_packet[old + 3].u[0] |= tint[0], g_packet[old + 3].u[1] |= tint[1];  // o GS so le 16 bits de cada; o resto leva o tom
            // no contorno so aparece o lado de tras; na tira o giro alterna a cada vertice
            if (++count > 2 && (!outline || (area(seen[0], seen[1], g) * side * (count & 1 ? 1.0f : -1.0f) > 0.0f))) g_packet[old + 3].u[3] &= ~0x8000u, ++shown;
            seen[0] = seen[1];
            seen[1] = g;
        };
        for (int j = 0; j <= level - i; ++j) {
            put(grid[i][j]);
            if (j < level - i) put(grid[i + 1][j]);
        }
        if (!shown) g_packet.resize(row);
    }
}

}

void set_light(bool realistic) { g_real.store(realistic || std::getenv("PN_LUZ"), std::memory_order_relaxed); }
void set_material(bool on) { g_rich.store(on || std::getenv("PN_MATERIAL"), std::memory_order_relaxed); }
bool material() { return g_rich.load(std::memory_order_relaxed) && g_real.load(std::memory_order_relaxed); }
Look look() {
    const std::lock_guard<std::mutex> lock(g_look_mutex);
    return g_look;
}
void set_level(int level) { g_level.store(std::max(1, std::min(kMax, level)), std::memory_order_relaxed); }
int level() { return g_level.load(std::memory_order_relaxed); }

void begin(std::uint64_t key, std::uint32_t pc, const std::uint8_t *mem, std::uint32_t top) {
    g_family = nullptr;
    g_soft = g_real.load(std::memory_order_relaxed);
    if (level() < 2 && !g_soft) return;
    const std::uint32_t hash = static_cast<std::uint32_t>(key >> 32);
    for (const Family &f : kFamilies)
        if (f.hash == hash && f.pc == pc) g_family = &f;
    if (!g_family) {
        g_followed[0] = g_followed[1] = false;
        return;
    }
    g_joined = false;
    const Q head = at(mem, top);
    const std::uint32_t count = head.u[0] & 0x7FFFu, mark = head.u[2] & 0xFFFFu;
    if (!count || count > 128u) {
        g_followed[0] = g_followed[1] = false;
        g_family = nullptr;
        return;
    }
    g_joined = mark == 0u;
    float spin = g_joined ? (g_tail[g_family->outline][1].cut ? 1.0f : -1.0f) * g_tail[g_family->outline][1].spin : 1.0f;
    const bool rigid = mark == 0xC000u || (mark == 0u && g_family->rigid);
    for (std::uint32_t i = 0; i < 4; ++i) g_view[i] = at(mem, i);
    g_light = at(mem, 18);
    g_wet = pn_clima::soaked();
    g_cloud = pn_clima::cloudy();
    g_flash = pn_clima::flash();
    {   // o olho e o ponto que cai em x = y = w = 0
        const V3 a{g_view[0].f[0], g_view[1].f[0], g_view[2].f[0]}, b{g_view[0].f[1], g_view[1].f[1], g_view[2].f[1]}, c{g_view[0].f[3], g_view[1].f[3], g_view[2].f[3]};
        const auto cross = [](V3 p, V3 q) { return V3{p.y * q.z - p.z * q.y, p.z * q.x - p.x * q.z, p.x * q.y - p.y * q.x}; };
        const V3 bc = cross(b, c), ca = cross(c, a), ab = cross(a, b);
        const float det = dot(a, bc);
        g_eye = det != 0.0f ? (bc * g_view[3].f[0] + ca * g_view[3].f[1] + ab * g_view[3].f[3]) * (-1.0f / det) : V3{};
    }
    g_fine = g_soft && !g_family->outline && material() && gs::material_ready();
    if (g_fine) {
        const auto column = [&](int c) { return V3{g_view[0].f[c], g_view[1].f[c], g_view[2].f[c]}; };
        g_front = column(3), g_right = column(0), g_down = column(1);
        unit(g_front);
        g_right = g_right - g_front * dot(g_right, g_front), unit(g_right);
        g_down = g_down - g_front * dot(g_down, g_front) - g_right * dot(g_down, g_right), unit(g_down);
        if (g_joint_frame != ps2::frame_count()) {
            g_joint_frame = ps2::frame_count();
            g_joint_count = pn_roupa::joints(g_world_joints.data(), g_world_joints.size(), g_joint_camera);
            g_joint_view[0].u[0] = ~g_view[0].u[0];
        }
        if (std::memcmp(g_joint_view, g_view, sizeof g_view) != 0) {
            std::memcpy(g_joint_view, g_view, sizeof g_view);
            const auto world = [&](int i) { V3 v{g_joint_camera.axis[i][0], g_joint_camera.axis[i][1], g_joint_camera.axis[i][2]}; unit(v); return v; };
            const V3 wr = world(0), wd = world(1), wf = world(2), eye{g_joint_camera.eye[0], g_joint_camera.eye[1], g_joint_camera.eye[2]};
            const auto turn = [&](V3 v) { return g_right * dot(v, wr) + g_down * dot(v, wd) + g_front * dot(v, wf); };
            for (std::size_t i = 0; i < g_joint_count; ++i) {
                const pn_roupa::Joint &w = g_world_joints[i];
                pn_roupa::Joint &j = g_joints[i];
                j = w;
                const V3 a = turn(vec(w.at) - eye) + g_eye, u = turn(vec(w.up)), f = turn(vec(w.front));
                j.at[0] = a.x, j.at[1] = a.y, j.at[2] = a.z, j.up[0] = u.x, j.up[1] = u.y, j.up[2] = u.z, j.front[0] = f.x, j.front[1] = f.y, j.front[2] = f.z;
            }
            const std::lock_guard<std::mutex> lock(g_look_mutex);
            const V3 sun{-g_light.f[0], -g_light.f[1], -g_light.f[2]};
            g_look.sun[0] = dot(sun, g_right), g_look.sun[1] = dot(sun, g_down), g_look.sun[2] = -dot(sun, g_front);
            g_look.up[0] = wr.z, g_look.up[1] = wd.z, g_look.up[2] = -wf.z;
            g_look.wet = g_wet, g_look.cloud = g_cloud, g_look.flash = g_flash;
        }
    }
    g_top = top;
    g_now.assign(count, Point{});
    std::uint32_t q = top + 1;
    const Bone one = bone(mem, head.u[3]);
    if (g_weld_frame != ps2::frame_count() || g_weld.size() > 60000) {
        g_weld_frame = ps2::frame_count();
        g_weld.clear();
    }
    for (Point &v : g_now) {
        std::int32_t flag = 0;
        if (g_fine) {
            const Q p = at(mem, q + 3), st = at(mem, q + 1);
            v.name = (p.u[0] * 0x9E3779B1u) ^ (p.u[1] * 0x85EBCA77u) ^ (p.u[2] * 0xC2B2AE3Du) ^ (st.u[0] * 0x27D4EB2Fu) ^ (st.u[1] * 0x165667B1u);
        }
        if (rigid) {
            const Q n = at(mem, q + 2), p = at(mem, q + 3);
            v.p = one.point({p.f[0], p.f[1], p.f[2]});
            v.n = one.turn({static_cast<float>(n.i[0]), static_cast<float>(n.i[1]), static_cast<float>(n.i[2])});
            flag = n.i[3];
            q += 4;
        } else {
            flag = at(mem, q + 2).i[3];  // vale o do primeiro osso
            for (int left = at(mem, q).i[2]; left > 0 && q < top + 1024u; --left, q += 4) {
                const Q h = at(mem, q), n = at(mem, q + 2), p = at(mem, q + 3);
                const Bone b = bone(mem, h.u[1]);
                const float weight = static_cast<float>(h.i[0]) / 4096.0f;
                v.p = v.p + b.point({p.f[0], p.f[1], p.f[2]}) * weight;
                v.n = v.n + b.turn({static_cast<float>(n.i[0]), static_cast<float>(n.i[1]), static_cast<float>(n.i[2])}) * weight;
            }
        }
        v.good = unit(v.n);
        v.cut = flag != 0;
        if (v.cut) spin = flag == 1 ? 1.0f : -1.0f;
        v.spin = spin;
        spin = v.cut ? spin : -spin;
        if (v.good) weld(v);
    }
    if (g_fine) {
        V3 lo = g_now[0].p, hi = lo;
        for (const Point &v : g_now) {
            lo = {std::min(lo.x, v.p.x), std::min(lo.y, v.p.y), std::min(lo.z, v.p.z)};
            hi = {std::max(hi.x, v.p.x), std::max(hi.y, v.p.y), std::max(hi.z, v.p.z)};
        }
        g_close_count = 0;
        for (std::size_t i = 0; i < g_joint_count && g_close_count < sizeof g_close; ++i) {
            const pn_roupa::Joint &j = g_joints[i];
            const float m = j.kind == pn_roupa::Joint::head ? 52.0f : 32.0f;
            if (j.at[0] + m < lo.x || j.at[0] - m > hi.x || j.at[1] + m < lo.y || j.at[1] - m > hi.y || j.at[2] + m < lo.z || j.at[2] - m > hi.z) continue;
            g_close[g_close_count++] = static_cast<std::uint8_t>(i);
        }
    }
    // roupa: escolhe as pecas perto deste pedaco do modelo, e so elas entram na conta de cada vertice
    if (g_tube_frame != ps2::frame_count()) {
        g_tube_frame = ps2::frame_count();
        g_tube_count = pn_roupa::tubes(g_world_tubes.data(), g_world_tubes.size(), g_camera);
        g_tube_view[0].u[0] = ~g_view[0].u[0];
    }
    if (g_tube_count && std::memcmp(g_tube_view, g_view, sizeof g_view) != 0) {
        // os vertices vem no espaco do personagem, com giro e inclinacao. A camera existe nos dois espacos: os eixos dela fazem a troca
        std::memcpy(g_tube_view, g_view, sizeof g_view);
        const auto column = [&](int c) { return V3{g_view[0].f[c], g_view[1].f[c], g_view[2].f[c]}; };
        V3 front = column(3), right = column(0), down = column(1);
        unit(front);
        right = right - front * dot(right, front), unit(right);
        down = down - front * dot(down, front) - right * dot(down, right), unit(down);
        const auto world = [&](int i) { V3 v{g_camera.axis[i][0], g_camera.axis[i][1], g_camera.axis[i][2]}; unit(v); return v; };
        const V3 wr = world(0), wd = world(1), wf = world(2), eye{g_camera.eye[0], g_camera.eye[1], g_camera.eye[2]};
        const auto turn = [&](V3 v) { return right * dot(v, wr) + down * dot(v, wd) + front * dot(v, wf); };
        for (std::size_t i = 0; i < g_tube_count; ++i) {
            const pn_roupa::Tube &w = g_world_tubes[i];
            pn_roupa::Tube &t = g_tubes[i];
            const V3 a = turn(V3{w.a[0], w.a[1], w.a[2]} - eye) + g_eye, b = turn(V3{w.b[0], w.b[1], w.b[2]} - eye) + g_eye, push = turn({w.push[0], w.push[1], w.push[2]});
            t.a[0] = a.x, t.a[1] = a.y, t.a[2] = a.z, t.b[0] = b.x, t.b[1] = b.y, t.b[2] = b.z, t.push[0] = push.x, t.push[1] = push.y, t.push[2] = push.z, t.wide = w.wide;
        }
    }
    if (g_tube_count) {
        V3 lo = g_now[0].p, hi = lo;
        for (const Point &v : g_now) {
            lo = {std::min(lo.x, v.p.x), std::min(lo.y, v.p.y), std::min(lo.z, v.p.z)};
            hi = {std::max(hi.x, v.p.x), std::max(hi.y, v.p.y), std::max(hi.z, v.p.z)};
        }
        std::uint8_t near[24];
        std::size_t count = 0;
        for (std::size_t i = 0; i < g_tube_count && count < 24; ++i) {
            const pn_roupa::Tube &t = g_tubes[i];
            const float m = t.wide * 1.6f;
            if (std::max(t.a[0], t.b[0]) + m < lo.x || std::min(t.a[0], t.b[0]) - m > hi.x || std::max(t.a[1], t.b[1]) + m < lo.y || std::min(t.a[1], t.b[1]) - m > hi.y ||
                std::max(t.a[2], t.b[2]) + m < lo.z || std::min(t.a[2], t.b[2]) - m > hi.z) continue;
            near[count++] = static_cast<std::uint8_t>(i);
        }
        if (count)
            for (Point &v : g_now)
                if (v.good) v.push = cloth_push(v.p, near, count);
    }
}

// a tela do jogo ja foi conferida no lugar antigo; agora o vertice vai para o lugar do pano
void dress(Point &v) {
    if (!v.good || dot(v.push, v.push) < 1e-4f) return;
    v.p = v.p + v.push;
    float s[3];
    const float w = project(v.p + v.n * v.thick, s);
    if (w < 8.0f) { v.p = v.p - v.push; v.push = {}; return; }
    v.out[3].i[0] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[0] + v.dx))));
    v.out[3].i[1] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[1] + v.dy))));
    v.out[3].i[2] = static_cast<std::int32_t>(std::max(0.0f, s[2] + v.dz));
    for (int c = 0; c < 3; ++c) v.out[1].f[c] *= v.w / w;  // textura com perspectiva
    v.w = w;
}

// compara a nossa conta com a do jogo; se nao bater, o vertice fica como estava
void measure(Point &v, float thick, float limit) {
    float s[3];
    v.thick = thick;
    v.w = project(v.p + v.n * thick, s);
    v.dx = static_cast<float>(v.out[3].i[0]) - s[0];
    v.dy = static_cast<float>(v.out[3].i[1]) - s[1];
    v.dz = static_cast<float>(v.out[3].i[2]) - s[2];
    v.good = dot(v.n, v.n) > 0.5f && v.w > 8.0f && std::fabs(v.dx) < limit && std::fabs(v.dy) < limit;
}

bool kick(const std::uint8_t *mem, std::uint32_t address) {
    if (!g_family) return false;
    const std::uint32_t start = address & 1023u, count = static_cast<std::uint32_t>(g_now.size());
    if (start != (g_top & 1023u) && start != ((g_top - 8u) & 1023u)) return false;
    const Q tag = at(mem, start);
    const std::uint32_t loops = tag.u[0] & 0x7FFFu, extra = loops - count;
    // so o pacote de vertices: quatro registradores, sem PRIM
    if ((tag.u[1] & 0xFC004000u) != 0x40000000u || (extra != 0 && extra != 2)) return false;
    Point *tail = g_tail[g_family->outline];
    // a segunda passada so escurecia com a sombra de desenho. Com a primeira inteira em material novo, ela nao muda nada: nem vai
    static bool whole = false;
    if (tag.u[2] == 0x5FF2u && !g_family->outline && g_fine && whole) return true;
    whole = false;
    constexpr float limit = 24.0f;
    float up = 0, down = 0;
    for (std::uint32_t i = 0; i < count; ++i) {
        Point &v = g_now[i];
        for (std::uint32_t k = 0; k < 4; ++k) v.out[k] = at(mem, start + 1 + (i + extra) * 4 + k);
        if (!g_family->outline) continue;
        float s0[3], s1[3];
        if (project(v.p, s0) < 8.0f || project(v.p + v.n, s1) < 8.0f) continue;
        const float ex = s1[0] - s0[0], ey = s1[1] - s0[1];
        up += ex * (static_cast<float>(v.out[3].i[0]) - s0[0]) + ey * (static_cast<float>(v.out[3].i[1]) - s0[1]);
        down += ex * ex + ey * ey;
    }
    const float thick = down > 0.0f ? up / down : 0.0f;
    for (Point &v : g_now) measure(v, thick, limit), dress(v);
    // os dois do pacote anterior: com a emenda copiada no proprio pacote, vale o que esta nele
    if (extra == 2)
        for (std::uint32_t i = 0; i < 2; ++i) {
            Point &v = tail[i];
            for (std::uint32_t k = 0; k < 4; ++k) v.out[k] = at(mem, start + 1 + i * 4 + k);
            if (v.good) v.p = v.p - v.push;  // ele ja tinha ido para o lugar do pano
            measure(v, 0.0f, limit);
            dress(v);
        }
    if (g_soft && !g_family->outline) {
        const auto light = [&](Point &v) {
            v.base = {static_cast<float>(v.out[2].i[0]), static_cast<float>(v.out[2].i[1]), static_cast<float>(v.out[2].i[2])};
            if (!v.good) return;
            paint(v.out[2], v.p, v.n, v.base);
            v.out[0].f[1] = g_light.f[3];
        };
        for (Point &v : g_now) light(v);
        if (extra == 2) light(tail[0]), light(tail[1]);
    }
    if (g_soft && g_family->outline)
        for (Point &v : g_now) {  // traco fino: menos desenho animado
            if (!v.good) continue;
            const float slim = v.thick * 0.42f;
            float s[3];
            project(v.p + v.n * slim, s);
            v.thick = slim;
            v.out[3].i[0] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[0] + v.dx))));
            v.out[3].i[1] = static_cast<std::int32_t>(std::max(0.0f, std::min(65535.0f, std::floor(s[1] + v.dy))));
            v.out[3].i[2] = static_cast<std::int32_t>(std::max(0.0f, s[2] + v.dz));
        }
    static const bool log = std::getenv("PN_MODELO_LOG") != nullptr;
    int bad = 0;
    for (const Point &v : g_now) bad += !v.good;
    if (log) {
        static int left = 400;
        if (left > 0 && left--)
            std::fprintf(stderr, "[modelo] pc %x n %u extra %u ruins %d w %.0f grosso %.3f d %.1f %.1f %.1f regs %x\n", g_family->pc, count, extra, bad, g_now[0].w, thick, g_now[0].dx, g_now[0].dy, g_now[0].dz, tag.u[2]);
    }
    // detalhe conforme o tamanho na tela: de longe os triangulos extras seriam menores que um ponto e so pesariam
    const float away = g_now[0].w;
    // e com um teto por cena: numa cena de golpe com tudo de perto eram 130 mil triangulos, e o processador nao dava conta
    static std::uint64_t scene = 0;
    static std::uint32_t made = 0;
    static int most = kMax;
    static bool spare = true;  // ha folga para caprichar na beira do corpo
    if (scene != ps2::frame_count()) {
        scene = ps2::frame_count();
        if (made > 42000u) most = std::max(1, most - 1);
        else if (made && made < 16000u) most = std::min(kMax, most + 1);
        spare = made < 26000u;
        made = 0;
    }
    const int want = std::min(most, away > 3200.0f ? 1 : 2);  // so diz se vale arredondar; a conta fina e por aresta
    g_other = 0;
    g_packet.clear();
    g_packet.push_back(tag);
    const auto point = [&](std::int64_t i) -> const Point & { return i < 0 ? tail[2 + i] : g_now[static_cast<std::size_t>(i)]; };
    for (std::int64_t i = 0; i < static_cast<std::int64_t>(count); ++i) {
        const Point &c = point(i);
        if (c.cut) continue;
        const bool hidden = c.out[3].u[3] & 0x8000u;
        // continua uma tira que nao passou por aqui: os dois vertices de antes ja estao na fila do GS
        if (i < 2 && extra == 0 && !(g_joined && g_followed[g_family->outline])) {
            if (i == 0) {
                g_packet.insert(g_packet.end(), g_now[0].out, g_now[0].out + 4);
                if (count > 1) g_packet.insert(g_packet.end(), g_now[1].out, g_now[1].out + 4);
                i = 1;
            }
            continue;
        }
        const Point *t[3] = {&point(i - 2), &point(i - 1), &c};
        const bool round = (want > 1 || (g_soft && !g_family->outline)) && t[0]->good && t[1]->good && t[2]->good;
        if (hidden && !(round && g_family->outline && (i >= 2 || g_joined))) continue;
        if (log && g_family->outline && round) {
            static long votes[2][2], n = 0;
            ++votes[hidden][area(t[0]->out, t[1]->out, t[2]->out) * c.spin > 0.0f];
            if (++n % 5000 == 0) std::fprintf(stderr, "[modelo] lado: desenhados %ld %ld, escondidos %ld %ld\n", votes[0][0], votes[0][1], votes[1][0], votes[1][1]);
        }
        if (round) {
            // fora da tela: nem vai. A tela tem 512 x 448 em volta de 2048; a folga cobre a curva
            const auto out_of = [&](int axis, int half) {
                const int lo = (2048 - half - 72) * 16, hi = (2048 + half + 72) * 16;
                const int a = t[0]->out[3].i[axis], b = t[1]->out[3].i[axis], d = t[2]->out[3].i[axis];
                return (a < lo && b < lo && d < lo) || (a > hi && b > hi && d > hi);
            };
            if (out_of(0, 256) || out_of(1, 224)) continue;
            // a divisao e decidida por aresta, so com o que ha nas duas pontas: os dois triangulos vizinhos chegam ao mesmo numero e nada abre
            int edge[3], detail = 1;
            float face[3];
            for (int k = 0; k < 3; ++k) {
                V3 to = g_eye - t[k]->p;
                face[k] = unit(to) ? dot(to, t[k]->n) : 0.0f;
            }
            for (int k = 0; k < 3; ++k) {
                const Point &a = *t[k], &b = *t[(k + 1) % 3];
                const float away = (a.w + b.w) * 0.5f, least = std::min(face[k], face[(k + 1) % 3]), top = std::max(face[k], face[(k + 1) % 3]);
                const float dx = static_cast<float>(a.out[3].i[0] - b.out[3].i[0]), dy = static_cast<float>(a.out[3].i[1] - b.out[3].i[1]), size = dx * dx + dy * dy;
                int n = std::min(most, away > 3200.0f ? 1 : away > 520.0f ? std::min(level(), 2) : level());
                if (g_family->outline) n = least > 0.45f || top < -0.45f ? 1 : std::min(n, 2);  // o traco so aparece na beira
                else if (top < -0.40f) n = 1;                                                 // lado de tras, escondido
                if (size < 5.0f * 5.0f * 256.0f) n = 1;                                       // pequeno na tela ja parece redondo
                // beira do corpo: e o recorte que se ve contra o fundo, e lado comprido ali aparece reto
                else if (!g_family->outline && g_fine && spare && n >= 2 && least < 0.30f && top > -0.30f && size > 14.0f * 14.0f * 256.0f) n = std::min(kMax, n + (size > 30.0f * 30.0f * 256.0f ? 2 : 1));
                edge[k] = n;
                detail = std::max(detail, n);
            }
            made += static_cast<std::uint32_t>(detail * detail);
            emit(t, detail, g_family->outline, edge);
        } else {
            ++g_other;
            for (int k = 0; k < 3; ++k) {
                const std::size_t old = g_packet.size();
                g_packet.insert(g_packet.end(), t[k]->out, t[k]->out + 4);
                g_packet[old + 3].u[3] = k < 2 ? 0x8000u : 0u;
            }
        }
    }
    whole = g_fine && tag.u[2] == 0x512Fu && g_other == 0 && bad == 0;
    // o proximo pacote pode continuar a tira: deixa os dois ultimos vertices na fila do GS
    if (count >= 2)
        for (std::uint32_t k = count - 2; k < count; ++k) {
            const std::size_t old = g_packet.size();
            g_packet.insert(g_packet.end(), g_now[k].out, g_now[k].out + 4);
            g_packet[old + 3].u[3] = 0x8000u;
        }
    const std::uint32_t total = static_cast<std::uint32_t>((g_packet.size() - 1) / 4);
    g_packet[0].u[0] = (tag.u[0] & ~0x7FFFu) | total;
    gif::transfer(1, reinterpret_cast<const std::uint8_t *>(g_packet.data()), static_cast<std::uint32_t>(g_packet.size()));
    return true;
}

void end() {
    if (g_family) {
        g_followed[g_family->outline] = g_now.size() >= 2;
        g_followed[!g_family->outline] = false;
    }
    if (g_family && g_now.size() >= 2) {
        g_tail[g_family->outline][0] = g_now[g_now.size() - 2];
        g_tail[g_family->outline][1] = g_now[g_now.size() - 1];
    }
    g_family = nullptr;
}

}
