---
title: Real-Time Timbre Brightness (CC#74) & Aftertouch
sidebar_label: Timbre & Aftertouch
---

# Real-Time Timbre Brightness (CC#74) & Aftertouch

Guitarists naturally shape tone by *where* and *how* they pick—plucking near the bridge sounds sharp and bright, while plucking over the fretboard sounds warm and mellow. **Timbre Expression** captures that exact physical nuance and turns it into live synthesizer modulation!

![Live Pick Brightness (Timbre CC#74) Meter](/img/screenshots/card-telemetry.png)

---

## How It Works

When **`Timbre Expression (CC#74 + Aftertouch)`** is toggled **ON**:
1. **Spectral Centroid / Zero-Crossing Brightness (`CC#74`):** Core 1 computes the real-time high-frequency brightness of your guitar waveform on every frame and maps it smoothly to **MIDI CC#74 (Filter Cutoff / Brightness, `0–127`)**.
2. **Envelope Sustain Pressure (`Channel Aftertouch`):** Continuously maps the ringing RMS amplitude of your sustained note to **MIDI Channel Pressure (Aftertouch, `0–127`)**, allowing you to swell synth filters or vibrato simply by digging in or letting a note bloom.
3. **Throttled Clean Output:** MIDI CC and Aftertouch messages are rate-limited and smoothed so they never flood the USB MIDI bus.

---

## Mapping in Your Synth
- Watch the live **Timbre Brightness (CC#74)** meter in `http://guitarsynth.local` as you pick near the neck vs. near the bridge.
- In **Surge XT** or **Vital**, map `CC#74` to **Filter Cutoff** or **Wavetable Position**, and map **`AT` (Aftertouch)** to **LFO Vibrato** or **Drive**.
- Toggle **OFF** when using synth patches where you want static filter settings.
