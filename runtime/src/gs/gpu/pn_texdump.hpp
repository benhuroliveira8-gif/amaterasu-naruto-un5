// [Projeto N] Gravacao de texturas do jogo em PNG (base para o pacote de texturas HD).
// Ligado pela variavel de ambiente PN_DUMP_TEX=<pasta> (ex.: PN_DUMP_TEX=texturas_dump).
// Guarda cada envio de imagem do EE para a VRAM (BITBLTBUF/TRXPOS/TRXREG + dados lineares)
// e, quando um desenho usa essa area como textura (TEX0), decodifica com a paleta (CLUT) e grava.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace pn_tex {

bool enabled();
void upload_begin(std::uint32_t dbp, std::uint32_t dbw, std::uint32_t dpsm, std::uint32_t dsax, std::uint32_t dsay, std::uint32_t w, std::uint32_t h);
void upload_data(const std::uint8_t *data, std::size_t bytes);
// Chamado quando um desenho com textura (TME) e montado; tex0 = registrador TEX0 do contexto.
void on_draw(std::uint64_t tex0);
// PNG sem compressao; cores 0xAABBGGRR
bool save_png(const std::string &path, std::uint32_t w, std::uint32_t h, const std::vector<std::uint32_t> &rgba);

}  // namespace pn_tex
