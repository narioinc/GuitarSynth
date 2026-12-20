# GuitarSynth — Ultra-Low-Latency ESP32-P4 Guitar-to-MIDI Converter

An ultra-low-latency hardware Guitar-to-MIDI converter built on the **Waveshare ESP32-P4-WIFI6-DEV-KIT** (ESP32-P4 rev v3.1 + onboard ESP32-C6 Wi-Fi 6 coprocessor), accepting dry guitar audio over USB from a **NUX Mighty Plug Pro** and enumerating as a class-compliant **USB MIDI** device to drive external synths and DAWs.

## Hardware Architecture

- **ESP32-P4 (Dual 400 MHz RISC-V + 128-bit PIE SIMD + 8 KB TCM + 768 KB L2MEM)**
  - **Core 0 (I/O):** USB 2.0 High-Speed OTG Host (`USB_DP`/`USB_DM` $\rightarrow$ Type-A port) for NUX Mighty Plug Pro dry audio + TinyUSB Full-Speed OTG Device (`GPIO24`/`GPIO25` via `usb_wrap_ll_phy_select(0)` $\rightarrow$ Type-C `USB` port) for class-compliant USB MIDI.
  - **Core 1 (Real-Time DSP):** 100% isolated PIE-SIMD pitch, onset, and expression engine running out of TCM/L2MEM with zero PSRAM/Wi-Fi jitter.
  - **UART0 (`USB-to-UART` Type-C port):** Flashing and debug console.
- **ESP32-C6 (Onboard Coprocessor via SDIO — Phase 2)**
  - Offloads all networking, telemetry, and UI completely off the ESP32-P4 real-time cores.
  - Boots into Wi-Fi AP + Captive Portal for Wi-Fi provisioning.
  - Once connected to Wi-Fi, serves a live tuning/preset/log web UI at **`http://guitarsynth.local`** (mDNS).
  - Initially flashed over SDIO from the ESP32-P4, then supports wireless **Wi-Fi OTA** updates.

## Roadmap

### Phase 1 — Hardware Bring-Up & USB Audio-to-MIDI Core
- [x] Simultaneous USB HS Host + TinyUSB FS MIDI Device (`ESP32-P4 GuitarSynth MIDI`) on ESP-IDF v6.1.1
- [ ] NUX Mighty Plug Pro USB descriptor probe & zero-copy UAC isochronous audio stream
- [ ] Core 1 PIE-SIMD Multi-Scale NSDF/MPM pitch tracker + sub-ms onset/velocity detector
- [ ] Toggleable presets: **Expressive (Pitch Bend / Vibrato / Legato)** and **Chromatic Quantized**

### Phase 2 — ESP32-C6 Web Control Plane (`guitarsynth.local`)
- [ ] Initial ESP32-C6 flashing over SDIO from ESP32-P4
- [ ] Wi-Fi AP + Captive Portal for network provisioning
- [ ] mDNS (`guitarsynth.local`) + Web UI for live DSP tweaking (gate, onset sensitivity, bend range, mode presets, live pitch/latency telemetry, and logs)
- [ ] ESP32-C6 wireless OTA updates over Wi-Fi

## Build & Flash (ESP-IDF v6.1.1)

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh
idf.py build
idf.py -p /dev/serial/by-id/usb-1a86_USB_Single_Serial_* flash
```
