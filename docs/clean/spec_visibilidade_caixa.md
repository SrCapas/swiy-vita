# Teste de visibilidade de caixa

## 1. Finalidade matemática geral

Classificar uma caixa retangular em relação a uma região convexa do espaço, como um tronco de visão, para saber se ela pode ser descartada com segurança. Oclusão por outros objetos não é considerada.

## 2. Definições abstratas das entradas e saídas

- Entradas c ∈ ℝ³ e e = (e₁; e₂; e₃), com eⱼ ≥ 0: centro e meias-dimensões da caixa fechada.
- Entrada opcional a₁, a₂, a₃: eixos ortonormais da caixa. Se ausentes, a caixa é alinhada aos eixos coordenados.
- Forma equivalente para a caixa alinhada: cantos extremos a e b, com a ≤ b em cada componente, c = (a + b)/2 e e = (b − a)/2.
- Entrada R: região convexa fechada, interseção de m ≥ 1 semiespaços. O semiespaço i é dado por um vetor normal nᵢ ∈ ℝ³, não nulo e apontado para dentro, e por um escalar dᵢ. Um ponto q pertence a ele quando nᵢ·q + dᵢ ≥ 0. Um tronco de visão é o caso m = 6.
- Saída: uma de três classificações.
  - FORA: algum semiespaço, sozinho, exclui o volume inteiro.
  - DENTRO: o volume inteiro está contido na região.
  - PARCIAL: nenhuma das anteriores; o volume deve ser tratado como possivelmente visível.
- Se só for necessária uma resposta lógica, "visível" equivale a DENTRO ou PARCIAL.
- A caixa e R devem estar no mesmo sistema de coordenadas.

## 3. Requisitos de organização da memória

A matemática não impõe nenhum. A ordem dos semiespaços e a disposição dos componentes são convenções de interface e não alteram o resultado.

## 4. Fórmulas matemáticas

- A caixa é o conjunto dos pontos c + Σⱼ λⱼ·eⱼ·aⱼ, com λⱼ ∈ [−1; 1].
- Valor do centro no semiespaço i: sᵢ = nᵢ·c + dᵢ.
- Raio de projeção: ρᵢ = Σⱼ₌₁…₃ eⱼ·|nᵢ·aⱼ|. Para a caixa alinhada, ρᵢ = e₁|nᵢₓ| + e₂|nᵢᵧ| + e₃|nᵢ_z|.
- Sobre a caixa, nᵢ·q + dᵢ varia exatamente no intervalo [sᵢ − ρᵢ; sᵢ + ρᵢ], com os extremos atingidos em vértices.
- FORA ⇔ existe i com sᵢ + ρᵢ < 0.
- DENTRO ⇔ sᵢ − ρᵢ ≥ 0 para todo i.
- PARCIAL ⇔ nem FORA nem DENTRO.

## 5. Casos matemáticos especiais

- FORA garante que não há interseção, mas a recíproca não vale: perto de arestas e vértices, uma caixa sem contato pode ser PARCIAL. É um falso positivo admitido; um falso negativo não é admitido.
- Todos os vértices podem estar fora da região e ainda assim haver interseção, por exemplo quando a caixa contém a região.
- Vértices excluídos por semiespaços diferentes não bastam para FORA: um mesmo semiespaço precisa excluir todos.
- e = 0: o teste se reduz ao de um ponto. Uma ou duas dimensões nulas dão um retângulo ou um segmento, e as fórmulas continuam válidas.
- sᵢ + ρᵢ = 0: contato externo com o plano, que não é FORA.
- Multiplicar (nᵢ; dᵢ) por um escalar positivo não altera o resultado; as normais não precisam ser unitárias.
- eⱼ < 0, nᵢ = 0, eixos não ortonormais, infinitos e NaN estão fora do domínio.

## 6. Requisitos de precisão numérica

Com u = 2⁻²⁴ (precisão simples IEEE 754, arredondamento ao mais próximo) e γₙ = n·u / (1 − n·u), na ausência de overflow e underflow, para a caixa alinhada:

|erro(sᵢ ± ρᵢ)| ≤ γ₇ · (|nᵢₓ|(|cₓ| + e₁) + |nᵢᵧ|(|cᵧ| + e₂) + |nᵢ_z|(|c_z| + e₃) + |dᵢ|)

Se c e e forem obtidos dos cantos extremos, deve-se somar o arredondamento dessa conversão. Quando a comparação cai dentro da margem de erro, FORA não deve ser declarado.

## 7. Casos de teste

Regiões usadas nos testes:

- K é o cubo −1 ≤ x, y, z ≤ 1, dado por seis semiespaços com normais unitárias: (±1; 0; 0), (0; ±1; 0) e (0; 0; ±1), todos com d = 1.
- V é o tronco de pirâmide |x| ≤ z, |y| ≤ z, 1 ≤ z ≤ 10, dado por seis semiespaços: normais (±1; 0; 1) e (0; ±1; 1) com d = 0; normal (0; 0; 1) com d = −1; normal (0; 0; −1) com d = 10. As quatro primeiras normais têm comprimento √2.

Todas as caixas são alinhadas aos eixos, e todos os valores são exatos em precisão simples.

| Nº | Caso | Região | c | e | Classificação esperada | A caixa toca a região? |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Centrada na região | K | (0; 0; 0) | (0,5; 0,5; 0,5) | DENTRO | sim |
| 2 | Coincide com a região | K | (0; 0; 0) | (1; 1; 1) | DENTRO | sim |
| 3 | Contém toda a região | K | (0; 0; 0) | (4; 4; 4) | PARCIAL | sim |
| 4 | Cruza uma face | K | (1; 0; 0) | (0,25; 0,25; 0,25) | PARCIAL | sim |
| 5 | Encosta por fora em uma face | K | (2; 0; 0) | (1; 1; 1) | PARCIAL | sim |
| 6 | Separada por pouco | K | (2; 0; 0) | (0,875; 1; 1) | FORA | não |
| 7 | Longa, mas fora em z | K | (0; 0; −4) | (1; 8; 1) | FORA | não |
| 8 | Degenerada em um vértice | K | (1; 1; 1) | (0; 0; 0) | DENTRO | sim |
| 9 | Degenerada em um segmento que atravessa | K | (0; 0; 0) | (3; 0; 0) | PARCIAL | sim |
| 10 | No eixo do tronco | V | (0; 0; 5) | (1; 1; 1) | DENTRO | sim |
| 11 | Toca as faces laterais por dentro | V | (0; 0; 5) | (3; 1; 2) | DENTRO | sim |
| 12 | Fora pela lateral | V | (8; 0; 5) | (1; 1; 1) | FORA | não |
| 13 | Encosta por fora na lateral | V | (8; 0; 5) | (2; 1; 1) | PARCIAL | sim |
| 14 | Antes da face próxima | V | (0; 0; 0,25) | (0,5; 0,5; 0,5) | FORA | não |
| 15 | Perto da aresta distante, sem tocar | V | (12; 0; 11) | (1; 1; 1,5) | PARCIAL | não (falso positivo admitido) |
