// Digi Mac: dal WAV a 32 bit del registratore al formato scelto. Gira in un processo a parte (child_process.fork), così l'app non si ferma.
// Riceve un messaggio { files: [{ in, out }], opts: { fmt, bits, rate, kbps, norm } }, risponde { p } (0-1), poi { ok, files } o { err }.
//   wav e aiff li scrive questo file; flac, alac e aac li fa afconvert (è dentro macOS); mp3 lo fa lamejs.
const fs = require('fs'), path = require('path');
const { execFileSync } = require('child_process');
const AFCONVERT = process.env.DIGIMAC_AFCONVERT || '/usr/bin/afconvert';
const EXT = { wav: 'wav', aiff: 'aif', flac: 'flac', alac: 'm4a', mp3: 'mp3', aac: 'm4a' };
const CHUNK = 65536; // fotogrammi per volta

/* apre un WAV float a 32 bit stereo (anche con pezzi in più nell'intestazione, come quelli di afconvert) */
function openWav(file) {
  const fd = fs.openSync(file, 'r'), size = fs.fstatSync(fd).size, h = Buffer.alloc(12);
  fs.readSync(fd, h, 0, 12, 0);
  if (h.toString('latin1', 0, 4) !== 'RIFF' || h.toString('latin1', 8, 12) !== 'WAVE') { fs.closeSync(fd); throw new Error('non è un WAV: ' + path.basename(file)); }
  let at = 12, rate = 0;
  while (at + 8 <= size) {
    const c = Buffer.alloc(8); fs.readSync(fd, c, 0, 8, at);
    const id = c.toString('latin1', 0, 4), n = c.readUInt32LE(4);
    if (id === 'fmt ') { const f = Buffer.alloc(16); fs.readSync(fd, f, 0, 16, at + 8); rate = f.readUInt32LE(4); if (f.readUInt16LE(2) !== 2 || f.readUInt16LE(14) !== 32) { fs.closeSync(fd); throw new Error('WAV inatteso'); } }
    if (id === 'data') return { fd, rate, at: at + 8, frames: Math.floor(Math.min(n, size - at - 8) / 8) };
    at += 8 + n + (n & 1);
  }
  fs.closeSync(fd); throw new Error('WAV senza audio: ' + path.basename(file));
}
function eachChunk(w, fn) {
  const b = Buffer.alloc(CHUNK * 8);
  for (let i = 0; i < w.frames; i += CHUNK) {
    const n = Math.min(CHUNK, w.frames - i); fs.readSync(w.fd, b, 0, n * 8, w.at + i * 8);
    fn(new Float32Array(b.buffer, b.byteOffset, n * 2), n, i);
  }
}
function peakOf(file) { const w = openWav(file); let p = 0; eachChunk(w, x => { for (let i = 0; i < x.length; i++) { const a = Math.abs(x[i]); if (a > p) p = a; } }); fs.closeSync(w.fd); return p; }

/* float -> intero, con un pizzico di rumore (dither triangolare) a 16 bit: le code non si sgranano */
function toInt(v, g, bits) {
  const m = bits === 16 ? 32767 : 8388607;
  let y = v * g * m; if (bits === 16) y += Math.random() - Math.random();
  y = Math.round(y); return y > m ? m : y < -m - 1 ? -m - 1 : y;
}
function head(be, rate, bits, frames) {
  const by = bits / 8 * 2, n = frames * by;
  if (!be) { const h = Buffer.alloc(44); h.write('RIFF', 0); h.writeUInt32LE(36 + n, 4); h.write('WAVEfmt ', 8); h.writeUInt32LE(16, 16); h.writeUInt16LE(bits === 32 ? 3 : 1, 20); h.writeUInt16LE(2, 22);
    h.writeUInt32LE(rate, 24); h.writeUInt32LE(rate * by, 28); h.writeUInt16LE(by, 32); h.writeUInt16LE(bits, 34); h.write('data', 36); h.writeUInt32LE(n, 40); return h; }
  const h = Buffer.alloc(54); h.write('FORM', 0); h.writeUInt32BE(46 + n, 4); h.write('AIFFCOMM', 8); h.writeUInt32BE(18, 16); h.writeUInt16BE(2, 20); h.writeUInt32BE(frames, 22); h.writeUInt16BE(bits, 26);
  const e = Math.floor(Math.log2(rate)); h.writeUInt16BE(16383 + e, 28); h.writeUInt32BE(rate * 2 ** (31 - e), 30); /* frequenza in virgola mobile a 80 bit */
  h.write('SSND', 38); h.writeUInt32BE(8 + n, 42); return h;
}
/* wav (little endian) o aiff (big endian), 16, 24 o 32 float */
function writePcm(src, out, { be, bits, gain }, prog) {
  const w = openWav(src), by = bits / 8, fd = fs.openSync(out, 'w');
  try {
    fs.writeSync(fd, head(be, w.rate, bits, w.frames));
    eachChunk(w, (x, n, at) => {
      const b = Buffer.alloc(n * 2 * by);
      for (let i = 0; i < n * 2; i++) {
        if (bits === 32) b.writeFloatLE(x[i] * gain, i * 4);
        else { const v = toInt(x[i], gain, bits); be ? b.writeIntBE(v, i * by, by) : b.writeIntLE(v, i * by, by); }
      }
      fs.writeSync(fd, b); prog((at + n) / w.frames);
    });
  } finally { fs.closeSync(fd); fs.closeSync(w.fd); }
}
/* lamejs si può usare da qui solo nella versione da browser: si legge il file e si prende quello che definisce */
let lameLib = null;
function lame() { return lameLib || (lameLib = new Function(fs.readFileSync(require.resolve('@breezystack/lamejs'), 'utf8') + ';return lamejs;')()); }
function writeMp3(src, out, { kbps, gain }, prog) {
  const { Mp3Encoder } = lame();
  const w = openWav(src), fd = fs.openSync(out, 'w');
  try {
    const enc = new Mp3Encoder(2, w.rate, kbps), put = b => { if (b.length) fs.writeSync(fd, Buffer.from(b.buffer, b.byteOffset, b.length)); };
    eachChunk(w, (x, n, at) => {
      const l = new Int16Array(n), r = new Int16Array(n);
      for (let i = 0; i < n; i++) { l[i] = toInt(x[2 * i], gain, 16); r[i] = toInt(x[2 * i + 1], gain, 16); }
      for (let i = 0; i < n; i += 1152) put(enc.encodeBuffer(l.subarray(i, i + 1152), r.subarray(i, i + 1152)));
      prog((at + n) / w.frames);
    });
    put(enc.flush());
  } finally { fs.closeSync(fd); fs.closeSync(w.fd); }
}
const af = args => { try { execFileSync(AFCONVERT, args, { stdio: ['ignore', 'pipe', 'pipe'] }); } catch (e) { throw new Error('afconvert: ' + (String(e.stderr || '').trim().split('\n')[0] || e.message)); } };

function convert(files, o, prog = () => {}) {
  if (!EXT[o.fmt]) throw new Error('formato sconosciuto: ' + o.fmt);
  /* un guadagno solo per tutta la registrazione: gli equilibri tra le tracce non cambiano */
  const top = o.norm ? Math.max(...files.map(f => peakOf(f.in))) : 0, gain = o.norm && top > 1e-5 ? 10 ** (-1 / 20) / top : 1;
  const bits = [16, 24, 32].includes(+o.bits) ? +o.bits : 24, kbps = [128, 192, 256, 320].includes(+o.kbps) ? +o.kbps : 320, done = [];
  files.forEach((f, k) => {
    const step = p => prog((k + p) / files.length), tmp = [f.in + '.sr.wav', f.in + '.pcm.wav'];
    try {
      let src = f.in; const w = openWav(src); fs.closeSync(w.fd);
      if (+o.rate && +o.rate !== w.rate) { af(['-f', 'WAVE', '-d', 'LEF32@' + (+o.rate), '-r', '127', '--src-complexity', 'bats', src, tmp[0]]); src = tmp[0]; }
      if (o.fmt === 'wav') writePcm(src, f.out, { be: false, bits, gain }, step);
      else if (o.fmt === 'aiff') writePcm(src, f.out, { be: true, bits: Math.min(24, bits), gain }, step);
      else if (o.fmt === 'mp3') writeMp3(src, f.out, { kbps, gain }, step);
      else {
        writePcm(src, tmp[1], { be: false, bits: o.fmt === 'aac' ? 32 : Math.min(24, bits), gain }, p => step(p * .6));
        af(o.fmt === 'flac' ? ['-f', 'flac', '-d', 'flac', tmp[1], f.out] : o.fmt === 'alac' ? ['-f', 'm4af', '-d', 'alac', tmp[1], f.out]
          : ['-f', 'm4af', '-d', 'aac', '-b', String(kbps * 1000), '-q', '127', '-s', '1', tmp[1], f.out]);
      }
      if (!fs.statSync(f.out).size) throw new Error('file vuoto');
      done.push(f.out); step(1);
    } catch (e) { try { fs.unlinkSync(f.out); } catch (x) {} throw e; }
    finally { for (const t of tmp) try { fs.unlinkSync(t); } catch (e) {} }
  });
  return done;
}
module.exports = { convert, EXT };

if (process.send) process.on('message', m => {
  let last = 0;
  try { const files = convert(m.files, m.opts, p => { const n = Date.now(); if (n - last > 150) { last = n; process.send({ p }); } }); process.send({ ok: 1, files }, () => process.exit(0)); }
  catch (e) { process.send({ err: e.message }, () => process.exit(1)); }
});
