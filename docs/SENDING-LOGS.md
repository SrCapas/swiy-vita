# How to send the log of a bug

The game writes a text file every time it is opened. It shows where and why something failed.

## 1. Get the file

1. **Close the game first** (PS button, then drag its page away), so that the file is complete.
2. Open **VitaShell** and press SELECT with the USB cable connected to the PC (or use its FTP).
3. On the PC, open the folder `data/scarfacewiy/logs/` of the card (`ux0:data/scarfacewiy/logs/` on the Vita).
4. Copy the newest `.log`. Its name is the date and time the game was opened: `1225-160329.log` is 25 December, 16:03:29.
   If you opened the game again after the bug, the right file is the one from the session in which it happened.

## 2. Send it

Open an *issue* in this repository, drag the `.log` into the text box and tell us:

- where in the game you were and what you pressed just before;
- what appeared and what you expected to see;
- whether it always happens;
- the version of the VPK, if you know it. A photo of the screen helps a lot.

> [!WARNING]
> **Send only the `.log`.** The `shot-*` and `fatal-*` files in the same folder contain pieces of the game and must not go on the internet.
> Neither must the ISO, the `scarfacewiy` folder or the VPK.

## Stuck screen or wrong picture: technical photo

With the bug **on the screen**, press **L + R + SELECT** and wait a few seconds. The game writes three `shot-*` files to `logs/` (about 40 MB) with the
scene and the memory of that moment. They are for whoever builds the game to look at **on their own PC**, never to publish. Up to 12 photos per session.

Then say in the *issue* that you took the photo, and send only the `.log`.

## A saved game that does not appear

Saved games are in `ux0:data/scarfacewiy/saves/`. **Do not delete that folder**: copy it to the PC before any test.
In the `.log`, the lines that begin with `memcard:` say what was read and written.
