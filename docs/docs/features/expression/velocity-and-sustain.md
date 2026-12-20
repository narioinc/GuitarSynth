---
title: Velocity Curves & Sustain Hold (CC#64)
sidebar_label: Velocity & Sustain Hold
---

# Velocity Curves & Sustain Hold (CC#64)

Control how your pick dynamics translate to synth volume/attack—and latch chords or arpeggios hands-free with **Sustain Hold**.

![Velocity Curve & Sustain Hold Controls](/img/screenshots/card-tracking.png)

---

## Velocity Response Curves

Select under **Tracking & Expression → Velocity Curve**:

| Curve | Behavior | Best For |
|---|---|---|
| **`Linear`** | Direct 1:1 mapping from pick RMS amplitude to MIDI Velocity (`1–127`) | Natural piano / acoustic-style dynamic range |
| **`Soft (Pad)`** | Compresses dynamics upward so gentle plucks still trigger full, even notes | Ambient pads, strings, and smooth fingerpicking |
| **`Hard (Lead)`** | Emphasizes strong pick attacks while keeping soft ghost notes quieter | Expressive synth leads, FM pianos, and percussive plucks |
| **`Fixed 100`** | Every note triggers at constant Velocity `100` | Consistent synth basslines, organ patches, and arpeggiators |

---

## Sustain Hold (`CC#64`)

Click **`Hold (Sustain)`** in the top Quick Actions bar of `http://guitarsynth.local`:
- Emits MIDI **`CC#64 = 127`** (Sustain Pedal Down) to your synthesizer and latches active notes in the **Arpeggiator** pool.
- Great for freezing a lush synth pad or keeping a chord arpeggio running while you adjust synth parameters or play over it.
- Click **`Hold (Sustain)`** again to release (`CC#64 = 0`) and cleanly stop latched arpeggios.
