---
title: Expressive Mode (Pitch Bend & Vibrato)
sidebar_label: Expressive Mode
---

# Expressive Mode (Pitch Bend & Vibrato)

**Expressive Mode** translates every nuance of guitar left-hand technique—string bends, finger vibrato, microtonal slides, and whammy bar dives—into continuous **14-bit MIDI Pitch Bend** messages alongside MIDI notes.

![Tracking Engine & Voices Controls](/img/screenshots/card-tracking.png)

---

## How It Works
- On note onset, GuitarSynth locks the nearest MIDI note number (`Note On`) and immediately computes the fractional pitch offset in cents.
- On every DSP hop (`1 ms`, or `0.5 ms` with Sub-Hop enabled), a **Pitch-Tracking Sustain Low-Pass Filter** cleans upper-harmonic noise while a **smoothed cents tracker** emits continuous 14-bit Pitch Bend (`0–16383`, center `8192`).
- If you bend past the configured Pitch Bend Range or jump to a new fret, the engine cleanly re-triggers the new MIDI note.

---

## Web App Controls

| Control | Recommended Value | Effect |
|---|---|---|
| **Mode Button** | `Expressive` | Activates continuous 14-bit Pitch Bend tracking |
| **Pitch Bend Range** | `±2 semitones` (standard bends) or `±12 semitones` (wide slides/whammy) | Scales the MIDI Pitch Bend output—**must match your synth's PB Range!** |

---

## Best Practices
- **Match your synth:** If GuitarSynth is set to `±2` and Surge XT is set to `±12`, a 1-semitone bend on guitar will sound like a 6-semitone jump! Always match both sides.
- **Clean vibrato:** Use `Expressive` for solos and melodies. For fast quantized synth arpeggios or chord triggers where you don't want pitch wobble, switch to [Chromatic Mode](./chromatic-mode).
