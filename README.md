# Black3DS

Probably has bugs.

Black3DS brings a native ARM11 build of Pokémon Black to Nintendo 3DS using the Eidos runtime. This experimental release contains the 3DS port, the Hard AI engine and local build tools. You supply your own English cartridge dump and compatible Eidos and Aletheia sources.

## What's in this version

- **Save Cards** gives three adventures independent save files. Each card shows trainer details, badges, progress and party information.
- **Save transfers** move a complete save between two nearby systems. The sender swipes up and both players confirm the transfer.
- **Battle depth** keeps the player's side at its original depth, increases the distance to the opponent and keeps dialogue and health bars at screen depth.
- **Widescreen effects** let rain, sunlight and other battle particles reach the sides of the top screen. Field weather keeps its original texture scale and scrolling speed. Supported moves draw their scrolling backgrounds across the wide view.
- **Battle Lab** supports solo and local battles. Its CPU options are Easy, Original, Smart, Hard and Expert.
- **Party EXP Share** is an optional setting under Difficulty → Quality of Life. Everyone who fought earns full EXP. Eligible teammates who sat out earn half.
- **HOME handling** prepares a 2D preview and releases cached read-only game files before suspension. It reopens the active files before gameplay resumes.

**Hardware checks** — This version changes how the 3DS samples the battle horizon to address small dark specks. The emulator did not reproduce the reported dots. The horizon change and the previous HOME Menu crash fix still need hardware confirmation. Save before testing HOME. To exit directly, finish an in-game save and hold **START + SELECT** for two seconds.

## Build locally

The source ZIP includes Hard AI and all difficulty levels. To build a playable SD package, you need a build environment and the three local inputs below. The script runs offline once you have them.

1. Use Linux or WSL on Windows. Keep the private build folder under your Linux home directory so symbolic links work.
2. Install the host tools Bash, Git, tar, GCC, Python 3.11+, CMake 3.16+ and Ninja. On Ubuntu 24.04 in WSL, use `sudo apt install bash git tar build-essential python3 cmake ninja-build`.
3. Set up the devkitPro 3DS toolchain. It supplies the ARM compiler (devkitARM), the 3DS libraries (libctru and citro3d), and the shader and packaging tools (picasso, smdhtool and 3dsxtool). The desktop GCC builds a small extractor that runs on your PC.

| Input | Expected local content |
| --- | --- |
| `BLACK_ROM` | Unmodified English Black, game code `IRBO`, SHA-1 `26ad0b9967aa279c4a266ee69f52b9b2332399a5` |
| `EIDOS_SOURCE` | A local Eidos Git checkout at `f2ba5cfb1bd21a5ce98f2402139f8d1ed05c7ccd` |
| `ALETHEIA_SOURCE` | A compatible local Aletheia source tree with `src`, `layout`, `tools` and `LICENSE`. The tested layout file `layout/function_addrs.tsv` has SHA-256 `7b887cf017f862cc2841288deeebbf2b00403d04c5d5f6d3d4aaf7fa93697727`. |

The build generates move data, species estimates, upgraded trainer teams and Battle Lab tables from the original dump. You can skip the separate Hard project, a patched ROM, an emulator, and Nintendo's SDK. A console and DSP firmware are only needed to play on hardware with sound.

Run these commands from the release folder, substituting your own paths.

```bash
export EIDOS_SOURCE="$HOME/src/eidos"
export ALETHEIA_SOURCE="$HOME/src/aletheia-main"
export BLACK_ROM="$HOME/dumps/black.nds"
bash build.sh --check
bash build.sh
```

`--check` lists missing tools or inputs and checks the cartridge hash and workspace permissions without compiling. The build defaults to `DEVKITPRO=/opt/devkitpro`, `BLACK_BUILD=$HOME/black3ds-private` and `JOBS=6`. Override these only if needed.

Each build creates a fresh directory below `BLACK_BUILD` and prints the path to `port/Black3DS-Cards-SD.zip`. Keep all generated output private. It includes extracted game files and a game-specific executable.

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
| Smart | Compares damage, predicts switches and looks for combinations with the original teams |
| Hard | Projects two turns in singles and evaluates paired actions in doubles. Story trainers get upgraded moves, IVs, held items and supplies at their original levels |
| Expert | Projects up to three turns in singles, weighs alternative replies and tries to preserve a late-game finisher |

Smart, Hard and Expert use a visible HP bar, estimated stats, likely attacks and moves seen in battle. They can learn from ability announcements and held item activations. Projections use expected damage and selected effects, and stop when an active Pokémon faints. Some unusual interactions remain approximate.

Battle Lab ranks random teams for coverage, complementary roles, weather, Trick Room and doubles safety. In Partner battles, your CPU teammate can account for your chosen move, target or switch. The local battle protocol still sends each trainer's final actions.

Solo opponents adapt to recent switching and move patterns. The small `ai-card1.dat` through `ai-card3.dat` files hold aggregate counts and a trainer ID for each adventure. Solo Lab uses `ai-lab.dat`. These files stay on that console. Delete them with the game closed to reset the history. Revealed moves, items and abilities are forgotten after each battle.

### Party EXP Share

Open the field menu with **X**, press **R**, then tap **Party EXP Share** under **Quality of Life** or press **Y**. Press **A** to apply or **B** to cancel. The preference applies across Save Cards and defaults to off. Old difficulty settings still load.

When enabled, each healthy participant gets full level-scaled EXP and each healthy reserve gets half, with a minimum of one point when eligible. The held Exp. Share adds no extra payout. Eggs and fainted Pokémon are excluded. The usual level cap, training bonuses, effort values and level-up prompts still apply. Battle Lab and local battles do not award story EXP.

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
# Requires the same ALETHEIA_SOURCE as the build
python3 -B ctr/difficulty/tests/test_party_exp.py
# Use the private workspace printed by build.sh
python3 -B ctr/wide/tests/status.py "$HOME/black3ds-private/cards.XXXXXXXX"
python3 -B ctr/wide/tests/textures.py "$HOME/black3ds-private/cards.XXXXXXXX"
python3 -B ctr/wide/tests/callbacks.py "$HOME/black3ds-private/cards.XXXXXXXX"
python3 -B ctr/wide/tests/process.py "$HOME/black3ds-private/cards.XXXXXXXX"
python3 -B ctr/wide/tests/menus.py "$HOME/black3ds-private/cards.XXXXXXXX"
python3 -B ctr/difficulty/tests/test_observations.py "$HOME/black3ds-private/cards.XXXXXXXX"
```

## Distribution

This independent port has no affiliation with Nintendo, Creatures, Game Freak or The Pokémon Company. The release excludes game sources, ROMs, images, music, game tables, compiled programs, firmware, saves and diagnostic captures. Eidos-derived code carries the [Eidos MIT notice](Eidos-LICENSE.txt). The separately supplied projects retain their respective terms. No license to game content is included.
