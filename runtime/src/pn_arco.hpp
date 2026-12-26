#pragma once
// [Projeto N] Conteudo extra ("arco.pn"): arquivos virtuais e fichas novas aplicados por cima do jogo, sem mexer na ISO.
#include <cstdint>
#include <string>
#include <vector>

namespace pn_arco {
bool load(const std::string &path);  // false se nao houver arquivo valido; o jogo segue normal
bool active();
void chapter_files(bool on);  // liga os arquivos que so valem no capitulo extra (o ponto salvo na volta desfaz tudo)
void on_vblank();  // aplica na memoria do jogo o que ainda nao foi aplicado
// Leitura de setores virtuais (acima do fim do disco). Devolve false se o setor nao for daqui.
// Escreve a proxima luta (numeros de personagem, ajudantes e cenario). Devolve false se o jogo ainda nao criou o objeto.
bool order(unsigned player, unsigned helper, unsigned enemy, unsigned enemy_helper, unsigned stage);
// Capitulo extra
struct Sound { std::uint32_t rate = 0, channels = 1, samples = 0, loop = 0; const std::uint8_t *data = nullptr; };  // IMA ADPCM, 4 bits
std::uint32_t version();
bool has_chapter_files();
void overlay(std::uint32_t sector, std::uint32_t count, void *out);  // depois de uma leitura do disco
std::string chapter_script();
bool sound(const std::string &name, Sound &out);
bool image(const std::string &name, int &width, int &height, std::vector<std::uint8_t> &rgba);
bool read(std::uint32_t sector, std::uint32_t count, void *out);
}
