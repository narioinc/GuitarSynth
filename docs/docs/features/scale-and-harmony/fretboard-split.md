---
title: Fretboard Dual-Zone MIDI Split
sidebar_label: Fretboard Split
---

# Fretboard Dual-Zone MIDI Split

**Fretboard Dual-Zone MIDI Split** turns your guitar into a two-synth split keyboard—routing lower frets/strings to one MIDI channel (e.g., **Bass Synth on Ch 1**) and upper frets/strings to a second MIDI channel (e.g., **Lead or Pad Synth on Ch 2**) simultaneously!

![Fretboard Dual-Zone MIDI Split Controls](/img/screenshots/card-chords-scale-split.png)

---

## Web App Controls

Located under **One-Note Chords & Scale Lock**:

| Control | Options | Description |
|---|---|---|
| **Fretboard Dual-Zone MIDI Split** | `ON` / `OFF` | Master enable toggle |
| **Split Point** | `A2`, `C3`, `D3` *(default)*, `E3`, `G3`, `A3`, `C4` | Notes **below** this pitch route to your Primary MIDI Channel; notes **at or above** route to the High Zone MIDI Channel |
| **High Zone MIDI Ch** | `Ch 1 – Ch 4` | Target MIDI channel for the upper fretboard |

---

## How to Use in a DAW or Multi-Timbral Synth
1. Create **Track 1** (Analog Sub-Bass) listening on **MIDI Channel 1**.
2. Create **Track 2** (Warm Synth Lead / Pad) listening on **MIDI Channel 2**.
3. Enable **Fretboard Dual-Zone MIDI Split** with Split Point `D3` and High Zone `Ch 2`.
4. Pluck bass notes on your Low E and A strings to drive the Sub-Bass, and play melodies on the G, B, and High E strings to play the Synth Lead!
