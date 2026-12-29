// [Projeto N] Nomes de textura compativeis com os pacotes de texturas HD do PCSX2.
//
// O PCSX2 nomeia cada textura substituta como
//   <hash da textura>-<hash da paleta>-<bits>.png   (formatos com paleta: T8/T4/T8H/T4HL/T4HH)
//   <hash da textura>-<bits>.png                    (formatos diretos)
//   ...-r<largura>x<altura>-<bits>.png              (textura usada so numa regiao, pelo CLAMP)
// onde os hashes sao XXH3-64. Esta e uma implementacao propria do mesmo calculo, feita a partir da
// descricao do algoritmo do PCSX2 (GPL-3, nao copiado): blocos brutos de 256 bytes da memoria do GS
// em ordem de bloco, ou os texels expandidos quando a textura e menor que um bloco ou o formato nao
// ocupa os 32 bits; paleta como cores de 32 bits na ordem dos indices.
//
// Ligado por PN_TEX_HD=<pasta com os .png do pacote> (procura em subpastas tambem).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace pn_hd {

// true quando PN_TEX_HD esta definido: o motor tambem mantem a copia da memoria do GS na CPU,
// que e o que o hash le.
bool mirror();

// F4: liga/desliga a troca pelas texturas HD com o jogo rodando (o reconhecimento continua).
bool live();
void toggle_live();
void set_live(bool on);

// Regiao da textura (modo REGION_CLAMP / REGION_REPEAT do registrador CLAMP): o PCSX2 calcula o hash so
// do retangulo usado e poe "-r<largura>x<altura>" no nome. x0..x1 / y0..y1 em texels (x1/y1 exclusivos).
struct Region {
    std::uint32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    bool hx = false, hy = false;
    bool any() const { return hx || hy; }
};
Region region_for(std::uint64_t tex0, std::uint64_t clamp);

// Calcula o nome (sem extensao) no formato do PCSX2 para TEX0/TEXA/CLAMP atuais.
std::string name_for(std::uint64_t tex0, std::uint64_t texa, std::uint64_t clamp);


// Avisa que uma faixa da memoria do GS mudou (envio, copia local ou leitura da GPU): so as texturas
// sobre essas paginas de 8 KB sao recalculadas. all_changed() = a memoria inteira.
void pages_changed(std::uint32_t first_byte, std::uint32_t last_byte);
void all_changed();
// A paleta do GS foi recarregada (CLD): texturas com paleta sao recalculadas.
void clut_changed();
// Diagnostico: a memoria da GPU foi copiada para a CPU (bytes).
void note_download(std::uint64_t bytes);
bool name_is_stale();  // o ultimo cached_name pode estar velho
const std::string *plain_copy(const std::string &name);  // nome da copia 1x; nulo = ainda nao vale a pena
bool is_plain(const std::string &name);
void note_mirror_ns(std::uint64_t ns);  // [diagnostico] tempo gasto escrevendo o espelho na CPU

// ---- Substituicao (texturas HD na GPU) ----
struct Loaded {
    std::string name;
    std::uint32_t w = 0, h = 0;             // 0 = falhou (arquivo ruim ou tamanho que nao bate)
    std::vector<std::uint32_t> rgba;       // cores 0xAABBGGRR; alfa como no PNG do pacote (escala do PS2, 0x80 = opaco)
};
// Nome da textura atual (com cache; recalcula quando a memoria muda). nullptr se o pacote esta desligado.
const std::string *cached_name(std::uint64_t tex0, std::uint64_t texa, std::uint64_t clamp);
// Chave da imagem que substitui a textura: a versao em portugues (se ligada) ou a do pacote HD (se ligado); nullptr = nenhuma.
const std::string *replacement(const std::string &name);
// Imagens com palavras em portugues (traducao/imagens): acompanham "Textos em portugues" do menu.
void set_words(bool on);
bool words_live();
// Botoes do controle: map = uma letra por tipo de icone (ver pn_botoes.hpp); vazio = simbolos do PlayStation.
void set_buttons(const std::string &map);
unsigned buttons_version();
// Se a textura mostra botoes e a troca esta ligada: chave da imagem com os botoes trocados, feita a partir de "base"
// (a imagem que ja a substituia, ou nullptr = a propria textura do jogo). Senao devolve "base".
const std::string *with_buttons(const std::string &name, const std::string *base);
// Existe pacote HD ou imagens em portugues? (define o tamanho do buffer na GPU)
bool has_images();
bool has_pack();  // so o pacote HD
// Pede para carregar a versao HD em segundo plano: tw/th = tamanho da textura original em texels,
// cap = fator maximo de aumento guardado na GPU (a imagem e reduzida se o pacote tiver mais).
void request(const std::string &name, std::uint32_t tw, std::uint32_t th, std::uint32_t cap, std::uint64_t tex0, std::uint64_t texa, std::uint32_t left = 0, std::uint32_t top = 0);
bool pop_ready(Loaded &out);

}  // namespace pn_hd
