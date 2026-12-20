## Changes on main since v0.1.0-rc.6

- SD performance logging is now opt-in. A normal launch preserves any previous `boot.log`, including when `fps30` is present. Use `timings` for a local log or the Homebrew Launcher netloader for Wi-Fi profiling. See the [launch options](README.md#install-and-play).
- The Old 3DS and original 2DS default to a 30 FPS field target. Game logic still targets 60 updates per second. Smooth Battles can adjust the display rate during sustained slowdowns.
- The PICA200 now draws more menu layers directly. Party and Summary reuse unchanged graphics and preload data for transitions. Field and battle rendering reuse more geometry.
- The Difficulty menu adds Auto-Run, Instant Text, Quick EXP Messages and Smooth Battles under Quality of Life.

Build locally with your own inputs. Existing installations with matching game data can replace just `/3ds/Black3DS/Black3DS.3dsx`. Keep your saves and settings in place.

## Black3DS Save Cards · v0.1.0-rc.6

This source-only update fixes two ways that loading graphics could write to an invalid address. One affected small texture fragments at a video memory boundary. The other affected graphics loads when direct memory access (DMA) was disabled. Both now copy data to the correct video memory pages.

It includes the [Trainer Card and menu fixes from rc.5](https://github.com/mooseymimes/Black3DS/releases/tag/v0.1.0-rc.5), the Pokémon Summary fix, all Hard AI difficulty levels and Party EXP Share.

### Update from rc.3, rc.4 or rc.5

1. Download **Black3DS-Cards-v0.1.0-rc.6-source.zip** and follow the [local build instructions](https://github.com/mooseymimes/Black3DS/blob/v0.1.0-rc.6/README.md#build-locally). Supply your own unmodified English cartridge dump, the pinned Eidos checkout, compatible Aletheia sources and the Linux or WSL toolchain.
2. Back up the entire `/3ds/Black3DS/saves/` folder, including `trades/`.
3. With matching game data, replace only `/3ds/Black3DS/Black3DS.3dsx` with the executable from your local build. Keep your existing saves and settings.

### Verification

Regression tests reproduced both invalid writes on rc.5 and passed on rc.6. They also checked 3,032 callback entries across 17 game modules.

The ARM11 build passed 14 Azahar replays covering PC storage, evolution, move learning, Day Care, shopping, Pokédex entries and search, the Hall of Fame and battle transitions with stereo on and off. The tests used disposable saves and shortcuts to reach those screens, skipping the intervening story events.

Neither write has been linked to a specific crash on hardware. HOME suspend and resume passed simulated tests only. The HOME Menu and battle horizon still need hardware confirmation. Save before trying HOME.
