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
constexpr int kActions = 27;
constexpr int kPadActions = 16;
// atalhos do port (nao vao para o jogo)
constexpr int kFast = 24, kSaveState = 25, kLoadState = 26;
constexpr int kSlots = 5;

struct Config {
    // Graficos
    int scale = 3;          // resolucao interna 1..5 (vale ao reiniciar; 3x = 1080p, 4x = 1440p, 5x = 4K)
    bool hd = true;         // texturas HD do pacote (se o pacote existir)
    bool widescreen = true;
    bool ptbr = false;      // textos em portugues, se houver traducao/pt-br.txt
    bool hz60 = true;       // vale ao reiniciar
    int edge_aa = 2;        // suavizacao de bordas: 0 = desligada, 1 = rapida, 2 = SMAA
    int crt = 0;            // filtro de TV antiga: 0 = desligado, 1 = linhas, 2 = tubo
    bool climate = true;         // clima do modo historia: luz de fim de tarde, sol, folhas e areia (95% a pedido)
    int climate_light = 95, climate_wind = 70;
    bool climate_fights = true; // tambem nas lutas
    bool cloth = true;          // fisica da roupa, da faixa e do cabelo
    int cloth_force = 70;
    bool grass = true;          // grama 3D nos chaos verdes
    bool water = true;          // agua espelhada e chakra nos pes
    bool golden = true;         // luz dourada de fim de tarde (falso = natural)
    int rain = 1;               // chuva: 0 desligada, 1 as vezes, 2 sempre
    bool material = true;       // pano, cabelo, pele, couro e metal ponto por ponto
    bool real_light = true;     // luz atual nos personagens (falso = sombra de desenho)
    int screen_rate = 0;        // quadros na tela: 0 os do jogo, 1 120, 2 144, 3 os do monitor
    int model = 3;              // personagens arredondados: 1 = original, 2, 3
    bool relief = true;          // quadro pesado: menos pontos nos blocos mais carregados, para nao cair de 60
    bool sharp_shadows = true;   // sombra dos personagens com todas as amostras (so faz diferenca acima de 1x)
    bool hud_ratio = true;       // interface na proporcao certa em 16:9
    int buttons = 0;             // botoes na tela: 0 = conforme o controle, 1 = PlayStation, 2 = Xbox
    int language = 0;       // menu: 0 = o do Windows, 1 = portugues, 2 = ingles
    bool direct_save = true;     // carregar o ultimo save e salvar no ponto do mapa sem perguntas
    int fast_speed = 3;     // avanco rapido: 2x a 5x
    bool fast_toggle = false;
    int slot = 1;           // espaco de "salvar em qualquer ponto"
    bool backup = true;     // copia automatica do memory card
    bool fine_downscale = true;  // reduz a imagem interna usando todos os pontos
    bool show_fps = false;
    bool aniso = true;      // chao e paredes nitidos de longe
    int glow = 0, corner = 0, rim = 0;   // brilho dos golpes, sombra nos cantos, luz de contorno (0 a 100; 0 = desligado)
    int brightness = 0, contrast = 0, saturation = 0, warmth = 0;  // -50 a 50; 0 = como no jogo
    bool video_sharp = true;     // videos do disco mais nitidos
    bool auto_tune = false;      // baixar os efeitos sozinho quando o jogo pesar
    int theme = 0;
    bool discord = false;
    bool news = true;            // avisar quando sair versao nova
    bool ending_seen = false;    // o convite para o Heroes 3 no fim da historia ja apareceu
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
    int pad[kActions];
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
bool in_english();  // idioma do menu e dos avisos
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
void poll_hotkeys(SDL_GameController *first, SDL_GameController *second);
int fast_speed();         // 1 = normal
// botoes do PS2 ligados a uma tecla / botao do controle (para nao perder toques mais curtos que um quadro)
std::uint16_t key_bits(int scancode);
std::uint16_t pad_bits(int button);

}  // namespace pn_menu
