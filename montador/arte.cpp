#include "arte.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace arte {
namespace {

constexpr int kNoise = 256, kFire = 340;
constexpr float kReach = 2.6f;  // meia largura do quadro das chamas, em raios do sol

std::vector<float> g_noise;
SDL_Texture *g_back = nullptr, *g_fire = nullptr, *g_dot = nullptr;
struct Ember { float x, y, vx, vy, life, age, size; };
std::vector<Ember> g_embers;
std::uint32_t g_seed = 0x2F6E2B1u;

float rnd() {
    g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5;
    return static_cast<float>(g_seed & 0xFFFFFFu) / 16777216.0f;
}
float mix(float a, float b, float k) { return a + (b - a) * k; }
float step(float a, float b, float x) { const float k = std::clamp((x - a) / (b - a), 0.0f, 1.0f); return k * k * (3 - 2 * k); }

// ruido em varias escalas que emenda nas bordas, pronto numa tabela
void make_noise() {
    g_noise.assign(kNoise * kNoise, 0.0f);
    float weight = 0.5f, total = 0;
    for (int cells = 8; cells <= 128; cells *= 2, weight *= 0.55f) {
        std::vector<float> grid(static_cast<std::size_t>(cells * cells));
        for (float &v : grid) v = rnd();
        for (int y = 0; y < kNoise; ++y)
            for (int x = 0; x < kNoise; ++x) {
                const float fx = static_cast<float>(x) * cells / kNoise, fy = static_cast<float>(y) * cells / kNoise;
                const int x0 = static_cast<int>(fx), y0 = static_cast<int>(fy), x1 = (x0 + 1) % cells, y1 = (y0 + 1) % cells;
                const float ax = step(0, 1, fx - x0), ay = step(0, 1, fy - y0);
                g_noise[static_cast<std::size_t>(y * kNoise + x)] += weight * mix(mix(grid[static_cast<std::size_t>(y0 * cells + x0)], grid[static_cast<std::size_t>(y0 * cells + x1)], ax),
                                                                                   mix(grid[static_cast<std::size_t>(y1 * cells + x0)], grid[static_cast<std::size_t>(y1 * cells + x1)], ax), ay);
            }
        total += weight;
    }
    for (float &v : g_noise) v = std::clamp((v / total - 0.5f) * 1.7f + 0.5f, 0.0f, 1.0f);
}
float noise(float x, float y) {  // 1 volta = 1.0
    x = (x - std::floor(x)) * kNoise, y = (y - std::floor(y)) * kNoise;
    const int x0 = static_cast<int>(x) & 255, y0 = static_cast<int>(y) & 255, x1 = (x0 + 1) & 255, y1 = (y0 + 1) & 255;
    const float ax = x - std::floor(x), ay = y - std::floor(y);
    return mix(mix(g_noise[static_cast<std::size_t>(y0 * kNoise + x0)], g_noise[static_cast<std::size_t>(y0 * kNoise + x1)], ax),
               mix(g_noise[static_cast<std::size_t>(y1 * kNoise + x0)], g_noise[static_cast<std::size_t>(y1 * kNoise + x1)], ax), ay);
}

std::uint32_t pack(float r, float g, float b, float a) {
    const auto c = [](float v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return c(r) | c(g) << 8 | c(b) << 16 | c(a) << 24;
}

float ridge(int layer, float x) {  // altura da montanha, em pontos
    static constexpr float base[] = {470, 512, 560, 618}, tall[] = {120, 96, 84, 58}, wide[] = {0.00042f, 0.00060f, 0.00075f, 0.0011f};
    const float n = noise(x * wide[layer] + 0.17f * layer + 0.08f, 0.13f + 0.21f * layer);
    const float sharp = 1.0f - std::fabs(noise(x * wide[layer] * 2.3f + 0.31f * layer, 0.57f + 0.11f * layer) * 2 - 1);
    return base[layer] - tall[layer] * (n * 1.1f + sharp * 0.45f - 0.55f);
}

constexpr float kGateX = 676;
bool gate(float x, float y, float ground) {  // um portal pequeno na serra, contra a neblina
    const float u = std::fabs(x - kGateX), top = ground - 46;
    if (y > ground + 6 || y < top - 4) return false;
    if (u > 14.0f && u < 18.2f && y > top + 2) return true;                              // pilares
    if (u < 29 && y > top - 1.5f - u * u * 0.0032f && y < top + 4 - u * u * 0.0032f) return true;  // viga curva
    return u < 22 && y > top + 12 && y < top + 15;
}

void make_back(SDL_Renderer *r, int w, int h) {
    std::vector<std::uint32_t> px(static_cast<std::size_t>(w * h));
    const float k = kWidth / static_cast<float>(w);
    std::vector<float> tops(static_cast<std::size_t>(w * 4));
    for (int l = 0; l < 4; ++l) for (int x = 0; x < w; ++x) tops[static_cast<std::size_t>(l * w + x)] = ridge(l, static_cast<float>(x) * k);
    const float ground = ridge(0, kGateX) + 4;
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i) {
            const float x = static_cast<float>(i) * k, y = static_cast<float>(j) * k;
            const float dx = (x - kSunX) / kSunR, dy = (y - kSunY) / kSunR, d = std::sqrt(dx * dx + dy * dy);
            const float glow = std::exp(-std::max(d - 1.0f, 0.0f) * 0.85f), haze = std::exp(-d * 0.33f);
            float cr = mix(0.022f, 0.070f, y / kHeight), cg = mix(0.025f, 0.036f, y / kHeight), cb = mix(0.042f, 0.040f, y / kHeight);
            const float cloud = step(0.42f, 0.86f, noise(x * 0.00055f + 0.3f, y * 0.0026f + 0.1f) * 0.65f + noise(x * 0.0016f, y * 0.0064f + 0.4f) * 0.35f);
            const float lit = glow * glow * 0.46f + glow * 0.16f + haze * 0.13f;
            cr += lit * (0.78f + cloud * 0.80f), cg += lit * (0.250f + cloud * 0.36f), cb += lit * (0.075f + cloud * 0.12f);
            cr += cloud * 0.020f, cg += cloud * 0.017f, cb += cloud * 0.022f;
            for (int l = 0; l < 4; ++l) {
                const float top = tops[static_cast<std::size_t>(l * w + i)];
                float cover = std::clamp((y - top) / k + 0.5f, 0.0f, 1.0f);
                if (l == 0 && gate(x, y, ground)) cover = 1;
                if (cover <= 0) continue;
                static constexpr float body[4][3] = {{0.155f, 0.060f, 0.045f}, {0.090f, 0.036f, 0.034f}, {0.045f, 0.021f, 0.024f}, {0.014f, 0.012f, 0.017f}};
                const float side = std::exp(-std::fabs(x - kSunX) * 0.0034f), mist = step(10, 105, y - top) * (3 - l) * 0.062f * (0.5f + 0.9f * noise(x * 0.0011f + 0.2f * l, y * 0.004f));
                const float edge = std::exp(-std::max(y - top, 0.0f) * 0.30f) * side * (l == 3 ? 0.05f : 0.13f);  // luz do sol na crista
                cr = mix(cr, body[l][0] * (0.35f + 0.8f * side) + mist * side + edge, cover);
                cg = mix(cg, body[l][1] * (0.40f + 0.7f * side) + mist * 0.36f * side + edge * 0.40f, cover);
                cb = mix(cb, body[l][2] * (0.55f + 0.5f * side) + mist * 0.22f * side + edge * 0.18f, cover);
            }
            const float shade = mix(0.42f, 1.0f, step(120, 640, x)) * mix(1.0f, 0.55f, step(560, 660, y));  // escurece onde ficam os textos
            const float grain = (rnd() - 0.5f) / 150.0f;  // sem faixas nos degrades
            px[static_cast<std::size_t>(j * w + i)] = pack(cr * shade + grain, cg * shade + grain, cb * shade + grain, 1);
        }
    g_back = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, w, h);
    SDL_UpdateTexture(g_back, nullptr, px.data(), w * 4);
}

void make_dot(SDL_Renderer *r) {
    std::uint32_t px[32 * 32];
    for (int y = 0; y < 32; ++y)
        for (int x = 0; x < 32; ++x) {
            const float d = std::hypot(static_cast<float>(x) - 15.5f, static_cast<float>(y) - 15.5f) / 15.5f;
            px[y * 32 + x] = pack(1, 1, 1, std::pow(std::max(1 - d, 0.0f), 2.2f));
        }
    g_dot = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, 32, 32);
    SDL_UpdateTexture(g_dot, nullptr, px, 32 * 4);
    SDL_SetTextureBlendMode(g_dot, SDL_BLENDMODE_ADD);
    SDL_SetTextureScaleMode(g_dot, SDL_ScaleModeLinear);
}

// Fogo negro: o corpo da chama e escuro e so a beirada queima.
void burn(float t, float heat, float part) {
    static std::vector<std::uint32_t> px(kFire * kFire);
    for (int j = 0; j < kFire; ++j)
        for (int i = 0; i < kFire; ++i) {
            const float x = ((static_cast<float>(i) + 0.5f) / kFire * 2 - 1) * kReach, y = ((static_cast<float>(j) + 0.5f) / kFire * 2 - 1) * kReach;
            const float d = std::sqrt(x * x + y * y);
            std::uint32_t &out = px[static_cast<std::size_t>(j * kFire + i)];
            out = 0;
            if (d < 0.93f || d > kReach) continue;
            float hot = heat;
            if (part < 1) {  // o anel acende no sentido do relogio, a partir do alto
                float turn = std::atan2(x, -y) / 6.2831853f;
                if (turn < 0) turn += 1;
                hot *= mix(0.10f, 1.0f, step(0.022f, -0.022f, turn - part));
            }
            const float up = std::max(-y / d, 0.0f);
            const float sway = (noise(y * 0.10f + t * 0.05f, 0.3f) - 0.5f) * 0.10f * std::max(d - 1, 0.0f);
            const float n = noise(x * 0.31f + sway, y * 0.13f + t * 0.13f) * 0.60f + noise(x * 0.74f + 0.4f, y * 0.34f + t * 0.29f) * 0.40f;
            const float tall = (0.24f + 0.86f * std::pow(up, 0.8f)) * (0.06f + 2.5f * n * n * n) * (0.25f + 0.75f * hot);
            const float v = 1 - (d - 1) / std::max(tall, 0.02f);
            if (v <= 0) continue;
            const float edge = step(0.0f, 0.22f, v) * step(0.80f, 0.24f, v), rim = std::exp(-std::fabs(d - 1.0f) * 26.0f);
            const float fire = edge * (0.55f + 0.65f * n) + rim * 1.15f, body = step(0.10f, 0.55f, v) * 0.94f;
            out = pack((0.045f + fire * 1.05f) * (0.35f + 0.65f * hot), (0.014f + fire * (0.32f + 0.42f * edge * n + 0.34f * rim)) * (0.25f + 0.75f * hot), (0.016f + fire * (0.055f + 0.16f * rim)) * hot,
                       std::max(body, std::min(fire, 1.0f)) * (0.25f + 0.75f * hot) * step(kReach, kReach * 0.82f, d));
        }
    SDL_UpdateTexture(g_fire, nullptr, px.data(), kFire * 4);
}

}  // namespace

void start(SDL_Renderer *r, int w, int h) {
    make_noise();
    make_back(r, w, h);
    make_dot(r);
    g_fire = SDL_CreateTexture(r, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STREAMING, kFire, kFire);
    SDL_SetTextureBlendMode(g_fire, SDL_BLENDMODE_BLEND);
    SDL_SetTextureScaleMode(g_fire, SDL_ScaleModeLinear);
}

void draw(SDL_Renderer *r, int w, int h, float t, float dt, float heat, float part, bool still) {
    const float s = static_cast<float>(w) / kWidth;
    const auto dot = [&](float x, float y, float radius, Uint8 cr, Uint8 cg, Uint8 cb, float a) {
        SDL_SetTextureColorMod(g_dot, cr, cg, cb);
        SDL_SetTextureAlphaMod(g_dot, static_cast<Uint8>(std::clamp(a, 0.0f, 1.0f) * 255));
        const SDL_FRect to{(x - radius) * s, (y - radius) * s, radius * 2 * s, radius * 2 * s};
        SDL_RenderCopyF(r, g_dot, nullptr, &to);
    };
    SDL_RenderCopy(r, g_back, nullptr, nullptr);
    const float pulse = still ? 1.0f : 0.92f + 0.08f * std::sin(t * 1.3f) * std::sin(t * 0.47f + 1);
    dot(kSunX, kSunY - 20, kSunR * 3.4f, 255, 92, 28, (0.10f + 0.30f * heat * (0.35f + 0.65f * part)) * pulse);
    burn(still ? 3.0f : t, heat, part);
    const float half = kSunR * kReach * s;
    const SDL_FRect to{kSunX * s - half, kSunY * s - half, half * 2, half * 2};
    SDL_RenderCopyF(r, g_fire, nullptr, &to);
    if (still) return;

    const std::size_t want = static_cast<std::size_t>(26 + 60 * heat);
    if (g_embers.size() < want && rnd() < 0.5f) {
        const float a = rnd() * 6.2831853f;
        const bool sun = rnd() < 0.55f;
        g_embers.push_back({sun ? kSunX + std::sin(a) * kSunR * 1.05f : 420 + rnd() * 720, sun ? kSunY - std::cos(a) * kSunR * 1.05f : 520 + rnd() * 140, (rnd() - 0.5f) * 14, -12 - rnd() * 30, 3 + rnd() * 5, 0, 1.2f + rnd() * rnd() * 3.2f});
    }
    dt = std::min(dt, 0.1f);
    for (std::size_t i = 0; i < g_embers.size();) {
        Ember &e = g_embers[i];
        e.age += dt;
        if (e.age > e.life) { e = g_embers.back(); g_embers.pop_back(); continue; }
        e.vx += (noise(e.x * 0.002f, e.y * 0.002f + t * 0.03f) - 0.5f) * 60 * dt;
        e.x += e.vx * dt, e.y += e.vy * dt;
        const float k = e.age / e.life, a = step(0, 0.15f, k) * step(1, 0.5f, k) * (0.65f + 0.35f * std::sin(t * 7 + e.life * 9));
        dot(e.x, e.y, e.size * 2.6f, 255, 120, 40, a * 0.55f);
        dot(e.x, e.y, e.size, 255, 214, 150, a);
        ++i;
    }
}

}  // namespace arte
