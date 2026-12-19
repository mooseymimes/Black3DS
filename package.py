"""Make the local SD zip from the program and game data. Never bundle saves."""
from hashlib import sha256
import json
import sys
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED

project = Path(__file__).resolve().parent
out = project / "out"
game = out / "3ds/Black3DS"
lab = len(sys.argv) == 3 and sys.argv[1] in ("--lab", "--cards")
edition = sys.argv[1][2:].title() if lab else "Drift"
if sys.argv[1:] and not lab:
    raise SystemExit("Usage: python3 package.py [--lab|--cards BUILD_DIRECTORY]")
build = Path(sys.argv[2]) if lab else None
data = build / "assets" if lab else game / "extract"
manifest = json.loads((data / "eidos_manifest.json").read_text())
if manifest["rom_sha1"] != "26ad0b9967aa279c4a266ee69f52b9b2332399a5":
    raise SystemExit("Unexpected game revision.")
names = ["Black3DS.3dsx", "Eidos-LICENSE.txt", "Aletheia-LICENSE.txt"]
files = ([project / f"Black3DS-{edition}.3dsx", build / "base/LICENSE", project.parent / "aletheia-main/LICENSE"]
         if lab else [game / name for name in names])
if files[0].read_bytes()[:4] != b'3DSX':
    raise SystemExit("Missing 3DSX header.")
assets = sorted(p for p in data.rglob("*") if p.is_file())
if len(assets) != manifest["counts"]["files"] + 1:
    raise SystemExit("Unexpected extract contents. Rebuild the SD layout.")
files.extend(assets)
names.extend("extract/" + file.relative_to(data).as_posix() for file in assets)
archive = project / f"Black3DS-{edition}-SD.zip"
with ZipFile(archive, "w", ZIP_DEFLATED, compresslevel=4) as z:
    for file, name in zip(files, names):
        if file.is_symlink() or file.suffix.lower() in (".sav", ".log", ".rgba", ".nds"):
            raise SystemExit(f"Unexpected file {file}.")
        z.write(file, "3ds/Black3DS/" + name)
with ZipFile(archive) as z:
    bad = z.testzip()
    if bad or len(z.namelist()) != len(files):
        raise SystemExit(f"Archive verification failed on {bad}.")
    print(f"{archive.name} verified, {len(files)} files, {archive.stat().st_size:,} bytes")
for path in (files[0], archive):
    print(sha256(path.read_bytes()).hexdigest(), path.name)
