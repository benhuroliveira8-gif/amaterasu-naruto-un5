#pragma once
// [Projeto N] SMAA 1x sobre a imagem do jogo, na resolucao interna, antes de ir para a janela.
#include <webgpu/webgpu.h>

#include <cstdint>

namespace ps2::gs::gpu::smaa {
// Prepara as texturas para o tamanho pedido. Devolve a imagem final (1x1 preta se `width` for 0), ou nullptr se falhar.
WGPUTextureView prepare(WGPUDevice device, WGPUQueue queue, std::uint32_t width, std::uint32_t height);
// Onde a imagem crua do jogo deve ser desenhada (RGBA8) antes de `encode`.
WGPUTextureView input();
void encode(WGPUCommandEncoder encoder);
}
