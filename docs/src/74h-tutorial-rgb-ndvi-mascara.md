# Tutorial (PT): cor verdadeira, NDVI e máscara de vegetação

Este tutorial faz, passo a passo, o que está numa sessão típica de uma aula de deteção remota: a partir
de quatro bandas Landsat, uma imagem em **cor verdadeira** (RGB) com o contraste ajustado à mão sobre os
histogramas das bandas, o **NDVI**, uma **máscara** dos pixels com NDVI ≥ 0.6, a imagem RGB **recortada por
essa máscara** — só a vegetação densa fica visível —, um **zoom** sobre a Lezíria do Tejo e, por fim, uma
**figura para publicação** feita com o GMT.jl.

As ferramentas: *Image → Load Bands*, *Image → Image Enhance*, *Satellite → Remote sensing → Landsat
calibration…*, *Grid Tools → Grid calculator…*, *Draw → Rectangle* com as suas *Roi Crop Tools* e
*File → Plot with GMT.jl…*.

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

### Realce manual: o contraste escolhido nos histogramas

Antes do realce automático, faça-o à mão, para ver o que ele decide por si. Com a *RGB composition* à
vista, *Image → Image Enhance → 1 - Indexed and RGB* abre o diálogo **Adjust Contrast** com o histograma de
cada canal, em códigos de 16 bits (o **Data Range** vai de 0 a 56279):

![Adjust Contrast: os histogramas dos três canais e as janelas escolhidas](assets/pt_realce_manual.png)

Os três histogramas dizem porque a imagem saiu escura: quase todos os pixels estão entre ~7000 e ~16000,
um pedaço estreito no início de uma escala que vai até 56279. Em cada canal há dois montes: o pico alto e
estreito à esquerda é o mar e as águas do estuário (escuros em todas as bandas); o monte largo à direita é
a terra. A **janela** é o intervalo que passa a ocupar toda a escala de 0 a 255: o que está abaixo do
**Minimum** fica preto, o que está acima do **Maximum** fica branco, e o resto é esticado entre os dois.

Escolha a janela de cada canal onde o histograma começa e onde a sua cauda direita acaba:
selecione **R** (à direita do histograma), escreva **Minimum** 7000 e **Maximum** 15400 (Enter em cada
caixa); depois **G**: 7300 e 13700; depois **B**: 7300 e 11900. A parte colorida de cada histograma mostra
a janela. (Estes valores deixam cerca de 1 % dos pixels de cada canal abaixo do mínimo e 1 % acima do
máximo. Também pode arrastar as linhas vermelhas sobre o histograma.) Marque **Show auto stretch limits**
para ver, a preto, as janelas que o realce automático escolheria.

Prima **Contrast Stretch**. O resultado é um elemento novo, *RGB composition (…) (contrast stretch)*,
e a composição original fica guardada, desligada, em Scene Objects:

![A composição RGB com o contraste escolhido à mão](assets/pt_rgb_manual.png)

O vermelho é esticado mais do que o azul (a janela do vermelho é a mais larga), e a vegetação seca de
julho aparece castanha e verde-azeitona, as matas e os campos regados verde-escuros, a cidade
branco-acinzentada.

### Realce automático

O mesmo, numa só operação: clique com o botão direito na linha *RGB composition* (a original) em Scene
Objects e escolha **Auto histogram stretch**. Cada canal passa a ser esticado entre os seus percentis, a
partir dos valores originais de 16 bits, e a imagem é substituída no mesmo sítio:

![A composição RGB em cor verdadeira](assets/pt_rgb.png)

O realce manual dá-lhe o controlo que o automático não dá: escurecer o mar, saturar as nuvens, puxar por
uma gama de cores. Os passos seguintes usam a versão *(contrast stretch)*.

## Passo 3 — De códigos a reflectância

Uma banda de Nível 2 **não** guarda a reflectância: guarda um código inteiro. A reflectância de
superfície é

    reflectância = código × 0.0000275 − 0.2

mas **só para os códigos válidos**. O código 0 marca os pixels sem dados (fora da cena): a fórmula dá-lhes
−0.2, e é por isso que o mínimo de uma banda convertida à mão é −0.2. Os pixels saturados ou com
retrieval mau passam de 1 (o máximo pode chegar a 1.3). A ferramenta *Landsat calibration* (abaixo)
trata disto: os pixels sem dados e os valores fora de [−0.02, 1] ficam NaN, e os pequenos negativos
(água escura) passam a 0. Não aplique a fórmula à mão sem este tratamento.

Calcular o NDVI diretamente sobre os códigos dá um resultado errado, porque o −0.2 não se cancela na
razão. Nesta cena a diferença é enorme: sobre os códigos a mediana do NDVI é 0.16, só **1.6 %** dos
pixels chegam a 0.4 e praticamente nenhum a 0.6; sobre a reflectância a mediana é 0.40, **51 %** dos
pixels chegam a 0.4 e **21 %** a 0.6. Uma máscara NDVI ≥ 0.6 feita sobre os códigos fica vazia.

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

## Passo 5 — A máscara NDVI ≥ 0.6

Na mesma calculadora: **Clear**, duplo clique em *( A - B) / ( A + B)*, botão **>=**, e os botões
**0**, **.**, **6**. **Compute**.

![A expressão da máscara](assets/pt_calc_mascara.png)

O resultado, *A >= 0.6*, é uma **máscara**: verdadeiro (branco) onde o NDVI é ≥ 0.6, falso (preto) no
resto — 21 % dos pixels da cena. (Com **>** em vez de **>=** obtém-se a mesma máscara, exceto nos pixels
exatamente iguais a 0.6.) A sua barra de cores tem dois blocos: 0 e 1.

![Pixels com NDVI ≥ 0.6](assets/pt_mascara.png)

Com 0.6 só fica a vegetação **densa**: as matas, os campos regados do vale do Tejo e os seus afluentes. A
vegetação seca de julho, que passava em 0.4, fica de fora.

O mar aparece cinzento: o ruído do NDVI sobre a água faz com que pixels vizinhos passem e falhem o
limiar, e o ecrã, que mostra a cena reduzida, mistura-os. Veja em *Experimente* como os tirar.

## Passo 6 — Aplicar a máscara à imagem RGB

Ainda na calculadora, **Clear** e escreva (ou monte com o botão **ifelse** e duplos cliques):

    ifelse(A >= 0.6, RGB composition (…) (contrast stretch), 255@100)

![A expressão do ifelse](assets/pt_calc_ifelse.png)

`ifelse(máscara, X, Y)` dá X onde a máscara é verdadeira e Y onde é falsa. Aqui X é a imagem RGB do
realce manual e Y é
`255@100`: branco (255) com 100 % de transparência, ou seja, **nada**. **Compute** dá
*ifelse(A, B, 255@100)* — a cor verdadeira só onde há vegetação densa:

![A imagem RGB recortada pela máscara](assets/pt_ifelse.png)

Outras escolhas para Y: `255@50` (branco meio transparente, a paisagem fica esbatida em vez de
desaparecer), `0` (preto opaco) ou uma cor `(r, g, b)`.

## Passo 7 — Um zoom sobre a Lezíria do Tejo

Ligue de novo, em Scene Objects, a *RGB composition (…) (contrast stretch)*. *Draw → Rectangle*: clique
num canto e depois no canto oposto de um retângulo sobre o Tejo a montante do estuário — aqui de
(490000, 4290000) a (515000, 4315000), 25 × 25 km. Para acertar os números, clique com o botão direito no
retângulo e use **Rectangle limits (edit)…**.

![O retângulo sobre a Lezíria](assets/pt_retangulo.png)

Botão direito no retângulo → **Roi Crop Tools → Crop Image (with coords)**. O pedaço da imagem que está à
vista dentro do retângulo passa a ser um elemento novo, *… (contrast stretch) (cropped)*, na mesma janela,
com as **coordenadas** (UTM, em metros) e os eixos próprios do recorte. (*Crop Image*, sem "with coords",
dá o mesmo recorte sem georreferenciação: uma imagem simples.) Os pixels são exatamente os da cena: o zoom
não inventa detalhe, mostra os 30 m que a imagem tem:

![O recorte: a Lezíria do Tejo a 30 m](assets/pt_recorte.png)

Agora vêem-se as parcelas regadas da Lezíria, os pivôs circulares, os canais do rio e, em baixo, os
bancos de lodo do estuário a descoberto.

## Passo 8 — Uma figura para publicação, com o GMT.jl

*File → Plot with GMT.jl…* escreve um script do GMT.jl que reproduz a janela tal como está — o recorte e
o retângulo, na mesma região — e mostra-o num editor:

```julia
using GMT
using InteractiveGMT   # a displayed image is taken from the live window

const REG     = (489975, 515025, 4289985, 4315005)
const PROJ    = :X    # Linear (no projection)
const FIGSIZE = 15

# ── RGB composition (…) (contrast stretch) (cropped)  (dropimage, live)
I1 = InteractiveGMT._find_object(…, :image, "RGB composition (…) (contrast stretch) (cropped)")
grdimage(I1, region=REG, proj=PROJ, figsize=FIGSIZE, frame=(annot=:auto, ticks=:auto, axes=:WSen))

# ── rectangle 1  (drawn)
D1 = InteractiveGMT._poly_layer(…, "rectangle 1", false)
pen1 = "1.0p,255/140/0"    # pen: width,colour[,style] — edit here
GMT.plot!(D1, pen=pen1)

showfig()
```

(Os `…` são, no script verdadeiro, o endereço da janela e o nome completo da imagem: o script vai buscar
à janela o que só existe em memória.) **Run** executa-o e o GMT desenha a figura — vetorial, com a
moldura, as anotações e a espessura de linha do GMT, pronta para um artigo:

![A mesma vista, desenhada pelo GMT](assets/pt_figura_gmtjl.png)

O script é seu: edite-o na caixa antes de **Run** — o tamanho (`FIGSIZE`, em cm), a moldura (por
exemplo `frame=(annot=:auto, ticks=:auto, axes=:WSen, title="Lezíria do Tejo, 2 jul 2026")`), a cor do
retângulo (`pen1`) — e grave a figura com `showfig(savefig="lezíria.pdf")` (ou `.png`, `.eps`). **Save…**
guarda o script num ficheiro `.jl`.

## Passo 9 — Guardar a sessão

*File → Save Session…* grava um ficheiro `.igmtz`. As bandas ficam registadas pelo caminho do ficheiro;
tudo o que foi calculado (a composição RGB e o seu realce, as reflectâncias, o NDVI, a máscara, o `ifelse`,
o recorte) vai dentro do `.igmtz`. *File → Save Session (portable)…* também mete lá dentro as bandas, para levar a
sessão para outro computador. *File → Load Session…* repõe a janela tal como estava.

## Experimente

- **Tirar o mar da máscara**: o infravermelho próximo da água é quase nulo. Junte essa condição:
  `(( A - B) / ( A + B) >= 0.6) & (Surface reflectance — …_SR_B5 > 0.1)` — os parênteses à volta de
  cada comparação são obrigatórios.
- **Outro limiar**: 0.4 apanha também a vegetação seca e menos densa (51 % da cena); 0.2 até a esparsa.
- **Outra janela de contraste**: no *Adjust Contrast*, uma janela mais estreita no vermelho (por exemplo
  7000–12000) satura a terra seca e dá mais contraste às matas.
- **O NDVI de uma vez**: *Satellite → Remote sensing → Spectral indices…* sobre um `.vrt` das bandas
  calcula o NDVI já sobre a reflectância de superfície — ver o [tutorial em
  inglês](74g-remote-sensing-tutorial.md).
