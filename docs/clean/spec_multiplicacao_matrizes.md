# Multiplicação de matrizes

## 1. Finalidade matemática geral

Obter a matriz que representa a composição de duas transformações lineares de ℝ⁴ (ou, em coordenadas homogêneas, de duas transformações afins ou projetivas do espaço).

## 2. Definições abstratas das entradas e saídas

- Entradas A e B: matrizes reais 4×4, com elementos aᵢⱼ e bᵢⱼ na linha i e coluna j.
- Saída C: matriz real 4×4, com elementos cᵢⱼ.
- Convenção deste documento: vetores são colunas, portanto C = A·B representa aplicar B primeiro e A depois. Na convenção de vetores linha, a mesma composição é Cᵀ = Bᵀ·Aᵀ.

## 3. Requisitos de organização da memória

A matemática não impõe nenhum. A correspondência entre posições de armazenamento e os índices (i, j) é uma convenção de interface. O resultado é função apenas dos valores de entrada; se C ocupar o lugar de A ou de B, ele deve continuar igual ao da fórmula.

## 4. Fórmulas matemáticas

- Definição: cᵢⱼ = Σₖ₌₁…₄ aᵢₖ·bₖⱼ, para i, j = 1…4.
- Associatividade: (A·B)·D = A·(B·D).
- Distributividade: A·(B + D) = A·B + A·D.
- Transposta: (A·B)ᵀ = Bᵀ·Aᵀ.
- Determinante: det(A·B) = det A · det B.
- Inversa, quando A e B são invertíveis: (A·B)⁻¹ = B⁻¹·A⁻¹.
- Caso afim, com blocos lineares L e translações t: L_C = L_A·L_B e t_C = L_A·t_B + t_A.

## 5. Casos matemáticos especiais

- Identidade: I·A = A·I = A.
- Matriz nula: 0·A = A·0 = 0.
- Em geral A·B ≠ B·A.
- O produto pode ser nulo ou ter posto menor sem que os fatores sejam nulos.
- Se A é ortogonal, A·Aᵀ = I.
- O produto de duas matrizes com última linha (0; 0; 0; 1) também tem essa última linha.
- Entradas infinitas ou NaN estão fora do domínio.

## 6. Requisitos de precisão numérica

Com u = 2⁻²⁴ (precisão simples IEEE 754, arredondamento ao mais próximo) e γₙ = n·u / (1 − n·u), na ausência de overflow e underflow, cada elemento calculado deve satisfazer:

|erro(cᵢⱼ)| ≤ γ₄ · Σₖ |aᵢₖ|·|bₖⱼ|

O limite vale para qualquer ordem de soma. Em ponto flutuante a associatividade vale apenas de forma aproximada. Produtos sucessivos de rotações acumulam desvio da ortogonalidade. Igualdade bit a bit com outra implementação não é um requisito matemático.

## 7. Casos de teste

As matrizes são escritas por linhas, separadas por /. Os valores esperados são exatos; valores que não são representáveis em binário devem ser comparados com a tolerância da seção 6.

| Nº | Caso | A | B | C = A·B esperado |
| --- | --- | --- | --- | --- |
| 1 | Identidade à esquerda | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] |
| 2 | Identidade à direita | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] |
| 3 | Matriz nula | [0  0  0  0 / 0  0  0  0 / 0  0  0  0 / 0  0  0  0] | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | [0  0  0  0 / 0  0  0  0 / 0  0  0  0 / 0  0  0  0] |
| 4 | Translações se somam | [1  0  0  1 / 0  1  0  2 / 0  0  1  3 / 0  0  0  1] | [1  0  0  4 / 0  1  0  −5 / 0  0  1  0,5 / 0  0  0  1] | [1  0  0  5 / 0  1  0  −3 / 0  0  1  3,5 / 0  0  0  1] |
| 5 | Escalas se multiplicam | [2  0  0  0 / 0  3  0  0 / 0  0  4  0 / 0  0  0  1] | [0,5  0  0  0 / 0  −1  0  0 / 0  0  0,25  0 / 0  0  0  1] | [1  0  0  0 / 0  −3  0  0 / 0  0  1  0 / 0  0  0  1] |
| 6 | Duas rotações de 90° dão 180° | [0  −1  0  0 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | [0  −1  0  0 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | [−1  0  0  0 / 0  −1  0  0 / 0  0  1  0 / 0  0  0  1] |
| 7 | Rotações em eixos diferentes | [0  −1  0  0 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | [1  0  0  0 / 0  0  −1  0 / 0  1  0  0 / 0  0  0  1] | [0  0  1  0 / 1  0  0  0 / 0  1  0  0 / 0  0  0  1] |
| 8 | Mesmas rotações, ordem trocada | [1  0  0  0 / 0  0  −1  0 / 0  1  0  0 / 0  0  0  1] | [0  −1  0  0 / 1  0  0  0 / 0  0  1  0 / 0  0  0  1] | [0  −1  0  0 / 0  0  −1  0 / 1  0  0  0 / 0  0  0  1] |
| 9 | Escala seguida de translação | [1  0  0  5 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | [2  0  0  0 / 0  2  0  0 / 0  0  2  0 / 0  0  0  1] | [2  0  0  5 / 0  2  0  0 / 0  0  2  0 / 0  0  0  1] |
| 10 | Translação seguida de escala | [2  0  0  0 / 0  2  0  0 / 0  0  2  0 / 0  0  0  1] | [1  0  0  5 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] | [2  0  0  10 / 0  2  0  0 / 0  0  2  0 / 0  0  0  1] |
| 11 | Rotação por sua transposta | [3/5  −4/5  0  0 / 4/5  3/5  0  0 / 0  0  1  0 / 0  0  0  1] | [3/5  4/5  0  0 / −4/5  3/5  0  0 / 0  0  1  0 / 0  0  0  1] | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  0  1] |
| 12 | Quadrado de matriz nilpotente | [0  1  0  0 / 0  0  1  0 / 0  0  0  1 / 0  0  0  0] | [0  1  0  0 / 0  0  1  0 / 0  0  0  1 / 0  0  0  0] | [0  0  1  0 / 0  0  0  1 / 0  0  0  0 / 0  0  0  0] |
| 13 | Matrizes gerais com zeros | [1  0  2  0 / 0  3  0  1 / −1  0  1  0 / 0  0  0  1] | [2  1  0  0 / 0  1  0  4 / 1  0  1  0 / 0  0  2  1] | [4  1  2  0 / 0  3  2  13 / −1  −1  1  0 / 0  0  2  1] |
| 14 | Quadrado de matriz geral | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | [1  2  3  4 / 5  6  7  8 / 9  10  11  12 / 13  14  15  16] | [90  100  110  120 / 202  228  254  280 / 314  356  398  440 / 426  484  542  600] |
| 15 | Translação seguida de projeção | [1  0  0  0 / 0  1  0  0 / 0  0  1  0 / 0  0  1  0] | [1  0  0  0 / 0  1  0  0 / 0  0  1  2 / 0  0  0  1] | [1  0  0  0 / 0  1  0  0 / 0  0  1  2 / 0  0  1  2] |
