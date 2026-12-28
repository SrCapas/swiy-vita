# Leitura de um buffer e ponto numa caixa girada

## Tirar bytes de um buffer
`int clean_take(void *restrict out, const uint8_t *buffer, uint32_t *at, uint32_t filled, uint32_t n)`
- buffer tem `filled` bytes prontos; *at é a posição do próximo a ser lido (*at ≤ filled).
- Se houver n bytes a partir de *at: copia para out, soma n a *at e devolve 1. Se não houver, devolve 0 e não muda nada, nem out.
- n pode ser 0 (devolve 1). *at + n nunca pode dar a volta em 32 bits sem ser notado.
- out não se sobrepõe a buffer. Nem out nem buffer estão alinhados.
- Chamada uma vez a cada poucos bytes, até milhares de vezes por quadro. Quase todos os n são 1, 2, 4, 8, 12 ou 16; alguns passam de mil. O que conta é o custo de cada chamada pequena.

## Ponto dentro de uma caixa girada
`typedef struct { float centre[3]; float axis[3][3]; float half[3]; } CleanTurnedBox;`
`int clean_point_in_box(const CleanTurnedBox *b, const float p[3])`
- axis[k]: três direções de comprimento 1, perpendiculares entre si. half[k]: metade do tamanho da caixa ao longo de axis[k].
- 1 se p está dentro ou na borda; 0 se está fora.
- A resposta mais comum é "fora".
