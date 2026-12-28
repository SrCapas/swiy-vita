<h1 align="center">SWIY Vita</h1>

<p align="center"><b>Fan-made native PS Vita port of <i>Scarface: The World Is Yours</i> (PS2), made by static recompilation.</b><br>
You bring your disc; your PC converts the game and builds the VPK.<br>
Not affiliated with or endorsed by the rights holders. No game files included: you need your own copy.</p>

<p align="center">
<img alt="version" src="https://img.shields.io/badge/version-1.0-blue">
<img alt="platform" src="https://img.shields.io/badge/platform-PS%20Vita%20%7C%20PSTV-blue">
<img alt="stage" src="https://img.shields.io/badge/stage-playable-yellow">
<img alt="game data" src="https://img.shields.io/badge/game%20data-not%20included-red">
</p>

> [!NOTE]
> **Version 1.0 runs on a real PS Vita** (one test of about 12 minutes on 28 December 2026: menus, the mansion mission, driving and the city).
> **Frame rate in that test**, at 444 MHz with the CapUnlocker plugin: 30 FPS in most of the mansion, about 28 in busy streets, with short drops in shoot-outs and while a place loads.
> That test showed the picture flickering for one frame now and then. The cause was found and fixed afterwards; with the fix, two more sessions were played on the Vita. In one of them the game closed by itself, see [Known bugs](#known-bugs).
> Nobody has played the whole story on a Vita yet, so later missions may have bugs.

> [!IMPORTANT]
> **There are no game files, no converted game code and no ready-made VPK here,** and there never will be. You need **your own PS2 disc**
> (US version 1.00, `SLUS-21111`). What the build produces is yours and stays on your PC: do not pass it on.

## Status

As of 28 December 2026. A ✅ comes from tests on one real PS Vita (444 MHz), with 1.0 or with the test builds before it.
✅ seen working on the Vita · 🟡 works in part, or not confirmed on the Vita yet · 💻 checked on a PC only, **never ran on a Vita** · ❌ known bug

| Part | Status |
|---|---|
| Boot, menus, cutscenes, first mission (mansion) | ✅ |
| Open world (Miami) | ✅ playable, about 28 FPS in busy streets with CapUnlocker |
| Frame rate | 🟡 30 in most of the mansion, about 28 in busy streets, see below |
| Music, speech and sound effects | ✅ |
| Native GPU drawing (GXM), 960×544 widescreen | ✅ |
| World textures, characters, cars | 🟡 almost everything right on the Vita; see the known bugs below |
| MUSIC menu of the phone, which stopped the game with code 3 | 💻 fixed, checked on a PC only |
| Black sunshades at the pool, trees and stains on the ground that lost pieces | ✅ fixed, not seen again on the Vita with 1.0 |
| Giant shadow on the mansion's stairs, countdown that vanished with Rage on, "The Road to Sosa" title out of place | ✅ fixed, not seen again on the Vita with 1.0 |
| Large map's legend (START) | 🟡 checked on a PC only |
| Blood on clothes | ✅ |
| Character, car and building shadows | 🟡 mostly right on the Vita |
| Shadow fixes: bands inside car shadows (a texture that jumped across the screen), stains on walls, boxes and bins lit from the wrong side | ✅ fixed, not seen again on the Vita with 1.0 |
| Rage mode effect, sea and water | ✅ |
| Reflections on car paint | ❌ not there yet |
| Minimap, health, weapon and money in the corners | ✅ |
| Saving and loading, with the original PS2 screens | ✅ |
| Large map | ✅ opens and closes normally |
| Subtitles (the game's own, in English) | ✅ at the top of the screen, where the original game puts them |
| Opening videos | ✅ |
| Vita buttons and pictures instead of the DualShock 2 in tutorials and messages | ✅ |
| Optional gyro aiming, 5 sensitivity levels | ✅ |
| Missions after the first one, islands, whole story | 🟡 not tested |
| People and cars on the street | ✅ full with the extra-core plugin; 💻 thinner without it or overclocking, checked on a PC only, see below |

### Known bugs

- **Rare crash (we know about it and are working on it):** in one session the game closed by itself during a fight with Rage on, after the mission with the tiger, with exit code 3. It did not happen again when the same version was played a second time, and it has not been reproduced on a PC yet; the cause is not known. Save often. If it happens to you, please open an issue with the `.log` from `ux0:data/scarfacewiy/logs/`.
- When you leave the combat training tutorial, "Yes" and "No" are drawn outside their box.
- The reflection in the hotel's windows is darker than on the PS2.
- Below 30 FPS the game runs in slow motion: its clock follows the frames.

### Street density and plugins

**The game runs without any plugin.** CapUnlocker is optional, but recommended for a steadier frame rate: it opens the Vita's fourth core, and the game uses it by itself when it is there. Without it, this version was not measured.

What the game finds on your Vita also decides how full the street is:

| Your Vita | People and cars |
|---|---|
| No plugin, 444 MHz | fewer when the game gets heavy, back to normal when it can; never less than half |
| Fourth-core plugin (CapUnlocker) or overclocking (above 470 MHz) | as full as on the PS2 |

Mission characters, enemies and the police are never cut. To choose by yourself, change the options in `tools/Make-VitaImage.ps1` before you build: `--street 0` keeps the street always full, `--street 1` to `4` always thins it by a fixed step, and `--core4 0` leaves the fourth core alone. The thinner street has only been tried on a PC so far.

### Speed

Version 1.0 on a real PS Vita, 444 MHz, with CapUnlocker (28 December 2026, one session of 700 seconds of play):

| | Result |
|---|---|
| Whole session, loading included | 28.1 FPS on average |
| Middle frame of the session | 33.3 ms (30 FPS) |
| Mansion | 30 FPS most of the time; 5-second stretches down to about 22 in shoot-outs |
| Busy streets | about 28 FPS; 5-second stretches down to about 27 |
| While a new place loads | drops well below that for a moment |

The goal is a solid 30 FPS at 444 MHz. It is not reached yet. The one thing that changes for it is how many people and cars are on the street; no effect of the original is removed. What takes the time and what is planned: [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md).

## What you need

**On the PC**
- 64-bit Windows 10 or 11, about 20 GB free and 8 GB of memory (16 is better). Linux also works, see below.
- The image (`.iso`) of your PS2 disc, US version 1.00. Any other version is refused at the start.

**On the Vita**
- HENkaku or Ensō, and VitaShell.
- `libshacccg.suprx`, Sony's shader compiler ([ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D) installs it).
- 4 GB free on `ux0:`.

## Building

The build tool's messages and the comments in part of the code are still in Portuguese.

1. Download this repository (**Code → Download ZIP**) and unpack it to a short path without accents, such as `C:\swiy-vita`.
2. **Drag your `.iso` onto `MONTAR.bat`.**
3. Wait. The first time, it downloads the tools from their official addresses (about 200 MB, checked by SHA-256), reads the disc, converts and compiles.
   It takes from half an hour to a few hours, depending on the PC. If it stops, run it again: it continues where it was.
4. The result is in `out\vita-pronto`, with a `LEIA-ME.txt` (instructions, in Portuguese).

**On Linux:** `python3 tools/linux/montar.py --iso /path/game.iso` does the same. It needs x86-64, Python 3.11+, gcc, make, curl and zlib (`zlib1g-dev`).
The builds tested on the Vita were made this way.

### Your own name and pictures

The VPK comes out as **SWIY Vita**, with the pictures of this project. If you want another name or other pictures on your own Vita, put them in the `custom` folder
before you build: `name.txt` for the name and `cover.png` for the pictures. The details are in [`custom/README.md`](custom/README.md).

## Installing on the Vita

1. In VitaShell, copy the `scarfacewiy` folder (inside `COPIAR PARA ux0 data`) to `ux0:data/`.
2. Copy `scarface.vpk` to `ux0:` and install it.
3. Open it. It starts as on the PS2: videos (START or ✕ skips), title screen, and from there on it is up to you.

## Controls

| Vita | PS2 |
|---|---|
| ✕ ○ □ △, d-pad, START, SELECT | the same |
| L / R | L1 / R1 |
| Front touch, left edge: top / bottom | L2 / L3 |
| Front touch, right edge: top / bottom | R2 / R3 |
| Analog sticks | the same |
| L + R + d-pad up | turns gyro aiming on (off by default, starts at level 3); again: more sensitive, up to level 5 |
| L + R + d-pad down | with gyro on: less sensitive; below level 1 it turns off |
| L + R + SELECT | takes a technical photo, to show a bug |

## Found a bug?

Open an *issue* saying what happened and where in the game, with the `.log` files from `ux0:data/scarfacewiy/logs/`.
Step by step: [how to send a log](docs/SENDING-LOGS.md).
**Do not send** `shot-*`, `fatal-*`, the ISO or the `scarfacewiy` folder: they contain pieces of the game.

## How it works

```
your disc → converter (PS2RC): PS2 code becomes C → Vita compiler → VPK
                      + this repository's runtime: GXM drawing, sound, controls, disc
```

No function of the game is rewritten by hand from its code: everything comes from your own copy. Some heavy functions (mostly maths) have a version of ours in `src/clean_math.c`, written only from descriptions in plain words, by an author who never saw the game's code. The glue that connects them, `src/scar_clean.c`, was written by someone who knows the converted code. The descriptions are in [`docs/clean`](docs/clean/README.md), and `--clean 0` goes back to the converted functions.
The PS2 program is translated to C on your PC and compiled for the Vita's processor; it is not an emulator. The game's graphics engine (Pure3D) is
intercepted and each mesh is drawn directly on the GPU.

| Document | About |
|---|---|
| [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) | folders, tools, order of use |
| [`docs/ENGINEERING-NOTES.md`](docs/ENGINEERING-NOTES.md) | what was learnt about the game and the port |
| [`docs/PERFORMANCE.md`](docs/PERFORMANCE.md) | measurements, bottlenecks, plan |
| [`docs/TEXTURES.md`](docs/TEXTURES.md) | why the visual bugs happen and how to find them |
| [`REFERENCES.md`](REFERENCES.md) | other ports studied, and the format of the game's geometry |

## Credits

```
Based on PS2RC by SandstoneDev
https://github.com/SandstoneDev/PS2RC
Community: https://discord.gg/wV8x46ZTDu
```

- **SandstoneDev** — [PS2RC](https://github.com/SandstoneDev/PS2RC), the recompiler and the runtime.
- **Handsome-B** — the PS2RC tree for the Vita and the FINAL FANTASY XII port, where many of the ideas came from.
- **Rinnegatamante** and the authors of **vitaShaRK**, **VitaSDK** and **taiHEN**.
- Other ports studied are listed in [`REFERENCES.md`](REFERENCES.md).

## Licence and notices

PS2RC's code and the changes to it follow the [PS2RC licence](licenses/ps2rc/LICENSE) (free of charge, with credit, no game data;
[notices](licenses/ps2rc/NOTICE.md)). `patches/` derives from PS2Recomp ([GPL-3.0](licenses/ps2recomp/LICENSE.md)).

A non-profit fan project, not affiliated with Sony, Universal, Activision or any holder of rights in the game.
The game's name and the trademarks mentioned belong to their owners.
The images in `capa/` were made for this project with AI tools; they are not the game's official cover art.
