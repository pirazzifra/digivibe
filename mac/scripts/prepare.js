// Prepara la cartella www/: copia le pagine dell'app e mette i caratteri dentro (l'app deve funzionare anche senza internet).
const fs = require('fs'), path = require('path');
const root = path.join(__dirname, '..');
const repo = path.join(root, '..');
const www = path.join(root, 'www');
fs.rmSync(www, { recursive: true, force: true });
fs.mkdirSync(path.join(www, 'fonts'), { recursive: true });

const fontFiles = [
  ['@fontsource/silkscreen/files/silkscreen-latin-400-normal.woff2', 'silkscreen.woff2', 'Silkscreen'],
  ['@fontsource/vt323/files/vt323-latin-400-normal.woff2', 'vt323.woff2', 'VT323'],
];
let css = '';
for (const [src, dst, fam] of fontFiles) {
  fs.copyFileSync(require.resolve(src, { paths: [root] }), path.join(www, 'fonts', dst));
  css += `@font-face{font-family:'${fam}';font-style:normal;font-weight:400;font-display:block;src:url(fonts/${dst}) format('woff2')}\n`;
}

for (const page of ['index.html', 'digiphone.html']) {
  let h = fs.readFileSync(path.join(repo, page), 'utf8');
  const before = h;
  h = h.replace(/<link rel="preconnect" href="https:\/\/fonts\.googleapis\.com">\s*/g, '');
  h = h.replace(/<link href="https:\/\/fonts\.googleapis\.com[^>]*>/g, `<style>\n${css}</style>`);
  if (page === 'index.html' && h === before) throw new Error('index.html: link dei caratteri non trovato, controllare prepare.js');
  fs.writeFileSync(path.join(www, page), h);
}
for (const f of ['digiphone.webmanifest', 'digiphone-192.png', 'digiphone-512.png']) {
  if (fs.existsSync(path.join(repo, f))) fs.copyFileSync(path.join(repo, f), path.join(www, f));
}
console.log('www pronta:', fs.readdirSync(www).join(', '));
