// Aggiornamento di Digi Mac: controlla all'avvio l'ultima versione su GitHub e, se Francesco clicca "Aggiorna",
// scarica il .dmg giusto, sostituisce l'app in Applicazioni e la riapre. Mai in automatico, mai mentre suoni.
const { app, dialog } = require('electron');
const { spawn, execFileSync } = require('child_process');
const fs = require('fs');
const os = require('os');
const path = require('path');

const REPO = 'pirazzifra/digivibe';
const TAG_PREFIX = 'mac-v';

function cmpVer(a, b) {
  const x = String(a).split('.').map(n => parseInt(n, 10) || 0), y = String(b).split('.').map(n => parseInt(n, 10) || 0);
  for (let i = 0; i < 3; i++) { if ((x[i] || 0) !== (y[i] || 0)) return (x[i] || 0) > (y[i] || 0) ? 1 : -1; }
  return 0;
}
/* sceglie l'ultima release "mac-v…" e il .dmg adatto al processore */
function pickRelease(releases, arch) {
  const list = releases.filter(r => !r.draft && !r.prerelease && String(r.tag_name).startsWith(TAG_PREFIX))
    .map(r => ({ r, v: String(r.tag_name).slice(TAG_PREFIX.length) })).sort((a, b) => cmpVer(b.v, a.v));
  if (!list.length) return null;
  const { r, v } = list[0];
  const want = arch === 'arm64' ? 'arm64' : 'x64';
  const asset = (r.assets || []).find(a => /\.dmg$/i.test(a.name) && a.name.toLowerCase().includes(want));
  return asset ? { version: v, url: asset.browser_download_url, name: asset.name, notes: r.body || '' } : null;
}

async function download(url, dest) {
  const res = await fetch(url, { redirect: 'follow' });
  if (!res.ok) throw new Error('download ' + res.status);
  fs.writeFileSync(dest, Buffer.from(await res.arrayBuffer()));
}

function appBundlePath() {
  // .../Digi Mac.app/Contents/MacOS/Digi Mac
  return path.resolve(process.execPath, '..', '..', '..');
}

function installAndRelaunch(dmg) {
  const target = appBundlePath();
  const script = path.join(os.tmpdir(), 'digimac-update.sh');
  fs.writeFileSync(script, `#!/bin/sh
PID="$1"; DMG="$2"; TARGET="$3"
while kill -0 "$PID" 2>/dev/null; do sleep 0.5; done
MNT=$(mktemp -d /tmp/digimac-mnt.XXXXXX)
if hdiutil attach "$DMG" -nobrowse -readonly -noverify -mountpoint "$MNT" >/dev/null 2>&1 \\
   && [ -d "$MNT/Digi Mac.app" ] \\
   && rm -rf "$TARGET.nuovo" && ditto "$MNT/Digi Mac.app" "$TARGET.nuovo" \\
   && rm -rf "$TARGET" && mv "$TARGET.nuovo" "$TARGET"; then
  hdiutil detach "$MNT" -force >/dev/null 2>&1
  rm -f "$DMG"
  open "$TARGET"
else
  rm -rf "$TARGET.nuovo"
  hdiutil detach "$MNT" -force >/dev/null 2>&1
  open "$DMG"
fi
`, { mode: 0o755 });
  const child = spawn('/bin/sh', [script, String(process.pid), dmg, target], { detached: true, stdio: 'ignore' });
  child.unref();
  app.quit();
}

async function checkForUpdate(win) {
  if (!app.isPackaged || process.platform !== 'darwin') return;
  try {
    const res = await fetch(`https://api.github.com/repos/${REPO}/releases?per_page=20`, { headers: { Accept: 'application/vnd.github+json', 'User-Agent': 'Digi-Mac' } });
    if (!res.ok) return;
    const found = pickRelease(await res.json(), process.arch);
    if (!found || cmpVer(found.version, app.getVersion()) <= 0) return;
    const opts = {
      type: 'info', buttons: ['Aggiorna ora', 'Più tardi'], defaultId: 0, cancelId: 1,
      message: `Nuova versione di Digi Mac: ${found.version}`,
      detail: `Hai la ${app.getVersion()}. L'aggiornamento si scarica, sostituisce l'app e la riapre da sola (circa un minuto).`
    };
    const { response } = win ? await dialog.showMessageBox(win, opts) : await dialog.showMessageBox(opts);
    if (response !== 0) return;
    const dmg = path.join(os.tmpdir(), found.name);
    await download(found.url, dmg);
    installAndRelaunch(dmg);
  } catch (e) {
    console.error('[aggiornamento]', e.message);
    try { await dialog.showMessageBox({ type: 'warning', message: 'Aggiornamento non riuscito', detail: 'Scarica la versione nuova da GitHub › Releases.', buttons: ['OK'] }); } catch (_) {}
  }
}

module.exports = { checkForUpdate, cmpVer, pickRelease };
