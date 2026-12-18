import { readEntries, assemble, saveRoms, loadRoms, forgetRoms, saveRam, loadRam, forgetRam } from './roms.js';

const $ = (id) => document.getElementById(id);
const state = { roms: null, ctx: null, node: null, gain: null, running: false, lcd: null, peak: 0, midiOut: [] };
window.d110 = state; // handy for tests and the console

// ---------------------------------------------------------------- ROMs
function showStatus(res) {
  const ul = $('status');
  ul.textContent = '';
  for (const t of res.found) { const li = document.createElement('li'); li.className = 'ok'; li.textContent = t; ul.append(li); }
  for (const t of res.missing) { const li = document.createElement('li'); li.className = 'no'; li.textContent = 'missing: ' + t; ul.append(li); }
}
async function takeFiles(files) {
  const res = await assemble(await readEntries(files));
  showStatus(res);
  if (res.roms) {
    state.roms = res.roms;
    try { await saveRoms(res.roms); } catch (e) { /* storage may be unavailable: the ROMs just won't persist */ }
    $('power').disabled = false;
    $('forget').hidden = false;
  }
}
$('pick').addEventListener('change', (e) => takeFiles([...e.target.files]));
const drop = $('drop');
drop.addEventListener('dragover', (e) => { e.preventDefault(); drop.classList.add('over'); });
drop.addEventListener('dragleave', () => drop.classList.remove('over'));
drop.addEventListener('drop', (e) => { e.preventDefault(); drop.classList.remove('over'); takeFiles([...e.dataTransfer.files]); });
$('forget').addEventListener('click', async () => {
  await forgetRoms(); state.roms = null; $('power').disabled = true; $('forget').hidden = true; $('status').textContent = '';
});
(async () => {
  try {
    const stored = await loadRoms();
    if (stored) {
      state.roms = stored;
      showStatus({ found: ['ROMs stored in this browser'], missing: [] });
      $('power').disabled = false; $('forget').hidden = false;
    }
  } catch (e) { /* no IndexedDB: nothing stored */ }
})();

// ---------------------------------------------------------------- audio
function msg(t) { $('msg').textContent = t || ''; }
async function powerOn() {
  if (state.running) return;
  $('power').disabled = true;
  msg('Starting...');
  try {
    state.ctx = new AudioContext({ latencyHint: 'interactive' });
    await state.ctx.audioWorklet.addModule('d110-worklet.js');
    let rams = null;
    try { rams = await loadRam(); } catch (e) { /* none */ }
    const resp = await fetch('d110.wasm');
    const module = await WebAssembly.compile(await resp.arrayBuffer());
    const node = new AudioWorkletNode(state.ctx, 'd110', {
      numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
      processorOptions: { module, roms: state.roms, rams, rate: state.ctx.sampleRate },
    });
    state.node = node;
    node.port.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'ready') { state.running = true; msg(''); $('power').textContent = 'Power off'; $('power').disabled = false; $('panic').disabled = false; }
      else if (m.type === 'error') { msg('Could not start: ' + m.message); $('power').disabled = false; teardown(); }
      else if (m.type === 'level') { state.peak = m.peak; $('meter').firstChild.style.width = Math.min(100, m.peak * 160) + '%'; }
      else if (m.type === 'ram') { state.ramSaves = (state.ramSaves || 0) + 1; saveRam(m.data).catch(() => {}); }
      else if (m.type === 'lcd') { state.lcd = m.data; drawLcd(m.data); }
    };
    state.gain = state.ctx.createGain();
    state.gain.gain.value = Number($('vol').value);
    node.connect(state.gain).connect(state.ctx.destination);
    await state.ctx.resume();
  } catch (e) {
    msg('Could not start: ' + (e && e.message || e));
    $('power').disabled = false;
    teardown();
  }
}
function teardown() {
  if (state.node) state.node.disconnect();
  if (state.ctx) state.ctx.close();
  state.node = state.ctx = state.gain = null;
  state.running = false;
  $('panic').disabled = true;
}
$('power').addEventListener('click', () => {
  if (state.running) { teardown(); $('power').textContent = 'Power on'; drawLcd(null); }
  else powerOn();
});
$('resetmem').addEventListener('click', async () => {
  if (!confirm('Erase the saved memory (patches, timbres, system settings) and start from factory settings?')) return;
  await forgetRam();
  if (state.running) { teardown(); $('power').textContent = 'Power on'; drawLcd(null); msg('Memory erased: power on again for factory settings.'); }
});
$('vol').addEventListener('input', () => { if (state.gain) state.gain.gain.value = Number($('vol').value); });

function midi(bytes) { if (state.node && state.running) state.node.port.postMessage({ type: 'midi', data: Uint8Array.from(bytes) }); }
state.midi = midi;
$('panic').addEventListener('click', () => { for (let c = 0; c < 16; c++) { midi([0xB0 | c, 123, 0]); midi([0xB0 | c, 120, 0]); } });

// ---------------------------------------------------------------- compact front panel
// Geometry measured on the photo (docs/panel_reference_notes.md), in its 2124 x 256 reference space;
// the compact photo drops the first 244 px, so X is shifted (kCompactLeftCutEnd) and everything
// sits left of the cut-out memory card section.
const REF_W = 1497, REF_H = 256, CUT = 244;
const face = $('face');
const px = (x, y, w, h, el) => {
  el.style.left = (x - CUT) / REF_W * 100 + '%'; el.style.top = y / REF_H * 100 + '%';
  el.style.width = w / REF_W * 100 + '%'; el.style.height = h / REF_H * 100 + '%';
};
// LCD: dark ink on a lit green field, no unlit dot grid (matches the real glass)
const lcd = $('lcd'), lg = lcd.getContext('2d');
const LCD = { x: 604, y: 95, w: 247, h: 60, c0: 6.7, cell: 14.408, l0: 4.1, step: 26.35, dw: 2.401, dh: 2.7 };
const Q = 4; lcd.width = LCD.w * Q; lcd.height = LCD.h * Q;
px(LCD.x, LCD.y, LCD.w, LCD.h, lcd);
function drawLcd(data) {
  lg.fillStyle = data ? '#6AB81F' : '#2c4a12'; lg.fillRect(0, 0, lcd.width, lcd.height);
  if (!data) return;
  lg.fillStyle = '#05230A';
  const gx = LCD.dw * 0.1, gy = LCD.dh * 0.1;
  for (let line = 0; line < 2; line++)
    for (let col = 0; col < 16; col++)
      for (let row = 0; row < 7; row++) {
        const bits = data[(line * 16 + col) * 8 + row];
        for (let d = 0; d < 5; d++) if ((bits >> (4 - d)) & 1)
          lg.fillRect((LCD.c0 + col * LCD.cell + d * LCD.dw + gx / 2) * Q, (LCD.l0 + line * LCD.step + row * LCD.dh + gy / 2) * Q, (LCD.dw - gx) * Q, (LCD.dh - gy) * Q);
      }
}
drawLcd(null);

// 16 caps, all 63 x 26. index = port * 8 + bit (D110CoreNative::buttonIndex)
const COLS = [959, 1033, 1107, 1180, 1253, 1327, 1399, 1473], ROWS = [80, 168];
const NAMES = [['Exit', 'Patch', 'Timbre', 'Part +', 'Group +', 'Bank +', 'Number +', 'Write/Copy'],
               ['Edit', 'Part', 'System', 'Part -', 'Group -', 'Bank -', 'Number -', 'Enter']];
for (let r = 0; r < 2; r++) for (let c = 0; c < 8; c++) {
  const el = document.createElement('div'); el.className = 'hit'; el.title = NAMES[r][c];
  px(COLS[c], ROWS[r], 63, 26, el);
  const index = r * 8 + (7 - c);
  const send = (down) => { el.classList.toggle('down', down); if (state.node && state.running) state.node.port.postMessage({ type: 'button', index, down }); };
  el.addEventListener('pointerdown', (e) => { e.preventDefault(); el.setPointerCapture(e.pointerId); send(true); });
  el.addEventListener('pointerup', () => send(false));
  el.addEventListener('pointercancel', () => send(false));
  face.append(el);
}

// VOLUME knob: disc sprite with a drawn pointer, vertical drag
const KNOB = { cx: 367.5, cy: 149, hit: 34, min: -146.74, max: 149.96 };
const knob = $('knob'), pointer = $('pointer');
px(KNOB.cx - 32.5, KNOB.cy - 32.5, 65, 65, knob);
const knobHit = document.createElement('div'); knobHit.className = 'hit'; knobHit.title = 'Volume'; knobHit.style.borderRadius = '50%';
px(KNOB.cx - KNOB.hit, KNOB.cy - KNOB.hit, KNOB.hit * 2, KNOB.hit * 2, knobHit); face.append(knobHit);
const VMAX = 1.5;
function drawKnob() {
  const f = Math.min(1, Math.max(0, Number($('vol').value) / VMAX));
  const deg = KNOB.min + f * (KNOB.max - KNOB.min), r0 = 8, r1 = 25;
  pointer.style.width = 3 / REF_W * 100 + '%'; pointer.style.height = (r1 - r0) / REF_H * 100 + '%';
  px(KNOB.cx - 1.5, KNOB.cy - r1, 3, r1 - r0, pointer);
  pointer.style.transformOrigin = `50% ${r1 / (r1 - r0) * 100}%`;
  pointer.style.transform = `rotate(${deg}deg)`;
}
let drag = null;
knobHit.addEventListener('pointerdown', (e) => { knobHit.setPointerCapture(e.pointerId); drag = { y: e.clientY, v: Number($('vol').value) }; });
knobHit.addEventListener('pointermove', (e) => {
  if (!drag) return;
  const v = Math.min(VMAX, Math.max(0, drag.v + (drag.y - e.clientY) / 150 * VMAX));
  $('vol').value = v; $('vol').dispatchEvent(new Event('input'));
});
knobHit.addEventListener('pointerup', () => { drag = null; });
$('vol').addEventListener('input', drawKnob);
drawKnob();

// ---------------------------------------------------------------- keyboard and MIDI
const chan = $('chan');
for (let c = 1; c <= 16; c++) { const o = document.createElement('option'); o.value = c; o.textContent = c; chan.append(o); }
chan.value = '2'; // factory: part 1 answers on channel 2

const FIRST = 48, LAST = 84; // C3..C6
const WHITE = [0, 2, 4, 5, 7, 9, 11], BLACK = { 1: 0.7, 3: 1.7, 6: 3.7, 8: 4.7, 10: 5.7 };
const keysEl = $('keys');
const whites = []; for (let n = FIRST; n <= LAST; n++) if (WHITE.includes(n % 12)) whites.push(n);
const kw = 100 / whites.length;
const keyEls = {};
whites.forEach((n, i) => { const k = document.createElement('div'); k.className = 'key'; k.style.left = i * kw + '%'; k.style.width = kw + '%'; k.style.height = '100%'; k.dataset.n = n; keysEl.append(k); keyEls[n] = k; });
for (let n = FIRST; n <= LAST; n++) {
  if (!(n % 12 in BLACK)) continue;
  const oct = Math.floor((n - FIRST) / 12), idx = BLACK[n % 12] + (n >= FIRST + 12 * oct ? 0 : 0);
  const whiteIndex = whites.indexOf(n - 1);
  if (whiteIndex < 0) continue;
  const k = document.createElement('div'); k.className = 'key black'; k.style.left = (whiteIndex + 0.65) * kw + '%'; k.style.width = kw * 0.7 + '%'; k.style.height = '62%'; k.dataset.n = n; keysEl.append(k); keyEls[n] = k;
}
const held = new Map(); // pointerId or key code -> note
function noteOn(n, v = 100) { midi([0x90 | (Number(chan.value) - 1), n, v]); keyEls[n]?.classList.add('down'); }
function noteOff(n) { midi([0x80 | (Number(chan.value) - 1), n, 0]); keyEls[n]?.classList.remove('down'); }
state.noteOn = noteOn; state.noteOff = noteOff;
keysEl.addEventListener('pointerdown', (e) => { const n = Number(e.target.dataset.n); if (!n) return; keysEl.setPointerCapture(e.pointerId); held.set(e.pointerId, n); noteOn(n); });
keysEl.addEventListener('pointermove', (e) => {
  if (!held.has(e.pointerId)) return;
  const el = document.elementFromPoint(e.clientX, e.clientY);
  const n = el && Number(el.dataset.n);
  if (n && n !== held.get(e.pointerId)) { noteOff(held.get(e.pointerId)); held.set(e.pointerId, n); noteOn(n); }
});
const release = (e) => { if (held.has(e.pointerId)) { noteOff(held.get(e.pointerId)); held.delete(e.pointerId); } };
keysEl.addEventListener('pointerup', release); keysEl.addEventListener('pointercancel', release);

const PC = { a: 60, w: 61, s: 62, e: 63, d: 64, f: 65, t: 66, g: 67, y: 68, h: 69, u: 70, j: 71, k: 72, o: 73, l: 74 };
addEventListener('keydown', (e) => {
  if (e.repeat || e.ctrlKey || e.metaKey || e.altKey || /INPUT|SELECT|TEXTAREA/.test(e.target.tagName)) return;
  const n = PC[e.key.toLowerCase()];
  if (n && !held.has(e.code)) { held.set(e.code, n); noteOn(n); }
});
addEventListener('keyup', (e) => { if (held.has(e.code)) { noteOff(held.get(e.code)); held.delete(e.code); } });

// Web MIDI input (Chrome, Edge, Firefox; not Safari). The permission prompt needs a click, so the
// button asks; if the browser already remembers the permission it connects by itself at load.
const midiSel = $('midiin'), midiNote = $('midinote'), led = $('midiled');
let midiAccess = null, ledTimer = 0;
state.midiIn = 0;
function onMidiMessage(data) {
  const status = data[0];
  if (status === 0xF8 || status === 0xFE) return; // clock and active sensing: nothing to show
  state.midiIn++;
  led.classList.add('on'); clearTimeout(ledTimer); ledTimer = setTimeout(() => led.classList.remove('on'), 90);
  if ($('remap').checked && status >= 0x80 && status < 0xF0) { // channel messages: force the channel above
    const out = Uint8Array.from(data); out[0] = (status & 0xF0) | (Number(chan.value) - 1); midi(out);
  } else midi(data);
}
state.onMidiMessage = onMidiMessage;
function attachInputs() {
  if (!midiAccess) return;
  for (const i of midiAccess.inputs.values()) i.onmidimessage = (midiSel.value === 'all' || midiSel.value === i.id) ? (m) => onMidiMessage(m.data) : null;
}
function fillInputs() {
  const cur = midiSel.value; midiSel.length = 1;
  const names = [];
  for (const i of midiAccess.inputs.values()) { const o = document.createElement('option'); o.value = i.id; o.textContent = i.name; midiSel.append(o); names.push(i.name); }
  midiSel.value = [...midiSel.options].some((o) => o.value === cur) ? cur : 'all';
  midiNote.textContent = names.length ? 'MIDI input connected: ' + names.join(', ') : 'Connected to the browser, but no MIDI input found: plug in your keyboard (it will appear here by itself).';
  attachInputs();
}
async function connectMidi() {
  if (!navigator.requestMIDIAccess) { midiNote.textContent = 'Web MIDI is not available in this browser (try Chrome, Edge or Firefox): use the on-screen keyboard.'; return; }
  try {
    try { midiAccess = await navigator.requestMIDIAccess({ sysex: true }); } // SysEx lets a librarian talk to the emulator
    catch (e) { midiAccess = await navigator.requestMIDIAccess({ sysex: false }); }
    midiAccess.onstatechange = fillInputs;
    fillInputs();
    $('midi-enable').hidden = true;
    localStorage.setItem('di111-midi', '1');
  } catch (e) { midiNote.textContent = 'MIDI access was refused (' + (e && e.message || e) + '). Allow it in the site settings of your browser, then click the button again.'; }
}
$('midi-enable').addEventListener('click', connectMidi);
midiSel.addEventListener('change', attachInputs);
(async () => {
  if (!navigator.requestMIDIAccess) return connectMidi();
  try {
    const p = await navigator.permissions.query({ name: 'midi', sysex: true });
    if (p.state === 'granted') connectMidi();
  } catch (e) { if (localStorage.getItem('di111-midi')) connectMidi(); }
})();

// Front panel width (percent of the page), remembered
(() => {
  const r = $('facew'), v = $('facewv');
  const apply = () => { document.documentElement.style.setProperty('--facew', r.value + '%'); v.textContent = r.value + '%'; };
  const saved = localStorage.getItem('di111-facew');
  if (saved) r.value = saved;
  r.addEventListener('input', () => { apply(); localStorage.setItem('di111-facew', r.value); });
  apply();
})();

// ---------------------------------------------------------------- SysEx files
// Split a file into F0..F7 messages (a Standard MIDI File is scanned the same way) and send them
// paced like a real MIDI cable (31250 baud = 0.32 ms per byte, plus a gap) so the firmware's
// input buffer never overflows.
function sysexMessages(bytes) {
  const out = [];
  for (let i = 0; i < bytes.length; i++) {
    if (bytes[i] !== 0xF0) continue;
    const e = bytes.indexOf(0xF7, i);
    if (e < 0) break;
    out.push(bytes.slice(i, e + 1)); i = e;
  }
  return out;
}
let syxBusy = false;
async function sendSyx(files) {
  const st = $('syxstatus');
  if (!state.running) { st.textContent = 'Power on first.'; return; }
  if (syxBusy) { st.textContent = 'Still sending the previous file...'; return; }
  syxBusy = true;
  try {
    let total = 0;
    for (const f of files) {
      const msgs = sysexMessages(new Uint8Array(await f.arrayBuffer()));
      if (!msgs.length) { st.textContent = f.name + ': no SysEx message found.'; continue; }
      let n = 0;
      for (const m of msgs) {
        midi(m); n++;
        st.textContent = `Sending ${f.name}: ${n} / ${msgs.length}`;
        await new Promise((r) => setTimeout(r, Math.ceil(m.length * 0.32) + 12));
      }
      total += msgs.length;
    }
    if (total) st.textContent = `Sent ${total} SysEx message${total > 1 ? 's' : ''}.`;
    state.syxSent = (state.syxSent || 0) + total;
  } finally { syxBusy = false; }
}
state.sendSyx = sendSyx;
$('syxpick').addEventListener('change', (e) => { sendSyx([...e.target.files]); e.target.value = ''; });
const sd = $('syxdrop');
sd.addEventListener('dragover', (e) => { e.preventDefault(); sd.classList.add('over'); });
sd.addEventListener('dragleave', () => sd.classList.remove('over'));
sd.addEventListener('drop', (e) => { e.preventDefault(); sd.classList.remove('over'); sendSyx([...e.dataTransfer.files]); });
