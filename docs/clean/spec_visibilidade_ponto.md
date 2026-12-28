# Teste de visibilidade de ponto

## 1. Finalidade matemática geral

Decidir se um ponto pertence a uma região convexa do espaço, como um tronco de visão. "Visível" significa aqui apenas pertencer à região; oclusão por outros objetos não é considerada.

## 2. Definições abstratas das entradas e saídas

- Entrada p ∈ ℝ³: ponto testado.
- Entrada R: região convexa fechada, interseção de m ≥ 1 semiespaços. O semiespaço i é dado por um vetor normal nᵢ ∈ ℝ³, não nulo e apontado para dentro, e por um escalar dᵢ. Um ponto q pertence a ele quando nᵢ·q + dᵢ ≥ 0. Um tronco de visão é o caso m = 6.
- Saída: valor lógico, "visível" se p ∈ R e "não visível" caso contrário.
- p e R devem estar no mesmo sistema de coordenadas.

## 3. Requisitos de organização da memória

A matemática não impõe nenhum. A ordem dos semiespaços e a disposição dos componentes são convenções de interface e não alteram o resultado.

## 4. Fórmulas matemáticas

- Valor do ponto no semiespaço i: sᵢ = nᵢ·p + dᵢ.
- Distância com sinal ao plano i: δᵢ = sᵢ / ‖nᵢ‖.
- Pertinência: p ∈ R ⇔ sᵢ ≥ 0 para todo i ⇔ minᵢ sᵢ ≥ 0.

## 5. Casos matemáticos especiais

- sᵢ = 0: o ponto está sobre o plano. Como a região é fechada, a fronteira conta como visível.
- Multiplicar (nᵢ; dᵢ) por um escalar positivo não altera o resultado; portanto as normais não precisam ser unitárias neste teste.
- Multiplicar (nᵢ; dᵢ) por um escalar negativo troca o semiespaço pelo seu oposto.
- nᵢ = 0 não define um plano e está fora do domínio.
- Se os semiespaços não têm ponto comum, R é vazia e nenhum ponto é visível.
- Entradas infinitas ou NaN estão fora do domínio.

## 6. Requisitos de precisão numérica

Com u = 2⁻²⁴ (precisão simples IEEE 754, arredondamento ao mais próximo) e γₙ = n·u / (1 − n·u), na ausência de overflow e underflow:

|erro(sᵢ)| ≤ Eᵢ, com Eᵢ = γ₄ · (|nᵢₓ·pₓ| + |nᵢᵧ·pᵧ| + |nᵢ_z·p_z| + |dᵢ|)

O sinal só é garantido quando o |sᵢ| calculado é maior que Eᵢ. Dentro dessa faixa, a decisão pode diferir da exata. Quando o teste serve para descartar objetos, os casos dentro da faixa devem contar como visíveis.

## 7. Casos de teste

Regiões usadas nos testes:

- K é o cubo −1 ≤ x, y, z ≤ 1, dado por seis semiespaços com normais unitárias: (±1; 0; 0), (0; ±1; 0) e (0; 0; ±1), todos com d = 1.
- V é o tronco de pirâmide |x| ≤ z, |y| ≤ z, 1 ≤ z ≤ 10, dado por seis semiespaços: normais (±1; 0; 1) e (0; ±1; 1) com d = 0; normal (0; 0; 1) com d = −1; normal (0; 0; −1) com d = 10. As quatro primeiras normais têm comprimento √2.

Todos os valores são exatos em precisão simples.

| Nº | Caso | Região | p | Menor sᵢ | Resultado esperado |
| --- | --- | --- | --- | --- | --- |
| 1 | Centro | K | (0; 0; 0) | 1 | visível |
| 2 | Interior | K | (0,5; −0,5; 0,25) | 0,5 | visível |
| 3 | Sobre uma face | K | (1; 0; 0) | 0 | visível |
| 4 | Sobre uma aresta | K | (1; 1; 0) | 0 | visível |
| 5 | Sobre um vértice | K | (1; 1; 1) | 0 | visível |
| 6 | Fora de um só semiespaço | K | (1,125; 0; 0) | −0,125 | não visível |
| 7 | Fora de três semiespaços | K | (2; −2; 2) | −1 | não visível |
| 8 | Eixo do tronco | V | (0; 0; 5) | 4 | visível |
| 9 | Sobre uma face lateral | V | (5; 0; 5) | 0 | visível |
| 10 | Além da face lateral | V | (5,5; 0; 5) | −0,5 | não visível |
| 11 | Antes da face próxima | V | (0; 0; 0,5) | −0,5 | não visível |
| 12 | Sobre a face próxima | V | (0; 0; 1) | 0 | visível |
| 13 | Além da face distante | V | (0; 0; 11) | −1 | não visível |
| 14 | Atrás do vértice da pirâmide | V | (0; 0; −5) | −6 | não visível |
| 15 | Sobre um vértice distante | V | (−10; 10; 10) | 0 | visível |
