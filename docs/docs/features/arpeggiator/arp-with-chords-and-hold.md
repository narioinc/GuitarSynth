---
title: Combining Chords, Arpeggiator & Sustain Hold
sidebar_label: Chords + Arp + Hold
---

# Combining Chords, Arpeggiator & Sustain Hold

One of GuitarSynth's signature performance modes is chaining the **One-Note Chord Generator**, the **Guitar-Driven Arpeggiator**, and **Sustain Hold** together.

![Arpeggiator & Sustain Hold Workflow](/img/screenshots/card-arp-looper.png)

---

## Signal Flow

```text
Single Guitar Pluck (e.g., E2)
       │
       ▼
[Scale Quantizer] (Optional — locks root note to key)
       │
       ▼
[One-Note Chord Generator] (e.g., E2 → E2, G2, B2, D3)
       │
       ▼
[Arpeggiator Note Pool] (Steps E2 → G2 → B2 → D3 → E3 → G3... at 1/16)
       │
       ▼
[USB MIDI Out → Surge XT / Vital / Hardware Synth]
```

---

## Live Performance Techniques

### 1. Live Chord-Root Arpeggiation (Hold OFF)
- Set **One-Note Chord Generator** to `Minor 7th` or `Diatonic Smart Triad`.
- Turn **Arpeggiator ON** (`1/16`, `Up-Down`, `2 Oct`).
- Hold any single note on your fretboard: the arpeggio runs continuously for as long as the string rings, and stops the instant you palm-mute the string!

### 2. Hands-Free Latched Sequences (Hold ON)
- Turn **Hold (Sustain)** ON in the top Quick Actions bar.
- Pluck a single bass note (`E2`) and lift your hand—the arpeggio latches and keeps grooving hands-free while you tweak synth filter knobs in Surge XT!
- Pluck a new root note (`C3`) to seamlessly switch the entire arpeggio to the new chord.
- Click **`Hold (Sustain)`** OFF (or **`Panic`**) to stop the latched sequence.
