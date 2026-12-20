---
title: Surge XT Setup Guide
sidebar_label: Surge XT
---

# Surge XT Setup Guide

[**Surge XT**](https://surge-synthesizer.github.io/) is a free, open-source hybrid synthesizer for Linux, macOS, and Windows—and our primary tested synth for GuitarSynth ESP32-P4.

---

## 1. Enable the ESP32-P4 MIDI Input

1. Launch **Surge XT** (standalone or inside a DAW).
2. Click **`Menu` → `Audio/MIDI Settings...`** (top-left in standalone mode).
3. Under **Active MIDI inputs**, check **`ESP32-P4 GuitarSynth MIDI`**.
4. Verify your **Audio output device** and set **Audio buffer size** to **`64` or `128` samples** at **48 kHz** (`1.3 – 2.6 ms`) so your computer doesn't add unnecessary audio latency on top of the ESP32-P4.

:::tip Re-Selecting After Flashing
Whenever the ESP32-P4 reboots or is reflashed, its USB MIDI device re-enumerates on your OS. If Surge XT stops receiving notes after a firmware update, reopen **Audio/MIDI Settings** and toggle `ESP32-P4 GuitarSynth MIDI` back on.
:::

---

## 2. Match Pitch Bend Range (Expressive Mode)

If you use **Expressive Mode** (for guitar string bends and vibrato):
1. In `http://guitarsynth.local`, check **Pitch Bend Range** (default **`±2 semitones`**).
2. In Surge XT, look at the **Scene Pitch Bend** controls (under the Pitch/Octave area in the top-left of the scene) and set **`PB Up = 2`** and **`PB Down = 2`**.
3. For big 1.5-step or whammy-bar bends, set **both** GuitarSynth and Surge XT to **`±12 semitones`**.

---

## 3. Map Timbre Brightness (CC#74) & Aftertouch

GuitarSynth sends **CC#74 (Filter Brightness)** and **Channel Aftertouch** continuously while a note rings:
- **Aftertouch (`AT`):** Many Surge XT patches already map `AT` to vibrato depth or filter cutoff! Click the **`AT`** modulator button at the bottom of Surge XT, then drag any knob (like **Filter 1 Cutoff**, **Waveshaper Drive**, or **LFO Depth**) to respond to how hard your note sustains.
- **Timbre Brightness (`CC#74`):** Right-click **Filter 1 Cutoff** (or a **Macro** knob) → **`Learn MIDI CC`** → pluck a note while **Timbre Expression** is enabled in the Web App. Picking near the bridge will open the filter; picking gently near the neck will keep it warm and dark!

---

## 4. Recommended Surge XT Patches for Guitar

| Playing Style | GuitarSynth Mode | Suggested Surge XT Patch Category |
|---|---|---|
| **Fast Solos & Melodies** | `Chromatic` or `Expressive` | *Leads → Classic Saw*, *Leads → DX Lead*, *Plucks → Harp* |
| **Ambient Soundscapes** | `One-Note Chord (Maj7 / Min7)` + `Sustain Hold` | *Pads → Warm Analog*, *Pads → Lush Strings* |
| **Synthwave / Electronic** | `One-Note Chord (Diatonic)` + `Arpeggiator (1/16)` | *Bass → Acid Bass*, *Plucks → Synthwave Pluck* |
| **Strummed Chords** | `Polyphonic Chords` | *Keys → Electric Piano*, *Polysynths → Juno Brass* |
