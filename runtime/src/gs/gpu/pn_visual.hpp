// [Projeto N] O que o menu liga na imagem do UN5 e o que o painel de desempenho mostra da placa de video.
#pragma once

#include <cstdint>
#include <string>

namespace ps2::gs::gpu {

struct Look {            // imagem final (vale na hora, sem refazer a cena)
    float brightness = 0.0f, contrast = 1.0f, saturation = 1.0f, warmth = 0.0f;
    float video = 0.0f;  // nitidez dos videos (0 a 1)
};
void set_look(const Look &look);
void set_scene_effects(std::uint32_t packed);  // brilho | sombra nos cantos << 8 | luz de contorno << 16 (0 a 255 cada)
void set_aniso(bool on);

// Quadros intermediarios: o jogo faz 30 imagens por segundo; com hz > 0 a tela recebe `hz` por segundo, com o movimento preenchido
void set_smooth(int hz);
int smooth_hz();
void hold_smooth(bool on);  // menu aberto ou jogo parado
bool between_ready();
void present_between();
bool between_room();
void set_between_hook(void (*hook)());  // chamada entre um pedaco e outro do trabalho da placa: mostra o quadro que estiver na hora

// Antes e depois: guarda a proxima imagem como "antes" e mostra as duas, divididas em `split` (0 a 1; negativo = desligado)
void keep_before();
bool before_ready();
void set_split(float split, std::uint32_t before_options = 0);  // o que vale no lado "antes": bits de video_options, 256 = cores

struct Card {
    std::string name;
    bool integrated = false, software = false;
    std::uint32_t scale = 1;                   // resolucao interna em uso
    std::uint64_t textures = 0, reserved = 0;  // bytes das texturas HD: usados e reservados
};
Card card();
// PN_AUTO=1: a resolucao interna e escolhida pela placa, na abertura (`screen_lines` = altura do monitor)
void set_screen_lines(int lines);

}  // namespace ps2::gs::gpu
