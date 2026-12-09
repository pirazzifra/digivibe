// Digi Mac: finestra a schermo intero con l'app, permessi già concessi e ponte audio incluso.
const { app, BrowserWindow, session, Menu, powerSaveBlocker, globalShortcut } = require('electron');
const { spawn } = require('child_process');
const path = require('path');
const fs = require('fs');
const { WebSocketServer } = require('ws');
const { checkForUpdate } = require('./updater');

const WS_PORT = 8765;
let win = null, wss = null, helper = null, quitting = false, restartTimer = null;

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
function startHelper() {
  if (quitting || helper) return;
  const p = helperPath();
  if (!p) { broadcast(JSON.stringify({ type: 'status', msg: 'ponte non incluso in questa versione' })); return; }
  helper = spawn(p, [], { stdio: ['ignore', 'pipe', 'pipe'] });
  let buf = '';
  helper.stdout.on('data', d => {
    buf += d.toString('utf8');
    let i;
    while ((i = buf.indexOf('\n')) >= 0) { const l = buf.slice(0, i).trim(); buf = buf.slice(i + 1); if (l) { lastInfo(l); broadcast(l); } }
  });
  helper.stderr.on('data', d => console.error('[ponte]', d.toString().trim()));
  helper.on('error', e => { console.error('[ponte] errore', e.message); helper = null; scheduleRestart(3000); });
  helper.on('exit', code => { helper = null; if (!quitting) scheduleRestart(code === 2 ? 1000 : 3000); });
}
function scheduleRestart(ms) { clearTimeout(restartTimer); restartTimer = setTimeout(startHelper, ms); }
/* chi si collega dopo l'avvio riceve subito l'ultimo "info" */
let infoLine = null;
function lastInfo(l) { if (l.includes('"type":"info"')) infoLine = l; }

function startBridge() {
  wss = new WebSocketServer({ host: '127.0.0.1', port: WS_PORT });
  wss.on('connection', ws => { if (infoLine) ws.send(infoLine); });
  wss.on('listening', startHelper);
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

app.on('before-quit', () => { quitting = true; clearTimeout(restartTimer); if (helper) helper.kill(); if (wss) wss.close(); });
app.on('window-all-closed', () => app.quit());
