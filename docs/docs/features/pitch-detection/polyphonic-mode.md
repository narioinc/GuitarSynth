---
title: Polyphonic Chords Mode (48-Note Resonator Bank)
sidebar_label: Polyphonic Mode
---

# Polyphonic Chords Mode (48-Note Constant-Q Resonator Bank)

**Polyphonic Mode** lets you strum full multi-string guitar chords (up to 6 simultaneous voices) and hear every note of your chord tracked simultaneously in your polyphonic synthesizer.

![Polyphonic Chords Mode Selector](/img/screenshots/card-tracking.png)

---

## How It Works (`main/dsp_poly_engine.c`)

Unlike monophonic pitch detectors that assume a single fundamental frequency, Polyphonic Mode runs a **48-note Constant-Q PIE-SIMD Resonator Bank** covering the guitar's entire standard range (`E2` to `D#6`):
1. **PIE-SIMD Quadrature Correlators:** Each of the 48 MIDI semitones is correlated against precomputed Q15 sine/cosine basis vectors using 128-bit SIMD dot products.
2. **Harmonic Suppression:** Because a single plucked string generates strong 2nd (+12 semitones) and 3rd (+19 semitones) harmonics, the poly engine subtracts predicted harmonic energy from upper bins so open strings don't trigger phantom octave/fifth notes.
3. **Per-Voice Hysteresis:** Each of the 48 bins tracks its own onset/sustain/release state and emits independent MIDI `Note On` / `Note Off` events.

---

## Web App Display & Controls

- Click **`Poly Chords`** in the top Quick Actions bar to enable.
- The **Live Tuner** display automatically switches from a single note readout to a live chord readout (e.g., `E2 B2 E3 G#3 B3`).

---

## Playing Tips for Clean Polyphonic Tracking
- **Strum cleanly and evenly:** Avoid overly aggressive pick scrapes or palm-muted chugs.
- **Enable 50/60 Hz Hum Notch:** Keeps low-frequency mains hum out of the `E2/F2/G2` resonator bins.
- **Calibrate Floor first:** Ensures quiet string noise doesn't trigger stray notes.
- *Alternative for synth pads:* If you want guaranteed 100% glitch-free chords from a single string, try [One-Note Chord Generator](../chord-generator/chord-modes) in Chromatic mode!
