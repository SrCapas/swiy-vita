# For developers

(The current path, from the disc to the VPK, is `tools\Montar-Scarface.ps1`; what follows is the history of the project.)

Tools to convert a PS2 game by static recompilation, from a copy you own, and to measure whether the result runs on the PS Vita.
**There are no game files here, and no code generated from them.**

## What each folder holds

| Folder | Contents |
|---|---|
| `tools/` | ELF analysis, Ghidra, conversion settings, building PS2Recomp, measurements |
| `tests/` | Tests of the analysers, of PS2Recomp and of memory access |
| `bench/` | Speed test for the Vita, with a small PS2 program of our own |
| `config/` | Addresses that Ghidra's map does not mark |
| `patches/` | Local changes to PS2Recomp |

These stay on your PC only, outside Git: `input/` (your copy of the game), `out/`, `build/`, `toolchain/` and `third_party/`.

## PS2Recomp

A third-party project (ran-j, GPL-3.0), used at commit `d21b8ac6cdb50e76e9f5417619cc07d5b4b4dac9`:

```
git clone https://github.com/ran-j/PS2Recomp.git third_party/PS2Recomp
git -C third_party/PS2Recomp checkout d21b8ac6cdb50e76e9f5417619cc07d5b4b4dac9
git -C third_party/PS2Recomp apply ../../patches/ps2recomp-local.patch
```

The patch derives from PS2Recomp and follows its licence ([GPL-3.0](../licenses/ps2recomp/LICENSE.md)).

To pick the project up somewhere else, read `ENGINEERING-NOTES.md`.

## Order of use (on the PC, with your copy of the game in `input/ps2`)

1. `tools/Build-PS2Recomp.ps1` and `tests/Test-PS2Recomp.ps1`
2. `tools/Run-Ghidra.ps1`
3. `tools/New-RecompConfig.ps1`, then `ps2_recomp` with `out/ps2/convert/game.toml`
   `tools/Build-Game.ps1 -Convert` builds the whole game on the PC (hours; without `-Convert` it continues where it stopped)
4. `tools/Measure-Vita.ps1` to estimate the size on the Vita
5. `bench/New-BenchElf.ps1` and `bench/Build-Bench.ps1 -Target pc|vita` for the speed test

Scripts, tests and the patch can be edited without that PC. Converting and building the game needs it.
