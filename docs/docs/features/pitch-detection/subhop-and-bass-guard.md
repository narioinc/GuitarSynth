---
title: 0.5 ms Overlapped Sub-Hop & 160 Hz Bass Fundamental Guard
sidebar_label: Sub-Hop & Bass Guard
---

# 0.5 ms Overlapped Sub-Hop & 160 Hz Bass Fundamental Guard

Two specialized DSP safeguards give GuitarSynth both ultra-fast response on fast passages and rock-solid stability on the Low E string.

![0.5 ms Overlapped Sub-Hop Toggle](/img/screenshots/card-tracking.png)

---

## 0.5 ms Overlapped Sub-Hop (2 kHz DSP)

Normally, the ESP32-P4 receives one USB audio packet every **1.0 ms** (48 samples at 48 kHz) and runs the pitch detector once per packet (**1 kHz DSP rate**).

When **`0.5 ms Overlapped Sub-Hop (2 kHz DSP)`** is toggled **ON** in the Web App:
- Each incoming 48-sample USB packet is split into two **24-sample (0.5 ms)** sub-hops.
- The PIE-SIMD pitch engine executes **twice per millisecond (2,000 times/sec)**.
- **Benefit:** Cuts onset detection jitter in half (`0.5 ms` granularity), making rapid alternate picking, shred runs, and hammer-ons feel noticeably tighter.
- **CPU Cost:** Still well under `0.35 ms` total per millisecond on Core 1—completely safe to leave ON or toggle OFF per preset.

---

## 160 Hz Bass-Band Fundamental Guard (Always-On DSP Protection)

A classic headache on guitar-to-MIDI converters is **octave/harmonic jumping on the Low E string (`E2 = 82.4 Hz`)**: right at the moment the pick strikes the wound string, the 2nd (`E3 = 164.8 Hz`) and 4th (`E4 = 329.6 Hz`) harmonics can briefly carry more energy than the `82.4 Hz` fundamental, causing a Low E pluck to mistakenly fire a High E4 note!

GuitarSynth prevents this with a dedicated **2-pole 160 Hz Bass-Band Fundamental Guard**:
- Continuously measures low-band energy (`< 160 Hz`) alongside full-band RMS.
- Whenever strong bass-band energy is present on a pick attack, the pitch detector protects the lower-lag fundamental candidate against higher-harmonic false locks.
- Result: Deep, reliable `E2` / `A2` tracking even on aggressive bridge-pickup plucks.
