# Black3DS

Probably has bugs.

Black3DS brings a native ARM11 build of Pokémon Black to Nintendo 3DS using the Eidos runtime. This experimental release contains the 3DS port, the Hard AI engine and local build tools. You supply your own English cartridge dump and compatible Eidos and Aletheia sources.

## What's in this version

- **Save Cards** gives three adventures independent save files. Each card shows trainer details, badges, progress and party information.
- **Save transfers** move a complete save between two nearby systems. The sender swipes up and both players confirm the transfer.
- **Battle depth** keeps the player's side at its original depth, increases the distance to the opponent and keeps dialogue and health bars at screen depth.
- **Widescreen effects** let rain, sunlight and other battle particles reach the sides of the top screen. Field weather keeps its original texture scale and scrolling speed. Supported moves draw their scrolling backgrounds across the wide view.
- **Battle Lab** supports solo and local battles. Its CPU options are Easy, Original, Smart, Hard and Expert.
- **HOME handling** prepares a 2D preview and releases cached read-only game files before suspension. It reopens the active files before gameplay resumes.

**Hardware checks** — This version changes how the 3DS samples the battle horizon to address small dark specks. The emulator did not reproduce the reported dots. The horizon change and the previous HOME Menu crash fix still need hardware confirmation. Save before testing HOME. To exit directly, finish an in-game save and hold **START + SELECT** for two seconds.

## Build locally

Use Linux or WSL with Git, Bash, tar, GCC, Python 3.11 or later, CMake, Ninja and a devkitPro 3DS toolchain. The build uses devkitARM, libctru, citro3d, picasso, smdhtool and 3dsxtool. Use a filesystem with symbolic links for the working directory.

| Input | Expected local content |
| --- | --- |
| `BLACK_ROM` | Unmodified English Black, game code `IRBO`, SHA-1 `26ad0b9967aa279c4a266ee69f52b9b2332399a5` |
| `EIDOS_SOURCE` | A local Eidos Git checkout at `f2ba5cfb1bd21a5ce98f2402139f8d1ed05c7ccd` |
| `ALETHEIA_SOURCE` | A compatible local Aletheia source tree with `src`, `layout`, `tools` and `LICENSE`. The tested layout file `layout/function_addrs.tsv` has SHA-256 `7b887cf017f862cc2841288deeebbf2b00403d04c5d5f6d3d4aaf7fa93697727`. |

Hard AI lives in `ctr/difficulty/hard/`. The build generates move data, identifiers, upgraded trainer teams and Battle Lab tables from your cartridge data. It needs only the original dump.

Run these commands from the release folder, substituting your own paths.

```bash
export DEVKITPRO=/opt/devkitpro
export EIDOS_SOURCE="$HOME/src/eidos"
export ALETHEIA_SOURCE="$HOME/src/aletheia-main"
export BLACK_ROM="$HOME/dumps/black.nds"
export BLACK_BUILD="$HOME/black3ds-private"
JOBS=6 bash build.sh
```

Each run creates a fresh directory below `BLACK_BUILD` and prints the path to `port/Black3DS-Cards-SD.zip`. Keep all generated output private. It includes extracted game files and a game-specific executable.

With `EIDOS_SOURCE` set, run `python3 -B ctr/wide/tests/run.py` to check stereo projection, weather sprites and scrolling backgrounds on Linux or WSL. These tests use synthetic scenes and need no cartridge data.

## Install and play

1. Back up the entire `/3ds/Black3DS/saves/` folder, including the `trades/` subfolder, before updating.
2. For a new install, extract your locally built SD package to the SD card root. If you already have the matching data, replace only `/3ds/Black3DS/Black3DS.3dsx` with the new executable.
3. For audio use your own system's DSP firmware at `/3ds/dspfirm.cdc`. Launch Black3DS through Homebrew Launcher.
4. Select **Save Cards / New Game**. Use left and right or tap a card. Press **A** to play and use **X → Save** in-game to record progress. File 01 keeps the legacy save. **X** on a card opens the delete prompt. Hold **A** for one second to confirm.

In the field press **X**, then **Y** for Graphics or **R** for Difficulty. The 3D slider controls depth. **L + R + X** switches between widescreen and 4:3.

Use **Screen → Wide** for the new effects. Scenes that depend on a flat backdrop, a display capture or a complex screen mask can still use 4:3. The lower screen keeps its normal layout.

| Main game difficulty | How it plays |
| --- | --- |
| Original | Default game logic and teams |
| Smart | Predicts switches, compares damage and coordinates double battles with the original teams |
| Hard | Adds improved moves, IVs, held items and supplies while keeping trainer levels and species |
| Expert | Adds checks for priority, two-attack finishes and likely switch-ins |

### Move an adventure

Enable local wireless and open Save Cards on both systems. Select an empty card on the receiver and press **Y**. On the sender, swipe the saved card up and release. Match the four digits before confirming on both systems. Wait for both screens to report success. Reverse the roles to move it back.

If interrupted after the sender locks the save, keep both SD cards intact. Use **Retry** on the sending card and **Receive** or **Verify** on the original receiving system. Do not delete pending transfer files. The sender retires its copy after the receiving system acknowledges delivery.

## Run regression checks

The following checks use synthetic or locally generated test data.

```bash
gcc -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined \
  ctr/present/tests/home.c -o /tmp/black3ds-home
/tmp/black3ds-home
SANITIZE=1 python3 -B ctr/system/fsretry/test_share.py
python3 -B ctr/slots/trade_test.py
```

## Distribution

This independent port has no affiliation with Nintendo, Creatures, Game Freak or The Pokémon Company. The release excludes game sources, ROMs, images, music, game tables, compiled programs, firmware, saves and diagnostic captures. Eidos-derived code carries the [Eidos MIT notice](Eidos-LICENSE.txt). The separately supplied projects retain their respective terms. No license to game content is included.
