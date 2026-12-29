#pragma once
#include <cstddef>
#include <cstdint>
// [Projeto Amaterasu] Fisica da roupa: faixa da testa, cabelo preso, cachecol e abas da roupa balancam com o vento e com o
// movimento do personagem. Ver src/pn_roupa.cpp.
namespace pn_roupa {
struct Tube {  // pedaco de roupa entre duas juntas, e quanto a barra dele saiu do lugar
    float a[3] = {}, b[3] = {}, push[3] = {}, wide = 0.0f;
    std::uint32_t id = 0;
};
struct Camera { float eye[3] = {}, axis[3][3] = {}; };  // direita, baixo e frente, no mundo
struct Joint {  // onde fica cada parte do corpo, para o material (pele, cabelo, pano, couro, metal)
    enum Kind : std::uint32_t { head, hand, foot, elbow, knee, hip } kind = head;
    float at[3] = {}, up[3] = {}, front[3] = {}, bend = 0.0f;
    std::uint32_t id = 0;
};
std::size_t joints(Joint *to, std::size_t most, Camera &camera);  // so leitura: vale tambem nos golpes definitivos
std::size_t tubes(Tube *to, std::size_t most, Camera &camera);  // qualquer thread; tudo no espaco do mundo
void set_options(bool on, int strength);  // forca de 0 a 100
}
