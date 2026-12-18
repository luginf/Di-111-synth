import { readEntries, assemble, saveRoms, loadRoms, forgetRoms } from './roms.js';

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
    const resp = await fetch('d110.wasm');
    const module = await WebAssembly.compile(await resp.arrayBuffer());
    const node = new AudioWorkletNode(state.ctx, 'd110', {
      numberOfInputs: 0, numberOfOutputs: 1, outputChannelCount: [2],
      processorOptions: { module, roms: state.roms, rate: state.ctx.sampleRate },
    });
    state.node = node;
    node.port.onmessage = (e) => {
      const m = e.data;
      if (m.type === 'ready') { state.running = true; msg(''); $('power').textContent = 'Power off'; $('power').disabled = false; $('panic').disabled = false; }
      else if (m.type === 'error') { msg('Could not start: ' + m.message); $('power').disabled = false; teardown(); }
      else if (m.type === 'level') { state.peak = m.peak; $('meter').firstChild.style.width = Math.min(100, m.peak * 160) + '%'; }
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
$('vol').addEventListener('input', () => { if (state.gain) state.gain.gain.value = Number($('vol').value); });

function midi(bytes) { if (state.node && state.running) state.node.port.postMessage({ type: 'midi', data: Uint8Array.from(bytes) }); }
state.midi = midi;
$('panic').addEventListener('click', () => { for (let c = 0; c < 16; c++) { midi([0xB0 | c, 123, 0]); midi([0xB0 | c, 120, 0]); } });

// ---------------------------------------------------------------- LCD
const lcd = $('lcd'), lg = lcd.getContext('2d');
const COLS = 16, LINES = 2, ROWS = 8, DOT = 4, GAP = 1, CHAR_W = 6 * DOT + 2, CHAR_H = 9 * DOT + 4;
lcd.width = COLS * CHAR_W + 8; lcd.height = LINES * CHAR_H + 8;
function drawLcd(data) {
  lg.fillStyle = '#0c1d0d'; lg.fillRect(0, 0, lcd.width, lcd.height);
  for (let line = 0; line < LINES; line++)
    for (let col = 0; col < COLS; col++)
      for (let row = 0; row < 7; row++) {
        const bits = data ? data[(line * COLS + col) * ROWS + row] : 0;
        for (let d = 0; d < 5; d++) {
          const on = (bits >> (4 - d)) & 1;
          lg.fillStyle = on ? '#9dff8a' : '#12280f';
          lg.fillRect(4 + col * CHAR_W + d * DOT, 4 + line * CHAR_H + row * DOT, DOT - GAP, DOT - GAP);
        }
      }
}
drawLcd(null);

// ---------------------------------------------------------------- front panel buttons
// D110CoreNative::buttonIndex(port, bit) = port * 8 + bit
const BUTTONS = [
  ['Exit', 0, 7], ['Patch', 0, 6], ['Timbre', 0, 5], ['Part +', 0, 4], ['Group +', 0, 3], ['Bank +', 0, 2], ['Number +', 0, 1], ['Write/Copy', 0, 0],
  ['Edit', 1, 7], ['Part', 1, 6], ['System', 1, 5], ['Part -', 1, 4], ['Group -', 1, 3], ['Bank -', 1, 2], ['Number -', 1, 1], ['Enter', 1, 0],
];
for (const [name, port, bit] of BUTTONS) {
  const b = document.createElement('button');
  b.textContent = name;
  const index = port * 8 + bit;
  const send = (down) => { if (state.node && state.running) state.node.port.postMessage({ type: 'button', index, down }); };
  b.addEventListener('pointerdown', (e) => { e.preventDefault(); b.setPointerCapture(e.pointerId); send(true); });
  b.addEventListener('pointerup', () => send(false));
  b.addEventListener('pointercancel', () => send(false));
  $('panel').append(b);
}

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
