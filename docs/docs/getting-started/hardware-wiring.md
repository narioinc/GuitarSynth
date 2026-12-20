---
title: Hardware, Wiring & Jumper Setup
sidebar_label: Hardware & Wiring
---

# Hardware, Wiring & Jumper Setup

GuitarSynth runs on the **Waveshare ESP32-P4-WIFI6-DEV-KIT** (Blue PCB, ESP32-P4 rev v3.1 + onboard ESP32-C6-MINI-1). Getting the USB jumper and port mapping right is essential because the board routes its Type-A USB ports through an onboard **CH334F High-Speed USB 2.0 Hub**.

---

## Required Hardware

1. **Waveshare ESP32-P4-WIFI6-DEV-KIT** (ESP32-P4 + onboard ESP32-C6)
2. **USB Audio Interface** — e.g. **NUX Mighty Plug Pro (NMP-03)** with a data-capable USB-C to USB-A cable
3. **2× USB-C Data Cables** connecting the ESP32-P4 board to your computer:
   - **Port 1 (`USB-TO-UART`):** Power, flashing, and serial console (`/dev/ttyACM*` or `COM*`)
   - **Port 2 (`USB`):** Native Full-Speed USB MIDI Device output to your DAW / Synth

---

## Exact Port & Jumper Configuration

| Board Feature | Setting / Connection | Notes |
|---|---|---|
| **Yellow USB Jumper** | **`DEVICE`** position | On Rev 1.2 / v3.1 boards, `DEVICE` routes the ESP32-P4 High-Speed OTG PHY through the CH334F 4-port 480 Mbps hub. |
| **USB Type-A Pillar** | **Top USB-A port furthest from Ethernet jack** | Plug your NUX Mighty Plug Pro (or USB audio interface) here. |
| **Type-C `USB-TO-UART`** | Connect to PC | Used for power + `idf.py flash` (CH343 UART bridge). |
| **Type-C `USB`** | Connect to PC | Enumerates as **`ESP32-P4 GuitarSynth MIDI`** (`VID 0x303A, PID 0x4008`). |

:::tip Cable Quality Matters
Many cheap USB-C charging cables lack data lines or drop out at 480 Mbps High-Speed. Before troubleshooting firmware, plug your NUX Mighty Plug Pro directly into your PC and confirm it appears as `1fc9:8260 NXP Semiconductors NUX NMP-03` (`lsusb` on Linux/macOS or Device Manager on Windows).
:::

---

## Internal P4 ↔ C6 SDIO Pinout

No external jumper wires are needed—the Waveshare board wires the ESP32-P4 and ESP32-C6 internally via 4-bit SDIO:

| Signal | ESP32-P4 GPIO | Function |
|---|---|---|
| `SDIO_D0` | `GPIO 14` | 4-bit SDIO Data 0 |
| `SDIO_D1` | `GPIO 15` | 4-bit SDIO Data 1 |
| `SDIO_D2` | `GPIO 16` | 4-bit SDIO Data 2 |
| `SDIO_D3` | `GPIO 17` | 4-bit SDIO Data 3 |
| `SDIO_CLK` | `GPIO 18` | SDIO Clock |
| `SDIO_CMD` | `GPIO 19` | SDIO Command |
| `C6_RST` | `GPIO 54` | ESP32-C6 Hardware Reset |

Native Full-Speed USB MIDI runs on `GPIO 24` (`D-`) and `GPIO 25` (`D+`) via the ESP32-P4's secondary USB PHY (`usb_wrap_ll_phy_select`).
