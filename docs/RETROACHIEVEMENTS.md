# RetroAchievements: a plan for later

Not started. To be taken up **after** the first release with the builder is out.

## Why it is possible now

- Since December 2026 RetroAchievements lets recompilations and decompilations use the original game's
  achievement set in **casual mode, without approval**. **Hardcore** is not available to such ports yet; they are
  still deciding how to offer it.
- Conditions: the existing set is used as it is, unmodified; the port identifies itself to the server under its
  own name (a unique user agent, e.g. `PhantomVita/0.1.0`); until RetroAchievements registers that name,
  sessions show an "Unknown Emulator" warning. Faults caused by the port are reported to the port, not to them.
- The game has a set: *The Legend of Zelda: Phantom Hourglass* (Nintendo DS), 67 achievements, by AlmightyXor
  (created 2021-02-28, last changed 2026-01-27).

## Why it fits this port

- Achievement conditions read the DS's memory. Our DS main RAM is a real 4 MiB block laid out as on the console
  (`n.MainRAM`, see `src/arm9/memory.cpp`), so the set's addresses can be read as they are, with no translation.
  Check that RetroAchievements' DS memory map needs nothing else (e.g. DTCM) for this set.
- The game is identified by a hash of the `.nds`; rcheevos (`rc_hash`) computes the DS hash. The builder accepts
  only the unpatched USA ROM (SHA-1 `4c8f52dd719918bbcd46e73a8bae8628139c1b85`), which is also the ROM the
  player puts on the Vita. **To check:** that this dump's hash is one the set accepts.
- rcheevos is C under the MIT licence: fine alongside the GPL-3.
- Evaluating the achievements once a frame is cheap: it should not show in the frame rate.

## Work

1. Add rcheevos (`rc_client`). Call `rc_client_do_frame` once per game frame, its memory reads served from
   `MainRAM` (addresses as in RetroAchievements' DS map). Follow the rc_client integration guide; its sample keeps
   hardcore off, which is what we want anyway.
2. **Network on the Vita:** rcheevos makes no HTTP calls itself; the port provides them, off the game's thread.
   Use curl + OpenSSL from vdpm: the Vita's own SSL is too old for today's HTTPS. Those libraries then go into the
   builder's kit too (`tools/make_kit.py`, `-L{KIT}/lib/extra`), with their licence notices.
3. **Signing in:** ask once for the user name and password with the Vita's keyboard (`sceImeDialog`), keep only
   the token, in `ux0:data/phantom-vita/`. A menu entry to sign out. Off unless the player signs in.
4. **Notices:** an unlock pop-up (icon, title) on our UI layer (`src/vita/ui_vita.cpp`); the session start
   (achievements unlocked / total).
5. Desktop build: the same, with the desktop's HTTP, for testing.
6. On release: ask RetroAchievements to register the name "Phantom Vita".

## Risks

- An achievement may not trigger where our port differs from a real DS (one player reported one that did not
  trigger in melonDS and did in DeSmuME).
- Our widescreen patches change some game values: check that no achievement reads them.
- Rewrites in `tools/arm9_opt.py` keep memory exact at frame boundaries; if one ever keeps a game value only in a
  register across a frame, achievements reading it would break.
- Save states and the menu are allowed in casual mode; if hardcore ever opens to ports, they would have to be
  disabled while it is on.
- Expected effort: a couple of sessions; the network and certificates on the Vita are the uncertain part.

## Sources

- https://retrohandhelds.gg/retroachievements-now-available-for-recomps-and-decomps/
- https://steamdeckhq.com/news/recomp-projects-get-retroachievements-support/
- https://www.digitalcitizen.life/retroachievements-removes-approval-requirements-for-adding-casual-mode-achievements-to-native-pc-ports-of-classic-games/
- https://github.com/RetroAchievements/rcheevos and its wiki page "rc_client integration"
- https://retroachievements.org/achievement/143391 (one of the set's achievements)
