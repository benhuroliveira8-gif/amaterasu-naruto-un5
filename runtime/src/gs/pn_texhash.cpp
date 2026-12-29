// [Projeto N] Nomes de textura compativeis com os pacotes HD do PCSX2. Ver pn_texhash.hpp.
#include "ps2/pn_tempo.hpp"
#include "pn_botoes.hpp"
#include "pn_texhash.hpp"

#include "gs.hpp"

#define XXH_INLINE_ALL
#include "../../../third_party/xxhash/xxhash.h"  // xxHash, BSD-2, Yann Collet

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WCHAR
#include "../../../third_party/stb/stb_image.h"  // stb_image, dominio publico / MIT, Sean Barrett
char *pn_inflate(const char *data, int size, int *out) { return stbi_zlib_decode_noheader_malloc(data, size, out); }  // usado pelo pn_arco (free)

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(__linux__)
#include <sys/resource.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace pn_hd {
namespace {

constexpr std::uint32_t PSMCT32 = 0x00, PSMCT24 = 0x01, PSMCT16 = 0x02, PSMCT16S = 0x0A;
constexpr std::uint32_t PSMT8 = 0x13, PSMT4 = 0x14, PSMT8H = 0x1B, PSMT4HL = 0x24, PSMT4HH = 0x2C;

bool g_init = false, g_on = false;
std::unordered_map<std::string, std::string> g_pack;  // nome (sem .png, minusculo) -> caminho do arquivo
std::unordered_map<std::string, std::vector<std::string>> g_by_tex;  // hash da textura -> nomes completos
// Imagens com palavras em portugues: nome da textura -> (arquivo, chave usada na GPU). Tem prioridade sobre o pacote HD.
// Duas chaves por imagem: com o pacote HD por baixo ("#pt") ou com a textura do proprio jogo ("#pt0").
struct Words {
    std::string path, key_hd, key_game;
    bool only_words = false;  // traducao/palavras: so as palavras; alfa 255 = fica o que estava embaixo
};
std::unordered_map<std::string, Words> g_words;
std::atomic<bool> g_words_live{true};
std::FILE *g_missing_file = nullptr;
std::uint64_t g_found_psm[64] = {}, g_missing_psm[64] = {}, g_tex_only[64] = {};
std::uint64_t g_ver = 1;                  // contador global de mudancas
std::uint64_t g_page_ver[512] = {};      // versao de cada pagina de 8 KB da memoria do GS
std::uint64_t g_clut_ver = 1;            // versao da paleta carregada
std::uint64_t g_downloads = 0, g_download_bytes = 0, g_rehash = 0;
std::uint64_t g_hash_ns = 0, g_mirror_ns = 0, g_skipped = 0;  // [diagnostico] tempo gasto no hash e no espelho

struct Cached {
    std::uint64_t ver = 0, clut_ver = 0;
    bool valid = false;
    std::uint32_t changes = 0;  // nomes novos seguidos sem achar no pacote (video, textura que muda todo quadro)
    std::string name;
    bool found = false;
    bool stale = false;  // a imagem mudou e o nome nao foi refeito
};
bool g_stale = false;
std::unordered_map<std::uint64_t, Cached> g_cache;  // chave: hash de TEX0 (bits que importam), TEXA e regiao
std::unordered_set<std::string> g_seen_names;
std::uint64_t g_found = 0, g_missing = 0, g_ct32_logged = 0;

// Nome do arquivo do pacote no formato que o jogo calcula: textura[-paleta][-r<L>x<A>]-bits, em minusculas.
// O que vier depois dos bits e ignorado (".png.png", "_upscaled", " (1)"...); niveis menores ("-mip1") nao servem.
// Vazio = nao e um nome de textura. "exact" = o nome ja era igual.
std::string pack_name(const std::string &stem, bool &exact) {
    const auto hex = [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); };
    const auto digit = [](char c) { return c >= '0' && c <= '9'; };
    std::string out;
    std::size_t i = 0;
    exact = false;
    for (int part = 0; part < 4; ++part) {
        if (part && i < stem.size() && stem[i] == 'r') {  // regiao
            std::size_t e = i + 1;
            while (e < stem.size() && digit(stem[e])) ++e;
            if (e == i + 1 || e >= stem.size() || stem[e] != 'x') return {};
            const std::size_t h = ++e;
            while (e < stem.size() && digit(stem[e])) ++e;
            if (e == h || e >= stem.size() || stem[e] != '-') return {};
            out += stem.substr(i, e - i) + '-';
            i = e + 1;
            continue;
        }
        std::size_t e = i;
        while (e < stem.size() && hex(stem[e])) ++e;
        const std::size_t n = e - i;
        if (!n || n > 16) return {};
        // os bits: 8 digitos, depois da textura, e sem outro pedaco de nome em seguida
        const bool more = e + 1 < stem.size() && stem[e] == '-' && (hex(stem[e + 1]) || stem[e + 1] == 'r');
        if (part && n == 8 && !more) {
            if (stem.compare(e, 4, "-mip") == 0) return {};
            out += stem.substr(i, n);
            exact = out == stem;
            return out;
        }
        if (e >= stem.size() || stem[e] != '-') return {};
        std::size_t z = i;
        while (z + 1 < e && stem[z] == '0') ++z;  // o jogo escreve sem zeros a esquerda
        out += stem.substr(z, e - z) + '-';
        i = e + 1;
    }
    return {};
}

void init() {
    if (g_init) return;
    g_init = true;
    g_on = true;  // [Projeto N] os nomes tambem servem para reconhecer a interface (pn_hud)
    std::error_code ec;
    const char *words = std::getenv("AMATERASU_IMAGENS");
    for (auto it = std::filesystem::directory_iterator(words && *words ? words : "traducao/imagens", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::string stem = it->path().stem().string();
        if (it->path().extension() == ".png" && stem.find('-') != std::string::npos) g_words[stem] = {it->path().string(), stem + "#pt", stem + "#pt", false};
    }
    ec.clear();
    const char *overlay = std::getenv("AMATERASU_PALAVRAS");
    for (auto it = std::filesystem::directory_iterator(overlay && *overlay ? overlay : "traducao/palavras", ec); !ec && it != std::filesystem::directory_iterator(); it.increment(ec)) {
        std::string stem = it->path().stem().string();
        if (it->path().extension() == ".png" && stem.find('-') != std::string::npos) g_words[stem] = {it->path().string(), stem + "#pt", stem + "#pt0", true};
    }
    ec.clear();
    if (!g_words.empty()) {
        g_on = true;
        std::fprintf(stderr, "[pn-hd] imagens em portugues: %zu\n", g_words.size());
    }
    const char *dir = std::getenv("PN_TEX_HD");
    if (!dir || !*dir) return;
    g_on = true;
    std::size_t ignored = 0, adjusted = 0;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = it->path().extension().string();
        for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".png" && ext != ".dds") continue;
        std::string stem = it->path().stem().string();
        for (char &c : stem) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        bool exact = false;
        const std::string name = pack_name(stem, exact);
        if (name.empty()) {
            if (++ignored <= 3) std::fprintf(stderr, "[pn-hd] nome fora do formato: %s\n", it->path().filename().string().c_str());
            continue;
        }
        if (!exact && ++adjusted <= 3) std::fprintf(stderr, "[pn-hd] nome ajustado: %s -> %s\n", it->path().filename().string().c_str(), name.c_str());
        if (exact) g_pack[name] = it->path().string();  // o nome certo vence o ajustado
        else if (!g_pack.emplace(name, it->path().string()).second) continue;
        g_by_tex[name.substr(0, name.find('-'))].push_back(name);
    }
    if (ignored || adjusted) std::fprintf(stderr, "[pn-hd] nomes ajustados: %zu, fora do formato: %zu\n", adjusted, ignored);
    std::size_t with_region = 0;
    for (const auto &kv : g_pack)
        if (kv.first.find("-r") != std::string::npos) ++with_region;
    std::fprintf(stderr, "[pn-hd] pacote em %s: %zu texturas (%zu com regiao -r)\n", dir, g_pack.size(), with_region);
    std::size_t by_psm[64] = {};
    for (const auto &kv : g_pack) {
        const std::size_t dash = kv.first.rfind('-');
        if (dash == std::string::npos) continue;
        const unsigned long bits = std::strtoul(kv.first.c_str() + dash + 1, nullptr, 16);
        ++by_psm[bits & 63u];
    }
    std::fprintf(stderr, "[pn-hd] pacote por formato: CT32 %zu, CT24 %zu, CT16 %zu, CT16S %zu, T8 %zu, T4 %zu, T8H %zu, T4HL %zu, T4HH %zu\n",
                 by_psm[0], by_psm[1], by_psm[2], by_psm[10], by_psm[0x13], by_psm[0x14], by_psm[0x1B], by_psm[0x24], by_psm[0x2C]);
    g_missing_file = std::fopen("pn_hd_faltando.txt", "w");
}

bool has_palette(std::uint32_t psm) { return psm == PSMT8 || psm == PSMT4 || psm == PSMT8H || psm == PSMT4HL || psm == PSMT4HH; }
std::uint32_t palette_size(std::uint32_t psm) { return (psm == PSMT8 || psm == PSMT8H) ? 256u : 16u; }

// tamanho do bloco de 256 bytes em texels
void block_size(std::uint32_t psm, std::uint32_t &bx, std::uint32_t &by) {
    switch (psm) {
    case PSMCT16: case PSMCT16S: case 0x32: case 0x3A: bx = 16; by = 8; break;
    case PSMT8: bx = 16; by = 16; break;
    case PSMT4: bx = 32; by = 16; break;
    default: bx = 8; by = 8; break;
    }
}

// formato que ocupa os 32 bits (ou todos os bits do texel) -> hash dos blocos brutos
bool full_mask(std::uint32_t psm) { return psm == PSMCT32 || psm == 0x30 || psm == PSMT8 || psm == PSMT4; }

// "fmt" > 0 e sem paleta -> TEXA entra no nome
bool uses_texa(std::uint32_t psm) { return psm == PSMCT24 || psm == PSMCT16 || psm == PSMCT16S || psm == 0x31 || psm == 0x32 || psm == 0x3A; }

std::uint32_t expand16(std::uint32_t c, std::uint64_t texa) {
    const std::uint32_t ta0 = static_cast<std::uint32_t>(texa) & 0xFFu, aem = static_cast<std::uint32_t>(texa >> 15) & 1u, ta1 = static_cast<std::uint32_t>(texa >> 32) & 0xFFu;
    const std::uint32_t r = (c << 3) & 0xF8u, g = (c >> 2) & 0xF8u, b = (c >> 7) & 0xF8u;
    const std::uint32_t a = (c & 0x8000u) ? ta1 : ((aem && (c & 0x7FFFu) == 0) ? 0u : ta0);
    return r | (g << 8) | (b << 16) | (a << 24);
}

std::uint32_t expand24(std::uint32_t c, std::uint64_t texa) {
    const std::uint32_t ta0 = static_cast<std::uint32_t>(texa) & 0xFFu, aem = static_cast<std::uint32_t>(texa >> 15) & 1u;
    const std::uint32_t rgb = c & 0xFFFFFFu;
    return rgb | (((aem && rgb == 0) ? 0u : ta0) << 24);
}

std::uint64_t texture_hash(std::uint64_t tex0, std::uint64_t texa, const Region &r) {
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu;
    const std::uint32_t tbw = static_cast<std::uint32_t>(tex0 >> 14) & 0x3Fu;
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t w = 1u << (static_cast<std::uint32_t>(tex0 >> 26) & 0xFu);
    const std::uint32_t h = 1u << (static_cast<std::uint32_t>(tex0 >> 30) & 0xFu);
    std::uint32_t bx, by;
    block_size(psm, bx, by);
    // retangulo usado (a regiao, ou a textura inteira) e o mesmo retangulo alinhado aos blocos
    const std::uint32_t rw = r.hx ? r.x1 - r.x0 : w, rh = r.hy ? r.y1 - r.y0 : h;
    const std::uint32_t left = r.hx ? r.x0 : 0u, top = r.hy ? r.y0 : 0u;
    const std::uint32_t right = r.hx ? r.x1 : w, bottom = r.hy ? r.y1 : h;
    const std::uint32_t bl = left & ~(bx - 1u), bt = top & ~(by - 1u);
    const std::uint32_t br = (right + bx - 1u) & ~(bx - 1u), bb = (bottom + by - 1u) & ~(by - 1u);
    XXH3_state_t st;
    XXH3_64bits_reset(&st);
    if (rw < bx || rh < by || !full_mask(psm) || r.hx || (r.hy && r.y0 > 0)) {
        // texels expandidos, linha a linha: indice de 8 bits (formatos com paleta) ou cor de 32 bits
        if (has_palette(psm)) {
            std::vector<std::uint8_t> row(rw);
            for (std::uint32_t y = top; y < top + rh; ++y) {
                for (std::uint32_t x = 0; x < rw; ++x) row[x] = static_cast<std::uint8_t>(ps2::gs::read_pixel(psm, tbp, tbw, left + x, y));
                XXH3_64bits_update(&st, row.data(), row.size());
            }
        } else {
            // linha expandida a partir da borda do bloco; o PCSX2 avanca (left - borda) em BYTES (nao texels)
            // dentro dessa linha antes de calcular o hash - reproduzido aqui para o nome bater
            const std::uint32_t span = br - bl;
            std::vector<std::uint32_t> row(span);
            const std::size_t skip = left - bl;
            for (std::uint32_t y = top; y < top + rh; ++y) {
                for (std::uint32_t x = 0; x < span; ++x) {
                    const std::uint32_t v = ps2::gs::read_pixel(psm, tbp, tbw, bl + x, y);
                    row[x] = (psm == PSMCT16 || psm == PSMCT16S) ? expand16(v, texa) : psm == PSMCT24 ? expand24(v, texa) : v;
                }
                XXH3_64bits_update(&st, reinterpret_cast<const std::uint8_t *>(row.data()) + skip, static_cast<std::size_t>(rw) * 4u);
            }
        }
    } else {
        // blocos brutos de 256 bytes, linha de blocos por linha de blocos
        const std::uint8_t *mem = ps2::gs::pn_memory();
        for (std::uint32_t y = bt; y < bb; y += by)
            for (std::uint32_t x = bl; x < br; x += bx) {
                const std::uint32_t block = ps2::gs::pn_byte_address(psm, tbp, tbw, x, y) & ~0xFFu;
                XXH3_64bits_update(&st, mem + block, 256);
            }
    }
    return XXH3_64bits_digest(&st);
}

std::uint32_t read_palette(std::uint64_t tex0, std::uint64_t texa, std::uint32_t (&pal)[256]) {
    // paleta como o GS a tem no buffer de CLUT (carregado pelo CLD do TEX0, como no hardware),
    // na ordem dos indices: 256 cores (T8, a partir de CSA*16 com limite em 240) ou 16 cores (T4, em CSA*16)
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
    const std::uint32_t n = palette_size(psm);
    const bool c16 = cpsm == PSMCT16 || cpsm == PSMCT16S;
    const std::uint32_t *clut = ps2::gs::pn_clut();
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t slot;
        if (csm) slot = (csa * 16u + i) & 511u;
        else if (n == 256) slot = std::min<std::uint32_t>((i & ~15u) + ((csa & 15u) << 4), 240u) + (i & 15u);
        else slot = ((csa & 15u) * 16u + i) & 255u;
        const std::uint32_t v = clut[slot];
        pal[i] = c16 ? expand16(v & 0xFFFFu, texa) : v;
    }
    return n;
}

std::uint64_t palette_hash(std::uint64_t tex0, std::uint64_t texa) {
    std::uint32_t pal[256];
    const std::uint32_t n = read_palette(tex0, texa, pal);
    return XXH3_64bits(pal, n * 4);
}

}  // namespace

bool mirror() {
    init();
    return g_on;
}

std::atomic<bool> g_live{true};
bool live() { return g_live.load(std::memory_order_relaxed); }
void set_live(bool on) { g_live.store(on); }
void toggle_live() {
    const bool now = !g_live.load();
    g_live.store(now);
    std::fprintf(stderr, "[pn-hd] F4: texturas HD %s\n", now ? "LIGADAS" : "DESLIGADAS");
}

void pages_changed(std::uint32_t first_byte, std::uint32_t last_byte) {
    ++g_ver;
    std::uint32_t a = (first_byte >> 13) & 511u, b = (last_byte >> 13) & 511u;
    for (std::uint32_t n = 0; n < 512; ++n) {
        g_page_ver[a] = g_ver;
        if (a == b) break;
        a = (a + 1) & 511u;
    }
}

void all_changed() {
    ++g_ver;
    for (auto &v : g_page_ver) v = g_ver;
}

void clut_changed() { g_clut_ver = ++g_ver; }

void note_mirror_ns(std::uint64_t ns) { g_mirror_ns += ns, pn_tempo::add(pn_tempo::names, ns / 1000); }

void note_download(std::uint64_t bytes) {
    ++g_downloads;
    g_download_bytes += bytes;
}

Region region_for(std::uint64_t tex0, std::uint64_t clamp) {
    // mesma regra do PCSX2 para decidir quando a textura vira "regiao"
    const auto axis = [](std::uint32_t mode, std::uint32_t mn, std::uint32_t mx, std::uint32_t size, bool &has, std::uint32_t &lo, std::uint32_t &hi) {
        if (mode == 2u && mx >= mn) {  // REGION_CLAMP
            const std::uint32_t len = mx - mn + 1u;
            if (len < size || mx >= size) has = true, lo = mn, hi = mx + 1u;
        } else if (mode == 3u && mn != 0u) {  // REGION_REPEAT: (u & MINU) | MAXU
            const std::uint32_t len = ((mn | mx) - mx) + 1u;
            if (len < size || (mx != 0u && len <= size)) has = true, lo = mx, hi = (mn | mx) + 1u;
        }
    };
    Region r;
    const std::uint32_t w = 1u << (static_cast<std::uint32_t>(tex0 >> 26) & 0xFu), h = 1u << (static_cast<std::uint32_t>(tex0 >> 30) & 0xFu);
    axis(static_cast<std::uint32_t>(clamp) & 3u, static_cast<std::uint32_t>(clamp >> 4) & 0x3FFu, static_cast<std::uint32_t>(clamp >> 14) & 0x3FFu, w, r.hx, r.x0, r.x1);
    axis(static_cast<std::uint32_t>(clamp >> 2) & 3u, static_cast<std::uint32_t>(clamp >> 24) & 0x3FFu, static_cast<std::uint32_t>(clamp >> 34) & 0x3FFu, h, r.hy, r.y0, r.y1);
    return r;
}

std::string name_for(std::uint64_t tex0, std::uint64_t texa, std::uint64_t clamp) {
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = static_cast<std::uint32_t>(tex0 >> 26) & 0xFu, th = static_cast<std::uint32_t>(tex0 >> 30) & 0xFu;
    std::uint32_t bits = psm | (tw << 6) | (th << 10);
    if (uses_texa(psm)) {
        const std::uint32_t ta0 = static_cast<std::uint32_t>(texa) & 0xFFu, aem = static_cast<std::uint32_t>(texa >> 15) & 1u, ta1 = static_cast<std::uint32_t>(texa >> 32) & 0xFFu;
        bits |= (ta0 << 15) | (aem << 23) | (ta1 << 24);
    }
    const Region r = region_for(tex0, clamp);
    char buf[128];
    const unsigned long long th64 = static_cast<unsigned long long>(texture_hash(tex0, texa, r));
    const unsigned long long ph64 = has_palette(psm) ? static_cast<unsigned long long>(palette_hash(tex0, texa)) : 0ull;
    if (r.any()) {
        const unsigned rw = r.hx ? r.x1 - r.x0 : 0u, rh = r.hy ? r.y1 - r.y0 : 0u;
        if (has_palette(psm)) std::snprintf(buf, sizeof buf, "%llx-%llx-r%ux%u-%08x", th64, ph64, rw, rh, bits);
        else std::snprintf(buf, sizeof buf, "%llx-r%ux%u-%08x", th64, rw, rh, bits);
    } else if (has_palette(psm)) std::snprintf(buf, sizeof buf, "%llx-%llx-%08x", th64, ph64, bits);
    else std::snprintf(buf, sizeof buf, "%llx-%08x", th64, bits);
    return buf;
}



// ---------------- carregamento das texturas HD em segundo plano ----------------
namespace {
struct Request {
    std::string name, path, words;                       // words: palavras a colocar por cima
    std::uint32_t tw, th, cap;
    std::vector<std::uint32_t> raw;                      // sem arquivo: os texels do jogo (alfa na escala do PS2)
    const std::vector<botoes::Icon> *icons = nullptr;   // botoes a redesenhar
    std::string map;
};
// Nunca destruidos: os carregadores seguem esperando neles quando o programa fecha (destruir aqui travava a saida).
std::mutex &g_lmutex = *new std::mutex;
std::condition_variable &g_lcond = *new std::condition_variable;
std::deque<Request> &g_requests = *new std::deque<Request>;
std::deque<Loaded> &g_ready = *new std::deque<Loaded>;
bool g_worker_started = false;

// textura do proprio jogo, ampliada com o mesmo filtro bilinear do PS2
void enlarge(const Request &r, Loaded &out) {
    const std::uint32_t k = std::max(r.cap, 1u);
    out.w = r.tw * k;
    out.h = r.th * k;
    out.rgba.resize(static_cast<std::size_t>(out.w) * out.h);
    const auto texel = [&](int x, int y) { return r.raw[static_cast<std::size_t>(std::clamp(y, 0, static_cast<int>(r.th) - 1)) * r.tw + static_cast<std::size_t>(std::clamp(x, 0, static_cast<int>(r.tw) - 1))]; };
    for (std::uint32_t y = 0; y < out.h; ++y)
        for (std::uint32_t x = 0; x < out.w; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(k) - 0.5f, v = (static_cast<float>(y) + 0.5f) / static_cast<float>(k) - 0.5f;
            const int ix = static_cast<int>(std::floor(u)), iy = static_cast<int>(std::floor(v));
            const float fx = u - static_cast<float>(ix), fy = v - static_cast<float>(iy);
            const std::uint32_t c[4] = {texel(ix, iy), texel(ix + 1, iy), texel(ix, iy + 1), texel(ix + 1, iy + 1)};
            std::uint32_t o = 0;
            for (int s = 0; s < 32; s += 8) {
                const auto f = [&](int i) { return static_cast<float>((c[i] >> s) & 0xFFu); };
                const float top = f(0) + (f(1) - f(0)) * fx, bottom = f(2) + (f(3) - f(2)) * fx;
                o |= static_cast<std::uint32_t>(top + (bottom - top) * fy + 0.5f) << s;
            }
            out.rgba[static_cast<std::size_t>(y) * out.w + x] = o;
        }
}

// ---- cache das texturas ja reduzidas (pasta cache_hd): abrir o PNG grande do pacote custa ~100 ms; isto, ~5
// Formato QOI (qoiformat.org, dominio publico; implementacao propria): sem perda e rapido. Pode ser apagada a qualquer hora.
const char *const kCacheDir = "cache_hd";
constexpr std::uint64_t kCacheMost = 2ull << 30;
struct CacheHead { char magic[8]; std::uint32_t w, h, tw, th, cap, spare; std::uint64_t size, time; };
std::atomic<std::uint64_t> g_cache_bytes{~0ull};

bool cache_on() {
    static const bool on = [] {
        if (std::getenv("PN_SEM_CACHE")) return false;
        std::error_code ec;
        std::filesystem::create_directories(kCacheDir, ec);
        if (ec) return false;
        std::uint64_t sum = 0;
        for (std::filesystem::directory_iterator it(kCacheDir, ec), end; !ec && it != end; it.increment(ec)) sum += it->file_size(ec);
        g_cache_bytes = sum;
        return true;
    }();
    return on;
}
CacheHead cache_head(const Request &r) {
    CacheHead h{{'P', 'N', 'H', 'D', '1', 0, 0, 0}, 0, 0, r.tw, r.th, r.cap, 0, 0, 0};
    std::error_code ec;
    h.size = std::filesystem::file_size(r.path, ec);
    h.time = static_cast<std::uint64_t>(std::filesystem::last_write_time(r.path, ec).time_since_epoch().count());
    return h;
}
std::string cache_file(const Request &r) {
    const std::string stem = std::filesystem::path(r.path).stem().string();
    char tail[48];
    std::snprintf(tail, sizeof tail, "_%016llx_%u.pnh", static_cast<unsigned long long>(XXH3_64bits(r.path.data(), r.path.size())), r.cap);
    return std::string(kCacheDir) + "/" + stem.substr(0, 60) + tail;
}

void pack(const std::vector<std::uint32_t> &px, std::string &o) {
    std::uint32_t seen[64] = {}, prev = 0xFF000000u;
    int run = 0;
    const auto put = [&](std::uint32_t v) { o += static_cast<char>(v); };
    for (std::size_t i = 0; i < px.size(); ++i) {
        const std::uint32_t c = px[i];
        if (c == prev) {
            if (++run == 62) put(0xC0u | 61u), run = 0;
            continue;
        }
        if (run) put(0xC0u | static_cast<std::uint32_t>(run - 1)), run = 0;
        const std::uint32_t r = c & 255u, g = (c >> 8) & 255u, b = (c >> 16) & 255u, a = c >> 24, at = (r * 3 + g * 5 + b * 7 + a * 11) & 63u;
        if (seen[at] == c) put(at);
        else {
            seen[at] = c;
            if (a != prev >> 24) put(0xFFu), put(r), put(g), put(b), put(a);
            else {
                const int dr = static_cast<std::int8_t>(r - prev), dg = static_cast<std::int8_t>(g - (prev >> 8)), db = static_cast<std::int8_t>(b - (prev >> 16));
                const int x = static_cast<std::int8_t>(dr - dg), y = static_cast<std::int8_t>(db - dg);
                if (dr >= -2 && dr <= 1 && dg >= -2 && dg <= 1 && db >= -2 && db <= 1) put(0x40u | static_cast<std::uint32_t>(((dr + 2) << 4) | ((dg + 2) << 2) | (db + 2)));
                else if (dg >= -32 && dg <= 31 && x >= -8 && x <= 7 && y >= -8 && y <= 7) put(0x80u | static_cast<std::uint32_t>(dg + 32)), put(static_cast<std::uint32_t>(((x + 8) << 4) | (y + 8)));
                else put(0xFEu), put(r), put(g), put(b);
            }
        }
        prev = c;
    }
    if (run) put(0xC0u | static_cast<std::uint32_t>(run - 1));
}
bool unpack(const unsigned char *d, std::size_t size, std::vector<std::uint32_t> &px) {
    std::uint32_t seen[64] = {}, prev = 0xFF000000u;
    std::size_t at = 0, i = 0;
    while (i < px.size()) {
        if (at >= size) return false;
        const std::uint32_t op = d[at++];
        if (op >= 0xFEu) {
            const std::size_t n = op == 0xFFu ? 4 : 3;
            if (at + n > size) return false;
            prev = d[at] | (static_cast<std::uint32_t>(d[at + 1]) << 8) | (static_cast<std::uint32_t>(d[at + 2]) << 16) | (n == 4 ? static_cast<std::uint32_t>(d[at + 3]) << 24 : prev & 0xFF000000u);
            at += n;
        } else if (op < 0x40u) prev = seen[op];
        else if (op < 0x80u) {
            const std::uint32_t r = (prev + ((op >> 4) & 3u) - 2u) & 255u, g = ((prev >> 8) + ((op >> 2) & 3u) - 2u) & 255u, b = ((prev >> 16) + (op & 3u) - 2u) & 255u;
            prev = r | (g << 8) | (b << 16) | (prev & 0xFF000000u);
        } else if (op < 0xC0u) {
            if (at >= size) return false;
            const std::uint32_t v = d[at++], dg = (op & 63u) - 32u;
            const std::uint32_t r = (prev + dg + (v >> 4) - 8u) & 255u, g = ((prev >> 8) + dg) & 255u, b = ((prev >> 16) + dg + (v & 15u) - 8u) & 255u;
            prev = r | (g << 8) | (b << 16) | (prev & 0xFF000000u);
        } else {
            const std::size_t n = (op & 63u) + 1;
            if (i + n > px.size()) return false;
            for (std::size_t k = 0; k < n; ++k) px[i++] = prev;
            continue;
        }
        seen[((prev & 255u) * 3 + ((prev >> 8) & 255u) * 5 + ((prev >> 16) & 255u) * 7 + (prev >> 24) * 11) & 63u] = prev;
        px[i++] = prev;
    }
    return at == size;
}

bool cache_read(const Request &r, Loaded &out) {
    std::ifstream in(cache_file(r), std::ios::binary);
    if (!in) return false;
    const std::string d(std::istreambuf_iterator<char>(in), {});
    CacheHead h{}, want = cache_head(r);
    if (d.size() < sizeof h) return false;
    std::memcpy(&h, d.data(), sizeof h);
    want.w = h.w, want.h = h.h;
    if (std::memcmp(&h, &want, sizeof h) != 0 || !h.w || !h.h || h.w > r.tw * r.cap || h.h > r.th * r.cap) return false;  // o pacote mudou
    out.rgba.resize(static_cast<std::size_t>(h.w) * h.h);
    if (!unpack(reinterpret_cast<const unsigned char *>(d.data()) + sizeof h, d.size() - sizeof h, out.rgba)) { out.rgba.clear(); return false; }
    out.w = h.w, out.h = h.h;
    return true;
}
void cache_write(const Request &r, const Loaded &l) {
    if (g_cache_bytes.load() > kCacheMost) return;
    CacheHead h = cache_head(r);
    h.w = l.w, h.h = l.h;
    std::string d(reinterpret_cast<const char *>(&h), sizeof h);
    pack(l.rgba, d);
    const std::string file = cache_file(r), part = file + ".parcial";
    std::error_code ec;
    {
        std::ofstream o(part, std::ios::binary);
        o.write(d.data(), static_cast<std::streamsize>(d.size()));
        o.close();
        if (!o) { std::filesystem::remove(part, ec); g_cache_bytes = kCacheMost + 1; return; }  // disco cheio: para de guardar
    }
    std::filesystem::rename(part, file, ec);
    g_cache_bytes += d.size();
}

Loaded decode_png(const Request &r);
std::atomic<std::uint64_t> g_opened{0}, g_from_cache{0}, g_open_us{0};
Loaded decode(const Request &r) {
    const auto start = std::chrono::steady_clock::now();
    Loaded out;
    out.name = r.name;
    if (r.path.empty()) {
        enlarge(r, out);
        return out;
    }
    if (cache_on() && cache_read(r, out)) ++g_from_cache;
    else {
        out = decode_png(r);
        if (cache_on() && out.w && std::chrono::steady_clock::now() - start > std::chrono::milliseconds(4)) cache_write(r, out);
    }
    ++g_opened;
    g_open_us += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count());
    if (g_opened % 100 == 0)
        std::fprintf(stderr, "[pn-hd] %llu texturas HD abertas (%llu ja prontas), %.1f ms cada\n", static_cast<unsigned long long>(g_opened.load()), static_cast<unsigned long long>(g_from_cache.load()),
                     static_cast<double>(g_open_us.load()) / 1000.0 / static_cast<double>(g_opened.load()));
    return out;
}

Loaded decode_png(const Request &r) {
    Loaded out;
    out.name = r.name;
    int w = 0, h = 0, n = 0;
    unsigned char *px = stbi_load(r.path.c_str(), &w, &h, &n, 4);
    if (!px) {
        std::fprintf(stderr, "[pn-hd] nao consegui abrir %s\n", r.path.c_str());
        return out;
    }
    const std::uint32_t fw = static_cast<std::uint32_t>(w), fh = static_cast<std::uint32_t>(h);
    if (fw % r.tw || fh % r.th || fw < r.tw || fh < r.th) {
        std::fprintf(stderr, "[pn-hd] tamanho %ux%u nao e multiplo de %ux%u: %s\n", fw, fh, r.tw, r.th, r.name.c_str());
        stbi_image_free(px);
        return out;
    }
    const bool has_alpha = n == 2 || n == 4;  // canais originais do PNG (stb_image)
    const std::uint32_t fx = fw / r.tw, fy = fh / r.th;
    std::uint32_t k = 1;
    for (std::uint32_t d = std::min(r.cap, std::min(fx, fy)); d >= 1; --d)
        if (fx % d == 0 && fy % d == 0) { k = d; break; }
    const std::uint32_t bx = fx / k, by = fy / k, ow = r.tw * k, oh = r.th * k;
    out.rgba.resize(static_cast<std::size_t>(ow) * oh);
    for (std::uint32_t y = 0; y < oh; ++y)
        for (std::uint32_t x = 0; x < ow; ++x) {
            // media do bloco; a cor e ponderada pelo alfa (sem borda escura vinda de texels transparentes)
            std::uint64_t sum[3] = {0, 0, 0}, wsum[3] = {0, 0, 0}, asum = 0;
            for (std::uint32_t j = 0; j < by; ++j)
                for (std::uint32_t i = 0; i < bx; ++i) {
                    const unsigned char *p = px + (static_cast<std::size_t>(y * by + j) * fw + (x * bx + i)) * 4;
                    const std::uint32_t a = has_alpha ? p[3] : 0x80u;
                    sum[0] += p[0]; sum[1] += p[1]; sum[2] += p[2];
                    wsum[0] += static_cast<std::uint64_t>(p[0]) * a; wsum[1] += static_cast<std::uint64_t>(p[1]) * a; wsum[2] += static_cast<std::uint64_t>(p[2]) * a;
                    asum += a;
                }
            const std::uint64_t cnt = static_cast<std::uint64_t>(bx) * by;
            std::uint32_t c[3];
            for (int ch = 0; ch < 3; ++ch) c[ch] = static_cast<std::uint32_t>(asum ? (wsum[ch] + asum / 2) / asum : (sum[ch] + cnt / 2) / cnt);
            // alfa como esta no PNG, igual ao PCSX2: os pacotes guardam o alfa na escala do PS2 (0x80 = opaco);
            // PNG sem canal de alfa = 0x80
            const std::uint32_t a = static_cast<std::uint32_t>((asum + cnt / 2) / cnt);
            out.rgba[static_cast<std::size_t>(y) * ow + x] = c[0] | (c[1] << 8) | (c[2] << 16) | (std::min<std::uint32_t>(a, 255u) << 24);
        }
    stbi_image_free(px);
    out.w = ow;
    out.h = oh;
    return out;
}

// Coloca as palavras traduzidas por cima da imagem (media dos pontos da folha que caem em cada ponto)
void put_words(const Request &r, Loaded &l) {
    int w = 0, h = 0, n = 0;
    unsigned char *px = stbi_load(r.words.c_str(), &w, &h, &n, 4);
    if (!px) {
        std::fprintf(stderr, "[pn-hd] nao consegui abrir %s\n", r.words.c_str());
        return;
    }
    const std::uint32_t pw = static_cast<std::uint32_t>(w), ph = static_cast<std::uint32_t>(h);
    for (std::uint32_t y = 0; y < l.h; ++y)
        for (std::uint32_t x = 0; x < l.w; ++x) {
            const std::uint32_t x0 = x * pw / l.w, x1 = std::max(x0 + 1, (x + 1) * pw / l.w), y0 = y * ph / l.h, y1 = std::max(y0 + 1, (y + 1) * ph / l.h);
            std::uint32_t &dst = l.rgba[static_cast<std::size_t>(y) * l.w + x];
            const std::uint32_t below = dst, below_a = below >> 24;
            std::uint64_t c[3] = {0, 0, 0}, plain[3] = {0, 0, 0}, alpha = 0, changed = 0;
            for (std::uint32_t j = y0; j < y1; ++j)
                for (std::uint32_t i = x0; i < x1; ++i) {
                    const unsigned char *p = px + (static_cast<std::size_t>(j) * pw + i) * 4;
                    const bool keep = p[3] == 255;
                    changed += !keep;
                    const std::uint32_t a = keep ? below_a : p[3];
                    for (int k = 0; k < 3; ++k) {
                        const std::uint32_t v = keep ? (below >> (8 * k)) & 0xFFu : p[k];
                        c[k] += static_cast<std::uint64_t>(v) * a;
                        plain[k] += v;
                    }
                    alpha += a;
                }
            if (!changed) continue;
            const std::uint64_t count = static_cast<std::uint64_t>(x1 - x0) * (y1 - y0);
            std::uint32_t out = static_cast<std::uint32_t>((alpha + count / 2) / count) << 24;
            for (int k = 0; k < 3; ++k) out |= static_cast<std::uint32_t>(alpha ? (c[k] + alpha / 2) / alpha : plain[k] / count) << (8 * k);
            dst = out;
        }
    stbi_image_free(px);
}

// abrir texturas nao pode tirar tempo do jogo
void step_back() {
#ifdef _WIN32
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
#elif defined(__linux__)
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
#endif
}

void worker() {
    step_back();
    for (;;) {
        Request r;
        {
            std::unique_lock<std::mutex> lock(g_lmutex);
            g_lcond.wait(lock, [] { return !g_requests.empty(); });
            r = std::move(g_requests.front());
            g_requests.pop_front();
        }
        Loaded l = decode(r);
        if (!r.words.empty() && l.w) put_words(r, l);
        if (r.icons && l.w) botoes::paint(l.rgba, l.w, l.h, r.tw, r.th, *r.icons, r.map);
        std::lock_guard<std::mutex> lock(g_lmutex);
        g_ready.push_back(std::move(l));
    }
}
}  // namespace

void print_stats() {
    std::fprintf(stderr, "[pn-hd] tempo: hash %.0f ms, espelho %.0f ms (total) | pulados %llu | hashes %llu | unicas: %llu com HD, %llu sem | T8 %llu/%llu T4 %llu/%llu\n",
                 static_cast<double>(g_hash_ns) / 1e6, static_cast<double>(g_mirror_ns) / 1e6, static_cast<unsigned long long>(g_skipped),
                 static_cast<unsigned long long>(g_rehash), static_cast<unsigned long long>(g_found), static_cast<unsigned long long>(g_missing),
                 static_cast<unsigned long long>(g_found_psm[PSMT8]), static_cast<unsigned long long>(g_found_psm[PSMT8] + g_missing_psm[PSMT8]),
                 static_cast<unsigned long long>(g_found_psm[PSMT4]), static_cast<unsigned long long>(g_found_psm[PSMT4] + g_missing_psm[PSMT4]));
}

const std::string *cached_name(std::uint64_t tex0, std::uint64_t texa, std::uint64_t clamp) {
    if (!mirror()) return nullptr;
    static std::uint64_t calls = 0;
    if ((++calls % 50000u) == 0) print_stats();
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const Region reg = region_for(tex0, clamp);
    // chave: TEX0 (bits que importam), TEXA (formatos que usam) e a regiao
    const std::uint64_t kv[3] = {tex0 & 0x03FFFFFFFFFFFFFFull, uses_texa(psm) ? texa : 0ull,
                                 reg.any() ? (1ull | (static_cast<std::uint64_t>(reg.hx) << 1) | (static_cast<std::uint64_t>(reg.hy) << 2) | (static_cast<std::uint64_t>(reg.x0) << 3) |
                                              (static_cast<std::uint64_t>(reg.x1) << 15) | (static_cast<std::uint64_t>(reg.y0) << 27) | (static_cast<std::uint64_t>(reg.y1) << 39))
                                           : 0ull};
    const std::uint64_t key = XXH3_64bits(kv, sizeof kv);
    Cached &c = g_cache[key];
    // paginas que a textura ocupa: do menor ao maior endereco entre os quatro cantos (incluindo a regiao,
    // que pode passar do tamanho do TEX0)
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(tex0 >> 14) & 0x3Fu;
    const std::uint32_t tw = std::max(1u << (static_cast<std::uint32_t>(tex0 >> 26) & 0xFu), reg.hx ? reg.x1 : 0u);
    const std::uint32_t th = std::max(1u << (static_cast<std::uint32_t>(tex0 >> 30) & 0xFu), reg.hy ? reg.y1 : 0u);
    const std::uint32_t corners[4] = {ps2::gs::pn_byte_address(psm, tbp, tbw, 0, 0), ps2::gs::pn_byte_address(psm, tbp, tbw, tw - 1, 0),
                                      ps2::gs::pn_byte_address(psm, tbp, tbw, 0, th - 1), ps2::gs::pn_byte_address(psm, tbp, tbw, tw - 1, th - 1)};
    std::uint32_t lo = corners[0], hi = corners[0];
    for (std::uint32_t v : corners) lo = std::min(lo, v), hi = std::max(hi, v);
    std::uint64_t ver = 0;
    for (std::uint32_t pg = lo >> 13; pg <= (hi >> 13) && pg < 512; ++pg) ver = std::max(ver, g_page_ver[pg]);
    const bool pal = has_palette(psm);
    if (!c.valid || ver > c.ver || (pal && c.clut_ver != g_clut_ver)) {
        c.valid = true;
        c.ver = g_ver;
        c.clut_ver = g_clut_ver;
        // textura que ja mudou muitas vezes seguidas sem nunca achar versao HD (quadros de video etc.):
        // so confere de novo 1 vez a cada 64 mudancas, para nao gastar a thread de desenho
        if (c.changes >= 16 && !c.found && (++c.changes & 63u) != 0) {
            ++g_skipped;
            c.stale = true;
            g_stale = true;
            return &c.name;
        }
        ++g_rehash;
        c.stale = false;
        const auto t0 = std::chrono::steady_clock::now();
        const std::string fresh = [&] { const pn_tempo::Scope timer(pn_tempo::names); return name_for(tex0, texa, clamp); }();
        g_hash_ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
        const bool known = g_pack.count(fresh) || g_words.count(fresh);
        if (fresh != c.name && !known) ++c.changes;
        else if (known) c.changes = 0;
        c.name = fresh;
        c.found = known;
        if (g_seen_names.insert(c.name).second) {
            if (c.found) ++g_found, ++g_found_psm[psm];
            else {
                ++g_missing, ++g_missing_psm[psm];
                const std::string first = c.name.substr(0, c.name.find('-'));
                const auto tex_it = g_by_tex.find(first);
                if (tex_it != g_by_tex.end()) {
                    ++g_tex_only[psm];
                    static int shown = 0;  // para o relato do jogador dizer o que nao bateu
                    if (++shown <= 5) std::fprintf(stderr, "[pn-hd] mesma imagem, outro nome: jogo %s | pacote %s (%zu)\n", c.name.c_str(), tex_it->second.front().c_str(), tex_it->second.size());
                }
                if (g_missing_file && (psm != PSMCT32 || (c.changes <= 1 && ++g_ct32_logged <= 400)) && g_missing < 20000) {
                    std::fprintf(g_missing_file, "%s\ttbp %04x tbw %u psm %02x tw %u th %u cbp %04x cpsm %u csm %u csa %u cld %u clamp %llx\t%s\n",
                                 c.name.c_str(), static_cast<unsigned>(tex0 & 0x3FFFu), static_cast<unsigned>((tex0 >> 14) & 0x3F), psm,
                                 static_cast<unsigned>((tex0 >> 26) & 0xF), static_cast<unsigned>((tex0 >> 30) & 0xF), static_cast<unsigned>((tex0 >> 37) & 0x3FFF),
                                 static_cast<unsigned>((tex0 >> 51) & 0xF), static_cast<unsigned>((tex0 >> 55) & 1), static_cast<unsigned>((tex0 >> 56) & 0x1F),
                                 static_cast<unsigned>((tex0 >> 61) & 7), static_cast<unsigned long long>(clamp), tex_it != g_by_tex.end() ? "TEXTURA OK, PALETA DIFERENTE" : "textura nao achada");
                    std::fflush(g_missing_file);
                }
            }
            if (((g_found + g_missing) & 127u) == 0)
                std::fprintf(stderr, "[pn-hd] tempo: hash %.0f ms, espelho %.0f ms (total) | pulados %llu | hashes %llu, leituras da GPU %llu (%llu KB) | unicas: %llu com HD, %llu sem | T8 %llu/%llu T4 %llu/%llu CT32 %llu/%llu | mesma imagem, outro nome: T8 %llu T4 %llu\n",
                             static_cast<double>(g_hash_ns) / 1e6, static_cast<double>(g_mirror_ns) / 1e6, static_cast<unsigned long long>(g_skipped),
                             static_cast<unsigned long long>(g_rehash), static_cast<unsigned long long>(g_downloads), static_cast<unsigned long long>(g_download_bytes >> 10),
                             static_cast<unsigned long long>(g_found), static_cast<unsigned long long>(g_missing),
                             static_cast<unsigned long long>(g_found_psm[PSMT8]), static_cast<unsigned long long>(g_found_psm[PSMT8] + g_missing_psm[PSMT8]),
                             static_cast<unsigned long long>(g_found_psm[PSMT4]), static_cast<unsigned long long>(g_found_psm[PSMT4] + g_missing_psm[PSMT4]),
                             static_cast<unsigned long long>(g_found_psm[PSMCT32]), static_cast<unsigned long long>(g_found_psm[PSMCT32] + g_missing_psm[PSMCT32]),
                             static_cast<unsigned long long>(g_tex_only[PSMT8]), static_cast<unsigned long long>(g_tex_only[PSMT4]));
        }
    }
    g_stale = c.stale;
    return &c.name;
}
bool name_is_stale() { return g_stale; }

void set_words(bool on) { g_words_live.store(on); }
bool words_live() { return g_words_live.load(std::memory_order_relaxed); }

const std::string *replacement(const std::string &name) {
    if (words_live())
        if (const auto it = g_words.find(name); it != g_words.end())
            return it->second.only_words && live() && g_pack.count(name) ? &it->second.key_hd : &it->second.key_game;
    if (live())
        if (const auto it = g_pack.find(name); it != g_pack.end()) return &it->first;
    return nullptr;
}

// [Projeto N] Textura sem versao HD, usada muitas vezes: vira uma copia igual, ja com as cores prontas, na memoria da placa.
// A imagem e a mesma; o que muda e que os desenhos deixam de depender da memoria do GS e podem ir juntos.
constexpr const char *kPlain = "#1x";
bool is_plain(const std::string &name) { return name.size() > 3 && name.compare(name.size() - 3, 3, kPlain) == 0; }
const std::string *plain_copy(const std::string &name) {
    static const bool off = std::getenv("PN_SEM_COPIA") != nullptr;
    if (off) return nullptr;
    struct Use { std::string key; std::uint32_t times = 0; };
    static std::unordered_map<std::string, Use> uses;
    static std::size_t kept = 0;
    if (uses.size() > 20000) {  // imagens que mudam sempre: esquece as que nao chegaram a virar copia
        for (auto it = uses.begin(); it != uses.end();) it = it->second.key.empty() ? uses.erase(it) : std::next(it);
    }
    Use &u = uses[name];
    if (u.key.empty()) {
        if (++u.times < 24 || kept >= 3000) return nullptr;
        u.key = name + kPlain;
        ++kept;
    }
    return &u.key;
}

std::string &g_buttons = *new std::string;  // so a thread de desenho usa; muda por g_buttons_next
std::mutex &g_buttons_lock = *new std::mutex;
std::string &g_buttons_next = *new std::string;
std::atomic<unsigned> g_buttons_version{0};
struct ButtonKey {
    std::string base, map;
    const std::vector<botoes::Icon> *icons;
};
std::unordered_map<std::string, ButtonKey> &g_button_keys = *new std::unordered_map<std::string, ButtonKey>;

void set_buttons(const std::string &map) {
    std::lock_guard<std::mutex> lock(g_buttons_lock);
    if (map == g_buttons_next) return;
    g_buttons_next = map;
    ++g_buttons_version;
}
unsigned buttons_version() { return g_buttons_version.load(std::memory_order_relaxed); }

bool has_pack() {
    init();
    return !g_pack.empty();
}
bool has_images() {
    init();
    return !g_pack.empty() || !g_words.empty();
}

const std::string *with_buttons(const std::string &name, const std::string *base) {
    static unsigned seen = 0;
    if (const unsigned v = buttons_version(); v != seen) {
        std::lock_guard<std::mutex> lock(g_buttons_lock);
        seen = v;
        g_buttons = g_buttons_next;
    }
    if (g_buttons.empty() || name.find("-r") != std::string::npos) return base;
    const std::vector<botoes::Icon> *icons = botoes::find(name);
    if (!icons) return base;
    const std::string key = (base ? *base : name + "#jogo") + "#b" + g_buttons;
    const auto it = g_button_keys.try_emplace(key, ButtonKey{base ? *base : std::string(), g_buttons, icons}).first;
    return &it->first;
}

void request(const std::string &name, std::uint32_t tw, std::uint32_t th, std::uint32_t cap, std::uint64_t tex0, std::uint64_t texa, std::uint32_t left, std::uint32_t top) {
    Request r{name, {}, {}, tw, th, cap, {}, nullptr, {}};
    std::string source = is_plain(name) ? std::string() : name;
    if (const auto it = g_button_keys.find(name); it != g_button_keys.end()) {
        r.icons = it->second.icons;
        r.map = it->second.map;
        source = it->second.base;
    }
    if (const std::size_t at = source.find("#pt"); at != std::string::npos) {
        const std::string original = source.substr(0, at);
        const auto it = g_words.find(original);
        if (it == g_words.end()) return;
        if (it->second.only_words) {
            r.words = it->second.path;
            source = source.back() == '0' ? std::string() : original;
        } else {
            r.path = it->second.path;
        }
    }
    if (!r.path.empty()) {
        // imagem inteira ja escolhida
    } else if (source.empty()) {  // a textura do proprio jogo, lida agora da memoria do GS
        const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu, tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu, tbw = static_cast<std::uint32_t>(tex0 >> 14) & 0x3Fu;
        if (!has_palette(psm)) return;
        std::uint32_t pal[256] = {};
        read_palette(tex0, texa, pal);
        r.raw.resize(static_cast<std::size_t>(tw) * th);
        for (std::uint32_t y = 0; y < th; ++y)
            for (std::uint32_t x = 0; x < tw; ++x) r.raw[static_cast<std::size_t>(y) * tw + x] = pal[ps2::gs::read_pixel(psm, tbp, tbw, left + x, top + y) & 0xFFu];
    } else {
        if (const auto it = g_pack.find(source); it != g_pack.end()) r.path = it->second;
        if (r.path.empty()) return;
    }
    std::lock_guard<std::mutex> lock(g_lmutex);
    if (!g_worker_started) {
        g_worker_started = true;
        std::thread(worker).detach();
        std::thread(worker).detach();  // dois decodificadores de PNG
    }
    g_requests.push_back(std::move(r));
    g_lcond.notify_one();
}

bool pop_ready(Loaded &out) {
    std::lock_guard<std::mutex> lock(g_lmutex);
    if (g_ready.empty()) return false;
    out = std::move(g_ready.front());
    g_ready.pop_front();
    return true;
}

}  // namespace pn_hd
