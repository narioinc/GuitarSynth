---
title: Wi-Fi, Captive Portal & Wireless OTA
sidebar_label: Wi-Fi & Wireless OTA
---

# Wi-Fi, Captive Portal & Wireless OTA

The ESP32-C6 manages all networking independently so you can control GuitarSynth from your laptop, tablet, or phone mounted on a music stand.

![Wi-Fi Configuration, Live Logs & Wireless Firmware Update](/img/screenshots/card-system-ota.png)

---

## Automatic Wi-Fi STA + Captive Portal Fallback

1. **Normal Boot (STA Mode):** On startup, the C6 reads saved credentials from NVS and connects to your Wi-Fi network. Once connected, it advertises **`http://guitarsynth.local`** via mDNS.
2. **Captive Portal Fallback (AP Mode):** If your saved Wi-Fi isn't in range (for example, at a gig or rehearsal space), after ~15 seconds the C6 automatically creates an open Wi-Fi Access Point:
   - **SSID:** `GuitarSynth-Setup`
   - **URL:** `http://192.168.4.1` (auto-redirects via built-in DNS Captive Portal)
   - You can either **control GuitarSynth directly** while connected to `GuitarSynth-Setup`, or enter the venue's Wi-Fi credentials to join it!

---

## Changing Wi-Fi Networks

1. Open the **Wi-Fi & Wireless C6 OTA** card at the bottom of the Web App.
2. Enter the new **Wi-Fi SSID** and **Password**.
3. Click **`Save Wi-Fi & Reboot C6`**. Credentials are saved persistently in NVS and the C6 reconnects in ~5 seconds.

---

## Wireless C6 Firmware OTA Updates

Updating the Web App UI or ESP32-C6 networking firmware never requires a USB cable:

### Option A: Browser Upload
1. Build `c6_firmware/build/guitarsynth_c6.bin`.
2. In the **Wi-Fi & Wireless C6 OTA** card, click **Choose File** and select `guitarsynth_c6.bin`.
3. Click **`Upload C6 OTA`**. The C6 flashes its inactive OTA partition, verifies the image, and reboots automatically in ~4 seconds.

### Option B: Command-Line `curl`
```bash
curl -X POST --data-binary @c6_firmware/build/guitarsynth_c6.bin http://guitarsynth.local/api/ota/c6
```
Response on success:
```json
{"ok":true,"rebooting":true}
```
