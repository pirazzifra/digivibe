// Digi Mac: finestra a schermo intero con l'app, permessi già concessi e ponte audio incluso.
const { app, BrowserWindow, session, Menu, powerSaveBlocker, globalShortcut } = require('electron');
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

function startBridge() {
  wss = new WebSocketServer({ host: '127.0.0.1', port: WS_PORT });
  wss.on('connection', ws => { for (const k in infoLines) ws.send(infoLines[k]); });
  wss.on('listening', () => { startHelper('tk'); startHelper('tn'); });
  wss.on('error', e => {
    /* porta occupata: di solito c'è ancora il vecchio ponte Python acceso. L'app si collega a quello. */
    console.error('[ws]', e.code || e.message);
    wss = null;
  });
}

/* ---------- finestra ---------- */
function createWindow() {
  win = new BrowserWindow({
    width: 1440, height: 900, backgroundColor: '#000000', title: 'Digi Mac',
    autoHideMenuBar: true,
    webPreferences: { backgroundThrottling: false, contextIsolation: true, nodeIntegration: false, spellcheck: false }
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
  powerSaveBlocker.start('prevent-display-sleep');
  startBridge();
  createWindow();
  setTimeout(() => checkForUpdate(win), 6000);
  globalShortcut.register('CommandOrControl+Alt+I', () => { if (win) win.webContents.toggleDevTools(); });
  app.on('activate', () => { if (!win) createWindow(); });
});

app.on('before-quit', () => { quitting = true; for (const k in helpers) { clearTimeout(restartTimers[k]); if (helpers[k]) helpers[k].kill(); } if (wss) wss.close(); });
app.on('window-all-closed', () => app.quit());
