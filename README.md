# Phantom Vita

<p align="center"><img src="art/phantom_vita_logo.png" alt="Phantom Vita: an hourglass over the sea, and a ship" width="320"></p>

An unofficial PlayStation Vita port of *The Legend of Zelda: Phantom Hourglass* (Nintendo DS), built on top of
[phantom-tracks](https://github.com/dguillot-gh/phantom-tracks), the native PC and Android port.

**Status: alpha.** It has been played up to the second temple without much trouble. Further on it has not been
played yet: expect faults, and keep the game's own saves backed up.

> **No game code or data is included, and none can be downloaded here.** You build the port on your own PC from your
> own dump of the cartridge, with the builder below. What it makes (`phantom.vpk`) contains the game: it is for you
> alone, please do not share it, and please do not ask for ROMs.

## What you need

- A PS Vita (or PS TV) with HENkaku/Ensō and [VitaShell](https://github.com/TheOfficialFloW/VitaShell).
- Recommended: `libshacccg.suprx` in `ur0:data/`, the shader compiler many Vita ports use. The port compiles its
  shaders on the console the first time it runs, and it has only been tried with this installed. It is extracted on
  the console with [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D) (see its page for how).
- Your own dump of *Phantom Hourglass*, **USA** release, unpatched (`.nds`, or a `.zip` holding it). Other releases and
  patched ROMs are refused for now.
- A Windows or Linux PC (64-bit). About 1 GB of free disk space.

## Making phantom.vpk with the builder

1. Download the builder for your system from the
   [Releases page](https://github.com/trampitax/phantom-vita/releases) and **extract the whole .zip** to a folder (for example
   your Desktop). On Windows, do not run it from inside the .zip.
2. Open `Phantom Vita Builder.bat` (Windows) or `phantom-vita-builder.sh` (Linux, needs Python 3.8 or newer).
   A page opens in your browser; keep the window that opened with it while you use it.
3. Drop your ROM on the page. It checks that it is the supported release.
4. Press **Make phantom.vpk**. The game is translated to C and compiled for the Vita on your PC: this takes about
   40-60 minutes on an 8-core PC, longer with fewer cores. You can keep using the PC meanwhile; if you stop it, it
   goes on where it was.
5. Copy `phantom.vpk` to the Vita (by USB or FTP with VitaShell) and install it with VitaShell.
6. Copy your ROM to `ux0:data/phantom-vita/rom.nds` (the game reads its data from there).

Nothing is sent anywhere: the page is served by the builder on your own PC only (`127.0.0.1`). Everything made from
the ROM is deleted when the build ends; only `phantom.vpk` is kept.

From the command line: `python -m phantom_builder build ROM` (see `builder/phantom_builder/__main__.py`).

## Playing

The controls, the options and the save states are in [docs/CONTROLS.md](docs/CONTROLS.md). In short: Link with the
stick and the buttons or by touch, items held ready with L or R and aimed with the right stick, the ship's cannon with
R; the options from the pause menu (Start, then Select). The game's own saving works as on the DS; three save states come on top of it. Saves and states are in
`ux0:data/phantom-vita/play/`.

What it has besides the DS game: a wide picture (more of the world to the sides), the 3D at twice the DS's resolution,
four screen layouts, the map in a corner, save states, and the time played.

### Speed

The FPS counter shows the game's speed (60 = full speed, the DS's 59.8 refreshes a second), not how many new
pictures it draws: like on the DS, the game itself draws new 3D in some of them only. On land it runs at or near full
speed; on the open sea at about 90% of it.

### Known faults

- Aiming items with the right stick misbehaves at times; touch aiming works.
- Places after the second temple have not been played on the Vita yet.
- After an update the LiveArea may keep showing the old picture: delete the bubble and install again (saves are kept).
- Sending the package to the Vita over Wi-Fi from the builder's page is not ready yet (shown greyed out).

Report faults in the Issues, with the report the game writes when you leave it with Start + Select held two seconds
(the newest `bench-NN-result.txt` and `bench-NN-log.txt` in `ux0:data/phantom-vita/`).

## How it works

phantom-tracks **statically recompiles** the game's ARM9 code to C (it is not a decompilation): each of the game's
functions becomes a C function, compiled ahead of time for the target instead of emulated. The rest of the DS (the
ARM7, sound, 2D/3D, DMA, timers) comes from [melonDS](https://github.com/melonDS-emu/melonDS).

This repository keeps phantom-tracks as an **unmodified** submodule in `upstream/phantom-tracks` and adds what the
Vita needs on top of it:

- a VitaSDK build that links the recompiled game statically, with the recompiled C rewritten to run faster on the
  Vita's CPU (`tools/arm9_opt.py`), and the ARM7's own program translated to C as well (`tools/arm7_gen.py`);
- the DS's 2D and 3D drawn by the Vita's GPU (vitaGL), with the geometry and the sound on threads of their own;
- the Vita front end: both screens, touch, buttons and sticks, the options, save states, the LiveArea;
- the builder (`builder/`), which finishes the program on the player's PC from their ROM: everything of ours is
  shipped already compiled (`tools/make_kit.py`), and only what is made from the ROM is compiled there.

The plan, the measurements and the faults met on the way are in [docs/PLAN.md](docs/PLAN.md).

## Building from source

See [docs/BUILDING.md](docs/BUILDING.md).

## Credits

- [phantom-tracks](https://github.com/dguillot-gh/phantom-tracks) by dguillot-gh and its contributors: the
  recompiled game, its runtime and its improvements, which this port is built on. phantom-tracks itself comes from
  [FFCCEOT-Recomp](https://github.com/JonathanDC64/FFCCEOT-Recomp) by JonathanDC64.
- [melonDS](https://github.com/melonDS-emu/melonDS): the rest of the DS.
- [zeldaret/ph](https://github.com/zeldaret/ph), the Phantom Hourglass decompilation project: the functions' bounds
  and names.
- [vitaGL](https://github.com/Rinnegatamante/vitaGL), vitaShaRK and math-neon by Rinnegatamante, SceShaccCgExt by
  bythos14, and [VitaSDK](https://vitasdk.org).
- [DSVita](https://github.com/Grarak/DSVita) by Grarak, and [eidos](https://github.com/Project-Holon/eidos) by
  Project Holon: their Vita work showed the way in several
  places (named in the code where it did).

The third-party code and its licences are listed in [NOTICE.md](NOTICE.md).

Programmed with a great deal of help from AI.

## Licence

GPL-3.0 ([LICENSE](LICENSE)), the same as phantom-tracks and melonDS.

*The Legend of Zelda: Phantom Hourglass* is © Nintendo. This project is not affiliated with or endorsed by Nintendo.
