#include "pn_h3texto.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>
#include <vector>

namespace pn_h3texto {
namespace {

using Bytes = std::vector<std::uint8_t>;
std::unordered_map<std::uint64_t, std::string> g_text;

std::uint32_t le(const std::uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<std::uint32_t>(p[3]) << 24; }
void put(Bytes &b, std::uint32_t v) { for (int i = 0; i < 4; ++i) b.push_back(static_cast<std::uint8_t>(v >> (8 * i))); }
std::uint64_t be(const std::uint8_t *p, int n) { std::uint64_t v = 0; while (n--) v = v << 8 | *p++; return v; }

std::uint64_t hash(const std::string &s) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const char c : s) h = (h ^ static_cast<std::uint8_t>(c)) * 0x100000001B3ull;
    return h;
}

struct Count { std::size_t done = 0, missing = 0; } g_count;
std::string swap(const std::string &s) {
    if (s.empty()) return s;
    const auto it = g_text.find(hash(s));
    if (it == g_text.end()) { ++g_count.missing; return s; }
    ++g_count.done;
    return it->second;
}

// ---------------- CPK (CRI) ----------------
bool unpack(const Bytes &in, Bytes &out) {  // CRILAYLA; devolve os dados como estao se nao forem comprimidos
    if (in.size() < 16 || std::memcmp(in.data(), "CRILAYLA", 8) != 0) { out = in; return true; }
    const std::uint32_t size = le(&in[8]), head = le(&in[12]);
    if (size > 64u << 20 || static_cast<std::size_t>(head) + 16 + 0x100 > in.size()) return false;
    out.assign(size + 0x100, 0);
    std::memcpy(out.data(), &in[head + 16], 0x100);
    std::size_t at = head + 16;  // le de tras para a frente
    std::uint32_t pool = 0;
    int left = 0;
    auto bits = [&](int n) {
        std::uint32_t v = 0;
        while (n > 0) {
            if (!left) { if (at <= 16) return v << n; pool = in[--at]; left = 8; }
            const int k = std::min(n, left);
            v = v << k | (pool >> (left - k) & ((1u << k) - 1));
            left -= k; n -= k;
        }
        return v;
    };
    static const int kSteps[] = {2, 3, 5, 8};
    std::size_t end = out.size(), done = 0;
    while (done < size) {
        if (bits(1)) {
            const std::size_t from = end - 1 - done + bits(13) + 3;
            std::size_t n = 3;
            int step = 0;
            for (;;) {
                const std::uint32_t v = bits(kSteps[step]);
                n += v;
                if (v != (1u << kSteps[step]) - 1) break;
                if (step < 3) ++step;
            }
            for (std::size_t i = 0; i < n && done < size; ++i, ++done) {
                if (from - i >= out.size()) return false;
                out[end - 1 - done] = out[from - i];
            }
        } else out[end - 1 - done++] = static_cast<std::uint8_t>(bits(8));
    }
    return true;
}

struct Row { std::string dir, name; std::uint64_t offset = 0; std::uint32_t size = 0, full = 0; std::uint64_t size_at = 0, full_at = 0, offset_at = 0; int offset_len = 8; };

// Tabela @UTF: devolve as linhas com a posicao de cada campo, para trocar no lugar
bool table(const Bytes &t, std::uint64_t base, std::uint64_t add, std::vector<Row> &rows) {
    if (t.size() < 32 || std::memcmp(t.data(), "@UTF", 4) != 0) return false;
    const std::uint8_t *d = t.data() + 8;
    const std::size_t n = t.size() - 8, first = be(d + 2, 2), strings = be(d + 4, 4), length = be(d + 18, 2), count = be(d + 20, 4), columns = be(d + 16, 2);
    auto text = [&](std::uint64_t o) { std::string s; for (std::size_t p = strings + static_cast<std::size_t>(o); p < n && d[p]; ++p) s += static_cast<char>(d[p]); return s; };
    static const int kLen[12] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 4, 8};
    struct Col { std::string name; int kind, type; std::size_t fixed; };
    std::vector<Col> cols;
    std::size_t p = 24;
    for (std::size_t i = 0; i < columns; ++i) {
        if (p + 5 > n) return false;
        Col c{text(be(d + p + 1, 4)), d[p] >> 4, d[p] & 15, 0};
        p += 5;
        if (c.type > 11) return false;
        if (c.kind == 3) { c.fixed = p; p += static_cast<std::size_t>(kLen[c.type]); }
        cols.push_back(std::move(c));
    }
    if (first + length * count > n) return false;
    for (std::size_t r = 0; r < count; ++r) {
        std::size_t q = first + r * length;
        Row row;
        for (const Col &c : cols) {
            const std::size_t at = c.kind == 5 ? q : c.fixed;
            if (c.kind == 5) q += static_cast<std::size_t>(kLen[c.type]);
            if (c.kind != 5 && c.kind != 3) continue;
            const std::uint64_t v = be(d + at, kLen[c.type]), where = base + 8 + at;
            if (c.name == "DirName") row.dir = text(v);
            else if (c.name == "FileName") row.name = text(v);
            else if (c.name == "FileOffset") { row.offset = v + add; row.offset_at = where; row.offset_len = kLen[c.type]; }
            else if (c.name == "FileSize") { row.size = static_cast<std::uint32_t>(v); row.size_at = where; }
            else if (c.name == "ExtractSize") { row.full = static_cast<std::uint32_t>(v); row.full_at = where; }
        }
        rows.push_back(std::move(row));
    }
    return true;
}
std::uint64_t header_value(const Bytes &t, const char *name) {
    std::vector<Row> none;
    const std::uint8_t *d = t.data() + 8;
    const std::size_t n = t.size() - 8, first = be(d + 2, 2), strings = be(d + 4, 4), columns = be(d + 16, 2);
    static const int kLen[12] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 4, 8};
    std::size_t p = 24, q = first;
    for (std::size_t i = 0; i < columns && p + 5 <= n; ++i) {
        const int kind = d[p] >> 4, type = d[p] & 15;
        const char *s = reinterpret_cast<const char *>(d + strings + be(d + p + 1, 4));
        p += 5;
        if (type > 11) return 0;
        const std::size_t at = kind == 3 ? p : q, len = static_cast<std::size_t>(kLen[type]);
        if (kind == 3) p += len; else if (kind == 5) q += len; else continue;
        if (std::strcmp(s, name) == 0) return be(d + at, kLen[type]);
    }
    return 0;
}

// ---------------- os arquivos de texto do jogo ----------------
std::vector<std::string> split(const std::uint8_t *p, const std::uint8_t *end, std::size_t n) {
    std::vector<std::string> r;
    while (r.size() < n && p < end) {
        const auto *z = static_cast<const std::uint8_t *>(std::memchr(p, 0, static_cast<std::size_t>(end - p)));
        if (!z) break;
        r.emplace_back(reinterpret_cast<const char *>(p), static_cast<std::size_t>(z - p));
        p = z + 1;
    }
    return r;
}
void add_text(Bytes &b, const std::string &s) { b.insert(b.end(), s.begin(), s.end()); b.push_back(0); }

// Falas de um bloco do roteiro: {16, soma das letras, 4n, n, inicio de cada texto, textos}, alinhado em 4
bool speech(const std::uint8_t *in, std::size_t size, Bytes &out) {
    if (size < 36) return false;
    out.assign(in, in + 36);
    std::size_t p = 36;
    for (std::uint32_t i = le(in + 32); i--;) {
        if (p + 16 > size || le(in + p) != 16) return false;
        const std::uint32_t letters = le(in + p + 4), n = le(in + p + 12);
        const std::size_t t = p + 16 + 4 * static_cast<std::size_t>(n);
        if (!n || n > 64 || t + letters + n > size) return false;
        std::vector<std::string> s = split(in + t, in + t + letters + n, n);
        if (s.size() != n) return false;
        std::uint32_t total = 0;
        for (auto &x : s) { x = swap(x); total += static_cast<std::uint32_t>(x.size()); }
        for (const std::uint32_t v : {16u, total, 4 * n, n, 0u}) put(out, v);
        for (std::uint32_t k = 0; k + 1 < n; ++k) put(out, static_cast<std::uint32_t>(s[k].size()) + 1);
        for (const auto &x : s) add_text(out, x);
        while (out.size() % 4) out.push_back(0);
        p = (t + letters + n + 3) & ~std::size_t{3};
    }
    return true;
}
bool script(const Bytes &list, const Bytes &pack, Bytes &list_out, Bytes &pack_out) {
    list_out = list;
    pack_out.clear();
    std::size_t p = 0;
    for (std::size_t e = 0; e + 28 <= list.size(); e += 28) {
        const std::size_t a = le(&list[e + 16]), b = le(&list[e + 20]), c = le(&list[e + 24]);
        if (p + a + b + c > pack.size()) return false;
        Bytes text;
        if (!speech(&pack[p + a], b, text)) text.assign(&pack[p + a], &pack[p + a] + b);
        pack_out.insert(pack_out.end(), pack.begin() + static_cast<std::ptrdiff_t>(p), pack.begin() + static_cast<std::ptrdiff_t>(p + a));
        pack_out.insert(pack_out.end(), text.begin(), text.end());
        pack_out.insert(pack_out.end(), pack.begin() + static_cast<std::ptrdiff_t>(p + a + b), pack.begin() + static_cast<std::ptrdiff_t>(p + a + b + c));
        for (int i = 0; i < 4; ++i) list_out[e + 20 + static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(text.size() >> (8 * i));
        p += a + b + c;
    }
    return true;
}
bool strings(const Bytes &in, Bytes &out) {  // text_e.bin: inicio de cada texto e os textos
    if (in.size() < 8) return false;
    const std::size_t n = le(in.data()) / 4;
    if (n < 2 || n * 4 > in.size()) return false;
    Bytes body;
    out.clear();
    for (std::size_t i = 0; i < n; ++i) {
        const std::uint32_t at = le(&in[4 * i]);
        if (at >= in.size()) return false;
        const auto s = split(&in[at], in.data() + in.size(), 1);
        if (s.empty()) return false;
        put(out, static_cast<std::uint32_t>(n * 4 + body.size()));
        add_text(body, swap(s[0]));
    }
    out.insert(out.end(), body.begin(), body.end());
    return true;
}
bool movie(const Bytes &in, Bytes &out) {  // legendas: {n, n x 84 bytes, textos}
    if (in.size() < 4) return false;
    const std::size_t n = le(in.data()), at = 4 + 84 * n;
    if (n > 500 || at > in.size()) return false;
    const auto s = split(&in[at], in.data() + in.size(), n);
    if (s.size() != n) return false;
    out.assign(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(at));
    for (const auto &x : s) add_text(out, swap(x));
    return true;
}
bool items(const Bytes &in, Bytes &out) {  // itens: {256, n, precos, inicios, nome e descricao}
    if (in.size() < 8) return false;
    const std::size_t n = le(&in[4]);
    for (const std::size_t at : {8 + 4 * n, 8 + 8 * n}) {
        const std::size_t t = at + 8 * n;
        if (n > 1000 || t >= in.size()) continue;
        auto s = split(&in[t], in.data() + in.size(), 2 * n + 1);
        if (s.size() != 2 * n || le(&in[at]) != 0) continue;
        bool same = true;
        for (std::size_t i = 1; i < s.size() && same; ++i) same = le(&in[at + 4 * i]) == s[i - 1].size() + 1;
        if (!same) continue;
        out.assign(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(at));
        for (auto &x : s) x = swap(x);
        put(out, 0);
        for (std::size_t i = 1; i < s.size(); ++i) put(out, static_cast<std::uint32_t>(s[i - 1].size()) + 1);
        for (const auto &x : s) add_text(out, x);
        return true;
    }
    return false;
}

bool find_cpk(const Read &read, std::uint64_t &at) {  // ISO 9660: /PSP_GAME/USRDIR/data.cpk
    std::uint8_t sector[2048];
    if (!read(16 * 2048, 2048, sector) || std::memcmp(sector + 1, "CD001", 5) != 0) return false;
    std::uint32_t lba = le(sector + 156 + 2), size = le(sector + 156 + 10);
    for (const char *want : {"PSP_GAME", "USRDIR", "DATA.CPK"}) {
        Bytes dir(std::min<std::uint32_t>(size, 1u << 20));
        if (!read(static_cast<std::uint64_t>(lba) * 2048, static_cast<std::uint32_t>(dir.size()), dir.data())) return false;
        bool found = false;
        for (std::size_t p = 0; p + 34 < dir.size() && !found;) {
            const std::size_t n = dir[p];
            if (!n) { p = (p / 2048 + 1) * 2048; continue; }
            std::string name(reinterpret_cast<const char *>(&dir[p + 33]), std::min<std::size_t>(dir[p + 32], dir.size() - p - 33));
            if (const auto k = name.find(';'); k != std::string::npos) name.resize(k);
            for (char &c : name) c = static_cast<char>(c >= 'a' && c <= 'z' ? c - 32 : c);
            if (name == want) { lba = le(&dir[p + 2]); size = le(&dir[p + 10]); found = true; }
            p += n;
        }
        if (!found) return false;
    }
    at = static_cast<std::uint64_t>(lba) * 2048;
    return true;
}
bool ends(const std::string &s, const char *e) { const std::size_t n = std::strlen(e); return s.size() >= n && s.compare(s.size() - n, n, e) == 0; }

}  // namespace

std::size_t load(const std::string &path) {
    g_text.clear();
    std::ifstream in(std::filesystem::path(std::u8string(path.begin(), path.end())), std::ios::binary);
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.size() < 18 || line[0] == '#' || line[16] != '|') continue;
        std::string t;
        for (std::size_t i = 17; i < line.size(); ++i) {
            if (line[i] == '\\' && i + 1 < line.size() && line[i + 1] == 'n') { t += '\n'; ++i; } else t += line[i];
        }
        g_text[std::strtoull(line.substr(0, 16).c_str(), nullptr, 16)] = std::move(t);
    }
    return g_text.size();
}

bool build(const Read &read, const Part &part, std::string &report) {
    g_count = {};
    std::uint64_t cpk = 0;
    std::uint8_t h[16];
    if (!find_cpk(read, cpk) || !read(cpk, 16, h) || std::memcmp(h, "CPK ", 4) != 0) { report = "data.cpk nao encontrado"; return false; }
    Bytes head(le(h + 8));
    if (head.size() < 64 || head.size() > 1u << 20 || !read(cpk + 16, static_cast<std::uint32_t>(head.size()), head.data())) { report = "cabecalho do cpk"; return false; }
    const std::uint64_t toc = header_value(head, "TocOffset"), content = header_value(head, "ContentOffset");
    if (!toc || !read(cpk + toc, 16, h)) { report = "indice do cpk"; return false; }
    Bytes t(le(h + 8));
    if (t.size() < 64 || t.size() > 8u << 20 || !read(cpk + toc + 16, static_cast<std::uint32_t>(t.size()), t.data())) { report = "indice do cpk"; return false; }
    std::vector<Row> rows;
    if (!table(t, cpk + toc + 16, std::min(toc, content), rows)) { report = "formato do indice"; return false; }

    std::map<std::string, const Row *> by;
    for (const Row &r : rows) by[r.dir + "/" + r.name] = &r;
    auto get = [&](const std::string &name, Bytes &out) {
        const auto it = by.find(name);
        if (it == by.end() || it->second->size > 32u << 20) return false;
        Bytes raw(it->second->size);
        return read(cpk + it->second->offset, it->second->size, raw.data()) && unpack(raw, out);
    };

    // O texto novo e maior. Vai para o lugar das versoes francesa, alema, italiana e espanhola, que nao sao lidas em ingles.
    std::vector<const Row *> order;
    for (const Row &r : rows) order.push_back(&r);
    std::sort(order.begin(), order.end(), [](const Row *a, const Row *b) { return a->offset < b->offset; });
    std::vector<std::pair<std::uint64_t, std::uint64_t>> room;  // inicio, fim
    for (std::size_t i = 0; i + 1 < order.size(); ++i) {
        const std::string &n = order[i]->name;
        const auto dot = n.rfind('.');
        const bool other = dot != std::string::npos && dot > 2 && n[dot - 2] == '_' && std::strchr("fgis", n[dot - 1]) && by.count(order[i]->dir + "/" + n.substr(0, dot - 1) + "e" + n.substr(dot));
        if (!other) continue;
        if (!room.empty() && room.back().second == order[i]->offset) room.back().second = order[i + 1]->offset;
        else room.emplace_back(order[i]->offset, order[i + 1]->offset);
    }
    std::map<std::uint64_t, std::uint8_t> toc_bytes;
    auto store = [&](const std::string &name, const Bytes &data) {
        const Row &r = *by[name];
        for (auto &[from, to] : room) {
            const std::uint64_t need = (data.size() + 2047) & ~std::uint64_t{2047};
            if (to - from < need) continue;
            part(cpk + from, data.data(), data.size());
            const std::uint64_t stored = from - std::min(toc, content);
            for (int i = 0; i < r.offset_len; ++i) toc_bytes[r.offset_at + static_cast<std::uint64_t>(i)] = static_cast<std::uint8_t>(stored >> (8 * (r.offset_len - 1 - i)));
            for (int i = 0; i < 4; ++i) toc_bytes[r.size_at + static_cast<std::uint64_t>(i)] = toc_bytes[r.full_at + static_cast<std::uint64_t>(i)] = static_cast<std::uint8_t>(data.size() >> (8 * (3 - i)));
            from += need;
            return true;
        }
        return false;
    };

    std::size_t files = 0, failed = 0;
    auto done = [&](const std::string &name, bool good, const Bytes &data) { if (good && store(name, data)) ++files; else { ++failed; std::fprintf(stderr, "[heroes] texto sem troca: %s\n", name.c_str()); } };
    {
        Bytes list, pack, list2, pack2;
        const std::string b = "13adv/10event/script_e.";
        const bool good = get(b + "fllist", list) && get(b + "scpck", pack) && script(list, pack, list2, pack2);
        done(b + "scpck", good, pack2);
        done(b + "fllist", good, list2);
    }
    for (const auto &[name, r] : by) {
        Bytes in, out;
        if (r->dir == "01text" && ends(name, "_e.bin")) done(name, get(name, in) && (r->name == "text_e.bin" ? strings(in, out) : movie(in, out)), out);
        else if (r->dir == "13adv" && ends(name, "_e.ccdat")) done(name, get(name, in) && items(in, out), out);
    }
    // junta os bytes vizinhos do indice em pedacos
    for (auto it = toc_bytes.begin(); it != toc_bytes.end();) {
        const std::uint64_t from = it->first;
        Bytes run;
        while (it != toc_bytes.end() && it->first == from + run.size()) { run.push_back(it->second); ++it; }
        part(from, run.data(), run.size());
    }
    report = std::to_string(files) + " arquivos, " + std::to_string(g_count.done) + " textos trocados, " + std::to_string(g_count.missing) + " sem traducao, " + std::to_string(failed) + " falhas";
    return files > 0;
}

}  // namespace pn_h3texto
