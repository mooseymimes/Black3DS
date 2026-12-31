# Changelog

## v0.1.0-rc.12

**Fixed**

- The build could fail near the end with "ninja: build stopped". The README didn't say which version of Aletheia to use, and `build.sh` accepted one with source files that don't compile. The README now names the exact version and shows how to get it, and `build.sh --check` stops right away if you have a different one.

**Changed**

- The build now uses Aletheia at commit `73a8e19a31751ae08141787e8a3be208fc60cce2`. **If you built an earlier release, you need to update your Aletheia folder.** The [build steps](README.md#building) show how.

**Good to know**

- The game plays the same as rc.11. If you already have rc.11 running, you don't need to rebuild.
- Checked on a New 3DS, including battles, saving and loading. On an Old 3DS this version has only been checked in an emulator so far.
- Saves from rc.11 work in this version, and the other way round.

## v0.1.0-rc.11

**Fixed**

- The game could quit to the Homebrew Launcher after you lost a battle and blacked out. Every music change asked for a new 512 KB block of memory, and when memory was nearly full there was no room for one. The port now keeps that block and uses it again.

**Changed**

- The game has about 11 MB more free memory. The port set aside 16 MB for the DS's own memory, as much as a DSi has, but this game runs in DS mode and only uses a small part of it. The rest now goes to the game. It takes slightly less memory from the console than before.
- With a `timings` file, `boot.log` now also shows how much memory the console has left.

**Good to know**

- Checked on an Old 3DS, including losing a battle and playing on afterwards. On a New 3DS it has only been checked in an emulator so far.

## v0.1.0-rc.10

**Fixed**

- The game could freeze during battle moves with lots of effects, such as Superpower. This happened on both the Old and New 3DS and was a bug in rc.9. Its fix for flickering shadows sent some battle effects to the graphics chip as dozens of tiny draws in a row, which could lock it up. Battles now draw their effects the way they did before rc.9.

**Good to know**

- If you're on rc.9, please update.
- This fix was checked on an Old and a New 3DS, with long battles and big moves. The shadow fix from rc.9 still works outside battles.

## v0.1.0-rc.9

**Fixed**

- In a new game, scenery could turn into garbled shapes when you first went outside after the two opening battles. The port ran out of room for a large list of shapes and drew the wrong ones. It now reserves that room at startup.
- On a New 3DS, shadows under characters could flicker, and a large dark triangle could flash across the room. Shadows and other small see-through shapes are now drawn in a way that avoids this.
- Battlers, shadows and field sprites could turn into solid white shapes when the game ran short of memory, and stay that way. Old pictures and caches are now freed, and the picture is tried again.
- Natures had no effect on stats. They now raise and lower stats as they should. Existing stats are corrected the next time the game recalculates them, such as at a level up.
- Distance haze no longer covers the middle of nearby trees in the first town.
- Moves with a full-screen picture stay on the GPU instead of dropping to the slow 2D renderer.

**Added**

- [Summary editor](README.md#summary-editor) for EVs, IVs, nature and ability. It is a Quality of Life setting and starts off.

**Good to know**

- The fixes for garbled scenery and flickering shadows were checked on a New 3DS. Most of the rest has only been checked in an emulator.
- Going back to an older version after turning the summary editor on can reset your difficulty and Quality of Life settings.
- Haze costs slightly more than before in places with many trees.

## v0.1.0-rc.8

**Fixed**

- Some battles got stuck so that only the opponent moved, until you restarted the game. The port kept a list of eight battlers and never cleared it, so after enough different battles the opponent took your slot.
- Building interiors near a wall no longer drop to the slower 4:3 view.
- Sunlight in the first town now reaches the left edge of the wide screen.

**Faster on the Old 3DS**

- The party, summary, bag, Pokédex and options screens now target 60 fps instead of 30. They only redraw what changed.
- Outdoor scenery stays in GPU memory instead of being rebuilt by the CPU every frame.
- The 3DS sound chip now plays most notes. In the field this cut the time spent on sound by more than half. It sounds very close to the old mixer but not identical.
- The title screen is drawn by the GPU. It went from about 11 fps to about 25.
- The game no longer waits for the GPU to finish each frame.
- Changing rooms reads less from the SD card, and textures load faster.

**Added**

- `menus30`, `oldscenery` and `oldsound` [option files](README.md#option-files), in case the new code causes trouble.

**Good to know**

- The menu speed and the battle fix have only been checked in an emulator. The battle bug was forced to happen there, not reached by normal play.
- Changing rooms and starting a battle can still cause a hitch.

## v0.1.0-rc.7

- `boot.log` is no longer written unless you add a `timings` file.
- The Old 3DS targets 30 fps in the field by default.
- More menus are drawn by the GPU.
- Added Auto-Run, Instant Text, Quick EXP Messages and Smooth Battles.

## v0.1.0-rc.6

- Fixed two bugs where loading graphics could write to the wrong memory.

## v0.1.0-rc.5

- Fixed a Trainer Card crash and wrong menu graphics.

## v0.1.0-rc.4

- Fixed a crash when opening a party member's summary.

## v0.1.0-rc.3

- Added Party EXP Share and improved the battle AI.

## v0.1.0-rc.2

- Weather and battle effects now fill the wide screen.

## v0.1.0-rc.1

- First release.
