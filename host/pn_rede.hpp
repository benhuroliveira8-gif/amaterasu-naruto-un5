// [Projeto N] As duas unicas coisas que o jogo faz fora do PC, cada uma com sua chave no menu:
//   aviso de versao nova: pergunta ao GitHub qual e a ultima versao publicada (nao envia nada do jogador)
//   status no Discord: conta ao Discord instalado no PC o que esta sendo jogado (desligado de fabrica)
#pragma once

#include <string>

namespace pn_rede {
void check_version();              // em segundo plano, uma vez
std::string newer_version();       // "1.3.0-beta" se ha uma mais nova que esta; vazio = nao
bool is_newer(const std::string &found, const std::string &mine);
std::string tag_of(const std::string &json);
extern const char *const kReleases;

bool discord_possible();           // ha um codigo de aplicativo (versao.hpp)
void discord(bool on, const std::string &details, const std::string &state);  // pode chamar sempre; so envia se mudou
}
