---
title: Roadmap & Shipped Milestones
sidebar_label: Roadmap & Milestones
---

# Roadmap & Shipped Milestones

GuitarSynth's dual-core DSP engine maintains **`~22 µs` typical / `< 250 µs` peak** frame latency out of a `1000 µs` budget—leaving ample headroom for studio-grade expressive features.

---

## Shipped Milestones

### Core & Extreme DSP Optimizations (Shipped)
- **Universal USB Audio (UAC 1.0 / 2.0)** interface support (16/24/32-bit, mono/stereo/multi-channel at 48 kHz)
- **Fast Lag Pyramid + Sustain Prior Lock**, **Log-Gaussian Sub-Sample Interpolation**, **3-Sample TKEO Onset**, **1-Euro Adaptive Pitch Bend Filter**, **Stiff-String Inharmonicity Sieve**, **6-Step Sparse NNLS/OMP Polyphonic Solver**, and **32-Tap Minimum-Phase PIE-SIMD FIR Decimator**
- **12-Pattern Arpeggiator** (Up, Down, Up-Down Inc/Exc, Random, Converge, Diverge, Thumb/Pedal, As Played, Chord Pulse, Euclidean 5/16, Strum/Harp Roll) with Swing, Gate, Ratchets, Tap Tempo, and External USB MIDI Clock (`0xF8`/`0xFA`/`0xFC`)
- **One-Note Chord Generator** (9 modes + Diatonic Smart Triads + 5 voicings) & **Fretboard Dual-Zone Split**
- **Pickup Profile** (Active EMG/Fishman, Passive Humbucker, Passive Single-Coil, Piezo/Acoustic) tuned for tight gallops, triplets, and clean single-note tracking

### Phase A — Expressive Playability & Diagnostics (Shipped)
- **True Legato / Hammer-On Overlap Glide**
- **Envelope Expression CC Mapper** (`CC#1 Mod`, `CC#11 Expression`, `CC#74 Cutoff`, `CC#71 Resonance`)
- **Rig JSON Export & Import**
- **Live Cents Tuner Bar & Scrolling MIDI Note Waterfall** in the Web UI

### Phase B — Multi-Voice Composition (Shipped)
- **MIDI Polyphonic Expression (MPE Mode, Ch 2–7)** with MCM RPN initialization and per-voice bend/timbre/expression routing
- **Custom 16-Step Guitar-Driven Sequencer** with interactive Gate, Accent, Semitone Offset grid, presets, and live playhead
- **3-Track SRAM MIDI Micro-Looper** with independent track selection (`T1/T2/T3`), per-track Mute (`M1/M2/M3`), and Undo

### Phase C — Wireless MIDI (Shipped)
- **Bluetooth Low Energy MIDI (BLE-MIDI 1.0)** for cable-free iOS, iPadOS, macOS, and Android synth control
- **Wi-Fi RTP-MIDI (AppleMIDI)** over UDP `5004/5005` with mDNS `_apple-midi._udp` auto-discovery for macOS, Windows, and Linux DAWs

---

## Ideas Being Explored Next

- **Hardware Expression Pedal ADC Input:** Connect a standard TRS expression pedal to an analog GPIO pin for foot-controlled filter sweeps, pitch whammy, or looper volume.
- **OLED Display & Rotary Encoder Module:** Optional I2C OLED screen + push-encoder for stage-ready preset/tuner visibility without a phone or browser.
- **Custom Microtonal / Scala (`.scl`) Tuning Tables:** Load alternate temperaments and microtonal scales via the Web UI.
