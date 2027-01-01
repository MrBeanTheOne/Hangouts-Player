# hangouts-player-dolphin

GameCube and Wii games, with the engine of [Dolphin](https://dolphin-emu.org) 2612. **Not made by the Dolphin project.**

| | |
|---|---|
| `upstream` | Dolphin, as a submodule pinned to its commit |
| `patches` | The changes to it: `0001` adds `src` to its build, `0002` a switch for the network, `0003` a device for the sound, `0004` hands out the finished picture, `0005` a room: the console's network leads to Hangouts, `0006` another program's thread at the very start does no harm, `0007` Dolphin's NetPlay hears nobody but Hangouts, in packets that fit the relay, reads only what our games need, believes nothing of a host that touches files, devices or memory, and says whom the game waits for, `0008` the host's Wii saves come home also after a crash |
| `rooms` | The patches that take a game to its room: WiiLink's [wfc-patcher-wii](https://github.com/WiiLink24/wfc-patcher-wii) with `patcher.patch`, built by `Dockerfile`. What it builds is here too, so a build of the player needs neither Docker nor the console's compiler |
| `shared` | The games that are known to run in step with others, a file for each release: `PLAYER.md`, "A game with one picture for all" |
| `ships.txt` | What goes out beside the program: Dolphin's own data, and every licence |
| `src` | Dolphin behind `shell/engine.h`: settings, controllers, saved states, the list of games |

Nothing in here changes how the consoles are emulated, and it should stay that way.

## No network
**A game can't reach the network,** neither with the console's sockets nor with its web requests: a changed disc image could otherwise talk to everything in somebody's home. `Common::g_network_allowed` is the switch. It's closed, and nothing here opens it, not in a room either. Discs of arcade machines (Triforce) are refused: their board has sockets of its own.

**In a room** (`--room`, `PLAYER.md`) the console's sockets work, and every one of them leads to one port on this PC, Hangouts'. That's `Core/IOS/Network/Room.h` in `0005`, and `test\room.cpp` tries it without a console. The rest stays closed: Dolphin's own web requests, and the console's services that use them.

**With one picture for all** (`--shared`) the console has no network, as alone. Dolphin's NetPlay then has one socket at a guest and two at the host, on 127.0.0.1 only, and every packet from another port than Hangouts' is dropped before anything reads it (`0007`, `HearOnly`). What comes from the others is still somebody else's, and Dolphin's C++ reads it: the player can't start another program then either.

**Only a release that has a patch in `rooms` can play there.** The patch closes the holes that game is known for, leads it to the names a room has, and comes in three pieces, each of which takes only the one next piece it knows by its hash: a code in `Sys/GameSettings`, then `w1`, then `payload`. Hangouts hands out the last two on this PC; none of it comes over a network. In a room the player can't start another program either.

## Moving to another Dolphin release
**Players of different Dolphin releases can't run in step:** the first number in each file of `shared` goes up with each release, and with any change of ours to NetPlay or to a setting that games compute with.

Point `upstream` at the new tag, fetch, change `DOLPHIN` in `src/version.h` and put `OURS` back to 1, build, run the test. States saved with another release can't be loaded, so each release has its own folder for them. Games' own saves (memory cards, the Wii's memory) stay.

Look for new sockets and web requests in it, and check that `patches` still closes them all. New libraries go into `ships.txt`, and so does whatever is new in `Data\Sys` and read by the program: only what's named there goes out.

**Every player that goes out has a number of its own:** `OURS` goes up by one each time. Hangouts keeps each number in a folder of its own. **Keep its `build\dolphin\pdb` for as long as somebody may have it:** a player that crashes says only `module+offset`, and `python test\where.py <exe> <offset>...` finds the function with that file.

## Licence
What's here is under the GNU General Public License, version 2 or later, as most of Dolphin is. **The built program as a whole is under version 3:** it links mbedTLS (Apache 2.0), which fits only with that. WiiLink's patcher is offered under a licence of its own or the GPL, version 2 or later, but not both: here it's the GPL. `out\dolphin` has the texts in `LICENSES`, and `ABOUT.txt` says where the source is.
