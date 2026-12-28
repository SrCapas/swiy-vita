# What the other ports teach (24 December 2026)

The performance numbers below are the ones published by the authors; we did not measure them.

| Project | Type | Licence | Stated result | What is useful here |
|---|---|---|---|---|
| FFXII (PS2RC-Vita-custom) | PS2, recompilation | PS2RC | current base | core, IOP, SPU2, GXM |
| [GT4-GXM](https://github.com/Karloninis/PS-Vita-Native-GT4) | PS2, recompilation | MIT | 60 fps almost always, with 500 MHz and the 4th core through a plugin; intermediate frames when it gets heavy | splitting into threads, VU1 in NEON, merging draws |
| [vita-roadrage](https://github.com/elmnt22/vita-roadrage) | GameCube, decompilation, **Pure3D engine** | PolyForm Noncommercial | 60 fps at 444 MHz, no plugin | native drawing at the `pddi` layer |
| [Celosia](https://github.com/HenryKun55/celosia) (Shadow of the Colossus) | PS2, recompilation and much rewriting | GPL-3.0 | **Real Vita, 444 MHz, 20 November: 42 to 54 ms per frame (19 to 24 fps)**; no newer measurement on the device found | measurements; read, do not copy code |
| [galaxy-vita](https://github.com/CBOC-Vita-Lab/galaxy-vita) | Wii, decompilation (Petari) | Unlicense | released (v1.0) | little: there is no decompilation of Scarface |
| [sh4vita](https://github.com/vallfrr/sh4vita) | PC version | GPL-3.0 | - | nothing directly; do not mix in its code |
| [NFSCVita-PS2](https://github.com/valentinorzusa/NFSCVita-PS2) | PS2, PS2Recomp | GPL-3.0 | logo and loading on a real Vita | do not mix in its code |

Still valid: nothing from q4a/simpsons or ZenoArrows (leaked code).

## Conclusion for Scarface

GT4 imitates the graphics chip and needed 500 MHz and the 4th core. Road Rage replaces the drawing at Pure3D's `pddi` layer and
stays at 444 MHz. Our target is 444 MHz, so the final path is Road Rage's, on top of the recompilation:

1. **First, a correct picture** through the exact path (GS + VU1 in software, on the PC). It serves as the reference.
2. **Then, native drawing at the `pddi` layer:** intercept the calls below and draw directly in GXM, without going through
   VU1/GS. This is runtime (part of the machine), not a rewrite of the game.
3. Whatever has no native version keeps using the exact path.

**Target: a solid 30 FPS at 444 MHz.** A hypothesis to measure, not a fact: that the game's CPU work plus this drawing fit in 33.3 ms.

## Risk to the 30 FPS

- In Celosia, even without emulating VU1/GS and with about 71% of the game thread's time in hand-rewritten code, that thread alone took some
  40 ms per frame on the Vita. About 42% of it was waiting for memory (`docs/vita_perf_guide.md`).
- Replacing only the graphics may not be enough: Scarface's logic has to fit too. **Measure this early, on the Vita, with drawing turned off.**
- Our rule forbids rewriting the game's logic by hand. What remains: smaller converted code, the order of the hot functions, PGO, `PLD`, generic
  native routines (copying, maths, sound) and splitting work between cores.
- The Vita has no data prefetch turned on; scattered hot code is expensive. Fewer cache lines are worth more than fewer instructions.

## The `pddi` layer in SLUS_211.11 (tables read from the executable)

| Class | Table | Entries |
|---|---|---|
| `pure3d::ps2Context` | 0x7fd930 | 133 |
| `pure3d::ps2PrimBuffer` | 0x7fdc90 | 17 |
| `pure3d::ps2ExtHardwareSkinning` | 0x7fde70 | 8 |
| `pure3d::ps2SimpleShader` | 0x7fd3b0 | 22 |

- Full list (2,298 classes): `out/wii/rtti_classes.csv`.
- The first entries of the context follow Road Rage's order (BeginFrame 0x635b70 and EndFrame 0x635c00 are guesses
  by position). Further on the order differs: this engine version is newer. **Confirm each entry before using it.**
- 13 materials on both discs: simple, cbvlit, character, vehicle, decal, layered, nightlight, untextured, shadowdecal,
  specular, foam, environment, vertexfade.

## What the Wii disc offers

- Models in ordinary triangle strips and PNG textures, with the same material names; on the PS2 the geometry seems to come in
  VIF/DMA packets. A good reference to check how the PS2 geometry is read.
- Replacing the PS2 data with the Wii data was not tested. The Wii code is not a shortcut.

## Performance lessons to apply

- Split: game / geometry / sending to the GPU / sound and disc, each on its own core (GT4 and Road Rage).
- The cost grows with the number of draws: merge strips and remember the materials and textures already sent.
- Move character deformation to the sending thread or to the GPU.
- Shaders compiled on the console and kept in `ux0:data`.
- Do not trust Vita3K for timing or rounding: measure on a real Vita.

## Replacing `pddi` with native drawing (analysis of 24 December 2026)

Road Rage has the same interface (`include\pddi\pddiRenderContext.h`): matrices, `BeginPrims`, `EndPrims`, `DrawPrimBuffer`, lights, fog,
state stack. That port replaces only what is below it. Here the replacement would be done with hooks on the `ps2*` functions; the game above stays converted.

| Scarface part | What it does today | Replacement | Model in Road Rage |
|---|---|---|---|
| `ps2PrimBuffer` (`0x7fdc90`) | geometry ready in packets for the VU1 | convert **once** to a GPU buffer and keep it | `gfx_mesh_create` |
| `ps2Context` DrawPrimBuffer | builds a DMA chain for each draw | note in the queue: mesh, material, matrix | `gfx_draw_mesh_shared` |
| `ps2Context` BeginPrims/EndPrims | loose vertices: HUD, particles | the frame's circular buffer | `gfx_frame_vertices` |
| `ps2*Shader` (13 materials) | GS registers | one shader per combination, compiled on the Vita and kept | `GfxTevKey`, `.gxp` cache |
| `ps2ExtHardwareSkinning` | bones for the VU1 | NEON on another core, or on the GPU | `SkinRange`, `gfx_defer` |
| `ps2Texture`, `ps2TexCache` | sends textures to the GS at each use | the texture stays in GPU memory | `gfx_texture_create` |
| `ps2ExtInstancing` | repeats objects | repeat the same mesh with another matrix | none |
| `ps2ExtPS2Control`, `ps2ExtFramebufferEffects` | GS registers directly, screen effects | case by case, after the scenery | none |

- The "What it does today" column comes from the class names and the profile; confirm each one by reading the code before replacing it.
- Sending to the GPU in a thread of its own: cores 1 and 2 are free.
- Road Rage runs native code, without conversion: its 60 FPS do NOT indicate what ours will reach.
- **Confirmed in the code:** `00637040` (entry 34, offset 144 in the table) is `DrawPrimBuffer(material, buffer)`: `PrimGroupOptimized::Display`
  (`0068d8c0`) calls it with the material at +56 -> +12 and the buffer at +76; a null material uses the context's default (+1044). `ps2PrimBuffer` keeps
  at +24 the pointer (uncached area, 0x30000000) and at +28 the size of a ready block. Block format: next section.
- The engine here is newer: the order of the entries matches only at the beginning. Names by position are guesses until confirmed.
- Order: (1) record on the PC the calls of one frame of the mansion and confirm the entries; (2) read the format of `ps2PrimBuffer`; (3) draw on the PC
  only the fixed scenery and compare with the exact drawing; (4) take it to GXM; (5) characters, HUD and effects.
- Licence: PolyForm Noncommercial, with credit. No leaked Pure3D source code.

## Format of the Pure3D geometry in the game (read on 24 December 2026, checked by redrawing a frame)

To record: `Play-Ps2rc.ps1 -Extra '--p3d-dump N'` writes `p3d.bin` (game data: it does not leave the PC). To read and redraw: `tools\read_p3d.py`
(the format of each field is in its header). Hooks in `src\scar_p3d.c`.

- **Entries that carry a mesh, all with (context, material, buffer):** `00637ae0` and `00637850` (scenery, in world coordinates),
  `0063b240` (scenery with its own matrix), `00637040` DrawPrimBuffer (objects and characters). `0063b790` repeats the buffer; `0063b850` changes matrices.
- **Block = a VIF1 stream of batches** of up to 72 vertices, triangle strips: texture 2x16 bits, colour 4x8 or 4x5 (`00637850` has two colours and a normal),
  normal 3x8, position 3x16 or 3x8. Position = origin (address 0x11, 0 if missing) + value x scale. Bit 0 of the texture's u = another strip begins.
  Characters: texture in float, 4 bone addresses and 4 weights (4096 = 1).
- **Constants** in the scratchpad (context +928): object-camera +0x40, projection +0x80, world-camera +0xc0, window +0x110, 4 lights +0x140, colours +0x170,
  ambient +0x1b0.
- **One frame of the shoot-out:** 232 calls, 1.78 MB of geometry, 105 thousand vertices (12 thousand of them characters).
- **The geometry is fixed:** between two frames 10 s apart, the 201 blocks present in both (1.78 MB) are equal byte for byte, including those of the
  characters (only the bone matrices change). It can be converted once and stay in GPU memory.
- **Texture:** the material points to a `ps2Texture` (`007fdee0`): size, palette (+0x20), `TEX0` (+0x28) and a ready DMA list (+0x90) with
  all the levels and the palette. Frame of the mansion: 116 textures, all 4 or 8 bits with a palette, from 8x8 to 256x256. Swizzled as in the GS memory.
- **Transparency:** `ALPHA`, `TEST` and `ZBUF` go along with the material. Use: opaque (0x2a), ordinary blending (0x44) and a few others (0x64, 0x68, 0x42, 0xa1);
  alpha test with a cut-off per material. `00637850` has two colours per vertex: the second gives the right picture; the role of the first was not read.
- **Copies of objects:** `00642cb0` sends a list of matrices (each inside a VU1 program of 144 bytes) and `0063b240` draws the mesh once
  per copy. In the frame: 21 lists, 120 copies (chandeliers, vases, railings). On the Vita: same mesh, another matrix.
- **Checked** at two moments (vblanks 1801 and 2401): the room redrawn from this data alone, compared by eye with the
  game's picture at the first. No per-pixel difference count: the camera moves between the two and the characters are missing.
- **Still to read:** the characters' bones, `BeginPrims` (loose), shadows (material `007fd350`), fog, screen effects, interface.

## What the FFXII port did against slowness

- Same situation: the converted logic was the bottleneck. After about two months, heavy fights were still at 70 to 82% of full speed.
- Gains measured there: a better converter in several steps; execution profile in the compiler (PGO), about 5 to 6 points; hot functions rewritten
  in exact native C; native drawing; VIF and GS on cores of their own.
- Did not work there: sound on another core (1 to 2.4 points slower), grouping hot functions, `-Os`, `-O3`.
- The time of the converted code is spread out: no single function solves it. The same shows in our profile.
