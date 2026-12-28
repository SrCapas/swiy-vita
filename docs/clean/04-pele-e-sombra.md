# Pele e volume de sombra

## Pontos da pele
`int clean_skin3(float (*out)[4], const CleanSkin3 *p, int n, const float (*bone)[16])`
`typedef struct { float place[3]; uint8_t bone[4]; float weight[3]; float unused; } CleanSkin3;`
- bone[0..2]: três ossos por ponto, como número do osso vezes 4 (bone[3] não é usado). weight: o peso de cada um.
- Sai a soma dos três lugares que os ossos dão ao ponto, cada um com o seu peso; a quarta coordenada é a soma dos pesos vezes a quarta que cada osso dá.
`int clean_skin1(float (*out)[4], const CleanSkin1 *p, int n, const float (*bone)[16])`
`typedef struct { float place[3]; uint8_t bone[4]; } CleanSkin1;`: um só osso por ponto (bone[0]), com peso 1.
Uns 300 a 900 pontos por pessoa.

## Normais das faces
`void clean_face_normals(float (*out)[4], const float (*point)[4], const int16_t (*face)[6], int faces)`
- face[k][0..2]: os três pontos A, B, C; os outros três números não são usados.
- Sai o vetor perpendicular (B − A) × (C − B), sem normalizar, e na quarta posição a quarta coordenada de A.

## O volume de sombra (perguntas do autor do PS2RC, respondidas)
- O que há: uma lista de arestas do contorno (pares de números de pontos, int16) e uma de triângulos virados para a luz (trios, int16), que apontam para uma lista de pontos de quatro floats.
- Quantos: dezenas a poucas centenas de cada; até 4096 pontos.
- Espaço: o do próprio objeto; a matriz do desenho os leva à câmera.
- O contorno é fechado, em arestas soltas, sem ordem. Cada aresta tem um sentido.
- Luz: um vetor `away`, no espaço do objeto, de cada ponto até onde a sombra termina. Uma só luz. Não há cor nem opacidade no volume: ele só serve para contar, por ponto da tela, se há sombra. A opacidade vem depois, uma para a tela toda, conforme a hora.
- O que deve aparecer: a sombra que o objeto lança no chão e nas paredes.

`int clean_shadow_volume(float (*out)[3], uint16_t *index, int *indices, const float (*point)[4], const float away[3], const int16_t (*edge)[2], int edges, const int16_t (*face)[3], int faces, int room_points, int room_indices)`
- Sai a superfície fechada, em triângulos, do volume entre os triângulos virados para a luz e as suas cópias deslocadas por away. Devolve o número de pontos; 0 se não couber.
- Orientação: todos os triângulos com o mesmo lado para fora. Para a aresta (a, b), a face lateral, vista de fora, tem a, a deslocado e b no mesmo sentido de rotação. Os triângulos virados para a luz saem com o sentido contrário ao da lista; as cópias deslocadas, com o sentido da lista.
- Quanto menos pontos repetidos, melhor.
