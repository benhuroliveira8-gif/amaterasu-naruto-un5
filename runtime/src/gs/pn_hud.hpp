#pragma once
// [Projeto N] Interface na proporcao certa em 16:9: a imagem e esticada para 16:9, entao os desenhos 2D da interface
// (barras de vida, retratos, mapa, textos) sao estreitados para 3/4 da largura antes de ir para a GPU.
#include "gs.hpp"

namespace ps2::gs::hud {
void set_enabled(bool on);
bool enabled();
// Chamado para cada primitiva; devolve os vertices a usar (os proprios, se nada muda).
const Vertex *adjust(const State &s, const Vertex *v, int count, Vertex (&copy)[3]);
}
