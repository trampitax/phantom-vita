<p align="center"><img src="art/phantom_vita_banner.png" alt="Phantom Vita: an hourglass over the sea, and a ship" width="100%"></p>

# Phantom Vita

An unofficial PlayStation Vita port of *The Legend of Zelda: Phantom Hourglass* (Nintendo DS), built on top of
[phantom-tracks](https://github.com/dguillot-gh/phantom-tracks), the native PC and Android port.

**Status: alpha.** It has been played up to the second temple without much trouble. Further on it has not been
played yet: expect faults, and keep the game's own saves backed up.

> **No game code or data is included, and none can be downloaded here.** You build the port on your own PC from your
> own dump of the cartridge, with the builder below. What it makes (`phantom.vpk`) contains the game: it is for you
> alone, please do not share it, and please do not ask for ROMs.

## Making phantom.vpk, step by step

### What you need

- **A PS Vita or PS TV** with HENkaku/Ensō and [VitaShell](https://github.com/TheOfficialFloW/VitaShell).
- **Your own dump of the game**: *Phantom Hourglass*, **USA** release, unpatched (the `.nds` file, or a `.zip` holding
  it). Other releases and patched ROMs are refused for now.
- **A 64-bit Windows or Linux PC**, with about 1 GB of free disk space.
- Recommended on the Vita: `libshacccg.suprx` in `ur0:data/`, the shader compiler many Vita ports use. The port
  compiles its shaders on the console the first time it runs, and it has only been tried with it installed. It is
  extracted on the console with [ShaRKBR33D](https://github.com/Rinnegatamante/ShaRKBR33D) (see its page for how).

### What to download

**Only the builder**, from the [Releases page](https://github.com/trampitax/phantom-vita/releases):

| Your PC | Download |
|---|---|
| Windows 10 or 11 | `PhantomVita-Builder-Windows.zip` |
| Linux | `PhantomVita-Builder-Linux.tar.gz` |

Everything it needs is inside: the compiler for the Vita (VitaSDK's toolchain), the game's recompiler, and on Windows
Python. **You do not need to install VitaSDK, Python, a compiler or anything else.** (On Linux it uses the system's
`python3`, which nearly every distribution has.)

### On the PC

1. **Extract the whole download** to a folder of your own, for example your Desktop. On Windows: right-click the
   .zip, *Extract All...*. Do not open it from inside the .zip: it will tell you to extract it first.
2. **Open the builder:** `Phantom Vita Builder.bat` on Windows (double-click it), `phantom-vita-builder.sh` on Linux.
   A black window opens, and your browser opens the builder's page. **Leave the black window open** until you are
   done: closing it closes the builder.
   (If Windows shows "Windows protected your PC", choose *More info*, then *Run anyway*.)
3. **Give it your ROM:** drag the `.nds` (or `.zip`) onto the page, or click and choose it. The page says whether it
   is the right one.
4. **Press "Make phantom.vpk"** and wait. The game is translated to C and compiled for the Vita, on your PC: about
   40-60 minutes on an 8-core PC, more with fewer cores. You can use the PC meanwhile. If you stop it or close it,
   pressing the button again goes on where it was.
5. When it is done, **"Open the folder"** shows `phantom.vpk`, in the builder's folder.

### On the Vita

6. **Copy `phantom.vpk` to the Vita**, for example to `ux0:downloads/`, with VitaShell's USB or FTP connection (for
   FTP, press SELECT in VitaShell: it shows the address to type in your PC's file manager or FTP program).
7. **Install it:** in VitaShell, go to the file, press Cross, and confirm.
8. **Copy your ROM** to `ux0:data/phantom-vita/` (make the `phantom-vita` folder if it is not there) and name it
   **`rom.nds`**. The game reads its data from it, every time it starts.
9. **Start Phantom Vita** from its bubble. The first start takes a little longer.

Nothing is sent anywhere: the page is served by the builder on your own PC only (`127.0.0.1`). Everything made from
the ROM is deleted when the build ends; only `phantom.vpk` is kept.

### If something goes wrong

- **"This is not a known dump" or "only the USA release"**: the builder checks the ROM's contents. It needs the
  unpatched USA release; translations, randomizers and other patches are refused.
- **"Files of the builder are missing"**: extract the download again, to a folder of your own (not a temporary
  folder), and check that your antivirus did not remove anything from it.
- **The game does not start, or shows nothing**: check that `ux0:data/phantom-vita/rom.nds` is there and is the same
  ROM you built with, and that `libshacccg.suprx` is installed.
- **The bubble shows an old picture after an update**: delete the bubble and install again (your saves are kept).

From the command line instead of the page: `python -m phantom_builder build ROM` (see
`builder/phantom_builder/__main__.py`).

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

Report faults in the [Issues](https://github.com/trampitax/phantom-vita/issues/new/choose) (there is a form for the game and
one for the builder), with the report the game writes when you leave it with Start + Select held two seconds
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

This port was written almost entirely by an AI (Claude, by Anthropic), directed, tested on real hardware and
reviewed by myself.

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

## Licence

GPL-3.0 ([LICENSE](LICENSE)), the same as phantom-tracks and melonDS.

*The Legend of Zelda: Phantom Hourglass* is © Nintendo. This project is not affiliated with or endorsed by Nintendo.
