# Why the visual bugs cluster around textures

Analysis of 26 December 2026. "PC" means the whole game running on a computer, without the Vita's GPU.

## The general reason

The game runs the original PS2 code, so whatever is a rule of the game comes out right. The drawing does not: we redo it. We read what the game would send to
the PS2's graphics chips, work out what it means and send something else to the Vita's GPU. To gain speed, we also skip parts of the game's code that prepare the
drawing. Those two places cause the visual bugs and almost nothing else does. A "wrong texture" on the device is almost never the image itself: it is
light, state, clipping or something dropped.

## Proved and fixed

1. **Cars lit with another object's light, flickering.** The light colours are written by the material (`0x6d14a0` calls `0x63c290(context, 0x835c80)`). The short
   cut for cars skipped that; one frame in 16 went the game's way and came out right. Before: 2,274 to 3,682 of 6,000 cars with a wrong colour. After: 0 in 18,000.
2. **Sides of the picture that vanish and come back** (`--native-wide 1`). The game only prepares what fits a 4:3 screen, and we show 16:9. The game's own
   widescreen mode (`0x4f2420`) prepares the rest. Cost on the street: about 5% of CPU on the PC, 3.4% in our model of the Vita.
3. **Black sky, shadows coming and going, blurred textures.** Reproduced on the PC from a capture made on a Vita:
   - shadow volumes were counted in front of the scenery and the PS2 counts them behind it, so light and dark swapped when the camera was inside a building's shadow;
   - the first black sheet left alpha 1 where the PS2 has 0, and the shadow sheet took light from the sky and the tree tops;
   - smaller texture sizes were used too early: the PS2 hardly uses them (`--native-sharp 8` delays them).

## Ruled out by test

| Suspect | Test |
|---|---|
| Texture conversion on ARM (NEON, smaller sizes) | `test_sizes`, `test_draw`, `test_chain` and `test_room` in `qemu-arm`: equal |
| Scenery short cut (`00637ae0`, `00637850`, `0063b240`) with old light | 800 thousand calls: they do not change the constants |
| Sky cut by distance | greatest depth 0.99999, inside the limit |
| A texture or mesh format nobody handled | a tour of 106 places: 0 lost, 0 unknown |
| The whole screen red next to a car's tail light | the same in the exact PS2 frame |

## Old fixes, grouped by cause

| Cause | Examples | Came back? |
|---|---|---|
| A short cut that skips game code and uses old state | yellow street, wrong camera on the first meshes, car lights | **Yes, three times** |
| A material or mesh read wrongly | white ground, cars without detail, second ground texture, clouds, clothes, night colour | One material at a time |
| GPU state that the PC does not show | shadows as black wedges, tree leaves | Yes |
| Memory or cache | white textures while driving, a mesh kept empty | Yes |
| 4:3 screen against 16:9 | broken texts, map arrow and icons, the sides | **Yes, each piece was patched separately** |

Rule for the first one: **every new short cut must run both ways in the same frame and compare all the constants (0x000 to 0x1DC) and the state**, not only the picture.

## Finding bugs without playing to the end

`tools/graficos/passeio.py andar` takes Tony by himself to places read from the game's memory, takes a photo in each and counts what was not recognised.
`passeio.py olhar` lists what changes texture, light or state, or vanishes for a few frames. 106 places, in 4 processes, take about 2 minutes.
A finding is only a bug after comparison with the exact PS2 frame (`--gfx-from N`). Limits: it covers the main city, not the islands, mission interiors or
cutscenes, and it cannot see an error that exists only on the Vita's GPU, which depends on photos from the device.

## Textures and shaders on the Vita, from public sources

- The GPU reads textures with a 256-colour palette directly: that is the PS2's format, with no conversion to full colour. Lines of a linear texture are aligned to 8
  points, in the smaller sizes too ([vitaGL](https://github.com/Rinnegatamante/vitaGL), `gpu_utils.c`). Our drawing follows both rules.
- The size of the geometry memory is chosen when GXM starts (`parameterBufferSize`, [vita-headers](https://github.com/vitasdk/vita-headers), `gxm.h`). It is 48 MB here.
- The GPU paints in tiles. What happens when that memory fills up is described for Apple's GPU, a relative of the PowerVR
  ([Asahi, part 5](https://alyssarosenzweig.ca/blog/asahi-gpu-part-5.html)). That is a hint, not proof for the Vita.
