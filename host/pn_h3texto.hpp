// [Projeto N] Traducao do Heroes 3: troca os textos na hora em que o jogo le o disco. A ISO do jogador nunca e alterada
// e a nossa lista nao carrega o texto original, so a impressao digital de cada frase.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace pn_h3texto {
using Read = std::function<bool(std::uint64_t offset, std::uint32_t size, void *out)>;
using Part = std::function<void(std::uint64_t offset, const void *data, std::size_t size)>;
std::size_t load(const std::string &path);  // quantas frases ha na lista
bool build(const Read &read, const Part &part, std::string &report);
}
