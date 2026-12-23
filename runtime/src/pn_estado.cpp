#include "pn_estado.hpp"

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace pn_estado {
namespace {
constexpr char kMagic[8] = {'A', 'M', 'A', 'T', 'E', 'S', 'T', '1'};
constexpr std::uint32_t kLayout = 1;  // subir quando a organizacao dos dados do motor mudar

struct Header {
    char magic[8];
    std::uint32_t layout, unused;
    std::uint64_t raw_size, words, print, card;
};

std::uint64_t print_of(const std::uint8_t *p, std::size_t n) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    std::size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        std::uint64_t v;
        std::memcpy(&v, p + i, 8);
        h = (h ^ v) * 0x100000001B3ull;
        h ^= h >> 29;
    }
    for (; i < n; ++i) h = (h ^ p[i]) * 0x100000001B3ull;
    return h;
}

constexpr std::uint32_t kRun = 0x80000000u, kMax = 0x7FFFFFFFu;

// Palavras de 32 bits repetidas viram (contagem, valor): em 4x cada ponto da memoria de video e guardado 16 vezes.
std::vector<std::uint32_t> pack(const std::vector<std::uint32_t> &in) {
    std::vector<std::uint32_t> out;
    out.reserve(in.size() / 3);
    const std::size_t n = in.size();
    std::size_t i = 0, start = 0;
    const auto literal = [&](std::size_t end) {
        while (start < end) {
            const std::size_t k = std::min<std::size_t>(end - start, kMax);
            out.push_back(static_cast<std::uint32_t>(k));
            out.insert(out.end(), in.begin() + static_cast<std::ptrdiff_t>(start), in.begin() + static_cast<std::ptrdiff_t>(start + k));
            start += k;
        }
    };
    while (i < n) {
        std::size_t j = i + 1;
        while (j < n && in[j] == in[i] && j - i < kMax) ++j;
        if (j - i >= 4) {
            literal(i);
            out.push_back(kRun | static_cast<std::uint32_t>(j - i));
            out.push_back(in[i]);
            start = j;
        }
        i = j;
    }
    literal(n);
    return out;
}
}  // namespace

bool is_save(const std::string &path) { return path.size() > 4 && path.compare(path.size() - 4, 4, ".sav") == 0; }

bool write(const std::string &path, const std::vector<std::uint8_t> &raw, std::uint64_t card) {
    std::vector<std::uint32_t> words((raw.size() + 3) / 4, 0);
    std::memcpy(words.data(), raw.data(), raw.size());
    const std::vector<std::uint32_t> packed = pack(words);
    Header h{};
    std::memcpy(h.magic, kMagic, sizeof kMagic);
    h.layout = kLayout;
    h.raw_size = raw.size();
    h.words = packed.size();
    h.print = print_of(raw.data(), raw.size());
    h.card = card;
    std::error_code ec;
    const std::filesystem::path target(path);
    if (target.has_parent_path()) std::filesystem::create_directories(target.parent_path(), ec);
    const std::string temporary = path + ".novo";
    std::ofstream out(temporary, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char *>(&h), sizeof h);
    out.write(reinterpret_cast<const char *>(packed.data()), static_cast<std::streamsize>(packed.size() * 4));
    out.close();
    ec.clear();
    if (out) std::filesystem::rename(temporary, path, ec);
    if (!out || ec) {
        std::filesystem::remove(temporary, ec);
        return false;
    }
    return true;
}

bool read(const std::string &path, std::vector<std::uint8_t> &raw, std::uint64_t &card, std::string &why) {
    std::ifstream in(path, std::ios::binary);
    Header h{};
    if (!in || !in.read(reinterpret_cast<char *>(&h), sizeof h) || std::memcmp(h.magic, kMagic, sizeof kMagic) != 0) {
        why = "arquivo invalido";
        return false;
    }
    if (h.layout != kLayout) {
        why = "feito por outra versao do port";
        return false;
    }
    if (h.raw_size > (1ull << 30) || h.words > (1ull << 29)) {
        why = "arquivo estragado";
        return false;
    }
    std::vector<std::uint32_t> packed(h.words);
    if (!in.read(reinterpret_cast<char *>(packed.data()), static_cast<std::streamsize>(h.words * 4))) {
        why = "arquivo incompleto";
        return false;
    }
    std::vector<std::uint32_t> words((h.raw_size + 3) / 4);
    std::size_t at = 0;
    for (std::size_t i = 0; i < packed.size();) {
        const std::uint32_t token = packed[i++];
        const std::size_t k = token & kMax;
        const bool run = token & kRun;
        if (at + k > words.size() || i + (run ? 1 : k) > packed.size()) {
            why = "arquivo estragado";
            return false;
        }
        if (run) std::fill_n(words.begin() + static_cast<std::ptrdiff_t>(at), k, packed[i++]);
        else {
            std::memcpy(words.data() + at, packed.data() + i, k * 4);
            i += k;
        }
        at += k;
    }
    raw.resize(h.raw_size);
    std::memcpy(raw.data(), words.data(), raw.size());
    if (at != words.size() || print_of(raw.data(), raw.size()) != h.print) {
        why = "arquivo estragado";
        return false;
    }
    card = h.card;
    return true;
}
}  // namespace pn_estado
