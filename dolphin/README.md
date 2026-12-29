# hangouts-player-dolphin

GameCube and Wii games, with the engine of [Dolphin](https://dolphin-emu.org) 2612. **Not made by the Dolphin project.**

| | |
|---|---|
| `upstream` | Dolphin, as a submodule pinned to its commit |
| `patches` | The changes to it: `0001` adds `src` to its build, `0002` a switch for the network, `0003` a device for the sound, `0004` hands out the finished picture |
| `ships.txt` | What goes out beside the program: Dolphin's own data, and every licence |
| `src` | Dolphin behind `shell/engine.h`: settings, controllers, saved states, the list of games |

Nothing in here changes how the consoles are emulated, and it should stay that way.

## No network
**A game can't reach the network,** neither with the console's sockets nor with its web requests: a changed disc image could otherwise talk to everything in somebody's home. `Common::g_network_allowed` is the switch. It's closed, and nothing here opens it. Discs of arcade machines (Triforce) are refused: their board has sockets of its own.

## Moving to another Dolphin release
Point `upstream` at the new tag, fetch, change `DOLPHIN` in `src/dolphin.cpp`, build, run the test. States saved with another release can't be loaded, so each release has its own folder for them. Games' own saves (memory cards, the Wii's memory) stay.

Look for new sockets and web requests in it, and check that `patches` still closes them all. New libraries go into `ships.txt`.

## Licence
What's here is under the GNU General Public License, version 2 or later, as most of Dolphin is. **The built program as a whole is under version 3:** it links mbedTLS (Apache 2.0), which fits only with that. `out\dolphin` has the texts in `LICENSES`, and `ABOUT.txt` says where the source is.
