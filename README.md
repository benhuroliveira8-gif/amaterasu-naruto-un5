# Projeto Amaterasu Naruto UN5

Porte de fã, não oficial, de *Naruto Shippuden: Ultimate Ninja 5* (PS2, versão europeia SLES-55605) para PC.
O código do jogo é traduzido para C++ e compilado, em vez de emulado.

> **Este repositório não contém o jogo.** Não há executável pronto, ISO, código traduzido nem texturas.
> Você precisa do seu próprio disco original, e a tradução é feita no seu computador.
> Projeto sem fins lucrativos e sem ligação com os donos do jogo ou da marca.

**English:** an unofficial fan-made Windows port of Naruto Shippuden: Ultimate Ninja 5. No game files included: open `Amaterasu.exe`, pick the unmodified `.iso` of your own European disc (SLES-55605), and it builds the game on your PC. Menus are in Portuguese for now. Bug reports in English are welcome.

> **Versão beta.** Pode ter defeitos, e nem toda cópia do disco foi testada. Se algo falhar, conte em *Issues*.

## Como jogar (Windows 10/11, 64 bits)
1. Baixe o `Amaterasu-*-Windows-x64.zip` na [página de versões](https://github.com/benhuroliveira8-gif/amaterasu-naruto-un5/releases) e extraia a pasta inteira.
2. Abra o `Amaterasu.exe` e escolha a ISO do seu disco europeu (SLES-55605, sem modificações).
3. Espere a montagem. É demorada, mas só acontece uma vez, e continua de onde parou se for fechada.
4. Clique em **Jogar agora**. Da próxima vez, o mesmo `Amaterasu.exe` já abre o jogo.

Não precisa instalar compilador nem Python: vai tudo na pasta. Mais detalhes no `LEIA-ME.txt`.
Se a imagem falhar por causa do driver, defina a variável de ambiente `AMATERASU_GPU` como `vulkan` ou `dx12`.

### Atualizar
Extraia o pacote novo por cima da pasta antiga e monte de novo. O save e as configurações continuam lá.
As mudanças de cada versão estão em [NOVIDADES.md](NOVIDADES.md).

### Achou um defeito?
Aperte **F9** na hora e abra uma *issue* com a imagem da pasta `capturas` e o `logs/jogo.log`.
**Não envie** `estado.bin`, `motor/un5.exe`, ISO ou texturas: contêm partes do jogo e serão apagados.

## Como funciona a montagem
O Amaterasu confere o disco, traduz o código do jogo (EE e VU1) para C++, compila com o clang que vem no Zig
e junta com o motor já pronto. O arquivo `montador/vu1_receita.txt` só tem posições e tamanhos dentro do
executável do disco, sem código do jogo.

## Para desenvolvedores
O pacote é gerado no Linux com `scripts/pacote_windows.sh` (as dependências estão no começo do arquivo).

## Recursos
- Resolução interna de 1x a 5x e suavização de bordas
- Tela 16:9 e ritmo de 60 ou 50 Hz
- Menu de configurações no jogo (F1): gráficos, tela, áudio e controles
- Suporte a pacotes de texturas HD no formato do PCSX2 (baixados à parte; a janela inicial e o menu F1 pedem a pasta)

## Problemas conhecidos
- Raramente podem aparecer listras na imagem ou pequenos defeitos nas legendas
- HUD e menus 2D ficam um pouco esticados em 16:9
- A 60 Hz a luta roda cerca de 20% mais rápida que na versão europeia original

## Créditos
- Motor: [PS2 Web Recomp](https://github.com/snuri00/ps2-web-recomp), de Samir Nuri (MIT)
- Tela 16:9: valor descoberto por ElHecht (coleção de patches do PCSX2)
- Menu: Dear ImGui (MIT). Também usa xxHash (BSD-2), stb_image, SDL2 e wgpu-native
- Compilador portátil: Zig (MIT), com clang/LLVM, libc++ e mingw-w64
- Texturas HD: [pacote do yamijpg](https://gbatemp.net/threads/naruto-shippuden-ultimate-ninja-5-sles-55605-hd-texture-pack.683847/), baixado da página dele
