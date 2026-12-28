#pragma once
// Partes do Montador que a janela (janela.cpp) usa. Os textos sao UTF-8; os caminhos, na codificacao do Windows.
#include <atomic>
#include <cstddef>
#include <string>

struct Failure { std::string text; };
struct Cancelled {};

struct Progress {
    std::atomic<int> step{0};  // 1 disco, 2 traducao, 3 compilacao, 4 juncao
    std::atomic<std::size_t> done{0}, total{0};
    std::atomic<int> minutes{-1};  // -1 = ainda sem estimativa
};
extern Progress g_progress;
extern std::atomic<bool> g_cancel;

constexpr const wchar_t *kPackPage = L"https://gbatemp.net/threads/naruto-shippuden-ultimate-ninja-5-sles-55605-hd-texture-pack.683847/";

std::string show(const std::string &text);       // codificacao do Windows -> UTF-8
std::string from_utf8(const std::string &text);  // o contrario, para caminhos soltos na janela
std::string read_config(const std::string &key);
void check_iso(const std::string &path);         // lanca Failure se nao for o disco certo
bool is_texture_pack(const std::string &dir);
void build(const std::string &iso, const std::string &textures, unsigned workers, bool keep);
void cancel_build();
void save_language(bool en);
bool is_update();                                 // ja ha pecas prontas de uma versao anterior
bool game_ready();                                // montado, e por esta versao
float progress_part();                           // de 0 a 1
int play_game(const std::string &iso, bool skip_start_screen);  // espera o jogo fechar
int run_window(std::string iso);
