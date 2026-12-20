---
title: Quick Start — First Pluck in 5 Minutes
sidebar_label: Quick Start
---

# Quick Start — First Pluck in 5 Minutes

Follow these steps to go from power-on to playing your first synthesizer notes with your guitar.

![GuitarSynth Live Web Control Panel](/img/screenshots/dashboard-full.png)

---

## Step 1: Connect Everything
1. Plug your guitar into any class-compliant **USB Audio Interface** (e.g., Focusrite Scarlett, NUX Mighty Plug Pro, Fender Mustang Micro, iRig HD 2, etc.) set to a **clean / dry** output.
2. Connect the audio interface to the USB-A Host port on the GuitarSynth board (see [Hardware & Wiring](./hardware-wiring)).
3. Connect both Type-C ports (`USB-TO-UART` and `USB`) to your computer.

## Step 2: Open the Web Control Panel
1. On first boot (or if your Wi-Fi isn't configured yet), the ESP32-C6 creates an open Wi-Fi hotspot named **`GuitarSynth-Setup`**.
2. Connect from your phone or laptop and open **`http://192.168.4.1`** (the captive portal opens automatically on most devices).
3. Enter your Wi-Fi SSID and password under **Wi-Fi & Wireless C6 OTA** and click **Save Wi-Fi & Reboot C6**.
4. Once connected to your network, open **`http://guitarsynth.local`** in any browser.

Verify the four status badges at the top of the page turn green:
- `ENGINE: ONLINE`
- `AUDIO: 48kHz RUN`
- `MIDI: READY`
- `STA: <your-ip>`

## Step 3: Route MIDI to Your Synth
1. Open **Surge XT** (or your preferred synth/DAW).
2. Open **Audio/MIDI Settings** and enable **`ESP32-P4 GuitarSynth MIDI`** as the active MIDI input.
3. Load a clean lead or poly pad patch (e.g., *Leads → Classic Saw* or *Pads → Warm Analog*).

## Step 4: Auto-Calibrate Your Guitar's Noise Floor
1. Rest your hand lightly over the guitar strings so they are completely silent (with your guitar's volume knob at **10**).
2. In `http://guitarsynth.local`, click **`Calibrate Floor`** under **Gate, Hum Notch & 8-Slot Presets**.
3. Wait 1 second while it measures your pickup's ambient noise floor and automatically tunes `Gate Open RMS` and `Gate Close RMS`.

## Step 5: Play!
- Start in **`Chromatic`** mode for rock-solid, zero-warble tracking on single notes and fast scales.
- Switch to **`Expressive`** mode when you want string bends and vibrato (set your synth's Pitch Bend range to **±2 semitones**).
- Try turning on **`One-Note Chord Generator` → `Diatonic Smart Triad (In Key)`** + **`Guitar-Driven MIDI Arpeggiator`** for instant synthwave arpeggios from a single plucked string!
