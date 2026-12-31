# Black3DS

Probably has bugs.

Black3DS is an unofficial native 3DS port of one DS game (English version, game code `IRBO`). It is not an emulator. The game's code is rebuilt for the 3DS, with stereo 3D, widescreen, a smarter battle AI and three save files. It is built on [Eidos](https://github.com/Project-Holon/eidos).

There is no ready-to-play download. The releases here contain source code only, and you build the game yourself from your own cartridge dump.

- [What it adds](#what-it-adds)
- [How well it runs](#how-well-it-runs)
- [Building](#building)
- [Installing](#installing)
- [Controls and settings](#controls-and-settings)
- [Moving a save to another 3DS](#moving-a-save-to-another-3ds)
- [Troubleshooting](#troubleshooting)
- [Tests](#tests)
- [Legal](#legal)

## What it adds

- Stereo 3D on the depth slider, and a 400-pixel widescreen view
- Three separate save files, and local wireless transfer between two systems
- Three extra difficulty levels with a new battle AI
- Battle Lab, for practice battles against the CPU or another player nearby
- Optional party-wide EXP, auto-run and instant text
- An optional stat editor in the summary screen, for EVs, IVs, nature and ability

## How well it runs

Most testing has been on an Old 3DS, which targets 30 fps in the field and up to 60 in battles and most menus. The New 3DS targets the full 60. Game speed is the same on both.

An Old 3DS doesn't always get there. With the 3D slider all the way up, recent field sessions ran between about 20 and 30 fps. Expect a hitch when you change rooms or a battle starts.

## Building

You need Linux, or WSL on Windows. On Ubuntu 24.04, install the tools with:

```bash
sudo apt install bash git tar build-essential python3 cmake ninja-build
```

You also need the [devkitPro](https://devkitpro.org/wiki/Getting_Started) 3DS toolchain and these three things:

| Variable | What it points to |
| --- | --- |
| `BLACK_ROM` | Your own unmodified dump of the English version. SHA-1 `26ad0b9967aa279c4a266ee69f52b9b2332399a5` |
| `EIDOS_SOURCE` | A Git checkout of Eidos that contains commit `f2ba5cfb1bd21a5ce98f2402139f8d1ed05c7ccd` |
| `ALETHEIA_SOURCE` | The source of [Aletheia](https://github.com/Project-Holon/aletheia) at commit `73a8e19a31751ae08141787e8a3be208fc60cce2`. Other versions don't work |

To get that version of Aletheia:

```bash
git clone https://github.com/Project-Holon/aletheia "$HOME/src/aletheia-main"
cd "$HOME/src/aletheia-main"
git checkout 73a8e19a31751ae08141787e8a3be208fc60cce2
```

Then, from this folder:

```bash
export EIDOS_SOURCE="$HOME/src/eidos"
export ALETHEIA_SOURCE="$HOME/src/aletheia-main"
export BLACK_ROM="$HOME/dumps/black.nds"
bash build.sh --check
bash build.sh
```

`--check` tells you if anything is missing or the wrong version, without building. The build works offline.

Output goes to a new folder in `~/black3ds-private`, and the script prints the path of the finished `Black3DS-Cards-SD.zip`. That zip contains game data, so don't share it.

You can change the defaults with `DEVKITPRO` (`/opt/devkitpro`), `BLACK_BUILD` (`~/black3ds-private`) and `JOBS` (`6`). Keep the build folder inside your Linux home folder. Building on a Windows drive doesn't work.

## Installing

**First time:** extract the SD zip to the root of your SD card. For sound, you also need your console's DSP firmware at `/3ds/dspfirm.cdc`.

**Updating:** back up `/3ds/Black3DS/saves/`, including the `trades` folder inside it. Then replace only `/3ds/Black3DS/Black3DS.3dsx`. Your saves and settings carry over.

Start Black3DS from the Homebrew Launcher.

## Controls and settings

| Where | Buttons | What it does |
| --- | --- | --- |
| Save file screen | Left / Right, or tap | Choose a file |
| Save file screen | A | Play |
| Save file screen | X, then hold A for a second | Delete the file |
| Field | X, then Y | Graphics settings |
| Field | X, then R | Difficulty |
| Field | X, then R, then L | Quality of Life settings |
| Anywhere | L + R + X | Switch between widescreen and 4:3 |
| Anywhere | Hold START + SELECT for two seconds | Quit |

Quitting doesn't save. Use X → Save first. Some scenes stay in 4:3 even with widescreen on.

### Difficulty

| Level | What changes |
| --- | --- |
| Original | Nothing |
| Smart | Trainers keep their teams but choose moves and switches better |
| Hard | The AI thinks two turns ahead. Story trainers get better moves, stats and items at the same levels |
| Expert | The AI thinks up to three turns ahead and saves a strong finisher for the end |

The AI doesn't look at your IVs. It works from your HP bar, the moves it has seen and estimates of the rest. In single battles it also learns how often you switch and which kinds of moves you use. That history stays on your console, in the `ai-*.dat` files. To reset it, close the game and delete them.

### Quality of Life

All of these start off, and they apply to all three save files.

| Setting | What it does |
| --- | --- |
| Party EXP Share | Everyone who fought gets full EXP, and healthy teammates who didn't get half. The held Exp. Share does nothing extra |
| Quick EXP Messages | Combines those EXP messages into one |
| Auto-Run | You run by default. Hold B to walk |
| Instant Text | Text appears at once. You still press A for the next page |
| Smooth Battles | On an Old 3DS, drops a slow battle to a steady 30 fps until it gets lighter |
| Summary Editor | Adds a tab to the summary screen for changing stats. See below |

### Summary editor

Open a summary, pick the tab with the sliders and use the stylus. You can set EVs (up to 255 each and 510 in total), IVs, nature and ability. Only abilities the species can have are offered. It works for your party and your boxes, but not for eggs.

Nothing changes until you press **Apply**, and nothing is permanent until you save in the game. Leaving the tab without Apply drops your changes. Back up your save first. An unusual ability can change back on evolution.

### Option files

To use one of these, put an empty file with that name and no extension in `/3ds/Black3DS/`. Delete it to go back.

| File | What it does |
| --- | --- |
| `fps30` | Targets 30 fps in the field on any model |
| `menus30` | Runs menus at 30 fps |
| `timings` | Writes performance numbers to `boot.log`, replacing the last one |
| `oldscenery`, `oldsound`, `cpulayers` | Go back to the older scenery, sound or menu code. Useful if something looks or sounds wrong |

Nothing is logged unless you ask for it.

## Moving a save to another 3DS

1. Turn on wireless on both systems and open the save file screen.
2. On the receiving system, choose an empty file and press Y.
3. On the sending system, swipe the save up and let go.
4. Check that both screens show the same four digits, then confirm on both.
5. Wait until both say it worked.

This moves the save. It doesn't copy it. If it gets interrupted, don't delete anything. Choose **Retry** on the sender and **Receive** or **Verify** on the same receiving system.

## Troubleshooting

- **Something looks or sounds wrong:** try the option files above and say which one fixed it.
- **The HOME button:** save before you press it. Suspending has only been tested in simulation.
- **It crashed or froze:** [open an issue](https://github.com/mooseymimes/Black3DS/issues) with your 3DS model, where you were and what you had just done. Add an empty `timings` file and attach `boot.log` if it happens again. Don't upload your game files.

## Tests

The tests run on Linux or WSL with GCC and Python. They don't need the game, but most need `EIDOS_SOURCE`. Two need `ALETHEIA_SOURCE` as well.

```bash
# Menus, battles, scenery and sound
python3 -B ctr/system/turnfix/test.py
python3 -B ctr/system/naturefix/test.py
python3 -B ctr/system/heapretry/test.py
python3 -B ctr/system/texcache/test.py
python3 -B ctr/system/lcdfast/test_native.py
python3 -B ctr/system/lcdfast/test_regions.py
python3 -B ctr/system/fifo/test_joint.py
python3 -B ctr/system/fifo/mesh_test.py
python3 -B ctr/system/texfast/test.py
python3 -B ctr/system/soundfast/test.py
python3 -B ctr/pica/test_battle_stage.py
python3 -B ctr/pica/test_backdrop.py
python3 -B ctr/pica/test_loose.py
python3 -B ctr/system/gxfast/test_grow.py
python3 -B ctr/wide/tests/run.py

# Summary editor
python3 -B ctr/qol/test_summary.py

# Save transfer
python3 -B ctr/slots/trade_test.py

# These two need ALETHEIA_SOURCE
python3 -B ctr/qol/test_field.py
python3 -B ctr/difficulty/tests/test_party_exp.py

# Frame pacing
for t in auto_cadence test pacing; do
  gcc -O2 -Ictr/present/tests "ctr/present/tests/$t.c" -pthread -lm -o "/tmp/$t" && "/tmp/$t"
done
```

The scripts in `ctr/wide/tests` that take a folder check a finished build. Give them the build folder that `build.sh` printed, for example `python3 -B ctr/wide/tests/menus.py ~/black3ds-private/cards.XXXXXXXX`.

## Legal

This is a fan project. It is not affiliated with Nintendo, Creatures, Game Freak or The Pokémon Company. This repository has no ROMs, game code, art, music, firmware or saves, and gives you no license to any of them.

Code from Eidos is under the [MIT license](Eidos-LICENSE.txt). Eidos and Aletheia have their own terms.
