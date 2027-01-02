# CebuPSP
Practice making PSP games using Claude Opus 5.6


## StickWalk

A pixel-art walk down an endless Colon Street, Cebu City, for the PSP.
**60 FPS mode · 6 characters · 10 kinds of weather · Saves your walk · Mod menu**

![StickWalk in motion](stickwalk/screenshots/stickwalk.gif)

**[Play in your browser](https://ianlamela.github.io/CebuPSP/stickwalk/web/)**, alone or with up to 3 friends ·
**[Download for PSP](https://github.com/IanLamela/CebuPSP/raw/main/stickwalk/StickWalk-PSP.zip)** ·
[How to install, controls and source code](stickwalk/) ·
[Version history](stickwalk/CHANGELOG.md)

### 60 FPS mode

StickWalk is built for **60 FPS**, and that is the default. Turn on the live
graph to check it yourself: it shows every frame and counts stutters.

![60 FPS in a snowstorm, with the live frame time graph](stickwalk/screenshots/60fps-snowstorm.png)

- Each frame has 16.7 ms to hit 60 FPS. StickWalk needs about 2.0 ms in clear
  weather and 3.1 ms in a tornado (timed in PPSSPP).
- Prefer 30 FPS? Switch in Options. The game runs at the same speed.

**Version 2 is tested on the PPSSPP emulator. Version 1.3.1 was also tested on a
real PSP-3000.**

### Compatibility

Needs a PSP with custom firmware 5.00 or newer, or the PPSSPP emulator.

| System | Status |
| --- | --- |
| PSP-3000 with ARK-5 | Version 1.3.1 tested on the real console, version 2 not yet |
| PPSSPP | Tested (1.20.3) |
| ARK-4, PRO, ME and LME on 6.60 or 6.61 | Should work, not tested yet |
| PS Vita with Adrenaline | Should work, not tested yet |
| Older custom firmware, 5.00 M33 or 5.50 GEN | May work, not tested yet |
| Official firmware without custom firmware | Does not work |

It should also run on the other PSP models: 1000, 2000, Go and Street.

Did you try it on something else? Please
[tell us](https://github.com/IanLamela/CebuPSP/issues) your PSP model, your
firmware and whether it worked.

### Colon Street

Walk past old shops, tangled power lines and banderitas, with jeepneys and taxis
going by and stalls selling puso, mangoes and fish. The Colon Obelisk stands at
the start, and comes round again every 400 m.

### Choose your character

![The six characters](stickwalk/screenshots/characters.png)

### Save and continue

Press START, then Square, to save your walk. Continue it from the main menu.
It is also listed in the PSP's own Saved Data Utility.

| Saving | Continue |
| --- | --- |
| ![Saving the walk](stickwalk/screenshots/saving.png) | ![Continue in the main menu](stickwalk/screenshots/continue.png) |

### Gameplay

| Main menu | Jumping |
| --- | --- |
| ![Main menu](stickwalk/screenshots/main-menu.png) | ![Jumping](stickwalk/screenshots/jump.png) |

### Mod menu

Press **L + Up** while playing to change speed, jump distance, time and weather.

| Mod menu | Live FPS graph |
| --- | --- |
| ![Mod menu](stickwalk/screenshots/mod-menu.png) | ![Live FPS graph](stickwalk/screenshots/fps-graph.png) |

### All 10 kinds of weather

![Every kind of weather in motion](stickwalk/screenshots/weather.gif)

| Clear | Sunny | Foggy |
| --- | --- | --- |
| ![Clear](stickwalk/screenshots/clear.png) | ![Sunny](stickwalk/screenshots/sunny.png) | ![Foggy](stickwalk/screenshots/foggy.png) |

| Snow | Snowstorm |
| --- | --- |
| ![Snow](stickwalk/screenshots/snow.png) | ![Snowstorm](stickwalk/screenshots/snowstorm.png) |

| Light rain | Medium rain | Heavy rain |
| --- | --- | --- |
| ![Light rain](stickwalk/screenshots/light-rain.png) | ![Medium rain](stickwalk/screenshots/medium-rain.png) | ![Heavy rain](stickwalk/screenshots/heavy-rain.png) |

| Storm | Tornado |
| --- | --- |
| ![Storm](stickwalk/screenshots/storm.png) | ![Tornado](stickwalk/screenshots/tornado.png) |

### Day and night

| Day | Afternoon |
| --- | --- |
| ![Day](stickwalk/screenshots/day.png) | ![Afternoon](stickwalk/screenshots/afternoon.png) |

| Night | Midnight |
| --- | --- |
| ![Night](stickwalk/screenshots/night.png) | ![Midnight](stickwalk/screenshots/midnight.png) |

### Options and About

| Options | Controls guide | About |
| --- | --- | --- |
| ![Options](stickwalk/screenshots/options.png) | ![Controls guide](stickwalk/screenshots/controls.png) | ![About](stickwalk/screenshots/about.png) |
