// [Projeto N] Expansao: Ultimate Ninja Heroes 3, do PSP do proprio jogador, dentro da mesma janela.
// Quem roda o jogo e o PPSSPP (GPL 2.0 ou posterior), carregado como biblioteca (heroes3/ppsspp_libretro); aqui so ficam
// a imagem, o som, os botoes e os pontos salvos. Sem a biblioteca, a pagina do F1 nao aparece.
#pragma once

#include <SDL.h>

#include <cstdint>
#include <string>

namespace pn_heroes {
bool available();   // a biblioteca veio no pacote
bool active();      // o Heroes 3 esta aberto (o UN5 fica parado)
void draw(float w, float h);
void tab(bool launcher);  // pagina no menu F1
bool ready();       // a ISO ja foi escolhida
bool has_saved();   // ha um ponto para "Continuar"
void open(bool resume);
void leave();       // guarda o ponto e volta ao UN5
void choose();      // janela para apontar a ISO
bool wait_picture(unsigned ms);  // espera a proxima imagem; false = nada novo para mostrar
void sound_changed();            // o jogador trocou a saida de som
void input(std::uint16_t buttons, std::uint8_t lx, std::uint8_t ly);  // botoes no formato do controle de PS2
void state(bool load, int slot);   // F5 / F8
bool photo(const std::string &path);  // F9
void tick();        // uma vez por volta da janela, na thread dela
void shutdown();    // antes de fechar o programa: guarda o ponto e fecha
extern bool (*english)();
extern float (*volume)();
extern bool (*menu_open)();
extern int (*speed)();
extern void (*toast)(const std::string &);
extern void (*close_menu)();
extern SDL_AudioDeviceID (*open_audio)(const SDL_AudioSpec &want, SDL_AudioSpec &have);  // na saida escolhida no F1
extern SDL_Window *(*window)();
}
