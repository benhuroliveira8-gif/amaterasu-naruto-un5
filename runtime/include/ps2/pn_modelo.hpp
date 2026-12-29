// [Projeto N] Modelos mais redondos: cada triangulo dos personagens vira varios, curvados pelas normais do proprio jogo.
#pragma once

namespace ps2::pn_modelo {

// 1 = como no PS2; 2 a 4 = divisoes por aresta
void set_level(int level);
int level();
void set_light(bool realistic);  // luz atual nos personagens, no lugar da sombra de desenho
void set_material(bool on);      // pano, cabelo, pele, couro e metal calculados ponto por ponto na placa de video
bool material();

struct Look {  // para o programa de video: tudo visto da camera (direita, baixo, para o olho)
    float sun[3] = {0.0f, -0.6f, 0.8f}, up[3] = {0.0f, -1.0f, 0.0f};
    float wet = 0.0f, cloud = 0.0f, flash = 0.0f;
};
Look look();

}
