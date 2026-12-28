# Esqueleto de uma pessoa

Um esqueleto tem n ossos (1 a 255; 60 é comum). As funções aqui são chamadas umas 20 a 30 vezes por quadro.

## Matrizes dos ossos no mundo
`int clean_skeleton(float (*out)[16], const float (*own)[16], const uint16_t *parent, int bones, const float *place)`
- own[k]: a matriz do osso k em relação ao osso pai. parent[k] < k para todo k ≥ 1; o osso 0 não tem pai e parent[0] não tem significado.
- place: uma matriz de 16 floats que põe o esqueleto inteiro no mundo, ou NULL para nenhuma.
- Sai, para cada osso, a matriz que leva do espaço do osso ao do mundo: o efeito da sua própria, seguido do efeito de todos os seus antepassados até o osso 0 e, por fim, do de place.
- out não se sobrepõe a own.

## Rotação para matriz
`void clean_turns(float (*out)[16], const float (*q)[4], int n)`
- q[k] = (x, y, z, w), quatérnio unitário de uma rotação.
- Só as três primeiras linhas de out[k] são escritas: a rotação em vetores linha, com a quarta coluna 0. A linha 3 (a translação) tem de ficar como estava.
- Sentido: uma rotação de 90° em torno de z, q = (0, 0, √½, √½), leva o eixo x (1, 0, 0) ao eixo y (0, 1, 0).
- Os erros de arredondamento de q não são corrigidos: sem normalizar.
