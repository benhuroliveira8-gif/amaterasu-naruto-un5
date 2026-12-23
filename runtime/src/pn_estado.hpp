#pragma once
// [Projeto N] Arquivo de "salvar em qualquer ponto" (.sav): cabecalho, estado compactado e conferencia.
#include <cstdint>
#include <string>
#include <vector>

namespace pn_estado {
bool is_save(const std::string &path);  // termina em .sav
bool write(const std::string &path, const std::vector<std::uint8_t> &raw, std::uint64_t card);
// Devolve false sem mexer em nada se o arquivo estiver incompleto, estragado ou for de outra versao.
bool read(const std::string &path, std::vector<std::uint8_t> &raw, std::uint64_t &card, std::string &why);
}
