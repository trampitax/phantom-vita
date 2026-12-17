# To do

Things asked for and not started. What is being measured and why is in [PLAN.md](PLAN.md).

- [ ] **Save states, three slots**, reached from the game's pause menu (our Options window opens from there already).
  - The engine has them: `Runtime::request_save_state` and `request_load_state`. Not tried on the Vita yet: how long one takes, its size, the memory it needs.
  - Loading one also brings back the cartridge's save of that moment, so the player's save file changes with it: ask before loading.
- [ ] **Time played**: a counter of how long the game has been played.
  - To decide: where it shows (the pause menu, the file menu), and whether each of the game's two files has its own.
