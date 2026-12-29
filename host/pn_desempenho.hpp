// [Projeto N] Desempenho em palavras simples (para o menu e o log), qualidade conforme o PC e o arquivo de relato.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace pn_desempenho {

// ---- medidas (uma vez por quadro / por segundo, enquanto o jogo roda)
void frame(double ms, bool late);
void between_late(double ms);  // quanto um quadro do meio saiu fora da hora
void shown();              // um quadro foi para a tela (com quadros intermediarios)
double screen_fps();       // quadros por segundo na tela; 0 = os mesmos do jogo
struct Load { double fps = 0, gpu = 0, game = 0, geometry = 0, drawing = 0, memory_mb = 0; };  // 0 a 100, em % do tempo
void second(const Load &l);

enum class Heavy { nothing, gpu, processor };
struct Summary {
    bool ready = false;            // ja ha alguns segundos de jogo medidos
    double fps = 0, target = 60, late_percent = 0, worst_ms = 0;
    Load load;
    Heavy heavy = Heavy::nothing;  // o que segura o jogo
};
Summary summary(double target);
std::vector<float> history();      // ultimos 240 quadros, em ms
std::string log_line();

void prefer_speed();     // Windows: sem economia de energia, um pouco na frente
void reset();                      // esquece as medidas (mudou a qualidade)
bool struggling(double target);    // pesado ha uns 15 segundos seguidos

// ---- relato: relatos/amaterasu_<data>.zip com o log, as configuracoes e o PC. Sem nada do jogo e sem o nome do usuario.
std::string write_report(const std::string &system_text);  // caminho do arquivo; vazio = nao deu
void show_file(const std::string &path);                   // abre a pasta com o arquivo escolhido
void open_page(const char *url);
std::string clean(const std::string &text);                // tira o nome do usuario dos caminhos
std::string machine();                                     // Windows, processador e memoria

}  // namespace pn_desempenho
