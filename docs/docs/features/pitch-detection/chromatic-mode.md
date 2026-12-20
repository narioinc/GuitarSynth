---
title: Chromatic Mode & Comb-Notch Arpeggio Tracking
sidebar_label: Chromatic Mode
---

# Chromatic Mode & Comb-Notch Arpeggio Tracking

**Chromatic Mode** quantizes every detected guitar pitch to exact equal-temperament MIDI semitones with **zero pitch-bend warble**. It is the fastest, cleanest mode for rapid single-note scales, basslines, synth hooks, and cross-string guitar arpeggios.

![Chromatic Tracking Mode Controls](/img/screenshots/card-tracking.png)

---

## Lag-Matched Unified Hybrid YIN + MPM Engine

Inside `main/dsp_pitch_engine.c`, GuitarSynth runs a **128-bit PIE-SIMD** (`dsps_dotprod_s16_arp4`) hybrid **YIN (Cumulative Mean Normalized Difference)** + **McLeod Pitch Method (MPM)** detector across three lag-matched windows:
- **Scale 0 (`4 ms`):** High frets (`> 380 Hz`) — ultra-low latency!
- **Scale 1 (`8 ms`):** Mid fretboard (`165 – 380 Hz`)
- **Scale 2 (`12 ms`):** Low strings (`65 – 165 Hz`, down to Drop-C / Low E2)

For high-E string precision, a dedicated **24 kHz half-rate refinement pass** prevents quantization jumps between adjacent high frets.

---

## Previous-Note Comb-Notch Arpeggio Canceller

When you play a guitar arpeggio across open/fretted strings (like Low E → A → D → G), the previous string continues ringing in the background and can mask the newly plucked string.

GuitarSynth solves this automatically:
- Whenever a sudden **flux/energy onset** occurs while a note is already ringing, the DSP inserts a **zero-latency harmonic comb-notch filter** tuned to the previous note's fundamental and harmonics.
- This cancels the ringing old string in microseconds, exposing the new string's fundamental immediately so cross-string arpeggios track cleanly!

---

## When to Use Chromatic Mode
- Fast chromatic runs, sweep picking, and cross-string arpeggios
- Synth basslines and staccato plucks
- Driving the [One-Note Chord Generator](../chord-generator/chord-modes) or [Guitar-Driven Arpeggiator](../arpeggiator/arp-engine)
