---
title: Installation & Flashing Firmware
sidebar_label: Installation & Flashing
---

# Installation & Flashing Firmware

GuitarSynth consists of two firmwares that share a common SDIO protocol header (`common/gs_link_proto.h`):

1. **Root Project (`/`)** → **ESP32-P4** (USB Audio Host, PIE-SIMD DSP Engine, MIDI FX, TinyUSB MIDI Device, SDIO Host)
2. **Subproject (`c6_firmware/`)** → **ESP32-C6** (Wi-Fi STA/AP, Captive Portal, mDNS `guitarsynth.local`, Web UI, Wireless OTA, SDIO Slave)

---

## 1. Prerequisites

- **ESP-IDF v6.1.1** (installed via the Espressif Installation Manager `eim` or standard installer)
- **Git** and **Python 3** with `pyserial`

Clone the repository:

```bash
git clone git@github.com:narioinc/GuitarSynth.git
cd GuitarSynth
```

Activate ESP-IDF v6.1.1 in your shell:

```bash
source ~/.espressif/tools/activate_idf_v6.1.1.sh
```

---

## 2. Build & Flash the ESP32-P4 (Audio & DSP Core)

Connect the **`USB-TO-UART`** port to your PC and build/flash:

```bash
idf.py set-target esp32p4
idf.py build
idf.py -p /dev/ttyACM1 flash
```

*(Replace `/dev/ttyACM1` with your CH343 serial port, e.g., `/dev/serial/by-id/usb-1a86_USB_Single_Serial_*` on Linux or `COM*` on Windows.)*

:::warning CH343 Reset Release Note
On some Waveshare ESP32-P4 boards, `esptool --after=hard-reset` or opening the UART port with `cat`/`stty` can leave the P4 held in reset. If the board doesn't boot immediately after flashing, pulse RTS cleanly via Python:
```bash
python3 -c "import serial, time; s=serial.Serial('/dev/ttyACM1', 115200); s.dtr=False; s.rts=True; time.sleep(0.08); s.rts=False; time.sleep(4.5); s.close()"
```
:::

---

## 3. Build & Flash the ESP32-C6 (Web UI & Wi-Fi Core)

### First-Time Flash
For the very first flash of the ESP32-C6, build inside `c6_firmware/`:

```bash
cd c6_firmware
idf.py set-target esp32c6
idf.py build
```

Flash `c6_firmware/build/guitarsynth_c6.bin` to the C6 via the Waveshare C6 UART header or SDIO loader.

### Subsequent Updates — Wireless OTA over Wi-Fi!
Once the ESP32-C6 is running GuitarSynth firmware, you never need a cable to update the Web UI or C6 firmware again:

```bash
cd c6_firmware
idf.py build
curl -X POST --data-binary @build/guitarsynth_c6.bin http://guitarsynth.local/api/ota/c6
```

You can also upload `guitarsynth_c6.bin` directly from the **Wi-Fi & Wireless C6 OTA** card inside `http://guitarsynth.local`.

:::caution Keep Protocol Structs in Sync
Whenever `common/gs_link_proto.h` changes, **both** the ESP32-C6 and ESP32-P4 firmwares must be rebuilt and flashed so their SDIO packet sizes match.
:::
