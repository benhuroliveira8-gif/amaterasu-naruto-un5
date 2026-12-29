# Novidades

## 1.4.0-beta

- **Clima em todos os cenários:** no modo história, nas cenas de conversa e nas lutas. Luz de fim de tarde, sol com raios, névoa ao longe, folhas na vila e na mata, areia no deserto, poeira no ar das salas e grutas e vaga-lumes à noite. Os golpes definitivos ficam com a luz original. Opção no F1, em Gráficos, com luz e vento separados, e dá para deixar as lutas com a luz original.
- **Deserto:** areia com ondas de vento e grão, pegadas em relevo no lugar das bolinhas pretas do jogo e tempestade de poeira. Vale também nas lutas.
- **Grama 3D:** o chão verde ganha folhas de verdade, que balançam com o vento e cobrem os pés. Opção no F1.
- **Água espelhada:** o lago, o rio e a arena debaixo da ponte ganham ondas, brilho do sol e reflexo do cenário e dos personagens. Quem anda sobre a água tem um brilho azul de chakra nos pés e deixa anéis a cada passo. Opção no F1.
- **Luz dourada:** fim de tarde com feixes de sol largos, céu alaranjado e pontos de luz no ar. Dá para voltar à luz natural no F1.
- **Luz realista nos personagens:** rosto, cabelo e roupa com volume, sombra quente e cor viva, no lugar da sombra chapada. Contorno preto mais fino. Dá para voltar à sombra de desenho no F1.
- **Materiais nos personagens:** a luz é calculada ponto por ponto. O pano tem trama e dobras que aparecem quando o braço ou a perna dobra; o cabelo tem fios e um brilho que corre com a luz; a pele passa macia da luz para a sombra; os olhos ficam úmidos; a sandália e a bolsa têm grão de couro; e a placa da bandana reflete o céu. A beira dos ombros, das mãos e do cabelo ficou mais redonda. Opção no F1, em Gráficos.
- **Tempo dinâmico:** faz sol, as nuvens fecham, começa a chover com raios e trovões, a chuva passa e o céu abre de novo. O chão molha aos poucos, forma poças que refletem e se mexem com os passos, e depois seca. Cabelo e roupa ficam molhados. Dentro das casas a chuva soa abafada. O trovão é calculado como o de verdade: estalo de perto, ronco comprido de longe. Com o céu fechado não há sol nem sombra forte. No deserto nunca chove. No F1: desligada, dinâmica ou sempre.
- **120 e 144 quadros por segundo:** o jogo original faz 30 imagens por segundo; agora dá para preencher o movimento com quadros criados na hora. Opção no F1, em Tela.
- **Árvores vivas:** os galhos balançam com a rajada, e as copas têm folhas com volume, que tremem e deixam passar a luz do sol.
- **Personagens mais redondos:** rosto, braços, cabelo e roupa sem as quinas do PS2, com contorno e sombra mais lisos. Usa os modelos do próprio jogo. Opção no F1, em Gráficos.
- **Física da roupa:** a faixa da testa, o cabelo preso, o cachecol e as abas da roupa balançam com o vento do cenário e com o movimento do personagem. A calça, as mangas e a barra da jaqueta também têm peso: atrasam na corrida e tremem no vento. Vale para todos os personagens. Opção no F1, em Gráficos.

Desempenho, contra as quedas de quadros nas lutas e em PCs mais fracos:

- Golpes e jutsus: o detalhe extra dos personagens agora tem um teto por quadro. Numa cena de golpe, de 131 mil triângulos para 44 mil, com a mesma aparência.
- Menos engasgo ao sair do menu para um mapa ou uma luta: a placa de vídeo baixa a velocidade durante o carregamento, e as primeiras cenas saíam atrasadas. Agora ela recebe um trabalho leve antes e chega acordada.
- "Segurar os 60 quadros" age no mesmo quadro em que a cena fica pesada, e não só no seguinte.
- A foto da tela (F9) é gravada em segundo plano, sem parar o jogo tanto tempo.
- O brilho dos golpes não faz mais a roupa e o rosto dos personagens brilharem no escuro.
- Foto do personagem no jutsu: não corta mais os golpes que passam por ela, e o rosto não estoura de luz.
- A placa de vídeo não pinta mais o que fica escondido atrás de paredes, chão e roupa: metade das leituras de textura, com a imagem idêntica.
- Fogo, fumaça e explosões (como as do Deidara) usam o cache de texturas da placa em vez do caminho lento.
- Com os materiais ligados, cada personagem é desenhado uma vez só, e não duas: a luz nova não custa quadros.
- Fumaça, areia e poeira dos golpes não param mais a placa de vídeo a cada pedaço: numa luta pesada, de 21 mil tarefas para 600, com a imagem idêntica.
- Se o jogo pesar, o ajuste automático liga primeiro "Segurar os 60 quadros", antes de desligar qualquer efeito.
- O desenho da cena ficou mais leve para a placa de vídeo, com a mesma imagem.
- Nova opção "Segurar os 60 quadros" (já vem ligada): se um golpe com muita fumaça e luz não couber no tempo da placa, só as partes mais pesadas da cena ficam um pouco mais simples por um instante. Barras de vida e textos não mudam.
- Muito menos tarefas separadas para a placa de vídeo: numa luta pesada, de cerca de 800 por quadro para 60.
- O disco do jogo é lido em segundo plano. Antes, um HD lento podia parar o jogo por um momento.
- Texturas HD grandes entram aos poucos, e a memória delas já é reservada no começo (placas dedicadas com pacote HD).
- O jogo tem prioridade sobre a abertura das texturas, e o Windows não o coloca mais em modo de economia.
- O registro do jogo agora diz a causa de cada atraso.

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
