// [Projeto N] Clima do modo historia: luz de fim de tarde, sol com raios, nevoa ao longe e o que o vento leva (folhas, areia).
// O mapa e a camera sao lidos da memoria do jogo a cada quadro; o desenho fica em gs.wgsl (air_*).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace pn_clima {

enum Kind : std::uint32_t { none, village, forest, desert, field, cave, night, room };

struct Print {              // pegada na areia
    float at[3], front[2];  // centro da sola e direcao da ponta do pe
    float born;             // hora em que foi feita (segundos de jogo)
    float side;             // -1 esquerdo, 1 direito
    float seen = 0.0f;      // ultima vez que o pe foi visto parado aqui
};
void foot_at(std::uint32_t id, const float *at, float ground);     // thread do jogo: onde esta cada pe
void step_on(const float *foot, const float *front, bool left);  // thread do jogo: um pe firme no chao
std::size_t prints(Print *to, std::size_t room);                 // thread de desenho

struct Scene {               // o que muda a cada quadro
    std::uint32_t kind = none;
    std::uint32_t fight = 0; // 1 luta: a camera olha sempre para o mesmo lado, e o sol fica diante dela
    float strength = 0.0f;   // entra aos poucos quando o mapa abre
    float rain = 0.0f;       // pingos caindo, 0 a 1
    float cloud = 0.0f;      // ceu fechado, 0 a 1: fecha antes da chuva e abre depois
    float wet = 0.0f;        // chao molhado: demora a encharcar e a secar
    float flash = 0.0f;      // clarao do raio
    float turf = -1.0e9f;    // so nasce grama acima desta altura
    float water = -1.0e9f;   // altura da agua neste lugar (rio, lago); sem agua, bem la embaixo
    float bed = -1.0e9f;     // abaixo desta altura e so o reflexo que o jogo desenha numa poca: a nevoa nao vale
    float feet[6][4] = {};   // pes perto da agua: lugar e altura acima dela
    std::uint32_t feet_count = 0;
    float bolt = 0.0f;       // para que lado caiu, em radianos
    float time = 0.0f;       // segundos de jogo (para com a pausa)
    float eye[3] = {};
    float view[3][3] = {};   // eixos da camera no mundo: direita, baixo, frente
    float scale[2] = {};     // pontos da tela por unidade, a distancia 1
};

void set_options(bool on, int light, int wind, bool fights);  // luz e vento de 0 a 100
void set_golden(bool on);                        // luz de fim de tarde dourada (falso = natural)
bool golden();
void set_grass(bool on);
void set_water(bool on);                         // agua espelhada e chakra nos pes
float grass();                                   // altura da grama 3D, 0 a 1
void set_rain(int mode);                         // 0 desligada, 1 dinamica (sol, nuvens, chuva, sol...), 2 sempre
float rain_sound();                              // 0 a 1; abafada dentro de casa
float soaked();                                  // roupa e cabelo molhados, 0 a 1
float cloudy();
float flash();
unsigned thunder(float &how_near);                   // numero do ultimo trovao e se foi perto (0 a 1)
bool showing();                                  // o clima esta na tela agora?
void on_vblank();                                // thread do jogo
void take(const void *scene);                    // thread de desenho: chegou a camera deste quadro
const Scene &scene();                            // thread de desenho
std::array<float, 3> breeze(float time, const std::array<float, 3> &at);  // vento neste ponto, em unidades por segundo (para a roupa)
bool sandy();                                    // ha areia no chao deste mapa
bool ultimate();                                 // golpe definitivo: cenario, luz e roupa sao animados pelo jogo
float light();
float wind();

}  // namespace pn_clima
