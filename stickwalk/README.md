# StickWalk

A pixel-art walk down an endless Colon Street, Cebu City, for the PSP.

![StickWalk in motion](screenshots/stickwalk.gif)

Versions up to 1.3.1 were **tested on a real PSP-3000 with ARK-5**. Versions
2.0.0 and later have not been tried on a real PSP yet.

More pictures are on the [front page](../README.md).

## Install (custom firmware, e.g. ARK-5)

1. Connect the PSP by USB and open its memory stick.
2. Copy the `PSP` folder from `StickWalk-PSP.zip` to the root of the memory
   stick, so you have `PSP/GAME/StickWalk/EBOOT.PBP`.
3. With the custom firmware active, start it from Game > Memory Stick.

It also runs in PPSSPP: open `EBOOT.PBP`.

## Controls

| Button | Action |
| --- | --- |
| D-pad / analog right | Walk (forward only) |
| R or Square (hold) | Run |
| X | Jump |
| Circle | Auto-walk on / off (starts on) |
| L + Up | Mod menu, if cheats are allowed |
| Triangle | Music on / off |
| START | Pause, then Square to save or Circle for the main menu |
| HOME | Quit |

## Main menu

- **Continue** picks up your saved walk. It appears once you have saved one.
- **Play** (or **New walk**) starts from 0 m. Your saved walk is kept until you
  save again.
- **Character**: pick who walks: Stickman, Survivor, Boss, Cyborg, Rocker or
  Skater.
- **Options**: allow cheats or not (the mod menu), 60 or 30 fps, show FPS, and
  a controls guide. The game runs at the same speed at either frame rate.
- **About**: the author and what changed in each version.

## Saving

Press START to pause, then Square. There is one saved walk, and saving again
replaces it. Your character, options and music choice save by themselves.

The saves are `SAVE1.DAT` and `SAVE2.DAT`, next to `EBOOT.PBP` in
`PSP/GAME/StickWalk`. To update the game, replace only `EBOOT.PBP` and they stay.

A copy of the saved walk is in `PSP/SAVEDATA/STICKWALK0000`, so it is listed in
Game > Saved Data Utility. The game uses it if its own two files are gone.
Deleting only that copy does not remove Continue from the main menu.

## Mod menu

Press L and Up together. The stickman stands still while the menu is open.
Up and down choose a row, left and right change it, and Circle closes the menu.

| Row | Choices |
| --- | --- |
| Speed | 1x to 5x |
| Jump | 1x to 5x the distance |
| Day cycle | Moving, frozen |
| Time | Day, afternoon, night, midnight |
| Weather | Clear, sunny, foggy, snow, snowstorm, light rain, medium rain, heavy rain, storm, tornado |
| Show FPS | Off, number, graph |
| Reset all | Back to normal speed, jump, day cycle and weather |

### FPS number and graph

- **FPS** is the real frame rate. **LOAD** is how much of its time the busiest
  recent frame used: below 100% means a steady frame rate.
- The graph scrolls left, one column per frame. Green is work, turning yellow
  when it gets close to the limit, and the dim part above is waiting for the
  screen. A tall red column is a stutter: that frame stayed up too long.
- The lower dotted line is 60 fps (16.7 ms) and the upper one is 30 fps.
- **FRAME** is the average time each frame is shown, **WORK** the part spent
  working, and **STUTTERS** counts missed frames since the graph was turned on.

## Browser version

`web/index.html` is the same game for a web browser, in one file. Play with a
keyboard and mouse, a gamepad or the buttons on a phone screen. The keys are listed under
the game. Saves stay in that browser and are separate from the PSP's.

Every game is in **Multiplayer**. Choose a name and a character, and then:

- **Host a game**: a private game for up to 4 players. Start it alone, or send the
  3 digit code to friends, who choose Join a game. They can join after the start.
- **Open freeroam**: everyone together, up to 50 people, without a code or voice chat.
- **My friends**: people added in a lobby, whether they are online, and a button to
  join them.

In private games everyone can turn a microphone on and off. The host can kick players
from the lobby, for 3 minutes. When the host leaves, the next player takes over.

There is no game server. [PeerJS](https://peerjs.com) and its free public service
introduce the browsers to each other, and after that they connect directly: to the
host in a private game, and to the player who carries the street in the freeroam. So
players' browsers can see each other's internet address, and some strict networks
block it. With 50 people the carrier sends about 1.4 Mbit/s (measured on a computer).

An open page compares itself with `web/version.txt`, which the build writes, and
offers to update when that is newer.

To build it, install [Emscripten](https://emscripten.org) and run `web/build.sh`.

## Build

Install the [PSPDEV toolchain](https://github.com/pspdev/pspdev), then run `make`.
`make DEFS="-DSTART_TIME=0.6f"` starts at night (0 to 1 is one full day).

- `src/game.c`: world, animation and drawing
- `src/audio.c`: music and sound effects, all synthesised
- `src/lofi.h`: the browser version's music
- `src/main.c`: PSP input, display, audio output and exit handling
