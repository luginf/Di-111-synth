#!/usr/bin/env bash
# Cross-compile the Di-111 MPC plugin without Docker, with Bootlin toolchains (glibc, gcc 13).
#   mpc/build_cross.sh armv7|aarch64|native        -> mpc/build/<target>/di111.so (+ smoke, the audio test)
# armv7 = Gen1 MPC and Force, aarch64 = Gen2. Needs the open-mpc toolkit (wrapper/ and tools/gen_vst.py).
#   CROSS_DIR   (default /media/eric/sauvegardes/claude-tools/cross)           toolchains: armv7-eabihf/, aarch64/
#   MPC_TOOLKIT (default /media/eric/sauvegardes/claude-tools/mpc-vst-plugins) a checkout of open-mpc/mpc-vst-plugins
# libstdc++ and libgcc are linked statically: the device's own libstdc++ may be older than the toolchain's.
set -euo pipefail
T="${1:?armv7 or aarch64}"
CROSS_DIR="${CROSS_DIR:-/media/eric/sauvegardes/claude-tools/cross}"
MV="${MPC_TOOLKIT:-/media/eric/sauvegardes/claude-tools/mpc-vst-plugins}"
case "$T" in
  armv7)   TC="$CROSS_DIR/armv7-eabihf/bin/arm-buildroot-linux-gnueabihf" ;;
  aarch64) TC="$CROSS_DIR/aarch64/bin/aarch64-buildroot-linux-gnu" ;;
  native)  TC="" ;;   # this PC, no sanitizer: for timing the engine
  *) echo "unknown target $T" >&2; exit 1 ;;
esac
P="$TC-"; [ -z "$TC" ] && P=""
CFG="$(cd "$(dirname "$0")" && pwd)/vst.json"
eval "$(python3 "$MV/tools/gen_vst.py" "$CFG" --shell)"
python3 "$MV/tools/gen_vst.py" "$CFG" --params-h >/dev/null
EXTRA=""; [ "$T" = armv7 ] && EXTRA="$CFLAGS_ARM"; [ "$T" = aarch64 ] && EXTRA="$CFLAGS_A64"
OUT="$ROOT/$PORT/build/$T"; mkdir -p "$OUT/obj"; cd "$ROOT"
OBJS=""
for f in $SOURCES; do
  o="$OUT/obj/${f//\//_}.o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ]; then
    nice -n 19 "${P}g++" -O2 -fPIC -fvisibility=hidden $CFLAGS $EXTRA -I"$PORT/build" -I"$MV/wrapper" -c "$f" -o "$o"
  fi
  OBJS="$OBJS $o"
done
"${P}gcc" -O2 -fPIC -fvisibility=hidden -std=gnu11 -I"$PORT/build" -c "$MV/wrapper/vst2_wrap.c" -o "$OUT/obj/vst2_wrap.o"
"${P}g++" -O2 -shared -fPIC -fvisibility=hidden -static-libstdc++ -static-libgcc $OBJS "$OUT/obj/vst2_wrap.o" $LIBS -ldl -Wl,--no-undefined -o "$OUT/$SO"
"${P}strip" "$OUT/$SO"
# The audio test: a plain executable with the same objects (the engine is hidden in the .so).
"${P}g++" -O2 -fvisibility=hidden $CFLAGS $EXTRA -I"$MV/wrapper" -c "$PORT/tests/smoke.cpp" -o "$OUT/obj/smoke.o"
"${P}g++" -O2 -static-libstdc++ -static-libgcc $OBJS "$OUT/obj/smoke.o" $LIBS -o "$OUT/smoke"
echo "built $OUT/$SO ($(du -h "$OUT/$SO" | cut -f1))"
echo "exported: $("${P}readelf" --dyn-syms -W "$OUT/$SO" | grep -E ' GLOBAL .* [0-9]+ [A-Za-z]' | grep -v UND | awk '{print $8}' | tr '\n' ' ')"
echo "highest glibc: $("${P}readelf" -V "$OUT/$SO" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)"
