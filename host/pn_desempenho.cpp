// [Projeto N] Ver pn_desempenho.hpp.
#include "pn_desempenho.hpp"

#include <atomic>
#include <chrono>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#endif

#include <SDL.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>

namespace pn_desempenho {
namespace {
std::mutex g_mutex;
std::array<float, 240> g_times{};
std::size_t g_at = 0, g_count = 0;
struct Second { Load load; unsigned frames = 0, late = 0; double worst = 0; };
std::deque<Second> g_seconds;  // ultimos 30
Second g_now;

std::uint32_t crc32(const std::string &d) {
    std::uint32_t c = ~0u;
    for (const char ch : d) {
        c ^= static_cast<std::uint8_t>(ch);
        for (int i = 0; i < 8; ++i) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1u)));
    }
    return ~c;
}
std::string read_file(const std::string &path, std::size_t most) {
    std::ifstream in(path, std::ios::binary);
    std::string s(std::istreambuf_iterator<char>(in), {});
    if (s.size() > most) s = s.substr(0, most / 4) + "\n[... cortado ...]\n" + s.substr(s.size() - most * 3 / 4);
    return s;
}
}  // namespace

void frame(double ms, bool late) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    g_times[g_at] = static_cast<float>(ms);
    g_at = (g_at + 1) % g_times.size();
    g_count = std::min(g_count + 1, g_times.size());
    ++g_now.frames;
    g_now.late += late;
    g_now.worst = std::max(g_now.worst, ms);
}

std::atomic<unsigned> g_shown{0};
std::atomic<double> g_screen_fps{0.0};
double g_late_sum = 0.0, g_late_worst = 0.0;
unsigned g_late_count = 0, g_late_bad = 0;
unsigned g_skipped = 0;
void between_late(double ms) {
    if (ms > 90.0) { ++g_skipped; return; }
    g_late_sum += ms, ++g_late_count, g_late_bad += ms > 3.0;
    g_late_worst = std::max(g_late_worst, ms);
}
void shown() {
    static auto start = std::chrono::steady_clock::now();
    ++g_shown;
    const auto now = std::chrono::steady_clock::now();
    const double s = std::chrono::duration<double>(now - start).count();
    if (s < 1.0) return;
    g_screen_fps = s < 3.0 ? g_shown.load() / s : 0.0;
    static int told = 0;
    if (++told % 30 == 5) std::fprintf(stderr, "[quadros] tela: %.0f por segundo, fora da hora: media %.1f ms, pior %.1f ms, %u de %u acima de 3 ms, pulados %u\n", g_screen_fps.load(), g_late_sum / std::max(1u, g_late_count), g_late_worst, g_late_bad, g_late_count, g_skipped);
    if (told % 30 == 5) g_late_sum = g_late_worst = 0.0, g_late_count = g_late_bad = g_skipped = 0;
    g_shown = 0;
    start = now;
}
double screen_fps() { return g_screen_fps.load(); }

void second(const Load &l) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    if (g_now.frames < 5) { g_now = {}; return; }  // menu aberto ou carregando
    g_now.load = l;
    g_seconds.push_back(g_now);
    if (g_seconds.size() > 30) g_seconds.pop_front();
    g_now = {};
}

namespace {
Heavy cause(const Load &l) {
    if (l.gpu >= 80.0) return Heavy::gpu;
    if (l.gpu < 1.0 && l.drawing >= 85.0 && l.game < 85.0) return Heavy::gpu;  // a placa nao conta o tempo dela: a fila parada diz
    if (std::max({l.game, l.geometry, l.drawing}) >= 85.0) return Heavy::processor;
    return l.gpu > std::max({l.game, l.geometry, l.drawing}) ? Heavy::gpu : Heavy::processor;
}
Summary sum(double target, std::size_t last) {
    Summary s;
    s.target = target;
    const std::size_t n = std::min(last, g_seconds.size());
    if (n < 3) return s;
    unsigned frames = 0, late = 0;
    for (std::size_t i = g_seconds.size() - n; i < g_seconds.size(); ++i) {
        const Second &x = g_seconds[i];
        frames += x.frames, late += x.late;
        s.worst_ms = std::max(s.worst_ms, x.worst);
        s.load.fps += x.load.fps, s.load.gpu += x.load.gpu, s.load.game += x.load.game, s.load.geometry += x.load.geometry, s.load.drawing += x.load.drawing;
        s.load.memory_mb = x.load.memory_mb;
    }
    const double k = 1.0 / static_cast<double>(n);
    s.load.fps *= k, s.load.gpu *= k, s.load.game *= k, s.load.geometry *= k, s.load.drawing *= k;
    s.fps = s.load.fps;
    s.late_percent = frames ? 100.0 * late / frames : 0.0;
    s.ready = true;
    if (s.fps < target * 0.96 || s.late_percent > 3.0) s.heavy = cause(s.load);
    return s;
}
}  // namespace

Summary summary(double target) { const std::lock_guard<std::mutex> lock(g_mutex); return sum(target, 20); }

bool struggling(double target) {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return g_seconds.size() >= 15 && sum(target, 15).fps < target * 0.90;
}

void reset() { const std::lock_guard<std::mutex> lock(g_mutex); g_seconds.clear(); g_now = {}; }

std::vector<float> history() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    std::vector<float> v;
    for (std::size_t i = 0; i < g_count; ++i) v.push_back(g_times[(g_at + g_times.size() - g_count + i) % g_times.size()]);
    return v;
}

// [Projeto N] Windows: sem economia de energia neste programa (em processador com nucleos lentos o jogo ia parar neles) e um
// pouco na frente dos programas em segundo plano
void prefer_speed() {
#ifdef _WIN32
    struct State { ULONG version, control, state; } off{1, 1, 0};  // PROCESS_POWER_THROTTLING_EXECUTION_SPEED desligado
    using Fn = BOOL(WINAPI *)(HANDLE, int, LPVOID, DWORD);
    if (const auto set = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "SetProcessInformation"))))
        set(GetCurrentProcess(), 4 /* ProcessPowerThrottling */, &off, sizeof off);
    SetPriorityClass(GetCurrentProcess(), ABOVE_NORMAL_PRIORITY_CLASS);
#endif
}

std::string log_line() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    const Summary s = sum(60.0, 30);
    if (!s.ready) return {};
    char t[160];
    std::snprintf(t, sizeof t, ", ocupacao: placa %.0f%% jogo %.0f%% geometria %.0f%% desenho %.0f%%, memoria %.0f MB", s.load.gpu, s.load.game, s.load.geometry, s.load.drawing, s.load.memory_mb);
    return t;
}

std::string clean(const std::string &text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        std::size_t skip = 0;
        for (const char *mark : {"\\Users\\", "/Users/", "/home/", "\\users\\"}) {
            const std::size_t n = std::strlen(mark);
            if (text.compare(i, n, mark) == 0) { skip = n; break; }
        }
        if (!skip) { out += text[i++]; continue; }
        out.append(text, i, skip);
        out += "...";
        i += skip;
        while (i < text.size() && text[i] != '\\' && text[i] != '/' && text[i] != '\n' && text[i] != '\r' && text[i] != '"') ++i;
    }
    return out;
}

std::string machine() {
    std::string s;
    char t[160];
#ifdef _WIN32
    using Fn = LONG(WINAPI *)(OSVERSIONINFOW *);
    OSVERSIONINFOW v{};
    v.dwOSVersionInfoSize = sizeof v;
    if (const auto get = reinterpret_cast<Fn>(reinterpret_cast<void *>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")))) get(&v);
    std::snprintf(t, sizeof t, "Windows %lu.%lu.%lu\n", v.dwMajorVersion, v.dwMinorVersion, v.dwBuildNumber);
    s += t;
    char cpu[128] = "";
    DWORD size = sizeof cpu;
    RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString", RRF_RT_REG_SZ, nullptr, cpu, &size);
    s += std::string("Processador: ") + cpu + "\n";
#else
    s += "Linux\n";
#endif
    std::snprintf(t, sizeof t, "Nucleos: %d\nMemoria: %d MB\n", SDL_GetCPUCount(), SDL_GetSystemRAM());
    return s + t;
}

std::string write_report(const std::string &system_text) {
    std::fflush(stderr);
    const std::vector<std::pair<std::string, std::string>> files = {
        {"sistema.txt", clean(system_text)},
        {"config.ini", clean(read_file("config.ini", 1u << 20))},
        {"jogo.log", clean(read_file("logs/jogo.log", 8u << 20))},
        {"jogo_anterior.log", clean(read_file("logs/jogo_anterior.log", 8u << 20))},
        {"montagem.log", clean(read_file("logs/montagem.log", 2u << 20))}};
    const std::time_t now = std::time(nullptr);
    const std::tm tm = *std::localtime(&now);
    char name[80];
    std::strftime(name, sizeof name, "relatos/amaterasu_%Y-%m-%d_%H-%M-%S.zip", &tm);
    std::error_code ec;
    std::filesystem::create_directories("relatos", ec);
    // zip sem compressao: poucos arquivos pequenos, e qualquer programa abre
    std::string zip, index;
    const auto put = [](std::string &o, std::uint32_t v, int bytes) { for (int i = 0; i < bytes; ++i) o += static_cast<char>(v >> (8 * i)); };
    const std::uint32_t date = static_cast<std::uint32_t>(((tm.tm_year - 80) << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday), hour = static_cast<std::uint32_t>((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
    unsigned count = 0;
    for (const auto &[file, data] : files) {
        if (data.empty()) continue;
        const std::uint32_t crc = crc32(data), size = static_cast<std::uint32_t>(data.size()), at = static_cast<std::uint32_t>(zip.size());
        std::string common;
        put(common, 20, 2), put(common, 0, 2), put(common, 0, 2), put(common, hour, 2), put(common, date, 2), put(common, crc, 4), put(common, size, 4), put(common, size, 4);
        put(common, static_cast<std::uint32_t>(file.size()), 2), put(common, 0, 2);
        zip += "PK\x03\x04" + common + file + data;
        index += "PK\x01\x02";
        put(index, 20, 2);
        index += common;
        put(index, 0, 2), put(index, 0, 2), put(index, 0, 2), put(index, 0, 4), put(index, at, 4);
        index += file;
        ++count;
    }
    const std::uint32_t start = static_cast<std::uint32_t>(zip.size());
    zip += index + "PK\x05\x06";
    put(zip, 0, 4), put(zip, count, 2), put(zip, count, 2), put(zip, static_cast<std::uint32_t>(index.size()), 4), put(zip, start, 4), put(zip, 0, 2);
    std::ofstream out(name, std::ios::binary);
    out.write(zip.data(), static_cast<std::streamsize>(zip.size()));
    out.close();
    return out ? name : std::string();
}

void show_file(const std::string &path) {
#ifdef _WIN32
    const std::wstring full = std::filesystem::absolute(path).make_preferred().wstring();
    ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + full + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
#else
    std::fprintf(stderr, "[pn] arquivo: %s\n", path.c_str());
#endif
}

void open_page(const char *url) {
    if (SDL_OpenURL(url) != 0) std::fprintf(stderr, "[pn] nao consegui abrir %s\n", url);
}

}  // namespace pn_desempenho
