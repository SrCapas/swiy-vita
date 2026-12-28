# Your own pictures and name

The VPK comes out as **SWIY Vita**, with the pictures in `capa/`. To change that, put your files in this folder before you run `MONTAR.bat` (or `montar.py`).
All of them are optional, and what is missing stays as it is.

| File | What it changes |
|---|---|
| `name.txt` | the name under the bubble: one line, up to 50 characters, no accents, quotes or backslashes |
| `cover.png` | one picture for everything: icon, background, button and opening screen |
| `icon0.png` | the bubble (128 x 128; the Vita cuts it round) |
| `pic0.png` | the screen shown while the game opens (960 x 544) |
| `bg.png` | the background of the page with the start button (840 x 500) |
| `startup.png` | the start button, in the middle of that page (280 x 158) |

- Only PNG. Any size up to 8192 x 8192 works: the build cuts the middle to the right shape, resizes it and reduces it to the 256 colours the Vita takes.
- `icon0.png`, `pic0.png`, `bg.png` and `startup.png` win over `cover.png`.
- Already built the game? Run the build again: it only redoes the VPK. Then install it over the old one; your saves are not touched.
- What you put here stays on your PC: git ignores it. If you use somebody else's pictures, keep the VPK to yourself, as you must anyway.
