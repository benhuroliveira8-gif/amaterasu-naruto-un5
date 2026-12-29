// [Amaterasu] Traducao do texto do jogo.
// O arquivo de traducao tem linhas "impressao|texto": a impressao digital (FNV-1a de 64 bits) do texto original e a
// frase nova, em UTF-8. Assim o arquivo nao carrega o texto do jogo. "\n" quebra a linha.
// O jogo passa todo texto por strlen e strcpy antes de desenhar; e ali que a troca acontece (text_hook).
#include "ps2/traducao.hpp"

#include "ps2/generated.hpp"
#include "ps2/memory.hpp"
#include "gs/pn_texhash.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace ps2 {
void save_hook(Cpu &c);
void save_point_hook(Cpu &c);
void cloth_hook(Cpu &c);  // pn_roupa.cpp
namespace {

// Memoria do nucleo do PS2 que este motor nao usa: um rodizio de frases, lidas pelo jogo logo em seguida.
constexpr std::uint32_t kPool = 0x000E0000, kPoolSize = 0x18000;
constexpr std::size_t kLongest = 2048;

std::unordered_map<std::uint64_t, std::string> g_text;
std::unordered_set<std::uint64_t> g_seen;
std::vector<std::string> g_recent;  // ultimas frases inteiras, para nao anotar os pedacos que o jogo escreve letra a letra
std::string g_missing;
bool g_on = false;
std::uint32_t g_at = 0;

// UTF-8 -> Windows-1252, que e a codificacao das letras do jogo
std::string to_game(const std::string &in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        const auto b = static_cast<unsigned char>(in[i]);
        if (b == '\\' && i + 1 < in.size() && in[i + 1] == 'n') { out += '\n'; ++i; continue; }
        if (b < 0x80) { out += static_cast<char>(b); continue; }
        unsigned code = 0;
        int more = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : 1;
        code = b & (0x3F >> more);
        while (more-- && i + 1 < in.size()) code = code << 6 | (static_cast<unsigned char>(in[++i]) & 0x3F);
        if (code >= 0xA0 && code <= 0xFF) out += static_cast<char>(code);
        else if (code == 0x2026) out += "...";
        else if (code == 0x201C || code == 0x201D) out += '"';
        else if (code == 0x2018 || code == 0x2019) out += '\'';
        else if (code == 0x2013 || code == 0x2014) out += '-';
        else out += '?';
    }
    return out;
}

bool looks_like_text(const std::uint8_t *s, std::size_t n) {
    std::size_t letters = 0, spaces = 0, code = 0;
    for (std::size_t i = 0; i < n; ++i) {
        if (s[i] < 32 && s[i] != '\n') return false;
        letters += (s[i] | 32) >= 'a' && (s[i] | 32) <= 'z';
        spaces += s[i] == ' ';
        code += s[i] == '\\' || s[i] == ':' || s[i] == '.' || s[i] == '_' || s[i] == '/';
    }
    return n >= 3 && letters * 2 > n && (spaces || (!code && s[0] < 'a'));
}

// true se a frase (ignorando quebras de linha) e nova; guarda as ultimas 256
bool remember(const std::string &text) {
    std::string flat = text;
    std::replace(flat.begin(), flat.end(), '\n', ' ');
    for (const std::string &old : g_recent)
        if (old.compare(0, flat.size(), flat) == 0) return false;
    if (g_recent.size() >= 256) g_recent.erase(g_recent.begin());
    g_recent.push_back(std::move(flat));
    return true;
}

}

namespace traducao {

std::size_t load(const std::string &path) {
    g_text.clear();
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 18 || line[0] == '#' || line[16] != '|') continue;
        std::string text = to_game(line.substr(17));
        if (text.size() < kLongest) g_text[std::strtoull(line.substr(0, 16).c_str(), nullptr, 16)] = std::move(text);
    }
    return g_text.size();
}

void set_enabled(bool on) {
    g_on = on;
    pn_hd::set_words(on);
}
void collect_missing(const std::string &path) { g_missing = path; }

}

void text_hook(Cpu &c, int reg) {
    if (reg == 64) return save_hook(c);  // telas de salvar: ver pn_salvar.cpp
    if (reg == 65) return save_point_hook(c);
    if (reg == 66) return cloth_hook(c);
    static const bool from_environment = [] {  // testes sem janela
        const char *path = std::getenv("AMATERASU_TRADUCAO");
        if (path) g_on = traducao::load(path) > 0;
        if (const char *missing = std::getenv("AMATERASU_FALTANDO")) g_missing = missing, g_on = true;
        return path != nullptr;
    }();
    (void)from_environment;
    if (!g_on) return;
    // As cenas guardam as falas numa fila; o jogo mede cada uma (strlen) para achar a proxima. Ali vale o tamanho original.
    if (reg == 4 && c.r[31].w[0] == 0x007FAEA8) return;
    const std::uint32_t from = c.r[reg].w[0] & 0x1FFFFFFF;
    if (from < 0x00100000 || from >= kRamSize - kLongest) return;
    const std::uint8_t *s = g_ram + from;
    std::uint64_t hash = 0xCBF29CE484222325ull;
    std::size_t n = 0;
    for (; n < kLongest && s[n]; ++n) hash = (hash ^ s[n]) * 0x100000001B3ull;
    if (n == 0 || n == kLongest) return;
    const auto found = g_text.find(hash);
    if (found == g_text.end()) {
        if (!g_missing.empty() && g_seen.insert(hash).second && looks_like_text(s, n) &&
            remember(std::string(reinterpret_cast<const char *>(s), n))) {
            std::ofstream out(g_missing, std::ios::app | std::ios::binary);
            char key[24];
            std::snprintf(key, sizeof key, "%016llx|", static_cast<unsigned long long>(hash));
            std::string text(reinterpret_cast<const char *>(s), n);
            for (std::size_t i = 0; (i = text.find('\n', i)) != std::string::npos; i += 2) text.replace(i, 1, "\\n");
            out << key << text << "\n";
        }
        return;
    }
    if (!g_missing.empty() && g_seen.insert(hash).second) remember(found->second);
    // o jogo le de 16 em 16 bytes: comeca alinhado e termina com folga zerada
    const std::uint32_t need = (static_cast<std::uint32_t>(found->second.size()) + 1 + 31) & ~15u;
    if (g_at + need > kPoolSize) g_at = 0;
    std::memset(g_ram + kPool + g_at, 0, need);
    std::memcpy(g_ram + kPool + g_at, found->second.data(), found->second.size());
    c.r[reg].sd[0] = static_cast<std::int32_t>(kPool + g_at);
    g_at += need;
}

}
