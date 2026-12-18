# Di-111 web (work in progress)

Goal: the full emulator in the browser, hosted on GitHub Pages. The user supplies the ROMs
(never shipped, never uploaded: read with a file picker, kept in IndexedDB).

## What exists (step 1, spike)

- `d110_web_engine.*`: the firmware core (`D110CoreNative`) wired to munt, no JUCE and no file
  system. It is the bridge `PluginProcessor.cpp` does inline.
- `d110_web_api.cpp`: the C API the browser calls (create, set ROM data, start, MIDI, render, LCD,
  buttons, battery RAM).
- `render_test.cpp` (native) and `test_node.cjs` (wasm under Node): the same MIDI script, written to
  a raw float file, to compare the two builds.

## Build

    cmake -B /tmp/claude/web-native -S web && cmake --build /tmp/claude/web-native --target d110_web_render
    emcmake cmake -B /tmp/claude/web-wasm -S web && cmake --build /tmp/claude/web-wasm --target d110_engine
    node --no-experimental-fetch web/test_node.cjs /tmp/claude/web-wasm <romdir> out.f32

`<romdir>` holds `d-110.v1.10.ic19.bin`, `r15179873-lh5310-97.ic12.bin`, `msm6222b-01.bin`,
`ctrl_d110_v1.10.bin` and `pcm_d110.bin`. The distribution's Emscripten 3.1.6 is used here; its
loader needs `--no-experimental-fetch` on Node 22 and it cannot link a `main()` built by LLVM 15
(hence the exported C API instead of an executable).

## Measured (2026-12-18)

- 10.1 s of audio (boot, a note, a chord, four rhythm hits): 0.54 s native, 0.46 s under Node/V8 wasm.
- native vs wasm: time-aligned (lag 0), not bit-identical (error about -57 dB: libm differences),
  each deterministic from run to run.
- `d110_engine.wasm`: 450 KB.

## Step 2: a playable page (`web/www/`, built by `web/build_web.sh`)

- `roms.js`: the user's ROM files (loose chips, the MAME `d110.zip`, or the assembled
  `ctrl_d110_v1.10.bin` / `pcm_d110.bin`) -> control/PCM images, chips recognised by SHA-1 like
  `tryAssembleRomsFromChipDumps()`; kept in this browser's IndexedDB only, never uploaded.
- `worklet-processor.js`: the AudioWorklet (Emscripten glue + this file = `d110-worklet.js`); the wasm
  is compiled on the main thread and handed over. Renders one 128-frame quantum per `process()`,
  posts LCD snapshots and a level meter.
- `app.js` / `index.html`: power on/off, volume, 16x2 dot-matrix LCD, the 16 front-panel buttons,
  an on-screen piano + computer keyboard, MIDI channel, Web MIDI input.

Tested in headless Chrome (puppeteer): ROMs as images, as chips and as a zip; power on; LCD shows the
firmware's own screen; a part-1 note peaks at 0.306 (native 0.307); the System button changes the LCD;
ROMs survive a reload. Not tested: Web MIDI with a real device, real audio output, Firefox/Safari.

    web/build_web.sh /tmp/claude/web-dist && python3 -m http.server -d /tmp/claude/web-dist 8080

## Step 3: compact front panel and battery RAM

- The panel is `docs/panel_reference_compact.png` (copied to `web/www/panel.png`) with the LCD canvas,
  the 16 button hit areas and the VOLUME knob placed from the measured geometry
  (`docs/panel_reference_notes.md`, X shifted by the 244 px compact cut). The LCD is drawn like the
  desktop one: dark ink on lit green.
- The battery RAM (32 KB) is posted by the worklet about every 2 s when it changed, stored in IndexedDB
  and handed back at the next power on. "Reset memory" erases it. Tested: bytes written by SysEx
  survive a power cycle; the rest of the diff is firmware scratch.

## MIDI keyboard

"Connect a MIDI keyboard" asks the browser for Web MIDI (the permission needs a click; once granted it
reconnects by itself). All inputs are listened to by default, with hot-plug. "Send everything on the
channel above" (on by default) rewrites the channel of incoming messages: most keyboards send on
channel 1, which the factory D-110 ignores. Tested in headless Chrome with simulated messages
(remap on: peak 0.306, off: silence); no real device was available there.

## GitHub Pages

`.github/workflows/pages.yml` builds with emsdk 3.1.74 and deploys to
https://luginf.github.io/Di-111-synth/ (Settings > Pages > Source: GitHub Actions). It runs on pushes
that touch `web/`, `plugin/Source/native/`, `munt/`, or by hand. Not yet run: the local toolchain is
emsdk-less (distro emcc 3.1.6), so the newer emsdk is unverified until the first run.

## Next

Panel photo + knobs instead of the plain buttons, battery RAM persistence (the engine already
exposes `d110_get_ram`), then editor, sequencer, banks; GitHub Actions deploy to Pages with a
current emsdk.
