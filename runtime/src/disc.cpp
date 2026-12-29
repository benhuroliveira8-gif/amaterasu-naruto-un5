#include "ps2/pn_tempo.hpp"
#include <atomic>
#include <unordered_map>
#include <thread>
#include <mutex>
#include <memory>
#include <deque>
#include <condition_variable>
#include "ps2/disc.hpp"
#include "pn_arco.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

namespace ps2::disc {

namespace {

std::FILE *g_file = nullptr;
Reader g_reader;
Probe g_probe;
std::uint64_t g_size = 0;
std::uint32_t g_layer1 = 0;
std::map<std::string, Entry> g_index;

std::uint32_t u32(const std::uint8_t *p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

std::string upper(std::string s) {
    for (char &c : s) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return s;
}

void walk(std::uint32_t base, std::uint32_t lba, std::uint32_t size, const std::string &prefix, int depth) {
    if (depth > 16) return;
    std::vector<std::uint8_t> data((size + kSector - 1) / kSector * kSector);
    if (!read(base + lba, static_cast<std::uint32_t>(data.size() / kSector), data.data())) return;
    std::size_t off = 0;
    while (off < size) {
        const std::uint8_t length = data[off];
        if (!length) {
            off = (off / kSector + 1) * kSector;
            continue;
        }
        const std::uint8_t *rec = &data[off];
        off += length;
        const std::uint8_t name_len = rec[32];
        std::string name(reinterpret_cast<const char *>(rec + 33), name_len);
        if (name_len == 1 && (name[0] == 0 || name[0] == 1)) continue;
        const auto semi = name.find(';');
        if (semi != std::string::npos) name = name.substr(0, semi);
        const std::string path = prefix + upper(name);
        const bool dir = rec[25] & 2;
        const Entry entry{base + u32(rec + 2), u32(rec + 10), dir};
        g_index[path] = entry;
        if (dir) walk(base, u32(rec + 2), u32(rec + 10), path + "/", depth + 1);
    }
}

void index_layer(std::uint32_t pvd_sector, std::uint32_t base) {
    std::uint8_t pvd[kSector];
    if (!read(pvd_sector, 1, pvd) || std::memcmp(pvd, "\x01" "CD001", 6) != 0) return;
    walk(base, u32(pvd + 158), u32(pvd + 166), "", 0);
}

}

#if !defined(__EMSCRIPTEN__)
// [Projeto N] Le a ISO numa thread propria. O jogo pede um trecho (ready) e so o usa quando ele chegou; antes, a emulacao inteira
// parava esperando o disco, e numa luta a musica e as vozes fazem um HD comum pular de um lado para o outro.
class Background {
public:
    Background(std::FILE *file, std::uint64_t size) : file_(file), size_(size) {
        if (const char *s = std::getenv("PN_DISCO_LENTO")) slow_ms_ = std::atoi(s);  // teste: atraso de cada leitura, como num HD
        std::thread([this] { work(); }).detach();
    }

    bool ready(std::uint64_t offset, std::size_t bytes) {
        if (!bytes || offset >= size_ || bytes > kMost * kBlock / 2) return true;  // pedido enorme: le direto
        const std::uint64_t first = offset / kBlock, last = (std::min(offset + bytes, size_) - 1) / kBlock, end = (size_ - 1) / kBlock;
        const std::lock_guard<std::mutex> lock(mutex_);
        bool all = true;
        for (std::uint64_t b = first; b <= last; ++b)
            if (!find(b)) all = false, want(b, false);
        for (std::uint64_t b = last + 1; b <= std::min(last + 2, end); ++b)
            if (!find(b)) want(b, true);  // musica e video seguem em frente: adianta o proximo pedaco
        return all;
    }

    std::size_t read(std::uint64_t offset, void *out, std::size_t bytes) {
        if (offset >= size_) return 0;
        bytes = static_cast<std::size_t>(std::min<std::uint64_t>(bytes, size_ - offset));
        std::size_t done = 0;
        while (done < bytes) {
            const std::uint64_t at = offset + done, b = at / kBlock;
            const std::size_t in = static_cast<std::size_t>(at % kBlock), n = std::min(bytes - done, kBlock - in);
            Data data;
            {
                const std::lock_guard<std::mutex> lock(mutex_);
                data = find(b);
            }
            if (!data) {  // nao foi pedido antes (ou o cache ja girou): aqui o jogo espera mesmo
                const pn_tempo::Scope timer(pn_tempo::disc);
                data = load(b);
                const std::lock_guard<std::mutex> lock(mutex_);
                keep(b, data);
            }
            if (in >= data->size()) break;
            const std::size_t got = std::min(n, data->size() - in);
            std::memcpy(static_cast<std::uint8_t *>(out) + done, data->data() + in, got);
            done += got;
            if (got < n) break;
        }
        return done;
    }

private:
    static constexpr std::size_t kBlock = 256u << 10, kMost = 128;  // 32 MB guardados
    using Data = std::shared_ptr<const std::vector<std::uint8_t>>;
    struct Kept { Data data; std::uint64_t used = 0; };

    Data find(std::uint64_t b) {
        const auto it = kept_.find(b);
        if (it == kept_.end()) return nullptr;
        it->second.used = ++clock_;
        return it->second.data;
    }
    void keep(std::uint64_t b, Data data) {
        while (kept_.size() >= kMost) {
            auto oldest = kept_.begin();
            for (auto it = kept_.begin(); it != kept_.end(); ++it)
                if (it->second.used < oldest->second.used) oldest = it;
            kept_.erase(oldest);
        }
        kept_[b] = Kept{std::move(data), ++clock_};
    }
    void want(std::uint64_t b, bool ahead) {
        const auto same = std::find(queue_.begin(), queue_.end(), b);
        if (same != queue_.end()) {
            if (ahead || same - queue_.begin() < static_cast<std::ptrdiff_t>(urgent_)) return;
            queue_.erase(same);
        } else if (b == loading_) return;
        if (ahead) queue_.push_back(b);
        else queue_.insert(queue_.begin() + static_cast<std::ptrdiff_t>(urgent_++), b);  // os pedidos de agora passam na frente dos adiantados
        wake_.notify_one();
    }
    Data load(std::uint64_t b) {
        const std::lock_guard<std::mutex> lock(file_mutex_);
        if (slow_ms_) std::this_thread::sleep_for(std::chrono::milliseconds(slow_ms_));
        auto data = std::make_shared<std::vector<std::uint8_t>>(static_cast<std::size_t>(std::min<std::uint64_t>(kBlock, size_ - b * kBlock)));
#if defined(_WIN32)
        _fseeki64(file_, static_cast<long long>(b * kBlock), SEEK_SET);
#else
        fseeko(file_, static_cast<off_t>(b * kBlock), SEEK_SET);
#endif
        data->resize(std::fread(data->data(), 1, data->size(), file_));
        return data;
    }
    void work() {
        std::unique_lock<std::mutex> lock(mutex_);
        for (;;) {
            wake_.wait(lock, [this] { return !queue_.empty(); });
            const std::uint64_t b = queue_.front();
            queue_.pop_front();
            if (urgent_) --urgent_;
            if (kept_.count(b)) continue;
            loading_ = b;
            lock.unlock();
            Data data = load(b);
            lock.lock();
            loading_ = ~0ull;
            keep(b, std::move(data));
        }
    }

    std::FILE *file_;
    std::uint64_t size_, clock_ = 0, loading_ = ~0ull;
    int slow_ms_ = 0;
    std::size_t urgent_ = 0;  // quantos do comeco da fila o jogo esta esperando
    std::mutex mutex_, file_mutex_;
    std::condition_variable wake_;
    std::deque<std::uint64_t> queue_;
    std::unordered_map<std::uint64_t, Kept> kept_;
};
#endif

bool open(const std::string &path) {
    g_file = std::fopen(path.c_str(), "rb");
    if (!g_file) return false;
#if defined(_WIN32)
    _fseeki64(g_file, 0, SEEK_END);
    const std::uint64_t size = static_cast<std::uint64_t>(_ftelli64(g_file));
#else
    fseeko(g_file, 0, SEEK_END);
    const std::uint64_t size = static_cast<std::uint64_t>(ftello(g_file));
#endif
#if defined(__EMSCRIPTEN__)
    std::FILE *file = g_file;
    return open(path, size, [file](std::uint64_t offset, void *out, std::size_t bytes) {
        fseeko(file, static_cast<off_t>(offset), SEEK_SET);
        return std::fread(out, 1, bytes, file);
    });
#else
    Background &b = *new Background(g_file, size);  // vive ate o fim do programa: a thread dele usa tudo isto
    return open(path, size, [&b](std::uint64_t offset, void *out, std::size_t bytes) { return b.read(offset, out, bytes); },
                [&b](std::uint64_t offset, std::size_t bytes) { return b.ready(offset, bytes); });
#endif
}

bool open(const std::string &name, std::uint64_t size, Reader reader, Probe probe) {
    g_reader = std::move(reader);
    g_probe = std::move(probe);
    g_size = size;
    g_index.clear();
    index_layer(16, 0);
    std::uint8_t pvd[kSector];
    read(16, 1, pvd);
    const std::uint32_t layer0 = u32(pvd + 80);
    for (std::uint32_t s = layer0; s < layer0 + 64 && static_cast<std::uint64_t>(s) * kSector < g_size; ++s) {
        std::uint8_t probe[kSector];
        if (read(s, 1, probe) && std::memcmp(probe, "\x01" "CD001", 6) == 0) {
            g_layer1 = s - 16;
            index_layer(s, g_layer1);
            break;
        }
    }
    std::fprintf(stderr, "[disc] %s: %zu files, %llu sectors, layer 1 at %u\n", name.c_str(), g_index.size(),
                 static_cast<unsigned long long>(g_size / kSector), g_layer1);
    return true;
}

bool is_open() { return static_cast<bool>(g_reader); }

std::atomic<std::uint64_t> g_taken{0};
std::uint64_t taken() { return g_taken.load(std::memory_order_relaxed); }
bool read(std::uint32_t sector, std::uint32_t count, void *out) {
    if (!g_reader) return false;
    static const bool log = std::getenv("PN_DISCO_LOG") != nullptr;  // [Projeto N]
    if (log) std::fprintf(stderr, "[lido] %u %u\n", sector, count);
    if (pn_arco::read(sector, count, out)) return true;  // [Projeto N] arquivos do conteudo extra
    const std::size_t want = static_cast<std::size_t>(count) * kSector;
    const std::size_t got = g_reader(static_cast<std::uint64_t>(sector) * kSector, out, want);
    if (got < want) std::memset(static_cast<std::uint8_t *>(out) + got, 0, want - got);
    pn_arco::overlay(sector, count, out);  // [Projeto N]
    g_taken.fetch_add(got, std::memory_order_relaxed);
    return got > 0 || !count;
}

bool ready(std::uint32_t sector, std::uint32_t count) {
    return !g_probe || g_probe(static_cast<std::uint64_t>(sector) * kSector, static_cast<std::size_t>(count) * kSector);
}

std::optional<Entry> find(const std::string &raw) {
    std::string path = raw;
    const auto colon = path.find(':');
    if (colon != std::string::npos) path = path.substr(colon + 1);
    std::replace(path.begin(), path.end(), '\\', '/');
    const auto semi = path.find(';');
    if (semi != std::string::npos) path = path.substr(0, semi);
    while (!path.empty() && path.front() == '/') path.erase(path.begin());
    auto it = g_index.find(upper(path));
    if (it == g_index.end()) return std::nullopt;
    return it->second;
}

std::uint32_t layer1_start() { return g_layer1; }
std::uint64_t sector_count() { return g_size / kSector; }

}
