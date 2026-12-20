## Black3DS Save Cards · v0.1.0-rc.4

This source-only release fixes a crash when opening **Pokémon → Summary** from the party screen. It also corrects how the port reads display settings and copies ribbon graphics. All difficulty levels and Party EXP Share from [rc.3](https://github.com/mooseymimes/Black3DS/releases/tag/v0.1.0-rc.3) remain available.

### Update from rc.3

1. Download **Black3DS-Cards-v0.1.0-rc.4-source.zip** and follow the [local build instructions](https://github.com/mooseymimes/Black3DS/blob/v0.1.0-rc.4/README.md#build-locally). You need your own unmodified English cartridge dump, the pinned Eidos checkout, compatible Aletheia sources and the Linux or WSL build tools.
2. Back up the entire `/3ds/Black3DS/saves/` folder, including `trades/`.
3. If you have the matching rc.3 game data, replace only `/3ds/Black3DS/Black3DS.3dsx` with the executable from your local build. Keep your existing saves and settings.

### Verification

Azahar logged 40 invalid memory accesses on the original route through Summary and Stats. The new build opened Summary twice and returned to the overworld both times with zero invalid accesses. A separate regression test covers the text colors, both display registers, ribbon graphics and sprite transfers across video memory pages.

The ARM11 build and the widescreen, stereo and weather checks passed. Gameplay on a physical 3DS still needs confirmation. The earlier HOME Menu and battle horizon changes also await hardware confirmation. Save before trying HOME.
