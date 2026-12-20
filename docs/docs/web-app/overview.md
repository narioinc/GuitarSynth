---
title: Web App Overview (guitarsynth.local)
sidebar_label: Web App Overview
---

# Web App Overview (`http://guitarsynth.local`)

The onboard **ESP32-C6** serves a fast, zero-dependency, dark-themed Web App over Wi-Fi at **`http://guitarsynth.local`** (or its direct IP address). Because the Web UI runs on a completely separate chip linked via 4-bit SDIO, tweaking sliders or watching live meters adds **zero CPU load or jitter** to the ESP32-P4's Core 1 audio DSP!

![GuitarSynth Full Web Dashboard](/img/screenshots/dashboard-full.png)

---

## Top Status Bar

Four live status badges update every **150 ms**:

| Badge | Green (`OK`) Meaning | Amber (`WAIT`) Meaning |
|---|---|---|
| **`SDIO`** | P4 ↔ C6 4-bit SDIO telemetry active | P4 is rebooting or SDIO link is syncing |
| **`NUX`** | USB audio interface streaming at 48 kHz | Interface disconnected or muted |
| **`MIDI`** | USB MIDI device mounted by host PC/synth | `USB` Type-C port not connected to host |
| **`STA / AP`** | Connected to your Wi-Fi network (`STA: <IP>`) | Running in Captive Portal fallback (`AP: 192.168.4.1`) |

---

## Live Tuner & Telemetry Card

- **Detected Note Display:** Shows the currently tracked note (`E2`, `A2`, `G#3`, etc.) in Monophonic modes, or all detected chord notes (e.g., `E2 B2 E3 G3`) in **Polyphonic Chords** mode.
- **Frequency, Cents & Clarity:** Displays exact Hz, tuning offset in cents (`-50` to `+50`), and pitch clarity (`0.00` to `1.00`)—doubles as a **high-precision guitar tuner**!
- **Input RMS Meter:** Visualizes live pickup level so you can set your interface gain and noise gate thresholds accurately.
- **Timbre Brightness (CC#74) Meter:** Live readout (`0–127`) of pick-position brightness.
- **DSP Performance Telemetry:**
  - `DSP µs (last/max)` — real-time Core 1 execution time (typically `16–180 µs` out of a `1000 µs` budget).
  - `USB ISOC (pkts/err)` — confirms zero-drop 480 Mbps audio streaming.
  - `MIDI TX / Scale` — total MIDI packets sent and active multi-scale DSP window (`S0` = 4 ms, `S1` = 8 ms, `S2` = 12 ms).

---

## Quick Action Buttons

- **`Expressive` / `Chromatic` / `Poly Chords`:** Instant 1-click switching between tracking engines.
- **`Hold (Sustain)`:** Toggles latched sustain (`CC#64`) for hands-free chord pads and arpeggio latching.
- **`Panic (All Notes Off)`:** Sends MIDI `CC#123` (All Notes Off) + clears active arpeggio/chord pools if a synth ever gets stuck.
- **`Test Note`:** Fires a clean test MIDI note (`A3`) directly from the ESP32-P4 to verify your synth audio path without touching the guitar.

---

## Live Logs Card

Streams real-time system events from both the ESP32-P4 and ESP32-C6 (SDIO sync, NUX USB negotiation, Auto-Calibrator results, Preset Save/Load confirmations, and Wi-Fi status) directly into your browser—no USB serial monitor required.
