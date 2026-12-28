#define SDL_MAIN_HANDLED  // [Projeto N] main proprio (sem o SDL_main/WinMain do SDL)
#include "ps2/system.hpp"
#include "ps2/state_request.hpp"
#include "versao.hpp"

#ifdef PS2_WINDOW
#include "pn_menu.hpp"
#include "window.hpp"
#include <SDL.h>
#ifndef _WIN32
#include <unistd.h>
#endif
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <commdlg.h>
#endif
#endif
#ifdef PS2_PROFILE
#include "profile.hpp"
#endif

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <set>
#include <string>
#include <vector>

void register_generated_code();
void register_generated_vu();

namespace {

int usage() {
    std::fprintf(stderr,
                 "usage: ps2run <elf> [--arg text]... [--frames n] [--run n] [--ntsc] [--misses file]\n"
                 "              [--disc image.iso] [--memcard card.ps2] [--pal | --ntsc] [--trace-syscalls] [--trace-io] [--trace-threads]\n"
                 "              [--trace-iop] [--trace-iop-hle] [--frames-dir dir] [--frame-every n]\n"
                 "              [--press frame:button[+button][:frames]]... [--window] [--fullscreen]\n"
                 "              [--save-state frame:file] [--load-state file] [--widescreen] [--patches file]\n"
                 "with --load-state, the frames of --frames, --press, --axis and --save-state count on from the snapshot's\n");
    return 2;
}

std::set<std::string> g_known_entries;
std::size_t g_new_entries = 0;

std::size_t program_count(const std::string &dir) {
    std::size_t count = 0;
    if (dir.empty()) return count;
    for (const auto &entry : std::filesystem::directory_iterator(dir))
        if (entry.path().extension() == ".bin") ++count;
    return count;
}

std::filesystem::path learn_in_game_folder() {
    const std::filesystem::path game = std::filesystem::path(ps2::g_options.disc_path).parent_path();
    const std::filesystem::path entries = game / "entries.txt";
    if (ps2::g_options.disc_path.empty() || !std::filesystem::exists(entries)) return {};
    ps2::g_options.interpret = true;
    if (std::filesystem::is_directory(game / "vu1")) ps2::g_options.vu_record_dir = (game / "vu1").string();
    std::ifstream file(entries);
    for (std::string token; file >> token;) g_known_entries.insert(token);
    ps2::g_options.on_miss = [entries](const std::string &token) {
        if (!g_known_entries.insert(token).second) return;
        std::ofstream(entries, std::ios::app) << token << "\n";
        ++g_new_entries;
    };
    return game;
}

}

#if defined(PS2_WINDOW) && defined(_WIN32)
// [Projeto N] "Reiniciar o jogo agora": abre o proprio exe de novo, sem argumentos (usa o config.ini)
static void restart_self() {
    // variaveis que esta sessao definiu nao podem passar para a proxima
    for (const char *name : {"PS2_SCALE", "PN_TEX_HD", "PN_AUTO"}) _putenv_s(name, "");
    _putenv_s("AMATERASU_JOGAR", "1");  // ja passou pela tela inicial
    std::fflush(stderr);
    std::fclose(stderr);  // solta o log
    wchar_t path[MAX_PATH];
    if (!GetModuleFileNameW(nullptr, path, MAX_PATH)) return;
    STARTUPINFOW si{};
    si.cb = sizeof si;
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(path, nullptr, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}
#else
static void restart_self() {
    for (const char *name : {"PS2_SCALE", "PN_TEX_HD", "PN_AUTO"}) unsetenv(name);
    setenv("AMATERASU_JOGAR", "1", 1);
    char *const none[] = {const_cast<char *>("un5"), nullptr};
    execv("/proc/self/exe", none);
}
#endif

#ifdef PS2_WINDOW
// [Projeto N] a ISO sumiu ou mudou de lugar: pede o caminho novo e guarda no config.ini
bool find_disc() {
    std::error_code ec;
    std::string &disc = pn_menu::cfg().disc;
    if (std::filesystem::exists(disc, ec)) return true;
#ifdef _WIN32
    if (MessageBoxW(nullptr, pn_menu::in_english() ? L"I could not find the ISO of your disc. Was it moved?\n\nClick OK to show where it is."
                                                    : L"N\u00e3o encontrei a ISO do seu disco. Ela mudou de lugar?\n\nClique em OK para mostrar onde ela est\u00e1.",
                    L"Projeto Amaterasu Naruto UN5", MB_OKCANCEL | MB_ICONINFORMATION) != IDOK)
        return false;
    char path[4096] = "";
    OPENFILENAMEA dialog{};
    dialog.lStructSize = sizeof dialog;
    dialog.lpstrFilter = pn_menu::in_english() ? "Disc image (*.iso)\0*.iso\0" : "Imagem do disco (*.iso)\0*.iso\0";
    dialog.lpstrFile = path;
    dialog.nMaxFile = sizeof path;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR | OFN_HIDEREADONLY;
    if (!GetOpenFileNameA(&dialog)) return false;
    disc = path;
    pn_menu::save();
    return true;
#else
    std::fprintf(stderr, "disc image not found: %s\n", disc.c_str());
    return false;
#endif
}
#endif

int main(int argc, char **argv) {
#ifdef PS2_WINDOW
    // [Projeto N] roda a partir da pasta do exe (o atalho pode abrir o jogo direto, sem .bat)
    if (char *base = SDL_GetBasePath()) {
        std::error_code ec;
        std::filesystem::current_path(std::u8string(reinterpret_cast<const char8_t *>(base)), ec);  // o SDL devolve UTF-8
        SDL_free(base);
        // montado pelo Amaterasu.exe o jogo fica em motor/, e os dados (config.ini, save, capturas) na pasta de cima
        if (std::filesystem::exists("../Amaterasu.exe", ec)) std::filesystem::current_path("..", ec);
    }
    const bool direct = argc < 2;  // aberto sem argumentos (atalho): usa o config.ini e grava o log em logs/jogo.log
    if (direct) {
        std::error_code ec;
        std::filesystem::create_directories("logs", ec);
        std::filesystem::rename("logs/jogo.log", "logs/jogo_anterior.log", ec);
        std::freopen("logs/jogo.log", "w", stderr);
    }
    pn_menu::load();
#else
    const bool direct = false;
#endif
    // [Projeto N] Windows: stderr sem buffer (o log aparece na hora, mesmo se o processo travar)
    std::setvbuf(stderr, nullptr, _IONBF, 0);
    std::fprintf(stderr, "[pn] Projeto Amaterasu " AMATERASU_VERSAO "\n");
    if (argc < 2 && !direct) return usage();
    const std::string elf = direct ? std::string("SLES_556.05") : std::string(argv[1]);
    std::vector<std::string> args{elf};
    [[maybe_unused]] bool window = false, fullscreen = false;
#ifdef PS2_WINDOW
    if (direct) {
        if (!find_disc()) return 1;
        ps2::g_options.disc_path = pn_menu::cfg().disc;
        ps2::g_options.memcard_path = pn_menu::cfg().memcard;
        window = true;
        pn_menu::want_launcher = std::getenv("AMATERASU_JOGAR") == nullptr;
    }
    pn_menu::on_restart = restart_self;
#endif
    std::string load_path;
    bool resuming = false;
#ifdef PS2_WINDOW
    if (const char *resume = std::getenv("AMATERASU_CONTINUAR"); resume && *resume) {  // "Reiniciar": volta para o mesmo lugar
        std::error_code ec;
        if (direct && std::filesystem::exists(resume, ec)) load_path = resume, resuming = true;
#ifdef _WIN32
        _putenv_s("AMATERASU_CONTINUAR", "");
#else
        unsetenv("AMATERASU_CONTINUAR");
#endif
    }
#endif
    std::uint64_t run_frames = 0;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        if (a == "--arg" && i + 1 < argc) args.push_back(argv[++i]);
        else if (a == "--frames" && i + 1 < argc) ps2::g_options.max_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--run" && i + 1 < argc) run_frames = std::strtoull(argv[++i], nullptr, 10);
        else if (a == "--ntsc" || a == "--pal") {
            ps2::g_options.pal = a == "--pal";
            ps2::g_options.rate_forced = true;
        }
        else if (a == "--misses" && i + 1 < argc) ps2::g_options.misses_path = argv[++i];
        else if (a == "--trace-syscalls") ps2::g_options.trace_syscalls = true;
        else if (a == "--widescreen") ps2::g_options.widescreen = true;
        else if (a == "--patches" && i + 1 < argc) {
            if (!ps2::load_patches(argv[++i])) return usage();
        }
        else if (a == "--trace-io") ps2::g_options.trace_io = true;
        else if (a == "--trace-threads") ps2::g_options.trace_threads = true;
        else if (a == "--disc" && i + 1 < argc) ps2::g_options.disc_path = argv[++i];
        else if (a == "--memcard" && i + 1 < argc) ps2::g_options.memcard_path = argv[++i];
        else if (a == "--trace-iop") ps2::g_options.trace_iop_modules = true;
        else if (a == "--trace-iop-hle") ps2::g_options.trace_iop_hle = true;
        else if (a == "--frames-dir" && i + 1 < argc) ps2::g_options.frames_dir = argv[++i];
        else if (a == "--press" && i + 1 < argc) {
            ps2::Press press;
            if (!ps2::parse_press(argv[++i], press)) return usage();
            ps2::g_options.presses.push_back(press);
        }
        else if (a == "--axis" && i + 1 < argc) {
            ps2::AxisPress press;
            if (!ps2::parse_axis(argv[++i], press)) return usage();
            ps2::g_options.axis_presses.push_back(press);
        }
#ifdef PS2_WINDOW
        else if (a == "--window") window = true;
        else if (a == "--fullscreen") window = fullscreen = true;
#endif
        else if (a == "--frame-every" && i + 1 < argc) ps2::g_options.frame_every = static_cast<std::uint32_t>(std::strtoul(argv[++i], nullptr, 10));
        else if (a == "--save-state" && i + 1 < argc) {
            const std::string spec = argv[++i];
            const auto colon = spec.find(':');
            if (colon == std::string::npos) return usage();
            ps2::g_options.save_state_frame = std::strtoull(spec.substr(0, colon).c_str(), nullptr, 10);
            ps2::g_options.save_state_path = spec.substr(colon + 1);
        }
        else if (a == "--load-state" && i + 1 < argc) load_path = argv[++i];
        else return usage();
    }

#ifdef PS2_WINDOW
    if (window) pn_menu::apply_startup(ps2::g_options.rate_forced, !ps2::g_options.patches.empty());  // [Projeto N] config.ini
    if (window && !open_window(fullscreen)) return 1;
#endif
    register_generated_code();
    register_generated_vu();
    const auto emulate = [&]() -> int {
        std::uint32_t entry = 0;
        if (!ps2::load_elf(elf.c_str(), entry)) {
            std::fprintf(stderr, "cannot load %s\n", elf.c_str());
            return 1;
        }
        ps2::boot(entry, args);
        const bool loaded = !load_path.empty() && ps2::load_state(load_path);
        if (!load_path.empty() && !loaded && !resuming) return 1;  // ao reiniciar, um ponto ruim so faz comecar do inicio
        if (loaded) {
            if (const char *k = std::getenv("PN_CARTAO"); k && *k) ps2::reload_memory_card();  // teste: usa o cartao da linha de comando, nao o do ponto salvo
            // frames given along with a snapshot count on from the frame it was taken at
            const std::uint64_t from = ps2::frame_count();
            if (ps2::g_options.max_frames) ps2::g_options.max_frames += from;
            if (ps2::g_options.save_state_frame) ps2::g_options.save_state_frame += from;
            for (ps2::Press &p : ps2::g_options.presses) p.frame += from;
            for (ps2::AxisPress &p : ps2::g_options.axis_presses) p.frame += from;
        }
        if (run_frames) ps2::g_options.max_frames = ps2::frame_count() + run_frames;
#ifdef PS2_PROFILE
        const char *profile = std::getenv("PS2_PROFILE");
        const char *profile_from = std::getenv("PS2_PROFILE_FROM");
        if (profile) start_profile(profile_from ? std::strtoull(profile_from, nullptr, 10) : 0);
        const int result = ps2::run();
        if (profile) write_profile(profile);
        return result;
#else
        return ps2::run();
#endif
    };
#ifdef PS2_WINDOW
    if (window) {
        const std::filesystem::path game = learn_in_game_folder();
        const std::size_t programs = program_count(ps2::g_options.vu_record_dir);
        const int code = run_window([&] {
            const int result = emulate();
            const std::size_t new_programs = program_count(ps2::g_options.vu_record_dir) - programs;
            if (g_new_entries || new_programs)
                std::fprintf(stderr, "[learn] %zu entry points and %zu VU1 programs this build lacks were written to %s, port.sh translates them on its next run\n",
                             g_new_entries, new_programs, game.string().c_str());
            return result;
        });
        return code;
    }
#endif
    return emulate();
}
