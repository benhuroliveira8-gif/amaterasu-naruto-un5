#pragma once
// [Amaterasu] Traducao do texto do jogo, trocada na hora em que o jogo le cada frase.
#include <cstddef>
#include <string>

namespace ps2::traducao {
std::size_t load(const std::string &path);  // devolve quantas frases leu
void set_enabled(bool on);
void collect_missing(const std::string &path);  // anota as frases ainda sem traducao (so para uso local: e texto do jogo)
}
