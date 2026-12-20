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
- **Quality of Life** also includes Auto-Run, Instant Text, Quick EXP Messages and Smooth Battles.
- **Graphics and menus** reuse scenery vertices across repeated objects and keep unchanged parts of menu screens in memory. The PICA200 can transform compatible animated meshes in either stereo or 2D mode. It can also scale and rotate both screens together on busy menu frames.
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

On an Old 3DS or original 2DS, a normal SD launch targets 30 displayed frames per second in the field and up to 60 in battle. Game logic and input still target 60 updates per second. The New 3DS family keeps its existing full-rate default. Actual frame rates depend on the scene.

**SD logging is off by default.** An ordinary launch leaves any existing `boot.log` untouched. Game saves, settings and crash reports still work. The following optional files go in `/3ds/Black3DS/`. Use empty files without extensions and remove them to restore the defaults.

| Files | Behavior on an SD launch |
| --- | --- |
| `fps30` | Target 30 field frames per second without logging. |
| `timings` | Record performance with full-rate field rendering. |
| `timings` and `fps30` | Record performance with a 30 FPS field target. |
| `diagnostics` | Enable test captures and logging. Use a separate test profile. |

A profiled SD launch replaces `boot.log` and records timing reports every 300 game updates. Copy it before the next profiled launch if you want to keep it.

For **Wi-Fi profiling**, press **Y** in Homebrew Launcher and send the executable from a PC with a 3dslink sender that accepts console logs. This streams reports to the PC without writing `boot.log` unless `timings` is present. Opening an executable installed by FTP is a regular SD launch.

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

### Quality of Life

In the field, press **X → R → L** or tap **More** on the Difficulty screen. Tap a row to toggle it, or choose with **↑/↓** and toggle with **←/→** or **Y**. Press **A** to apply, **B** to cancel, or **L** to return to Difficulty. Pressing **Y** on the main Difficulty screen still toggles Party EXP Share.

These preferences apply across Save Cards on this console. Existing difficulty and Party EXP settings carry over. Each new option starts off.

| Setting | Effect |
| --- | --- |
| Party EXP Share | Each healthy participant earns full level-scaled EXP. Each healthy reserve earns half, with a minimum of one point when eligible. |
| Quick EXP Messages | With Party EXP Share on, two or more ordinary gains from a defeated opponent share one message showing the count and combined EXP. Bonus messages, level-ups and move choices stay separate. |
| Auto-Run | Run where the game allows it. Hold **B** to walk. |
| Instant Text | Print ordinary text in batches. Page prompts, scripted pauses, scrolling and special text speeds still work. |
| Smooth Battles | On Old 3DS and original 2DS, repeated slow frames temporarily switch the battle display to one render every two updates. Full-rate drawing resumes once the scene gets cheaper to draw. |

Party EXP Share applies to wild and trainer battles. The held Exp. Share adds no extra payout in this mode. Eggs and fainted Pokémon are excluded. The usual level cap, training bonuses, effort values and level-up prompts still apply. Battle Lab and local battles do not award story EXP.

Field data can stay in memory across battles and full-screen menus. The cache uses up to 248 KiB of extra memory for three large archive reads and falls back to SD reads when that memory is unavailable.

### Rendering

The renderer shares work between the ARM11 and PICA200. The CPU interprets game graphics commands, checks visibility, sorts draws and prepares materials. Repeated placements of a rigid mesh can share one GPU vertex range. Each placement keeps its own draw and camera offset. For eligible animated meshes, the vertex shader uses joint matrices and applies per-eye depth. The renderer keeps the CPU path when a pose could introduce rounding differences, a material needs software effects or a draw is incomplete.

On the touch screen, Graphics and Difficulty cover the running game's display. They skip hidden display work and refresh when their settings change.

On supported frames the PICA200 draws layers in Party, Summary, Bag, Pokédex, Options and the front of the Trainer Card. The game reuses unchanged tiles and sprites and preloads Party and Summary data. It falls back to software for unsupported effects. To compare a visual issue with the previous renderer, create an empty `/3ds/Black3DS/cpulayers` file and relaunch. Remove it to restore GPU menu layers.

Compatible static scenery can skip repeated graphics command processing. Battles reuse geometry for translated poses and batch more floor and sprite draws.

### Move an adventure

Enable local wireless and open Save Cards on both systems. Select an empty card on the receiver and press **Y**. On the sender, swipe the saved card up and release. Match the four digits before confirming on both systems. Wait for both screens to report success. Reverse the roles to move it back.

If interrupted after the sender locks the save, keep both SD cards intact. Use **Retry** on the sending card and **Receive** or **Verify** on the original receiving system. Do not delete pending transfer files. The sender retires its copy after the receiving system acknowledges delivery.

## Run regression checks

The following checks use synthetic or locally generated test data.

```bash
gcc -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined \
  ctr/present/tests/home.c -o /tmp/black3ds-home
/tmp/black3ds-home
for test in auto_cadence objects bands dual_lcd report_batch report_writer; do
  gcc -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined \
    "ctr/present/tests/$test.c" -pthread -lm -o "/tmp/black3ds-$test" && "/tmp/black3ds-$test"
done
gcc -std=c11 -O1 -Wall -Wextra -no-pie -fsanitize=address,undefined -Ictr \
  ctr/system/fifo/test_instances.c -o /tmp/black3ds-instances
/tmp/black3ds-instances
# Requires EIDOS_SOURCE pointing to the unmodified Eidos source used for the build
python3 -B ctr/system/fifo/test_joint.py
SANITIZE=1 python3 -B ctr/system/lcdfast/test_regions.py
SANITIZE=1 python3 -B ctr/system/lcdfast/test_native.py
python3 -B ctr/system/fsretry/test_sprint_delay.py
SANITIZE=1 python3 -B ctr/system/fsretry/test_share.py
python3 -B ctr/slots/trade_test.py
# Requires the same ALETHEIA_SOURCE as the build
python3 -B ctr/qol/test_field.py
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
