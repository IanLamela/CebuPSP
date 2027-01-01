# StickWalk

A pixel-art walk down an endless Colon Street, Cebu City, for the PSP.

![StickWalk in motion](screenshots/stickwalk.gif)

Versions up to 1.3.1 were **tested on a real PSP-3000 with ARK-5**. Version
2.0.0 has not been tried on a real PSP yet.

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
| D-pad / analog left, right | Walk |
| R or Square (hold) | Run |
| X | Jump |
| Circle | Auto-walk on / off (starts on) |
| L + Up | Mod menu, if cheats are allowed |
| Triangle | Music on / off |
| START | Pause, then Circle for the main menu |
| HOME | Quit |

## Main menu

- **Play** starts a new walk.
- **Character**: pick who walks: Stickman, Survivor, Boss, Cyborg, Rocker or
  Skater. It goes back to Stickman when you quit.
- **Options**: allow cheats or not (the mod menu), 60 or 30 fps, show FPS, and
  a controls guide. The game runs at the same speed at either frame rate.
  Options go back to normal when you quit.
- **About**: the author and what changed in each version.

## Mod menu

Press L and Up together. The stickman stands still while the menu is open.
Up and down choose a row, left and right change it, and Circle closes the menu.

| Row | Choices |
| --- | --- |
| Speed | 1x to 5x |
| Jump | 1x to 5x the distance |
| Day cycle | Moving, frozen |
| Time | Day, afternoon, night, midnight |
| Weather | Clear, sunny, foggy, snow, snowstorm, storm, tornado |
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

## Build

Install the [PSPDEV toolchain](https://github.com/pspdev/pspdev), then run `make`.
`make DEFS="-DSTART_TIME=0.6f"` starts at night (0 to 1 is one full day).

- `src/game.c`: world, animation and drawing
- `src/audio.c`: music and sound effects, all synthesised
- `src/main.c`: PSP input, display, audio output and exit handling
