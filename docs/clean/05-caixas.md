# Quais objetos uma caixa toca

`void clean_box_query(const CleanWorld *w, const float min[3], const float max[3], int (*visit)(void *user, int list, int index), void *user)`
`typedef struct { const float *box; int always; } CleanThing;` (box: menor x, y, z, maior x, y, z; always 1: a caixa não serve para a ordem da lista, mas serve para o teste)
`typedef struct { const CleanThing *const *moving; int movings; const CleanThing *const *still; int stills; float widest; } CleanWorld;`
- moving: objetos que se movem, em ordem crescente do menor x da caixa.
- still: objetos parados, em ordem crescente do meio da caixa em x. widest: a metade da largura em x do mais largo.
- Os `always` podem estar em qualquer lugar das duas listas.
- visit tem de ser chamado uma vez para cada objeto cuja caixa toca a caixa pedida (contato na borda conta), primeiro os de moving (list 0), depois os de still (list 1). Se visit devolver 1, a busca acaba ali.
- visit pode mudar o que o objeto faz, mas não as listas.
- Uns 1000 a 3000 objetos parados e até 100 em movimento; a caixa toca poucos. Os objetos estão espalhados pela memória: ler poucos deles é o que mais conta.

## Respostas (28/12)
- Não é preciso achar todos os `always`. Só importa o que está no trecho da lista onde, pelos outros objetos, ainda pode haver contato: ali, um `always` que toca a caixa tem de ser visitado, e a posição dele não prova que o trecho acabou. Um `always` fora desse trecho pode ficar de fora. Ler a lista inteira não é pedido.
- São poucos. A lista de parados muda quando um pedaço da cidade entra ou sai; a dos que se movem, em quase todo quadro. Quem chama não tem hoje onde guardar um resumo.
- Pele: out pode ser o mesmo endereço de p, nunca o das matrizes. Normais e volume de sombra: out não se sobrepõe a nenhuma entrada.

## Mudança no formato (28/12, 13:35)
O formato CleanThing não serve: os objetos já existem na memória com outro formato, e montar um CleanThing para cada um obrigaria a ler todos. Troque CleanThing e CleanWorld por:

`typedef struct { const uint32_t *items; int count; } CleanList;`
`typedef struct { const uint8_t *base; uint32_t mask; uint32_t box_at; uint32_t flag_at; uint8_t flag_bit; CleanList moving, still; float widest; } CleanWorld;`
- O objeto k de uma lista começa em base + (items[k] & mask).
- A caixa dele (seis floats, menor x, y, z, maior x, y, z) está em box_at bytes a partir do começo do objeto, alinhada a 4.
- Ele é `always` quando o byte em flag_at tem ligado algum bit de flag_bit.
- mask é uma potência de dois menos um. items[k] é alinhado a 4.
- O resto da descrição vale igual. visit recebe também o valor items[k]: `int (*visit)(void *user, int list, uint32_t item)`, no lugar do índice.
- visit pode acabar mudando as listas (tamanho e lugar). Por isso, depois de cada visit que devolve 0, releia items e count de `w`: quem chama os atualiza dentro do visit. As posições já percorridas não voltam. Não guarde ponteiros para items entre um visit e o seguinte.
