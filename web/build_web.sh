#!/bin/bash
# Builds the browser version into a dist folder (default /tmp/claude/web-dist):
#   web/build_web.sh [dist-dir]
# Needs emcc (emsdk). Serve the folder over http(s) (AudioWorklet needs a secure context:
# localhost or https), e.g. `python3 -m http.server -d /tmp/claude/web-dist 8080`.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
dist="${1:-/tmp/claude/web-dist}"
build="${BUILD_DIR:-${TMPDIR:-/tmp/claude}/di111-web-wasm}"
emcmake cmake -B "$build" -S "$here" -DCMAKE_BUILD_TYPE=Release >/dev/null
nice -n 19 cmake --build "$build" --target d110_engine -j3
mkdir -p "$dist"
cp "$build/d110_engine.wasm" "$dist/d110.wasm"
# One worklet module: the Emscripten glue (a plain script defining createD110) followed by the processor.
cat "$build/d110_engine.js" "$here/www/worklet-processor.js" > "$dist/d110-worklet.js"
cp "$here/www/index.html" "$here/www/app.js" "$here/www/roms.js" "$here/www/panel.png" "$here/www/knob.png" "$dist/"
echo "built $dist"
