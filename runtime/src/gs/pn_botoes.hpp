#pragma once
// [Projeto N] Botoes na tela iguais ao controle: troca os simbolos do PlayStation desenhados nas texturas do jogo
// (bola, triangulo, quadrado, X, L1...) pelas letras de um controle de Xbox. As letras sao desenhadas aqui, por linhas;
// a tabela so guarda o codigo da textura e a posicao de cada icone (nenhuma arte do jogo).
#include <cstdint>
#include <string>
#include <vector>

namespace pn_hd::botoes {
struct Icon {
    std::uint8_t kind;  // 0 bola, 1 triangulo, 2 quadrado, 3 X, 4 L1, 5 R1, 6 L2, 7 R2, 8 R3
    std::uint16_t x, y, w, h;
    std::uint8_t rot;   // 1 = o jogo desenha esta textura deitada
};
constexpr int kKinds = 9;
// Icones da textura (nome no formato do PCSX2) ou nullptr.
const std::vector<Icon> *find(const std::string &name);
// Desenha sobre a imagem w x h (cores 0xAABBGGRR, alfa 0x80 = opaco) da textura de tw x th texels.
// map[tipo] = '0'..'9': A, B, X, Y, LB, RB, LT, RT, LS, RS.
void paint(std::vector<std::uint32_t> &rgba, std::uint32_t w, std::uint32_t h, std::uint32_t tw, std::uint32_t th, const std::vector<Icon> &icons, const std::string &map);
}
