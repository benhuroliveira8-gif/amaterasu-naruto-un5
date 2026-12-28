# Novidades

## 1.3.0-beta
Desempenho:
- **Ajuste automático**: na primeira vez, o jogo escolhe a qualidade pela placa de vídeo. Se o PC não der conta, ele avisa e baixa a qualidade (F1 > Gráficos)
- **Leve, Equilibrado e Máximo**: qualidade em um clique
- **Página Desempenho** no F1: quadros por segundo, atrasos e o que está pesando, em palavras simples
- **Relatar um problema**: junta o log e as configurações em um .zip, sem o seu nome de usuário e sem nada do jogo
- Texturas HD usam menos memória de vídeo e abrem bem mais rápido a partir da segunda vez (pasta cache_hd, até 2 GB)
- O log grava a velocidade desde os primeiros 15 segundos

Visual (tudo opcional, em F1 > Gráficos):
- Sombra suave nos cantos
- Brilho em chakra, fogo e Rasengan
- Luz no contorno dos personagens (experimental)
- Chão e paredes mais nítidos à distância
- Vídeos mais nítidos
- Cores e contraste ajustáveis
- **Antes e depois**: compara cada opção na mesma cena, lado a lado

Montador e menu:
- **Montador novo**, com cara de jogo: fundo animado, progresso no eclipse, dicas durante a espera, português ou inglês. Funciona também com o controle
- **Controle completo no F1**: analógico e direcional andam pelas opções, e todos os botões têm função. L3 + R3 juntos abrem o menu em qualquer controle
- Seis temas de cor no F1
- Aviso quando sai uma versão nova. Dá para desligar
- No fim da história, um convite para continuar no Heroes 3
- As próximas atualizações só refazem as partes do jogo que mudaram. A primeira montagem desta versão ainda é completa

Corrigido:
- Heroes 3: os textos em português agora seguem o idioma do menu. Em Windows em inglês o jogo abre em inglês, e dá para mudar em F1 > Expansão Heroes 3
- Texturas HD do UN5: arquivos com algo a mais no fim do nome (como ".png.png") agora são reconhecidos
- Quando um pacote HD não bate com o jogo, o log mostra o motivo

## 1.2.0-beta
Expansão da história:
- **Ultimate Ninja Heroes 3 dentro do projeto**: a história continua com o seu próprio jogo de PSP (ULES-01407), aberto pelo F1 e sem sair da janela
- Heroes 3 em português do Brasil: história, menus, golpes, missões, legendas e palavras das imagens. É opcional (F1 > Expansão Heroes 3)
- Logo, letras e texturas refeitas em alta resolução no seu PC. O pacote HD de MESKH4H4, baixado à parte, também funciona

Ultimate Ninja 5:
- **"Carregar jogo" abre direto o save mais novo**, sem perguntas
- **O ponto de luz do mapa salva na hora**, sem telas, e o memory card é preparado sozinho no primeiro save. Se os três espaços tiverem outras partidas, o jogo pergunta. Dá para voltar ao jeito do PS2 em F1 > Salvar

Menu e desempenho:
- Menu F1 redesenhado, com página inicial e navegação pelo controle (L1/R1)
- Corrigidas as paradinhas de até 50 ms que apareciam no Windows
- Quadros no ritmo da tela nos dois jogos; o log mostra quedas (linhas [ritmo])
- Escolher arquivos e pastas não trava mais a imagem

Corrigido:
- Depois de restaurar uma cópia do save ou carregar um ponto antigo, o jogo volta a ler o memory card certo

## 1.0.6-beta
Novo:
- **Jogo em português do Brasil**: falas, menus e palavras das imagens. Deixe o jogo em espanhol; no Windows em português já vem ligado (F1 > Gráficos)
- Salvar em qualquer ponto: 5 espaços, F5 salva e F8 volta, com desfazer
- Avanço rápido de 2x a 5x: segurar Tab, ou um botão do controle à sua escolha
- Interface na proporção certa em 16:9: barras de vida, retratos, mapa, falas e menus não ficam mais esticados
- Botões na tela conforme o controle: PlayStation ou Xbox, inclusive se você trocar os botões no menu
- Cópia automática do save a cada gravação, com restauração pelo menu
- Menu, avisos e montagem também em inglês (segue o idioma do Windows)
- Suavização de bordas com três opções (desligada, rápida e SMAA) e redução de alta qualidade em 3x, 4x e 5x
- Sombras dos personagens definidas em alta resolução (dá para voltar às borradas, como no PS2)
- Filtro de TV antiga, opcional: linhas suaves ou TV de tubo

Corrigido:
- Listras e blocos verdes e alaranjados que apareciam na imagem
- Efeitos dos golpes que ficavam estreitos ou com bordas pretas em 16:9
- O programa podia não fechar sozinho com as texturas HD ligadas

## 1.0.1-beta
- Um programa só: o `Amaterasu.exe` monta o jogo e depois abre ele (antes eram `Montador.exe` e `un5.exe`)
- Pronto para o RecompLauncher (`recomplauncher.json`)
- Funciona em pastas com nomes em qualquer idioma
- Registros do jogo e da montagem na pasta `logs`

## 1.0.0-beta
Primeira versão pública, em teste.
- Montador para Windows com janela: gera o jogo a partir da sua ISO, sem instalar nada
- Resolução interna de 1x a 5x, tela 16:9 e ritmo de 60 ou 50 Hz
- Texturas HD no formato do PCSX2, escolhidas no Montador ou no menu F1
- Menu de configurações: gráficos, tela, áudio e controles
- Sombras dos personagens e contornos corretos em alta resolução
