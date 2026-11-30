# Digivibe

App live per il Digitakt II (Web MIDI, Chrome). Online: https://pirazzifra.github.io/digivibe/

- MIDI col Takt: mute globale CC 94 e mute di pattern CC 110 nei due sensi, CC delle manopole → traccia in mano.
- 16 tasti: verde = attiva, spento = mute, magenta = mute di pattern; lampo con bloom a ogni colpo dal ponte audio.
- Ponte audio: `ws://127.0.0.1:8765` (messaggi `hit` e `lv`).
- Stutter a clock: nota sul canale della traccia in mano, a tempo col clock MIDI del Takt.
