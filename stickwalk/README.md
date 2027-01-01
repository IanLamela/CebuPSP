# StickWalk

A pixel-art stickman walking an endless straight road, for the PSP.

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
| L + Up | Mod menu |
| Triangle | Music on / off |
| START | Pause |
| HOME | Quit |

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
| Show FPS | On, off |
| Reset all | Back to normal speed, jump, day cycle and weather |

The FPS counter shows the real frame rate. Under it, LOAD is how much of each
frame's time the busiest recent frame used: below 100% means a steady 60 fps.

## Build

Install the [PSPDEV toolchain](https://github.com/pspdev/pspdev), then run `make`.
`make DEFS="-DSTART_TIME=0.6f"` starts at night (0 to 1 is one full day).

- `src/game.c`: world, animation and drawing
- `src/audio.c`: music and sound effects, all synthesised
- `src/main.c`: PSP input, display, audio output and exit handling
