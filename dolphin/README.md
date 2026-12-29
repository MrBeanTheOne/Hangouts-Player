# hangouts-player-dolphin

GameCube and Wii games, with the engine of [Dolphin](https://dolphin-emu.org) 2612. **Not made by the Dolphin project.**

| | |
|---|---|
| `upstream` | Dolphin, unchanged, as a submodule pinned to its commit |
| `patches` | The one change to it: four lines that add `src` to its build |
| `src` | Dolphin behind `shell/engine.h`: settings, controllers, saved states, the list of games |

Nothing in here changes how the consoles are emulated, and it should stay that way.

## Moving to another Dolphin release
Point `upstream` at the new tag, fetch, change `DOLPHIN` in `src/dolphin.cpp`, build, run the test. States saved with another release can't be loaded, so each release has its own folder for them. Games' own saves (memory cards, the Wii's memory) stay.

## Licence
Dolphin is under the GNU General Public License, version 2 or later, with parts under other licences that go with it: `upstream/COPYING` and `upstream/LICENSES`, which are also in `out\dolphin`. What's here is under the same one.
