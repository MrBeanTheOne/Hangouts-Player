# A player for Arcade: what it's told and what it says (protocol 1)

Arcade plays games with **players**: programs of their own, one for each emulator, that put their picture into a window of Hangouts. This page is all the two know about each other. Hangouts knows nothing of what's inside a player, and a new emulator is a new program written against this page.

- Names in here are neutral. No emulator's or console's own words in a message, except as text to show.
- Both sides ignore what they don't know: a message, a field, a word in a list. So things can be added without a new protocol number. The number goes up only when something here changes its meaning.

## Starting one
Arguments go to the program as they are, never through a shell. Paths may hold any character Windows allows.

| To | Arguments |
|---|---|
| play a game | `play --parent <window> --data <folder> --game <file>` |
| watch the controller, without a game | `pad --parent <window> --data <folder>` |
| list the games in a folder | `list --data <folder> --games <folder>` |

- `--parent`: Hangouts' window, as a number. The player makes a child window in it, hidden until the game shows.
- `--data`: the player's own folder: its settings, its saves, whatever it keeps. It makes the folder if it's missing, and writes nowhere else: no registry, no folder of the same emulator the person may have. All three get the same one, also at the same time: `list` beside `pad`, and beside `play`. An emulator that can't share its folder gets one for each below it.
- `--output <device>` (for `play`, may be left out): where the game sounds from the start, as in the command `output`.
- `--room` (for `play`, may be left out): a game with others, below. The player waits for the command `room` before it starts the game.
- `--shared` (for `play`, may be left out): a game with one picture for all, below. The player waits for the command `net` before it starts the game. Not together with `--room`.
- `--silent` (tests): opens no sound device.

One process is one game. It ends with the game.

## The pipe
One JSON object a line, UTF-8, at most 4096 bytes: commands (`cmd`) on its stdin, events (`ev`) on its stdout. A line that can't be read is skipped. The player's stderr is nobody's.

**When its stdin closes, or the program that owns the parent window ends, the player ends.**

## What it says
| Event | When |
|---|---|
| `{"ev":"hello","protocol":1,"player":"dolphin","version":"2612.1","commit":"1a2b3c4","can":["saves","keys","options"],"players":1}` | First, always, before anything slow. `can` below. `players`: how many can play on this PC. `commit`: the source it was built from |
| `{"ev":"controller","name":"Xbox Series X Controller"}` | Soon after the start, and when one comes or goes. `""`: none |
| `{"ev":"pad","pressed":["south","left_up"]}` | The buttons that are down, at each change, after `watch`. Empty while Hangouts isn't in front |
| `{"ev":"sticks","left":[0,0],"right":[25,-3]}` | After `watch`, while there's a controller and no game runs, so in `pad` and while a game is paused: where the sticks stand, in % of the whole way, to the right and up. As they are, before any dead zone. Once at the start, after each `controller` and after `paused`, then when one has moved, ten times a second at most. Also while Hangouts isn't in front |
| `{"ev":"keys","keys":[{"id":"south","name":"A","key":"X"}]}` | Soon after the start, and after `listen` or `keys_reset`. `name`: what the console calls it. `key`: what's on the person's keyboard, `""` for none |
| `{"ev":"saves","slots":[{"slot":1,"at":1767031234}]}` | Soon after the start, and after a save. Only the slots with something in them; `at` in Unix seconds |
| `{"ev":"options","options":[{"id":"sharpness","choices":["1x","2x","fit"],"set":"fit"}]}` | The settings this player has on this PC, the picture's and the controller's, soon after the start and after `set` or `options_reset`. Once more when a game runs: without the ones that game doesn't allow |
| `{"ev":"shape","w":832,"h":456}` | The picture's own size, at each change. Give it a box of that shape; else it adds black bars itself |
| `{"ev":"started"}` | The game runs and its picture shows |
| `{"ev":"output","on":"{0.0.0.00000000}.{1a2b...}"}` | Where the game sounds: when it begins to run, after the command `output`, and when that changes by itself. `""`: on Windows' default. So `""` after another device was asked for means: that one isn't there, or can't be opened. `"none"`: nowhere, there's no output at all; it looks for one by itself |
| `{"ev":"lends","name":"hangouts-picture-1f0c..."}` | Once, when the game runs: where its picture can be read, below |
| `{"ev":"alive","speed":100}` | Every second, from soon after the start. `speed` in %, and only while the game runs |
| `{"ev":"paused"}`, `{"ev":"resumed"}` | After `pause` and `resume` |
| `{"ev":"saved","slot":1,"ok":true}`, `{"ev":"loaded","slot":1,"ok":true}` | After `save` and `load`. Not `ok`: the slot is empty or damaged, and the game goes on where it was |
| `{"ev":"focus","on":true}` | The game has the keyboard, or has lost it |
| `{"ev":"room","at":"menus"}` | In a room: how far the game is on its way to the others, each time that changes. Below |
| `{"ev":"net","is":"waits","seat":2}` | In a game with one picture for all: how it stands with the others, each time that changes. Below |
| `{"ev":"key","key":"escape"}` | One of Hangouts' keys was pressed while the game had the keyboard: `escape`, `f11`. Or `menu`: the controller's left small button (View, Create, minus), at any time |
| `{"ev":"note","text":"..."}` | Something the emulator would have shown in a message box. For the log |
| `{"ev":"error","code":"cant_open","text":"..."}` | It can't go on, and ends. Hangouts has its own words for each code; `text` is for the log |
| `{"ev":"crashed","kind":"pad","seconds":6,"step":0,"code":"c0000005","at":["hangouts-player-dolphin.exe+1a2b3c","KERNEL32.DLL+2e8d7"]}` | It has crashed. For the log. `kind`: `play`, `pad` or `list`. `seconds`: since its start. `step`: how far it was with ending, 0 for not yet (`shell.h`, `Step`). `at`: the place, then its callers, each a module's file name and how far into it, `?` for none. No path, nothing of the game's and nothing of the person's, but a module can be another program's, such as an overlay's or an antivirus program's. It comes twice, first with the place alone, as the callers may not be found any more. Then the process ends, with Windows' own exit code |
| `{"ev":"ended"}` | The last one. The game is over, by itself or after `stop` |

**`can`:**
- `saves`: `save` and `load`, slots 1 to 3
- `keys`: playing with the keyboard, and changing its keys
- `options`: the picture's settings and the controller's, below
- `lends`: its picture can be shared on its own, below
- `rooms`: playing with others over the network, below

**Error codes:** `arguments`, `no_window`, `data_folder`, `cant_open` (no game, a broken one, or not one of its own), `cant_start`. With `--room` also `no_room` (the command never came) and `cant_play_together` (not this game, or not this release of it). With `--shared` also `no_net` (the command never came, or its port is taken), `cant_play_together`, and `not_all_came` (not everybody's game ran within 30 s; the last `in` says who was there).

**Exit codes:** 0 after `ended`, 1 after `error`, 3 when it had to cut itself off. Anything else, and any end without `ended` or `error`, is a crash.

## What it's told
At any time, also before `started`:

| Command | |
|---|---|
| `{"cmd":"bounds","x":0,"y":44,"w":1280,"h":720}` | Where the picture goes: physical pixels in the parent's client area |
| `{"cmd":"show","on":false}` | The picture away, or back. The game goes on. Said before `started`, the game starts hidden. While paused, `on` brings the last picture back, standing still |
| `{"cmd":"focus"}`, `{"cmd":"blur"}` | The keyboard to the game, and back to the parent |
| `{"cmd":"input","on":false}` | The game hears no controller and no key until `on` |
| `{"cmd":"watch","on":true}` | Say `pad` and `sticks` |
| `{"cmd":"volume","value":30}` | 0 to 100 |
| `{"cmd":"output","to":"{0.0.0.00000000}.{1a2b...}"}` | Where the game sounds: a device by Windows' own id, or `""` for Windows' default, also when that becomes another one. Answered by `output` once a game runs. If the device goes, the game goes on with the default, and stays there until it's told again |
| `{"cmd":"listen","id":"south"}` | The next key pressed is this button's from now on. Answered by `keys`. Escape, F11, or `listen` without an `id`, leaves everything as it was. (The key reaches Hangouts too, if that has the keyboard) |
| `{"cmd":"keys_reset"}` | The keys as they came |
| `{"cmd":"set","id":"sharpness","to":"2x"}` | One of the settings in `options`, for all games from now on. Answered by `options` |
| `{"cmd":"options_reset"}` | The picture's settings as they came. The controller's stay as they are |
| `{"cmd":"room","port":50312,"secret":"9f86d0...","address":"7f012c02","name":"Ann"}` | Where Hangouts' end of the network is, and what the others' games call this player, below. Once, within 30 s of the start, and only with `--room` |
| `{"cmd":"net","seat":2,"host":1,"seats":[1,2,4],"ports":[50320]}` | Who plays, and where Hangouts' end of the way to them is, below. Once, within 30 s of the start, and only with `--shared` |
| `{"cmd":"join"}` | In a room: through the game's menus to the others, once more. At `home` and `by_hand`; anywhere else it does nothing |
| `{"cmd":"stop"}` | End the game properly |

These wait for `started`:

| Command | |
|---|---|
| `{"cmd":"pause"}`, `{"cmd":"resume"}` | Pausing hides the picture too, resuming shows it. Of these and `show`, the last one said counts |
| `{"cmd":"save","slot":1}`, `{"cmd":"load","slot":1}` | Also while paused |

## Buttons, by where they are
`south`, `east`, `west`, `north`: the four on the right. `up`, `down`, `left`, `right`: the cross. `left_up`, `left_down`, `left_left`, `left_right` and `right_up`...: the two sticks. `left_shoulder`, `right_shoulder`, `left_trigger`, `right_trigger`. `start` and `menu`: the small ones right and left of the middle. `left_stick`, `right_stick`: the sticks pressed.

`keys` uses the same ids for what the console has. A console's button that sits nowhere on a common controller gets the id of the one that plays it.

## The picture's settings
A player says only what it has, and only the choices this PC can do. They count for all its games, it keeps them itself, and a running game shows a change at once. They can be set without a game too (`pad`).

| `id` | | `choices` |
|---|---|---|
| `sharpness` | How finely the picture is drawn | `1x` (as the console did), `2x`, `3x`, `4x`, `fit` (as the window needs) |
| `edges` | Smooth edges | `off`, `2x`, `4x`, `8x` |
| `distance` | Clear in the distance | `off`, `on` |
| `shape` | The picture's shape | `auto` (as the game wants), `4:3`, `16:9`, `fill` (stretched over all of its box: give it all the room there is) |

**The controller's** are told, set and kept the same way:

| `id` | | `choices` |
|---|---|---|
| `rumble` | Off, no game reaches any controller's motor, and one that's running stops at once | `off`, `on` |
| `left_dead_zone`, `right_dead_zone` | For a stick that doesn't come back to the middle: the game sees it in the middle as long as it's pushed less than this, in % of the whole way. All the way is still all the way. One key does the same as without it; two at once push a little further | `off`, `5`, `10`, `15`, `20`, `30`, `40` |

An option or a choice Hangouts doesn't know isn't shown.

## Lending the picture
So that a share of the game shows the game and nothing else: not Hangouts' window, but the finished picture itself, on the graphics card. The player says a name of its own (`lends`), and under `Local\<name>` lies a shared memory of five 32-bit numbers. The name is no secret, any program in the same Windows session can list it: Windows' rights keep other accounts out, and this account's programs can read the whole screen anyway.

| | |
|---|---|
| `version` | 1 |
| `generation` | Which texture it's in now, 0 for none yet. A new one with each new size, said once a picture is in it |
| `width`, `height` | How large to show it, 16 to 16384 each. The texture itself can be squeezed |
| `pictures` | Goes up with each picture |

Hangouts believes only what it can check: another size counts as no picture, and the game is over when the process it started itself is gone.

- **The texture** is `Local\<name>-<generation>`: Direct3D 11, shared by name, with a keyed mutex whose key is 0 on both sides. The reader copies it and lets go at once.
- **The player waits for the reader 2 ms at most.** After that the picture is left out.
- Every picture goes in, also while nobody reads: a game that stands still or is paused shows no other, and a share may begin then.
- **It works only on the same graphics card.** On another the texture can't be opened.

## A game with others
For consoles whose games play over the network. **The console reaches Hangouts and nothing else;** Hangouts takes it to the others. Without `--room` it has no network at all.

`room` says three things: Hangouts' `port` on 127.0.0.1, for TCP and UDP alike; a `secret`, 32 bytes in hex; and the console's own `address`, 4 bytes in hex. The first three bytes are the room's, the last is its seat, 1 to 12. The secret goes over the pipe only: never into an argument, a file or a log.

**Whatever address a game asks for, the player takes it to Hangouts' port,** with where it wanted to go in front. An address is 4 bytes, a port 2, as on the wire.

| | |
|---|---|
| A connection (TCP) | Once connected, the player says: the secret, address, port. Then the game's own bytes, both ways |
| A packet (UDP) to Hangouts | The secret, address, port, then the packet. From the same port for the same socket of the game's |
| A packet from Hangouts | Address and port it's from, then the packet |

- The game's sockets sit on 127.0.0.1 and hear nobody but Hangouts' port. No waiting for connections, no pings, no other kinds of socket.
- **The game learns nothing of this PC:** its own address is the one in `room`, its network ends with 0, its gateway with 254.
- **Names:** `patch.hangouts.test` is the room's number 253, every other name under `.hangouts.test` its number 254. No other names exist, and nobody is asked about one.
- **Number 254 is the game server** of this room, on Hangouts' server. Its source, a changed WiiLink server: https://github.com/MrBeanTheOne/Hangouts-Game-Server. **Number 253, port 80, is Hangouts itself:** it answers `GET /name` or `POST /name` with the file `name` from the folder `rooms\<game>` beside the player's program, where a game's patch lies. `<game>` is the `id` and the `revision` from the list, as in `ABCD01r0`. Such names are small letters and digits. One of the files is `version`, with a number that goes up when two versions can't play with each other, or when the old one has a hole that others in the room can use: Hangouts lets only people with the same one into a room.
- Hangouts drops whatever goes anywhere else, and a packet of another player's to a port this game hasn't used itself.

**The way to the others** goes through the game's own menus. The player presses its buttons there and says where it is:

| `at` | |
|---|---|
| `menus` | The player goes through the menus. Whoever presses a button takes over |
| `yours` | The person's choice: driver, kart, course |
| `waiting` | For the others: until they're all there, and until the race begins |
| `race` | The race, up to its result |
| `home` | The game has gone back to its own menu. It sends whoever stands still for half a minute there, and whoever loses the others. It waits for `join` |
| `by_hand` | The player has let go: a page it doesn't know, ten seconds without a change, or a press of the person's. It waits for `join` |

**`name`:** ten letters of it show at most, and what the game has no letter for becomes `?`.

## A game with one picture for all
For games that several people play in front of one screen. **Every PC runs the whole game, on everybody's buttons, in step:** so all see the same. Nobody's picture goes over the network, only buttons, and before the start the host's saves for this game.

**Which games,** says a file in the folder `shared` beside the player's program, `shared\<id>r<revision>`. Its first line has two numbers: one that goes up when two versions can't play this game together (a new release of the emulator always is one, and so is any change to what a game computes with), or when the old one has a hole that others in the room can use, and the most people. Such a game is never in `rooms`, too: that folder means a game's own online mode.

`net` says four things: this PC's own `seat`, the seat of the `host`, all the `seats` in the game, and `ports` on 127.0.0.1:
- **at the host:** for each of the others, in the order of `seats`, the port that their packets come from. The player says with `open` which port it listens on, on 127.0.0.1 only, and hears nobody but these.
- **at a guest:** one, the way to the host.

**The controllers go by the seats:** the lowest seat has the first one, and so on. Everybody plays with the first controller or the keyboard of their own PC.

| `is` | with | |
|---|---|---|
| `open` | `port` | Only at the host, first of all: where the others' packets go |
| `in` | `seats` | Who is there so far, this PC too. Once everybody is, the game starts, and `started` comes as always |
| `delay` | `ms` | How much later than pressed a button counts, for everybody alike: once the game runs, and when it changes. The host sets it by the slowest way |
| `slow` | `seat` | For some seconds the game has had to wait for this one again and again, so it's slow for everybody. Never in the first 15 s |
| `even` | | Not any more |
| `waits` | `seat` | The picture stands still: nothing has come from this one for 1.5 s. After 15 s it ends by itself |
| `plays` | | It goes on |
| `gone` | `seat` | They've left, or can't be reached. The game ends. At a guest it's the host when nothing comes at all, as everything comes through there |
| `apart` | | Everybody's games aren't the same any more, and that can't be mended. The game ends |

- **After `gone` and `apart`** the player ends as after `stop`, with exit code 0. Hangouts tells everybody through its server, so that nobody has to wait for the line to fall silent.
- **The saves are the host's.** A guest plays with a copy that goes when the game ends; their own are neither read nor written.
- **No pausing, no saved moments:** `pause`, `save` and `load` do nothing. The picture's settings are everybody's own.
- **Any packet of ENet's is 1180 bytes at most,** so that it fits into the relay's.

## The keyboard
- **The game hears the keyboard only while it has it** (`focus`), so a key pressed in Hangouts never plays. It hears the controller while Hangouts' window is in front.
- A click on the picture gives the game the keyboard. A click elsewhere doesn't take it back by itself: Hangouts says `blur`.
- After `started` the game has the keyboard only once Hangouts says `focus`.
- **When a player is gone, Windows gives the keyboard to nobody.** Hangouts takes it, and only once the process has ended: taking it from the window of a hung one waits for that one.

## Listing games
`{"ev":"hello",...}`, then a line for each game as it's found, then `done`. Folders in the folder are looked through too.

`{"ev":"game","file":"D:\\Games\\x.iso","id":"ABCD01","name":"Harbour Racers","system":"Wii","region":"Europe","revision":0,"disc":1,"discs":1,"bytes":4699979776}`

`{"ev":"done","games":12,"skipped":3}`

- `id`: the same for every copy of the same release. `system`, `region`: text to show, `""` if unknown. `skipped`: files that looked like games by their name and weren't.
- Hangouts may end the process at any time and keep what it has.

## Times
| | |
|---|---|
| `hello` | within 15 s of the start (the first start of a new program can be slow: virus scanners) |
| Silence after the first `alive` | 5 s without any line: it's hung. Hangouts ends the process |
| `room`, with `--room`; `net`, with `--shared` | within 30 s of the start |
| After `stop` | the player cuts itself off after 10 s, with an exit code from 3 up that says where it hung (`shell.h`, `Step`); Hangouts ends it after 12 s |

A player never makes Hangouts wait, and never waits for Hangouts' window either: when Hangouts quits, it may be waiting for the player to end. And its window has a thread of its own that does nothing but answer Windows: a child window shares its keyboard and mouse queue with the parent, so a blocked thread there would block Hangouts.
