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

## Next

AudioWorklet + Web MIDI + ROM loader (assemble the chip dumps), then the panel and LCD, then
editor, sequencer, banks and persistence.
