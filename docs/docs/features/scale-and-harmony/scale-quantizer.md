---
title: Scale Quantizer Lock
sidebar_label: Scale Quantizer
---

# Scale Quantizer Lock

The **Scale Quantizer** snaps every detected guitar note to the nearest valid pitch in your chosen musical key and scale—making it impossible to hit a "wrong" note during fast improvisation or live synth performances.

![Scale Quantizer Lock Controls](/img/screenshots/card-chords-scale-split.png)

---

## Supported Scales

Configure in **One-Note Chords, Scale & Arpeggiator**:
- **Root Key:** All 12 chromatic roots (`C`, `C#`, `D`, `D#`, `E`, `F`, `F#`, `G`, `G#`, `A`, `A#`, `B`)
- **Scale Type:**
  - `Major` (Ionian: `0, 2, 4, 5, 7, 9, 11`)
  - `Natural Minor` (Aeolian: `0, 2, 3, 5, 7, 8, 10`)
  - `Minor Pentatonic` (`0, 3, 5, 7, 10`)
  - `Major Pentatonic` (`0, 2, 4, 7, 9`)
  - `Dorian` (`0, 2, 3, 5, 7, 9, 10`)
  - `Phrygian` (`0, 1, 3, 5, 7, 8, 10`)

---

## How It Interacts With Other Features
- Runs **before** the One-Note Chord Generator and Harmony 2nd Voice, so chords and harmonies always build off the quantized in-key note.
- Can be toggled **ON/OFF** independently at any time; when OFF, all 12 chromatic semitones pass untouched.
