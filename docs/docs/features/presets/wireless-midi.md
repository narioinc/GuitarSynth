---
title: Wireless MIDI (BLE-MIDI & Wi-Fi RTP-MIDI)
sidebar_label: Wireless BLE & RTP-MIDI
---

# Wireless MIDI (BLE-MIDI & Wi-Fi RTP-MIDI)

![Wireless MIDI & System Panel](/img/screenshots/card-system-ota.png)

In addition to ultra-low-latency **USB MIDI**, GuitarSynth streams every Note, Pitch Bend, CC, Aftertouch, MPE, Arpeggiator, Sequencer, and Looper event wirelessly over **Bluetooth Low Energy MIDI (BLE-MIDI)** and **Wi-Fi RTP-MIDI (AppleMIDI)**—with zero impact on the real-time DSP pitch engine.

Even when the USB-MIDI cable is unplugged, GuitarSynth runs completely **cable-free** to control iPads, Macs, Windows PCs, Android synths, and Linux DAWs.

---

## Option 1: Wi-Fi RTP-MIDI (AppleMIDI)

RTP-MIDI delivers sub-2 ms LAN jitter over your existing Wi-Fi network and supports up to **4 simultaneous peers**.

### macOS (Native — Zero Drivers)
1. Open **Audio MIDI Setup** (`Cmd + Space` → `Audio MIDI Setup`).
2. Press `Cmd + 2` to open **MIDI Studio**, then click the **Network** icon.
3. Under **Directory**, select **`GuitarSynth`** (auto-discovered via mDNS `_apple-midi._udp` on port `5004`) and click **Connect**.
4. Select **Network Session 1** as your MIDI input in Logic Pro, Ableton Live, Surge XT, or Vital.

### Windows
1. Install the free **rtpMIDI** utility by Tobias Erichsen.
2. Create a local session, select **`GuitarSynth`** from the Directory, and click **Connect**.

### Linux
- Use `rtpmidid` or PipeWire's RTP-MIDI module to connect to `guitarsynth.local:5004`.

---

## Option 2: Bluetooth Low Energy MIDI (BLE-MIDI)

GuitarSynth advertises the standard Apple/MMA **BLE-MIDI 1.0 GATT Service** (`03B80E5A-EDE8-4B33-A751-6CE34EC4C700`) under the device name **`GuitarSynth`** with a fast `7.5–15 ms` connection interval.

### iOS / iPadOS (GarageBand, AUM, SynthMaster, Moog)
1. Open your synth app's **Settings → Bluetooth MIDI Devices** (or Apple's **MIDI Studio**).
2. Tap **`GuitarSynth`** to pair and connect—no PIN required.

### macOS / Android / Linux
- **macOS:** Open **Audio MIDI Setup → MIDI Studio → Bluetooth** and click **Connect** next to `GuitarSynth`.
- **Android:** Use any BLE-MIDI app (e.g. FluidSynth, MIDI+BTLE) and select `GuitarSynth`.

---

## Web UI Controls

In the **Wireless MIDI, Logs & System** card at `http://guitarsynth.local/`:
- Toggle **BLE-MIDI** and **Wi-Fi RTP-MIDI** independently (settings persist across reboots).
- Monitor live connected peer counts (`(1 peer)`, `(2 peers)`) in real time.
- Tip: If you only use USB MIDI or RTP-MIDI and want maximum Wi-Fi throughput, you can switch **BLE-MIDI** off.
