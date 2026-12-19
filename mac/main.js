// Digi Mac: finestra a schermo intero con l'app, permessi già concessi e ponte audio incluso.
const { app, BrowserWindow, session, Menu, powerSaveBlocker, globalShortcut, ipcMain, shell } = require('electron');
const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');
const { WebSocketServer } = require('ws');
const { checkForUpdate } = require('./updater');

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
function fxmKey(l) { const a = l.split(' '); return a[0] === 'd' || a[0] === 'r' ? a[0] + a[1] : a[0] === 's' ? 's' + a[1] + ':' + a[2] + ':' + a[3] : a[0]; }
function onAppMsg(raw) {
  let m; try { m = JSON.parse(raw); } catch (e) { return; }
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

app.on('before-quit', () => { quitting = true; for (const k in helpers) { clearTimeout(restartTimers[k]); if (helpers[k]) helpers[k].kill(); } vocStop(); fxmStop(); if (wss) wss.close(); });
app.on('window-all-closed', () => app.quit());
