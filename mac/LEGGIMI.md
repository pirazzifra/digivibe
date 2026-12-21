# Digi Mac

Monitor live di Digitakt e Digitone: app che si apre con un doppio clic: finestra a schermo intero, MIDI e DualSense già permessi, ponte audio di Overbridge incluso (nessun Terminale). Dentro c'è lo stesso `index.html` di https://pirazzifra.github.io/digivibe/ (con i caratteri inclusi, funziona anche senza internet).

## Come ottenerla
1. Su GitHub: **Actions › App Mac (Digi Mac) › Run workflow**.
2. Quando finisce, in fondo alla pagina scarica **Digi-Mac** e apri lo zip: dentro ci sono due `.dmg` (arm64 = Mac con chip Apple, x64 = Mac Intel).
3. Apri il `.dmg`, trascina Digi Mac in Applicazioni.
4. Primo avvio: tasto destro su Digi Mac › **Apri** › Apri (l'app non è firmata da Apple). Se macOS dice che è danneggiata: `xattr -cr "/Applications/Digi Mac.app"`.
5. Concedi il permesso **Microfono** quando lo chiede (serve per leggere l'audio delle tracce da Overbridge).

## Uso
- Apri prima Overbridge e collega il Takt; poi Digi Mac. Se Overbridge parte dopo, il ponte trova la scheda da solo.
- Esc o Cmd+Ctrl+F per uscire/entrare dallo schermo intero. Cmd+Alt+I apre gli strumenti di sviluppo.
- Non avviare insieme il vecchio ponte Python: la porta 8765 sarebbe occupata (l'app si collega comunque a quello vecchio).

## Dentro
- `main.js`: finestra, permessi, server WebSocket su 127.0.0.1:8765 che inoltra il ponte all'app.
- `helper/ponte.c`: legge i 42 ingressi di Overbridge (CoreAudio), tracce da 0, ch 3-4 = traccia 1. `dsp.h` riconosce i colpi (soglia 0.004).
- `scripts/prepare.js`: copia `index.html`/`digiphone.html` e mette i caratteri dentro.
- Per cambiare l'app basta aggiornare `index.html` e rilanciare il workflow.

## Novità del 9/12
- Nome Digi Mac; controller accanto alle macchine in testata; DIGIPHONE al posto di TELEFONO.
- Tolti dal codice tutti gli effetti (rack, stutter, finestre, IMPARA, GLOBALE), la PLACCA e la riga IN/OUT (ora dentro ✓ VERIFICA). Restano controller (croce ◀ ▶ traccia, ▲ solo, ▼ mute), monitor delle macchine, mute, pezzi, DigiPhone.
- Livello per traccia come nel mixer di DigiPhone: barra a destra, lineetta sul picco più alto, quadratino rosso di clipping; picchi e clipping si azzerano quando premi PLAY sul Takt.

## Aggiornamenti
Dalla 1.1.0 l'app, all'apertura, controlla se su GitHub › Releases c'è una versione più nuova e ti chiede con un clic "Aggiorna ora / Più tardi". Mai durante l'uso. Per pubblicare una versione nuova: alzare `version` in `mac/package.json` e lanciare il workflow (crea da solo la release mac-vX.Y.Z). La 1.1.0 va installata a mano una volta; dalle successive si aggiorna da sola.

## Vocoder (1.8.0, 12/12)
- Tasto 🎤 VOC in alto: finestra VOCODER. ACCESO avvia il programma `vocoder` (helper/vocoder.c, motore in helper/voc.h, prova su Linux: helper/test_voc.c).
- Voce: microfono del Mac, DualSense col cavo o un altro ingresso. Portante: una o più tracce di Tone o Takt dalla scheda Overbridge. Uscita: casse/cuffie del Mac e/o uscite USB 1-2 di Overbridge verso Takt o Tone (da verificare sulla macchina).
- Suona finché tieni: pad VOCODER del telefono (↔ voce, ↕ volume; F0 7D 04 08 stato x y), FREEZE (04 09), PROVA nella finestra. Il Mac dice al telefono chi canta con 03 10 <1 Tone / 0 Takt> <acceso>.
- Comandi app → main.js sul WebSocket: {"voc":"start","args":[..],"lines":[..]}, {"voc":"set","l":"vol 0.5"}, {"voc":"stop"}.

## Saturatore e registratore (1.18.0, 21/12)
- Saturatore: dentro `effetti` (motore in helper/satmac.h, prova su Linux: helper/test_sat.c). È un insert per traccia, lavorato nella funzione audio della scheda e rimandato sull'USB della stessa macchina. La traccia pulita la zittisce il Mac (LEV a 0, serve AUDIO ROUTING › PRE/POST FADER = PRE) oppure TO MAIN sulla macchina.
- FILE › Registra: programma `registra` (helper/registra.c, parte senza CoreAudio in helper/recmac.h) che scrive WAV grezzi a 32 bit, poi `convert.js` fa WAV/AIFF (da solo), MP3 (lamejs), FLAC/ALAC/AAC (afconvert di macOS). File in Documenti/Digi Mac/Registrazioni.
- helper/cadev.h: i pezzi CoreAudio comuni a `effetti` e `registra`.
