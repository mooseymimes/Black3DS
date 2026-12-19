#!/usr/bin/env bash
# This script builds private output outside the checkout.
set -euo pipefail
cd "$(dirname "$0")"
src=$PWD
export ATLAS_VARIANT=cards PYTHONDONTWRITEBYTECODE=1
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITARM=${DEVKITARM:-$DEVKITPRO/devkitARM}
export PATH=$DEVKITPRO/tools/bin:$DEVKITARM/bin:$PATH
die() { echo "Black3DS: $*" >&2; exit 1; }
for cmd in git tar gcc cmake ninja python3 arm-none-eabi-gcc 3dsxtool picasso smdhtool; do
    command -v "$cmd" >/dev/null || die "Missing $cmd. See README.md."
done
[[ -f "${BLACK_ROM:-}" ]] || die 'Set BLACK_ROM to your English IRBO cartridge dump.'
BLACK_ROM=$(realpath "$BLACK_ROM")
export BLACK_ROM
rev=f2ba5cfb1bd21a5ce98f2402139f8d1ed05c7ccd
eidos=$(realpath "${EIDOS_SOURCE:-../eidos}")
aletheia=$(realpath "${ALETHEIA_SOURCE:-../aletheia-main}")
[[ $(git -C "$eidos" rev-parse HEAD) == "$rev" ]] || die "Expected Eidos $rev"
[[ -f "$aletheia/tools/assets/narc.py" && -d "$aletheia/src/game" && -f "$aletheia/LICENSE" ]] ||
    die 'Missing Aletheia sources. Set ALETHEIA_SOURCE.'
python3 - "$BLACK_ROM" <<'PY'
import hashlib, pathlib, sys
h = hashlib.sha1()
with pathlib.Path(sys.argv[1]).open("rb") as f:
    for chunk in iter(lambda: f.read(1024*1024), b""):
        h.update(chunk)
if h.hexdigest() != "26ad0b9967aa279c4a266ee69f52b9b2332399a5":
    sys.exit("Expected the unmodified English IRBO dump. Check the SHA-1 in README.md.")
PY

parent=$(realpath -m "${BLACK_BUILD:-$HOME/black3ds-private}")
case "$parent/" in "$src/"*) die "Choose BLACK_BUILD outside the release checkout." ;; esac
mkdir -p "$parent"
B=$(mktemp -d "$parent/cards.XXXXXXXX")
export BLACK_BUILD="$B"
echo "Private workspace: $B"
W="$B/port"
mkdir -p "$W" "$B/aletheia" "$B/base" "$B/eidos"
cp -r ctr package.py "$W/"
ln -s "$aletheia" "$B/aletheia-main"
cd "$W"
tar -C "$aletheia" -cf - src layout tools | tar -C "$B/aletheia" -xf -
git -C "$eidos" archive "$rev" | tar -C "$B/base" -xf -
(cd "$B/base"; gcc -O2 -std=gnu99 -Isdk -Iinstall install/{sha1,blz,extract_main,ndsrom,fsutil}.c -o "$B/extract")
"$B/extract" "$BLACK_ROM" "$B/assets"
python3 ctr/pica/bump_materials.py "$B/assets/data"
python3 ctr/pica/field_materials.py "$B/assets/data"
python3 ctr/banner.py "$B/assets" "$B"
cp -a "$B/base/." "$B/eidos/"
python3 ctr/port.py "$B/eidos"
python3 ctr/memory.py "$B/eidos"
python3 ctr/offline.py "$B/eidos"
python3 ctr/wide/movable.py "$B/eidos"
for part in system wide present; do
    if [ -e ctr/$part/patch.py ]; then
        python3 ctr/$part/patch.py "$B/eidos"
    fi
done
python3 ctr/pica/shader.py "$B/eidos"
python3 ctr/pica/patch.py "$B/eidos"
python3 ctr/present/fast/patch.py "$B/eidos"
python3 ctr/system/capture.py "$B/eidos"
python3 ctr/system/perf.py "$B/eidos"
python3 ctr/system/geometry.py "$B/eidos"
python3 ctr/system/step_profile.py "$B/eidos"
python3 ctr/system/field_sun.py "$B/eidos"
python3 ctr/system/fifo/patch.py "$B/eidos"
python3 ctr/system/gxfast/patch.py "$B/eidos"
python3 ctr/system/texcache/patch.py "$B/eidos"
python3 ctr/system/lcdfast/patch.py "$B/eidos"
python3 ctr/system/sortfast/patch.py "$B/eidos"
python3 ctr/system/soundfast/patch.py "$B/eidos"
python3 ctr/system/fsretry/patch.py "$B/eidos"
python3 -B ctr/system/fsretry/sound.py "$B/eidos"
python3 -B ctr/system/fsretry/share.py "$B/eidos"
python3 -B ctr/system/fsretry/haven.py "$B/eidos"
python3 -B ctr/system/fsretry/sprint.py "$B/eidos"
python3 ctr/system/battle_prefetch.py "$B/eidos"
python3 ctr/system/fieldcmd.py "$B/eidos" "$B"
for unit in host_vm plat_thread plat_crash; do
    if [ -e "ctr/system/$unit.c" ]; then
        cp "ctr/system/$unit.c" "$B/eidos/sdk/"
    fi
done
if [[ ${BLACK_PARALLEL:-1} == 1 ]]; then
    python3 ctr/system/parallel.py "$B/eidos"
fi
python3 -B ctr/difficulty/patch.py "$B/eidos" "$B"
python3 -B ctr/difficulty/teams/patch.py "$B/eidos" "$B"
python3 -B ctr/system/gamefast/patch.py "$B/eidos"
python3 -B ctr/system/cells/patch.py "$B/eidos"
python3 -B ctr/system/mapfast/patch.py "$B/eidos"
python3 -B ctr/system/blockdraw/patch.py "$B/eidos"
python3 -B ctr/wide/weather.py "$B/eidos"
python3 -B ctr/wide/bgfx.py "$B/eidos"
python3 -B ctr/lab/teams.py "$B/eidos" "$B"
python3 -B ctr/lab/battle.py "$B/eidos"
python3 -B ctr/lab/perspective.py "$B/eidos"
python3 -B ctr/lab/title.py "$B/eidos"
python3 -B ctr/slots/patch.py "$B/eidos" "$B"
cmake -G Ninja -S "$B/eidos" -B "$B/build" -DCMAKE_TOOLCHAIN_FILE="$W/ctr/3ds.cmake" \
    -DCTR_ROOT="$W/ctr" -DALETHEIA_ROOT="$B/aletheia" -DBW_DATA_ROOT="$B/assets/data" \
    -DEIDOS_RELEASE=ON -DEIDOS_SDL=OFF -DEIDOS_BOOT=ON -DEIDOS_OVERLAYS=ALL \
    -DEIDOS_TLS=OFF -DEIDOS_WASM=OFF -DCMAKE_BUILD_TYPE=Release
ninja -C "$B/build" -j "${JOBS:-6}" -k 0 eidos_boot
arm-none-eabi-size "$B/build/eidos_boot"
3dsxtool "$B/build/eidos_boot" "$W/Black3DS-Cards.3dsx" --smdh="$B/Black3DS.smdh"
python3 package.py --cards "$B"
echo "Private SD package: $W/Black3DS-Cards-SD.zip"
echo "Keep this directory and its contents off GitHub."
