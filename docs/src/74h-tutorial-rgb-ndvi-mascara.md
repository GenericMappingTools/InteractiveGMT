# Tutorial (PT): cor verdadeira, NDVI e máscara de vegetação

Este tutorial faz, passo a passo, o que está numa sessão típica de uma aula de deteção remota: a partir
de quatro bandas Landsat, uma imagem em **cor verdadeira** (RGB), o **NDVI**, uma **máscara** dos pixels
com NDVI ≥ 0.4 e, por fim, a imagem RGB **recortada por essa máscara** — só a vegetação fica visível.

Tudo se faz com três ferramentas: *Image → Load Bands*, *Satellite → Remote sensing → Landsat
calibration…* e *Grid Tools → Grid calculator…*.

## Os dados

A cena é `LC09_L2SP_204033_20260702_20260703_02_T1`: Landsat 9, path 204, row 033 (Lisboa, 2 de julho
de 2026), Coleção 2 **Nível 2** — reflectância de superfície. No USGS EarthExplorer
(<https://earthexplorer.usgs.gov>, conta gratuita) procure esse identificador em *Landsat → Landsat
Collection 2 Level-2 → Landsat 8-9 OLI/TIRS C2 L2* e descarregue, para a mesma pasta, as bandas
**SR_B2, SR_B3, SR_B4, SR_B5** (azul, verde, vermelho, infravermelho próximo) e o **MTL.txt**.

## Passo 1 — Abrir as quatro bandas

*File → Open* `…_SR_B2.TIF`. Depois arraste as outras três (`…_SR_B3.TIF`, `…_SR_B4.TIF`,
`…_SR_B5.TIF`) do Explorador para a **mesma janela**. Cada banda fica com a sua linha em Scene Objects:

![As quatro bandas na janela](assets/pt_bandas_objetos.png)

As bandas são de 16 bits: o ecrã mostra uma cópia esticada a 8 bits, mas o leitor de coordenadas (a
barra de baixo, ao passar o rato) mostra o valor original de cada pixel.

## Passo 2 — A imagem em cor verdadeira

*Image → Load Bands*. A janela já tem quatro imagens de uma só banda do mesmo tamanho, por isso o
iGMT pergunta de onde vêm as bandas: escolha **Use the 4 loaded images**.

No diálogo que se abre, marque **RGB Color** e clique, por esta ordem, nas bandas **B4**, **B3** e
**B2**: cada clique preenche o canal ativo (R, depois G, depois B) e passa ao seguinte. Prima **Load**.

![Load Bands: R = B4, G = B3, B = B2](assets/pt_load_bands.png)

Aparece *RGB composition*. Sai escura: os três canais foram esticados linearmente entre o mínimo e o
máximo de todos os valores de 16 bits, e quase todos os pixels ficam no fundo dessa escala.

![A composição RGB, antes do realce](assets/pt_rgb_cru.png)

O realce automático: clique com o botão direito na linha *RGB composition* em Scene Objects e escolha
**Auto histogram stretch**. Cada canal passa a ser esticado entre os seus percentis, a partir dos
valores originais de 16 bits, e a imagem é substituída no mesmo sítio:

![A composição RGB em cor verdadeira](assets/pt_rgb.png)

## Passo 3 — De códigos a reflectância

Uma banda de Nível 2 **não** guarda a reflectância: guarda um código inteiro. A reflectância de
superfície é

    reflectância = código × 0.0000275 − 0.2

Calcular o NDVI diretamente sobre os códigos dá um resultado errado, porque o −0.2 não se cancela na
razão. Nesta cena a diferença é enorme: sobre os códigos a mediana do NDVI é 0.16 e só **1.6 %** dos
pixels chegam a 0.4; sobre a reflectância a mediana é 0.36 e são **43 %**. Uma máscara NDVI ≥ 0.4
feita sobre os códigos fica praticamente vazia.

*Satellite → Remote sensing → Landsat calibration…*. Em **File** escolha `…_SR_B4.TIF` (botão
**…**). O MTL ao lado diz que a banda é de Nível 2, por isso a lista **Compute** só oferece o que uma
banda de Nível 2 contém; escolha **Surface reflectance** e prima **Compute**.

![Landsat calibration: reflectância de superfície da banda 4](assets/pt_calibracao.png)

Repita para `…_SR_B5.TIF`. A janela ganha duas grelhas, *Surface reflectance — …_SR_B4* e
*Surface reflectance — …_SR_B5*, com exatamente a geometria das bandas (os mesmos pixels).

## Passo 4 — O NDVI

*Grid Tools → Grid calculator…*. A lista à esquerda tem tudo o que a janela contém e pode entrar numa
expressão. Construa a expressão com os botões e com **duplo clique** nas linhas da lista:

**(** · duplo clique em *Surface reflectance — …_SR_B5* · **-** · duplo clique em *Surface
reflectance — …_SR_B4* · **)** · **/** · **(** · *…_SR_B5* · **+** · *…_SR_B4* · **)**

![A expressão do NDVI](assets/pt_calc_ndvi.png)

Prima **Compute**. O resultado chama-se *( A - B) / ( A + B)*: os operandos são nomeados por letras pela
ordem em que aparecem (A = banda 5, B = banda 4).

Como é calculado a partir de bandas de satélite, o NDVI chega **sem iluminação** — é uma grandeza
medida, não um relevo, e sombreá-lo só acrescentaria ruído. Vale o mesmo para tudo o que a calculadora
fizer a partir dele ou das grelhas de reflectância.

![NDVI da cena](assets/pt_ndvi.png)

- a terra vai do laranja ao vermelho escuro: vegetação, seca no início de julho, mais densa nas matas e
  nos campos regados do vale do Tejo;
- os estuários do Tejo e do Sado e as albufeiras ficam do verde ao azul escuro (NDVI ≤ 0);
- sobre o mar aberto as duas reflectâncias são quase zero e a razão entre elas é ruído — o salpicado
  ao longo da costa oeste;
- os cantos brancos estão fora da faixa da cena: não têm dados.

## Passo 5 — A máscara NDVI ≥ 0.4

Na mesma calculadora: **Clear**, duplo clique em *( A - B) / ( A + B)*, botão **>=**, e os botões
**0**, **.**, **4**. **Compute**.

![A expressão da máscara](assets/pt_calc_mascara.png)

O resultado, *A >= 0.4*, é uma **máscara**: verdadeiro (branco) onde o NDVI é ≥ 0.4, falso (preto) no
resto. (Com **>** em vez de **>=** obtém-se a mesma máscara, exceto nos pixels exatamente iguais a 0.4.)

![Pixels com NDVI ≥ 0.4](assets/pt_mascara.png)

O mar aparece cinzento: o ruído do NDVI sobre a água faz com que pixels vizinhos passem e falhem o
limiar, e o ecrã, que mostra a cena reduzida, mistura-os. Veja em *Experimente* como os tirar.

## Passo 6 — Aplicar a máscara à imagem RGB

Ainda na calculadora, **Clear** e escreva (ou monte com o botão **ifelse** e duplos cliques):

    ifelse(A >= 0.4, RGB composition, 255@100)

![A expressão do ifelse](assets/pt_calc_ifelse.png)

`ifelse(máscara, X, Y)` dá X onde a máscara é verdadeira e Y onde é falsa. Aqui X é a imagem RGB e Y é
`255@100`: branco (255) com 100 % de transparência, ou seja, **nada**. **Compute** dá
*ifelse(A, B, 255@100)* — a cor verdadeira só onde há vegetação:

![A imagem RGB recortada pela máscara](assets/pt_ifelse.png)

Outras escolhas para Y: `255@50` (branco meio transparente, a paisagem fica esbatida em vez de
desaparecer), `0` (preto opaco) ou uma cor `(r, g, b)`.

## Passo 7 — Guardar a sessão

*File → Save Session…* grava um ficheiro `.igmtz`. As bandas ficam registadas pelo caminho do ficheiro;
tudo o que foi calculado (a composição RGB, as reflectâncias, o NDVI, a máscara, o `ifelse`) vai
dentro do `.igmtz`. *File → Save Session (portable)…* também mete lá dentro as bandas, para levar a
sessão para outro computador. *File → Load Session…* repõe a janela tal como estava.

## Experimente

- **Tirar o mar da máscara**: o infravermelho próximo da água é quase nulo. Junte essa condição:
  `(( A - B) / ( A + B) >= 0.4) & (Surface reflectance — …_SR_B5 > 0.1)` — os parênteses à volta de
  cada comparação são obrigatórios.
- **Outro limiar**: 0.2 apanha também a vegetação esparsa; 0.6 só a mais densa.
- **O NDVI de uma vez**: *Satellite → Remote sensing → Spectral indices…* sobre um `.vrt` das bandas
  calcula o NDVI já sobre a reflectância de superfície — ver o [tutorial em
  inglês](74g-remote-sensing-tutorial.md).
