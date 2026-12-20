---
title: Guitar-Driven MIDI Arpeggiator (12 Patterns, Swing, Gate & Clock Sync)
sidebar_label: Arpeggiator Engine
---

# Guitar-Driven MIDI Arpeggiator Engine

The built-in **MIDI Arpeggiator** (`main/midi_fx.c`) turns any held notes, strummed polyphonic chords, or generated One-Note Chords into rhythmic, tempo-locked synthesizer sequences.

![12-Pattern Arpeggiator, Swing, Gate, Ratchets & External MIDI Clock](/img/screenshots/card-arp-looper.png)

---

## All 12 Arpeggiator Patterns

| # | Pattern | Musical Behavior |
|---|---|---|
| `0` | **Up** | Steps from lowest note to highest note |
| `1` | **Down** | Steps from highest note to lowest note |
| `2` | **Up-Down (Inclusive)** | Bounces up and down, repeating top and bottom turnaround notes |
| `3` | **Random** | Random note from the active pool on every step |
| `4` | **Up-Down (Exclusive)** | Smooth turnaround bounce without repeating endpoints (`1-2-3-4-3-2`) |
| `5` | **Converge (Outside-In)** | Alternates outer notes moving inward (`1-4-2-3`) |
| `6` | **Diverge (Inside-Out)** | Expands outward from the center of the chord (`2-3-1-4`) |
| `7` | **Thumb / Pedal Bass** | Alternates root bass note with every upper tone (`1-2-1-3-1-4`) |
| `8` | **As Played (Order)** | Steps notes in the exact chronological order you plucked them |
| `9` | **Chord Pulse (Trance Gate)** | Fires the entire active chord simultaneously on every rhythmic step |
| `10` | **Euclidean Rhythm (5/16)** | Bjorklund 5-hit / 16-step groove (`X..X..X..X..X...`) with rests |
| `11` | **Strum / Harp Roll** | One-shot rapid upward cascade (`28 ms` per voice) on each onset, holding until release |

---

## Timing, Groove & Expression Controls

| Control | Range / Options | Description |
|---|---|---|
| **Tempo (BPM) & Tap Tempo** | `60 – 220 BPM` | Slide or tap the **`Tap Tempo`** button to set BPM live |
| **External USB MIDI Clock (`0xF8`)** | `ON` / `OFF` | Locks arpeggiator directly to DAW/synth 24 PPQN MIDI clock (live BPM shown in `EXT <BPM>` badge) |
| **Rate & Octaves** | `1/8` or `1/16`, `1–2 Oct` | Rhythmic subdivision and octave range |
| **Swing** | `50% – 75%` | `50%` = straight; `66%` = classic triplet swing |
| **Gate Length** | `20% – 100%` | `20%` = tight staccato; `75%` = balanced; `100%` = full legato |
| **Probability & 1/32 Ratchets** | `ON` / `OFF` | Adds subtle velocity humanization, occasional organic rests, and 1/32nd stutter ratchet fills |
