// ROM handling for the browser build. The ROMs are the user's own: they are read from files the
// user picks, kept in this browser's IndexedDB, and never leave the machine.
//
// Same joins as D110AudioProcessor::tryAssembleRomsFromChipDumps(), verified byte for byte there:
//   control = firmware IC19 (32 KB) ++ presets IC12 (128 KB)
//   PCM     = wave IC8 (512 KB)     ++ wave IC7 (512 KB)      (this order)
// Chips are recognised on content (SHA-1), so file names do not matter.

const CHIPS = {
  firmware: { sha1: '28635510f30d6c1fb88e00da03e5b4e045c380cb', size: 32768, label: 'd-110.v1.10.ic19.bin (firmware v1.10, IC19)' },
  presets: { sha1: '05587a0542b01625dcde37de5bb339880e47eb93', size: 131072, label: 'r15179873-lh5310-97.ic12.bin (presets, IC12)' },
  ic7: { sha1: '6760d14900161b8715c2bfd4ebe997877087c90c', size: 524288, label: 'r15179878.ic7.bin (wave ROM, IC7)' },
  ic8: { sha1: '9c59f50518a070461b2ec6cb4e43ee7cc1e905b6', size: 524288, label: 'r15179880.ic8.bin (wave ROM, IC8)' },
  boss: { sha1: '17bd2887711c5c5458aba6d3be5972b2096eb450', size: 32768, label: 'r15179879.ic6.bin (reverb, IC6, optional)' },
};
const CONTROL_IMAGE_SIZE = 32768 + 131072; // ctrl_d110_v1.10.bin
const PCM_IMAGE_SIZE = 1048576;            // pcm_d110.bin
const CGROM_SIZE = 4096;                   // msm6222b-01.bin, the LCD character ROM

export async function sha1(bytes) {
  const d = await crypto.subtle.digest('SHA-1', bytes);
  return [...new Uint8Array(d)].map((b) => b.toString(16).padStart(2, '0')).join('');
}

// Files picked by the user -> [{name, data: Uint8Array}], zip archives expanded.
export async function readEntries(files) {
  const out = [];
  for (const f of files) {
    const data = new Uint8Array(await f.arrayBuffer());
    if (/\.zip$/i.test(f.name)) out.push(...(await unzip(data)));
    else out.push({ name: f.name, data });
  }
  return out;
}

// Minimal zip reader (stored and deflate entries), enough for a MAME romset.
async function unzip(z) {
  const dv = new DataView(z.buffer, z.byteOffset, z.byteLength);
  let eocd = -1;
  for (let i = z.length - 22; i >= Math.max(0, z.length - 65557); i--) {
    if (dv.getUint32(i, true) === 0x06054b50) { eocd = i; break; }
  }
  if (eocd < 0) return [];
  const count = dv.getUint16(eocd + 10, true);
  let p = dv.getUint32(eocd + 16, true);
  const out = [];
  for (let n = 0; n < count && dv.getUint32(p, true) === 0x02014b50; n++) {
    const method = dv.getUint16(p + 10, true);
    const csize = dv.getUint32(p + 20, true);
    const nameLen = dv.getUint16(p + 28, true), extraLen = dv.getUint16(p + 30, true), cmtLen = dv.getUint16(p + 32, true);
    const local = dv.getUint32(p + 42, true);
    const name = new TextDecoder().decode(z.subarray(p + 46, p + 46 + nameLen));
    p += 46 + nameLen + extraLen + cmtLen;
    if (name.endsWith('/')) continue;
    const start = local + 30 + dv.getUint16(local + 26, true) + dv.getUint16(local + 28, true);
    const raw = z.subarray(start, start + csize);
    try {
      if (method === 0) out.push({ name, data: raw.slice() });
      else if (method === 8) {
        const stream = new Blob([raw]).stream().pipeThrough(new DecompressionStream('deflate-raw'));
        out.push({ name, data: new Uint8Array(await new Response(stream).arrayBuffer()) });
      }
    } catch (e) { /* skip an unreadable entry */ }
  }
  return out;
}

// -> { roms: {firmware, presets, cgrom, control, pcm, boss}|null, found: [labels], missing: [labels] }
export async function assemble(entries) {
  const chip = {};
  let controlImage = null, pcmImage = null, cgrom = null;
  for (const { name, data } of entries) {
    if (data.length === CONTROL_IMAGE_SIZE) { controlImage = data; continue; }
    if (data.length === PCM_IMAGE_SIZE) { pcmImage = data; continue; }
    if (data.length === CGROM_SIZE) { cgrom = data; continue; }
    for (const [key, c] of Object.entries(CHIPS)) {
      if (data.length === c.size && !chip[key] && (await sha1(data)) === c.sha1) chip[key] = data;
    }
  }
  const join = (a, b) => { const j = new Uint8Array(a.length + b.length); j.set(a); j.set(b, a.length); return j; };
  if (!controlImage && chip.firmware && chip.presets) controlImage = join(chip.firmware, chip.presets);
  if (!pcmImage && chip.ic7 && chip.ic8) pcmImage = join(chip.ic8, chip.ic7);

  const found = [], missing = [];
  (controlImage ? found : missing).push('Control ROM (firmware IC19 + presets IC12, or ctrl_d110_v1.10.bin)');
  (pcmImage ? found : missing).push('PCM ROM (wave ICs IC8 + IC7, or pcm_d110.bin)');
  (cgrom ? found : missing).push('msm6222b-01.bin (LCD character ROM, 4 KB)');
  if (chip.boss) found.push('Reverb ROM IC6');
  if (!controlImage || !pcmImage || !cgrom) return { roms: null, found, missing };
  return {
    roms: {
      firmware: controlImage.slice(0, 32768),
      presets: controlImage.slice(32768, CONTROL_IMAGE_SIZE),
      cgrom, control: controlImage, pcm: pcmImage, boss: chip.boss || null,
    },
    found, missing,
  };
}

// ---- persistence: one IndexedDB record, on this browser only
const DB = 'di111', STORE = 'kv';
function db() {
  return new Promise((res, rej) => {
    const r = indexedDB.open(DB, 1);
    r.onupgradeneeded = () => r.result.createObjectStore(STORE);
    r.onsuccess = () => res(r.result);
    r.onerror = () => rej(r.error);
  });
}
export async function saveRoms(roms) {
  const d = await db();
  return new Promise((res, rej) => { const t = d.transaction(STORE, 'readwrite'); t.objectStore(STORE).put(roms, 'roms'); t.oncomplete = res; t.onerror = () => rej(t.error); });
}
export async function loadRoms() {
  const d = await db();
  return new Promise((res, rej) => { const q = d.transaction(STORE).objectStore(STORE).get('roms'); q.onsuccess = () => res(q.result || null); q.onerror = () => rej(q.error); });
}
export async function forgetRoms() {
  const d = await db();
  return new Promise((res, rej) => { const t = d.transaction(STORE, 'readwrite'); t.objectStore(STORE).delete('roms'); t.oncomplete = res; t.onerror = () => rej(t.error); });
}

// Battery RAM (patches, timbres, system settings the unit keeps between sessions), 32 KB.
export async function saveRam(ram) {
  const d = await db();
  return new Promise((res, rej) => { const t = d.transaction(STORE, 'readwrite'); t.objectStore(STORE).put(ram, 'ram'); t.oncomplete = res; t.onerror = () => rej(t.error); });
}
export async function loadRam() {
  const d = await db();
  return new Promise((res, rej) => { const q = d.transaction(STORE).objectStore(STORE).get('ram'); q.onsuccess = () => res(q.result || null); q.onerror = () => rej(q.error); });
}
export async function forgetRam() {
  const d = await db();
  return new Promise((res, rej) => { const t = d.transaction(STORE, 'readwrite'); t.objectStore(STORE).delete('ram'); t.oncomplete = res; t.onerror = () => rej(t.error); });
}
