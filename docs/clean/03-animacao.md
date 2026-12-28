# Leitura de uma animação

Uma trilha guarda uma grandeza de um osso em alguns instantes. As trilhas de uma pessoa são lidas em todos os quadros, no mesmo instante, que avança devagar.

`typedef struct { const int16_t *time; const void *key; int keys; int blend; } CleanTrack;`
- time: os instantes, em ordem crescente, sem repetição. keys ≥ 1.
- blend 0: o valor é sempre o do último instante que não passa de t (antes do primeiro, o primeiro).
- blend 1: entre dois instantes, o valor passa de um ao outro em proporção ao tempo. Antes do primeiro e depois do último, o valor da ponta.

Formatos de key, cada um em sequência compacta:
- rotação de 16 bits: três int16 (x, y, z) por instante, cada um vezes `unit`;
- rotação de 8 bits: três int8 (x, y, z), cada um vezes `unit`;
- lugar: três floats.
Nas rotações o w não está guardado: é o não negativo que torna o quatérnio unitário, ou 0 se x² + y² + z² passar de 1.

`int clean_read_turn16(float q[4], const CleanTrack *k, float t, float unit, float close)`
`int clean_read_turn8(...)`, igual, `void clean_read_place(float p[3], const CleanTrack *k, float t)`

## Mistura de duas rotações
`int clean_mix_turns(float out[4], const float a[4], const float b[4], float u, float close)`
- Vai de a (u = 0) a b (u = 1) pelo caminho mais curto: q e −q são a mesma rotação, e o sinal que aproxima as duas é o que conta. O sinal do resultado é o de a.
- Se o cosseno entre elas, no 4D, for pelo menos `close` (perto de 1): basta a média ponderada das quatro componentes, sem normalizar. Devolve 1.
- Se forem mais distantes: devolve 0 e não escreve; quem chama faz o arco. As clean_read_turn* usam a mesma regra e devolvem 0 nesse caso.

## Mistura de lugares
`void clean_mix_places(float out[3], const float a[3], const float b[3], float u)`: em linha reta de a a b.
