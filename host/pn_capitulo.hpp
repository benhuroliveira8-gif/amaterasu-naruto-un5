// [Projeto N] Capitulo extra: cenas (artes, vozes e musica do disco do jogador) e lutas em sequencia, por cima do jogo.
// O conteudo vem do arco.pn (registros 5 = imagem, 6 = roteiro, 7 = som). Sem esse arquivo, nada aparece.
#pragma once

#include <SDL.h>

#include <cstdint>
#include <string>

struct ImFont;

namespace pn_capitulo {
bool available();
bool running();          // o capitulo esta em andamento
bool scene();            // cena na tela: o jogo fica parado e os botoes sao da cena
bool navigating();       // indo para a luta: o port aperta os botoes e a tela fica coberta
bool wants();            // precisa desenhar por cima
std::uint16_t auto_buttons();
bool process_event(const SDL_Event &e, bool confirm, bool skip);  // confirm = Cruz, skip = Start (ja com o mapeamento do jogador)
void on_vblank();        // na thread do EE
void draw(float w, float h, ImFont *font, ImFont *bold, float scale);
void tab();              // pagina no menu F1
extern bool (*english)();
extern float (*volume)();
extern void (*toast)(const std::string &);
extern void (*close_menu)();
}
