// [Projeto N] Menu de configuracoes dentro do jogo (F1 / Esc / botao PS do controle).
// Abas: Graficos, Tela, Audio, Controles. As escolhas ficam em config.ini, ao lado do exe.
// Interface feita com Dear ImGui (Omar Cornut e colaboradores, licenca MIT, third_party/imgui).
#pragma once

#include <SDL.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace pn_menu {

// Fontes de botao do controle alem dos botoes do SDL
constexpr int kPadNone = -1;
constexpr int kPadLT = 100;  // gatilho esquerdo (L2 no controle de PS)
constexpr int kPadRT = 101;  // gatilho direito (R2)

// Acoes: 0..15 = botoes do PS2 na ordem dos bits do controle (Select, L3, R3, Start, Cima, Direita, Baixo,
// Esquerda, L2, R2, L1, R1, Triangulo, Bola, Cruz, Quadrado); 16..19 = analogico esquerdo (esq, dir, cima, baixo);
// 20..23 = analogico direito (esq, dir, cima, baixo).
constexpr int kActions = 24;
constexpr int kPadActions = 16;

struct Config {
    // Graficos
    int scale = 3;          // resolucao interna 1..5 (vale ao reiniciar; 3x = 1080p, 4x = 1440p, 5x = 4K)
    bool hd = true;         // texturas HD do pacote (se o pacote existir)
    bool widescreen = true;
    bool hz60 = true;       // vale ao reiniciar
    bool edge_aa = true;
    bool show_fps = false;
    // Tela
    int display_mode = 1;   // 0 = janela, 1 = tela cheia (sem bordas), 2 = tela cheia exclusiva
    int monitor = 0;
    int window_w = 1280, window_h = 720;
    int fs_w = 0, fs_h = 0, fs_hz = 0;  // modo da tela cheia exclusiva (0 = o da area de trabalho)
    bool vsync = false;
    // Audio
    int volume = 100;
    bool mute = false;
    std::string audio_device;  // vazio = padrao do sistema
    // Controles
    int key[kActions];
    int pad[kPadActions];
    bool vibration = true;
    int deadzone = 10;  // %
    // Jogo
    std::string disc = "jogo\\un5.iso";
    std::string memcard = "save\\un5.ps2";
    std::string pack = "texturas";

    Config();
    void default_controls();
};

Config &cfg();
void load();
void save();

// Antes de abrir a janela: aplica o que nao veio pela linha de comando / variaveis de ambiente
// (resolucao interna, pacote HD, 16:9, ritmo, suavizacao).
void apply_startup(bool rate_from_args, bool patches_from_args);

// Janela e audio
void place_window(SDL_Window *window);                // monitor, modo e tamanho do config.ini
SDL_AudioDeviceID open_audio(const SDL_AudioSpec &want, SDL_AudioSpec &have);
void set_audio(SDL_AudioDeviceID *device);            // onde o window.cpp guarda o dispositivo (para trocar e pausar)
void scale_audio(std::int16_t *samples, std::size_t count);  // volume / mudo
bool audio_silent();

// Liga o desenho do menu por cima da imagem (depois que a GPU foi ligada)
void attach_gpu(SDL_Window *window);

// Eventos: devolve true se o evento era do menu (nao vai para o jogo)
bool process_event(const SDL_Event &e);
bool is_open();
bool paused();
void toggle();
void on_ee_vblank();      // na thread do EE a cada vblank: aplica mudancas que mexem no jogo (16:9, saida de audio)
void run_deferred();      // na thread da janela, fora do desenho: troca de tela e vsync pedidas no menu
bool step_frame();        // true = o jogo roda mais um quadro com o menu aberto (para mostrar a mudanca)
void begin_launcher();     // tela inicial, antes de o jogo comecar: Salvar / Jogar agora / Sair
bool launcher_play();
void draw_launcher();
bool end_launcher();       // true = precisa abrir o exe de novo (mudou a resolucao interna)
extern void (*on_restart)();
extern bool want_launcher;
void release_pause();     // fecha o menu ao sair, para a thread do jogo terminar
bool restart_wanted();    // o jogador pediu para reiniciar: abrir o exe de novo ao sair
void redraw_if_paused();  // na thread da janela: redesenha o ultimo quadro com o menu (jogo pausado)

// Entrada do jogo com o mapeamento do config.ini
std::uint16_t keyboard_buttons(const Uint8 *keys);
void keyboard_sticks(const Uint8 *keys, std::uint8_t &lx, std::uint8_t &ly, std::uint8_t &rx, std::uint8_t &ry);
std::uint16_t pad_buttons(SDL_GameController *pad, std::uint8_t &l2, std::uint8_t &r2);
std::uint8_t pad_axis(SDL_GameController *pad, SDL_GameControllerAxis a);
bool vibration();
// botoes do PS2 ligados a uma tecla / botao do controle (para nao perder toques mais curtos que um quadro)
std::uint16_t key_bits(int scancode);
std::uint16_t pad_bits(int button);

}  // namespace pn_menu
