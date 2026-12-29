#!/usr/bin/env bash
# Release zips from the cross builds: mpc/package.sh <version>  -> mpc/build/dist/ (no ROM inside).
# Run build_cross.sh armv7 and aarch64 first.
set -euo pipefail
V="${1:?version, e.g. 0.2.0}"
MV="${MPC_TOOLKIT:-/media/eric/sauvegardes/claude-tools/mpc-vst-plugins}"
cd "$(dirname "$0")"
python3 "$MV/tools/gen_vst.py" vst.json >/dev/null 2>&1    # the skin
OUT=build/dist; rm -rf "$OUT" build/extra; mkdir -p "$OUT" build/extra/d111-roms build/extra/d111-sysex
cp roms-README.txt build/extra/d111-roms/README.txt
cp sysex-README.txt build/extra/d111-sysex/README.txt
for arch in armv7 aarch64; do
  python3 "$MV/tools/release.py" --so "build/$arch/di111.so" --skin "build/skin/luginf - VST - Di-111" \
    --entry build/pluginlist-entry.xml --version "$V" --extra build/extra/d111-roms:d111-roms \
    --user-data d111-roms --extra build/extra/d111-sysex:d111-sysex --user-data d111-sysex --requires "MPC OS 3.10.1 or later, External Plugin Support on; your own D-110 ROM files" \
    --min-os 3.10.1 --about "Di-111: Roland D-110 emulation (firmware and LA synthesis). Prototype for issue 16: earlier builds tried on an MPC Live 3 (Gen2) and an MPC X (Gen1, dropouts on some patches)." \
    -o "$OUT"
  python3 "$MV/tools/folder_zip.py" "$OUT/Di-111-$V-mpc-$arch.zip" "$OUT/Di-111-$V-VST2-Plugins-$arch.zip"
done
(cd "$OUT" && sha256sum *.zip > SHA256SUMS.txt)
ls -l "$OUT"
