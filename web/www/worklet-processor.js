// Appended to the Emscripten glue (createD110) by build_web.sh into one worklet module.
// The wasm module is compiled on the main thread and handed over, since an AudioWorklet has no
// fetch(); the ROMs arrive the same way, as copies.
class D110Processor extends AudioWorkletProcessor {
  constructor(options) {
    super();
    const o = options.processorOptions;
    this.queue = [];
    this.ready = false;
    this.blocks = 0;
    this.peak = 0;
    this.lastLcd = '';
    this.port.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'midi') this.queue.push(m.data);
      else if (m.type === 'button' && this.ready) this.M._d110_button(this.h, m.index, m.down ? 1 : 0);
    };
    createD110({
      instantiateWasm: (imports, done) => {
        WebAssembly.instantiate(o.module, imports).then((inst) => done(inst));
        return {};
      },
    }).then((M) => this.init(M, o)).catch((err) => this.port.postMessage({ type: 'error', message: String(err && err.message || err) }));
  }

  init(M, o) {
    this.M = M;
    const h = (this.h = M._d110_create());
    const give = (kind, bytes) => {
      if (!bytes) return;
      const p = M._malloc(bytes.length);
      M.HEAPU8.set(bytes, p);
      M._d110_set_data(h, kind, p, bytes.length);
      M._free(p);
    };
    const r = o.roms;
    give(0, r.firmware); give(1, r.presets); give(2, r.cgrom); give(3, r.control); give(4, r.pcm); give(5, r.boss);
    give(6, o.rams); // saved battery RAM, or none = factory fresh
    if (!M._d110_start(h, o.rate)) {
      this.port.postMessage({ type: 'error', message: M.UTF8ToString(M._d110_error(h)) });
      return;
    }
    this.left = M._malloc(128 * 4); this.right = M._malloc(128 * 4);
    this.ramBuf = M._malloc(32768); this.lastRam = o.rams ? o.rams.slice() : null;
    this.midiBuf = M._malloc(4096); this.lcdBuf = M._malloc(256);
    this.ready = true;
    this.port.postMessage({ type: 'ready' });
  }

  process(inputs, outputs) {
    const out = outputs[0];
    if (!this.ready) return true;
    const M = this.M, n = out[0].length;
    for (const bytes of this.queue) {
      if (bytes.length <= 4096) { M.HEAPU8.set(bytes, this.midiBuf); M._d110_midi(this.h, this.midiBuf, bytes.length); }
    }
    this.queue.length = 0;
    if (n > 128) return true; // not expected: the quantum is 128 frames
    M._d110_render(this.h, this.left, this.right, n);
    const l = new Float32Array(M.HEAPU8.buffer, this.left, n), r = new Float32Array(M.HEAPU8.buffer, this.right, n);
    out[0].set(l);
    if (out[1]) out[1].set(r);
    for (let i = 0; i < n; i++) this.peak = Math.max(this.peak, Math.abs(l[i]), Math.abs(r[i]));
    if (++this.blocks % 12 === 0) { // about every 32 ms
      this.port.postMessage({ type: 'level', peak: this.peak });
      this.peak = 0;
      if (M._d110_lcd(this.h, this.lcdBuf)) {
        const lcd = M.HEAPU8.slice(this.lcdBuf, this.lcdBuf + 256);
        const key = lcd.join(',');
        if (key !== this.lastLcd) { this.lastLcd = key; this.port.postMessage({ type: 'lcd', data: lcd }, [lcd.buffer]); }
      }
    }
    if (this.blocks % 750 === 0 && M._d110_get_ram(this.h, this.ramBuf)) { // about every 2 s: save the battery RAM when it changed
      const ram = M.HEAPU8.slice(this.ramBuf, this.ramBuf + 32768);
      const prev = this.lastRam;
      let same = prev && prev.length === ram.length;
      for (let i = 0; same && i < ram.length; i++) if (prev[i] !== ram[i]) same = false;
      if (!same) { this.lastRam = ram; this.port.postMessage({ type: 'ram', data: ram.slice() }); }
    }
    return true;
  }
}
registerProcessor('d110', D110Processor);
