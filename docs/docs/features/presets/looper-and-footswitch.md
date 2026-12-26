---
title: Onboard MIDI Micro-Looper & Hardware Footswitch
sidebar_label: Micro-Looper & Footswitch
---

# Onboard MIDI Micro-Looper & Hardware Footswitch

Jam over your own looping synth basslines or chord progressions—and control Sustain Hold, Presets, and Panic hands-free!

![Onboard MIDI Micro-Looper Controls](/img/screenshots/card-arp-looper.png)

---

## Onboard 3-Track MIDI Micro-Looper (with Mute & Undo)

Records up to **3 independent tracks (`3 × 256` timestamped MIDI Note On/Off events)** directly in internal SRAM, synced cleanly to your active Tempo (BPM) and Bar Length (`1`, `2`, `4`, or `8` bars):

1. Choose **Bar Length** (`1`, `2`, `4`, or `8` bars) and select the active **Track (`Track 1`, `Track 2`, or `Track 3`)** under **Arpeggiator & MIDI Micro-Looper**.
2. Click **`Rec/Play`** (status badge turns red: `REC`) and play a bassline, chord progression, or arpeggiated groove.
3. When the loop reaches the end of the bar count (or when you click **`Rec/Play`** again), it seamlessly switches to **`PLAY`** and loops continuously while you solo over it!
4. Switch to **Track 2** or **Track 3** and click **`Dub`** (`OVERDUB`) to layer separate bass, pad, and lead tracks—or overdub onto the same track.
5. Use **`M1` / `M2` / `M3`** to mute or unmute individual tracks live during performance.
6. Click **`Undo`** to instantly revert the last overdub pass on the active track without stopping playback.
7. Click **`Clear`** (or **`Panic`**) to clear the active track and release all sounding looper voices cleanly.

---

## Hardware Footswitch (Toggleable)

Enable **`Hardware Footswitch (Hold / Preset / Panic)`** under **Tracking Engine & Voices** to use a momentary switch (wired active-low to `GPIO 35`, or the onboard BOOT button) with three gestures:

| Gesture | Action |
|---|---|
| **Single Short Press** | Toggles **Sustain Hold (`CC#64`)** ON / OFF |
| **Double Press** *(within 350 ms)* | Advances to the next **Preset Slot (`Slot 1 → 8`)** |
| **Long Press** *(> 800 ms)* | Triggers **Panic (All Notes Off)** |
