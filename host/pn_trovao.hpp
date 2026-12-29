// Trovao calculado pela fisica do raio. Ver pn_trovao.cpp
#pragma once
#include <cstddef>
#include <cstdint>
namespace pn_trovao {
void prepare();                                                          // calcula os sons em segundo plano, uma vez
void strike(float near);                                                 // 0 longe a 1 perto
bool sounding();
void add(float *stereo, std::size_t frames, float volume);               // soma o que esta tocando
}  // namespace pn_trovao
