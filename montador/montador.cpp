// Montador do Projeto Amaterasu: gera o un5.exe no computador da pessoa, a partir do disco dela.
// Le a ISO, traduz o codigo do jogo para C++ e compila com o compilador portatil que vem junto.
// Nada do jogo acompanha este programa.
#include "montador.hpp"
#include "idioma.hpp"
#include "../host/versao.hpp"

#include <windows.h>
#include <bcrypt.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;

static std::string convert(const std::string &text, UINT from, UINT to) {
    std::wstring wide(text.size() + 1, L'\0');
    wide.resize(static_cast<std::size_t>(MultiByteToWideChar(from, 0, text.data(), static_cast<int>(text.size()), wide.data(), static_cast<int>(wide.size()))));
    std::string utf8(wide.size() * 3 + 1, '\0');
    utf8.resize(static_cast<std::size_t>(WideCharToMultiByte(to, 0, wide.data(), static_cast<int>(wide.size()), utf8.data(), static_cast<int>(utf8.size()), nullptr, nullptr)));
    return utf8;
}

std::string show(const std::string &text) { return convert(text, CP_ACP, CP_UTF8); }
std::string from_utf8(const std::string &text) { return convert(text, CP_UTF8, CP_ACP); }

Progress g_progress;
std::atomic<bool> g_cancel{false};

namespace {

constexpr const char *kVersion = AMATERASU_VERSAO;  // uma montagem interrompida de outra versao comeca de novo
constexpr const char *kGame = "motor/un5.exe";
constexpr const char *kElf = "SLES_556.05";
constexpr const char *kElfHash = "20a43677397731a2a20899336d1165ace5b436906b9b89be90fb10f4558dd19d";
constexpr std::uint32_t kWindow = 0x006C6D00;  // onde o jogo carrega as cenas
struct Scene { const char *path; std::uint32_t crc; };
constexpr Scene kScenes[] = {{"PRG/ADV.BIN", 0x7AA46D27}, {"PRG/BTL.BIN", 0xF68554B6}, {"PRG/ETC.BIN", 0x8368B262}};
const fs::path kWork = "montagem_temp";
const fs::path kLog = "logs/montagem.log";
const fs::path kReady = "motor/prontos";               // pecas compiladas do jogo, para a proxima versao nao refazer tudo
const fs::path kBuilt = "motor/un5_versao.txt";  // escrito so quando a montagem termina

// O clang de dentro do zig, chamado direto (sem o cache dele). As definicoes sao as mesmas com que o zig
// monta a libc++ e as pecas prontas da pasta motor: nao mudar uma sem a outra (scripts/pacote_windows.sh).
constexpr const char *kCompiler =
    "compilador\\zig.exe clang --no-default-config --target=x86_64-w64-windows-gnu -std=c++20 -O3 -DNDEBUG -DPS2_GPU -w"
    " -nostdinc -nostdinc++ -isystem compilador/lib/libcxx/include -isystem compilador/lib/libcxxabi/include -isystem compilador/lib/include"
    " -isystem compilador/lib/libc/include/any-windows-any -isystem compilador/lib/libunwind/include"
    " -D__MSVCRT_VERSION__=0xE00 -D_WIN32_WINNT=0x0a00 -D__CRT__NO_INLINE -D_LIBCPP_ABI_VERSION=1 -D_LIBCPP_ABI_NAMESPACE=__1"
    " -D_LIBCPP_HAS_THREADS=1 -D_LIBCPP_HAS_MONOTONIC_CLOCK -D_LIBCPP_HAS_TERMINAL -D_LIBCPP_HAS_MUSL_LIBC=0"
    " -D_LIBCXXABI_DISABLE_VISIBILITY_ANNOTATIONS -D_LIBCPP_DISABLE_VISIBILITY_ANNOTATIONS -D_LIBCPP_HAS_VENDOR_AVAILABILITY_ANNOTATIONS=0"
    " -D_LIBCPP_HAS_FILESYSTEM=1 -D_LIBCPP_HAS_RANDOM_DEVICE -D_LIBCPP_HAS_LOCALIZATION -D_LIBCPP_HAS_UNICODE -D_LIBCPP_HAS_WIDE_CHARACTERS"
    " -D_LIBCPP_HAS_NO_STD_MODULES -D_LIBCPP_PSTL_BACKEND_SERIAL -D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_NONE"
    " -D_LIBCPP_ASSERTION_SEMANTIC_DEFAULT=_LIBCPP_ASSERTION_SEMANTIC_IGNORE";

HANDLE g_job = nullptr;

[[noreturn]] void fail(const std::string &text) { throw Failure{text}; }

void write_file(const fs::path &path, const Bytes &data) {
    if (path.has_parent_path()) fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char *>(data.data()), static_cast<std::streamsize>(data.size()));
    out.close();
    if (!out) fail(T("Não consegui gravar ", "Could not write ") + path.string() + T(". O disco está cheio ou a pasta é protegida?", ". Is the disk full or the folder protected?"));
}

std::string sha256(const Bytes &data) {
    BCRYPT_ALG_HANDLE alg = nullptr;
    UCHAR digest[32] = {};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) fail(T("SHA-256 indisponível neste Windows.", "SHA-256 is not available on this Windows."));
    BCRYPT_HASH_HANDLE hash = nullptr;
    const bool ok = BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0 &&
                    BCryptHashData(hash, const_cast<PUCHAR>(data.data()), static_cast<ULONG>(data.size()), 0) == 0 &&
                    BCryptFinishHash(hash, digest, 32, 0) == 0;
    if (hash) BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    if (!ok) fail(T("Falha ao calcular o SHA-256.", "Failed to compute the SHA-256."));
    std::string text;
    char part[3];
    for (UCHAR b : digest) { std::snprintf(part, sizeof part, "%02x", b); text += part; }
    return text;
}

std::uint32_t crc32(const Bytes &data) {
    std::uint32_t crc = ~0u;
    for (std::uint8_t b : data) {
        crc ^= b;
        for (int i = 0; i < 8; ++i) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

// ---------------------------------------------------------------- disco (ISO 9660)
class Iso {
public:
    explicit Iso(const std::string &path) : in_(path, std::ios::binary) {
        if (!in_) fail(T("Não consegui abrir a imagem do disco:\n", "Could not open the disc image:\n") + show(path));
        in_.seekg(0, std::ios::end);
        size_ = static_cast<std::uint64_t>(in_.tellg());
        const Bytes pvd = at(16 * 2048ull, 2048);
        if (std::memcmp(pvd.data(), "\x01" "CD001", 6) != 0)
            fail(T("Este arquivo não é uma imagem ISO de disco.\nSe for .chd, .cso, .zip ou .7z, converta ou extraia para .iso primeiro.", "This file is not an ISO disc image.\nIf it is a .chd, .cso, .zip or .7z file, convert or extract it to .iso first."));
        root_ = le(pvd, 158);
        root_size_ = le(pvd, 166);
    }

    Bytes file(const std::string &path) {
        std::uint32_t sector = root_, size = root_size_;
        std::stringstream parts(path);
        std::string part;
        while (std::getline(parts, part, '/'))
            if (!find(sector, size, part)) fail(T("O disco não tem o arquivo ", "The disc does not have the file ") + path + T(".\nO Amaterasu só funciona com a versão europeia, SLES-55605.", ".\nAmaterasu only works with the European version, SLES-55605."));
        return at(sector * 2048ull, size);
    }

private:
    static std::uint32_t le(const Bytes &d, std::size_t i) { return d[i] | d[i + 1] << 8 | d[i + 2] << 16 | static_cast<std::uint32_t>(d[i + 3]) << 24; }

    Bytes at(std::uint64_t offset, std::uint32_t size) {
        if (size > (64u << 20) || offset + size > size_) fail(T("A imagem do disco está incompleta ou corrompida.", "The disc image is incomplete or corrupted."));
        Bytes data(size);
        in_.clear();
        in_.seekg(static_cast<std::streamoff>(offset));
        in_.read(reinterpret_cast<char *>(data.data()), size);
        if (!in_) fail(T("Erro ao ler a imagem do disco.", "Error reading the disc image."));
        return data;
    }

    bool find(std::uint32_t &sector, std::uint32_t &size, const std::string &wanted) {
        const Bytes dir = at(sector * 2048ull, size);
        for (std::size_t p = 0; p < dir.size();) {
            const std::size_t length = dir[p];
            if (!length) { p = (p / 2048 + 1) * 2048; continue; }
            if (length < 34 || p + length > dir.size() || 33u + dir[p + 32] > length) fail(T("A imagem do disco está corrompida.", "The disc image is corrupted."));
            std::string name(reinterpret_cast<const char *>(&dir[p + 33]), dir[p + 32]);
            name = name.substr(0, name.find(';'));
            if (_stricmp(name.c_str(), wanted.c_str()) == 0) {
                sector = le(dir, p + 2);
                size = le(dir, p + 10);
                return true;
            }
            p += length;
        }
        return false;
    }

    std::ifstream in_;
    std::uint64_t size_ = 0;
    std::uint32_t root_ = 0, root_size_ = 0;
};

// ---------------------------------------------------------------- processos
DWORD run(std::string command, const fs::path &log) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE out = CreateFileA(log.string().c_str(), GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, 0, nullptr);
    if (out == INVALID_HANDLE_VALUE) fail(T("Não consegui gravar em ", "Could not write to ") + log.string());
    // cada processo herda so o proprio arquivo de saida, nao os dos vizinhos
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<char> storage(size);
    STARTUPINFOEXA start{};
    start.StartupInfo.cb = sizeof start;
    start.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    InitializeProcThreadAttributeList(start.lpAttributeList, 1, 0, &size);
    UpdateProcThreadAttribute(start.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &out, sizeof out, nullptr, nullptr);
    start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = out;
    PROCESS_INFORMATION info{};
    const BOOL ok = CreateProcessA(nullptr, command.data(), nullptr, nullptr, TRUE,
                                   CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS | EXTENDED_STARTUPINFO_PRESENT,
                                   nullptr, nullptr, &start.StartupInfo, &info);
    const DWORD error = GetLastError();
    DeleteProcThreadAttributeList(start.lpAttributeList);
    CloseHandle(out);
    if (!ok) fail(T("Não consegui iniciar: ", "Could not start: ") + command.substr(0, 80) + T("\n(erro ", "\n(error ") + std::to_string(error) + T("). O antivírus pode ter bloqueado; confira se a pasta foi extraída inteira.", "). The antivirus may have blocked it; also check that the whole folder was extracted."));
    AssignProcessToJobObject(g_job, info.hProcess);
    if (g_cancel) TerminateProcess(info.hProcess, 1);
    ResumeThread(info.hThread);
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    if (g_cancel) throw Cancelled{};
    return code;
}

void run_step(const std::string &command, const std::string &what) {
    const fs::path log = kWork / "etapa.log";
    if (run(command, log) == 0) return;
    std::error_code ec;
    fs::copy_file(log, kLog, fs::copy_options::overwrite_existing, ec);
    fail(what + T(" falhou. Os detalhes estão em logs\\montagem.log.", " failed. The details are in logs\\montagem.log."));
}

// ---------------------------------------------------------------- etapas
// A receita diz onde cada trecho dos programas graficos (VU1) esta no executavel do disco.
int rebuild_vu1(const Bytes &elf) {
    std::ifstream recipe("motor/vu1_receita.txt");
    if (!recipe) fail(T("Falta o arquivo motor\\vu1_receita.txt. Extraia o pacote inteiro de novo.", "The file motor\\vu1_receita.txt is missing. Extract the whole package again."));
    std::string line;
    int count = 0;
    while (std::getline(recipe, line)) {
        if (line.empty() || line[0] == '#') continue;
        std::stringstream words(line);
        std::string name, token, hash;
        words >> name;
        Bytes image(16384);
        while (words >> token) {
            unsigned to = 0, from = 0, size = 0;
            if (std::sscanf(token.c_str(), "%x:%x:%x", &to, &from, &size) != 3) { hash = token; break; }
            if (to > image.size() || size > image.size() - to || from > elf.size() || size > elf.size() - from) fail(T("A receita dos programas gráficos está corrompida.", "The graphics program recipe is corrupted."));
            std::copy_n(elf.begin() + from, size, image.begin() + to);
        }
        if (sha256(image) != hash) fail(T("Um programa gráfico do jogo não conferiu (", "A graphics program of the game did not match (") + name + ").");
        write_file(kWork / "vu1" / name, image);
        ++count;
    }
    if (!count) fail(T("A receita dos programas gráficos está vazia. Extraia o pacote inteiro de novo.", "The graphics program recipe is empty. Extract the whole package again."));
    return count;
}

unsigned worker_count(unsigned asked) {
    MEMORYSTATUSEX memory{};
    memory.dwLength = sizeof memory;
    GlobalMemoryStatusEx(&memory);
    const unsigned by_memory = static_cast<unsigned>(memory.ullAvailPhys >> 30);  // ate 1 GB por compilacao
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    if (asked) return asked;
    return std::clamp(std::min(cores, by_memory), 1u, 32u);
}

Bytes read_bytes(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(in), {});
}

// Uma peca pronta vale se o codigo dela, os cabecalhos que ele usa, as opcoes e o compilador sao os mesmos.
class Ready {
public:
    explicit Ready(const std::vector<fs::path> &sources) {
        std::string common = kCompiler;
        std::error_code ec;
        common += std::to_string(fs::file_size("compilador/zig.exe", ec));
        std::vector<fs::path> queue(sources.begin(), sources.end());
        std::vector<std::string> seen;
        std::vector<fs::path> headers;
        for (std::size_t i = 0; i < queue.size(); ++i) {
            const Bytes data = read_bytes(queue[i]);
            if (i < sources.size()) texts_[queue[i].stem().string()] = data;
            else headers.push_back(queue[i]);
            std::stringstream text(std::string(data.begin(), data.end()));
            int lines = 0;
            for (std::string line; std::getline(text, line);) {
                if (i < sources.size() && ++lines > 60) break;  // no codigo gerado os #include ficam no comeco
                const std::size_t mark = line.find("#include \"");
                if (mark == std::string::npos) continue;
                const std::string name = line.substr(mark + 10, line.find('"', mark + 10) - mark - 10);
                for (const fs::path &base : {fs::path("motor/include"), kWork / "gerado", queue[i].parent_path()}) {
                    const fs::path found = (base / name).lexically_normal();
                    if (!fs::exists(found, ec)) continue;
                    if (std::find(seen.begin(), seen.end(), found.generic_string()) == seen.end()) {
                        seen.push_back(found.generic_string());
                        queue.push_back(found);
                    }
                    break;
                }
            }
        }
        std::sort(headers.begin(), headers.end());
        for (const fs::path &h : headers) {
            const Bytes data = read_bytes(h);
            common += h.filename().string() + sha256(data);
        }
        for (auto &[stem, data] : texts_) {
            data.insert(data.end(), common.begin(), common.end());
            key_[stem] = sha256(data);
        }
        texts_.clear();
        std::ifstream list(kReady / "lista.txt");
        for (std::string stem, key; list >> stem >> key;)
            if (const auto it = key_.find(stem); it != key_.end() && it->second == key && fs::exists(kReady / (stem + ".o"), ec)) have_.insert(stem);
    }
    bool have(const std::string &stem) const { return have_.count(stem) != 0; }
    fs::path object(const std::string &stem) const { return (have(stem) ? kReady : kWork / "obj") / (stem + ".o"); }

    // depois que o jogo foi montado: guarda as pecas novas e tira as que nao servem mais
    void keep() const {
        std::error_code ec;
        fs::create_directories(kReady, ec);
        fs::remove(kReady / "lista.txt", ec);
        std::string list;
        for (const auto &[stem, key] : key_) {
            const fs::path to = kReady / (stem + ".o");
            if (!have(stem)) {
                fs::remove(to, ec);
                fs::rename(kWork / "obj" / (stem + ".o"), to, ec);
                if (ec) continue;
            }
            list += stem + " " + key + "\n";
        }
        std::vector<fs::path> old;
        for (const auto &entry : fs::directory_iterator(kReady, ec))
            if (!key_.count(entry.path().stem().string())) old.push_back(entry.path());
        for (const fs::path &f : old) fs::remove(f, ec);
        std::ofstream(kReady / "lista.txt") << list;
    }

private:
    std::map<std::string, Bytes> texts_;
    std::map<std::string, std::string> key_;
    std::set<std::string> have_;
};

std::vector<fs::path> game_sources() {
    std::vector<fs::path> sources;
    for (const auto &entry : fs::directory_iterator(kWork / "gerado"))
        if (entry.path().extension() == ".cpp") sources.push_back(entry.path());
    std::sort(sources.begin(), sources.end(), [](const auto &a, const auto &b) { return fs::file_size(a) > fs::file_size(b); });
    return sources;
}

void compile_all(unsigned asked, const std::vector<fs::path> &sources, const Ready &kept) {
    fs::create_directories(kWork / "obj");

    // o que ja ficou pronto numa montagem interrompida nao e compilado de novo
    std::vector<fs::path> todo;
    for (const auto &source : sources)
        if (!fs::exists(kept.object(source.stem().string()))) todo.push_back(source);
    const std::size_t total = sources.size(), ready = total - todo.size();
    const unsigned workers = worker_count(asked);
    g_progress.total = total;
    g_progress.done = ready;

    std::atomic<std::size_t> next{0}, done{0};
    std::atomic<bool> stop{false};
    std::mutex lock;
    std::string error;
    const auto begin = std::chrono::steady_clock::now();
    const auto work = [&] {
        try {
            while (!stop && !g_cancel) {
                const std::size_t i = next++;
                if (i >= todo.size()) break;
                const std::string stem = todo[i].stem().string();
                const fs::path object = kWork / "obj" / (stem + ".o"), partial = kWork / "obj" / (stem + ".parcial.o"), log = kWork / "obj" / (stem + ".log");
                const std::string command = std::string(kCompiler) + " -Imotor/include -I" + (kWork / "gerado").generic_string() + " -c " + todo[i].generic_string() + " -o " + partial.generic_string();
                if (run(command, log) != 0 && (stop || run(command, log) != 0)) {
                    const std::lock_guard guard(lock);
                    if (!stop.exchange(true)) {
                        std::error_code ec;
                        fs::copy_file(log, kLog, fs::copy_options::overwrite_existing, ec);
                        error = T("A compilação de ", "Compiling ") + stem + T(" falhou. Os detalhes estão em logs\\montagem.log.\nSe faltou memória, feche outros programas e abra o Amaterasu de novo: ele continua de onde parou.", " failed. The details are in logs\\montagem.log.\nIf it ran out of memory, close other programs and open Amaterasu again: it resumes from where it stopped.");
                    }
                    break;
                }
                fs::rename(partial, object);
                std::error_code ec;
                fs::remove(log, ec);
                ++done;
            }
        } catch (const Cancelled &) {
        } catch (const Failure &f) {
            const std::lock_guard guard(lock);
            if (!stop.exchange(true)) error = f.text;
        } catch (const std::exception &e) {
            const std::lock_guard guard(lock);
            if (!stop.exchange(true)) error = show(e.what());
        }
    };
    std::vector<std::thread> threads;
    for (unsigned i = 0; i < workers; ++i) threads.emplace_back(work);
    for (;;) {
        const std::size_t now = done;
        const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
        g_progress.done = ready + now;
        if (now >= 10) g_progress.minutes = static_cast<int>(seconds / now * (todo.size() - now) / 60) + 1;
        if (stop || g_cancel || now >= todo.size()) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    for (auto &t : threads) t.join();
    if (g_cancel) throw Cancelled{};
    if (stop) fail(error);
}

void link_game(const std::vector<fs::path> &sources, const Ready &kept) {
    const std::string fresh = (kWork / "un5.exe").generic_string();
    std::ofstream list(kWork / "ligar.rsp");
    list << "-lldmingw\n-NOLOGO\n-MACHINE:X64\n-SUBSYSTEM:WINDOWS\n-STACK:16777216\n-BASE:5368709120\n-ALTERNATENAME:__image_base__=__ImageBase\n-OUT:" << fresh << "\n";
    for (const auto &entry : fs::directory_iterator("motor/obj")) list << entry.path().generic_string() << "\n";
    std::vector<std::string> objects;
    for (const fs::path &source : sources) objects.push_back(kept.object(source.stem().string()).generic_string());
    std::sort(objects.begin(), objects.end());
    for (const std::string &o : objects) list << o << "\n";
    for (const char *folder : {"motor/lib", "motor/sistema"})
        for (const auto &entry : fs::directory_iterator(folder)) list << entry.path().generic_string() << "\n";
    list.close();
    run_step("compilador\\zig.exe lld-link @" + (kWork / "ligar.rsp").generic_string(), T("A junção final", "The final link"));
    if (!MoveFileExA(fresh.c_str(), kGame, MOVEFILE_REPLACE_EXISTING)) fail(T("Não consegui gravar o jogo. Se o jogo estiver aberto, feche e abra o Amaterasu de novo.", "Could not write the game. If the game is open, close it and open Amaterasu again."));
}

// A 1.0.0-beta gravava os caminhos na codificacao do Windows; agora tudo e UTF-8.
void upgrade_config() {
    std::ifstream in("config.ini", std::ios::binary);
    const std::string text(std::istreambuf_iterator<char>(in), {});
    in.close();
    if (text.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0)) return;
    std::ofstream("config.ini", std::ios::binary) << convert(text, 1252, CP_UTF8);
}

// Guarda onde estao a ISO e as texturas, sem mexer nas outras escolhas da pessoa.
void write_keys(std::vector<std::pair<std::string, std::string>> wanted) {
    upgrade_config();
    std::vector<std::string> lines;
    if (std::ifstream in("config.ini"); in)
        for (std::string line; std::getline(in, line);) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            std::erase_if(wanted, [&](const auto &w) {
                if (line.rfind(w.first, 0) != 0) return false;
                line = w.first + w.second;
                return true;
            });
            lines.push_back(line);
        }
    if (!wanted.empty()) lines.push_back("[jogo]");
    for (const auto &w : wanted) lines.push_back(w.first + w.second);
    std::ofstream out("config.ini");
    for (const auto &line : lines) out << line << "\n";
    out.close();
    if (!out) fail(T("Não consegui gravar o config.ini.", "Could not write config.ini."));
}

void write_config(const std::string &iso, const std::string &textures) {
    std::vector<std::pair<std::string, std::string>> wanted{{"disco=", iso}};
    if (!textures.empty()) wanted.insert(wanted.end(), {{"pacote_texturas=", textures}, {"texturas_hd=", "1"}});
    write_keys(std::move(wanted));
}

Bytes game_program(Iso &disc) {
    Bytes elf = disc.file(kElf);
    if (sha256(elf) != kElfHash) fail(T("O jogo desta ISO é diferente do original europeu (SLES-55605).\nImagens modificadas ou traduzidas não funcionam.", "The game in this ISO is different from the European original (SLES-55605).\nModified or translated images do not work."));
    return elf;
}

}  // namespace

// Um pacote do PCSX2 tem arquivos com nome de hash, como 0123456789abcdef-00005a53.png
bool is_texture_pack(const std::string &dir) {
    std::error_code ec;
    int found = 0;
    for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end && found < 20; it.increment(ec)) {
        const std::wstring name = it->path().filename().wstring();
        const std::size_t dash = name.find(L'-');
        if (dash != std::wstring::npos && dash >= 8 && dash <= 16 && name.find_first_not_of(L"0123456789abcdefABCDEF") == dash) ++found;
    }
    return found >= 20;
}

void check_iso(const std::string &path) {
    Iso disc(path);
    game_program(disc);
}

std::string read_config(const std::string &key) {
    std::ifstream in("config.ini");
    for (std::string line; std::getline(in, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind(key + "=", 0) == 0) return line.substr(key.size() + 1);
    }
    return {};
}

void save_language(bool en) {
    g_language = en ? 2 : 1;
    try { write_keys({{"idioma=", std::to_string(g_language)}}); } catch (const Failure &) {}  // sem gravar, vale so nesta janela
}

bool is_update() {
    std::error_code ec;
    return fs::exists(kReady / "lista.txt", ec);
}

void cancel_build() {
    g_cancel = true;
    TerminateJobObject(g_job, 1);
}

void build(const std::string &iso, const std::string &textures, unsigned workers, bool keep) {
    for (const char *need : {"compilador/zig.exe", "motor/eerecomp.exe", "motor/vurecomp.exe", "motor/lib/libps2runtime.a", "motor/sistema/crt2.obj", "motor/include/ps2/generated.hpp"})
        if (!fs::exists(need)) fail(std::string(T("Falta o arquivo ", "Missing file ")) + need + T(".\nExtraia o pacote inteiro (não abra de dentro do .zip) e tente de novo.", ".\nExtract the whole package (do not run it from inside the .zip) and try again."));
    if (fs::space(".").available < 1ull << 30) fail(T("É necessário pelo menos 1 GB livre neste disco.", "At least 1 GB of free space is needed on this disk."));
    const fs::path stamp = kWork / "versao.txt";
    std::string old;
    std::getline(std::ifstream(stamp) >> std::ws, old);
    if (fs::exists(kWork) && old != kVersion) fs::remove_all(kWork);
    std::error_code denied;
    fs::create_directories(kWork, denied);
    if (denied) fail(T("O Windows não deixa gravar nesta pasta.\nMova a pasta do Amaterasu para outro lugar, como a Área de Trabalho, e tente de novo.", "Windows does not allow writing to this folder.\nMove the Amaterasu folder somewhere else, such as the Desktop, and try again."));
    std::ofstream(stamp) << kVersion << "\n";

    fs::remove(kBuilt, denied);
    fs::create_directories("logs", denied);

    g_progress.step = 1;
    Iso disc(iso);
    const Bytes elf = game_program(disc);
    write_file(kElf, elf);
    for (const Scene &scene : kScenes) {
        const Bytes data = disc.file(scene.path);
        if (crc32(data) != scene.crc) fail(std::string(T("O arquivo ", "The file ")) + scene.path + T(" do disco está diferente do original.", " on the disc is different from the original."));
        char name[64];
        std::snprintf(name, sizeof name, "%08X_%08X.bin", kWindow, scene.crc);
        write_file(kWork / "cenas" / name, data);
    }
    rebuild_vu1(elf);

    g_progress.step = 2;
    if (!fs::exists(kWork / "traduzido.ok")) {
        fs::create_directories(kWork / "gerado");
        std::ofstream(kWork / "entradas.txt").close();
        const std::string work = kWork.generic_string();
        run_step("motor\\eerecomp.exe " + std::string(kElf) + " --entries " + work + "/entradas.txt --overlays " + work + "/cenas --text-hook 17D140:5 --text-hook 17D258:4 --text-hook 189640:5 --text-hook 18AF00:5 --text-hook 18B0C0:5 --text-hook 18B1B0:5 --text-hook 18B7F0:5 --text-hook 18C340:5 --text-hook 18CA40:5 --text-hook 18CAE0:5 --text-hook 1E9D20:64 --text-hook 7CE380:65 --text-hook 1943EC:66 --out " + work + "/gerado", T("A tradução", "Translating the game code"));
        run_step("motor\\vurecomp.exe " + work + "/vu1 " + work + "/gerado", T("A tradução dos gráficos", "Translating the graphics programs"));
        std::ofstream(kWork / "traduzido.ok").close();
    }

    g_progress.step = 3;
    const std::vector<fs::path> sources = game_sources();
    const Ready kept(sources);
    compile_all(workers, sources, kept);

    g_progress.step = 4;
    try {
        link_game(sources, kept);
    } catch (...) {  // uma peca guardada pode ter estragado: na proxima tentativa faz todas de novo
        std::error_code ec;
        fs::remove(kReady / "lista.txt", ec);
        throw;
    }
    kept.keep();
    fs::create_directories("save");
    write_config(iso, textures);
    std::ofstream(kBuilt) << kVersion << "\n";
    std::error_code ec;
    if (!keep) fs::remove_all(kWork, ec);
    fs::remove(kLog, ec);
    // a 1.0.0-beta deixava estes na pasta principal; agora tudo fica em motor
    if (fs::exists("Montador.exe", ec))
        for (const char *old_file : {"Montador.exe", "un5.exe", "SDL2.dll", "wgpu_native.dll", "log_jogo.txt"}) fs::remove(old_file, ec);
}

bool game_ready() {
    std::error_code ec;
    std::string built;
    std::getline(std::ifstream(kBuilt) >> std::ws, built);
    return built == kVersion && fs::exists(kGame, ec) && fs::exists(kElf, ec);
}

float progress_part() {
    // quase todo o tempo e da compilacao: a barra acompanha ela
    const int step = g_progress.step;
    const std::size_t total = g_progress.total;
    if (step < 3 || !total) return 0.01f * static_cast<float>(step);
    return step == 3 ? 0.03f + 0.95f * static_cast<float>(g_progress.done) / static_cast<float>(total) : 0.99f;
}

// Abre o jogo e espera ele fechar, para quem nos abriu (launcher, atalho, Steam) saber que terminou.
// O "Reiniciar agora" do menu troca de processo: por isso a espera e pelo grupo, nao so pelo primeiro.
int play_game(const std::string &iso, bool skip_start_screen) {
    if (!iso.empty()) write_config(iso, {});
    if (skip_start_screen) SetEnvironmentVariableA("AMATERASU_JOGAR", "1");
    STARTUPINFOA start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION info{};
    char command[] = "motor\\un5.exe";
    if (!CreateProcessA(nullptr, command, nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &start, &info))
        fail(T("Não consegui abrir o jogo. O antivírus pode ter bloqueado o arquivo motor\\un5.exe.", "Could not open the game. The antivirus may have blocked the file motor\\un5.exe."));
    AssignProcessToJobObject(g_job, info.hProcess);
    AllowSetForegroundWindow(info.dwProcessId);
    ResumeThread(info.hThread);
    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD code = 0;
    GetExitCodeProcess(info.hProcess, &code);
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
    for (;;) {
        JOBOBJECT_BASIC_ACCOUNTING_INFORMATION left{};
        if (!QueryInformationJobObject(g_job, JobObjectBasicAccountingInformation, &left, sizeof left, nullptr) || !left.ActiveProcesses) break;
        Sleep(300);
    }
    return static_cast<int>(code);
}

// Montagem sem janela para o RecompLauncher: linhas "progress 0.4 Texto" e codigo de saida 0 quando da certo.
static int prepare(const std::string &iso, const std::string &textures, unsigned workers, bool keep) {
    const auto say = [](float part, const std::string &text) {
        std::printf("progress %.3f %s\n", static_cast<double>(part), text.c_str());
        std::fflush(stdout);
    };
    if (game_ready()) {
        write_config(iso, textures);
        say(1, "Already built");
        return 0;
    }
    std::atomic<bool> finished{false};
    std::thread reporter([&] {
        const char *names[] = {"Starting", "Reading your disc", "Translating the game to C++", "Compiling", "Putting it together"};
        std::string last;
        for (int quiet = 0; !finished; ++quiet, Sleep(500)) {
            const int step = std::clamp(g_progress.step.load(), 0, 4);
            std::string text = names[step];
            if (step == 3 && g_progress.minutes > 0) text += ", about " + std::to_string(g_progress.minutes) + " min left";
            char line[160];
            std::snprintf(line, sizeof line, "%.2f %s", static_cast<double>(progress_part()), text.c_str());
            if (line == last && quiet < 60) continue;
            last = line;
            quiet = 0;
            say(progress_part(), text);
        }
    });
    std::string error;
    try {
        build(iso, textures, workers, keep);
    } catch (const Failure &f) {
        error = f.text;
    } catch (const std::exception &e) {
        error = show(e.what());
    }
    finished = true;
    reporter.join();
    if (error.empty()) {
        say(1, "Ready to play");
        return 0;
    }
    std::printf("error: %s\n", error.c_str());
    std::fflush(stdout);
    std::error_code ec;
    if (!fs::exists(kLog, ec)) std::ofstream(kLog) << error << "\n";
    return 1;
}

int main(int argc, char **argv) {
    char self[4096];
    GetModuleFileNameA(nullptr, self, sizeof self);
    std::string iso, textures;
    unsigned workers = 0;
    bool keep = false, only_prepare = false, only_play = false, show_window = false;
    for (int i = 1; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--prepare") only_prepare = true;       // monta sem janela
        else if (a == "--play") only_play = true;        // vai direto para o jogo
        else if (a == "--montar") show_window = true;    // abre a janela mesmo com o jogo ja montado
        else if (a == "--manter") keep = true;
        else if (a == "--tarefas" && i + 1 < argc) workers = static_cast<unsigned>(std::atoi(argv[++i]));
        else if (a.rfind("--texturas=", 0) == 0) textures = a.substr(11);
        else if (a.rfind("--game=", 0) == 0) iso = a.substr(7);
        else if (a.rfind("--", 0) != 0) iso = a, show_window = true;  // ISO arrastada para cima do Amaterasu
    }
    g_job = CreateJobObjectA(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(g_job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    std::error_code ec;
    if (!iso.empty()) iso = fs::absolute(iso, ec).lexically_normal().make_preferred().string();
    fs::current_path(fs::path(self).parent_path(), ec);
    if (only_prepare) return prepare(iso, textures, workers, keep);
    if (show_window || !game_ready()) return run_window(iso);
    try {
        return play_game(iso, only_play || std::getenv("RECOMPLAUNCHER"));
    } catch (const Failure &f) {
        MessageBoxW(nullptr, fs::path(reinterpret_cast<const char8_t *>(f.text.c_str())).wstring().c_str(), L"Amaterasu", MB_OK | MB_ICONERROR);
        return 1;
    }
}
