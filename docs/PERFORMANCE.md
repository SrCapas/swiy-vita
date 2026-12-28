# Performance

Where the time goes, what was done and what is left. Written from 25 to 27 December 2026 and shortened for version 1.0. Each number says where it comes from:

- **[Vita]** measured on the device, at 444 MHz.
- **[PC]** measured on a PC: it shows where the time goes, never the FPS.
- **[model]** the game built for the Vita's processor and run in qemu with simulated caches. The costs are assumed, not calibrated.
- **[estimate]** arithmetic, not a measurement.

## Baseline

| Stretch | ms per frame | FPS | Source |
|---|---|---|---|
| Cutscenes and basement | 33.3 | 30 | [Vita] |
| Mansion shoot-out, first days | 154, then 70, then 45 | 6, 14, 22 | [Vita] |
| Street | 40 to 61 | 16 to 25 | [Vita] |
| Courtyard with cars | 53 to 62 | 16 to 19 | [Vita] |
| Busy street, build of 26 December | 49 to 61; GPU alone 31 to 34 | 16 to 20 | [Vita] |

33.3 ms per frame are needed for 30 FPS. **Below 30 FPS the game runs in slow motion**: each frame is worth 33.3 ms of game even if it takes 50.
PS2RC has `--rtclock 1`, which follows real time; it has never been tested with this game.

## The bottlenecks

1. **The game's own preparation of the drawing** (`004f2810` and what it calls): walking lists of objects and testing what the camera sees. 49% of the
   shoot-out [Vita], 44 to 52% of the street [PC].
2. **The rest of the logic is spread out, all on one core**: 718 functions; the 10 largest add up to 17%, the 100 largest to 60% [Vita]. Rewriting one at a time gains little.
3. **Our collection of the draws** (`src/scar_draw.c`), on the same thread: 8.2 to 8.8 ms on the street [Vita].
4. **The GPU**, 31 to 34 ms on a busy street [Vita]: even with a fast CPU it would not reach 30 FPS there without relief.
5. **Waiting for memory**: almost half of the time in the model.

What a street frame is made of [model], 53 ms in all:

| Part | ms |
|---|---|
| Converted game code above the graphics layer | 28.7 |
| Converted PS2 graphics layer (`pddi`) | 7.4 |
| Our collection, which reads that layer's output back | 7.8 |
| Copying, clearing and comparing memory | 3.3 |
| Calling functions by address | 1.9 |
| VU0 (matrices) | 1.4 |
| Sound (IOP and SPU2) | 1.1 |
| PS2 registers, interrupts and clock | 0.5 |

## What this repository does not have

No function of the game is rewritten by hand here: all of them are converted from your own copy while you build. Test builds before 1.0 had some hand-written ones (matrix products,
visibility tests, animation, shadow outlines), made by following the converted code. They were taken out, because the PS2RC licence does not allow publishing them. Fast versions come
back only when written from a description in words, by an author who has not seen the game's code. The first ones are in `src/clean_math.c`: matrices, visibility,
skeletons, animation, skin, shadow volumes, which boxes touch, small reads. The descriptions are in `docs/clean/`, and `src/scar_clean.c` lends the functions to the game
(`--clean 0` turns all of them off). **The Vita numbers below come from those earlier builds**, not from this code.

## Done

| Change | Effect |
|---|---|
| Each piece of the chain read once, faster sums, no divisions | from about 1,490 to 1,090 instructions per draw [PC] |
| Shorter call by address (`core-edits/z_dispatch.json`) | 53.2 to 51.7 ms [model] |
| GPU: sheets that change no colour drawn without a colour shader, meshes outside the picture not sent, duplicate vertices joined (`--gpu-cuts 7`, `--gpu-half 1`) | part of the estimate below |
| Widescreen preparation (`--native-wide 1`) | **costs** 1.8 ms [model]; fixes objects that vanish at the sides |

### Measured on the Vita (build `1227-0528`, 21 minutes, mansion and city)

| Same places as an earlier build | Before | `1227-0528` |
|---|---|---|
| Mansion: mean / p95 / worst frame | 39.3 / 46.7 / 122.5 ms (`1227-0209`) | 37.1 / 42.2 / 68.2 ms |
| Streets: mean / p95 / median of the worst frame | 55.4 / 75.2 / 126 ms (`1226-0424`) | 51.9 / 61.6 / 76 ms |
| GPU in the city | 31 to 35.5 ms | 21 to 27 ms |

They are different sessions, so part of the difference may be traffic and fighting. Now it is the CPU that holds the city back: 45 to 65 ms per frame.

The option was turned on and off during the game (`--ab`), in frames above 33 ms:

| Option | Difference | Margin | |
|---|---|---|---|
| People's thinking limited by the real clock (`--think-us 3000`, `src/scar_budget.c`) | −2.14 ms | 1.11 | proved |
| Two of the GPU cuts (`--gpu-cuts`) | −0.29 ms | 1.57 | nothing to see |
| Smoke, sparks and letters with NEON (`--native-quick`) | +0.04 ms | 0.87 | nothing to see |

**Reading the card without stopping the game** (`--cd-async 2`, `src/scar_disc.c`): while the game is played another core reads. With a slow card imitated on the PC, the worst
frame of each 5 s in a city brawl went from 53 to 110 ms down to 23 to 33 ms. It was in `1227-0528`, whose worst frames are shorter on the Vita too.

**Unpacking the city's pieces is limited by the real clock too** (`--load-us 8000`, `src/scar_budget.c`), so a new street costs shorter frames.

**After that build, checked on the PC only:** shadows of things that stand still are no longer made again while the light is where it was (`--still`). The shadow fixes add
about 10 draws to 430 per frame, and up to 14 more for leaves near the camera. Neither was measured on the Vita.

## Can it reach 33 ms?

[estimate], from the 57 ms of a busy street on the Vita and the proportions of the model:

| Step | Busy street |
|---|---|
| Measured (build of 26 December) | 57 ms |
| Shorter calls | −1.5 |
| Full sides of the picture | +1.8 |
| Sound on another core (`--iopc1 1`, never tested on the Vita) | −1 to −1.5 |
| Our own graphics layer in place of `pddi` and the collection | −8 to −12 |
| The rest of the drawing on two cores | −6 to −8 |
| **Total** | **about 36 to 43 ms: 23 to 28 FPS** |

A busy street does **not** fit in 33 ms with what is known today. A light street should.

### Preparing the drawing on a second core

- **While the game computes the next frame** (`--beside`, on in the official build): both sides touch about a thousand of the same words per frame, so the drawing works on a copy of the
  memory and what it changed is brought back. Test builds of it ran on the Vita; it is still being worked on.
- **The drawing in two halves** (`--beside-halves`): each half has its own copy of the layer that keeps the current matrix, texture and light. Part of the same work.

### The GPU on the street

Counted by redrawing recorded scenes on the PC; the gains are [estimate].

| Cut | Picture | Estimated gain |
|---|---|---|
| Sheets that change no colour, without a colour shader | equal | 1 to 4 ms |
| Colour shaders in `half4` | may differ by 1/255 | unknown |
| Meshes wholly outside the screen not sent | equal | 0.7 to 2 ms |
| Identical vertices joined | equal | 1 to 2 ms |
| Sky painted after the solids | equal in 13 scenes | 0.7 to 3 ms |

## Do the speed-ups make things vanish?

No proof of it was found. The whole game, built for ARM and run in `qemu-arm` with the PC's session, gave the same number of draws in 5,983 frames, and 50,111 draws opened up
had the same objects, meshes, states and textures. Not covered there: the GXM path, the GPU, core 2 and the Vita's real timing.

## Measuring

- `python tools/speed_report.py file.log` sums up any log. Each `SPEED` line ends with `place x y z`: only stretches of the same place can be compared between builds.
- `--ab iop|quick|cuts|think` turns an option off and on during the game and writes the difference to the log with its margin of error.
- Two walks through the city are never the same, and a different number of draws explains most differences between logs.
