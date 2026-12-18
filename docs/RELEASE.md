# Before the code is published

Written on 2026-12-18. The repository has no remote yet; nothing here is published until its owner says so.

What is published is the **source**. The `.vpk` never is: it holds the game's code, recompiled. Nor are the ROM, the logs or the
save states (they hold the game's memory). Everyone builds the port from their own dump.

## Steps

1. [ ] **The build with the lighter sea, played on the Vita**: the speed at open sea, the waves, the sound, saving and loading states, no hangs.
2. [ ] **The aiming fault** put right. What it is has still to be described, or seen from a save state made just before it.
3. [ ] **The whole git history looked through**: nothing of the game's (code, data, pictures), nothing personal (the e-mail in the commits, paths, names).
4. [ ] **README and how to build it**. The README still says "planning, nothing runs yet". Then a build from a clean clone, on another machine or
   in a container, with one command: until now it has only been built on one PC. The build takes about an hour.
5. [ ] **Published as an alpha**, saying how far it has been played.

Better, though not needed for an alpha: two or three more temples played first, and a few people who already build for the Vita to try it before everyone.

## To say with it

- A static recompilation, not a decompilation: the ARM9's code is turned into C and compiled; the rest of the DS comes from melonDS, partly
  rewritten for the Vita.
- The speed as a share of full speed. The FPS counter shows that too (60 = full speed), not how many new pictures the game draws.
- Credits: phantom-tracks, melonDS, zeldaret/ph, vitaGL, and whatever else code was taken from (check DSVita). GPL-3.0.
- Programmed with a great deal of help from AI. Unofficial, not affiliated with Nintendo.
