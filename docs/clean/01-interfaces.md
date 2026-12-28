# Interfaces das cinco contas de matemática

As contas estão nas cinco descrições desta pasta (spec_*.md), que usam vetores coluna. Aqui valem vetores linha e estes formatos.

1. `int clean_matrix_product(float out[16], const float a[16], const float b[16])`
   Sai a matriz que aplica primeiro b e depois a: para todo ponto p, p · out = (p · b) · a. Devolve 1; 0 se algo não for finito. out pode ser a ou b.
2. `int clean_point_transform(float out[3], const float m[16], const float p[3])`
   O ponto com quarta coordenada 1; a quarta do resultado não é pedida.
3. `int clean_sphere_in_view(const CleanView *v, const float centre[3], float radius)`
   1 se a esfera toca ou está dentro da região, 0 se está toda fora de algum limite. O ponto é o caso radius = 0.
   A região vem no espaço da câmera, que olha para +z:
   `typedef struct { float near_z, far_z, side[4][2]; } CleanView;`
   - em z: a região vai de near_z a far_z;
   - lados 0 e 1: a distância com sinal até o plano é side[k][0]·x + side[k][1]·z, positiva para fora;
   - lados 2 e 3: a mesma coisa com y no lugar de x.
   Os quatro planos passam pela câmera e as normais têm comprimento 1.
4. `int clean_box_inside_convex(const float min[3], const float max[3], const float (*plane)[4], int planes)`
   1 se a caixa alinhada aos eixos está TODA dentro da região (resultado DENTRO da descrição da caixa), senão 0. Um ponto q está dentro do semiespaço quando plane[0]·qx + plane[1]·qy + plane[2]·qz + plane[3] ≤ 0 (normais para FORA, ao contrário da descrição). planes costuma ser 4 a 6; com 0 planos o resultado é 1. Uso: saber se um objeto está escondido por um volume opaco.
5. `int clean_sphere_inside_convex(const float centre[3], float radius, const float (*plane)[4], int planes)`
   Mesmos planos, com normais de comprimento 1. Devolve 2 se a esfera está toda dentro, 1 se não está toda dentro porque corta algum plano, 0 se está toda fora de algum plano. Quando a resposta 0 e a 1 forem as duas possíveis (corta um plano e está toda fora de outro), qualquer das duas serve.
