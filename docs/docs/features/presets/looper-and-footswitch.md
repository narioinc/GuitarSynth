---
title: Onboard MIDI Micro-Looper & Hardware Footswitch
sidebar_label: Micro-Looper & Footswitch
---

# Onboard MIDI Micro-Looper & Hardware Footswitch

Jam over your own looping synth basslines or chord progressions—and control Sustain Hold, Presets, and Panic hands-free!

![Onboard MIDI Micro-Looper Controls](/img/screenshots/card-arp-looper.png)

---

## Onboard MIDI Micro-Looper

Records up to **512 timestamped MIDI Note On/Off events** directly in internal SRAM, synced cleanly to your active Tempo (BPM) and Bar Length (`1`, `2`, `4`, or `8` bars):

1. Choose **Bar Length** (`1 Bar`, `2 Bars`, `4 Bars`, or `8 Bars`) under **Arpeggiator & MIDI Micro-Looper**.
2. Click **`Rec/Play`** (status badge turns red: `REC`) and play a bassline, chord progression, or arpeggiated groove.
3. When the loop reaches the end of the bar count (or when you click **`Rec/Play`** again), it seamlessly switches to **`PLAY`** and loops continuously while you solo over it!
4. Click **`Dub`** (`OVERDUB`) to layer additional harmony or lead phrases into the loop.
5. Click **`Clear`** (or **`Panic`**) to stop playback and release all sounding looper voices cleanly.

---

## Hardware Footswitch (Toggleable)

Enable **`Hardware Footswitch (Hold / Preset / Panic)`** under **Tracking Engine & Voices** to use a momentary switch (wired active-low to `GPIO 35`, or the onboard BOOT button) with three gestures:

| Gesture | Action |
|---|---|
| **Single Short Press** | Toggles **Sustain Hold (`CC#64`)** ON / OFF |
| **Double Press** *(within 350 ms)* | Advances to the next **Preset Slot (`Slot 1 → 8`)** |
| **Long Press** *(> 800 ms)* | Triggers **Panic (All Notes Off)** |
