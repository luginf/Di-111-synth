// Drives the wasm module through its C API with the same script as render_test.cpp and writes the
// same raw float file, so the two outputs can be compared.
//   node --no-experimental-fetch web/test_node.cjs <wasm build dir> <romdir> <out.f32> [rate]
// (--no-experimental-fetch: the Emscripten loader prefers fetch() when Node has it; a current
// emsdk no longer needs the flag.)
const fs = require('fs');
const path = require('path');
const [buildDir, romDir, outFile, rateArg] = process.argv.slice(2);
const rate = rateArg ? Number(rateArg) : 48000;
const createD110 = require(path.join(buildDir, 'd110_engine.js'));

createD110().then((M) => {
  const h = M._d110_create();
  const give = (kind, file) => {
    const b = fs.readFileSync(path.join(romDir, file));
    const p = M._malloc(b.length);
    M.HEAPU8.set(b, p);
    M._d110_set_data(h, kind, p, b.length);
    M._free(p);
  };
  give(0, 'd-110.v1.10.ic19.bin');
  give(1, 'r15179873-lh5310-97.ic12.bin');
  give(2, 'msm6222b-01.bin');
  give(3, 'ctrl_d110_v1.10.bin');
  give(4, 'pcm_d110.bin');
  if (!M._d110_start(h, rate)) { console.error('start failed:', M.UTF8ToString(M._d110_error(h))); process.exit(1); }

  const B = 128;
  const lp = M._malloc(B * 4), rp = M._malloc(B * 4), mp = M._malloc(3);
  const out = [];
  const run = (sec) => {
    for (let i = 0, n = Math.floor(sec * rate / B); i < n; i++) {
      M._d110_render(h, lp, rp, B);
      const l = new Float32Array(M.HEAPU8.buffer, lp, B), r = new Float32Array(M.HEAPU8.buffer, rp, B);
      for (let k = 0; k < B; k++) out.push(l[k], r[k]);
    }
  };
  const send = (a, b, c) => { M.HEAPU8.set([a, b, c], mp); M._d110_midi(h, mp, 3); };

  const t0 = process.hrtime.bigint();
  run(4.0);
  send(0x91, 60, 100); run(1.0); send(0x81, 60, 0); run(0.5);
  send(0x92, 48, 90); send(0x92, 55, 90); send(0x92, 64, 90); run(1.5);
  send(0x82, 48, 0); send(0x82, 55, 0); send(0x82, 64, 0); run(0.5);
  for (const k of [36, 42, 38, 46]) { send(0x99, k, 110); run(0.4); }
  run(1.0);
  const wall = Number(process.hrtime.bigint() - t0) / 1e9;

  const f = new Float32Array(out);
  fs.writeFileSync(outFile, Buffer.from(f.buffer));
  let peak = 0; for (const v of f) peak = Math.max(peak, Math.abs(v));
  console.log(`frames ${f.length / 2} peak ${peak.toFixed(5)}  ${(f.length / 2 / rate).toFixed(1)}s of audio in ${wall.toFixed(2)}s`);
});
