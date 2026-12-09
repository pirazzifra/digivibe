# Digivibe per Mac

App che si apre con un doppio clic: finestra a schermo intero, MIDI e DualSense già permessi, ponte audio di Overbridge incluso (nessun Terminale). Dentro c'è lo stesso `index.html` di https://pirazzifra.github.io/digivibe/ (con i caratteri inclusi, funziona anche senza internet).

## Come ottenerla
1. Su GitHub: **Actions › App Mac (Digivibe) › Run workflow**.
2. Quando finisce, in fondo alla pagina scarica **Digivibe-mac** e apri lo zip: dentro ci sono due `.dmg` (arm64 = Mac con chip Apple, x64 = Mac Intel).
3. Apri il `.dmg`, trascina Digivibe in Applicazioni.
4. Primo avvio: tasto destro su Digivibe › **Apri** › Apri (l'app non è firmata da Apple). Se macOS dice che è danneggiata: `xattr -cr /Applications/Digivibe.app`.
5. Concedi il permesso **Microfono** quando lo chiede (serve per leggere l'audio delle tracce da Overbridge).

## Uso
- Apri prima Overbridge e collega il Takt; poi Digivibe. Se Overbridge parte dopo, il ponte trova la scheda da solo.
- Esc o Cmd+Ctrl+F per uscire/entrare dallo schermo intero. Cmd+Alt+I apre gli strumenti di sviluppo.
- Non avviare insieme il vecchio ponte Python: la porta 8765 sarebbe occupata (l'app si collega comunque a quello vecchio).

## Dentro
- `main.js`: finestra, permessi, server WebSocket su 127.0.0.1:8765 che inoltra il ponte all'app.
- `helper/ponte.c`: legge i 42 ingressi di Overbridge (CoreAudio), tracce da 0, ch 3-4 = traccia 1. `dsp.h` riconosce i colpi (soglia 0.004).
- `scripts/prepare.js`: copia `index.html`/`digiphone.html` e mette i caratteri dentro.
- Per cambiare l'app basta aggiornare `index.html` e rilanciare il workflow.
