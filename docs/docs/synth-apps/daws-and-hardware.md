---
title: DAWs & Hardware Synthesizers
sidebar_label: DAWs & Hardware Synths
---

# DAWs & Hardware Synthesizers

GuitarSynth integrates cleanly into studio DAWs for recording MIDI tracks, layering multiple synths, or driving standalone hardware synthesizers.

---

## Ableton Live
1. Open **Preferences → Link, Tempo & MIDI**.
2. Locate **`ESP32-P4 GuitarSynth MIDI`** under MIDI Ports (Input) and enable **`Track`** (for notes) and **`Remote`** (if you want CC#74 to map to macros).
3. Create a MIDI Track, set **MIDI From** to `ESP32-P4 GuitarSynth MIDI`, and set **Monitor** to **`In`** or **`Auto`**.
4. **Recording Tip:** Set GuitarSynth to **`Chromatic`** mode with **`Scale Quantizer`** enabled when recording basslines or synth hooks—your recorded MIDI piano roll will be spotless with minimal cleanup.

---

## Reaper
1. Open **Options → Preferences → Audio → MIDI Devices**.
2. Right-click **`ESP32-P4 GuitarSynth MIDI`** → **`Enable input`**.
3. Insert a Virtual Instrument track (`Insert → Virtual instrument on new track...`), arm recording, and turn **Record Monitoring: ON**.

---

## Logic Pro / MainStage (macOS)
1. macOS CoreMIDI detects **`ESP32-P4 GuitarSynth MIDI`** automatically—zero driver installation.
2. Create a Software Instrument track (Alchemy, Retro Synth, ES2) and play immediately.
3. For **MainStage** live rigs, you can send **MIDI Program Change (`PC 0–7`)** from MainStage back to GuitarSynth over the same USB MIDI cable to automatically switch GuitarSynth's 8-slot preset bank per song!

---

## Driving Standalone Hardware Synthesizers

Want to control a **Korg Minilogue**, **Roland Boutique**, **Behringer Neutron**, or **Arturia MicroFreak** without a computer?
- Connect the ESP32-P4's `USB` Type-C port to any **USB MIDI Host box** (e.g., Kenton MIDI USB Host, DoreMIDI UMH-21, or a Raspberry Pi running `aconnect`) to bridge USB MIDI → 5-pin DIN MIDI!
- Set **MIDI Channel (`Ch 1–4`)** in `http://guitarsynth.local` to match your hardware synth's receive channel.
