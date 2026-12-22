// [Projeto N] Gravacao de texturas do jogo em PNG. Ver pn_texdump.hpp.
#include "pn_texdump.hpp"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace pn_tex {
namespace {

constexpr std::uint32_t PSMCT32 = 0x00, PSMCT24 = 0x01, PSMCT16 = 0x02, PSMCT16S = 0x0A, PSMT8 = 0x13, PSMT4 = 0x14;

struct Upload {
    std::uint32_t dbw = 0, dpsm = 0, x = 0, y = 0, w = 0, h = 0, bpp = 0;
    std::uint64_t serial = 0, hash = 0;
    std::vector<std::uint8_t> data;
    bool complete = false;
};

bool g_on = false, g_init = false;
std::string g_dir;
std::unordered_map<std::uint64_t, Upload> g_uploads;  // chave: dbp | (dpsm << 32)
Upload *g_current = nullptr;
std::size_t g_expected = 0;
std::uint64_t g_serial = 0;
std::unordered_set<std::uint64_t> g_seen;      // combinacoes ja tratadas (tex0 + serial do envio + serial da paleta)
std::unordered_set<std::string> g_written;     // nomes ja gravados
std::FILE *g_index = nullptr;
std::uint64_t g_count = 0;

void init() {
    if (g_init) return;
    g_init = true;
    const char *dir = std::getenv("PN_DUMP_TEX");
    if (!dir || !*dir) return;
    g_dir = dir;
    std::error_code ec;
    std::filesystem::create_directories(g_dir, ec);
    g_index = std::fopen((g_dir + "/indice.txt").c_str(), "a");
    g_on = true;
    std::fprintf(stderr, "[pn-tex] gravando texturas em %s\n", g_dir.c_str());
}

std::uint32_t bits_per_pixel(std::uint32_t psm) {
    switch (psm) {
    case PSMCT32: return 32;
    case PSMCT24: return 24;
    case PSMCT16: case PSMCT16S: return 16;
    case PSMT8: return 8;
    case PSMT4: return 4;
    default: return 0;  // outros formatos (Z, T8H, T4HL/HH) nao sao gravados
    }
}

std::uint64_t fnv(const std::uint8_t *p, std::size_t n, std::uint64_t h = 1469598103934665603ull) {
    for (std::size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

// ---- PNG sem compressao (blocos "stored" do deflate) ----
std::uint32_t g_crc_table[256];
void crc_init() {
    static bool done = false;
    if (done) return;
    done = true;
    for (std::uint32_t n = 0; n < 256; ++n) {
        std::uint32_t c = n;
        for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc_table[n] = c;
    }
}
std::uint32_t crc(const std::uint8_t *p, std::size_t n, std::uint32_t c = 0xFFFFFFFFu) {
    for (std::size_t i = 0; i < n; ++i) c = g_crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c;
}
void be32(std::vector<std::uint8_t> &o, std::uint32_t v) {
    o.push_back(v >> 24); o.push_back(v >> 16); o.push_back(v >> 8); o.push_back(v);
}
void chunk(std::vector<std::uint8_t> &o, const char *type, const std::vector<std::uint8_t> &data) {
    be32(o, static_cast<std::uint32_t>(data.size()));
    const std::size_t start = o.size();
    o.insert(o.end(), type, type + 4);
    o.insert(o.end(), data.begin(), data.end());
    be32(o, crc(&o[start], o.size() - start) ^ 0xFFFFFFFFu);
}
bool write_png(const std::string &path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t> &rgba) {
    crc_init();
    std::vector<std::uint8_t> raw;
    raw.reserve(static_cast<std::size_t>(h) * (w * 4 + 1));
    for (std::uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t c = rgba[static_cast<std::size_t>(y) * w + x];
            raw.push_back(c & 0xFF); raw.push_back((c >> 8) & 0xFF); raw.push_back((c >> 16) & 0xFF); raw.push_back(c >> 24);
        }
    }
    std::vector<std::uint8_t> z = {0x78, 0x01};
    std::uint32_t a = 1, b = 0;
    for (std::uint8_t v : raw) { a = (a + v) % 65521; b = (b + a) % 65521; }
    for (std::size_t off = 0; off < raw.size() || off == 0; off += 65535) {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - off);
        const bool last = off + n >= raw.size();
        z.push_back(last ? 1 : 0);
        z.push_back(n & 0xFF); z.push_back(n >> 8); z.push_back(~n & 0xFF); z.push_back((~n >> 8) & 0xFF);
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(off), raw.begin() + static_cast<std::ptrdiff_t>(off + n));
        if (last) break;
    }
    be32(z, (b << 16) | a);
    std::vector<std::uint8_t> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<std::uint8_t> ihdr;
    be32(ihdr, w); be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});
    chunk(out, "IHDR", ihdr);
    chunk(out, "IDAT", z);
    chunk(out, "IEND", {});
    std::FILE *f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fwrite(out.data(), 1, out.size(), f);
    std::fclose(f);
    return true;
}

// alfa do PS2: 0x80 = opaco
std::uint32_t alpha8(std::uint32_t a) { return a >= 0x80 ? 255u : a * 2u; }
std::uint32_t from32(std::uint32_t c) { return (c & 0x00FFFFFFu) | (alpha8(c >> 24) << 24); }
std::uint32_t from16(std::uint32_t c) {
    const std::uint32_t r = (c & 31) << 3, g = ((c >> 5) & 31) << 3, b = ((c >> 10) & 31) << 3;
    return r | (g << 8) | (b << 16) | ((c & 0x8000u) ? 0xFF000000u : 0u);
}

std::uint32_t pixel(const Upload &u, std::uint32_t x, std::uint32_t y) {
    const std::size_t i = static_cast<std::size_t>(y) * u.w + x;
    switch (u.bpp) {
    case 32: { std::uint32_t v; std::memcpy(&v, &u.data[i * 4], 4); return v; }
    case 24: return u.data[i * 3] | (u.data[i * 3 + 1] << 8) | (u.data[i * 3 + 2] << 16) | 0x80000000u;
    case 16: return u.data[i * 2] | (u.data[i * 2 + 1] << 8);
    case 8: return u.data[i];
    case 4: return (u.data[i / 2] >> ((i & 1) * 4)) & 15u;
    default: return 0;
    }
}

const char *psm_name(std::uint32_t psm) {
    switch (psm) {
    case PSMCT32: return "ct32";
    case PSMCT24: return "ct24";
    case PSMCT16: return "ct16";
    case PSMCT16S: return "ct16s";
    case PSMT8: return "t8";
    case PSMT4: return "t4";
    default: return "x";
    }
}

}  // namespace

bool save_png(const std::string &path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t> &rgba) { return write_png(path, w, h, rgba); }

bool enabled() {
    init();
    return g_on;
}

void upload_begin(std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm, std::uint32_t dsax, std::uint32_t dsay, std::uint32_t w, std::uint32_t h) {
    g_current = nullptr;
    if (!enabled()) return;
    const std::uint32_t bpp = bits_per_pixel(dpsm);
    if (!bpp || !w || !h) return;
    Upload &u = g_uploads[dbp | (static_cast<std::uint64_t>(dpsm) << 32)];
    u = Upload{};
    u.dbw = dbw; u.dpsm = dpsm; u.x = dsax; u.y = dsay; u.w = w; u.h = h; u.bpp = bpp;
    u.serial = ++g_serial;
    g_expected = (static_cast<std::size_t>(w) * h * bpp + 7) / 8;
    u.data.reserve(g_expected);
    g_current = &u;
}

void upload_data(const std::uint8_t *data, std::size_t bytes) {
    if (!g_current) return;
    Upload &u = *g_current;
    const std::size_t take = std::min(bytes, g_expected - u.data.size());
    u.data.insert(u.data.end(), data, data + take);
    if (u.data.size() >= g_expected) {
        u.complete = true;
        u.hash = fnv(u.data.data(), u.data.size(), fnv(reinterpret_cast<const std::uint8_t *>(&u.w), 4, fnv(reinterpret_cast<const std::uint8_t *>(&u.dpsm), 4)));
        g_current = nullptr;
    }
}

void on_draw(std::uint64_t tex0) {
    if (!enabled()) return;
    const std::uint32_t tbp = static_cast<std::uint32_t>(tex0) & 0x3FFFu;
    const std::uint32_t psm = static_cast<std::uint32_t>(tex0 >> 20) & 0x3Fu;
    const std::uint32_t tw = 1u << std::min<std::uint32_t>(static_cast<std::uint32_t>(tex0 >> 26) & 0xFu, 10u);
    const std::uint32_t th = 1u << std::min<std::uint32_t>(static_cast<std::uint32_t>(tex0 >> 30) & 0xFu, 10u);
    const std::uint32_t cbp = static_cast<std::uint32_t>(tex0 >> 37) & 0x3FFFu;
    const std::uint32_t cpsm = static_cast<std::uint32_t>(tex0 >> 51) & 0xFu;
    const std::uint32_t csm = static_cast<std::uint32_t>(tex0 >> 55) & 1u;
    const std::uint32_t csa = static_cast<std::uint32_t>(tex0 >> 56) & 0x1Fu;
    const auto it = g_uploads.find(tbp | (static_cast<std::uint64_t>(psm) << 32));
    if (it == g_uploads.end() || !it->second.complete || it->second.x || it->second.y) return;
    const Upload &u = it->second;
    const bool indexed = psm == PSMT8 || psm == PSMT4;
    const Upload *clut = nullptr;
    if (indexed) {
        const auto ct = g_uploads.find(cbp | (static_cast<std::uint64_t>(cpsm) << 32));
        if (ct == g_uploads.end() || !ct->second.complete) return;
        clut = &ct->second;
        if (csm != 0) return;  // CSM2 (paleta em linha) ainda nao
    }
    const std::uint64_t key = fnv(reinterpret_cast<const std::uint8_t *>(&tex0), 8, u.serial * 1000003ull + (clut ? clut->serial : 0));
    if (!g_seen.insert(key).second) return;
    const std::uint32_t w = std::min(tw, u.w), h = std::min(th, u.h);
    if (!w || !h) return;
    // paleta: 256 cores (T8, ordem CSM1 com as trocas 8..15 <-> 16..23 em cada bloco de 32) ou 16 cores (T4, a partir de CSA*16)
    std::array<std::uint32_t, 256> pal{};
    std::uint64_t clut_hash = 0;
    if (clut) {
        const std::uint32_t n = psm == PSMT8 ? 256u : 16u;
        const std::uint32_t entries = clut->w * clut->h;
        std::vector<std::uint32_t> lin(entries);
        for (std::uint32_t i = 0; i < entries; ++i) lin[i] = pixel(*clut, i % clut->w, i / clut->w);
        for (std::uint32_t i = 0; i < n; ++i) {
            std::uint32_t src = i;
            if (n == 256) {
                const std::uint32_t k = i & 31u;
                if (k >= 8 && k < 16) src = i + 8;
                else if (k >= 16 && k < 24) src = i - 8;
            } else {
                src = i + (cpsm == PSMCT32 ? (csa & 15u) * 16u : csa * 16u);
            }
            const std::uint32_t c = src < entries ? lin[src] : 0;
            pal[i] = cpsm == PSMCT32 ? from32(c) : from16(c);
        }
        clut_hash = fnv(reinterpret_cast<const std::uint8_t *>(pal.data()), n * 4);
    }
    std::vector<std::uint32_t> rgba(static_cast<std::size_t>(w) * h);
    for (std::uint32_t y = 0; y < h; ++y)
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t v = pixel(u, x, y);
            std::uint32_t c;
            if (indexed) c = pal[v & (psm == PSMT8 ? 255u : 15u)];
            else if (u.bpp == 16) c = from16(v);
            else c = from32(v);
            rgba[static_cast<std::size_t>(y) * w + x] = c;
        }
    char name[128];
    std::snprintf(name, sizeof name, "%016llx_%08x_%ux%u_%s.png", static_cast<unsigned long long>(u.hash), static_cast<unsigned>(clut_hash & 0xFFFFFFFFu), w, h, psm_name(psm));
    if (!g_written.insert(name).second) return;
    const std::string path = g_dir + "/" + name;
    if (!std::filesystem::exists(path)) write_png(path, w, h, rgba);
    ++g_count;
    if (g_index) {
        std::fprintf(g_index, "%s\ttbp %04x\tpsm %s\ttex %ux%u\tenvio %ux%u\tcbp %04x\tcsa %u\n", name, tbp, psm_name(psm), tw, th, u.w, u.h, cbp, csa);
        std::fflush(g_index);
    }
    if ((g_count & 63u) == 1u) std::fprintf(stderr, "[pn-tex] %llu texturas gravadas\n", static_cast<unsigned long long>(g_count));
}

}  // namespace pn_tex
