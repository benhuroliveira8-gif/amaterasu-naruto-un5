// [Amaterasu] Uma textura desenhada pelo jogo e depois ampliada num triangulo nao pode virar uma grade de pontos
// com o periodo da escala interna (sombras dos personagens). PS2_SCALE=3 ./hd_shadow_test
#include "gs/gs.hpp"
#include "ps2/system.hpp"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <vector>
using ps2::gs::write;
void register_generated_code();
static std::uint64_t xyz(double x, double y) { return static_cast<std::uint64_t>(std::lround((x + 1024) * 16)) | (static_cast<std::uint64_t>(std::lround((y + 1024) * 16)) << 16) | (1ull << 32); }
static void frame(unsigned fbp, unsigned fbw) {
    write(0x4C, fbp | (static_cast<std::uint64_t>(fbw) << 16));
    write(0x40, (511ull << 16) | (511ull << 48));
    write(0x18, (1024ull * 16) | ((1024ull * 16) << 32));
    write(0x47, 0x30000); write(0x4E, 0x180 | (1ull << 32)); write(0x1A, 1); write(0x46, 1);
}
int main(int argc, char **argv) {
    const int tw = argc > 1 ? std::atoi(argv[1]) : 9;
    ps2::init_graphics();
    // mapa: listras inclinadas finas (diferem entre as amostras de um mesmo texel), em 128x128 na pagina 0xC0
    frame(0xC0, 8);
    write(0x00, 6); write(0x01, 0x80000000ull); write(0x05, xyz(0, 0)); write(0x05, xyz(512, 512));
    for (int i = -128; i < 128; i += 2) {
        write(0x00, 3); write(0x01, 0x80FFFFFFull);
        write(0x05, xyz(i, 0)); write(0x05, xyz(i + 1, 0)); write(0x05, xyz(i + 128, 128));
        write(0x00, 3);
        write(0x05, xyz(i + 1, 0)); write(0x05, xyz(i + 129, 128)); write(0x05, xyz(i + 128, 128));
    }
    // tela: dois triangulos com 64x64 texels do mapa esticados em 256x256
    frame(0, 8);
    write(0x00, 6); write(0x01, 0x80000000ull); write(0x05, xyz(0, 0)); write(0x05, xyz(512, 512));
    write(0x06, (0xC0ull * 32) | (8ull << 14) | (static_cast<std::uint64_t>(tw) << 26) | (static_cast<std::uint64_t>(tw) << 30) | (1ull << 34) | (1ull << 35));
    write(0x14, 1ull << 5 | 1ull << 6); write(0x08, 5); write(0x3F, 0);
    const double p[6][2] = {{0, 0}, {1, 0}, {0, 1}, {1, 0}, {1, 1}, {0, 1}};
    write(0x00, 3 | 0x10 | 0x100); write(0x01, 0x80808080ull);
    for (auto &v : p) {
        write(0x03, static_cast<std::uint64_t>((8 + v[0] * 64) * 16) | (static_cast<std::uint64_t>((8 + v[1] * 64) * 16) << 16));
        write(0x05, xyz(v[0] * 256, v[1] * 256));
    }
    ps2::gs::DisplayRegs r{};
    r.pmode = 0x7F67; r.smode2 = 1; r.dispfb[0] = r.dispfb[1] = 0x1000;
    r.display[0] = 0x1FF9FF02049290ull; r.display[1] = 0x1FF9FF02048290ull;
    std::vector<std::uint32_t> px; std::uint32_t w = 0, h = 0;
    ps2::gs::display(r, px, w, h);
    const int s = std::getenv("PS2_SCALE") ? std::atoi(std::getenv("PS2_SCALE")) : 1;
    // salto medio entre vizinhos dentro de cada pixel do PS2: imagem ampliada 4x muda pouco de um ponto para o outro
    double jump = 0, level = 0; long n = 0;
    for (int y = 40 * s; y < 200 * s; ++y)
        for (int x = 40 * s; x < 200 * s; ++x) {
            const int a = px[y * w + x] & 255, b = px[y * w + x + 1] & 255;
            jump += std::abs(a - b); level += a; ++n;
        }
    std::printf("tw=%d escala=%d imagem %ux%u nivel %.1f salto medio %.2f\n", tw, s, w, h, level / n, jump / n);
    std::fflush(stdout);
    std::_Exit(0);
}
