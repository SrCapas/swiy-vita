# Transformação de ponto por matriz

## 1. Finalidade matemática geral

Obter a imagem de um ponto (ou de uma direção) do espaço tridimensional por uma transformação linear, afim ou projetiva representada por uma matriz real 4×4 em coordenadas homogêneas.

## 2. Definições abstratas das entradas e saídas

- Entrada M: matriz real 4×4, com elemento mᵢⱼ na linha i e coluna j (i, j = 1…4).
- Entrada p̂ = (x; y; z; w) ∈ ℝ⁴: w = 1 representa o ponto (x; y; z); w = 0 representa uma direção.
- Saída q̂ = (x′; y′; z′; w′) ∈ ℝ⁴: imagem homogênea.
- Saída derivada, quando for pedida e w′ ≠ 0: o ponto euclidiano q ∈ ℝ³.
- Convenção deste documento: vetores são colunas, multiplicados à direita da matriz. Na convenção de vetores linha, a mesma transformação é representada por Mᵀ.

## 3. Requisitos de organização da memória

A matemática não impõe nenhum. A correspondência entre posições de armazenamento e os índices (i, j) é uma convenção de interface, que deve ser fixada separadamente. O resultado é função apenas dos valores de entrada; se a saída ocupar o mesmo lugar de uma entrada, ele deve continuar igual ao da fórmula.

## 4. Fórmulas matemáticas

- Forma geral: q̂ = M·p̂, isto é, q̂ᵢ = Σⱼ₌₁…₄ mᵢⱼ·p̂ⱼ.
- Caso afim: se a última linha de M é (0; 0; 0; 1), então M contém um bloco linear L (3×3) e uma translação t (3×1). Para pontos, q = L·p + t. Para direções, q = L·p.
- Divisão projetiva: q = (x′/w′; y′/w′; z′/w′), para w′ ≠ 0.
- Linearidade: M·(αâ + βb̂) = α(M·â) + β(M·b̂).
- Composição: A·(B·p̂) = (A·B)·p̂.

## 5. Casos matemáticos especiais

- M = I: q̂ = p̂.
- M = 0: q̂ = 0, que não representa ponto algum.
- w = 0 com M afim: a translação não tem efeito.
- w′ = 0: a imagem é um ponto no infinito e não existe ponto euclidiano correspondente.
- w′ < 0: a divisão continua definida, mas inverte o sinal das três coordenadas.
- det M = 0: a transformação não é invertível, e pontos distintos podem ter a mesma imagem.
- Entradas infinitas ou NaN estão fora do domínio.

## 6. Requisitos de precisão numérica

Com u = 2⁻²⁴ (precisão simples IEEE 754, arredondamento ao mais próximo) e γₙ = n·u / (1 − n·u), na ausência de overflow e underflow, cada componente calculada deve satisfazer:

|erro(q̂ᵢ)| ≤ γ₄ · Σⱼ |mᵢⱼ|·|p̂ⱼ|

O limite vale para qualquer ordem de soma. Quando há cancelamento, o erro relativo pode ser grande mesmo com esse limite respeitado, então a comparação deve usar o limite absoluto acima. A divisão projetiva acrescenta um arredondamento e amplifica o erro de w′ por 1/|w′|. Igualdade bit a bit com outra implementação não é um requisito matemático.

## 7. Casos de teste

As matrizes são escritas por linhas. Os valores esperados são exatos; valores que não são representáveis em binário (como 0,6) devem ser comparados com a tolerância da seção 6.

| Nº | Caso | M (linhas separadas por /) | p̂ | q̂ esperado | Ponto euclidiano |
| --- | --- | --- | --- | --- | --- |
| 1 | Identidade | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | (3; −4; 5; 1) | (3; −4; 5; 1) | (3; −4; 5) |
| 2 | Translação de um ponto | [1  0  0  10 / 0  1  0  −2 / 0  0  1  0,5 / 0  0  0  1] | (1; 2; 3; 1) | (11; 0; 3,5; 1) | (11; 0; 3,5) |
| 3 | Translação não afeta uma direção | [1  0  0  10 / 0  1  0  −2 / 0  0  1  0,5 / 0  0  0  1] | (1; 2; 3; 0) | (1; 2; 3; 0) | não existe (w′ = 0) |
| 4 | Escala não uniforme com reflexão | [2  0  0  0 / 0  3  0  0 / 0  0  −1  0 / 0  0  0  1] | (1; −2; 4; 1) | (2; −6; −4; 1) | (2; −6; −4) |
| 5 | Rotação de 90° em torno de z | [0  −1  0  0 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | (1; 0; 0; 1) | (0; 1; 0; 1) | (0; 1; 0) |
| 6 | Rotação de 90° em torno de x | [1  0  0  0 / 0  0  −1  0 / 0  1  0  0 / 0  0  0  1] | (0; 2; 3; 1) | (0; −3; 2; 1) | (0; −3; 2) |
| 7 | Rotação de cosseno 3/5 e seno 4/5 | [3/5  −4/5  0  0 / 4/5  3/5  0  0 / 0  0  1  0 / 0  0  0  1] | (5; 10; 7; 1) | (−5; 10; 7; 1) | (−5; 10; 7) |
| 8 | Cisalhamento | [1  2  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | (1; 3; −2; 1) | (7; 3; −2; 1) | (7; 3; −2) |
| 9 | Projeção em perspectiva | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  1  0] | (6; −9; 3; 1) | (6; −9; 3; 3) | (2; −3; 1) |
| 10 | Projeção de ponto no plano singular | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  1  0] | (6; −9; 0; 1) | (6; −9; 0; 0) | não existe (w′ = 0) |
| 11 | Matriz nula | [0  0  0  0 / 0  0  0  0 / 0  0  0  0 / 0  0  0  0] | (7; 8; 9; 1) | (0; 0; 0; 0) | não existe (w′ = 0) |
| 12 | Matriz geral de posto 2 | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | (1; −1; 2; 1) | (9; 21; 33; 45) | (1/5; 7/15; 11/15) |
| 13 | Rotação seguida de translação | [0  −1  0  1 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | (2; 3; 4; 1) | (−2; 2; 4; 1) | (−2; 2; 4) |
| 14 | Translação seguida de rotação | [0  −1  0  0 / 1  0  0  1 / 0  0  1  0 / 0  0  0  1] | (2; 3; 4; 1) | (−3; 3; 4; 1) | (−3; 3; 4) |
