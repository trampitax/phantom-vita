# phantom-vita

<p align="center"><img src="art/phantom_vita_logo.png" alt="Phantom-Vita: an hourglass over the sea, and a ship" width="320"></p>

A PlayStation Vita port of *The Legend of Zelda: Phantom Hourglass* (Nintendo DS), built on top of
[phantom-tracks](https://github.com/dguillot-gh/phantom-tracks), the native PC and Android port.

Status: **planning**. Nothing runs yet. See [docs/PLAN.md](docs/PLAN.md).

## How it works

phantom-tracks statically recompiles the game's ARM9 code to C and gets the rest of the DS (ARM7, sound,
2D/3D, DMA, timers) from [melonDS](https://github.com/melonDS-emu/melonDS). This repository keeps phantom-tracks
as an unmodified submodule in `upstream/phantom-tracks` and adds what the Vita needs on top of it:

- a VitaSDK build that links the recompiled game statically (the Vita has no `dlopen` for it),
- an ARMv7 fiber context switch,
- a renderer the Vita's GPU can run (melonDS's OpenGL renderer needs OpenGL ES 3.2),
- the Vita front end: both screens, the touch panel, buttons, and the VPK package.

Anything that is useful to every platform goes upstream to phantom-tracks as a pull request instead of
living here.

## Bring your own game

This repository contains no game code or data. You build the port from your own dump of the cartridge.

## Licence

GPL-3.0, the same as phantom-tracks and melonDS, which this port is derived from.
Not affiliated with or endorsed by Nintendo.
