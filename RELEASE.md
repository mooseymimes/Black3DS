## Black3DS Save Cards · v0.1.0-rc.3

**Source-only prerelease.** This update adds Party EXP Share, changes how opponents plan turns and improves random teams in Battle Lab.

### Party EXP Share

Open the field menu with **X**, press **R** for Difficulty, then press **Y** or tap **Party EXP Share** under **Quality of Life**. Press **A** to apply or **B** to cancel.

The option starts off and applies across Save Cards. When enabled, each eligible participant earns full level-scaled EXP and each eligible reserve earns half. Eggs and fainted Pokémon are excluded. The held Exp. Share gives no additional payout. Battle Lab and local battles leave story EXP unchanged.

### Battle AI and Battle Lab

- Smart, Hard and Expert estimate opposing stats and learn from moves, ability announcements and item activations. Solo opponents remember general play habits between battles. Each adventure and the solo Lab have separate history files.
- Hard looks two turns ahead in singles. Expert looks up to three turns ahead, weighs alternative replies and considers which teammates to save for the endgame.
- In doubles, Hard and Expert compare pairs of moves, targets and switches. In Partner mode, Smart and above can account for the action you chose.
- Random teams take type coverage, team roles, weather, Trick Room and friendly fire into account. Quick solo matches give each side the same number of Pokémon.
- The damage estimates now account for more weight-based attacks, Hidden Power and temporary ability effects. Unusual interactions can still be approximate.

### Build and update

Download **Black3DS-Cards-v0.1.0-rc.3-source.zip** and follow the [build instructions](https://github.com/mooseymimes/Black3DS/blob/v0.1.0-rc.3/README.md#build-locally). Hard AI and all difficulty levels are included. Supply your own unmodified English Black cartridge dump, the pinned Eidos checkout, compatible Aletheia sources and the Linux or WSL build tools. Run `bash build.sh --check` before compiling.

Back up the entire `/3ds/Black3DS/saves/` folder, including `trades/`. If you already have the matching game data, replace only `/3ds/Black3DS/Black3DS.3dsx` with your locally built executable.

### Verification and known issues

The clean ARM11 build matched the executable transferred to both test consoles. Expert singles and Partner battles returned to the Lab in Azahar. Host tests covered 504 comparisons with the original EXP calculation, all 615 trainer teams, AI decisions, menu controls and local battle synchronization.

Gameplay on hardware still needs confirmation, including HOME Menu stability and the battle horizon fix from rc.2. Save before trying HOME. To exit directly after saving, hold **START + SELECT** for two seconds.
