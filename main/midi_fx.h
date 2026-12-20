#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Feature #3: Scale Quantizer (snaps note to nearest in-scale pitch when scale_en == true)
int gs_scale_quantize(int note);

// Feature #4: Guitar-Driven MIDI Arpeggiator (transparent pass-through when arp_en == false)
void gs_fx_note_on(uint8_t ch, uint8_t note, uint8_t vel);
void gs_fx_note_off(uint8_t ch, uint8_t note);
void gs_fx_all_notes_off(uint8_t ch);
void gs_fx_tick_ms(uint8_t ch, float dt_ms);

#ifdef __cplusplus
}
#endif
