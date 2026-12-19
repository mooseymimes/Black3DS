## Black3DS Save Cards · v0.1.0-rc.1

**Source-only prerelease.** Download the source archive and follow the README to build your own SD package on Linux or WSL. You need an English IRBO cartridge dump, a compatible Eidos checkout, Aletheia sources and devkitPro. Hard AI source and table generators are included. Game content and the playable executable stay on your machine.

### Highlights

- Three independent save cards with trainer and party previews, a new game option and hold-to-delete confirmation.
- Swipe a saved card up to move a complete adventure over local wireless. Both players confirm the code. The sender retires its copy after delivery. Interrupted transfers can be retried on the original two systems.
- Extra stereo separation toward the opponent and background. The player's depth stays unchanged in normal battle views, with both health bars and the dialogue fixed at screen depth.
- Original, Smart, Hard and Expert in the main game. Battle Lab adds Easy for practice. All levels are included.
- HOME suspension releases cached read-only game archives and restores active readers before gameplay continues. The suspended preview is in 2D.

### Before you update

Back up the complete `3ds/Black3DS/saves/` directory, including pending transfers. Keep all generated files, the compiled program, cartridge data and saves private.

### Verification and limitations

A clean local build regenerated the game-specific data and reproduced the tested executable byte for byte. Nine simulated suspend and resume cycles passed. The transfer protocol passed paired tests with simulated wireless faults.

Previous builds could crash inside HOME Menu. The new file-handling change needs confirmation on hardware. Save your progress before trying HOME. Hold **START + SELECT** for two seconds after saving to exit directly.
