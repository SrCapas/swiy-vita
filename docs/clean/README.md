# Functions written from descriptions

`src/clean_math.c` was written from the descriptions in this folder (in Portuguese) by a separate AI chat that never saw the game's code, its converted form or this
repository. The descriptions say in words what goes in, what comes out and in which formats. They hold no code of the game and do not say how the game does it.

| Description | Functions |
|---|---|
| `01-interfaces.md` and `spec_*.md` | matrix product, point transform, sphere and box visibility |
| `02-esqueleto.md` | bone matrices, rotations |
| `03-animacao.md` | reading and mixing animation tracks |
| `04-pele-e-sombra.md` | skin, face normals, shadow volume |
| `05-caixas.md` | which objects a box touches |
| `06-leitura-e-caixa-girada.md` | small reads from a buffer, point in a turned box |

`src/scar_clean.c` is not part of that: it was written by someone who knows the converted code. It holds no calculation, only where the game keeps its numbers, which
function to call and in what order. Tests: `tests/clean/test_clean_math.c`.
