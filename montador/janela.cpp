// A janela do Montador: Dear ImGui sobre o SDL_Renderer, por cima do fundo animado de arte.cpp.
#include "montador.hpp"
#include "arte.hpp"
#include "idioma.hpp"
#include "../host/versao.hpp"
#include "../host/pn_controle.hpp"

#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>

#include "../third_party/imgui/backends/imgui_impl_sdl2.h"
#include "../third_party/imgui/imgui.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>

namespace {

enum class Page { setup, building, done, error };

SDL_Window *g_window = nullptr;
SDL_Renderer *g_renderer = nullptr;
ImFont *g_text = nullptr, *g_bold = nullptr, *g_title = nullptr;
float g_s = 1.0f;  // pontos da arte (1120 x 660) para pontos da tela
Page g_page = Page::setup;
std::string g_iso, g_iso_error, g_pack, g_pack_error, g_failure;
bool g_quit = false, g_ask_stop = false, g_close_after = false;
bool g_iso_ok = false;
std::thread g_worker;
std::atomic<int> g_result{0};  // 0 = trabalhando, 1 = pronto, 2 = erro, 3 = parado
Uint32 g_started = 0;

constexpr ImU32 kFire = IM_COL32(255, 122, 36, 255), kFireHot = IM_COL32(255, 150, 66, 255), kFireDim = IM_COL32(214, 88, 18, 255), kBone = IM_COL32(244, 239, 230, 255),
                kSoft = IM_COL32(186, 178, 170, 255), kFaint = IM_COL32(132, 124, 120, 255), kOk = IM_COL32(126, 205, 140, 255), kBad = IM_COL32(255, 128, 110, 255),
                kPanel = IM_COL32(16, 14, 18, 205), kPanelHot = IM_COL32(34, 26, 26, 225), kEdge = IM_COL32(255, 220, 190, 30);

HWND owner() {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    return SDL_GetWindowWMInfo(g_window, &info) ? info.info.win.window : nullptr;
}

// ---------------- desenho (ImGui -> SDL_Renderer) ----------------
void update_texture(ImTextureData *tex) {
    if (tex->Status == ImTextureStatus_WantCreate) {
        SDL_Texture *t = SDL_CreateTexture(g_renderer, SDL_PIXELFORMAT_ABGR8888, SDL_TEXTUREACCESS_STATIC, tex->Width, tex->Height);
        SDL_UpdateTexture(t, nullptr, tex->GetPixels(), tex->GetPitch());
        SDL_SetTextureBlendMode(t, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(t, SDL_ScaleModeLinear);
        tex->SetTexID(reinterpret_cast<ImTextureID>(t));
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantUpdates) {
        for (const ImTextureRect &r : tex->Updates) {
            const SDL_Rect rect{r.x, r.y, r.w, r.h};
            SDL_UpdateTexture(reinterpret_cast<SDL_Texture *>(tex->TexID), &rect, tex->GetPixelsAt(r.x, r.y), tex->GetPitch());
        }
        tex->SetStatus(ImTextureStatus_OK);
    } else if (tex->Status == ImTextureStatus_WantDestroy) {
        SDL_DestroyTexture(reinterpret_cast<SDL_Texture *>(tex->TexID));
        tex->SetTexID(ImTextureID_Invalid);
        tex->SetStatus(ImTextureStatus_Destroyed);
    }
}

void render(ImDrawData *data) {
    if (data->Textures)
        for (ImTextureData *tex : *data->Textures)
            if (tex->Status != ImTextureStatus_OK) update_texture(tex);
    for (const ImDrawList *list : data->CmdLists)
        for (const ImDrawCmd &cmd : list->CmdBuffer) {
            if (cmd.UserCallback) continue;
            const SDL_Rect clip{static_cast<int>(cmd.ClipRect.x), static_cast<int>(cmd.ClipRect.y), static_cast<int>(cmd.ClipRect.z - cmd.ClipRect.x),
                                static_cast<int>(cmd.ClipRect.w - cmd.ClipRect.y)};
            if (clip.w <= 0 || clip.h <= 0) continue;
            SDL_RenderSetClipRect(g_renderer, &clip);
            const ImDrawVert *v = list->VtxBuffer.Data + cmd.VtxOffset;
            SDL_RenderGeometryRaw(g_renderer, reinterpret_cast<SDL_Texture *>(cmd.GetTexID()), &v->pos.x, sizeof(ImDrawVert),
                                  reinterpret_cast<const SDL_Color *>(&v->col), sizeof(ImDrawVert), &v->uv.x, sizeof(ImDrawVert),
                                  list->VtxBuffer.Size - static_cast<int>(cmd.VtxOffset), list->IdxBuffer.Data + cmd.IdxOffset, static_cast<int>(cmd.ElemCount), sizeof(ImDrawIdx));
        }
    SDL_RenderSetClipRect(g_renderer, nullptr);
}


// ---------------- pecas ----------------
ImVec2 at(float x, float y) { return ImVec2(x * g_s, y * g_s); }
ImDrawList *paint() { return ImGui::GetWindowDrawList(); }
ImU32 alpha(ImU32 c, float a) { return (c & 0x00FFFFFFu) | static_cast<ImU32>(static_cast<float>(c >> 24) * std::clamp(a, 0.0f, 1.0f)) << 24; }

// Texto em pontos da arte; devolve a altura usada. wrap = largura para quebrar a linha.
float put(ImFont *font, float size, float x, float y, ImU32 color, const std::string &text, float wrap = 0) {
    paint()->AddText(font, size * g_s, at(x, y), color, text.c_str(), nullptr, wrap * g_s);
    return font->CalcTextSizeA(size * g_s, FLT_MAX, wrap * g_s, text.c_str()).y / g_s;
}
float width_of(ImFont *font, float size, const std::string &text) { return font->CalcTextSizeA(size * g_s, FLT_MAX, 0, text.c_str()).x / g_s; }
void put_center(ImFont *font, float size, float x, float y, ImU32 color, const std::string &text) { put(font, size, x - width_of(font, size, text) / 2, y, color, text); }

// quanto o mouse (ou o teclado, ou o controle) esta sobre a peca, com transicao
float warmth(bool on) {
    float *v = ImGui::GetStateStorage()->GetFloatRef(ImGui::GetItemID(), 0);
    return *v += ((on ? 1.0f : 0.0f) - *v) * std::min(1.0f, ImGui::GetIO().DeltaTime * 14.0f);
}
ImVec4 lerp(ImVec4 a, ImVec4 b, float k) { return ImVec4(a.x + (b.x - a.x) * k, a.y + (b.y - a.y) * k, a.z + (b.z - a.z) * k, a.w + (b.w - a.w) * k); }
ImU32 blend(ImU32 a, ImU32 b, float k) { return ImGui::ColorConvertFloat4ToU32(lerp(ImGui::ColorConvertU32ToFloat4(a), ImGui::ColorConvertU32ToFloat4(b), k)); }

bool hit(const char *id, float x, float y, float w, float h, float *warm) {
    ImGui::SetCursorPos(at(x, y));
    const bool pressed = ImGui::InvisibleButton(id, at(w, h), ImGuiButtonFlags_EnableNav);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    *warm = warmth(ImGui::IsItemHovered() || (ImGui::IsItemFocused() && ImGui::GetIO().NavVisible));
    return pressed;
}

// O botao principal tem as pontas cortadas, como uma lamina.
bool blade(const char *id, const std::string &label, float x, float y, float w, float h, bool strong, bool enabled = true) {
    float k = 0;
    ImGui::BeginDisabled(!enabled);
    const bool pressed = hit(id, x, y, w, h, &k);
    ImGui::EndDisabled();
    const float cut = h * 0.30f;
    const ImVec2 shape[] = {at(x + cut, y), at(x + w, y), at(x + w, y + h - cut), at(x + w - cut, y + h), at(x, y + h), at(x, y + cut)};
    if (strong && enabled) {
        paint()->AddConvexPolyFilled(shape, 6, blend(kFire, kFireHot, k));
    } else {
        paint()->AddConvexPolyFilled(shape, 6, enabled ? blend(kPanel, kPanelHot, k) : IM_COL32(42, 36, 36, 200));
        paint()->AddPolyline(shape, 6, enabled ? blend(IM_COL32(255, 225, 200, 70), kFireHot, k) : kEdge, ImDrawFlags_Closed, std::max(1.0f, 1.2f * g_s));
    }
    const float size = strong ? 23.0f : 18.0f;
    put_center(g_bold, size, x + w / 2, y + (h - size * 1.2f) / 2, !enabled ? kFaint : strong ? IM_COL32(28, 12, 4, 255) : kBone, label);
    return pressed && enabled;
}

bool link(const char *id, const std::string &label, float x, float y, float *next = nullptr) {
    const float w = width_of(g_text, 16, label);
    float k = 0;
    const bool pressed = hit(id, x - 4, y - 4, w + 8, 27, &k);
    put(g_text, 16, x, y, blend(kSoft, kFireHot, k), label);
    paint()->AddLine(at(x, y + 19.5f), at(x + w * k, y + 19.5f), kFireHot, std::max(1.0f, g_s));
    if (next) *next = x + w + 26;
    return pressed;
}

enum class Mark { disc, picture, check, cross, wait };
void mark(Mark m, float x, float y, float r, ImU32 c) {
    const float t = std::max(1.0f, r * 0.17f * g_s);
    ImDrawList *d = paint();
    switch (m) {
    case Mark::disc: d->AddCircle(at(x, y), r * g_s, c, 40, t); d->AddCircle(at(x, y), r * 0.30f * g_s, c, 20, t); d->PathArcTo(at(x, y), r * 0.66f * g_s, -1.35f, -0.35f, 12); d->PathStroke(c, 0, t); break;
    case Mark::picture: {
        d->AddRect(at(x - r, y - r * 0.8f), at(x + r, y + r * 0.8f), c, r * 0.2f * g_s, 0, t);
        const ImVec2 hill[] = {at(x - r * 0.75f, y + r * 0.45f), at(x - r * 0.15f, y - r * 0.15f), at(x + r * 0.2f, y + r * 0.2f), at(x + r * 0.45f, y - r * 0.05f), at(x + r * 0.78f, y + r * 0.4f)};
        d->AddPolyline(hill, 5, c, 0, t);
        break;
    }
    case Mark::check: { const ImVec2 v[] = {at(x - r * 0.75f, y + r * 0.02f), at(x - r * 0.2f, y + r * 0.55f), at(x + r * 0.8f, y - r * 0.55f)}; d->AddPolyline(v, 3, c, 0, t * 1.5f); break; }
    case Mark::cross: d->AddLine(at(x - r * 0.6f, y - r * 0.6f), at(x + r * 0.6f, y + r * 0.6f), c, t * 1.4f); d->AddLine(at(x + r * 0.6f, y - r * 0.6f), at(x - r * 0.6f, y + r * 0.6f), c, t * 1.4f); break;
    case Mark::wait: { const float a = static_cast<float>(ImGui::GetTime()) * 4.5f; d->PathArcTo(at(x, y), r * 0.75f * g_s, a, a + 4.2f, 24); d->PathStroke(c, 0, t * 1.3f); break; }
    }
}

// caminho comprido: mostra o fim, que e a parte que diferencia
std::string fit(const std::string &text, float size, float width) {
    if (width_of(g_text, size, text) <= width) return text;
    std::size_t from = 0;
    while (from < text.size() && width_of(g_text, size, "..." + text.substr(from)) > width) {
        ++from;
        while (from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80) ++from;
    }
    return "..." + text.substr(from);
}

constexpr float kLeft = 60, kColumn = 470;

// Um cartao de escolha: clicar em qualquer parte dele abre a janela de arquivos.
bool card(const char *id, Mark m, const std::string &title, const std::string &detail, ImU32 color, bool chosen, float y, float h) {
    float k = 0;
    const bool pressed = hit(id, kLeft, y, kColumn, h, &k);
    paint()->AddRectFilled(at(kLeft, y), at(kLeft + kColumn, y + h), blend(kPanel, kPanelHot, k), 8 * g_s);
    paint()->AddRect(at(kLeft, y), at(kLeft + kColumn, y + h), blend(kEdge, alpha(kFireHot, 0.7f), k), 8 * g_s, 0, std::max(1.0f, g_s));
    mark(chosen ? Mark::check : m, kLeft + 35, y + h / 2, 13, chosen ? kOk : blend(kSoft, kFireHot, k));
    const std::string action = chosen ? T("Trocar", "Change") : T("Escolher", "Choose");
    const float aw = width_of(g_bold, 16, action);
    put(g_bold, 16, kLeft + kColumn - 22 - aw, y + h / 2 - 10, blend(kFire, kFireHot, k), action);
    const float room = kColumn - 72 - aw - 44;
    const float lines = g_text->CalcTextSizeA(16 * g_s, FLT_MAX, room * g_s, detail.c_str()).y / g_s;
    const float top = y + (h - 24 - lines) / 2 - 1;
    put(g_bold, 19, kLeft + 70, top, kBone, title);
    put(g_text, 16, kLeft + 70, top + 25, color, detail, room);
    return pressed;
}

ITaskbarList3 *g_bar = nullptr;
void set_taskbar(int mode, float part) {  // o icone na barra do Windows tambem mostra o andamento. 0 nada, 1 andando, 2 erro
    if (!g_bar) return;
    g_bar->SetProgressState(owner(), mode == 0 ? TBPF_NOPROGRESS : mode == 1 ? TBPF_NORMAL : TBPF_ERROR);
    if (mode == 1) g_bar->SetProgressValue(owner(), static_cast<ULONGLONG>(part * 1000), 1000);
}

// ---------------- escolhas ----------------
void set_iso(const std::string &path) {
    g_iso = path;
    g_iso_error.clear();
    g_iso_ok = false;
    try {
        check_iso(path);
        g_iso_ok = true;
    } catch (const Failure &f) {
        g_iso_error = f.text;
    } catch (const std::exception &e) {
        g_iso_error = show(e.what());
    }
}

void set_pack(const std::string &path) {
    if (is_texture_pack(path)) {
        g_pack = path;
        g_pack_error.clear();
    } else {
        g_pack_error = T("Essa pasta não tem texturas no formato do PCSX2. Se o pacote estiver em .zip ou .7z, extraia antes.", "That folder has no textures in the PCSX2 format. If the pack is a .zip or .7z file, extract it first.");
    }
}

void choose_iso() {
    char path[4096] = "";
    OPENFILENAMEA dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = owner();
    dialog.lpstrFilter = english() ? "Disc image (*.iso)\0*.iso\0All files\0*.*\0" : "Imagem do disco (*.iso)\0*.iso\0Todos os arquivos\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = sizeof path;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (GetOpenFileNameA(&dialog)) set_iso(path);
}

void choose_pack() {
    BROWSEINFOW browse{};
    browse.hwndOwner = owner();
    browse.lpszTitle = english() ? L"Choose the folder of the HD texture pack (already extracted)" : L"Escolha a pasta do pacote de texturas HD (j\u00e1 extra\u00edda)";
    browse.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE | BIF_NONEWFOLDERBUTTON;
    char path[MAX_PATH] = "";
    if (LPITEMIDLIST item = SHBrowseForFolderW(&browse)) {
        const bool ok = SHGetPathFromIDListA(item, path);
        CoTaskMemFree(item);
        if (ok) set_pack(path);
    }
}

void start_build() {
    g_page = Page::building;
    g_result = 0;
    g_cancel = false;
    g_progress.step = 1;
    g_progress.done = g_progress.total = 0;
    g_progress.minutes = -1;
    g_started = SDL_GetTicks();
    SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED);  // o PC nao dorme no meio da montagem
    g_worker = std::thread([iso = g_iso, pack = g_pack] {
        int result = 2;
        std::string text;
        try {
            build(iso, pack, 0, false);
            result = 1;
        } catch (const Cancelled &) {
            result = 3;
        } catch (const Failure &f) {
            text = f.text;
        } catch (const std::exception &e) {
            text = show(e.what());
        }
        g_failure = text;
        g_result = g_cancel && result != 1 ? 3 : result;
    });
}

void check_worker() {
    if (g_page != Page::building || g_result == 0) return;
    g_worker.join();
    SetThreadExecutionState(ES_CONTINUOUS);
    set_taskbar(g_result == 2 ? 2 : 0, 1);
    g_page = g_result == 1 ? Page::done : g_result == 2 ? Page::error : Page::setup;
    SDL_FlashWindow(g_window, SDL_FLASH_UNTIL_FOCUSED);
    if (g_close_after) g_quit = true;
}

bool g_play = false;  // fecha a janela e abre o jogo
void play() { g_play = g_quit = true; }

// ---------------- telas ----------------
void heading(const std::string &title, float y) { put(g_bold, 30, kLeft, y, kBone, title); }

void footer() {
    float x = kLeft;
    if (link("projeto", T("Página do projeto", "Project page"), x, 612, &x)) ShellExecuteW(owner(), L"open", L"https://github.com/benhuroliveira8-gif/amaterasu-naruto-un5", nullptr, nullptr, SW_SHOWNORMAL);
    if (link("ajuda", T("Como usar", "How to use"), x, 612, &x)) ShellExecuteA(owner(), "open", english() ? "README.txt" : "LEIA-ME.txt", nullptr, nullptr, SW_SHOWNORMAL);
    if (link("creditos", T("Créditos", "Credits"), x, 612, &x)) ShellExecuteA(owner(), "open", "creditos\\CREDITOS.txt", nullptr, nullptr, SW_SHOWNORMAL);
    if (link("idioma", english() ? "Português" : "English", x, 612, &x)) {
        save_language(!english());
        if (!g_iso.empty()) set_iso(g_iso);  // a mensagem do disco no idioma novo
    }
}

void news() {
    const char *lines[] = {T("Qualidade ajustada ao seu PC, com página de desempenho", "Quality matched to your PC, with a performance page"),
                           T("Visual melhorado, com antes e depois na mesma cena", "Enhanced visuals, with before and after in the same scene"),
                           T("Atualizações rápidas: só refaz o que mudou", "Fast updates: only what changed is rebuilt")};
    const float x = 640, y = 512;
    put(g_bold, 18, x, y, kBone, T("Novidades da versão 1.3", "New in version 1.3"));
    for (int i = 0; i < 3; ++i) {
        const float cy = y + 38 + i * 25.0f;
        const ImVec2 spark[] = {at(x + 4, cy + 4), at(x + 9, cy + 9.5f), at(x + 4, cy + 15), at(x - 1, cy + 9.5f)};
        paint()->AddConvexPolyFilled(spark, 4, kFire);
        put(g_text, 16.5f, x + 20, cy, kSoft, lines[i]);
    }
}

void page_setup() {
    const bool ready = game_ready(), update = !ready && is_update();
    heading(ready ? T("Pronto para jogar", "Ready to play") : update ? T("Chegou uma versão nova", "A new version is here") : T("Monte o seu jogo", "Build your game"), 186);
    put(g_text, 17.5f, kLeft, 224, kSoft,
        ready ? T("O jogo já está montado nesta pasta.", "The game is already built in this folder.")
        : update ? T("O Amaterasu só refaz o que mudou. O save e os ajustes continuam aqui.", "Amaterasu only rebuilds what changed. Your saves and settings stay.")
                 : T("O Amaterasu cria a versão de PC a partir do seu disco. É só uma vez.", "Amaterasu creates the PC version from your own disc. Just once."), kColumn);
    const bool bad = !g_iso_error.empty();
    if (card("iso", bad ? Mark::cross : Mark::disc, T("Disco do jogo", "Game disc"),
             bad ? g_iso_error : g_iso_ok ? fit(show(g_iso), 16, 290) : T("Imagem .iso europeia, SLES-55605. Pode arrastar para cá.", "European .iso image, SLES-55605. You can drag it here."),
             bad ? kBad : kSoft, g_iso_ok, 276, bad ? 104.0f : 80.0f)) choose_iso();
    const float y = bad ? 392.0f : 368.0f;
    const bool wrong = !g_pack_error.empty();
    if (card("pack", wrong ? Mark::cross : Mark::picture, T("Texturas HD (opcional)", "HD textures (optional)"),
             wrong ? g_pack_error : !g_pack.empty() ? fit(show(g_pack), 16, 290) : T("Pasta do pacote já extraído.", "Folder of the extracted pack."), wrong ? kBad : kSoft, !g_pack.empty(), y, wrong ? 104.0f : 80.0f)) choose_pack();
    float under = y + (wrong ? 104 : 80) + 9;
    if (g_pack.empty()) {
        if (link("baixar", T("Baixar o pacote do yamijpg (cerca de 4 GB)", "Get yamijpg's pack (about 4 GB)"), kLeft + 70, under)) ShellExecuteW(owner(), L"open", kPackPage, nullptr, nullptr, SW_SHOWNORMAL);
    }
    const float by = std::max(500.0f, under + 38);
    if (ready) {
        if (blade("jogar", T("JOGAR", "PLAY"), kLeft, by, 230, 60, true)) play();
        if (blade("montar", T("Montar de novo", "Build again"), kLeft + 246, by, 190, 60, false, g_iso_ok)) start_build();
    } else if (blade("montar", update ? T("ATUALIZAR", "UPDATE") : T("MONTAR O JOGO", "BUILD THE GAME"), kLeft, by, 270, 60, true, g_iso_ok)) start_build();
    if (!ready && !g_iso_ok) put(g_text, 16, kLeft + 290, by + 20, kFaint, T("Escolha o disco primeiro", "Choose the disc first"));
    news();
    footer();
}

void page_building() {
    const char *names[] = {T("Ler o seu disco", "Read your disc"), T("Traduzir o jogo para PC", "Translate the game for PC"), T("Compilar", "Compile"), T("Juntar tudo", "Put it together")};
    const int step = std::clamp(g_progress.step.load(), 1, 4);
    const std::size_t total = g_progress.total, done = g_progress.done;
    heading(is_update() ? T("Atualizando o jogo", "Updating the game") : T("Montando o jogo", "Building the game"), 186);
    std::string note = T("Calculando o tempo...", "Estimating the time...");
    if (step == 4) note = T("Falta menos de um minuto", "Less than a minute left");
    else if (step == 3 && g_progress.minutes > 0) note = T("Faltam cerca de ", "About ") + std::to_string(g_progress.minutes) + T(" min", " min left");
    put(g_text, 17.5f, kLeft, 224, kSoft, note);
    for (int i = 1; i <= 4; ++i) {
        const float y = 276 + (i - 1) * 43.0f;
        const bool now = i == step, past = i < step;
        if (now) paint()->AddRectFilledMultiColor(at(kLeft, y - 8), at(kLeft + kColumn, y + 32), alpha(kFire, 0.22f), alpha(kFire, 0), alpha(kFire, 0), alpha(kFire, 0.22f));
        if (past) mark(Mark::check, kLeft + 22, y + 12, 9, kOk);
        else if (now) mark(Mark::wait, kLeft + 22, y + 12, 11, kFireHot);
        else paint()->AddCircle(at(kLeft + 22, y + 12), 4.5f * g_s, kFaint, 16, std::max(1.0f, 1.3f * g_s));
        put(now ? g_bold : g_text, 19, kLeft + 48, y, past ? kSoft : now ? kBone : kFaint, names[i - 1]);
        if (now && i == 3 && total) {
            const std::string count = std::to_string(done) + " / " + std::to_string(total);
            put(g_text, 17, kLeft + kColumn - 16 - width_of(g_text, 17, count), y + 1.5f, kSoft, count);
        }
    }
    // dicas, uma a cada 9 segundos
    const char *tips[] = {T("No jogo, F1 abre as configurações, com ou sem controle.", "In the game, F1 opens the settings, with or without a controller."),
                          T("F5 salva em qualquer ponto e F8 volta para ele.", "F5 saves at any point and F8 goes back to it."),
                          T("Segurar Tab acelera as cenas longas.", "Hold Tab to speed through long scenes."),
                          T("Pode usar o PC enquanto isso. Se fechar, a montagem continua de onde parou.", "You can use the PC meanwhile. If you close this, the build resumes where it stopped."),
                          T("A história continua no Heroes 3, aberto pelo menu F1 com o seu disco de PSP.", "The story goes on in Heroes 3, opened from the F1 menu with your own PSP disc.")};
    const float turn = static_cast<float>(SDL_GetTicks() - g_started) / 9000.0f, inside = turn - std::floor(turn);
    const float show_it = std::min(1.0f, std::min(inside * 14, (1 - inside) * 14));
    put(g_text, 17.5f, kLeft, 470, alpha(kSoft, show_it), tips[(static_cast<int>(turn) + 3) % 5], kColumn - 20);
    if (blade("parar", g_cancel ? T("Parando...", "Stopping...") : T("Parar", "Stop"), kLeft, 548, 150, 46, false, !g_cancel)) g_ask_stop = true;
}

void page_done() {
    heading(T("O jogo está pronto", "The game is ready"), 186);
    float y = 228;
    y += put(g_text, 18, kLeft, y, kSoft, T("Da próxima vez, o Amaterasu.exe já abre o jogo direto.", "From now on, Amaterasu.exe opens the game directly."), kColumn) + 12;
    y += put(g_text, 18, kLeft, y, kSoft, g_pack.empty() ? T("Não apague a ISO: o jogo lê os dados dela.", "Do not delete the ISO: the game reads its data from it.") : T("Não apague a ISO nem a pasta de texturas: o jogo lê os dados delas.", "Do not delete the ISO or the texture folder: the game reads its data from them."), kColumn) + 12;
    put(g_text, 18, kLeft, y, kSoft, T("Lá dentro, F1 abre as configurações.", "Inside, F1 opens the settings."), kColumn);
    if (blade("jogar", T("JOGAR AGORA", "PLAY NOW"), kLeft, 420, 270, 64, true)) play();
    if (blade("fechar", T("Fechar", "Close"), kLeft + 286, 420, 130, 64, false)) g_quit = true;
    footer();
}

void page_error() {
    heading(T("Não deu certo", "Something went wrong"), 186);
    paint()->PushClipRect(at(kLeft, 226), at(kLeft + kColumn + 20, 500), true);
    put(g_text, 18, kLeft, 230, kSoft, g_failure, kColumn);
    paint()->PopClipRect();
    if (blade("voltar", T("VOLTAR", "BACK"), kLeft, 516, 180, 58, true)) g_page = Page::setup;
    std::error_code ec;
    if (std::filesystem::exists("logs/montagem.log", ec) && blade("log", T("Ver os detalhes", "See the details"), kLeft + 196, 516, 190, 58, false)) ShellExecuteA(owner(), "open", "logs\\montagem.log", nullptr, nullptr, SW_SHOWNORMAL);
    footer();
}

void stop_popup() {
    if (g_ask_stop) {
        ImGui::OpenPopup("##parar");
        g_ask_stop = false;
    }
    ImGui::SetNextWindowPos(at(arte::kWidth / 2, arte::kHeight / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(at(480, 206));
    if (!ImGui::BeginPopupModal("##parar", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) return;
    if (g_page != Page::building) ImGui::CloseCurrentPopup();
    // aqui as posicoes sao as da tela para desenhar e as da janelinha para clicar
    const float ox = arte::kWidth / 2 - 240, oy = arte::kHeight / 2 - 103;
    put(g_bold, 25, ox + 30, oy + 28, kBone, T("Parar a montagem?", "Stop the build?"));
    put(g_text, 17.5f, ox + 30, oy + 66, kSoft, T("O que já foi feito fica guardado. Depois, ela continua de onde parou.", "What is done is kept. Later, it resumes from there."), 420);
    ImGui::SetCursorPos(at(30, 134));
    if (ImGui::Button(T("Continuar montando", "Keep building"), at(210, 44))) {
        g_close_after = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::SetItemDefaultFocus();
    ImGui::SetCursorPos(at(254, 134));
    if (ImGui::Button(T("Parar", "Stop"), at(110, 44))) {
        cancel_build();
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

// Sem a barra do Windows: os botoes de minimizar e fechar sao nossos, e a janela anda ao arrastar o alto dela.
constexpr float kTop = 46;
SDL_HitTestResult SDLCALL drag_area(SDL_Window *, const SDL_Point *p, void *) {
    return static_cast<float>(p->y) < kTop * g_s && static_cast<float>(p->x) < (arte::kWidth - 100) * g_s ? SDL_HITTEST_DRAGGABLE : SDL_HITTEST_NORMAL;
}

void title_bar() {
    float k = 0;
    const float x = arte::kWidth - 92;
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);
    if (hit("minimizar", x, 0, 46, 36, &k)) SDL_MinimizeWindow(g_window);
    paint()->AddRectFilled(at(x, 0), at(x + 46, 36), IM_COL32(255, 235, 220, static_cast<int>(k * 32)));
    paint()->AddLine(at(x + 17, 18.5f), at(x + 29, 18.5f), kSoft, std::max(1.0f, 1.2f * g_s));
    if (hit("fechar_janela", x + 46, 0, 46, 36, &k)) { SDL_Event e{}; e.type = SDL_QUIT; SDL_PushEvent(&e); }
    paint()->AddRectFilled(at(x + 46, 0), at(x + 92, 36), IM_COL32(200, 48, 36, static_cast<int>(k * 230)));
    paint()->AddLine(at(x + 63.5f, 12.5f), at(x + 74.5f, 23.5f), kBone, std::max(1.0f, 1.2f * g_s));
    paint()->AddLine(at(x + 74.5f, 12.5f), at(x + 63.5f, 23.5f), kBone, std::max(1.0f, 1.2f * g_s));
    ImGui::PopItemFlag();
    const std::string version = AMATERASU_VERSAO;
    put(g_text, 15, x - 14 - width_of(g_text, 15, version), 9, kSoft, version);
}

float g_heat = 0, g_ring = 1;
bool g_still = false;

void frame() {
    ImGui_ImplSDL2_NewFrame();
    pn_controle::stick_moves(true);
    ImGui::NewFrame();
    const float dt = ImGui::GetIO().DeltaTime, now = static_cast<float>(ImGui::GetTime());
    const float part = progress_part();
    const bool building = g_page == Page::building;
    const auto toward = [&](float &v, float to, float speed) { v += (to - v) * std::min(1.0f, dt * speed); };
    toward(g_heat, g_page == Page::error ? 0.12f : g_page == Page::done ? 1.0f : building ? 0.95f : 0.62f, 1.6f);
    if (building) toward(g_ring, part, 3.0f);
    else g_ring = 1;
    if (building) set_taskbar(1, part);

    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
    ImGui::Begin("##montador", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoScrollWithMouse);
    put(g_title, 66, kLeft - 3, 62, kBone, "AMATERASU");
    put(g_text, 19, kLeft, 134, kSoft, T("Naruto Shippuden: Ultimate Ninja 5 no PC. Projeto de fã, não oficial.", "Naruto Shippuden: Ultimate Ninja 5 on PC. Unofficial fan project."));
    const ImVec2 sun = at(arte::kSunX, arte::kSunY);
    paint()->AddCircleFilled(sun, arte::kSunR * 1.004f * g_s, IM_COL32(9, 6, 8, 255), 160);
    paint()->AddCircle(sun, arte::kSunR * g_s, IM_COL32(255, 176, 104, static_cast<int>(30 + 190 * g_heat * (building ? 0.15f : 1.0f))), 160, 2.0f * g_s);
    if (building) {
        paint()->PathArcTo(at(arte::kSunX, arte::kSunY), arte::kSunR * g_s, -1.5707963f, -1.5707963f + 6.2831853f * std::clamp(g_ring, 0.002f, 1.0f), 128);
        paint()->PathStroke(IM_COL32(255, 190, 120, 255), 0, 3.4f * g_s);
        const std::string number = std::to_string(static_cast<int>(part * 100)) + "%";
        put_center(g_title, 62, arte::kSunX, arte::kSunY - 46, kBone, number);
    }
    switch (g_page) {
        case Page::setup: page_setup(); break;
        case Page::building: page_building(); break;
        case Page::done: page_done(); break;
        case Page::error: page_error(); break;
    }
    title_bar();
    stop_popup();
    ImGui::End();
    ImGui::Render();
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(g_renderer, &w, &h);
    arte::draw(g_renderer, w, h, now + 20, dt, g_heat, building ? g_ring : 1.0f, g_still);
    render(ImGui::GetDrawData());
    SDL_RenderPresent(g_renderer);
}

void make_style() {
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = st.WindowBorderSize = 0;
    st.WindowPadding = ImVec2(0, 0);
    st.FrameRounding = 6 * g_s;
    st.PopupRounding = 10 * g_s;
    st.PopupBorderSize = std::max(1.0f, g_s);
    st.FontSizeBase = 17.5f * g_s;
    const auto color = [&](ImGuiCol i, ImU32 c) { st.Colors[i] = ImGui::ColorConvertU32ToFloat4(c); };
    color(ImGuiCol_PopupBg, IM_COL32(22, 18, 21, 252));
    color(ImGuiCol_Border, IM_COL32(255, 220, 190, 50));
    color(ImGuiCol_Text, kBone);
    color(ImGuiCol_Button, IM_COL32(54, 44, 44, 255));
    color(ImGuiCol_ButtonHovered, IM_COL32(120, 58, 24, 255));
    color(ImGuiCol_ButtonActive, kFireDim);
    color(ImGuiCol_NavCursor, IM_COL32(255, 150, 66, 0));  // as pecas ja se acendem sozinhas
    color(ImGuiCol_ModalWindowDimBg, IM_COL32(5, 4, 6, 170));
}

ImFont *load_font(int resource, const std::string &fallback) {
    ImGuiIO &io = ImGui::GetIO();
    ImFontConfig config;
    config.FontDataOwnedByAtlas = false;
    ImFont *font = nullptr;
    if (HRSRC found = FindResourceW(nullptr, MAKEINTRESOURCEW(resource), MAKEINTRESOURCEW(10)))
        font = io.Fonts->AddFontFromMemoryTTF(LockResource(LoadResource(nullptr, found)), static_cast<int>(SizeofResource(nullptr, found)), 0, &config);
    std::error_code ec;
    if (!std::filesystem::exists(fallback, ec)) return font ? font : io.Fonts->AddFontDefault();
    ImFontConfig more;  // letras que a fonte do Montador nao tem (caminhos em outros alfabetos)
    more.MergeMode = font != nullptr;
    ImFont *extra = io.Fonts->AddFontFromFileTTF(fallback.c_str(), 0, &more);
    return font ? font : extra;
}

}  // namespace

int run_window(std::string iso) {
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        MessageBoxA(nullptr, SDL_GetError(), "Projeto Amaterasu Naruto UN5", MB_OK | MB_ICONERROR);
        return 1;
    }
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);  // da para usar o Montador com o controle
    float dpi = 96.0f;
    SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr);
    SDL_Rect area{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(0, &area);
    g_s = std::clamp(std::min({dpi / 96.0f * 1.05f, static_cast<float>(area.w) * 0.96f / arte::kWidth, static_cast<float>(area.h) * 0.94f / arte::kHeight}), 0.6f, 4.0f);
    g_window = SDL_CreateWindow("Projeto Amaterasu Naruto UN5", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, static_cast<int>(arte::kWidth * g_s), static_cast<int>(arte::kHeight * g_s), SDL_WINDOW_ALLOW_HIGHDPI | SDL_WINDOW_BORDERLESS | SDL_WINDOW_HIDDEN);
    if (g_window) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_PRESENTVSYNC);
    if (g_window && !g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        MessageBoxA(nullptr, SDL_GetError(), "Projeto Amaterasu Naruto UN5", MB_OK | MB_ICONERROR);
        return 1;
    }
    SDL_SetWindowHitTest(g_window, drag_area, nullptr);
    if (HMODULE dwm = LoadLibraryW(L"dwmapi.dll")) {  // Windows 11: cantos arredondados e sombra
        using Set = HRESULT(WINAPI *)(HWND, DWORD, LPCVOID, DWORD);
        const int round = 2;
        if (const auto set = reinterpret_cast<Set>(reinterpret_cast<void *>(GetProcAddress(dwm, "DwmSetWindowAttribute")))) set(owner(), 33, &round, sizeof round);
    }
    if (FAILED(CoCreateInstance(CLSID_TaskbarList, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskbarList3, reinterpret_cast<void **>(&g_bar)))) g_bar = nullptr;
    BOOL animate = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0);
    g_still = !animate;  // quem desligou as animacoes do Windows ve o fundo parado

    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    ImGui::GetPlatformIO().Renderer_TextureMaxWidth = ImGui::GetPlatformIO().Renderer_TextureMaxHeight = 4096;
    const char *windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    g_text = load_font(102, fonts + "segoeui.ttf");
    g_bold = load_font(103, fonts + "segoeuib.ttf");
    g_title = load_font(101, "");
    io.FontDefault = g_text;
    make_style();
    ImGui_ImplSDL2_InitForSDLRenderer(g_window, g_renderer);
    ImGui_ImplSDL2_SetGamepadMode(ImGui_ImplSDL2_GamepadMode_AutoAll);
    int w = 0, h = 0;
    SDL_GetRendererOutputSize(g_renderer, &w, &h);
    arte::start(g_renderer, w, h);

    // o que ja foi escolhido numa montagem anterior, ou o que esta ao lado do Montador
    std::error_code ec;
    if (iso.empty()) iso = read_config("disco");
    if (!iso.empty() && std::filesystem::exists(iso, ec)) set_iso(iso);
    for (const std::string &pack : {read_config("pacote_texturas"), std::string("texturas")})
        if (g_pack.empty() && !pack.empty() && is_texture_pack(pack)) g_pack = pack;
    SDL_ShowWindow(g_window);

    while (!g_quit) {
        // 60 quadros com a janela na frente, menos quando ela esta atras, quase nada minimizada: o processador e da montagem
        const Uint32 flags = SDL_GetWindowFlags(g_window);
        const int wait = flags & SDL_WINDOW_MINIMIZED ? 400 : g_still ? 60 : flags & SDL_WINDOW_INPUT_FOCUS ? (g_page == Page::building ? 38 : 8) : 60;
        SDL_Event e;
        for (bool any = SDL_WaitEventTimeout(&e, wait) != 0; any; any = SDL_PollEvent(&e) != 0) {
            ImGui_ImplSDL2_ProcessEvent(&e);
            if (e.type == SDL_QUIT) {
                if (g_page == Page::building) g_ask_stop = g_close_after = true;
                else g_quit = true;
            } else if (e.type == SDL_DROPFILE) {
                const std::string path = from_utf8(e.drop.file);
                SDL_free(e.drop.file);
                if (g_page == Page::setup) std::filesystem::is_directory(path, ec) ? set_pack(path) : set_iso(path);
            }
        }
        check_worker();
        frame();
    }
    SDL_Quit();
    if (!g_play) return 0;
    try {
        return play_game({}, true);
    } catch (const Failure &f) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Amaterasu", f.text.c_str(), nullptr);
        return 1;
    }
}
