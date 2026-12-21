// Digi Mac: finestra a schermo intero con l'app, permessi già concessi e ponte audio incluso.
const { app, BrowserWindow, session, Menu, powerSaveBlocker, globalShortcut, ipcMain, shell } = require('electron');
const { spawn, fork } = require('child_process');
const path = require('path');
const fs = require('fs');
const { WebSocketServer } = require('ws');
const { checkForUpdate } = require('./updater');
const { EXT: REC_EXT } = require('./convert');

const WS_PORT = 8765;
let win = null, wss = null, quitting = false;

const gotLock = app.requestSingleInstanceLock();
if (!gotLock) app.quit();
else app.on('second-instance', () => { if (win) { if (win.isMinimized()) win.restore(); win.focus(); } });

/* ---------- ponte audio ---------- */
function helperPath() {
  const packaged = path.join(process.resourcesPath || '', 'ponte');
  if (app.isPackaged && fs.existsSync(packaged)) return packaged;
  const dev = path.join(__dirname, 'helper', 'ponte');
  return fs.existsSync(dev) ? dev : null;
}
function broadcast(line) {
  if (!wss) return;
  for (const c of wss.clients) if (c.readyState === 1) c.send(line);
}
/* due ponti: Digitakt (righe così come sono) e Digitone (stessa scheda a 42 ingressi; le sue righe portano "m":"tn") */
const helpers = { tk: null, tn: null }, restartTimers = {};
const HELP_ARGS = { tk: [], tn: ['--device', 'Digitone'] };
function startHelper(k = 'tk') {
  if (quitting || helpers[k]) return;
  const p = helperPath();
  if (!p) { if (k === 'tk') broadcast(JSON.stringify({ type: 'status', msg: 'ponte non incluso in questa versione' })); return; }
  const h = helpers[k] = spawn(p, HELP_ARGS[k], { stdio: ['ignore', 'pipe', 'pipe'] });
  let buf = '';
  h.stdout.on('data', d => {
    buf += d.toString('utf8');
    let i;
    while ((i = buf.indexOf('\n')) >= 0) {
      let l = buf.slice(0, i).trim(); buf = buf.slice(i + 1);
      if (!l) continue;
      if (k === 'tn') l = l.replace(/^\{/, '{"m":"tn",');
      lastInfo(l, k); broadcast(l);
    }
  });
  h.stderr.on('data', d => console.error('[ponte ' + k + ']', d.toString().trim()));
  h.on('error', e => { console.error('[ponte ' + k + '] errore', e.message); helpers[k] = null; scheduleRestart(k, 3000); });
  h.on('exit', code => { helpers[k] = null; if (!quitting) scheduleRestart(k, code === 2 ? 1000 : 3000); });
}
function scheduleRestart(k, ms) { clearTimeout(restartTimers[k]); restartTimers[k] = setTimeout(() => startHelper(k), ms); }
/* chi si collega dopo l'avvio riceve subito l'ultimo "info" */
const infoLines = {};
function lastInfo(l, k) { if (l.includes('"type":"info"')) infoLines[k] = l; }

/* ---------- vocoder (12/12): parte quando l'app lo accende, comandi dall'app via WebSocket ---------- */
let voc = null, vocArgs = null, vocTimer = 0;
function vocPath() {
  const packaged = path.join(process.resourcesPath || '', 'vocoder');
  if (app.isPackaged && fs.existsSync(packaged)) return packaged;
  const dev = path.join(__dirname, 'helper', 'vocoder');
  return fs.existsSync(dev) ? dev : null;
}
function vocStop() { clearTimeout(vocTimer); vocArgs = null; if (voc) { const v = voc; voc = null; try { v.stdin.write('quit\n'); } catch (e) {} setTimeout(() => { try { v.kill(); } catch (e) {} }, 300); } }
function vocStart(args, lines) {
  if (voc) { const v = voc; voc = null; try { v.kill(); } catch (e) {} }
  clearTimeout(vocTimer); vocArgs = { args, lines };
  const p = vocPath();
  if (!p) { broadcast(JSON.stringify({ type: 'vstatus', msg: 'vocoder non incluso in questa versione: ricostruisci con helper/build.sh' })); return; }
  const v = voc = spawn(p, args, { stdio: ['pipe', 'pipe', 'pipe'] });
  for (const l of lines || []) v.stdin.write(l + '\n');
  let buf = '';
  v.stdout.on('data', d => { buf += d.toString('utf8'); let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i).trim(); buf = buf.slice(i + 1); if (l) broadcast(l); } });
  v.stderr.on('data', d => console.error('[vocoder]', d.toString().trim()));
  v.stdin.on('error', () => {});
  v.on('exit', () => { if (voc !== v) return; voc = null; if (!quitting && vocArgs) vocTimer = setTimeout(() => vocArgs && vocStart(vocArgs.args, vocArgs.lines), 2000); });
}
/* ---------- effetti del Mac (19/12): delay e riverberi sull'audio di Overbridge, stesso schema del vocoder ---------- */
let fxm = null, fxmArgs = null, fxmTimer = 0;
function fxmPath() {
  const packaged = path.join(process.resourcesPath || '', 'effetti');
  if (app.isPackaged && fs.existsSync(packaged)) return packaged;
  const dev = path.join(__dirname, 'helper', 'effetti');
  return fs.existsSync(dev) ? dev : null;
}
function fxmStop() { clearTimeout(fxmTimer); fxmArgs = null; if (fxm) { const v = fxm; fxm = null; try { v.stdin.write('quit\n'); } catch (e) {} setTimeout(() => { try { v.kill(); } catch (e) {} }, 300); } }
function fxmStart(args, lines) {
  if (fxm) { const v = fxm; fxm = null; try { v.kill(); } catch (e) {} }
  clearTimeout(fxmTimer); fxmArgs = { args, lines: new Map(lines.map(l => [fxmKey(l), l])) };
  const p = fxmPath();
  if (!p) { broadcast(JSON.stringify({ type: 'xstatus', msg: 'effetti del Mac non inclusi in questa versione: ricostruisci con helper/build.sh' })); return; }
  const v = fxm = spawn(p, args, { stdio: ['pipe', 'pipe', 'pipe'] });
  for (const l of fxmArgs.lines.values()) v.stdin.write(l + '\n');
  let buf = '';
  v.stdout.on('data', d => { buf += d.toString('utf8'); let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i).trim(); buf = buf.slice(i + 1); if (l) broadcast(l); } });
  v.stderr.on('data', d => console.error('[effetti]', d.toString().trim()));
  v.stdin.on('error', () => {});
  v.on('exit', () => { if (fxm !== v) return; fxm = null; if (!quitting && fxmArgs) fxmTimer = setTimeout(() => fxmArgs && fxmStart(fxmArgs.args, [...fxmArgs.lines.values()]), 2000); });
}
/* per ripartire dopo un'uscita: si tiene l'ultima riga di ogni comando (d 0, r 2, s 0 3 4, bpm...) */
function fxmKey(l) { const a = l.split(' '); return a[0] === 'd' || a[0] === 'r' || a[0] === 'a' ? a[0] + a[1] : a[0] === 'i' ? 'i' + a[1] + ':' + a[2] : a[0] === 's' ? 's' + a[1] + ':' + a[2] + ':' + a[3] : a[0]; }
/* ---------- registratore (21/12): il programma "registra" scrive WAV grezzi, convert.js li porta nel formato scelto ----------
   Finiti in Documenti/Digi Mac/Registrazioni; i grezzi stanno in "in lavorazione" e si cancellano solo quando la conversione è riuscita. */
let rec = null, recOpts = null, recJobs = 0, recOpen = false;
const recDir = () => path.join(syxRoot(), 'Registrazioni'), recRaw = () => path.join(recDir(), 'in lavorazione');
const recSay = o => broadcast(JSON.stringify(o)), recErr = msg => recSay({ type: 'rstatus', msg });
function recPath() {
  const packaged = path.join(process.resourcesPath || '', 'registra');
  if (app.isPackaged && fs.existsSync(packaged)) return packaged;
  const dev = path.join(__dirname, 'helper', 'registra');
  return fs.existsSync(dev) ? dev : null;
}
function recStart() {
  recOpen = true; if (rec) { if (rec.info) broadcast(rec.info); return; }
  const p = recPath();
  if (!p) { recErr('registratore non incluso in questa versione: ricostruisci con helper/build.sh'); return; }
  const v = rec = spawn(p, [], { stdio: ['pipe', 'pipe', 'pipe'] });
  let buf = '';
  v.stdout.setEncoding('utf8');
  v.stdout.on('data', d => { buf += d; let i; while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i).trim(); buf = buf.slice(i + 1); if (!l) continue;
    if (l.includes('"type":"rinfo"')) v.info = l;
    if (l.includes('"type":"rrec"')) v.on_ = true;
    if (l.includes('"type":"rend"')) { v.on_ = false; try { recEnd(JSON.parse(l)); } catch (e) { recErr('registrazione finita male: ' + e.message); } }
    broadcast(l); } });
  v.stderr.on('data', d => console.error('[registra]', d.toString().trim()));
  v.stdin.on('error', () => {});
  v.on('error', e => { if (rec === v) rec = null; recErr('il registratore non parte: ' + e.message); });
  v.on('exit', () => { if (rec === v) rec = null; if (v.on_) recErr('il registratore si è fermato: il file grezzo è in Registrazioni › in lavorazione'); recSay({ type: 'roff' }); if (!quitting && recOpen) setTimeout(() => { if (recOpen && !rec) recStart(); }, 2000); });
}
/* si chiude da solo quando ha finito di scrivere: mai kill mentre registra */
function recStop() { recOpen = false; if (rec) try { rec.stdin.write('quit\n'); } catch (e) {} }
function recName(n) { return String(n || '').normalize('NFC').replace(/[\\/:*?"<>|\x00-\x1f]/g, '-').replace(/^\.+/, '').trim().slice(0, 80) || 'registrazione'; }
function recBegin(m) {
  if (!rec || rec.on_) return;
  recOpts = { name: recName(m.name), ...m.opts };
  try { fs.mkdirSync(recRaw(), { recursive: true }); } catch (e) { recErr('non riesco a creare la cartella Registrazioni: ' + e.message); return; }
  let base = path.join(recRaw(), recOpts.name), k = 2; const used = b => fs.readdirSync(recRaw()).some(f => f.startsWith(path.basename(b)));
  while (used(base)) base = path.join(recRaw(), recOpts.name + ' (' + (k++) + ')');
  const o = recOpts, b = x => (x ? 1 : 0);
  rec.stdin.write(`rec ${b(o.sum)} ${b(o.stems)} ${b(o.tk)} ${b(o.tn)} ${base}\n`);
}
function recEnd(r) {
  if (!r.files.length) return;
  const o = recOpts, ext = REC_EXT[o.fmt] || 'wav', many = r.files.length > 2, raw0 = path.basename(r.files[0].p);
  /* il nome grezzo può avere un numero in più: si tolgono nome e numero e resta la coda (" TAKT T01") */
  const tail = p => { const m = /( TAKT| TONE)( T\d\d)?\.wav$/.exec(path.basename(p)); return m ? m[0].slice(0, -4) : ''; };
  let k = 1, out; const nm = () => o.name + (k > 1 ? ' (' + k + ')' : '');
  fs.mkdirSync(recDir(), { recursive: true });
  if (many) { while (fs.existsSync(path.join(recDir(), nm()))) k++; fs.mkdirSync(path.join(recDir(), nm())); out = f => path.join(recDir(), nm(), nm() + tail(f) + '.' + ext); }
  else { out = f => path.join(recDir(), nm() + tail(f) + '.' + ext); while (r.files.some(f => fs.existsSync(out(f.p)))) k++; }
  const files = r.files.map(f => ({ in: f.p, out: out(f.p) }));
  recJobs++; recSay({ type: 'rconv', p: 0, n: files.length });
  const c = fork(path.join(__dirname, 'convert.js'), [], { stdio: ['ignore', 'ignore', 'inherit', 'ipc'] }); let end = false;
  const fail = msg => { if (end) return; end = true; recJobs--; recErr('conversione non riuscita (' + msg + '). La registrazione è salva in WAV: Registrazioni › in lavorazione › ' + raw0); recList(); };
  c.on('message', m => {
    if (m.p != null) recSay({ type: 'rconv', p: m.p, n: files.length });
    else if (m.err) fail(m.err);
    else if (m.ok) { end = true; recJobs--; for (const f of files) try { fs.unlinkSync(f.in); } catch (e) {}
      recSay({ type: 'rdone', name: many ? nm() : path.basename(files[0].out), n: files.length, lost: r.lost, clip: r.files.reduce((a, f) => a + f.clip, 0) }); recList(); }
  });
  c.on('error', e => fail(e.message)); c.on('exit', code => { if (code) fail('codice ' + code); });
  c.send({ files, opts: o });
}
function recList() {
  const out = [], add = (dir, raw) => { let L = []; try { L = fs.readdirSync(dir, { withFileTypes: true }); } catch (e) { return; }
    for (const d of L) { if (d.name.startsWith('.') || d.name === 'in lavorazione') continue; try { const st = fs.statSync(path.join(dir, d.name)); let size = st.size, n = 1;
      if (d.isDirectory()) { const F = fs.readdirSync(path.join(dir, d.name)); n = F.length; size = F.reduce((a, f) => a + fs.statSync(path.join(dir, d.name, f)).size, 0); }
      out.push({ name: d.name, n, dir: d.isDirectory(), size, t: st.mtimeMs, raw }); } catch (e) {} } };
  add(recDir(), false); if (!recJobs && !(rec && rec.on_)) add(recRaw(), true);
  recSay({ type: 'rlist', files: out.sort((a, b) => b.t - a.t).slice(0, 40) });
}
function onRec(m) {
  if (m.rec === 'open') { recStart(); recList(); }
  else if (m.rec === 'close') { if (!(rec && rec.on_)) recStop(); }
  else if (m.rec === 'start') recBegin(m);
  else if (m.rec === 'stop') { if (recOpts && m.opts) Object.assign(recOpts, { fmt: m.opts.fmt, bits: m.opts.bits, rate: m.opts.rate, kbps: m.opts.kbps, norm: m.opts.norm }); if (rec) try { rec.stdin.write('stop\n'); } catch (e) {} }
  else if (m.rec === 'show') { const d = m.raw ? recRaw() : recDir(), f = m.name ? path.join(d, path.basename(String(m.name))) : null;
    if (f && fs.existsSync(f)) shell.showItemInFolder(f); else { fs.mkdirSync(recDir(), { recursive: true }); shell.openPath(recDir()); } }
}
function onAppMsg(raw) {
  let m; try { m = JSON.parse(raw); } catch (e) { return; }
  if (m && m.rec) { onRec(m); return; }
  if (m && m.fxm) {
    if (m.fxm === 'start') fxmStart(Array.isArray(m.args) ? m.args.map(String) : [], Array.isArray(m.lines) ? m.lines.map(String) : []);
    else if (m.fxm === 'stop') fxmStop();
    else if (m.fxm === 'set' && typeof m.l === 'string') {
      const l = m.l.replace(/[\r\n]/g, ' '), k = l.split(' ')[0];
      if (fxmArgs && k !== 'click' && k !== 'reset' && k !== 'quit') fxmArgs.lines.set(fxmKey(l), l);
      if (fxm) try { fxm.stdin.write(l + '\n'); } catch (e) {}
    }
    return;
  }
  if (!m || !m.voc) return;
  if (m.voc === 'start') vocStart(Array.isArray(m.args) ? m.args.map(String) : [], Array.isArray(m.lines) ? m.lines.map(String) : []);
  else if (m.voc === 'stop') vocStop();
  else if (m.voc === 'set' && typeof m.l === 'string') {
    if (vocArgs) { const k = m.l.split(' ')[0]; vocArgs.lines = vocArgs.lines.filter(x => x.split(' ')[0] !== k || k === 'play' || k === 'frz'); if (k !== 'play' && k !== 'frz' && k !== 'x' && k !== 'y') vocArgs.lines.push(m.l); }
    if (voc) try { voc.stdin.write(m.l.replace(/[\r\n]/g, ' ') + '\n'); } catch (e) {}
  }
}

function startBridge() {
  wss = new WebSocketServer({ host: '127.0.0.1', port: WS_PORT });
  wss.on('connection', ws => { for (const k in infoLines) ws.send(infoLines[k]); ws.on('message', d => onAppMsg(d.toString())); });
  wss.on('listening', () => { startHelper('tk'); startHelper('tn'); });
  wss.on('error', e => {
    /* porta occupata: di solito c'è ancora il vecchio ponte Python acceso. L'app si collega a quello. */
    console.error('[ws]', e.code || e.message);
    wss = null;
  });
}

/* ---------- cartella dei SysEx (17/12): Documenti/Digi Mac/SysEx ----------
   I dump ricevuti dalle macchine si salvano qui da soli; FILE › Apri SysEx elenca questa cartella
   (e la vecchia cartella backup, così i file di prima restano a portata). */
const syxRoot = () => path.join(app.getPath('documents'), 'Digi Mac');
const SYX_DIRS = { SysEx: 'SysEx', backup: 'backup' };
const safeName = n => path.basename(String(n || '')).replace(/[\\/:*?"<>|]/g, '-').slice(0, 120) || 'dump.syx';
function syxDev(file) {
  try { const fd = fs.openSync(file, 'r'), b = Buffer.alloc(8); fs.readSync(fd, b, 0, 8, 0); fs.closeSync(fd);
    if (b[0] === 0xF0 && b[1] === 0x00 && b[2] === 0x20 && b[3] === 0x3C) return b[4] === 0x15 ? 'tn' : b[4] === 0x14 ? 'tk' : '';
  } catch (e) {}
  return '';
}
function syxIpc() {
  ipcMain.handle('syx:dir', () => path.join(syxRoot(), 'SysEx'));
  ipcMain.handle('syx:save', (_e, name, bytes) => {
    const dir = path.join(syxRoot(), 'SysEx');
    fs.mkdirSync(dir, { recursive: true });
    let n = safeName(name); if (!/\.syx$/i.test(n)) n += '.syx';
    let f = path.join(dir, n), k = 2;
    while (fs.existsSync(f)) f = path.join(dir, n.replace(/\.syx$/i, '') + ' (' + (k++) + ').syx');
    fs.writeFileSync(f, Buffer.from(bytes));
    return { name: path.basename(f), dir: 'SysEx' };
  });
  ipcMain.handle('syx:list', () => {
    const out = [];
    for (const d in SYX_DIRS) {
      const dir = path.join(syxRoot(), SYX_DIRS[d]);
      let names = []; try { names = fs.readdirSync(dir); } catch (e) { continue; }
      for (const n of names) {
        if (!/\.syx$/i.test(n)) continue;
        const f = path.join(dir, n);
        try { const st = fs.statSync(f); out.push({ name: n, dir: d, size: st.size, mtime: st.mtimeMs, dev: syxDev(f) }); } catch (e) {}
      }
    }
    return out.sort((a, b) => b.mtime - a.mtime);
  });
  ipcMain.handle('syx:read', (_e, d, name) => {
    if (!SYX_DIRS[d]) throw new Error('cartella sconosciuta');
    const b = fs.readFileSync(path.join(syxRoot(), SYX_DIRS[d], safeName(name)));
    return new Uint8Array(b.buffer, b.byteOffset, b.length);
  });
  ipcMain.handle('syx:reveal', () => { const dir = path.join(syxRoot(), 'SysEx'); fs.mkdirSync(dir, { recursive: true }); return shell.openPath(dir); });
}

/* ---------- finestra ---------- */
function createWindow() {
  win = new BrowserWindow({
    width: 1440, height: 900, backgroundColor: '#000000', title: 'Digi Mac',
    autoHideMenuBar: true,
    webPreferences: { preload: path.join(__dirname, 'preload.js'), backgroundThrottling: false, contextIsolation: true, nodeIntegration: false, spellcheck: false }
  });
  win.loadFile(path.join(__dirname, 'www', 'index.html'));
  if (!process.argv.includes('--windowed')) win.setFullScreen(true);
  win.on('closed', () => { win = null; });
  win.webContents.on('console-message', (_e, level, msg) => { if (level >= 2) console.error('[app]', msg); });
}

app.whenReady().then(() => {
  if (!gotLock) return;
  const ses = session.defaultSession;
  const ok = new Set(['midi', 'midiSysex', 'media', 'audioCapture', 'hid', 'fullscreen', 'clipboard-sanitized-write']);
  ses.setPermissionRequestHandler((_wc, perm, cb) => cb(ok.has(perm)));
  ses.setPermissionCheckHandler((_wc, perm) => ok.has(perm));
  /* backup automatico dei SysEx: i file digimac-backup-* vanno senza domande in Documenti/Digi Mac/backup; gli altri salvataggi chiedono dove */
  ses.on('will-download', (_e, item) => {
    const n = item.getFilename();
    if (!n.startsWith('digimac-backup-')) return;
    const dir = path.join(app.getPath('documents'), 'Digi Mac', 'backup');
    try { fs.mkdirSync(dir, { recursive: true }); } catch (e) {}
    item.setSavePath(path.join(dir, n));
  });
  /* DualSense: via WebHID (tasto microfono). Nessuna finestra di scelta: prende il primo controller Sony. */
  ses.setDevicePermissionHandler(d => d.deviceType === 'hid');
  ses.on('select-hid-device', (e, details, cb) => {
    e.preventDefault();
    const d = details.deviceList.find(x => x.vendorId === 0x054c) || null;
    cb(d ? d.deviceId : '');
  });

  Menu.setApplicationMenu(Menu.buildFromTemplate([
    { role: 'appMenu' },
    { label: 'Vista', submenu: [{ role: 'togglefullscreen' }, { role: 'reload' }, { role: 'toggleDevTools' }] },
    { role: 'windowMenu' }
  ]));
  syxIpc();
  powerSaveBlocker.start('prevent-display-sleep');
  startBridge();
  createWindow();
  setTimeout(() => checkForUpdate(win), 6000);
  globalShortcut.register('CommandOrControl+Alt+I', () => { if (win) win.webContents.toggleDevTools(); });
  app.on('activate', () => { if (!win) createWindow(); });
});

app.on('before-quit', () => { quitting = true; for (const k in helpers) { clearTimeout(restartTimers[k]); if (helpers[k]) helpers[k].kill(); } vocStop(); fxmStop(); recStop(); if (wss) wss.close(); });
app.on('window-all-closed', () => app.quit());
