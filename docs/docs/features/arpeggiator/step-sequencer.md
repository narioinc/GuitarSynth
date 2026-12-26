---
title: Custom 16-Step Guitar Sequencer
sidebar_label: 16-Step Sequencer
---

# Custom 16-Step Guitar-Driven Sequencer

![Arpeggiator & 16-Step Sequencer Panel](/img/screenshots/card-arp-looper.png)

The **16-Step Guitar Sequencer** turns any note you play on the guitar into a live-transposing melodic or rhythmic bassline/synth sequence—synced to internal BPM, **Tap Tempo**, or **External USB MIDI Clock (`0xF8`)**.

---

## How It Works

1. Toggle **16-Step Sequencer** **ON** in the Arpeggiator & Sequencer panel.
2. Play (or **Hold**) any root note on your guitar.
3. The sequencer steps through all 16 slots at your selected tempo, swing, and gate length, transposing each step's **semitone offset** (`-12` to `+12`) relative to your played root note.
4. If **Scale Quantizer** is enabled, every transposed step is automatically snapped into your chosen musical key and scale.
5. The active step lights up in real time on the Web UI playhead grid.

---

## Interactive Grid Controls

Each of the 16 step tiles displays its semitone offset (`0`, `+7`, `+12`, etc.):

- **Left-Click a step:** Toggle the step **Gate ON / OFF** (muted steps create rhythmic rests).
- **Right-Click a step:** Cycle its **Accent & Interval** (`0 → +7 → +12`) and toggle accent boost (`+22` velocity).
- **Shift + Click a step:** Toggle **Octave Accent (`0 ↔ +12`)**.

### Built-In Sequence Presets
- **Funk:** Driving octave & fifth groove (`0, 0, +12, 0, +7, 0, +12, 0, +5, 0, +12, 0, +7, +10, +12, +7`)
- **Octave:** Classic synthwave / Giorgio Moroder alternating octave bassline
- **Acid:** Syncopated 303-style accented riff with rests
- **Flat:** All 16 steps reset to `0` (root pulse) as a blank canvas

All 16 step gates, accents, and semitone offsets are saved inside your **8-Slot Preset Bank** and exported in **Rig JSON** files.
