---
title: Vital, Dexed, Odin 2 & Other Free Synths
sidebar_label: Vital & Free Synths
---

# Vital, Dexed, Odin 2 & Other Free Synths

Because GuitarSynth enumerates as a **100% standard class-compliant USB MIDI device** (no custom drivers needed), it works immediately with any standalone synth or plugin on Linux, macOS, Windows, iPadOS, and Android.

---

## Vital (Spectral Warping Wavetable Synth)

[**Vital**](https://vital.audio/) pairs amazingly with GuitarSynth's **Timbre Expression (CC#74)** and **Polyphonic Chords**:
1. Open Vital → **Hamburger Menu (☰) → Audio / MIDI Settings**.
2. Check **`ESP32-P4 GuitarSynth MIDI`** under Active MIDI Inputs.
3. Match **Bend Range** (bottom-left next to the Pitch Wheel) to GuitarSynth's Pitch Bend Range (`2` or `12`).
4. **Pro Tip:** Drag Vital's **`PRESSURE`** (Aftertouch) modulator onto a Wavetable Frame knob, and right-click Filter 1 Cutoff → **Learn MIDI Assignment** for **CC#74** so pick position morphs the wavetable in real time!

---

## Dexed (Classic Yamaha DX7 FM Synth)

[**Dexed**](https://asb2m10.github.io/dexed/) brings classic 1980s FM Electric Pianos, Bells, and Synth Brass to your guitar:
1. Open Dexed → **`PARM`** → select **`ESP32-P4 GuitarSynth MIDI`** as MIDI In.
2. FM pianos respond strongly to **MIDI Velocity**. Try switching GuitarSynth's **Velocity Curve** to **`Soft (Pad)`** for mellow ballads or **`Hard (Lead)`** to make the FM tines bark when you dig in with your pick.

---

## Odin 2 (Semi-Modular Analog/Wavetable Synth)

[**Odin 2**](https://thewavewarden.com/pages/odin-2) has lush analog-modeled filters (Moog Ladder, Korg 35, SEM-12) and built-in delay/phaser/chorus:
1. Enable `ESP32-P4 GuitarSynth MIDI` in Audio/MIDI Settings.
2. Pair Odin 2's **Moog 24dB Ladder Filter** with GuitarSynth's **One-Note Chord Generator** + **Guitar-Driven Arpeggiator** for instant Berlin-School / Stranger Things sequences.

---

## Mobile / Tablet Synths (iPad & Android)

Because TinyUSB MIDI is class-compliant:
- **iPad / iPhone:** Connect the ESP32-P4's `USB` Type-C port via a USB-C cable (or Lightning Camera Adapter) and play **GarageBand**, **Moog Model D**, **Synth One**, or **AUM** directly!
- **Android:** Connect via USB-C OTG to **FluidSynth** or **Caustic**.
