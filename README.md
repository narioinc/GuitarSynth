![GuitarSynth Banner](docs/static/img/banner.svg)

# GuitarSynth — Ultra-Low-Latency Guitar-to-MIDI Synthesizer Controller

[![Documentation](https://img.shields.io/badge/Docs-GitHub%20Pages-38bdf8?style=for-the-badge)](https://narioinc.github.io/GuitarSynth/)
[![Latest Firmware Release](https://img.shields.io/github/v/release/narioinc/GuitarSynth?label=Firmware%20Release&color=22c55e&style=for-the-badge)](https://github.com/narioinc/GuitarSynth/releases/latest)

An ultra-low-latency (`< 4 ms`) hardware **Guitar-to-MIDI** synthesizer controller accepting 48 kHz dry guitar audio from **any class-compliant USB Audio Interface (UAC 1.0 or UAC 2.0 — 16/24/32-bit, mono or stereo)** such as Focusrite Scarlett, NUX Mighty Plug Pro, Fender Mustang Micro, iRig HD, or Behringer UMC, and enumerating as a class-compliant **USB MIDI** device to drive software synthesizers (**Surge XT**, **Vital**, **Dexed**, DAWs) and hardware synths.

> **Full Documentation (GitHub Pages):** **[https://narioinc.github.io/GuitarSynth/](https://narioinc.github.io/GuitarSynth/)**
>
> - [Getting Started & Hardware Wiring](https://narioinc.github.io/GuitarSynth/getting-started/hardware-wiring)
> - [Installation & Flashing Guide](https://narioinc.github.io/GuitarSynth/getting-started/installation)
> - [Audio Interfaces (NUX Mighty Plug Pro & Others)](https://narioinc.github.io/GuitarSynth/audio-interfaces/nux-mighty-plug-pro)
> - [Synth Apps & DAW Setup (Surge XT, Vital, Dexed, Ableton, Reaper)](https://narioinc.github.io/GuitarSynth/synth-apps/surge-xt)
> - [Web App Control Panel (`http://guitarsynth.local`)](https://narioinc.github.io/GuitarSynth/web-app/overview)
> - [Feature Reference (Pitch/Poly, One-Note Chords, 12-Pattern Arp, Split, Looper, Presets)](https://narioinc.github.io/GuitarSynth/features/pitch-detection/expressive-mode)
> - [Extreme DSP & Silicon Optimizations (Next-Gen Engine Architecture)](https://narioinc.github.io/GuitarSynth/architecture/extreme-optimizations)

![GuitarSynth Web Control Panel](docs/static/img/screenshots/dashboard-full.png)

---

## Key Features

- **128-bit PIE-SIMD Pitch & Polyphonic DSP (`~15–175 µs` on Core 1):**
  - **Expressive Mode** (14-bit Pitch Bend, vibrato, string bends)
  - **Chromatic Mode** (quantized semitones + Previous-Note Comb-Notch Arpeggio Canceller)
  - **Polyphonic Chords Mode** (48-note Constant-Q Resonator Bank)
  - **0.5 ms Overlapped Sub-Hop (2 kHz DSP)** & **160 Hz Bass-Band Fundamental Guard**
- **One-Note Chord Generator + Voicings:** Major, Minor, Power 5th, Sus2, Sus4, Maj7, Min7, Dom7, and **Diatonic Smart Triads (In Key)** with Close / 1st & 2nd Inversions / Drop-2 Open / Wide Spread voicings.
- **12-Pattern Guitar-Driven MIDI Arpeggiator:** Up, Down, Up-Down (Inclusive & Exclusive), Random, Converge, Diverge, Thumb/Pedal Bass, As Played, Chord Pulse (Trance Gate), Euclidean (5/16), and One-Shot Strum/Harp Roll — plus **Swing (50–75%)**, **Gate Length (20–100%)**, **Probability & 1/32 Ratchets**, **Tap Tempo**, and **External USB MIDI Clock Sync (`0xF8`)**.
- **Scale Quantizer, Octave Transpose, Harmony 2nd Voice & Fretboard Dual-Zone MIDI Split**
- **Onboard MIDI Micro-Looper (1–8 Bars, Rec/Play/Overdub)** & **Hardware Footswitch Support**
- **Timbre Expression (CC#74 + Aftertouch)**, **Velocity Curves**, **Sustain Hold (CC#64)**, **50/60 Hz Hum Notch**, **1-Button Auto-Calibrator**, and **8-Slot NVS Preset Bank** (Web UI + MIDI `PC 0–7`).
- **Wireless Web App (`http://guitarsynth.local`):** Captive portal Wi-Fi setup + wireless OTA updates with zero jitter on the audio core.

---

## Quick Build & Flash (ESP-IDF v6.1.1)

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh

# Build & flash ESP32-P4 audio/DSP firmware
idf.py build
idf.py -p /dev/serial/by-id/usb-1a86_USB_Single_Serial_* flash

# Build & wirelessly OTA-update ESP32-C6 Web UI firmware
(cd c6_firmware && idf.py build)
curl -X POST --data-binary @c6_firmware/build/guitarsynth_c6.bin http://guitarsynth.local/api/ota/c6
```

## Run Documentation Locally

```bash
cd docs
npm install
npm start
```
