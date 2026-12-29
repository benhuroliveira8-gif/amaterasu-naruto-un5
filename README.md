# Projeto Amaterasu Naruto UN5

Porte de fã, não oficial, de *Naruto Shippuden: Ultimate Ninja 5* (PS2, versão europeia SLES-55605) para PC.
O código do jogo é traduzido para C++ e compilado, em vez de emulado.

> **Este repositório não contém o jogo.** Não há executável pronto, ISO, código do jogo nem texturas.
> Você precisa do seu próprio disco original, e a montagem é feita no seu computador.
> Projeto sem fins lucrativos e sem ligação com os donos do jogo ou da marca.

**English:** an unofficial fan-made Windows port of Naruto Shippuden: Ultimate Ninja 5. No game files included: open `Amaterasu.exe`, pick the unmodified `.iso` of your own European disc (SLES-55605), and it builds the game on your PC. The story can go on with your own copy of Ultimate Ninja Heroes 3 (PSP, ULES-01407), opened from the F1 menu. Menus are in English and Portuguese. Bug reports in English are welcome.

> **Versão beta.** Pode ter defeitos, e nem toda cópia do disco foi testada. Se algo falhar, conte em *Issues*.

## Como jogar (Windows 10/11, 64 bits)
1. Baixe o `Amaterasu-*-Windows-x64.zip` na [página de versões](https://github.com/benhuroliveira8-gif/amaterasu-naruto-un5/releases) e extraia a pasta inteira.
2. Abra o `Amaterasu.exe` e escolha a ISO do seu disco europeu (SLES-55605, sem modificações).
3. Espere a montagem. É demorada, mas só acontece uma vez, e continua de onde parou se for fechada.
4. Clique em **Jogar agora**. Da próxima vez, o mesmo `Amaterasu.exe` já abre o jogo.

Não precisa instalar compilador nem Python: vai tudo na pasta. Mais detalhes no `LEIA-ME.txt`.
Se a imagem falhar por causa do driver, defina a variável de ambiente `AMATERASU_GPU` como `vulkan` ou `dx12`.

### Atualizar
Extraia o pacote novo por cima da pasta antiga e monte de novo: só as partes que mudaram são refeitas. O save e as configurações continuam lá.
As mudanças de cada versão estão em [NOVIDADES.md](NOVIDADES.md).

### Achou um defeito?
Aperte **F9** na hora, use **F1 > Desempenho > Relatar um problema** e abra uma *issue* com o .zip da pasta `relatos` e a imagem da pasta `capturas`.
**Não envie** `estado.bin`, a pasta `estados`, `motor/un5.exe`, ISO ou texturas: contêm partes do jogo e serão apagados.

## Expansão: Ultimate Ninja Heroes 3
A história do UN5 continua no Heroes 3, que abre dentro da mesma janela. Ele é opcional e também **não vem no pacote**: você precisa da ISO do seu próprio jogo de PSP europeu (ULES-01407).
1. Com o UN5 aberto, aperte **F1** e entre em **Expansão Heroes 3**.
2. Escolha a sua ISO e abra. O UN5 fica parado e volta de onde estava.

A tradução para o português pode ser desligada na mesma página. O Heroes 3 roda com o PPSSPP, embutido no projeto.

## Como funciona a montagem
O Amaterasu confere o disco, traduz o código do jogo (EE e VU1) para C++, compila com o clang que vem no Zig
e junta com o motor já pronto. O arquivo `montador/vu1_receita.txt` só tem posições e tamanhos dentro do
executável do disco, sem código do jogo.

## Para desenvolvedores
O pacote é gerado no Linux com `scripts/pacote_windows.sh` (as dependências estão no começo do arquivo).

## Recursos
- **Jogo em português do Brasil** (falas, menus e palavras das imagens): deixe o jogo em **espanhol** e ligue em F1 > Gráficos
- Resolução interna de 1x a 5x e suavização de bordas
- Qualidade em um clique (Leve, Equilibrado, Máximo), com ajuste automático na primeira vez e página de desempenho
- Visual melhorado, opcional: sombra suave, brilho nos golpes, luz nos personagens, chão nítido e cores, com antes e depois
- Remaster visual, com cada item opcional: clima e tempo dinâmico (sol, nuvens, chuva e trovão), grama 3D, água com reflexo, luz realista, materiais nos personagens e física da roupa e do cabelo
- 120 e 144 quadros por segundo, com quadros criados entre os do jogo (experimental)
- Tela 16:9 e ritmo de 60 ou 50 Hz
- Menu de configurações no jogo (F1), em português ou inglês: gráficos, tela, áudio, controles e salvar
- Interface na proporção certa em 16:9 (barras de vida, retratos, mapa e textos)
- Expansão da história com o Heroes 3, traduzido e com texturas refeitas em alta resolução
- "Carregar jogo" abre o último save, e o ponto de luz do mapa salva na hora (dá para desligar)
- Salvar em qualquer ponto (F5 e F8), avanço rápido (Tab) e cópia automática do save
- Botões na tela conforme o controle: PlayStation ou Xbox
- Sombras definidas em alta resolução e filtro de TV antiga, opcionais
- Suporte a pacotes de texturas HD no formato do PCSX2 (baixados à parte; a janela inicial e o menu F1 pedem a pasta)

## Problemas conhecidos
- A tradução é de fã e pode ter frases a melhorar; as vozes continuam as originais
- Em 16:9, algumas telas de menu ainda podem ter um elemento fora do lugar (a opção "Interface sem esticar" desliga o ajuste)
- Testado por nós só em placa NVIDIA. Em AMD e vídeo integrado, contamos com os relatos dos jogadores
- A 60 Hz a luta roda cerca de 20% mais rápida que na versão europeia original

## Créditos
- Motor: [PS2 Web Recomp](https://github.com/snuri00/ps2-web-recomp), de Samir Nuri (MIT)
- Tela 16:9: valor descoberto por ElHecht (coleção de patches do PCSX2)
- Menu: Dear ImGui (MIT). Também usa xxHash (BSD-2), SMAA (MIT, Jorge Jimenez e outros), stb_image, a rede do Real-ESRGAN (BSD-3), SDL2 e wgpu-native
- Expansão Heroes 3: [PPSSPP](https://github.com/hrydgard/ppsspp), de Henrik Rydgård e outros (GPL 2.0 ou posterior; nossas mudanças e a receita estão em `third_party/ppsspp`)
- Texturas HD do Heroes 3: [pacote de MESKH4H4](https://github.com/MESKH4H4/naruto-shippuden-ultimate-ninja-heroes-3), baixado da página dele
- Compilador portátil: Zig (MIT), com clang/LLVM, libc++ e mingw-w64
- Texturas HD: [pacote do yamijpg](https://gbatemp.net/threads/naruto-shippuden-ultimate-ninja-5-sles-55605-hd-texture-pack.683847/), baixado da página dele
