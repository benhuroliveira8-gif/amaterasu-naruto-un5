#include "pn_arco.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "ps2/memory.hpp"
#include "ps2/system.hpp"

// Formato (little-endian): "PNARCO1\0", u32 versao (assinatura do conteudo), u32 setor-base do CVM, e registros:
//   u32 tipo, u32 tamanho, dados[tamanho]
//   1 ARQUIVO: char nome[32] (entrada da pasta do CVM, maiusculas), u32 tamanho original solto, u32 solto novo, gzip...
//  10 JUTSUS: {personagem, golpe de carga, golpe que toma o lugar} (so no capitulo)
//   8 ARQUIVO DO CAPITULO: igual ao 1, mas so vale enquanto chapter_files(true)
//   9 TROCA DO CAPITULO: igual ao 3, idem
//   2 BLOCO:   u32 endereco, bytes... (regiao livre da memoria)
//   4 IMAGEM:  u32 tamanho do padrao, padrao, i32 distancia ate o destino, bytes (acha o padrao na memoria e escreve perto dele)
//   5 IMAGEM DE CENA: char nome[24], u16 largura, u16 altura, gzip{paleta RGBA de 256, pontos}
//   6 ROTEIRO: gzip{texto, uma ordem por linha}   7 SOM: char nome[24], u32 taxa, canais, amostras, repeticao, IMA ADPCM
//   3 TROCA:   n x {u32 endereco, u32 valor antigo, u32 valor novo}  (so troca se o antigo estiver la)
char *pn_inflate(const char *data, int size, int *out);  // stb_image, em gs/pn_texhash.cpp

namespace pn_arco {
namespace {

struct File {
    std::string name;
    std::uint32_t old_loose = 0, new_loose = 0, sector = 0;  // setor relativo ao CVM
    bool chapter = false;  // so vale durante o capitulo extra
    std::vector<std::uint8_t> data;
    std::vector<std::uint32_t> entries, sizes;  // enderecos achados na memoria do jogo
};
struct Block { std::uint32_t address; std::vector<std::uint8_t> data; };
struct Paint { std::vector<std::uint8_t> pattern, data; std::int32_t distance = 0; std::uint32_t at = 0; };
struct Swap { std::uint32_t address, before, after; };

std::vector<File> g_files;
std::vector<Block> g_blocks;
std::vector<Swap> g_swaps, g_chapter_swaps;
std::atomic<bool> g_chapter{false};
struct Jutsu { std::uint32_t who, from, to; };  // registro 10: golpe de carga do jogo -> sequencia propria
std::vector<Jutsu> g_jutsus;
struct Rush { std::uint32_t who, move, from, to, speed; };  // registro 11: trecho do jutsu em que o corpo avanca
std::vector<Rush> g_rushes;
struct Raw { std::uint32_t sector; std::vector<std::uint8_t> data; };  // registro 12: dados soltos num setor fixo (bancos de voz)
std::vector<Raw> g_raw;
std::vector<Paint> g_paints;
struct Extra { std::string name; std::vector<std::uint8_t> data; };
std::vector<std::uint8_t> g_script_gz;
std::vector<Extra> g_images, g_sounds;
std::uint32_t g_version = 0, g_base = 0;
std::uint64_t g_ticks = 0;
bool g_active = false, g_said = false;

constexpr std::uint32_t kVirtual = 840000;  // relativo ao CVM: depois do fim do DVD, e abaixo de 2 GB em bytes
constexpr std::uint32_t kStamp = 0x00068000;    // (abaixo de 0x80000 fica a pilha das interrupcoes, nao usar) onde fica a assinatura: diz se os blocos ja estao na memoria

std::vector<std::uint8_t> inflate(const std::uint8_t *p, std::size_t size) {  // gzip sem nome nem extras (cabecalho de 10 bytes)
    if (size < 18 || p[0] != 0x1F || p[1] != 0x8B || p[3] != 0) return {};
    int n = 0;
    char *t = pn_inflate(reinterpret_cast<const char *>(p) + 10, static_cast<int>(size) - 18, &n);
    if (!t) return {};
    std::vector<std::uint8_t> out(t, t + n);
    std::free(t);
    return out;
}
std::uint32_t word(const std::uint8_t *p) { std::uint32_t v; std::memcpy(&v, p, 4); return v; }
std::uint32_t get(std::uint32_t a) { return word(ps2::g_ram + a); }
void put(std::uint32_t a, std::uint32_t v) { std::memcpy(ps2::g_ram + a, &v, 4); }

std::string lower(std::string s) {
    for (char &c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool name_at(std::uint32_t a, const std::string &n) { return std::memcmp(ps2::g_ram + a, n.c_str(), n.size() + 1) == 0; }

// A pasta do CVM fica na memoria como {tamanho, 0, setor, u16, nome}; a lista de tamanhos soltos como {..., nome[32], tamanho}.
void find(File &f) {
    f.entries.clear();
    f.sizes.clear();
    const std::string low = lower(f.name);
    const std::uint8_t *ram = ps2::g_ram, *end = ram + ps2::kRamSize - 64;
    for (const std::uint8_t *p = ram + 0x00928000; p < end; ++p) {
        p = static_cast<const std::uint8_t *>(std::memchr(p, f.name[0], static_cast<std::size_t>(end - p)));  // comeca por algarismo: igual nos dois
        if (!p) break;
        const auto a = static_cast<std::uint32_t>(p - ram);
        if (name_at(a, f.name) && a % 4 == 2 && get(a - 10) == 0) f.entries.push_back(a);
        else if (name_at(a, low) && a % 4 == 0 && get(a + 32) == f.old_loose) f.sizes.push_back(a);
    }
}

// Imagem do jogo carregada na memoria: procura um trecho dela e pinta as linhas novas ao lado.
void paint(Paint &p, bool search) {
    const std::uint8_t *ram = ps2::g_ram;
    const std::size_t n = p.pattern.size();
    auto here = [&](std::uint32_t a) { return a && std::memcmp(ram + a, p.pattern.data(), n) == 0; };
    if (!here(p.at)) {
        p.at = 0;
        if (!search) return;
        for (std::uint32_t a = 0x00928000; a + n < ps2::kRamSize; a += 4)
            if (word(ram + a) == word(p.pattern.data()) && here(a)) { p.at = a; break; }
        if (!p.at) return;
    }
    const std::int64_t to = static_cast<std::int64_t>(p.at) + p.distance;
    if (to < 0x00100000 || to + static_cast<std::int64_t>(p.data.size()) > ps2::kRamSize) return;
    std::memcpy(ps2::g_ram + to, p.data.data(), p.data.size());
}

bool valid(const File &f) {
    if (f.entries.empty() || f.sizes.empty()) return false;
    const std::string low = lower(f.name);
    for (std::uint32_t a : f.entries) if (!name_at(a, f.name)) return false;
    for (std::uint32_t a : f.sizes) if (!name_at(a, low)) return false;
    return true;
}

}

bool active() { return g_active; }
void chapter_files(bool on) { g_chapter = on; }
bool has_chapter_files() {
    for (const File &f : g_files) if (f.chapter) return true;
    return false;
}

// Ordem de luta do jogo: [0x617d00] aponta para o objeto; ha a ordem (+0x4C) e a copia em uso (+0xC8).
// Lutador: {numero, cor, controle, tecnica x3, ?, ajudante, ?, extras}, 0x28 bytes; o cenario vem logo depois do segundo.
bool order(unsigned player, unsigned helper, unsigned enemy, unsigned enemy_helper, unsigned stage) {
    const std::uint32_t s = get(0x617d00);
    if (s < 0x00928000 || s > ps2::kRamSize - 0x200) return false;
    for (const std::uint32_t at : {s + 0x4C, s + 0xC8}) {
        put(at, player);
        put(at + 0x1C, helper);
        for (unsigned side = 0; side < 2; ++side) {  // tecnicas proprias: 2n e 2n+1; supremo pela tabela do jogo
            const std::uint32_t who = side ? enemy : player, f = at + side * 0x28;
            std::uint16_t supreme;
            std::memcpy(&supreme, ps2::g_ram + 0x5b75e0 + 2 * who, 2);
            put(f + 0x0C, 2 * who);
            put(f + 0x10, 2 * who + 1);
            put(f + 0x14, supreme);
        }
        put(at + 0x28, enemy);
        put(at + 0x28 + 0x1C, enemy_helper);
        if (std::getenv("PN_PARADO")) put(at + 0x30, 0);  // teste: o inimigo e o controle 2 (fica parado)
        ps2::g_ram[at + 0x4C] = static_cast<std::uint8_t>(stage);
    }
    return true;
}

std::uint32_t version() { return g_version; }

std::string chapter_script() {
    const auto t = inflate(g_script_gz.data(), g_script_gz.size());
    return std::string(t.begin(), t.end());
}

bool sound(const std::string &name, Sound &out) {
    for (const Extra &e : g_sounds) if (e.name == name) {
        const std::uint8_t *p = e.data.data();
        out = {word(p), word(p + 4), word(p + 8), word(p + 12), p + 16};
        return (out.channels == 1 || out.channels == 2) && out.samples < 1u << 24 && (static_cast<std::size_t>(out.samples) * out.channels + 1) / 2 <= e.data.size() - 16;
    }
    return false;
}

bool image(const std::string &name, int &width, int &height, std::vector<std::uint8_t> &rgba) {
    for (const Extra &e : g_images) if (e.name == name) {
        width = e.data[0] | e.data[1] << 8;
        height = e.data[2] | e.data[3] << 8;
        const auto raw = inflate(e.data.data() + 4, e.data.size() - 4);
        const std::size_t n = static_cast<std::size_t>(width) * static_cast<std::size_t>(height);
        if (n == 0 || raw.size() != 1024 + n) return false;
        rgba.resize(4 * n);
        for (std::size_t i = 0; i < n; ++i) std::memcpy(&rgba[4 * i], &raw[4 * raw[1024 + i]], 4);
        return true;
    }
    return false;
}

bool load(const std::string &path) {
    std::FILE *f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    std::vector<std::uint8_t> raw;
    std::uint8_t part[65536];
    for (std::size_t n; (n = std::fread(part, 1, sizeof part, f)) > 0;) raw.insert(raw.end(), part, part + n);
    std::fclose(f);
    if (raw.size() < 16 || std::memcmp(raw.data(), "PNARCO1", 8) != 0) return false;
    g_files.clear(); g_blocks.clear(); g_swaps.clear(); g_chapter_swaps.clear(); g_paints.clear(); g_jutsus.clear(); g_rushes.clear(); g_raw.clear();
    g_script_gz.clear(); g_images.clear(); g_sounds.clear();
    g_version = word(&raw[8]);
    g_base = word(&raw[12]);
    std::uint32_t next = kVirtual;
    std::size_t at = 16;
    while (at + 8 <= raw.size()) {
        const std::uint32_t kind = word(&raw[at]), size = word(&raw[at + 4]);
        at += 8;
        if (size > raw.size() - at) return false;
        const std::uint8_t *p = raw.data() + at;
        if ((kind == 1 || kind == 8) && size > 40) {
            File file;
            file.chapter = kind == 8;
            file.name.assign(reinterpret_cast<const char *>(p), strnlen(reinterpret_cast<const char *>(p), 31));
            if (file.name.empty()) return false;
            file.old_loose = word(p + 32);
            file.new_loose = word(p + 36);
            file.data.assign(p + 40, p + size);
            file.sector = next;
            next += static_cast<std::uint32_t>((file.data.size() + 2047) / 2048) + 1;
            g_files.push_back(std::move(file));
        } else if (kind == 2 && size > 4) {
            const std::uint32_t a = word(p);
            if (a < 0x00010000 || a > ps2::kRamSize - size) return false;
            g_blocks.push_back({a, std::vector<std::uint8_t>(p + 4, p + size)});
        } else if (kind == 4 && size > 12) {
            const std::uint32_t n = word(p);
            if (n < 16 || n > size - 12) return false;
            Paint paint;
            paint.pattern.assign(p + 4, p + 4 + n);
            paint.distance = static_cast<std::int32_t>(word(p + 4 + n));
            paint.data.assign(p + 8 + n, p + size);
            g_paints.push_back(std::move(paint));
        } else if (kind == 6) {
            g_script_gz.assign(p, p + size);
        } else if ((kind == 5 && size > 28) || (kind == 7 && size > 40)) {
            Extra e;
            e.name.assign(reinterpret_cast<const char *>(p), strnlen(reinterpret_cast<const char *>(p), 24));
            e.data.assign(p + 24, p + size);
            (kind == 5 ? g_images : g_sounds).push_back(std::move(e));
        } else if (kind == 10) {
            for (std::uint32_t i = 0; i + 12 <= size; i += 12) g_jutsus.push_back({word(p + i), word(p + i + 4), word(p + i + 8)});
        } else if (kind == 12 && size > 4) {
            g_raw.push_back({word(p), std::vector<std::uint8_t>(p + 4, p + size)});
        } else if (kind == 11) {
            for (std::uint32_t i = 0; i + 20 <= size; i += 20) g_rushes.push_back({word(p + i), word(p + i + 4), word(p + i + 8), word(p + i + 12), word(p + i + 16)});
        } else if (kind == 3 || kind == 9) {
            for (std::uint32_t i = 0; i + 12 <= size; i += 12) {
                if (word(p + i) > ps2::kRamSize - 4) return false;
                (kind == 9 ? g_chapter_swaps : g_swaps).push_back({word(p + i), word(p + i + 4), word(p + i + 8)});
            }
        }
        at += size;
    }
    g_active = true;
    std::fprintf(stderr, "[arco] %zu arquivos, %zu blocos, %zu trocas\n", g_files.size(), g_blocks.size(), g_swaps.size());
    return true;
}

// O golpe de carga (0 ou 3) comeca igual ao do jogo; no quadro seguinte o lutador passa para a sequencia propria,
// que e um golpe comum da copia dele na memoria: assim nao entra a cena de camera do UN5.
void jutsus() {
    static unsigned wait[2] = {0, 0};  // a pausa do comeco so se solta se o golpe do jogo tiver corrido um pouco
    static const unsigned kWait = std::getenv("PN_ESPERA") ? static_cast<unsigned>(std::atoi(std::getenv("PN_ESPERA"))) : 8;
    for (const std::uint32_t at : {0x8ed410u, 0x8ed40cu}) {
        const std::uint32_t o = get(at);
        if (o < 0x00928000 || o > ps2::kRamSize - 0x2000) continue;
        std::uint16_t who, now;
        std::memcpy(&who, ps2::g_ram + o + 0x68, 2);
        std::memcpy(&now, ps2::g_ram + o + 0xA3C, 2);
        const std::uint32_t frame = get(o + 0xB90) >> 16, foe = get(at == 0x8ed410u ? 0x8ed40cu : 0x8ed410u);
        for (const Rush &r : g_rushes) {
            if (r.who != who || r.move != now || frame < r.from || frame >= r.to || foe < 0x00928000 || foe > ps2::kRamSize - 0x2000) continue;
            float x, e;
            std::memcpy(&x, ps2::g_ram + o + 0x30, 4);
            std::memcpy(&e, ps2::g_ram + foe + 0x30, 4);
            const float step = static_cast<float>(r.speed) / 12.0f;
            if (e - x > 45.0f) x += step; else if (x - e > 45.0f) x -= step;  // para ao encostar
            std::memcpy(ps2::g_ram + o + 0x30, &x, 4);
            break;
        }
        unsigned &w = wait[at == 0x8ed410u ? 0 : 1];
        // Supremo do UN5 (golpes 4 a 7): a cena mostraria outro personagem; sai o jutsu do Heroes 3 no lugar.
        const std::uint16_t real = now;
        if (now >= 4 && now <= 7) now = (now & 1) != 0 ? 3 : 0;
        const bool any = std::any_of(g_jutsus.begin(), g_jutsus.end(), [&](const Jutsu &j) { return j.who == who && j.from == now; });
        w = any ? w + 1 : 0;
        if (w < kWait) continue;
        for (const Jutsu &j : g_jutsus) {
            if (j.who != who || j.from != now) continue;
            const std::uint32_t moves = get(o + 0xBC), move = moves + 84 * j.to;
            if (moves < 0x00928000 || move > ps2::kRamSize - 84) break;
            const std::uint32_t steps = get(move + 80);
            if (steps < 0x00928000 || steps > ps2::kRamSize - 76 || get(o + 0xA4C) != moves + 84 * real) break;
            const auto to = static_cast<std::uint16_t>(j.to);
            std::memcpy(ps2::g_ram + o + 0xA3C, &to, 2);
            std::memcpy(ps2::g_ram + o + 0x190, &to, 2);
            put(o + 0xA30, move);
            put(o + 0xA4C, move);
            put(o + 0xA50, steps + 0x1C);
            if (std::getenv("PN_JUTSU_LOG")) std::fprintf(stderr, "[jutsu] %u: %u -> %u\n", who, j.from, j.to);
            break;
        }
    }
}

// Teste (PN_HEAP): segue a lista de blocos do alocador do jogo e diz onde ela quebrou.
void check_heap() {
    static const bool on = std::getenv("PN_HEAP") != nullptr;
    static bool said = false;
    if (!on || said) return;
    std::uint32_t h = 0x928910;
    for (int n = 0; n < 400000; ++n) {
        const std::uint32_t next = get(h + 4);
        if (next == 0) return;
        if (next <= h || next > ps2::kRamSize - 16 || get(next) != h) {
            said = true;
            std::fprintf(stderr, "[heap] quadro %u bloco %08X tam %X -> %08X (volta %08X)\n", g_ticks, h, get(h + 8), next, next < ps2::kRamSize - 16 ? get(next) : 0);
            const std::uint32_t from = h - 256, to = next > h && next < h + 0x20000 ? next + 128 : h + 256;
            for (std::uint32_t a = from; a < to; a += 16) if (a < h + 192 || a + 256 > to) std::fprintf(stderr, "[heap] %08X: %08X %08X %08X %08X\n", a, get(a), get(a + 4), get(a + 8), get(a + 12));
            return;
        }
        h = next;
    }
}

void on_vblank() {
    if (!g_active) return;
    check_heap();
    if (const char *t = std::getenv("PN_LUTA")) {  // teste: jogador,ajudante,inimigo,ajudante,cenario
        unsigned v[5];
        if (std::sscanf(t, "%u,%u,%u,%u,%u", v, v + 1, v + 2, v + 3, v + 4) == 5) order(v[0], v[1], v[2], v[3], v[4]);
    }
    ++g_ticks;
    if (get(kStamp) != g_version) {
        for (const Block &b : g_blocks) std::memcpy(ps2::g_ram + b.address, b.data.data(), b.data.size());
        put(kStamp, g_version);
    }
    // Ponto salvo feito com um arco.pn anterior: a marca bate, mas falta um bloco novo.
    for (const Block &b : g_blocks) if (std::memcmp(ps2::g_ram + b.address, b.data.data(), std::min<std::size_t>(64, b.data.size())) != 0) std::memcpy(ps2::g_ram + b.address, b.data.data(), b.data.size());
    for (const Swap &s : g_swaps) if (get(s.address) == s.before) put(s.address, s.after);
    static const bool test = std::getenv("PN_NARUTO") != nullptr;
    const bool chapter = g_chapter.load() || test;
    if (chapter) for (const Swap &s : g_chapter_swaps) if (get(s.address) == s.before) put(s.address, s.after);
    if (chapter) jutsus();
    static const bool trace = std::getenv("PN_JUTSU_LOG") != nullptr;  // teste
    if (trace) { const std::uint32_t o = get(0x8ed410); static std::uint32_t last[3]; if (o > 0x00928000 && o < ps2::kRamSize - 0x2000) { const std::uint32_t v[3] = {get(o + 0xA3C) & 0xFFFF, get(o + 0xA50), get(o + 0xB8C)}; if (std::memcmp(v, last, 12) != 0) { std::memcpy(last, v, 12); std::fprintf(stderr, "[etapa] %u golpe %u etapa %08X anim %u q %08X\n", g_ticks, v[0], v[1], v[2] & 0xFFFF, get(o + 0xB90)); } } }
    static const char *const ice = std::getenv("PN_GELO");  // teste: o inimigo fica parado ate levar o golpe
    if (ice) {
        static std::vector<std::uint8_t> copy;
        static bool free_now = false;
        const std::uint32_t e = get(0x8ed40c), a = get(0x8ed410);
        if (!free_now && e > 0x00928000 && a > 0x00928000 && e < ps2::kRamSize - 0x2000) {
            if (copy.empty()) {
                float x; std::memcpy(&x, ps2::g_ram + a + 0x30, 4); x += static_cast<float>(std::atof(ice)); std::memcpy(ps2::g_ram + e + 0x30, &x, 4);
                copy.assign(ps2::g_ram + e, ps2::g_ram + e + 0xE00);
            } else if (std::memcmp(ps2::g_ram + e + 0x6C, &copy[0x6C], 4) != 0 || (((get(a + 0xA3C) & 0xFFFF) == 8 || (get(a + 0xA3C) & 0xFFFF) == 9) && (get(a + 0xB90) >> 16) > 8)) free_now = true;
            else std::memcpy(ps2::g_ram + e, copy.data(), copy.size());
        }
    }
    for (Paint &p : g_paints) paint(p, g_ticks % 50 == 2);
    // A procura le a memoria toda: so de 25 em 25 quadros, e so enquanto falta algum.
    bool ok = true;
    for (File &f : g_files) {
        if (f.chapter && !chapter) continue;
        if (!valid(f)) {
            if (g_ticks % 25 != 1) { ok = false; continue; }
            find(f);
            if (!valid(f)) { ok = false; continue; }
        }
        for (std::uint32_t a : f.entries) {
            put(a - 14, static_cast<std::uint32_t>(f.data.size()));
            std::memcpy(ps2::g_ram + a - 6, &f.sector, 4);
        }
        for (std::uint32_t a : f.sizes) put(a + 32, f.new_loose);
    }
    if (ok && !g_said) { g_said = true; std::fprintf(stderr, "[arco] aplicado no quadro %llu\n", static_cast<unsigned long long>(ps2::frame_count())); }
}

// Bancos de voz do capitulo: tomam, so na leitura, o lugar de bancos que o capitulo nao usa.
void overlay(std::uint32_t sector, std::uint32_t count, void *out) {
    static const bool test = std::getenv("PN_NARUTO") != nullptr;
    if (!g_active || (!g_chapter.load() && !test)) return;
    for (const Raw &r : g_raw)
        for (std::uint32_t i = 0; i < count; ++i) {
            if (sector + i < r.sector) continue;
            const std::size_t from = static_cast<std::size_t>(sector + i - r.sector) * 2048;
            if (from < r.data.size()) std::memcpy(static_cast<std::uint8_t *>(out) + static_cast<std::size_t>(i) * 2048, r.data.data() + from, std::min<std::size_t>(2048, r.data.size() - from));
        }
}

bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    if (!g_active || sector < g_base + kVirtual) return false;
    const std::uint32_t s = sector - g_base;
    auto *to = static_cast<std::uint8_t *>(out);
    std::memset(to, 0, static_cast<std::size_t>(count) * 2048);
    for (const File &f : g_files) {
        const std::uint32_t n = static_cast<std::uint32_t>((f.data.size() + 2047) / 2048);
        for (std::uint32_t i = 0; i < count; ++i) {
            if (s + i < f.sector || s + i >= f.sector + n) continue;
            const std::size_t from = static_cast<std::size_t>(s + i - f.sector) * 2048;
            std::memcpy(to + static_cast<std::size_t>(i) * 2048, f.data.data() + from, std::min<std::size_t>(2048, f.data.size() - from));
        }
    }
    return true;
}

}
