---
title: MPE Mode, Legato & Expression CC
sidebar_label: MPE, Legato & Expression
---

# MPE Mode, True Legato & Envelope Expression CC

![Performance & Expression Panel](/img/screenshots/card-tracking.png)

GuitarSynth brings per-string expressive synthesis to software and hardware synths with **MIDI Polyphonic Expression (MPE)**, **True Legato / Hammer-On Glide**, and a configurable **Envelope Expression CC Mapper**.

---

## MIDI Polyphonic Expression (MPE Mode)

Standard MIDI shares a single Pitch Bend and CC stream across all active notes on a channel. When **MPE Mode** is enabled:

1. GuitarSynth transmits the standard **MPE Configuration Message (MCM)** RPN (`CC#101=0, CC#100=6, CC#6=6`) on Master Channel 1 to configure a **Lower Zone with 6 Member Channels (MIDI Channels 2–7)**.
2. Each new note, chord voice, or polyphonic string voice is allocated its own dedicated member channel in round-robin order (`Ch 2 → Ch 7`).
3. **Pitch Bend**, **Spectral Brightness (`CC#74` Slide)**, and **Envelope Expression / Channel Pressure** are routed exclusively to the active voice's member channel—allowing independent bends and vibrato per note without pulling ringing chord tones out of tune.

### Synth Setup (Surge XT / Vital / Ableton / Logic)
- Enable **MPE** in your synth's MIDI settings (in **Surge XT**, click **MPE** in the bottom status bar).
- Set the synth's MPE Pitch Bend Range to match GuitarSynth's **Pitch Bend Range** (`±12` or `±24` semitones recommended for slides and wide bends).

---

## True Legato & Hammer-On / Pull-Off Glide

When playing hammer-ons, pull-offs, or slides in **Expressive** or **Chromatic** mode without re-picking:

- GuitarSynth sends the new **Note On** *before* releasing the previous **Note Off** (overlap-first transition).
- Monophonic synths set to **Mono / Legato** mode respond with smooth portamento and uninterrupted filter envelopes—just like a real guitar hammer-on instead of a clipped re-attack.

---

## Envelope Expression CC Mapper

Your guitar's real-time amplitude envelope (RMS) can continuously modulate any synth parameter via **Envelope Expression CC**:

| Setting | MIDI CC | Typical Synth Target |
| :--- | :--- | :--- |
| **Off** | — | Disabled |
| **CC#1 (Mod Wheel)** | `CC#1` | Vibrato depth, LFO rate, wavetable position |
| **CC#11 (Expression)** | `CC#11` | Brass/string swell dynamics |
| **CC#74 (Filter Cutoff)** | `CC#74` | Auto-wah / dynamic low-pass filter sweep |
| **CC#71 (Resonance)** | `CC#71` | Pick-responsive filter resonance |

Pair **CC#74** or **CC#11** with **Sustain Hold** for violin-like volume swells and breathing ambient pads.
