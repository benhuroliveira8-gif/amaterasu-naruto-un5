#include "pn_botoes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <unordered_map>

namespace pn_hd::botoes {
namespace {
struct Entry {
    std::uint64_t hash;
    std::vector<Icon> icons;
};
const std::unordered_map<std::uint64_t, std::vector<Icon>> &table() {
    static const auto &t = *[] {
        auto *m = new std::unordered_map<std::uint64_t, std::vector<Icon>>;
        const Entry list[] = {
#include "pn_botoes_tabela.inc"
        };
        for (const Entry &e : list) (*m)[e.hash] = e.icons;
        return m;
    }();
    return t;
}

struct P { float x, y; };
using Line = std::vector<P>;
// letras em linhas, numa caixa de 1 x 1 (y para baixo)
const std::vector<Line> &letter(char c) {
    static const auto &m = *new std::unordered_map<char, std::vector<Line>>{
        {'A', {{{0, 1}, {.5f, 0}, {1, 1}}, {{.18f, .68f}, {.82f, .68f}}}},
        {'B', {{{.05f, .48f}, {.05f, 0}, {.6f, 0}, {.84f, .09f}, {.88f, .24f}, {.84f, .39f}, {.6f, .48f}, {.05f, .48f}, {.05f, 1}, {.65f, 1}, {.92f, .89f}, {.97f, .74f}, {.92f, .58f}, {.6f, .48f}}}},
        {'X', {{{.03f, 0}, {.97f, 1}}, {{.97f, 0}, {.03f, 1}}}},
        {'Y', {{{0, 0}, {.5f, .52f}, {1, 0}}, {{.5f, .52f}, {.5f, 1}}}},
        {'L', {{{.08f, 0}, {.08f, 1}, {.92f, 1}}}},
        {'R', {{{.05f, 1}, {.05f, 0}, {.65f, 0}, {.9f, .1f}, {.94f, .27f}, {.9f, .44f}, {.65f, .54f}, {.05f, .54f}}, {{.5f, .54f}, {.97f, 1}}}},
        {'T', {{{0, 0}, {1, 0}}, {{.5f, 0}, {.5f, 1}}}},
        {'S', {{{.94f, .16f}, {.8f, .04f}, {.55f, 0}, {.25f, .03f}, {.08f, .15f}, {.08f, .33f}, {.25f, .44f}, {.75f, .55f}, {.94f, .67f}, {.94f, .85f}, {.77f, .97f}, {.47f, 1}, {.2f, .96f}, {.04f, .84f}}}},
    };
    return m.at(c);
}

float distance(P p, const std::vector<Line> &lines, float w, float h) {
    float best = 1e9f;
    for (const Line &l : lines)
        for (std::size_t i = 0; i + 1 < l.size(); ++i) {
            const float ax = l[i].x * w, ay = l[i].y * h, bx = l[i + 1].x * w - ax, by = l[i + 1].y * h - ay;
            const float t = std::clamp(((p.x - ax) * bx + (p.y - ay) * by) / std::max(bx * bx + by * by, 1e-6f), 0.0f, 1.0f);
            best = std::min(best, std::hypot(p.x - ax - bx * t, p.y - ay - by * t));
        }
    return best;
}

float ch(std::uint32_t c, int i) { return static_cast<float>((c >> (8 * i)) & 0xFFu); }
std::uint32_t mix(std::uint32_t a, const float (&b)[4], float t) {
    std::uint32_t out = 0;
    for (int i = 0; i < 4; ++i) out |= static_cast<std::uint32_t>(std::clamp(ch(a, i) + (b[i] - ch(a, i)) * t + 0.5f, 0.0f, 255.0f)) << (8 * i);
    return out;
}
}  // namespace

const std::vector<Icon> *find(const std::string &name) {
    const auto &t = table();
    const auto it = t.find(std::strtoull(name.c_str(), nullptr, 16));
    return it == t.end() ? nullptr : &it->second;
}

void paint(std::vector<std::uint32_t> &rgba, std::uint32_t w, std::uint32_t h, std::uint32_t tw, std::uint32_t th, const std::vector<Icon> &icons, const std::string &map) {
    static const char *const names[10] = {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "LS", "RS"};
    static const float colors[4][3] = {{118, 205, 70}, {232, 74, 62}, {72, 146, 236}, {248, 196, 48}};
    const float kx = static_cast<float>(w) / static_cast<float>(tw), ky = static_cast<float>(h) / static_cast<float>(th);
    for (const Icon &ic : icons) {
        if (ic.kind >= map.size()) continue;
        const int glyph = map[ic.kind] - '0';
        if (glyph < 0 || glyph > 9) continue;
        const bool face = ic.kind < 4;
        const float m = 1.0f;  // margem em volta do simbolo, em texels
        const int x0 = std::max(0, static_cast<int>((ic.x - m) * kx)), x1 = std::min(static_cast<int>(w), static_cast<int>((ic.x + ic.w + m) * kx));
        const int y0 = std::max(0, static_cast<int>((ic.y - m) * ky)), y1 = std::min(static_cast<int>(h), static_cast<int>((ic.y + ic.h + m) * ky));
        const auto at = [&](int x, int y) -> std::uint32_t & { return rgba[static_cast<std::size_t>(static_cast<int>(h) - 1 - y) * w + static_cast<std::size_t>(x)]; };  // o jogo guarda as texturas de cabeca para baixo
        const auto chroma = [](std::uint32_t c) { return std::max({ch(c, 0), ch(c, 1), ch(c, 2)}) - std::min({ch(c, 0), ch(c, 1), ch(c, 2)}); };
        // cor do corpo do botao: media dos pontos cinza-escuros em volta do simbolo
        float sum[4] = {0, 0, 0, 0}, n = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) {
                const std::uint32_t c = at(x, y);
                const float v = std::max({ch(c, 0), ch(c, 1), ch(c, 2)});
                if (chroma(c) > 16 || v < 40 || v > 110 || ch(c, 3) < 40) continue;
                for (int i = 0; i < 4; ++i) sum[i] += ch(c, i);
                ++n;
            }
        float body[4] = {61, 61, 61, 128};
        if (n > 0)
            for (int i = 0; i < 4; ++i) body[i] = sum[i] / n;
        if (ic.kind == 8) body[0] = body[1] = body[2] = 22;
        // apaga o simbolo antigo
        for (int y = y0; y < y1; ++y) {
            const std::uint32_t edge = at(std::max(0, x0 - 1), y);
            for (int x = x0; x < x1; ++x) {
                std::uint32_t &c = at(x, y);
                if (face) {
                    c = mix(c, body, std::clamp((chroma(c) - 10.0f) / 14.0f, 0.0f, 1.0f) * (ch(c, 3) > 8 ? 1.0f : 0.0f));
                } else if (ic.kind == 8) {
                    const float ex = ((static_cast<float>(x) + 0.5f) / kx - ic.x - ic.w * 0.5f) / (ic.w * 0.5f + 0.6f), ey = ((static_cast<float>(y) + 0.5f) / ky - ic.y - ic.h * 0.5f) / (ic.w * 0.5f + 0.6f);
                    c = mix(c, body, std::clamp((1.0f - std::hypot(ex, ey)) * ic.w * 0.5f * kx + 0.5f, 0.0f, 1.0f));
                } else {
                    c = edge;  // L1/R1...: a linha continua com a cor da propria borda
                }
            }
        }
        // desenha as letras novas
        const char *text = names[glyph];
        const int count = text[1] ? 2 : 1;
        const float size = face ? (count == 1 ? 0.88f : 0.62f) * 0.5f * static_cast<float>(ic.w + ic.h) : (ic.kind == 8 ? 8.0f : 7.0f);
        const float lw = size * (count == 1 ? 0.8f : 0.72f), gap = size * 0.34f, total = lw * static_cast<float>(count) + gap * static_cast<float>(count - 1);
        const float radius = size * (count == 1 ? 0.105f : 0.11f);
        const float cx = ic.x + ic.w * 0.5f, cy = ic.y + ic.h * 0.5f;
        float ink[4] = {244, 244, 244, body[3]}, dark[4] = {14, 14, 14, body[3]};
        if (count == 1)
            for (int i = 0; i < 3; ++i) ink[i] = colors[glyph][i];
        for (int y = std::max(0, y0 - 1); y < std::min(static_cast<int>(h), y1 + 1); ++y)
            for (int x = std::max(0, x0 - 1); x < std::min(static_cast<int>(w), x1 + 1); ++x) {
                const float dx = (static_cast<float>(x) + 0.5f) / kx - cx, dy = (static_cast<float>(y) + 0.5f) / ky - cy;
                const float u = (ic.rot ? dy : dx) + total * 0.5f, v = (ic.rot ? -dx : dy) + size * 0.5f;
                float d = 1e9f;
                for (int i = 0; i < count; ++i) d = std::min(d, distance({u - static_cast<float>(i) * (lw + gap), v}, letter(text[i]), lw, size));
                const float halo = std::clamp(0.5f + (radius + 0.75f - d) * kx, 0.0f, 1.0f), cover = std::clamp(0.5f + (radius - d) * kx, 0.0f, 1.0f);
                std::uint32_t &c = at(x, y);
                if (halo > 0) c = mix(c, dark, halo * 0.7f);
                if (cover > 0) c = mix(c, ink, cover);
            }
    }
}
}  // namespace pn_hd::botoes
