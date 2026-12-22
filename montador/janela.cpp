// A janela do Montador: Dear ImGui sobre o SDL_Renderer, com a mesma cara do menu do jogo.
#include "montador.hpp"
#include "../host/versao.hpp"

#include <SDL.h>
#include <SDL_syswm.h>
#include <windows.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include "../third_party/imgui/backends/imgui_impl_sdl2.h"
#include "../third_party/imgui/imgui.h"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <mutex>
#include <thread>

namespace {

enum class Page { setup, building, done, error };

SDL_Window *g_window = nullptr;
SDL_Renderer *g_renderer = nullptr;
ImFont *g_bold = nullptr;
Page g_page = Page::setup;
std::string g_iso, g_iso_error, g_pack, g_pack_error, g_failure;
bool g_quit = false, g_ask_stop = false, g_close_after = false;
bool g_iso_ok = false;
std::thread g_worker;
std::atomic<int> g_result{0};  // 0 = trabalhando, 1 = pronto, 2 = erro, 3 = parado
Uint32 g_started = 0;

const ImVec4 kOrange(0.96f, 0.52f, 0.13f, 1.0f), kGreen(0.45f, 0.80f, 0.45f, 1.0f), kRed(0.95f, 0.45f, 0.40f, 1.0f), kGray(0.62f, 0.62f, 0.66f, 1.0f);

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

void make_style(float scale) {
    ImGui::StyleColorsDark();
    ImGuiStyle &st = ImGui::GetStyle();
    st.WindowRounding = 0;
    st.ChildRounding = st.FrameRounding = st.PopupRounding = 6.0f;
    st.WindowPadding = ImVec2(28, 22);
    st.FramePadding = ImVec2(12, 7);
    st.ItemSpacing = ImVec2(10, 9);
    st.WindowBorderSize = 0;
    st.FontSizeBase = 19.0f;
    ImVec4 *c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.09f, 0.09f, 0.11f, 1.0f);
    c[ImGuiCol_PopupBg] = ImVec4(0.13f, 0.13f, 0.15f, 1.0f);
    c[ImGuiCol_Border] = ImVec4(0.30f, 0.30f, 0.34f, 0.8f);
    c[ImGuiCol_FrameBg] = ImVec4(0.17f, 0.17f, 0.20f, 1.0f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.12f, 0.12f, 0.14f, 1.0f);
    c[ImGuiCol_Button] = ImVec4(0.20f, 0.20f, 0.23f, 1.0f);
    c[ImGuiCol_ButtonHovered] = ImVec4(0.32f, 0.27f, 0.24f, 1.0f);
    c[ImGuiCol_ButtonActive] = ImVec4(0.80f, 0.40f, 0.08f, 1.0f);
    c[ImGuiCol_PlotHistogram] = kOrange;
    c[ImGuiCol_NavCursor] = kOrange;
    c[ImGuiCol_TextLink] = kOrange;
    c[ImGuiCol_ModalWindowDimBg] = ImVec4(0, 0, 0, 0.55f);
    st.ScaleAllSizes(scale);
    st.FontScaleDpi = scale;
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
        g_pack_error = "Essa pasta não tem texturas no formato do PCSX2. Se o pacote estiver em .zip ou .7z, extraia antes.";
    }
}

void choose_iso() {
    char path[4096] = "";
    OPENFILENAMEA dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.hwndOwner = owner();
    dialog.lpstrFilter = "Imagem do disco (*.iso)\0*.iso\0Todos os arquivos\0*.*\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = sizeof path;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (GetOpenFileNameA(&dialog)) set_iso(path);
}

void choose_pack() {
    BROWSEINFOW browse{};
    browse.hwndOwner = owner();
    browse.lpszTitle = L"Escolha a pasta do pacote de texturas HD (j\u00e1 extra\u00edda)";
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
    g_page = g_result == 1 ? Page::done : g_result == 2 ? Page::error : Page::setup;
    SDL_FlashWindow(g_window, SDL_FLASH_UNTIL_FOCUSED);
    if (g_close_after) g_quit = true;
}

void play() {
    if (reinterpret_cast<INT_PTR>(ShellExecuteA(owner(), "open", "un5.exe", nullptr, nullptr, SW_SHOWNORMAL)) > 32) g_quit = true;
    else {
        g_failure = "Não consegui abrir o un5.exe. O antivírus pode ter bloqueado o arquivo.";
        g_page = Page::error;
    }
}

// ---------------- telas ----------------
void colored(const ImVec4 &color, const std::string &text) {
    ImGui::PushStyleColor(ImGuiCol_Text, color);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
}

bool main_button(const char *label) {
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.86f, 0.44f, 0.10f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, kOrange);
    ImGui::PushFont(g_bold, 0.0f);
    const bool pressed = ImGui::Button(label, ImVec2(ImGui::GetFontSize() * 11, ImGui::GetFrameHeight() * 1.35f));
    ImGui::PopFont();
    ImGui::PopStyleColor(2);
    return pressed;
}

void to_bottom() { ImGui::SetCursorPosY(ImGui::GetWindowHeight() - ImGui::GetStyle().WindowPadding.y - ImGui::GetFrameHeight() * 1.35f); }

// caminho comprido: mostra o fim, que e a parte que diferencia
std::string fit(const std::string &text, float width) {
    if (ImGui::CalcTextSize(text.c_str()).x <= width) return text;
    std::size_t from = 0;
    while (from < text.size() && ImGui::CalcTextSize(("..." + text.substr(from)).c_str()).x > width) {
        ++from;
        while (from < text.size() && (static_cast<unsigned char>(text[from]) & 0xC0) == 0x80) ++from;
    }
    return "..." + text.substr(from);
}

bool chooser(const char *title, const char *id, const std::string &value, const char *empty) {
    ImGui::PushFont(g_bold, 0.0f);
    ImGui::TextUnformatted(title);
    ImGui::PopFont();
    const float button = ImGui::GetFontSize() * 6;
    const float width = ImGui::GetContentRegionAvail().x - button - ImGui::GetStyle().ItemSpacing.x;
    std::string text = value.empty() ? empty : fit(show(value), width - ImGui::GetStyle().FramePadding.x * 2);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddRectFilled(at, ImVec2(at.x + width, at.y + ImGui::GetFrameHeight()), ImGui::GetColorU32(ImGuiCol_FrameBg), ImGui::GetStyle().FrameRounding);
    ImGui::GetWindowDrawList()->AddText(ImVec2(at.x + ImGui::GetStyle().FramePadding.x, at.y + ImGui::GetStyle().FramePadding.y),
                                        ImGui::GetColorU32(value.empty() ? kGray : ImGui::GetStyleColorVec4(ImGuiCol_Text)), text.c_str());
    ImGui::Dummy(ImVec2(width, ImGui::GetFrameHeight()));
    ImGui::SameLine();
    ImGui::PushID(id);
    const bool pressed = ImGui::Button("Escolher...", ImVec2(button, 0));
    ImGui::PopID();
    return pressed;
}

void page_setup() {
    colored(kGray, "Monta o jogo para PC a partir do seu próprio disco. Só precisa fazer uma vez.");
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.4f));
    if (chooser("ISO do seu disco", "iso", g_iso, "Versão europeia, SLES-55605")) choose_iso();
    if (g_iso_ok) colored(kGreen, "Disco certo.");
    else if (!g_iso_error.empty()) colored(kRed, g_iso_error);
    else colored(kGray, "Dá para arrastar o arquivo .iso para esta janela.");
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.4f));
    if (chooser("Texturas HD (opcional)", "pack", g_pack, "Pasta do pacote, já extraída")) choose_pack();
    if (!g_pack_error.empty()) colored(kRed, g_pack_error);
    else if (!g_pack.empty()) colored(kGreen, "Pacote encontrado. O jogo já vai abrir em HD.");
    else {
        colored(kGray, "Pacote recomendado, feito pelo yamijpg (cerca de 4 GB):");
        ImGui::SameLine();
        if (ImGui::TextLink("abrir a página dele")) ShellExecuteW(owner(), L"open", kPackPage, nullptr, nullptr, SW_SHOWNORMAL);
    }
    to_bottom();
    ImGui::BeginDisabled(!g_iso_ok);
    if (main_button("Montar o jogo")) start_build();
    ImGui::EndDisabled();
    std::error_code ec;
    if (std::filesystem::exists("un5.exe", ec)) {
        ImGui::SameLine();
        if (ImGui::Button("Jogar (já montado)", ImVec2(0, ImGui::GetFrameHeight() * 1.35f))) play();
    }
}

void page_building() {
    const char *names[] = {"Lendo o seu disco", "Traduzindo o jogo", "Compilando", "Juntando tudo"};
    const int step = std::clamp(g_progress.step.load(), 1, 4);
    const std::size_t total = g_progress.total, done = g_progress.done;
    for (int i = 1; i <= 4; ++i) {
        const std::string line = std::string(i < step ? "Pronto:  " : i == step ? "Agora:  " : "Depois:  ") + names[i - 1];
        colored(i < step ? kGreen : i == step ? kOrange : kGray, line);
    }
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.6f));
    // quase todo o tempo e da compilacao: a barra acompanha ela
    const float part = step < 3 || !total ? 0.01f * step : step == 3 ? 0.02f + 0.96f * static_cast<float>(done) / static_cast<float>(total) : 0.99f;
    const std::string percent = std::to_string(static_cast<int>(part * 100)) + "%";
    ImGui::ProgressBar(part, ImVec2(-FLT_MIN, ImGui::GetFrameHeight() * 1.2f), percent.c_str());
    std::string note = "Calculando o tempo...";
    if (step == 4) note = "Falta menos de um minuto.";
    else if (step == 3 && g_progress.minutes > 0) note = "Faltam cerca de " + std::to_string(g_progress.minutes) + " min  (" + std::to_string(done) + " de " + std::to_string(total) + " partes)";
    colored(ImGui::GetStyleColorVec4(ImGuiCol_Text), note);
    colored(kGray, "Pode usar o computador enquanto isso. Se você parar ou fechar, a montagem continua depois de onde parou.");
    to_bottom();
    ImGui::BeginDisabled(g_cancel);
    if (ImGui::Button(g_cancel ? "Parando..." : "Parar", ImVec2(ImGui::GetFontSize() * 7, ImGui::GetFrameHeight() * 1.35f))) g_ask_stop = true;
    ImGui::EndDisabled();
}

void page_done() {
    ImGui::PushFont(g_bold, ImGui::GetStyle().FontSizeBase * 1.3f);
    colored(kGreen, "O jogo está pronto!");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.4f));
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted("Da próxima vez, abra direto o un5.exe desta pasta.");
    ImGui::TextUnformatted(g_pack.empty() ? "Não apague a ISO: o jogo lê os dados dela." : "Não apague a ISO nem a pasta de texturas: o jogo lê os dados delas.");
    ImGui::TextUnformatted("No jogo, F1 abre as configurações: resolução, tela, som e controles.");
    ImGui::PopTextWrapPos();
    to_bottom();
    if (main_button("Jogar agora")) play();
    ImGui::SameLine();
    if (ImGui::Button("Fechar", ImVec2(ImGui::GetFontSize() * 6, ImGui::GetFrameHeight() * 1.35f))) g_quit = true;
}

void page_error() {
    ImGui::PushFont(g_bold, ImGui::GetStyle().FontSizeBase * 1.3f);
    colored(kRed, "Não deu certo");
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(0, ImGui::GetFontSize() * 0.4f));
    colored(ImGui::GetStyleColorVec4(ImGuiCol_Text), g_failure);
    to_bottom();
    if (main_button("Voltar")) g_page = Page::setup;
    std::error_code ec;
    if (std::filesystem::exists("montagem_log.txt", ec)) {
        ImGui::SameLine();
        if (ImGui::Button("Ver os detalhes", ImVec2(0, ImGui::GetFrameHeight() * 1.35f))) ShellExecuteA(owner(), "open", "montagem_log.txt", nullptr, nullptr, SW_SHOWNORMAL);
    }
}

void stop_popup() {
    if (g_ask_stop) {
        ImGui::OpenPopup("Parar a montagem?");
        g_ask_stop = false;
    }
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    if (!ImGui::BeginPopupModal("Parar a montagem?", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings)) return;
    ImGui::TextUnformatted("O que já foi feito fica guardado para depois.");
    ImGui::Spacing();
    if (g_page != Page::building) ImGui::CloseCurrentPopup();
    if (ImGui::Button("Parar", ImVec2(ImGui::GetFontSize() * 6, 0))) {
        cancel_build();
        ImGui::CloseCurrentPopup();
    }
    ImGui::SameLine();
    if (ImGui::Button("Continuar montando")) {
        g_close_after = false;
        ImGui::CloseCurrentPopup();
    }
    ImGui::EndPopup();
}

void frame() {
    ImGui_ImplSDL2_NewFrame();
    ImGui::NewFrame();
    const ImGuiViewport *view = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(view->Pos);
    ImGui::SetNextWindowSize(view->Size);
    ImGui::Begin("##montador", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PushFont(g_bold, ImGui::GetStyle().FontSizeBase * 1.6f);
    ImGui::TextColored(kOrange, "AMATERASU");
    ImGui::SameLine();
    ImGui::TextUnformatted("NARUTO UN5");
    ImGui::PopFont();
    const char *version = "versão " AMATERASU_VERSAO;
    ImGui::SameLine(ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(version).x);
    colored(kGray, version);
    ImGui::Separator();
    ImGui::Spacing();
    switch (g_page) {
        case Page::setup: page_setup(); break;
        case Page::building: page_building(); break;
        case Page::done: page_done(); break;
        case Page::error: page_error(); break;
    }
    stop_popup();
    ImGui::End();
    ImGui::Render();
    SDL_SetRenderDrawColor(g_renderer, 23, 23, 28, 255);
    SDL_RenderClear(g_renderer);
    render(ImGui::GetDrawData());
    SDL_RenderPresent(g_renderer);
}

}  // namespace

int run_window(std::string iso) {
    SDL_SetMainReady();
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (SDL_Init(SDL_INIT_VIDEO) != 0) {
        MessageBoxA(nullptr, SDL_GetError(), "Amaterasu - Montador", MB_OK | MB_ICONERROR);
        return 1;
    }
    float dpi = 96.0f;
    SDL_GetDisplayDPI(0, nullptr, &dpi, nullptr);
    SDL_Rect area{0, 0, 1280, 720};
    SDL_GetDisplayUsableBounds(0, &area);
    const float scale = std::clamp(std::min({dpi / 96.0f, area.w * 0.95f / 760.0f, area.h * 0.90f / 480.0f}), 0.75f, 4.0f);
    g_window = SDL_CreateWindow("Amaterasu - Montador", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, static_cast<int>(760 * scale), static_cast<int>(480 * scale), SDL_WINDOW_ALLOW_HIGHDPI);
    if (g_window) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_PRESENTVSYNC);
    if (g_window && !g_renderer) g_renderer = SDL_CreateRenderer(g_window, -1, SDL_RENDERER_SOFTWARE);
    if (!g_renderer) {
        MessageBoxA(nullptr, SDL_GetError(), "Amaterasu - Montador", MB_OK | MB_ICONERROR);
        return 1;
    }
    ImGui::CreateContext();
    ImGuiIO &io = ImGui::GetIO();
    io.IniFilename = io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
    ImGui::GetPlatformIO().Renderer_TextureMaxWidth = ImGui::GetPlatformIO().Renderer_TextureMaxHeight = 4096;
    const char *windir = std::getenv("WINDIR");
    const std::string fonts = std::string(windir ? windir : "C:\\Windows") + "\\Fonts\\";
    std::error_code ec;
    ImFont *normal = std::filesystem::exists(fonts + "segoeui.ttf", ec) ? io.Fonts->AddFontFromFileTTF((fonts + "segoeui.ttf").c_str()) : io.Fonts->AddFontDefault();
    g_bold = std::filesystem::exists(fonts + "segoeuib.ttf", ec) ? io.Fonts->AddFontFromFileTTF((fonts + "segoeuib.ttf").c_str()) : normal;
    io.FontDefault = normal;
    make_style(scale);
    ImGui_ImplSDL2_InitForSDLRenderer(g_window, g_renderer);

    // o que ja foi escolhido numa montagem anterior, ou o que esta ao lado do Montador
    if (iso.empty()) iso = read_config("disco");
    if (!iso.empty() && std::filesystem::exists(iso, ec)) set_iso(iso);
    for (const std::string &pack : {read_config("pacote_texturas"), std::string("texturas")})
        if (g_pack.empty() && !pack.empty() && is_texture_pack(pack)) g_pack = pack;

    int awake = 3;  // sem nada acontecendo, a janela quase nao gasta processador
    while (!g_quit) {
        SDL_Event e;
        bool any = SDL_WaitEventTimeout(&e, awake > 0 ? 15 : 250) != 0;
        if (any) awake = 10;
        else --awake;
        for (; any; any = SDL_PollEvent(&e) != 0) {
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
    return 0;
}
