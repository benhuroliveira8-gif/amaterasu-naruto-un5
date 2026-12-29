#include "pn_hud.hpp"

#include "../gs/pn_texhash.hpp"
#include "ps2/system.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>

namespace ps2::gs::hud {
namespace {
std::atomic<bool> g_on{std::getenv("PN_HUD") != nullptr};

// O jogo desenha o cenario, junta o brilho (textura 0x3800 cobrindo a tela inteira) e so depois a interface.
bool g_scene = false;    // o brilho deste quadro ja foi desenhado
bool g_started = false;  // a interface ja comecou
std::uint32_t g_frame = 10;
std::uint32_t g_battle = 0, g_field = 0, g_talk = 0;  // ultimo quadro em que cada tela foi reconhecida

// Texturas que identificam cada tela (nome PCSX2, so a parte da imagem; nenhuma muda com o idioma)
const char *const kBattleFrame = "98d9b498b8518613";  // moldura das barras de vida
const char *const kFieldFrame = "f17b47fe29d82dc4";   // moldura dos retratos na aventura
const char *const kFightFrame = "f5b1f1f9ef377ef9";   // moldura da vida nos combates da aventura
const char *const kPartnerFrame = "84ad403834404028", *const kPartnerFace = "8bb6e6beda484059";  // ajudante, embaixo
const char *const kFieldCombo[] = {"313c52f21aff3845", "3d083c62517a5166", "5dadb6132ef4787d", "bb77588cde616822", "d05f664a19dc74db"};
const char *const kMapMarks = "570fb17c10a9ec58";     // seta e pontos do mapa pequeno
const char *const kNameBar = "f0529dd9a10b1ad";       // faixa do nome de quem fala
const char *const kTimer = "4e65077a8f1e01b";         // relogio da luta
// Pecas da interface da luta que o jogo desenha pela camera 3D: o ajuste de 16:9 da camera tambem as encolhe em direcao ao
// centro (a palavra "golpes" caia em cima do numero e o anel azul saia de cima da shuriken). Aqui isso e desfeito.
const char *const kRing[] = {"13b3269ea7210649", "1d6a639bbb68fd7"};
const char *const kCombo[] = {"a91795595204d36", "999f2ac0771dc111", "b055cba4cc021e2c", "b6b7068829f1d1b8", "b391e63ec934f3be"};  // en, fr, de, it, es
// Golpe especial: medidor do meio (J1/CPU, estrela e linha do tempo) e botoes dos cantos, na mesma imagem
const char *const kSpecialSides[] = {"7e8200d2ad5e3b74", "7337f328bafe42db", "1d80f74c4e5c05c0", "2703253fcf0e28a1", "380933b6eafcf2d9", "52fde41f157b64bb",
                                    "56238e69015dd154", "6afdee6fddd04daf", "6e2f15e06374904b", "88db58ac6ab2dc00", "a44147ac8c34b119", "b020b3f5f9fd2ee6",
                                    "b5fb1c9638ad3ab4", "b92888ce33359caf", "c26fbbbd3d077c00", "ed6ccc025e40b8dd", "f005d181c044110f"};  // rolo, baloes, "certo/erro" (5 idiomas)
const char *const kSpecial[] = {"868f7522fa5f1651", "f9e8c42fe76fe70", "59076fc5d43f5bd9", "be44a62acb1d254b", "1fb8184a8eff2ec5"};  // en, fr, de, it, es
template <std::size_t N> bool any_of(const std::string &name, const char *const (&list)[N]) {
    return std::any_of(list, list + N, [&](const char *n) { return name == n; });
}
bool recent(std::uint32_t when) { return g_frame - when <= 4; }

constexpr float kStay = -1.0f;
float side(float lo, float hi) { return hi <= 256.0f ? 0.0f : lo >= 256.0f ? 512.0f : 256.0f; }

// Ponto que fica parado ao estreitar; kStay = nao mexe (coisas que acompanham um personagem ou lugar)
// `text`: letra das falas e avisos (o jogo monta cada uma em 32x32, sempre no mesmo endereco)
float anchor_of(const std::string &name, bool uv, bool text, float lo, float hi, float top, float bottom) {
    if (text) return recent(g_talk) && hi <= 256.0f && top >= 300.0f && bottom <= 372.0f ? 0.0f : 256.0f;  // 0 = nome de quem fala
    if (recent(g_battle)) {
        if (name == kTimer) return 256.0f;
        if (any_of(name, kCombo)) return side(lo, hi);
        if (any_of(name, kSpecial) && (top >= 420.0f || (lo >= 145.0f && hi <= 367.0f))) return 256.0f;
        if (any_of(name, kSpecial) || any_of(name, kSpecialSides)) return side(lo, hi);
        if (bottom <= 115.0f || top >= 335.0f) return side(lo, hi);
        return kStay;
    }
    if (recent(g_field) && any_of(name, kFieldCombo)) return 512.0f;
    if (!uv) return kStay;
    if (recent(g_field)) {
        if (hi <= 205.0f && bottom <= 165.0f) return 0.0f;                      // retratos
        if (name == kFightFrame || name == kPartnerFrame || name == kPartnerFace) return 0.0f;  // combate na aventura: vida e ajudante
        if (name == kMapMarks || (lo >= 350.0f && hi - lo >= 90.0f && bottom <= 280.0f)) return 512.0f;  // mapa
        if (lo >= 190.0f && top >= 400.0f) return 512.0f;                       // "Botao START"
        return kStay;                                                           // placas, "Falar"...
    }
    if (recent(g_talk)) {
        if (name == kNameBar) return 0.0f;
        if (lo >= 440.0f) return 512.0f;                                        // botao de avancar
    }
    return 256.0f;
}

struct Seen { float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f; int n = 0; };
std::map<std::string, Seen> g_log;
}

void set_enabled(bool on) { g_on.store(on); }
bool enabled() { return g_on.load(std::memory_order_relaxed) && ps2::g_options.widescreen; }

namespace {
// Linhas de velocidade: dois paineis chapados (mesma distancia em todos os cantos) com a textura "line46" do jogo
bool speed_lines(const State &s, const Context &c, std::uint64_t prim, const Vertex *v, int count) {
    if (count != 3 || (prim & 0x20u) || !(prim & 0x40u)) return false;
    const float near_q = v[0].q * 0.001f;
    if (!(std::fabs(v[0].q - v[1].q) <= near_q && std::fabs(v[0].q - v[2].q) <= near_q)) return false;
    const auto [lo, hi] = std::minmax({v[0].x, v[1].x, v[2].x});
    if (hi - lo < 150u * 16u) return false;
    const std::string *name = pn_hd::cached_name(c.tex0, s.texa, c.clamp);
    return name && name->rfind("944355866120ce1b-", 0) == 0;
}
}

const Vertex *adjust(const State &s, const Vertex *v, int count, Vertex (&copy)[3]) {
    static const bool log = std::getenv("PN_HUD_LOG") != nullptr;
    const std::uint64_t prim = (s.prmodecont & 1u) ? s.prim : ((s.prim & 7u) | (s.prmode & ~7ull));
    const Context &c = s.ctx[(prim >> 9) & 1u];
    const std::uint32_t fbp = static_cast<std::uint32_t>(c.frame) & 0x1FFu;
    if (fbp != 0) {
        if (fbp == 0x70) {
            if (log && !g_log.empty()) {
                for (const auto &[k, b] : g_log) std::fprintf(stderr, "[hud] q%llu %s %.0f,%.0f-%.0f,%.0f n%d\n", static_cast<unsigned long long>(frame_count()), k.c_str(), b.x0, b.y0, b.x1, b.y1, b.n);
                g_log.clear();
            }
            if (g_scene) ++g_frame;
            g_scene = g_started = false;  // copia para a tela: comeca outro quadro
        }
        return v;
    }
    const bool textured = prim & 0x10u, uv = prim & 0x100u;
    if (textured && !uv && ((c.tex0 & 0x3FFFFFFFFull) == 0x220013C00ull || speed_lines(s, c, prim, v, count))) {
        // Copia da tela inteira desenhada como uma malha 3D (tela que congela e quebra) e linhas de velocidade dos golpes:
        // o ajuste de 16:9 da camera tambem as encolhe, e sobra uma borda dos lados. Voltam a cobrir a tela toda.
        const float center = static_cast<float>(static_cast<std::uint32_t>(c.xyoffset) & 0xFFFFu) + 256.0f * 16.0f;
        for (int i = 0; i < count; ++i) {
            copy[i] = v[i];
            copy[i].x = static_cast<std::uint32_t>(std::clamp(center + (static_cast<float>(v[i].x) - center) / 0.75f + 0.5f, 0.0f, 65535.0f));
        }
        return copy;
    }
    if (textured && (c.tex0 & 0x3FFFu) == 0x3800u && uv) {
        g_scene = true;
        g_started = false;  // a foto do jutsu vem entre dois brilhos: depois dela ainda e a luta, nao a interface
        return v;
    }
    if (!g_scene) return v;
    const std::uint32_t ofx = static_cast<std::uint32_t>(c.xyoffset) & 0xFFFFu;
    float x[3], lo = 1e9f, hi = -1e9f;
    for (int i = 0; i < count; ++i) {
        x[i] = (static_cast<float>(v[i].x) - static_cast<float>(ofx)) / 16.0f;
        lo = std::min(lo, x[i]);
        hi = std::max(hi, x[i]);
    }
    // borda da foto do jutsu: recortada numa faixa da tela. Fica no lugar, como a foto
    if (!g_started && recent(g_battle) && ((c.scissor >> 48) & 0x7FFu) - ((c.scissor >> 32) & 0x7FFu) < 400u) return v;
    if (uv && textured) g_started = true;
    if (!g_started || (lo <= 0.5f && hi >= 511.0f)) return v;  // cenario, ou fundo de tela inteira
    float top = 1e9f, bottom = -1e9f;
    const float ofy = static_cast<float>((c.xyoffset >> 32) & 0xFFFFu);
    for (int i = 0; i < count; ++i) {
        const float y = (static_cast<float>(v[i].y) - ofy) / 16.0f;
        top = std::min(top, y);
        bottom = std::max(bottom, y);
    }
    std::string name;
    if (textured)
        if (const std::string *n = pn_hd::cached_name(c.tex0, s.texa, c.clamp)) name = n->substr(0, n->find('-'));
    const bool text = textured && (c.tex0 & 0x3FFFu) == 0x3310u && ((c.tex0 >> 20) & 0x3FFFu) == 0x1554u;  // T4, 32x32
    if (name == kBattleFrame) g_battle = g_frame;
    else if (name == kFieldFrame || name == kFightFrame) g_field = g_frame;
    else if (name == kNameBar) g_talk = g_frame;
    if (log) {
        char tag[96];
        std::snprintf(tag, sizeof tag, "%s p%03llx t%016llx", name.empty() ? "-" : name.c_str(), static_cast<unsigned long long>(prim & 0x7FFu), static_cast<unsigned long long>(c.tex0));
        std::string key = tag;
        if (const char *one = std::getenv("PN_HUD_UM"); one && name == one) {
            char at[64];
            std::snprintf(at, sizeof at, " #%.0f,%.0f-%.0f,%.0f", lo, top, hi, bottom);
            key += at;
        }
        Seen &b = g_log[key];
        b.y0 = std::min(b.y0, top), b.y1 = std::max(b.y1, bottom);
        b.x0 = std::min(b.x0, lo), b.x1 = std::max(b.x1, hi);
        ++b.n;
    }
    if (textured && !uv && recent(g_battle) && (any_of(name, kCombo) || (top >= 335.0f && any_of(name, kRing)))) {
        for (int i = 0; i < count; ++i) x[i] = 256.0f + (x[i] - 256.0f) / 0.75f;
        lo = 256.0f + (lo - 256.0f) / 0.75f;
        hi = 256.0f + (hi - 256.0f) / 0.75f;
    }
    const float anchor = anchor_of(name, uv, text, lo, hi, top, bottom);
    if (anchor == kStay) return v;
    for (int i = 0; i < count; ++i) {
        copy[i] = v[i];
        if (name == kNameBar && x[i] >= 505.0f) continue;  // faixa atras da fala: vai ate a borda da tela
        copy[i].x = static_cast<std::uint32_t>(std::max(0.0f, (anchor + (x[i] - anchor) * 0.75f) * 16.0f + static_cast<float>(ofx) + 0.5f));
    }
    return copy;
}
}
