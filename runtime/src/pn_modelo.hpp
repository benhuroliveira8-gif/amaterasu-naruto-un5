#pragma once

#include <cstdint>

namespace ps2::pn_modelo {

// antes de um programa da VU1: le os vertices do personagem, se for um. key identifica o programa
void begin(std::uint64_t key, std::uint32_t pc, const std::uint8_t *mem, std::uint32_t top);
// no XGKICK: devolve true se ja mandou o pacote dividido no lugar do original
bool kick(const std::uint8_t *mem, std::uint32_t address);
void end();

}
