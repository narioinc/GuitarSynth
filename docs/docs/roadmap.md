---
title: Roadmap — Upcoming Arpeggiator Patterns & Feature Ideas
sidebar_label: Roadmap & Ideas
---

# Roadmap — Upcoming Arpeggiator Patterns & Feature Ideas

Because GuitarSynth's ESP32-P4 Core 1 still has **>80% idle DSP headroom** (`~170 µs` peak out of `1000 µs`), there is massive room for creative musical expansion.

---

## Upcoming Arpeggiator Patterns

Currently implemented: `Up`, `Down`, `Up-Down`, `Random`. High-impact additions planned next:

| Pattern | Musical Behavior |
|---|---|
| **`Up-Down (Exclusive)`** | Smooth bounce without repeating the top/bottom turnaround notes (`1-2-3-4-3-2`) |
| **`Converge` (Outside-In)** | Alternates lowest and highest notes moving inward (`1-4-2-3`) — classic electronic tension |
| **`Diverge` (Inside-Out)** | Expands outward from the middle of the chord (`2-3-1-4`) |
| **`Thumb / Pedal Bass`** | Alternates every chord tone with the root bass note (`1-2-1-3-1-4`) — iconic synthwave / Italo-disco bassline |
| **`As Played (Order)`** | Steps notes in the exact chronological order you plucked them instead of pitch-sorted order |
| **`Chord Pulse (Gate/Trance)`** | Fires the entire chord simultaneously on every rhythmic step (instant trance/EDM rhythmic chord stabs!) |
| **`Euclidean Rhythm Gate`** | Applies a Bjorklund Euclidean step pattern (e.g., 5 hits across 16 steps) with rests and accents |
| **`Strum / Harp Roll`** | One-shot rapid upward/downward cascade (`15–40 ms` per string) on each pluck instead of looping forever |
| **`Probability / Ratchet`** | Per-step probability + 1/32nd ratchet fills for generative/modular-style movement |

---

## Exciting Future Firmware Features

1. **External USB MIDI Clock Sync (`0xF8` / `0xFA` / `0xFC`) + Tap Tempo:** Lock the arpeggiator directly to Ableton/Reaper/Surge XT's host BPM, plus a Tap Tempo button in the Web App.
2. **Fretboard Split / Dual-Zone MIDI Channels:** Route low strings (`E2–D3`) to **MIDI Channel 1** (Bass Synth) and high strings (`D#3–E6`) to **MIDI Channel 2** (Lead/Pad Synth) simultaneously!
3. **MIDI CC Mapping for Pitch-to-Filter & Envelope Follower:** Let the guitar's volume envelope or pitch height modulate any custom MIDI CC (`CC#1 Mod Wheel`, `CC#11 Expression`, etc.).
4. **Swing / Groove & Gate Length Slider:** Add `50%–75%` shuffle swing and adjustable step gate length (`20%` staccato to `100%` legato) to the Arpeggiator.
5. **Chord Inversion & Voicing Spread (Drop-2 / Open):** Rearrange One-Note Chords into wide piano-style Drop-2 voicings or 1st/2nd inversions for richer pads.
6. **Hardware Footswitch / Expression Pedal on ESP32-P4 GPIOs:** Wire a $5 momentary footswitch to a spare GPIO for hands-free **Sustain Hold**, **Preset Step**, or **Tap Tempo**—and an analog expression pedal via the P4 ADC!
7. **Onboard Micro-Looper (MIDI Note Looper):** Record 2–8 bar quantized MIDI loops right inside ESP32-P4 RAM and play a lead synth line over your own looping synth bass/chords.
8. **BLE MIDI Bridge on ESP32-C6:** Expose the same ultra-low-latency MIDI stream over Bluetooth Low Energy (BLE-MIDI) from the ESP32-C6 to iPads and phones completely wirelessly!
