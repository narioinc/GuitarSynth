---
title: 8-Slot NVS Preset Bank & MIDI Program Change
sidebar_label: 8-Slot Preset Bank
---

# 8-Slot NVS Preset Bank & MIDI Program Change

Save up to **8 complete GuitarSynth rigs** directly into the ESP32-P4's non-volatile flash memory (NVS)—surviving reboots and power cycles—and recall them from either the Web App or an external MIDI foot controller / DAW!

![8-Slot Preset Bank](/img/screenshots/card-gate-presets.png)

---

## What Each Preset Slot Saves

Every slot (`Slot 1` – `Slot 8`) stores your complete configuration:
- Tracking Mode (`Expressive` / `Chromatic` / `Poly Chords`) & `0.5 ms Sub-Hop`
- `One-Note Chord Generator` mode, `Scale Quantizer` (ON/OFF, Root, Scale Type)
- `Arpeggiator` (ON/OFF, BPM, Pattern, Rate, Octaves, Swing, Gate, Ratchet, External MIDI Clock)
- `16-Step Sequencer` (ON/OFF, per-step Gate, Accent, and Semitone Offsets)
- `MPE Mode`, `Pickup Profile`, `Envelope Expression CC`, `3-Track Looper` settings
- `Octave Transpose`, `Harmony 2nd Voice`, `Velocity Curve`, `Pitch Bend Range`, `MIDI Channel`
- `Timbre Expression (CC#74 + Aftertouch)`, `50/60 Hz Hum Notch`
- `Gate Open RMS`, `Gate Close RMS`, `Onset Ratio`, and `Clarity Threshold`

---

## Saving, Loading & Rig JSON Export / Import

1. In `http://guitarsynth.local`, scroll to **Gate, Hum Notch & 8-Slot Presets**.
2. Click any **`Slot 1` – `Slot 8`** button to immediately load that preset.
3. Tweak any parameters you like, then click **`Save Current Rig to Active Slot`** to persist your changes.
4. Use **`Export Rig (.json)`** to download your current rig as a portable JSON file for backup or sharing, and **`Import Rig (.json)`** to load any saved rig directly into the hardware.

---

## Hands-Free Switching via MIDI Program Change (`PC 0–7`)

GuitarSynth's USB MIDI device is bidirectional! Sending a standard **MIDI Program Change** message from a DAW (Ableton/MainStage) or MIDI foot controller to `ESP32-P4 GuitarSynth MIDI`:
- **`PC 0`** → Loads **Slot 1**
- **`PC 1`** → Loads **Slot 2**
- ...
- **`PC 7`** → Loads **Slot 8**

This lets you switch from a *Clean Expressive Lead* in the verse to a *Diatonic Chord Arpeggiator* in the chorus completely hands-free!
