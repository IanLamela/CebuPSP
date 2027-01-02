# CebuPSP

PSP homebrew games. Each game has its own folder. The owner is not a
programmer: explain things in plain words, without git jargon.

## Current focus: the browser version

The owner has put the PSP version on hold (2027-01-02, at StickWalk 2.2.0). Until
they say otherwise, make changes for the browser version only (`stickwalk/web/`):

- Rebuild `web/index.html` with `web/build.sh`. Do not rebuild `EBOOT.PBP` or the
  `-PSP.zip`, and do not ask for PSP tests.
- Put the minor changes the owner asks for live without asking first (their
  standing approval, 2027-01-02): once every test passes, merge into `main`, push,
  and check that the public page serves the new build. Ask before going live only
  for a huge change, for removing something, or if a test fails.
- Keep version numbers small: changes asked for together share one number, and a
  small fix only raises the last digit.
- Whenever an update is done, send the owner the direct link:
  https://ianlamela.github.io/CebuPSP/stickwalk/web/ and say whether the update is
  live there yet.
- `src/game.c` and `src/audio.c` are shared with the PSP. Keep them compiling for
  both, so the PSP version can be picked up again later.

## Versioning

- Every change to a game gets a new version number, no matter how small.
  Claude picks the number and tells the owner what it is.
  - Small fix or tweak: 1.0.0 -> 1.0.1
  - New feature: 1.0.1 -> 1.1.0
  - Huge change: 1.1.0 -> 2.0.0
- If the owner asks to keep the current number, keep it and add the changes to
  that version's entry.
- Update the in-game change log too (`versions` in `stickwalk/src/game.c`).
- Add each version to the game's `CHANGELOG.md` in the same commit.
- Rebuild `EBOOT.PBP` and the `-PSP.zip` in the same commit, so the
  download always matches the source.
- Changes that do not touch a game (notes like this one) need no new version.

## Workflow

- Work on a branch. Merge into `main` only after the owner says so (minor browser
  changes are approved already, see above), ideally
  once they have tried the build on their PSP (custom firmware ARK-5).
- Claude Code sessions may not be able to create GitHub releases. If so, give
  the owner a prefilled "new release" link and the steps to publish.

## Release descriptions

Every public release must include, in plain words:

- What is new since the last public release
- Optimization and performance changes, saying where any numbers were measured
- The full controls table, including the mod menu
- How to install
- That it was tested on a real PSP-3000 (the owner's, with ARK-5), near the top,
  once the owner has tried that version on it. Say which numbers come from
  PPSSPP.
