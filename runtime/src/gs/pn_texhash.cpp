// [Projeto N] Nomes de textura compativeis com os pacotes HD do PCSX2. Ver pn_texhash.hpp.
#include "pn_texhash.hpp"

#include "gs.hpp"

#define XXH_INLINE_ALL
#include "../../../third_party/xxhash/xxhash.h"  // xxHash, BSD-2, Yann Collet

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_NO_STDIO_WCHAR
#include "../../../third_party/stb/stb_image.h"  // stb_image, dominio publico / MIT, Sean Barrett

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
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pn_hd {
namespace {

constexpr std::uint32_t PSMCT32 = 0x00, PSMCT24 = 0x01, PSMCT16 = 0x02, PSMCT16S = 0x0A;
constexpr std::uint32_t PSMT8 = 0x13, PSMT4 = 0x14, PSMT8H = 0x1B, PSMT4HL = 0x24, PSMT4HH = 0x2C;

bool g_init = false, g_on = false;
std::unordered_map<std::string, std::string> g_pack;  // nome (sem .png, minusculo) -> caminho do arquivo
std::unordered_map<std::string, std::vector<std::string>> g_by_tex;  // hash da textura -> nomes completos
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
};
std::unordered_map<std::uint64_t, Cached> g_cache;  // chave: hash de TEX0 (bits que importam), TEXA e regiao
std::unordered_set<std::string> g_seen_names;
std::uint64_t g_found = 0, g_missing = 0, g_ct32_logged = 0;

void init() {
    if (g_init) return;
    g_init = true;
    const char *dir = std::getenv("PN_TEX_HD");
    if (!dir || !*dir) return;
    g_on = true;
    std::error_code ec;
    for (auto it = std::filesystem::recursive_directory_iterator(dir, ec); !ec && it != std::filesystem::recursive_directory_iterator(); it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::string ext = it->path().extension().string();
        for (char &c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        if (ext != ".png" && ext != ".dds") continue;
        std::string stem = it->path().stem().string();
        for (char &c : stem) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        g_pack.emplace(stem, it->path().string());
        g_by_tex[stem.substr(0, stem.find('-'))].push_back(stem);
    }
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

std::uint64_t palette_hash(std::uint64_t tex0, std::uint64_t texa) {
    // paleta como o GS a tem no buffer de CLUT (carregado pelo CLD do TEX0, como no hardware),
    // na ordem dos indices: 256 cores (T8, a partir de CSA*16 com limite em 240) ou 16 cores (T4, em CSA*16)
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
    const std::uint32_t n = palette_size(psm);
    const bool c16 = cpsm == PSMCT16 || cpsm == PSMCT16S;
    const std::uint32_t *clut = ps2::gs::pn_clut();
    std::uint32_t pal[256];
    for (std::uint32_t i = 0; i < n; ++i) {
        std::uint32_t slot;
        if (csm) slot = (csa * 16u + i) & 511u;
        else if (n == 256) slot = std::min<std::uint32_t>((i & ~15u) + ((csa & 15u) << 4), 240u) + (i & 15u);
        else slot = ((csa & 15u) * 16u + i) & 255u;
        const std::uint32_t v = clut[slot];
        pal[i] = c16 ? expand16(v & 0xFFFFu, texa) : v;
    }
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

void note_mirror_ns(std::uint64_t ns) { g_mirror_ns += ns; }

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
    std::string name, path;
    std::uint32_t tw, th, cap;
};
std::mutex g_lmutex;
std::condition_variable g_lcond;
std::deque<Request> g_requests;
std::deque<Loaded> g_ready;
bool g_worker_started = false;

Loaded decode(const Request &r) {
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

void worker() {
    for (;;) {
        Request r;
        {
            std::unique_lock<std::mutex> lock(g_lmutex);
            g_lcond.wait(lock, [] { return !g_requests.empty(); });
            r = std::move(g_requests.front());
            g_requests.pop_front();
        }
        Loaded l = decode(r);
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
            return &c.name;
        }
        ++g_rehash;
        const auto t0 = std::chrono::steady_clock::now();
        const std::string fresh = name_for(tex0, texa, clamp);
        g_hash_ns += static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now() - t0).count());
        if (fresh != c.name && !g_pack.count(fresh)) ++c.changes;
        else if (g_pack.count(fresh)) c.changes = 0;
        c.name = fresh;
        c.found = g_pack.count(c.name) != 0;
        if (g_seen_names.insert(c.name).second) {
            if (c.found) ++g_found, ++g_found_psm[psm];
            else {
                ++g_missing, ++g_missing_psm[psm];
                const std::string first = c.name.substr(0, c.name.find('-'));
                const auto tex_it = g_by_tex.find(first);
                if (tex_it != g_by_tex.end()) ++g_tex_only[psm];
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
                std::fprintf(stderr, "[pn-hd] tempo: hash %.0f ms, espelho %.0f ms (total) | pulados %llu | hashes %llu, leituras da GPU %llu (%llu KB) | unicas: %llu com HD, %llu sem | T8 %llu/%llu T4 %llu/%llu CT32 %llu/%llu | so paleta errada: T8 %llu T4 %llu\n",
                             static_cast<double>(g_hash_ns) / 1e6, static_cast<double>(g_mirror_ns) / 1e6, static_cast<unsigned long long>(g_skipped),
                             static_cast<unsigned long long>(g_rehash), static_cast<unsigned long long>(g_downloads), static_cast<unsigned long long>(g_download_bytes >> 10),
                             static_cast<unsigned long long>(g_found), static_cast<unsigned long long>(g_missing),
                             static_cast<unsigned long long>(g_found_psm[PSMT8]), static_cast<unsigned long long>(g_found_psm[PSMT8] + g_missing_psm[PSMT8]),
                             static_cast<unsigned long long>(g_found_psm[PSMT4]), static_cast<unsigned long long>(g_found_psm[PSMT4] + g_missing_psm[PSMT4]),
                             static_cast<unsigned long long>(g_found_psm[PSMCT32]), static_cast<unsigned long long>(g_found_psm[PSMCT32] + g_missing_psm[PSMCT32]),
                             static_cast<unsigned long long>(g_tex_only[PSMT8]), static_cast<unsigned long long>(g_tex_only[PSMT4]));
        }
    }
    return &c.name;
}

bool in_pack(const std::string &name) { return g_pack.count(name) != 0; }

void request(const std::string &name, std::uint32_t tw, std::uint32_t th, std::uint32_t cap) {
    const auto it = g_pack.find(name);
    if (it == g_pack.end()) return;
    std::lock_guard<std::mutex> lock(g_lmutex);
    if (!g_worker_started) {
        g_worker_started = true;
        std::thread(worker).detach();
        std::thread(worker).detach();  // dois decodificadores de PNG
    }
    g_requests.push_back({name, it->second, tw, th, cap});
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
