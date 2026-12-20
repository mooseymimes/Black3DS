## Black3DS Save Cards · v0.1.0-rc.5

This source-only release fixes a crash when opening the **Trainer Card** from the badge screen. Some menus store their actions in a different game module from the one that runs them. Black3DS now resolves those actions when the menu opens, updates or closes.

The update also corrects graphics memory access in Pokédex search, screen fades, sprite transfers and the Mystery Gift album. It includes the [Pokémon Summary fix from rc.4](https://github.com/mooseymimes/Black3DS/releases/tag/v0.1.0-rc.4), all difficulty levels and Party EXP Share.

### Update from rc.3 or rc.4

1. Download **Black3DS-Cards-v0.1.0-rc.5-source.zip** and follow the [local build instructions](https://github.com/mooseymimes/Black3DS/blob/v0.1.0-rc.5/README.md#build-locally). Supply your own unmodified English cartridge dump, the pinned Eidos checkout, compatible Aletheia sources and the Linux or WSL toolchain.
2. Back up the entire `/3ds/Black3DS/saves/` folder, including `trades/`.
3. With matching game data, replace only `/3ds/Black3DS/Black3DS.3dsx` with the executable from your local build. Keep your existing saves and settings.

### Verification

The previous build jumped to a DS address when opening the Trainer Card. Azahar reproduced the same fault address and return address seen on hardware. The ARM11 build passed two replays through the badge screen and Trainer Card. Checks also covered opening the Bag, Options, Pokédex list and save prompt.

Regression tests covered menu callbacks, screen registers, palette updates, sprite transfers and video memory banks. Pokédex search and the Mystery Gift album were checked in generated code. Physical console gameplay, HOME Menu stability and the earlier battle horizon changes still need hardware confirmation. Save before trying HOME.
