// [Projeto N] Ver pn_rede.hpp.
#include "pn_rede.hpp"
#include "versao.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#else
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

namespace pn_rede {

const char *const kReleases = "https://github.com/benhuroliveira8-gif/amaterasu-naruto-un5/releases/latest";

namespace {
std::mutex g_mutex;
std::string g_newer;

std::string download() {
#ifdef _WIN32
    const HMODULE m = LoadLibraryW(L"winhttp.dll");
    if (!m) return {};
    const auto get = [&](const char *n) { return reinterpret_cast<void *>(GetProcAddress(m, n)); };
    const auto open = reinterpret_cast<decltype(&WinHttpOpen)>(get("WinHttpOpen"));
    const auto connect = reinterpret_cast<decltype(&WinHttpConnect)>(get("WinHttpConnect"));
    const auto request = reinterpret_cast<decltype(&WinHttpOpenRequest)>(get("WinHttpOpenRequest"));
    const auto send = reinterpret_cast<decltype(&WinHttpSendRequest)>(get("WinHttpSendRequest"));
    const auto receive = reinterpret_cast<decltype(&WinHttpReceiveResponse)>(get("WinHttpReceiveResponse"));
    const auto read = reinterpret_cast<decltype(&WinHttpReadData)>(get("WinHttpReadData"));
    const auto close = reinterpret_cast<decltype(&WinHttpCloseHandle)>(get("WinHttpCloseHandle"));
    const auto times = reinterpret_cast<decltype(&WinHttpSetTimeouts)>(get("WinHttpSetTimeouts"));
    if (!open || !connect || !request || !send || !receive || !read || !close || !times) return {};
    std::string out;
    const HINTERNET s = open(L"Amaterasu", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!s) return {};
    times(s, 8000, 8000, 8000, 8000);
    if (const HINTERNET c = connect(s, L"api.github.com", INTERNET_DEFAULT_HTTPS_PORT, 0)) {
        if (const HINTERNET r = request(c, L"GET", L"/repos/benhuroliveira8-gif/amaterasu-naruto-un5/releases/latest", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)) {
            if (send(r, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && receive(r, nullptr)) {
                char part[4096];
                DWORD n = 0;
                while (out.size() < (1u << 20) && read(r, part, sizeof part, &n) && n) out.append(part, n);
            }
            close(r);
        }
        close(c);
    }
    close(s);
    return out;
#else
    return {};
#endif
}
}  // namespace

std::string tag_of(const std::string &json) {
    const std::size_t k = json.find("\"tag_name\"");
    if (k == std::string::npos) return {};
    const std::size_t a = json.find('"', json.find(':', k));
    const std::size_t b = a == std::string::npos ? a : json.find('"', a + 1);
    if (b == std::string::npos || b - a > 40) return {};
    std::string t = json.substr(a + 1, b - a - 1);
    if (!t.empty() && t[0] == 'v') t.erase(0, 1);
    return t;
}

// 1.10.0 > 1.9.9; com os numeros iguais, a publicada vale mais que uma de teste
bool is_newer(const std::string &found, const std::string &mine) {
    int a[3] = {}, b[3] = {};
    if (std::sscanf(found.c_str(), "%d.%d.%d", &a[0], &a[1], &a[2]) != 3 || std::sscanf(mine.c_str(), "%d.%d.%d", &b[0], &b[1], &b[2]) != 3) return false;
    for (int i = 0; i < 3; ++i)
        if (a[i] != b[i]) return a[i] > b[i];
    return mine.find("teste") != std::string::npos && found.find("teste") == std::string::npos;
}

void check_version() {
    static std::atomic<bool> once{false};
    if (once.exchange(true)) return;
    std::thread([] {
        std::string json;
        if (const char *file = std::getenv("PN_VERSAO_JSON")) {  // teste
            std::ifstream in(file, std::ios::binary);
            json.assign(std::istreambuf_iterator<char>(in), {});
        } else json = download();
        const std::string tag = tag_of(json);
        std::fprintf(stderr, "[pn] versao publicada: %s\n", tag.empty() ? "(sem resposta)" : tag.c_str());
        if (!is_newer(tag, AMATERASU_VERSAO)) return;
        const std::lock_guard<std::mutex> lock(g_mutex);
        g_newer = tag;
    }).detach();
}

std::string newer_version() {
    const std::lock_guard<std::mutex> lock(g_mutex);
    return g_newer;
}

// ---------------------------------------------------------------- Discord (IPC local: um cano nomeado, sem internet)
namespace {
std::string app_id() {
    if (const char *id = std::getenv("AMATERASU_DISCORD")) return id;
    return AMATERASU_DISCORD_ID;
}

struct Pipe {
#ifdef _WIN32
    HANDLE h = INVALID_HANDLE_VALUE;
    bool ok() const { return h != INVALID_HANDLE_VALUE; }
    bool open() {
        for (int i = 0; i < 10 && !ok(); ++i) h = CreateFileA(("\\\\.\\pipe\\discord-ipc-" + std::to_string(i)).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        return ok();
    }
    bool write(const void *d, std::uint32_t n) { DWORD done = 0; return WriteFile(h, d, n, &done, nullptr) && done == n; }
    void drain() {  // as respostas do Discord nao interessam, mas nao podem encher o cano
        DWORD have = 0;
        char part[1024];
        while (PeekNamedPipe(h, nullptr, 0, nullptr, &have, nullptr) && have)
            if (DWORD n = 0; !ReadFile(h, part, std::min<DWORD>(have, sizeof part), &n, nullptr) || !n) break;
    }
    void close() { if (ok()) CloseHandle(h); h = INVALID_HANDLE_VALUE; }
#else
    int h = -1;
    bool ok() const { return h >= 0; }
    bool open() {
        const char *dir = std::getenv("XDG_RUNTIME_DIR");
        for (int i = 0; i < 10 && !ok(); ++i) {
            sockaddr_un a{};
            a.sun_family = AF_UNIX;
            std::snprintf(a.sun_path, sizeof a.sun_path, "%s/discord-ipc-%d", dir ? dir : "/tmp", i);
            h = ::socket(AF_UNIX, SOCK_STREAM, 0);
            if (h >= 0 && ::connect(h, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0) close();
        }
        return ok();
    }
    bool write(const void *d, std::uint32_t n) { return ::send(h, d, n, MSG_NOSIGNAL) == static_cast<ssize_t>(n); }
    void drain() { char part[1024]; while (::recv(h, part, sizeof part, MSG_DONTWAIT) > 0) {} }
    void close() { if (ok()) ::close(h); h = -1; }
#endif
    bool send(std::uint32_t op, const std::string &json) {
        std::vector<char> d(8 + json.size());
        const std::uint32_t n = static_cast<std::uint32_t>(json.size());
        std::memcpy(d.data(), &op, 4);
        std::memcpy(d.data() + 4, &n, 4);
        std::memcpy(d.data() + 8, json.data(), json.size());
        return write(d.data(), static_cast<std::uint32_t>(d.size()));
    }
};

std::string json_text(const std::string &s) {
    std::string o = "\"";
    for (const char c : s) {
        if (c == '"' || c == '\\') o += '\\';
        if (static_cast<unsigned char>(c) >= 32) o += c;
    }
    return o + "\"";
}

std::mutex g_say_mutex;
std::condition_variable g_say;
bool g_on = false, g_changed = false, g_running = false;
std::string g_details, g_state;

void discord_thread() {
    const std::string id = app_id();
    const long long since = static_cast<long long>(std::time(nullptr));
#ifdef _WIN32
    const unsigned long pid = GetCurrentProcessId();
#else
    const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
    Pipe pipe;
    unsigned turn = 0;
    for (;;) {
        bool on;
        std::string details, state;
        {
            std::unique_lock<std::mutex> lock(g_say_mutex);
            g_say.wait_for(lock, std::chrono::seconds(15), [] { return g_changed; });
            g_changed = false;
            on = g_on, details = g_details, state = g_state;
        }
        if (!on) { pipe.close(); continue; }  // fechar o cano ja apaga o status
        if (!pipe.ok()) {
            if (!pipe.open()) continue;  // Discord fechado: tenta de novo depois
            if (!pipe.send(0, "{\"v\":1,\"client_id\":" + json_text(id) + "}")) { pipe.close(); continue; }
            std::this_thread::sleep_for(std::chrono::milliseconds(400));
        }
        pipe.drain();
        const std::string activity = "{\"cmd\":\"SET_ACTIVITY\",\"nonce\":\"" + std::to_string(++turn) + "\",\"args\":{\"pid\":" + std::to_string(pid) + ",\"activity\":{\"details\":" + json_text(details) +
                                     ",\"state\":" + json_text(state) + ",\"timestamps\":{\"start\":" + std::to_string(since) + "}}}}";
        if (!pipe.send(1, activity)) pipe.close();
        std::this_thread::sleep_for(std::chrono::seconds(4));  // o Discord aceita poucas mudancas por minuto
    }
}
}  // namespace

bool discord_possible() { return !app_id().empty(); }

void discord(bool on, const std::string &details, const std::string &state) {
    if (!discord_possible()) return;
    const std::lock_guard<std::mutex> lock(g_say_mutex);
    if (on == g_on && details == g_details && state == g_state) return;
    g_on = on, g_details = details, g_state = state, g_changed = true;
    if (on && !g_running) {
        g_running = true;
        std::thread(discord_thread).detach();
    }
    g_say.notify_one();
}

}  // namespace pn_rede
