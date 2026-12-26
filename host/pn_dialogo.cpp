// [Projeto N] Ver pn_dialogo.hpp.
#include "pn_dialogo.hpp"

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#include <shobjidl.h>
#include <SDL_syswm.h>
#endif

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>

namespace pn_dialogo {
namespace {
std::atomic<int> g_step{0};  // 0 = nada, 1 = aberta, 2 = respondida
std::filesystem::path g_answer;
Done g_done;

#ifdef _WIN32
HWND handle(SDL_Window *w) {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    return w && SDL_GetWindowWMInfo(w, &info) ? info.info.win.window : nullptr;
}
std::filesystem::path ask(HWND owner, bool folder, const std::wstring &title, const std::wstring &name, const std::wstring &filter) {
    std::filesystem::path out;
    IFileOpenDialog *d = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(FileOpenDialog), nullptr, CLSCTX_INPROC_SERVER, __uuidof(IFileOpenDialog), reinterpret_cast<void **>(&d)))) return out;
    DWORD flags = 0;
    d->GetOptions(&flags);
    d->SetOptions(flags | FOS_FORCEFILESYSTEM | FOS_NOCHANGEDIR | (folder ? FOS_PICKFOLDERS : FOS_FILEMUSTEXIST));
    d->SetTitle(title.c_str());
    const COMDLG_FILTERSPEC spec[] = {{name.c_str(), filter.c_str()}, {L"*.*", L"*.*"}};
    if (!folder) d->SetFileTypes(2, spec);
    IShellItem *item = nullptr;
    if (SUCCEEDED(d->Show(owner)) && SUCCEEDED(d->GetResult(&item))) {
        PWSTR p = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &p))) { out = p; CoTaskMemFree(p); }
        item->Release();
    }
    d->Release();
    return out;
}
#endif

void start(SDL_Window *owner, bool folder, const wchar_t *title, const wchar_t *name, const wchar_t *filter, Done done) {
    if (g_step != 0) return;
    g_done = std::move(done);
    g_step = 1;
#ifdef _WIN32
    const HWND h = handle(owner);
    std::thread([h, folder, t = std::wstring(title), n = std::wstring(name), f = std::wstring(filter)] {
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        g_answer = ask(h, folder, t, n, f);
        if (SUCCEEDED(com)) CoUninitialize();
        g_step = 2;
    }).detach();
#else
    (void)owner; (void)title; (void)name; (void)filter;
    const char *t = std::getenv(folder ? "PN_ESCOLHE_PASTA" : "PN_ESCOLHE_ARQUIVO");  // teste
    std::thread([p = std::filesystem::path(t ? t : "")] { SDL_Delay(1500); g_answer = p; g_step = 2; }).detach();
#endif
}
}  // namespace

void file(SDL_Window *owner, const wchar_t *title, const wchar_t *name, const wchar_t *filter, Done done) { start(owner, false, title, name, filter, std::move(done)); }
void folder(SDL_Window *owner, const wchar_t *title, Done done) { start(owner, true, title, L"", L"", std::move(done)); }
bool open() { return g_step == 1; }
void poll() {
    if (g_step != 2) return;
    const Done f = std::move(g_done);
    const std::filesystem::path p = std::move(g_answer);
    g_done = nullptr;
    g_answer.clear();
    g_step = 0;
    if (f) f(p);
}
}  // namespace pn_dialogo
