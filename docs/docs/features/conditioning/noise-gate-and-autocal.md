---
title: Adaptive Noise Gate & 1-Button Auto-Calibrator
sidebar_label: Noise Gate & Auto-Calibrator
---

# Adaptive Noise Gate & 1-Button Auto-Calibrator

Single-coil pickups, high-output humbuckers, and different rooms all have different ambient noise floors. GuitarSynth's **Adaptive Hysteresis Noise Gate** and **1-Button Quiet-Floor Auto-Calibrator** eliminate false triggers when your hands are off the guitar while preserving long, natural note sustain.

![Adaptive Noise Gate & 1-Button Auto-Calibrator](/img/screenshots/card-gate-presets.png)

---

## 1-Button Quiet-Floor Auto-Calibrator

Instead of guessing threshold numbers:
1. Turn your guitar volume knob to **10** and lightly rest your palm over the strings so they are quiet.
2. In `http://guitarsynth.local`, click **`Calibrate Floor`** under **Gate, Hum Notch & 8-Slot Presets**.
3. Over **1.0 second**, Core 1 measures the peak ambient RMS of your pickup/interface chain and automatically sets:
   - **`Gate Open RMS`** comfortably above your noise floor (prevents phantom notes)
   - **`Gate Close RMS`** cleanly below `Gate Open RMS` (preserves natural sustain decay)

---

## Manual Fine-Tuning Sliders

| Slider | Default | What It Controls |
|---|---|---|
| **`Gate Open RMS`** | `0.008` | Minimum RMS level required to trigger a new `Note On`. Raise slightly if handling noise triggers notes; lower for light fingerpicking. |
| **`Gate Close RMS`** | `0.0025` | Level below which a ringing note releases (`Note Off`). Keeping this ~3× lower than `Gate Open RMS` creates smooth hysteresis without chatter. |
| **`Onset Ratio`** | `1.6` | Instantaneous energy jump ratio needed to re-trigger a repeated note on the same pitch (e.g., fast 16th-note alternate picking on one fret). |
| **`Clarity Threshold`** | `0.78` | Minimum YIN/MPM harmonic clarity (`0.0–1.0`) required before locking pitch. Raise to reject pick scrapes; lower slightly for muffled/muted tones. |
