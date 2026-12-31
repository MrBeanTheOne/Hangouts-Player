# Hangouts-Player

Plays console games inside Hangouts, a chat app for friends. A *player* is a small program for one emulator: the emulator's engine without its windows, that draws into a window it's given and takes simple commands over a pipe.

They come without games and won't help to find any. You need your own.

| | |
|---|---|
| [`dolphin`](dolphin) | GameCube and Wii, with [Dolphin](https://dolphin-emu.org) 2612 |
| `stand-in` | A player without an emulator, for testing the other side |
| `shell` | What all players share: the pipe, the window, lending the picture, the end. It knows no emulator |
| `PLAYER.md` | Every message both ways. A copy: the original belongs to Hangouts |
| `test` | Checks for any player, with nothing to see or hear |

**None of this is made by the projects behind these emulators,** and they have nothing to do with it. Please don't take questions about it to them. Nothing here changes how a console is emulated.

## Building
Windows, Visual Studio 2026 with C++ and CMake, Git, about 6 GB of disk.

```
dolphin\build.cmd fetch
dolphin\build.cmd player
```

`out\dolphin` then has the program with what it needs. The first line it writes says which commit it was built from. Its icon, `shell/hangouts.ico`, is Hangouts' logo. Each build that comes with Hangouts has a tag here, such as `dolphin-0.6.0`.

With Python 3 and `psutil`: `test\build.cmd` once, then `python test\quiet.py dolphin`.

## Another emulator
A folder beside `dolphin` with its own build script and licence, that implements `shell/engine.h` and speaks `PLAYER.md`.

## Licence
What's written here is under the GNU General Public License, version 2 or later (`LICENSE`). **A built player as a whole can come under more than that:** the one with Dolphin goes out under version 3, because of a library in it. Each has a folder of licences beside its program.
