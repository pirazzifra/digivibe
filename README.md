# Digivibe

App live per il Digitakt II (Web MIDI, Chrome). Online: https://pirazzifra.github.io/digivibe/

- MIDI col Takt: i mute si fanno sul Takt (CC 94 / CC 110 in arrivo, l'app li mostra); la traccia attiva segue il canale della manopola girata sul Takt.
- DualSense: levetta SX ↔ filtro (CC 74), levetta DX → riverbero (CC 85) e ↑ delay (CC 84), tasto microfono (WebHID) = solo con led; Impara per direzione delle levette (L↑ L↓ R← R↓ libere) e su ✕/OPTIONS.
- 16 tasti: verde = attiva, spento = mute, magenta = mute di pattern; lampo con bloom a ogni colpo dal ponte audio.
- Ponte audio: `ws://127.0.0.1:8765` (messaggi `hit` e `lv`).
- Machine per traccia (‹ ONE WRP STR RPI SLC GRD › sul tasto traccia): rack, controller, nomi dei parametri E/F/G e stutter seguono la machine della traccia attiva. Stretch/Repitch: □ riparte dal punto del loop (START); Slice/Grid: □ ripete la slice (CC 20, da 1). GRID e BARS imparati dal CC 22 del Takt.

- **DigiPhone** (app per il telefono): https://pirazzifra.github.io/digivibe/digiphone.html — tre scene di pad per Takt (arancione) e Tone (celeste). Tocchi un pad ovunque: parte dal valore della macchina (se sconosciuto, da un valore neutro); su/destra verso il massimo, giù/sinistra verso il minimo, la corsa usa quasi tutto lo schermo (margine in fondo) e il dito può uscire dal pad; al rilascio torna com era, con LATCH resta. Pad viola BACK TO STATE in basso a destra: 1° tocco salva valori e mute, 2° torna e li rimanda alla macchina. Tracce grandi con la sigla degli effetti che le raggiungono; tenendo un pad, tocchi le tracce per aggiungerle o toglierle da quell'effetto (resta salvato nel pad). BPM dal clock contato su 3 secondi. Android + Chrome + cavo USB (hub per due macchine). **v21**: mixer sul LEVEL (CC 95), effetti solo sulle tracce attive (seguono i mute), verde = mute globali / viola = mute di pattern, TORNA bianco, filtro con FREQ e RIS, barre di livello e lampi delle tracce che arrivano da Digivibe (telefono in USB MIDI sul Mac).

- **Digi Comp** (composizione, telefono): https://pirazzifra.github.io/digivibe/comp/digicomp.html (cartella sua, così non si confonde con DigiPhone quando la installi) — ruota degli accordi coi colori della Ruota Armonica, catena modificabile (tocco lungo: tastierina, tipo, durata, posto vuoto ?, duplica, togli), due piano roll (CATENA e IL MIO) che non suonano mai sovrapposti, arpeggiatore, 10 suoni di prova nel telefono oppure uscita MIDI verso Takt e Tone, annulla/ripeti 10 passi.
