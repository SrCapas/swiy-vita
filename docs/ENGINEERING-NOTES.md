# Engineering notes

What was learnt about the game and the port, by subject. Condensed in English from the project's work diary, up to version 1.0 (December 2026).
Addresses are those of `SLUS_211.11`, version 1.00. "PC" is the converted game running on a computer; "exact frame" is the picture made there by the simulated PS2 graphics chip.

## Where version 1.0 comes from

- The early builds were tried on the Vita. The state of 1.0, and what was only seen on a PC, is in the [README](../README.md). The options are in `tools/Make-VitaImage.ps1`.
- Subtitles appear at the top of the screen, as the game's own files place them; the PS2 picture simulated on the PC shows the same.
- Core switches through `args.txt`: `--x_NAME N`, for example `--x_dispatch 0` or `--x_gxmparam 16`.

## Rules of the project

- Automatic conversion of your own copy, plus tools and a runtime. No function of the game is rewritten by hand from its code. Nothing of the game's missions, characters, maps or music is rebuilt by hand.
- The game, the ISO, the generated code and the VPK never go to the repository or to anyone else.
- Measure and test before saying that something works. No fake functions that only seem to work.
- No original effect is removed to gain FPS. Every improvement is an option that can be turned off.
- No leaked source code. GPL and AGPL code is not mixed with PS2RC.

## Base and conversion

- **Base: PS2RC**, not PS2Recomp (kept for reference). On the Vita, at 444 MHz, in our own speed test it ran between 2.3 and 12.3 times faster; the code is about 10 MB instead of 45.
- Conversion: 26,903 of 26,910 functions, plus 740 in the six code blocks the game loads from the disc (ids 6 to 11, format MWo3, window at `0x845480`). The 7 refused
  are not game code.
- A table of 455 initialisers is at `00244b60`. The executable carries the names of 2,298 classes.
- `trapset.txt` lists the functions that build a hardware address by themselves. Without it the Vita writes to plain memory. **Other levels may need more**: on the PC
  the `ALIAS` lines name them.
- Memory on the Vita: use `--full-layout` (the pack's default). The core's normal layout leaves out the code range, where the VU0 programs are.
- The game's clock counts work done (loop rounds). Replacing a function changes the game's timing slightly.

### Redoing the conversion by hand

`MONTAR.bat` and `tools/linux/montar.py` do all of this. In short: `ps2rc_extract_overlays.py`, `ps2rc_sigscan_fast.py`, `ps2rc_translate.py --seeds`, `ps2rc_functions.py`,
`ps2rc_hooks.py` and `ps2rc_translate.py --pack`, with `PS2RC_WORK` and `PS2RC_DISC` set.

### Building on Linux

- `tools/linux/montar.py` follows `MONTAR.bat`, and `tools/linux/build.py` follows `Build-Ps2rc.ps1`. The Windows scripts are the reference for versions, hashes and options;
  `tests/linux/run_tests.py` tells if a compiler option is missing.
- `tools/linux/perfil.py` measures the speed settings with the game running (order of the functions, branches, functions to inline) in three scenes. If a scene fails,
  no VPK is made. On Windows, a fresh folder builds **without** these settings.

## Drawing

The game's engine is Pure3D and its drawing goes through the classes `pure3d::ps2*`. The hooks are in `src/scar_p3d.c`, the collection in `src/scar_draw.c` and the GXM side in
`src/scar_draw_gxm.c`. Formats of meshes and textures: `REFERENCES.md`.

- **Characters:** up to 4 bones per vertex, 24 matrices per draw. Weights: w0; w1 = w0·q1; w2 = w0·q2; w3 = w2·q3 (q / 4096).
- **Points (type 6: fire, smoke, blood):** red, green and blue are the low bytes of x, y and z, times the material's colour; alpha is the low byte / 2.
- **Plates (type 5: glows, flames):** 18 lines in common, then 18 each. Mode 3D3 faces the screen, 3F3 stands still, 41F and 492 turn on their vertical axis, 447 on the horizontal one.
  The line's third size says how far the plate comes forward, only in mode 3D3.
- **Clothes:** a texture holds up to 3 palettes; the material's TEX0 says which. **Night:** plain colours are multiplied by the colour sent at 0x13.
- **Meshes with colour and normal:** `night + (day × light / 255 − night) × mix`; the mix comes from the constants (0x108).
- **Cars:** a function of their own (`0063a530`) with several parts per call. The texture scale is the second one of the batch and the normal is 1/127. The light colours must be
  written for each material (`0x63C290`).
- **Ground with two textures** (`LayeredShader` 0x7FD280, `LightmapShader` 0x801880): the block carries coordinates for both; the second is another mesh.
- **Blood on clothes:** 3rd pass of `CharacterShader`. Where a bullet hit, the game puts 1 in the fourth number of the bone's matrix: 3rd row back, 4th row front.
- **Shadows of people, cars and things:** the game sends the volume. The PS2 counts faces in a 16-bit buffer, **behind** the scenery; here the stencil counts, on the depth test that
  fails. Where the count is not 0 the picture is multiplied by 1 − alpha, and that alpha says how much of the light comes from light 0. Before the sheet the PS2 replaces alpha 0
  and alpha ≥ 128 by 20.
- **Sky:** the game hides the clouds of other weathers with alpha 0 in the material.
- **Sea** (`ps2OceanRenderer`, `006c7910`): 16 waves, reflection of the sky and foam, computed on the GPU. `sea_point` is the same sum in C, for the PC.
- **Water near the city** is an ordinary mesh with huge triangles. The PS2 blends vertex colours in a straight line on the screen, without perspective; `even_colours` splits them to match.
- **Title screen glow:** the PS2 adds the sun's halo in proportion to the visible part of a square. On the Vita the GPU counts the points (`sceGxmSetVisibilityBuffer`).
- **Rage** (`scar_draw_rage`, function `0x657780`): two GXM scenes, only while it is on.
- **Screen items:** map, health, weapon and money go to the corners of 16:9; on full screens (large map, trip) nothing moves. `--native-hud 0` turns this off.
- **Skipping the PS2 chain** (`--native-skip 1`): what nothing reads any more is not built or sent. `--native-skip 2` runs the old code and compares: 874,821 draws, 0 wrong states.
  Do not skip `0063b850`: `0064f350` then loops for ever.

## Bugs found, and their causes

- **"Save failed!" and nothing to load:** the game asks how many files there are (`sceMcGetDir` with a maximum of −1) and the core always answered 0 (`z_card_count.json`).
  Old saves were left half done and are finished when the card is opened (`z_card_old_saves.json`). **Do not delete the Vita's `saves` folder.**
- **Stuck on the large blue map** (phone with L2, BUSINESS, ✕): the panel that reads the buttons waits for two files that arrive in the same frame here, and never asks again
  (`src/scar_business.c`). Proved on the PC and confirmed on the Vita: the map closes normally.
- **Crash at the end of cutscenes:** the compiler's helper for calls through a member pointer (`006e97d0`) lost the caller's registers and damaged objects made by scripts
  (`src/scar_member.c`).
- **Slow access to hardware registers:** the core's `n_alarm_pending` never went back to 0 (`alarms.json`).
- **Map jumping, yellow street, blue holes, sticking scenery:** each was a state of the PS2 chip that had not been read (clipping, depth clear, second round of a material, camera of the
  previous frame). See `TEXTURES.md`.

## Sound, video, controls

- **Sound:** PS2RC's mixer on another core. The queue follows the real delay of the frames (`audio.json`): 177 to 107 ms in the city, simulated.
- **Videos** (`src/scar_rmv.c`, `src/scar_movie.c`): each picture of a `.rmv` is a whole MPEG-2 intra picture, decoded on core 2. All 14,067 pictures of the 7 videos decode.
- **Subtitles:** the US disc has them turned off (byte `0x8096B0`); `--subtitles 1` turns them on.
- **Vita in place of the DualShock 2:** `tools/make_vita_look.py` draws the pictures and changes the names in the texts; `src/scar_look.c` puts them over what is read from the disc.
  The disc is not changed. `--vita-look 0` goes back to the original.
- **Gyro** (`src/scar_gyro.c`), off by default; `--gyro-invert 1|2|3` and `--gyro-speed N`.
- One folder on the card: `ux0:data/scarfacewiy` (data, `logs`, `saves`).

## Fixed after the first tests on the Vita

- **MUSIC stopped the game with code 3.** `ps2rc_functions.py` listed the overlays' exact functions under `ov10.bin` and the translator looks for `overlays/ov10.bin`. Six functions
  were translated with the usual calling convention while their callers read every register back. `tools/check_exact_calls.py` now checks every conversion. The defect is in the
  converted code, so the game has to be converted again; the build does it by itself.
- **Bands in car shadows.** The PS2 puts the picture's alpha away, draws some marks in it and gives it back. We left the marks there.
- **Black sunshades and leaves.** The PS2 marks them as "whole" (FBA register) and lets shadows take only the least from them. See `ScarItem.full`.
- **Strength of the shadows** follows the hour, as on the PS2, instead of a fixed number.
- **Things drawn many times** (boxes, cones, bins) used the light of whatever was drawn before them.
- **The tiger and tall grass.** What the alpha test refuses, the PS2 still paints, without depth. Leaves and grass nearer than 20 m now go in two draws (`--native-soft N`).
- **Pale stains on the asphalt** did not get the night's colour. **Grey water**: widescreen also stretched the sky that the sea mirrors.
- **Known and not fixed:** the PS2 mixes vertex colours without perspective, so floors of large triangles are darker there near the camera; the greenish reflection of the hotel's windows.

## Testing

- **City on the PC in seconds:** build with `-Defines SCAR_TEST_SCRIPT`; `SCAR_SCRIPT=file` with lines "blank command" runs in the game's own console. `!shot` records the scene, and
  `tools/room_view.c` draws the recorded `scene.bin` in 0.3 s. `TOD_Advance();` moves to the next time of day.
- **Exact picture:** `--gfx-from N` turns on the simulated chip from vblank N. `SCAR_PIXEL=x,y` tells who changes a point.
- **`tests/draw/test_gxm.sh`** compiles `scar_draw_gxm.c` on Linux with a fake sceGxm and checks the shadow stencil. The PC draws by another path and does not catch GXM state errors.
- `tests/memcard/run_tests.py` checks saving and loading without the game. `tests/linux/run_tests.py` checks the Linux build.
- **A perfect picture on the PC does not prove the Vita.** Compare `shot-*-gpu*.bmp`, the image the GPU made, with the `scene.bin` of the same number.
- Do not trust Vita3K for timing or rounding.
- What the log says: `SPEED` (time per frame and place), `DRAW time`, `DRAW now` (memory, lost draws), `DRAW now, GPU` (refused draws), `memcard:`, `BUSINESS:`, `HOLD:`.

## Hardware notes

- `tests/vita-memory`: 64 KB or 1 MB alignment changes nothing; reading in order costs 45 cycles, 29 with `PLD`; video memory 185.
- The Vita's processor does not read ahead by itself. Fewer cache lines are worth more than fewer instructions.
- VitaSDK snapshot: the variant whose name carries `22-18-32` is softfp and does not link with zlib, vitaShaRK and SceShaccCgExt.

## Still missing

Reflections and dirt on car paint (2nd to 4th pass), the background blur and film grain of the PS2, the open bugs listed in the README, and a tour of the islands, mission interiors and later missions.
