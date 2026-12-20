---
title: NUX Mighty Plug Pro (NMP-03) Setup
sidebar_label: NUX Mighty Plug Pro
---

# Example Interface: NUX Mighty Plug Pro

The **NUX Mighty Plug Pro** is one example of a compact, class-compliant **USB Audio Class 2.0 (UAC 2.0)** interface that works plug-and-play with GuitarSynth. For other compatible interfaces (Focusrite Scarlett, Fender Mustang Micro, iRig HD, Line 6 HX Stomp, Behringer UMC, etc.), see [Supported USB Audio Interfaces](./other-interfaces).

---

## Why Dry Out Over USB Matters

Pitch and polyphonic detection work dramatically better on a **clean, dry guitar signal** than on heavily distorted, chorused, or reverbed audio:
- Distortion adds dense upper harmonics that can confuse fundamental pitch estimators.
- Delay/reverb creates overlapping tails that smear note-off detection.

### Recommended NUX MightyAmp App Settings
1. Open the **MightyAmp** mobile/desktop app connected to your NUX Mighty Plug Pro.
2. Go to **USB Audio Routing** and select **Dry Out** (or **Reamp / Dry** mode) so the USB stream sends the unprocessed pickup signal directly to the ESP32-P4.
   - *Bonus:* You can still monitor your guitar through the NUX headphone jack or keep headphones muted while listening exclusively to Surge XT on your PC!
3. Set your guitar's **Volume knob to 10** and **Tone knob to 7–10** (neck or bridge pickup—neck pickup produces the cleanest fundamental for low strings; bridge pickup produces brighter pick-attack transients for Timbre CC#74).

---

## Technical USB Stream Details

GuitarSynth automatically negotiates the NUX NMP-03's UAC 2.0 descriptors on boot:

| Parameter | Value |
|---|---|
| **USB Speed** | 480 Mbps High-Speed (via CH334F hub) |
| **Sample Rate** | `48,000 Hz` |
| **Channels** | 2 channels (Stereo) |
| **Sample Format** | 32-bit slots, **MSB-aligned 24-bit PCM** (`sample >> 16` → Q15) |
| **Isochronous Endpoint** | `EP 0x83` IN, `wMaxPacketSize = 392`, `bInterval = 4` (1.0 ms = 48 stereo frames) |

---

## Selecting the Right Input Channel in the Web App

In `http://guitarsynth.local`, under **Tracking & Expression → NUX Input Channel**:
- **`L + R Mix`** *(Default)*: Works out of the box when both L and R carry the dry guitar signal.
- **`Left Only`** or **`Right Only`**: Use this if your NUX routing sends **Dry on one channel** and **Wet (Amp+FX) on the other channel**! Selecting the dry-only channel gives you wet guitar in your headphones and pure dry tracking in the ESP32-P4 simultaneously.
