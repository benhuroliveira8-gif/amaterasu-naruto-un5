#pragma once
// O fundo animado do Montador: um eclipse em chamas sobre montanhas. Tudo e calculado aqui; nada vem do jogo.
#include <SDL.h>

namespace arte {
// a cena e pensada em 1120 x 660 pontos
inline constexpr float kWidth = 1120, kHeight = 660, kSunX = 812, kSunY = 262, kSunR = 122;
void start(SDL_Renderer *r, int w, int h);
// heat: forca do fogo (0 a 1); part: quanto do anel ja acendeu (0 a 1)
void draw(SDL_Renderer *r, int w, int h, float seconds, float dt, float heat, float part, bool still);
}  // namespace arte
