---
title: 50 Hz / 60 Hz Mains Hum Notch Filter
sidebar_label: 50/60 Hz Hum Notch
---

# 50 Hz / 60 Hz Mains Hum Notch Filter

Single-coil guitars (Stratocasters, Telecasters, P-90s) near laptops, monitors, or stage lighting often pick up strong **50 Hz** (India, Europe, UK, Australia) or **60 Hz** (North America, Japan) AC mains hum. That hum sits right next to the Low E string (`82.4 Hz`) and can degrade low-string clarity or trigger stray bass notes in Polyphonic mode.

![50/60 Hz Mains Hum Notch Filter](/img/screenshots/card-gate-presets.png)

---

## How It Works
- Runs a razor-sharp **2nd-order IIR Biquad Notch Filter** (`Q = 8.0`) directly on the 48 kHz input stream on Core 1 before pitch and polyphonic analysis.
- Removes the mains hum fundamental with **zero phase distortion on guitar notes** and virtually zero CPU overhead.

---

## Web App Control

Under **Gate, Hum Notch & 8-Slot Presets → 50/60 Hz Hum Notch**:
- **`Off`:** Completely bypassed (best if you use noiseless pickups or humbuckers in a quiet room).
- **`50 Hz (EU/India)`:** Surgical notch at `50.0 Hz`.
- **`60 Hz (US)`:** Surgical notch at `60.0 Hz`.
