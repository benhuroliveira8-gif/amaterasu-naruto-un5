#pragma once
// [Amaterasu] Salvar e carregar sem perguntas (ver src/pn_salvar.cpp).
namespace ps2::salvar {
enum class Aviso { nenhum, salvando, salvou, carregando, carregou, parou };
void set_enabled(bool on);
void tick();  // uma vez por quadro do jogo
Aviso take_notice();  // o que aconteceu desde a ultima pergunta (para o aviso na tela)
}
