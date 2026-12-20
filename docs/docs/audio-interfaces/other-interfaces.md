---
title: Supported USB Audio Interfaces (Universal UAC 1.0 / 2.0)
sidebar_label: Universal Audio Interfaces
---

# Supported USB Audio Interfaces

GuitarSynth's USB Audio Host (`main/uac2_nux_host.c`) is **universal and class-compliant**: it automatically parses descriptors and streams **48 kHz** audio from **any standard USB Audio Class 1.0 (UAC 1.0) or USB Audio Class 2.0 (UAC 2.0)** interface without needing custom drivers or VID/PID hardcoding.

### Automatically Supported Formats
- **Protocols:** UAC 2.0 (High-Speed 480 Mbps) & UAC 1.0 (Full-Speed 12 Mbps)
- **Bit Depths:** 16-bit PCM, 24-bit packed PCM, and 32-bit / 24-in-32 MSB-aligned PCM
- **Channel Layouts:** Mono (`1ch`), Stereo (`2ch`), or Multi-channel (`4/6/8ch`, capturing inputs 1 & 2)

---

## Example Compatible Guitar & Studio Interfaces

| Interface | USB Class | Setup Tips |
|---|---|---|
| **Focusrite Scarlett Solo / 2i2 (3rd/4th Gen)** | UAC 2.0 | Enable **`INST`** (Hi-Z) on Input 1. Set gain halo to green. Select **`Left Only`** under *Audio Input Channel* in the Web App. |
| **NUX Mighty Plug Pro / Mighty Space** | UAC 2.0 | One example tested pocket amp — set USB routing to **Dry Out** in the MightyAmp app. See [NUX Example Setup](./nux-mighty-plug-pro). |
| **Fender Mustang Micro / Micro Plus** | UAC 2.0 | Select a clean/dry preset so heavy distortion doesn't saturate pitch tracking. |
| **IK Multimedia iRig HD 2 / HD X** | UAC 2.0 | Compact bus-powered guitar interface. Keep Direct/FX switch clean. |
| **Line 6 HX Stomp / POD Go** | UAC 2.0 | Use a clean bypass path or DI dry USB output. |
| **BOSS Katana / GT-1000** | UAC 1.0 / 2.0 | Switch USB Mode from `VENDOR` to **`GENERIC`** in the unit's system menu. |
| **Behringer UMC22 / UMC202HD** | UAC 1.0 / 2.0 | Plug into the `INST` (Hi-Z) input and select **`Left Only`** or **`Right Only`** as needed. |

---

## Gain Staging Checklist (Applies to Any Interface)

1. Keep your guitar signal **clean and dry** (no distortion, chorus, delay, or reverb before GuitarSynth).
2. Open `http://guitarsynth.local` and watch the **Input RMS** meter while strumming hard.
3. Adjust your interface's input gain so strong plucks peak around **RMS `0.05 – 0.25`** (never clipping at `1.0`).
4. Select **`L + R Mix`**, **`Left Only`**, or **`Right Only`** under **Audio Input Channel** to isolate your guitar input.
5. Rest your hand lightly over the strings and click **`Calibrate Floor`** once to lock in your noise gate!
