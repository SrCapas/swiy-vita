# Teste de visibilidade de esfera

## 1. Finalidade matemática geral

Classificar uma esfera em relação a uma região convexa do espaço, como um tronco de visão, para saber se ela pode ser descartada com segurança. Oclusão por outros objetos não é considerada.

## 2. Definições abstratas das entradas e saídas

- Entradas c ∈ ℝ³ e r ≥ 0: centro e raio da esfera fechada.
- Entrada R: região convexa fechada, interseção de m ≥ 1 semiespaços. O semiespaço i é dado por um vetor normal nᵢ ∈ ℝ³, não nulo e apontado para dentro, e por um escalar dᵢ. Um ponto q pertence a ele quando nᵢ·q + dᵢ ≥ 0. Um tronco de visão é o caso m = 6.
- Saída: uma de três classificações.
  - FORA: algum semiespaço, sozinho, exclui o volume inteiro.
  - DENTRO: o volume inteiro está contido na região.
  - PARCIAL: nenhuma das anteriores; o volume deve ser tratado como possivelmente visível.
- Se só for necessária uma resposta lógica, "visível" equivale a DENTRO ou PARCIAL.
- c, r e R devem estar no mesmo sistema de coordenadas e na mesma escala.

## 3. Requisitos de organização da memória

A matemática não impõe nenhum. A ordem dos semiespaços e a disposição dos componentes são convenções de interface e não alteram o resultado.

## 4. Fórmulas matemáticas

- Valor do centro no semiespaço i: sᵢ = nᵢ·c + dᵢ. Distância com sinal: δᵢ = sᵢ / ‖nᵢ‖.
- Sobre a esfera, nᵢ·q + dᵢ varia no intervalo [sᵢ − r‖nᵢ‖; sᵢ + r‖nᵢ‖].
- FORA ⇔ existe i com δᵢ < −r, isto é, sᵢ + r‖nᵢ‖ < 0.
- DENTRO ⇔ δᵢ ≥ r para todo i, isto é, sᵢ − r‖nᵢ‖ ≥ 0.
- PARCIAL ⇔ nem FORA nem DENTRO.
- Interseção exata, para R não vazia: a esfera toca R ⇔ min(q ∈ R) ‖q − c‖ ≤ r.

## 5. Casos matemáticos especiais

- FORA garante que não há interseção, mas a recíproca não vale: perto de arestas e vértices, uma esfera sem contato pode ser PARCIAL. É um falso positivo admitido; um falso negativo não é admitido.
- Se ‖nᵢ‖ = 1, as comparações usam diretamente sᵢ e r. Se não, o fator ‖nᵢ‖ é indispensável.
- r = 0: o teste se reduz ao de um ponto.
- δᵢ = −r: tangência externa, que não é FORA, porque os conjuntos são fechados.
- δᵢ = r: tangência interna, compatível com DENTRO.
- Uma esfera que contém toda a região é PARCIAL.
- r < 0, nᵢ = 0, infinitos e NaN estão fora do domínio.

## 6. Requisitos de precisão numérica

Com u = 2⁻²⁴ (precisão simples IEEE 754, arredondamento ao mais próximo) e γₙ = n·u / (1 − n·u), na ausência de overflow e underflow:

|erro(sᵢ)| ≤ Eᵢ, com Eᵢ = γ₄ · (|nᵢₓ·cₓ| + |nᵢᵧ·cᵧ| + |nᵢ_z·c_z| + |dᵢ|)

As comparações com r acrescentam poucos arredondamentos, da ordem de u·(|sᵢ| + r‖nᵢ‖). Se as normais são tomadas como unitárias com desvio relativo ε, soma-se um erro de até cerca de ε·r‖nᵢ‖. Quando a comparação cai dentro da margem de erro, FORA não deve ser declarado.

## 7. Casos de teste

Regiões usadas nos testes:

- K é o cubo −1 ≤ x, y, z ≤ 1, dado por seis semiespaços com normais unitárias: (±1; 0; 0), (0; ±1; 0) e (0; 0; ±1), todos com d = 1.
- V é o tronco de pirâmide |x| ≤ z, |y| ≤ z, 1 ≤ z ≤ 10, dado por seis semiespaços: normais (±1; 0; 1) e (0; ±1; 1) com d = 0; normal (0; 0; 1) com d = −1; normal (0; 0; −1) com d = 10. As quatro primeiras normais têm comprimento √2.

Todas as entradas são exatas em precisão simples.

| Nº | Caso | Região | c | r | Classificação esperada | A esfera toca a região? |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | Centrada na região | K | (0; 0; 0) | 0,5 | DENTRO | sim |
| 2 | Inscrita, tangente por dentro | K | (0; 0; 0) | 1 | DENTRO | sim |
| 3 | Contém toda a região | K | (0; 0; 0) | 5 | PARCIAL | sim |
| 4 | Centro sobre uma face | K | (1; 0; 0) | 0,25 | PARCIAL | sim |
| 5 | Tangente por fora | K | (2; 0; 0) | 1 | PARCIAL | sim |
| 6 | Separada por pouco | K | (2; 0; 0) | 0,875 | FORA | não |
| 7 | Claramente fora | K | (0; −3; 0) | 1 | FORA | não |
| 8 | Raio nulo sobre um vértice | K | (1; 1; 1) | 0 | DENTRO | sim |
| 9 | Perto do vértice, sem tocar | K | (2; 2; 2) | 1,5 | PARCIAL | não (falso positivo admitido) |
| 10 | No eixo, longe das faces | V | (0; 0; 5) | 2 | DENTRO | sim |
| 11 | No eixo, cruza as faces laterais | V | (0; 0; 5) | 4 | PARCIAL | sim |
| 12 | Fora pela lateral; δ = −3/√2 ≈ −2,121 | V | (8; 0; 5) | 2 | FORA | não |
| 13 | Cruza a lateral; δ = −3/√2 ≈ −2,121 | V | (8; 0; 5) | 2,25 | PARCIAL | sim |
| 14 | Antes da face próxima | V | (0; 0; −2) | 2 | FORA | não |
| 15 | Cruza a face distante | V | (0; 0; 12) | 3 | PARCIAL | sim |
