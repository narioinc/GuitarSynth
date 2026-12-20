---
title: Fixed Chord Voicings (One-Note Chord Generator)
sidebar_label: Fixed Chord Voicings
---

# Fixed Chord Voicings (One-Note Chord Generator)

The **One-Note Chord Generator** transforms any single plucked guitar note into a full multi-voice MIDI chord in real time—with zero added latency and clean per-root voice release.

![One-Note Chord Generator & Voicing Spread](/img/screenshots/card-chords-scale-split.png)

---

## Available Fixed Chord Modes

Select any voicing from **One-Note Chords, Scale & Arpeggiator → One-Note Chord Generator** in `http://guitarsynth.local`:

| Mode | Intervals (Semitones) | Sound & Use Case |
|---|---|---|
| **`Off (Single Note)`** | `0` | Standard single-note output |
| **`Major Triad`** | `0, +4, +7` | Bright pop, rock, and synth brass |
| **`Minor Triad`** | `0, +3, +7` | Dark, cinematic, and synthwave leads/pads |
| **`Power Chord (1-5-8)`** | `0, +7, +12` | Heavy rock/metal riffs and massive unison bass stacks |
| **`Sus2`** | `0, +2, +7` | Open, shimmering modern ambient textures |
| **`Sus4`** | `0, +5, +7` | Tension-building cinematic swells |
| **`Major 7th`** | `0, +4, +7, +11` | Lush jazz, lo-fi, and dream-pop pads |
| **`Minor 7th`** | `0, +3, +7, +10` | Neo-soul, deep house, and moody ambient chords |
| **`Dominant 7th`** | `0, +4, +7, +10` | Funky stabs, blues organ, and classic synth brass |

---

## Clean Voice Tracking
Internally (`main/midi_fx.c`), GuitarSynth tracks every spawned chord voice per triggered root note (`s_chords_active[6]`). When you mute the string or move to a new fret, **every note in the previous chord receives an exact `Note Off`**—no stuck synth voices even during fast chord changes.

:::tip Works With Both Direct Synth & Arpeggiator
Any chord generated here automatically feeds either your synthesizer directly (when Arpeggiator is OFF) **or** the [Guitar-Driven Arpeggiator](../arpeggiator/arp-with-chords-and-hold) note pool (when Arpeggiator is ON)!
:::
