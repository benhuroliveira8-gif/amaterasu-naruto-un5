// Fisica da roupa. Os personagens do jogo dividem um esqueleto padrao com ossos para as partes soltas: "tail" (aba das costas),
// "cloth" (aba da frente), "muffler" (cachecol), "mant" (capa), "hair" e o rabo de cavalo, que no Naruto e a ponta da faixa.
// O jogo calcula a posicao de cada osso logo antes de desenhar (0x194390). Na volta dessa conta (0x1943EC, registrador s2) cada
// osso solto vira um pendulo: mola para a pose da animacao, vento, inercia e um limite para nao entrar no corpo.
// O giro vai na matriz local, porque o jogo refaz os ossos de cima a cada filho. A pose original fica guardada: se a animacao nao
// escreveu outra desde a ultima vez, a conta parte da original, entao nada se acumula.
#include "ps2/pn_roupa.hpp"
#include "ps2/pn_modelo.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "ps2/generated.hpp"
#include "ps2/pn_clima.hpp"
#include "ps2/system.hpp"

namespace pn_roupa {
namespace {

using V = std::array<float, 3>;
V operator+(const V &a, const V &b) { return {a[0] + b[0], a[1] + b[1], a[2] + b[2]}; }
V operator-(const V &a, const V &b) { return {a[0] - b[0], a[1] - b[1], a[2] - b[2]}; }
V operator*(const V &a, float s) { return {a[0] * s, a[1] * s, a[2] * s}; }
float dot(const V &a, const V &b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V cross(const V &a, const V &b) { return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]}; }
float length(const V &a) { return std::sqrt(dot(a, a)); }
V unit(const V &a) { const float l = length(a); return l > 1e-6f ? a * (1.0f / l) : V{0.0f, 0.0f, -1.0f}; }

const bool g_test = std::getenv("PN_ROUPA") != nullptr;  // testes sem o menu; PN_ROUPA=0 a 100 e a forca
std::atomic<bool> g_on{g_test};
std::atomic<int> g_strength{g_test ? std::atoi(std::getenv("PN_ROUPA")) : 70};

struct Kind {
    float spring;  // puxa de volta para a animacao
    float air;     // quanto o ar empurra
    float widest;  // cosseno do maior desvio
};
// widest: desvio total em relacao a pose do jogo, somando os pedacos de cima
constexpr Kind kTail{50.0f, 1.3f, 0.80f}, kRibbon{46.0f, 1.5f, 0.54f}, kCloth{75.0f, 1.1f, 0.90f}, kScarf{42.0f, 1.5f, 0.60f}, kCape{70.0f, 1.2f, 0.92f};
constexpr Kind kHair{95.0f, 1.1f, 0.955f}, kShort{120.0f, 0.9f, 0.988f};  // cabelo comprido, e pecas ou cabelos curtos

// nome do osso: "OBJ_2nrw00t0 tail1" no jogo e nas lutas, "EXT_1nrw00t0 tail1" nas cenas
const Kind *kind_of(std::uint32_t record) {
    if (record < 0x100000 || record > 0x01FFFF00) return nullptr;
    const char *n = reinterpret_cast<const char *>(ps2::g_ram + record);
    if (std::memcmp(n, "OBJ_", 4) != 0 && std::memcmp(n, "EXT_", 4) != 0) return nullptr;
    const char *s = static_cast<const char *>(std::memchr(n + 4, ' ', 14));
    if (!s) return nullptr;
    ++s;
    const bool ribbon = std::memcmp(n + 5, "nrw", 3) == 0;  // no Naruto esse osso e a ponta da faixa, nao cabelo
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    if (std::memcmp(s, "tail", 4) == 0 && (!s[4] || digit(s[4]))) return &kTail;
    if (std::memcmp(s, "cloth", 5) == 0 && digit(s[5])) return &kCloth;
    if (std::memcmp(s, "muffler", 7) == 0 && (!s[7] || digit(s[7]))) return &kScarf;
    if (std::memcmp(s, "\xCE\xDF\xC6\xB0\xC3\xB0\xD9 ", 8) == 0 && digit(s[8])) return ribbon ? &kRibbon : &kHair;  // rabo de cavalo, em japones
    if (std::memcmp(s, "\x83|\x83j\x81[\x83""e\x81[\x83\x8B ", 13) == 0 && digit(s[13])) return ribbon ? &kRibbon : &kHair;
    if (std::memcmp(s, "hair", 4) == 0 && digit(s[4])) return ribbon ? &kRibbon : &kHair;
    if (std::memcmp(s, "mant", 4) == 0 && digit(s[4])) return &kCape;
    return nullptr;
}

struct Matrix { float m[16]; };

struct Bone {
    Matrix original{}, written{};  // matriz local: a do jogo e a que foi escrita no lugar
    std::uint32_t record = 0, frame = 0;
    int depth = 0;
    V tip{}, speed{}, rest{}, origin{};
    V along{};    // para onde o osso aponta, no espaco dele
    float size = 0.0f;
    V center{}, axis{};  // eixo do corpo (cabeca ou tronco): o pano nao chega mais perto dele do que na pose do jogo
    Matrix pure{};       // onde o osso estaria sem a fisica
    bool still = false, childless = true;
};
std::unordered_map<std::uint32_t, Bone> g_bones;

Matrix load(std::uint32_t at) { Matrix r; std::memcpy(r.m, ps2::g_ram + at, 64); return r; }
V row(const Matrix &a, int i) { return {a.m[i * 4], a.m[i * 4 + 1], a.m[i * 4 + 2]}; }
V turn(const V &v, const Matrix &a) { return row(a, 0) * v[0] + row(a, 1) * v[1] + row(a, 2) * v[2]; }

void move(std::uint32_t node) {
    std::uint32_t record, parent;
    std::memcpy(&record, ps2::g_ram + node + 0x90, 4);
    const Kind *kind = kind_of(record);
    if (!kind) return;
    std::memcpy(&parent, ps2::g_ram + node + 0x80, 4);
    if (parent < 0x100000 || parent > 0x01FFFF00) return;
    Matrix local = load(node + 0x40);
    const Matrix above = load(parent);
    if (const auto known = g_bones.find(node); known != g_bones.end() && std::memcmp(&local, &known->second.written, sizeof local) == 0) local = known->second.original;
    const V offset = row(local, 3);
    const V x = turn(row(local, 0), above), y = turn(row(local, 1), above), z = turn(row(local, 2), above);
    const V origin = turn(offset, above) + row(above, 3);
    if (!std::isfinite(origin[0] + origin[1] + origin[2] + x[0] + y[0] + z[0]) || std::fabs(length(x) - 1.0f) > 0.2f) return;  // osso encolhido: parte escondida

    if (g_bones.size() > 2048) g_bones.clear();
    const auto up = g_bones.find(parent);
    const std::uint32_t now = ps2::frame_count();
    const bool linked = up != g_bones.end() && now - up->second.frame < 4;
    if (linked && up->second.childless) {  // o pai aprende com o filho o comprimento e a direcao dele
        up->second.childless = false;
        up->second.along = unit(offset);
        up->second.size = length(offset);
        up->second.record = 0;
    }
    const Bone chief = linked ? up->second : Bone{};
    // franja e mechas da frente: presas na cabeca com y positivo. Ficam como o jogo desenhou
    const bool still = linked ? chief.still : (kind == &kHair || kind == &kRibbon) && offset[1] > -2.0f;
    Bone &b = g_bones[node];
    b.still = still;
    if (still) {
        b.frame = now, b.record = record;
        return;
    }
    if (b.childless) {
        // ponta da corrente: continua na direcao do ultimo pedaco; osso sozinho: o lado que aponta para baixo
        b.along = linked ? unit(offset) : V{x[2] < 0.0f ? 1.0f : -1.0f, 0.0f, 0.0f};
        b.size = linked ? length(offset) : 20.0f;
    }
    const float size = std::clamp(b.size, 6.0f, 60.0f);
    const V rest = unit(x * b.along[0] + y * b.along[1] + z * b.along[2]);
    const V aim = origin + rest * size;

    const Matrix &base = linked ? chief.pure : above;
    Matrix pure{};
    for (int i = 0; i < 4; ++i) {
        const V v = turn(row(local, i), base) + (i == 3 ? row(base, 3) : V{});
        std::memcpy(pure.m + i * 4, v.data(), 12);
    }
    b.pure = pure;
    const V wished = unit(row(pure, 0) * b.along[0] + row(pure, 1) * b.along[1] + row(pure, 2) * b.along[2]), wished_tip = row(pure, 3) + wished * size;
    b.depth = linked ? chief.depth + 1 : 0;
    b.center = linked ? chief.center : row(above, 3);
    b.axis = linked ? chief.axis : unit(row(above, 0));
    if (size < 14.0f && kind != &kRibbon && kind != &kScarf) kind = &kShort;
    const auto radial = [&](const V &p) { const V v = p - b.center; return v - b.axis * dot(v, b.axis); };

    const std::uint32_t passed = now - b.frame;
    if (b.record != record || passed > 12 || length(origin - b.origin) > 220.0f) {
        b.tip = aim, b.speed = {}, b.rest = aim, b.frame = now, b.record = record;
    } else if (passed >= 2) {  // a cena 3D e montada um quadro sim, um nao
        const int steps = static_cast<int>(std::min(passed, 4u));
        const float force = static_cast<float>(g_strength.load(std::memory_order_relaxed)) / 70.0f, h = 1.0f / 60.0f;
        const V follow = (aim - b.rest) * (1.0f / (h * static_cast<float>(passed)));  // velocidade da pose
        const float t = static_cast<float>(now % 216000u) / 60.0f;
        V wind = pn_clima::breeze(t, origin);
        // a ponta de um pano no vento bate de lado e para cima, cada pedaco um pouco depois do anterior
        const float power = length(wind), phase = t * 7.5f - static_cast<float>(b.depth) * 1.1f + origin[0] * 0.01f + static_cast<float>(node >> 4 & 63u);
        if (power > 1.0f) {
            const V across = unit(cross(wind, V{0.0f, 0.0f, 1.0f}));
            const float beat = 0.22f + 0.18f * static_cast<float>(std::min(b.depth, 3));
            wind = wind + across * (power * beat * std::sin(phase)) + V{0.0f, 0.0f, power * (0.22f + beat * 0.6f * std::sin(phase * 0.73f + 1.0f))};
        }
        const float spring = kind->spring / std::max(0.5f, force), damp = 2.0f * std::sqrt(spring) * 0.42f;
        V tip = b.tip, speed = b.speed;
        const float air = kind->air * force;
        for (int i = 0; i < steps; ++i) {
            speed = speed + ((aim - tip) * spring + (follow - speed) * damp + (wind - speed) * air) * h;
            tip = tip + speed * h;
        }
        V d = unit(tip - origin);
        const V safe = radial(wished_tip);
        const float room = length(safe) - 0.4f;
        for (int pass = 0; pass < 2; ++pass) {
            const float open = dot(d, wished);
            if (open < kind->widest) {
                const V away = unit(d - wished * open);
                d = wished * kind->widest + away * std::sqrt(1.0f - kind->widest * kind->widest);
            }
            // nunca mais perto do eixo do corpo do que na pose original: o pano escorrega por fora
            const V now_at = radial(origin + d * size);
            const float near = length(now_at);
            if (near < room) {
                const V way = near > 1.0f && dot(now_at, safe) > 0.0f ? now_at * (1.0f / near) : unit(safe);
                d = unit(origin + d * size + way * (room - near) - origin);
            }
        }
        b.tip = origin + d * size;
        const V slip = b.tip - tip;
        speed = speed + slip * (0.5f / (h * static_cast<float>(steps)));  // o que o limite segurou tambem segura a velocidade
        speed = speed - d * dot(speed - follow, d);
        const float fast = length(speed);
        b.speed = fast > 2500.0f ? speed * (2500.0f / fast) : speed;
        b.rest = aim, b.frame = now;
    }
    b.origin = origin;
    static const bool log = std::getenv("PN_ROUPA_LOG") != nullptr;
    if (log && now % 20 < 2) std::fprintf(stderr, "[roupa] %u %x %.28s angulo %.0f tam %.1f lado %d fora %.2f %.2f %.2f\n", now, node, reinterpret_cast<const char *>(ps2::g_ram + record), std::acos(std::clamp(dot(rest, unit(b.tip - origin)), -1.0f, 1.0f)) * 57.3f, size, b.depth, b.axis[0], b.axis[1], b.axis[2]);

    // menor giro que leva a pose da animacao ate o pendulo
    const V d = unit(b.tip - origin), axis = cross(rest, d);
    const float c = dot(rest, d);
    const float k = 1.0f / (1.0f + std::max(c, -0.95f));
    const auto spin = [&](const V &v) { return v * c + cross(axis, v) + axis * (dot(axis, v) * k); };
    const V rows[3] = {spin(x), spin(y), spin(z)};
    b.original = b.written = local;
    float back[3];
    for (int i = 0; i < 3; ++i) back[i] = 1.0f / std::max(dot(row(above, i), row(above, i)), 1e-6f);
    for (int i = 0; i < 3; ++i) {
        std::memcpy(ps2::g_ram + node + i * 16, rows[i].data(), 12);
        for (int j = 0; j < 3; ++j) b.written.m[i * 4 + j] = dot(rows[i], row(above, j)) * back[j];
    }
    std::memcpy(ps2::g_ram + node + 48, origin.data(), 12);
    std::memcpy(ps2::g_ram + node + 0x40, &b.written, sizeof b.written);
}

// ---- Pecas sem osso proprio: pernas da calca, mangas, tronco e barra da jaqueta. Todos os personagens usam o mesmo esqueleto, entao
// cada pedaco entre duas juntas e um tubo de pano com mola, inercia e vento. Quem empurra os vertices e o pn_modelo.
struct Part { const char *name; float wide, spring, air, most; };
// wide: raio do tubo de pano; most: quanto a barra pode sair do lugar (o personagem tem uns 150 de altura)
constexpr Part kParts[] = {{" calf", 10.0f, 260.0f, 0.10f, 1.0f},  {" foot", 9.5f, 120.0f, 0.22f, 3.6f}, {" forearm", 7.5f, 240.0f, 0.10f, 1.0f},
                           {" hand", 6.5f, 140.0f, 0.20f, 2.4f},   {"spine", 17.0f, 170.0f, 0.15f, 1.8f}, {"spine1", 17.0f, 300.0f, 0.08f, 0.8f}};
struct Piece { V tip{}, speed{}, rest{}; std::uint32_t frame = 0; Tube tube; };
std::unordered_map<std::uint32_t, Piece> g_pieces;  // so a thread do jogo
std::mutex g_tubes_mutex;
std::vector<std::pair<std::uint32_t, Tube>> g_tubes;  // quadro em que foi feito
Camera g_camera;

void garment(std::uint32_t node) {
    std::uint32_t record, parent;
    std::memcpy(&record, ps2::g_ram + node + 0x90, 4);
    std::memcpy(&parent, ps2::g_ram + node + 0x80, 4);
    if (record < 0x100000 || record > 0x01FFFF00 || parent < 0x100000 || parent > 0x01FFFF00) return;
    const char *n = reinterpret_cast<const char *>(ps2::g_ram + record);
    if (std::memcmp(n, "OBJ_", 4) != 0 && std::memcmp(n, "EXT_", 4) != 0) return;
    const char *s = static_cast<const char *>(std::memchr(n + 4, ' ', 14));
    if (!s) return;
    ++s;
    if ((s[0] == 'l' || s[0] == 'r') && s[1] == ' ') ++s;
    const Part *part = nullptr;
    for (const Part &p : kParts)
        if (std::strncmp(s, p.name, 12) == 0) part = &p;
    if (!part) return;
    const Matrix here = load(node), above = load(parent);
    const V b = row(here, 3), a = row(above, 3);
    const float size = length(b - a);
    if (!std::isfinite(size) || size < 4.0f || size > 90.0f || std::fabs(length(row(here, 0)) - 1.0f) > 0.25f) return;
    if (g_pieces.size() > 1024) g_pieces.clear();
    Piece &p = g_pieces[node];
    const std::uint32_t now = ps2::frame_count(), passed = now - p.frame;
    if (passed > 12 || length(b - p.rest) > 160.0f) {
        p.tip = p.rest = b, p.speed = {}, p.frame = now;
    } else if (passed >= 2) {
        const int steps = static_cast<int>(std::min(passed, 4u));
        const float force = static_cast<float>(g_strength.load(std::memory_order_relaxed)) / 70.0f, h = 1.0f / 60.0f;
        const V follow = (b - p.rest) * (1.0f / (h * static_cast<float>(passed)));
        const float t = static_cast<float>(now % 216000u) / 60.0f;
        V wind = pn_clima::breeze(t, b);
        const float power = length(wind);
        if (power > 1.0f) {  // o pano tremula de lado, cada peca no seu tempo
            const V across = unit(cross(wind, V{0.0f, 0.0f, 1.0f}));
            const float phase = t * 8.3f + b[0] * 0.02f + static_cast<float>(node >> 4 & 63u);
            wind = wind + across * (power * 0.45f * std::sin(phase)) + V{0.0f, 0.0f, power * 0.25f * std::sin(phase * 0.71f + 1.0f)};
        }
        const float damp = 2.0f * std::sqrt(part->spring) * 0.38f;  // balanca e para, como pano; nao fica tremendo
        for (int i = 0; i < steps; ++i) {
            p.speed = p.speed + ((b - p.tip) * part->spring + (follow - p.speed) * damp + (wind - p.speed) * (part->air * force)) * h;
            p.tip = p.tip + p.speed * h;
        }
        V off = p.tip - b;
        const float most = part->most * std::min(1.4f, 0.4f + 0.6f * force), far = length(off);
        if (far > most) {  // para aos poucos, como pano esticando
            const float held = most * (1.0f + 0.25f * (1.0f - std::exp(-(far - most) / most)));
            off = off * (held / far);
            p.tip = b + off;
            p.speed = p.speed * 0.6f + follow * 0.4f;
        }
        p.rest = b, p.frame = now;
    }
    Tube &tube = p.tube;
    const V off = p.tip - b;
    for (std::size_t i = 0; i < 3; ++i) tube.a[i] = a[i], tube.b[i] = b[i], tube.push[i] = off[i];
    tube.wide = part->wide;
    Camera camera;
    std::memcpy(camera.eye, ps2::g_ram + 0x00B3EEE0, 12);
    float view[16];
    std::memcpy(view, ps2::g_ram + 0x00B3ED20, 64);
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 3; ++c) camera.axis[i][c] = view[c * 4 + i];
    const std::lock_guard<std::mutex> lock(g_tubes_mutex);
    g_camera = camera;
    if (!g_tubes.empty() && now - g_tubes.front().first > 2) std::erase_if(g_tubes, [&](const auto &t) { return now - t.first > 2; });
    for (auto &t : g_tubes)
        if (t.second.id == node) { t = {now, tube}; t.second.id = node; return; }
    if (g_tubes.size() < 96) g_tubes.push_back({now, tube}), g_tubes.back().second.id = node;
}

// ---- Juntas do corpo, so para ler: com elas o pn_modelo sabe o que e cabeca, mao, pe, cotovelo e joelho
std::vector<std::pair<std::uint32_t, Joint>> g_joints;
Camera g_joint_camera;

void joint(std::uint32_t node) {
    std::uint32_t record, parent;
    std::memcpy(&record, ps2::g_ram + node + 0x90, 4);
    std::memcpy(&parent, ps2::g_ram + node + 0x80, 4);
    if (record < 0x100000 || record > 0x01FFFF00) return;
    const char *n = reinterpret_cast<const char *>(ps2::g_ram + record);
    if (std::memcmp(n, "OBJ_", 4) != 0 && std::memcmp(n, "EXT_", 4) != 0) return;
    const char *s = static_cast<const char *>(std::memchr(n + 4, ' ', 14));
    if (!s) return;
    ++s;
    if ((s[0] == 'l' || s[0] == 'r') && s[1] == ' ') s += 2;
    struct Name { const char *name; Joint::Kind kind; };
    static constexpr Name kNames[] = {{"head", Joint::head}, {"hand", Joint::hand}, {"foot", Joint::foot}, {"forearm", Joint::elbow}, {"calf", Joint::knee}, {"pelvis", Joint::hip}};
    const Name *found = nullptr;
    for (const Name &k : kNames)
        if (const std::size_t l = std::strlen(k.name); std::strncmp(s, k.name, l) == 0 && (!s[l] || (s[l] >= '0' && s[l] <= '9'))) found = &k;  // "head05": copia do modelo nos golpes
    if (!found) return;
    const Matrix here = load(node);
    const float size = length(row(here, 0));
    if (!std::isfinite(size) || size < 0.3f || size > 3.0f) return;
    Joint j;
    j.kind = found->kind, j.id = node;
    V up = unit(row(here, 0));
    const V at = row(here, 3), front = unit(row(here, 1));
    if ((j.kind == Joint::elbow || j.kind == Joint::knee) && parent >= 0x100000 && parent < 0x01FFFF00) {
        const V above = unit(row(load(parent), 0));
        j.bend = std::max(0.0f, std::min(1.0f, 1.0f - dot(above, up)));
        const V sum = up + above;
        if (length(sum) > 0.2f) up = unit(sum);
    }
    for (std::size_t i = 0; i < 3; ++i) j.at[i] = at[i], j.up[i] = up[i], j.front[i] = front[i];
    Camera camera;
    std::memcpy(camera.eye, ps2::g_ram + 0x00B3EEE0, 12);
    float view[16];
    std::memcpy(view, ps2::g_ram + 0x00B3ED20, 64);
    for (int i = 0; i < 3; ++i)
        for (int c = 0; c < 3; ++c) camera.axis[i][c] = view[c * 4 + i];
    const std::uint32_t now = ps2::frame_count();
    const std::lock_guard<std::mutex> lock(g_tubes_mutex);
    g_joint_camera = camera;
    if (!g_joints.empty() && now - g_joints.front().first > 2) std::erase_if(g_joints, [&](const auto &t) { return now - t.first > 2; });
    for (auto &t : g_joints)
        if (t.second.id == node) { t = {now, j}; return; }
    if (g_joints.size() < 160) g_joints.push_back({now, j});
}

// ---- Arvores: a copa e feita de galhos ("eda"), cada um com o seu eixo no tronco ("ki"). O vento inclina cada galho
// e o balanco passa de um para o outro. Moitas e flores nao: o eixo delas fica longe, e girar levantava a moita do chao
void sway(std::uint32_t node) {
    std::uint32_t record;
    std::memcpy(&record, ps2::g_ram + node + 0x90, 4);
    if (record < 0x100000 || record > 0x01FFFF00) return;
    const char *n = reinterpret_cast<const char *>(ps2::g_ram + record);
    if (std::memcmp(n, "OBJ_", 4) != 0) return;
    const bool branch = std::memcmp(n + 4, "eda_", 4) == 0;
    if (!branch) return;
    struct Known { Matrix original{}, written{}; };
    static std::unordered_map<std::uint32_t, Known> all;
    if (all.size() > 1024) all.clear();
    Matrix m = load(node);
    Known &k = all[node];
    if (std::memcmp(&m, &k.written, sizeof m) == 0) m = k.original;
    const V at = row(m, 3);
    if (!std::isfinite(length(at)) || length(at) < 1.0f) return;  // sem eixo proprio
    const float t = static_cast<float>(ps2::frame_count() % 216000u) / 60.0f;
    const V wind = pn_clima::breeze(t - (at[0] * 0.86f + at[1] * 0.51f) / 900.0f, at);  // a rajada atravessa o cenario
    const float power = std::min(length(wind) / 260.0f, 2.2f), own = static_cast<float>((node >> 4) % 97u);
    if (power < 0.05f) return;
    const float lean = power * (0.020f + 0.026f * std::sin(t * 1.35f + own) + 0.010f * std::sin(t * 3.7f + own * 1.7f));
    const float twist = power * 0.014f * std::sin(t * 1.9f + own * 2.3f);
    const V dir = unit(wind), side = unit(cross(V{0.0f, 0.0f, 1.0f}, dir));
    const auto spin = [](const V &v, const V &axis, float angle) { return v * std::cos(angle) + cross(axis, v) * std::sin(angle) + axis * (dot(axis, v) * (1.0f - std::cos(angle))); };
    k.original = k.written = m;
    for (int i = 0; i < 3; ++i) {
        const V v = spin(spin(row(m, i), side, lean), V{0.0f, 0.0f, 1.0f}, twist);
        std::memcpy(k.written.m + i * 4, v.data(), 12);
    }
    std::memcpy(ps2::g_ram + node, &k.written, 64);
}

// Pe firme no chao: deixa pegada na areia (pn_clima decide se o mapa tem areia)
void walk(std::uint32_t node) {
    std::uint32_t record;
    std::memcpy(&record, ps2::g_ram + node + 0x90, 4);
    if (record < 0x100000 || record > 0x01FFFF00) return;
    const char *n = reinterpret_cast<const char *>(ps2::g_ram + record);
    if (std::memcmp(n, "OBJ_", 4) != 0 && std::memcmp(n, "EXT_", 4) != 0) return;
    const char *s = static_cast<const char *>(std::memchr(n + 4, ' ', 14));
    if (!s) return;
    // o osso "footsteps" anda no chao, debaixo do personagem: da a altura do piso. Um por modelo (nome antes do espaco)
    static std::unordered_map<std::string, std::pair<float, std::uint32_t>> floors;
    const std::string model(n + 4, s);
    const Matrix world = load(node);
    const V at = row(world, 3), down = row(world, 0);
    const std::uint32_t now = ps2::frame_count();
    if (std::memcmp(s + 1, "footsteps", 9) == 0) {
        if (floors.size() > 256) floors.clear();
        floors[model] = {at[2], now};
        return;
    }
    if ((s[1] != 'l' && s[1] != 'r') || std::memcmp(s + 2, " foot", 6) != 0) return;
    const auto floor = floors.find(model);
    if (floor == floors.end() || now - floor->second.second > 8) return;
    struct Foot { V at{}, before{}; std::uint32_t frame = 0; };
    static std::unordered_map<std::uint32_t, Foot> feet;
    if (feet.size() > 512) feet.clear();
    Foot &f = feet[node];
    const std::uint32_t passed = now - f.frame;
    if (passed < 2) return;
    const V last = f.at, older = f.before;
    f.before = f.at, f.at = at, f.frame = now;
    if (passed > 6) return;
    pn_clima::foot_at(node, at.data(), floor->second.first);
    // pisou: o pe estava descendo, parou de descer e esta perto do chao; ou esta parado no chao
    const float ground = floor->second.first;
    const bool landed = last[2] <= older[2] + 0.05f && at[2] >= last[2] - 0.6f && last[2] - ground < 21.0f && last[2] - ground > 2.0f;
    if (!landed) return;
    (void)down;
    V front = row(world, 1);  // o eixo y do pe aponta para a ponta
    front[2] = 0.0f;
    if (length(front) < 0.3f) return;
    front = unit(front);
    const V sole{last[0] + front[0] * 5.0f, last[1] + front[1] * 5.0f, ground};
    pn_clima::step_on(sole.data(), front.data(), s[1] == 'l');
}

}  // namespace

void set_options(bool on, int strength) {
    g_on.store(on || g_test);
    if (!g_test) g_strength.store(strength);
}

std::size_t tubes(Tube *to, std::size_t most, Camera &camera) {
    if (!g_on.load(std::memory_order_relaxed)) return 0;
    const std::lock_guard<std::mutex> lock(g_tubes_mutex);
    camera = g_camera;
    std::size_t n = 0;
    for (const auto &t : g_tubes)
        if (n < most && ps2::frame_count() - t.first < 6) to[n++] = t.second;
    return n;
}

std::size_t joints(Joint *to, std::size_t most, Camera &camera) {
    const std::lock_guard<std::mutex> lock(g_tubes_mutex);
    camera = g_joint_camera;
    std::size_t n = 0;
    for (const auto &t : g_joints)
        if (n < most && ps2::frame_count() - t.first < 6) to[n++] = t.second;
    return n;
}

}  // namespace pn_roupa

namespace ps2 {
void cloth_hook(Cpu &c) {
    const std::uint32_t node = c.r[18].w[0];
    if (node < 0x100000 || node >= 0x01FFFE00 || (node & 15u)) return;
    if (pn_modelo::material()) pn_roupa::joint(node);
    if (pn_clima::ultimate()) return;
    if (pn_clima::sandy()) pn_roupa::walk(node);
    if (pn_roupa::g_on.load(std::memory_order_relaxed)) pn_roupa::move(node), pn_roupa::garment(node);
    if (pn_clima::showing()) pn_roupa::sway(node);
}
}  // namespace ps2
