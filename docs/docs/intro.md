---
slug: /
title: Welcome to GuitarSynth ESP32-P4
sidebar_label: Introduction
---

# GuitarSynth

![GuitarSynth Banner](/img/banner.svg)

**GuitarSynth** is an ultra-low-latency hardware **Guitar-to-MIDI Synthesizer Controller** built on a dual-chip ESP32-P4 + ESP32-C6 architecture.

It connects to **any class-compliant USB Audio Interface (UAC 1.0 or UAC 2.0)** at 48 kHz (16-bit, 24-bit packed, or 32-bit PCM, mono or stereo — such as a Focusrite Scarlett, NUX Mighty Plug Pro, Fender Mustang Micro, iRig HD, Line 6 HX Stomp, or Behringer UMC), runs a **128-bit PIE-SIMD** pitch & polyphonic DSP engine on an isolated 400 MHz core, and outputs class-compliant **USB MIDI** to software synthesizers (**Surge XT**, **Vital**, **Dexed**, DAWs) or hardware synths—while hosting a real-time wireless control panel at `http://guitarsynth.local`.

![GuitarSynth Live Web Control Panel](/img/screenshots/dashboard-full.png)

---

## Latency & Performance Architecture

Low latency is non-negotiable for guitar synthesis. GuitarSynth is engineered from silicon up to keep DSP compute under **0.2 ms** per frame and total onset-to-MIDI latency under **3–4 ms** on mid/high notes:

| Pipeline Stage | Hardware / Implementation | Typical Time |
|---|---|---|
| **USB Audio Capture** | Universal USB Audio Host (UAC 1.0 & UAC 2.0, 16/24/32-bit PCM, 48 kHz, 1 ms ISOC) | `1.0 ms` |
| **DSP Pitch / Poly Engine** | Isolated Core 1 @ 400 MHz using 128-bit PIE SIMD (`dsps_dotprod_s16_arp4`) | `0.017 – 0.18 ms` |
| **MIDI FX & Arpeggiator** | Lock-free Core 1 / Core 0 handoff + TinyUSB Full-Speed MIDI Device | `< 0.5 ms` |
| **Control Plane / Web UI** | Offloaded to ESP32-C6 over 4-bit SDIO (`prio 2` on Core 0) | `0.0 ms` DSP jitter |

### Dual-Core Isolation on ESP32-P4
- **Core 0:** Universal USB Audio Host (any UAC 1.0/2.0 interface), TinyUSB MIDI Device (computer/synth output), and low-priority link to the wireless Web UI coprocessor.
- **Core 1:** 100% dedicated to real-time DSP—no Wi-Fi, no HTTP, no logging, no PSRAM access in the audio path.

---

## Feature Highlights

Every DSP and MIDI feature has its own toggle in the Web App and is documented in dedicated subpages:

- **Pitch & Polyphonic Detection:** Expressive (continuous pitch bend), Chromatic (quantized with Comb-Notch arpeggio tracking), and Polyphonic Chords (48-note Constant-Q resonator bank).
- **One-Note Chord Generator:** Pluck one note to trigger Major, Minor, Power 5th, Sus2/Sus4, Maj7/Min7/Dom7, or **Diatonic Smart Triads**—feeding both your synth and the arpeggiator.
- **Guitar-Driven Arpeggiator:** Tempo-synced (60–220 BPM), 1/8 or 1/16 divisions, 1–2 octaves, Up / Down / Up-Down / Random patterns.
- **Scale Quantizer & Harmony:** Lock notes to a musical key (6 scales) and add Octave Transpose or a 2nd Harmony voice.
- **Timbre & Expression:** Real-time pick-brightness spectral centroid mapped to **CC#74** + **Channel Aftertouch**, selectable velocity curves, and **Sustain Hold (CC#64)**.
- **Signal Conditioning:** 1-button Quiet-Floor Auto-Calibrator, adaptive hysteresis noise gate, 160 Hz Bass Fundamental Guard, 0.5 ms Overlapped Sub-Hop, and 50/60 Hz Mains Hum Notch filter.
- **8-Slot Preset Bank & Wireless OTA:** Save/recall complete rigs in NVS (via Web App or MIDI `Program Change 0–7`) and update the C6 Web UI wirelessly over Wi-Fi.
