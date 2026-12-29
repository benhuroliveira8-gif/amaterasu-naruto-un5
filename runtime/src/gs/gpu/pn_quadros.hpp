#pragma once
// [Projeto N] Quadros intermediarios (120, 144 fps...): guarda as duas ultimas imagens prontas e monta as do meio (quadros.wgsl).
#include <webgpu/webgpu.h>

#include <cstdint>

namespace ps2::gs::gpu::quadros {
// textura onde a imagem nova deve ser desenhada; nullptr se a placa nao aceitar
WGPUTextureView next(WGPUDevice device, WGPUTextureFormat format, std::uint32_t width, std::uint32_t height);
// a imagem de `next` ficou pronta; `count` = passadas do jogo ate aqui, `hz` = passadas por segundo
void arrived(std::uint64_t count, double hz);
// instante a mostrar agora (0 = imagem de antes, 1 = a de agora); troca de imagem quando chega a hora
float moment(WGPUDevice device, WGPUQueue queue);
// desenha em `target` a imagem do instante `t`
void draw(WGPUQueue queue, WGPUCommandEncoder encoder, WGPUTextureView target, float t);
void forget();  // tela de menu, pausa, troca de tamanho
bool ready();
}
