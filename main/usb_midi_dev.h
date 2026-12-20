#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void usb_midi_dev_init(void);

// Ultra-low-latency MIDI helpers (called from Core 1 DSP)
void gs_midi_note_on(uint8_t ch, uint8_t note, uint8_t vel);
void gs_midi_note_off(uint8_t ch, uint8_t note);
void gs_midi_pitch_bend(uint8_t ch, int16_t bend_14bit); // -8192 .. +8191
void gs_midi_cc(uint8_t ch, uint8_t cc, uint8_t val);
void gs_midi_channel_pressure(uint8_t ch, uint8_t pressure); // Aftertouch 0..127

#ifdef __cplusplus
}
#endif
