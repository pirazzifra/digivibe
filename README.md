# Digivibe

App live per il Digitakt II (Web MIDI, Chrome). Online: https://pirazzifra.github.io/digivibe/

- MIDI col Takt: i mute si fanno sul Takt (CC 94 / CC 110 in arrivo, l'app li mostra); la traccia attiva segue il canale della manopola girata sul Takt.
- DualSense: levetta SX ↔ filtro (CC 74), levetta DX → riverbero (CC 85) e ↑ delay (CC 84), tasto microfono (WebHID) = solo con led; Impara per direzione delle levette (L↑ L↓ R← R↓ libere) e su ✕/OPTIONS.
- 16 tasti: verde = attiva, spento = mute, magenta = mute di pattern; lampo con bloom a ogni colpo dal ponte audio.
- Ponte audio: `ws://127.0.0.1:8765` (messaggi `hit` e `lv`).
- Machine per traccia (‹ ONE WRP STR RPI SLC GRD › sul tasto traccia): rack, controller, nomi dei parametri E/F/G e stutter seguono la machine della traccia attiva. Stretch/Repitch: □ riparte dal punto del loop (START); Slice/Grid: □ ripete la slice (CC 20, da 1). GRID e BARS imparati dal CC 22 del Takt.

- **Pad per il telefono**: https://pirazzifra.github.io/digivibe/pad.html — 8 pad (REPEAT, ROLL, CRUSH, WASH, GATE, TAPE STOP, FILTRO, DELAY) sulla traccia scelta; tieni = acceso, muovi il dito = dosi, doppio tocco = resta acceso, ↺ tenuto = tutto a posto. Android + Chrome + cavo USB al Takt.
