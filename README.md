# Digivibe

App live per il Digitakt II (Web MIDI, Chrome). Online: https://pirazzifra.github.io/digivibe/

- MIDI col Takt: i mute si fanno sul Takt (CC 94 / CC 110 in arrivo, l'app li mostra); la traccia attiva segue il canale della manopola girata sul Takt.
- DualSense: levetta SX ↔ filtro (CC 74), levetta DX → riverbero (CC 85) e ↑ delay (CC 84), tasto microfono (WebHID) = solo con led; Impara per direzione delle levette (L↑ L↓ R← R↓ libere) e su ✕/OPTIONS.
- 16 tasti: verde = attiva, spento = mute, magenta = mute di pattern; lampo con bloom a ogni colpo dal ponte audio.
- Ponte audio: `ws://127.0.0.1:8765` (messaggi `hit` e `lv`).
- Stutter a clock: nota sul canale della traccia in mano, a tempo col clock MIDI del Takt. Tracce SLICE (machine scelta sotto lo stutter): ripete la slice che suona (CC 20), varianti RPD/RPR/RPS, R2 riverbero, L1/R1 velocità.
