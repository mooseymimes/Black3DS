## Black3DS Save Cards · v0.1.0-rc.2

**Source-only prerelease.** Download the source archive and follow the README to build your own SD package on Linux or WSL. You need an English IRBO cartridge dump, a compatible Eidos checkout, Aletheia sources and devkitPro. Hard AI source and table generators are included. Game content and the playable executable stay on your machine.

### Widescreen changes since rc.1

- Rain, sunlight and other battle particles can cross the original screen edges. Health bars and text stay in place.
- Field weather extends into both sides of the wide view. Scrolling textures keep their scale and speed, and sprites can appear beyond the original frame.
- Supported moves can draw their scrolling background across the full width. Message panels retain their normal size.
- The battle horizon now uses vertical texture clamping to address dark specks. Clouds still scroll horizontally.

This version keeps the three save cards, swipe-to-send local transfers, stereo depth adjustments and HOME handling. Original, Smart, Hard and Expert remain available in the main game. Battle Lab also offers Easy.

### Before you update

Back up the complete `3ds/Black3DS/saves/` directory, including pending transfers. Keep all generated files, the compiled program, cartridge data and saves private.

### Verification and limitations

A clean source build reproduced the executable installed on both test consoles byte for byte. Emulator captures showed the extended battle and field weather. Host tests covered stereo projection, weather sprite handling and scrolling backgrounds.

The emulator did not reproduce the dark dots reported on a physical 3DS. The horizon change still needs hardware confirmation. Flat scenes, display captures and some transitions can still use 4:3.

Previous builds could crash inside HOME Menu. The new file-handling change needs confirmation on hardware. Save your progress before trying HOME. Hold **START + SELECT** for two seconds after saving to exit directly.
