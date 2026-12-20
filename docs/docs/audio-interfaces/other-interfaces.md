---
title: Other USB Audio Interfaces (UAC 2.0)
sidebar_label: Other USB Interfaces
---

# Other USB Audio Interfaces

Although GuitarSynth is tuned out-of-the-box for the **NUX Mighty Plug Pro**, its USB host driver (`main/uac2_nux_host.c`) speaks standard **USB Audio Class 2.0 (UAC 2.0)** and can work with many class-compliant guitar and studio USB interfaces.

---

## Compatible Interface Categories

Any USB interface that supports **Class-Compliant UAC 2.0 at 48 kHz** (no proprietary Windows/macOS driver required) is a candidate:

| Interface | USB Class | Notes & Setup Tips |
|---|---|---|
| **NUX Mighty Plug Pro / Mighty Space** | UAC 2.0 HS | Plug-and-play. Use **Dry Out** USB mode. |
| **Fender Mustang Micro / Micro Plus** | UAC 2.0 | Select a clean/bypass preset or dry USB output so amp gain doesn't saturate pitch tracking. |
| **Focusrite Scarlett Solo / 2i2 (3rd/4th Gen)** | UAC 2.0 HS | Enable **INST** (Hi-Z) button on Input 1. Set gain halo to green (peaking around -12 dBFS). Select **Left Only** in Web App. |
| **IK Multimedia iRig HD 2 / HD X** | UAC 2.0 | Compact bus-powered guitar-only interface. Keep Direct/FX switch clean. |
| **Line 6 HX Stomp / POD Go** | UAC 2.0 HS | Route USB 5/6 (DI Dry) or use a clean bypass path. |
| **BOSS Katana / GT-1000** | Vendor / UAC | Must switch USB Mode from `VENDOR` to **`GENERIC`** in the amp's system menu to expose class-compliant USB audio. |
| **Behringer UMC22 / UMC202HD** | UAC 1.0 / 2.0 | Use Hi-Z Instrument input (`INST`). |

---

## Adapting Firmware for a Different USB Interface

If your interface uses a different sample bit-depth (e.g., 16-bit PCM vs 24-in-32 MSB) or a non-standard Audio Streaming alternate setting, inspect `main/uac2_nux_host.c`:

1. **Check USB Enumeration:** Connect the interface to your PC and run `lsusb -v` to inspect its `AudioStreaming` interface (`bInterfaceSubClass = 2`), `bAlternateSetting`, `wMaxPacketSize`, and `bSubslotSize` (2 bytes = 16-bit, 3 bytes = 24-bit packed, 4 bytes = 32-bit container).
2. **Match PCM Unpacking:**
   - **32-bit container (MSB-aligned 24-bit, like NUX / Scarlett):** `int16_t s = (int16_t)(raw32 >> 16);`
   - **16-bit PCM:** Read directly as `int16_t`.
   - **24-bit packed (3 bytes/sample):** Assemble `int16_t s = (int16_t)((b[2] << 8) | b[1]);` (top 16 bits).
3. **Power Draw:** The Waveshare ESP32-P4 board's CH334F USB-A hub draws power from the `USB-TO-UART` port. For power-hungry interfaces (like 48V phantom-powered studio interfaces), power the interface externally or use a powered USB hub.

---

## Gain Staging Checklist (All Interfaces)

Regardless of which interface you use, proper gain staging is the #1 key to clean tracking:
1. Open `http://guitarsynth.local` and watch the **Input RMS** meter while strumming hard.
2. Aim for **RMS `0.05 – 0.25`** on strong plucks (never clipping at `1.0`).
3. Keep the interface **clean/dry** (no distortion, compressor, chorus, or reverb before the ESP32-P4).
4. Run **`Calibrate Floor`** once after setting your interface gain.
