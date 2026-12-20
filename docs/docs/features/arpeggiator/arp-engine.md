---
title: Guitar-Driven MIDI Arpeggiator Engine
sidebar_label: Arpeggiator Engine
---

# Guitar-Driven MIDI Arpeggiator Engine

The built-in **MIDI Arpeggiator** (`main/midi_fx.c`) turns any held notes, strummed polyphonic chords, or generated One-Note Chords into rhythmic, tempo-locked synthesizer sequences.

---

## Web App Controls

Located in the **One-Note Chords, Scale & Arpeggiator** card:

| Control | Options / Range | Description |
|---|---|---|
| **Guitar-Driven MIDI Arpeggiator** | `ON` / `OFF` | Master toggle (zero latency impact when OFF) |
| **Arp Tempo (BPM)** | `60 – 220 BPM` | Internal high-precision microsecond clock on ESP32-P4 |
| **Pattern** | `Up`, `Down`, `Up-Down`, `Random` | Order in which notes in the active pool are stepped |
| **Rate (Division)** | `1/8` (eighth notes), `1/16` (sixteenth notes) | Rhythmic subdivision per beat |
| **Octaves** | `1 Oct`, `2 Oct` | Extends the arpeggio one octave higher on the second pass |

---

## How the Note Pool Works
- Notes enter the arpeggiator's sorted note pool whenever you pluck a string (or trigger a chord).
- When all notes are released (and **Sustain Hold** is OFF), the arpeggiator immediately stops and sends a clean `Note Off` for the current step.
- Each arpeggio step uses an **80% gate length** so staccato synth patches articulate crisply without overlapping envelopes.
