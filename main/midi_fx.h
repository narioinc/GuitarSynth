#pragma once

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Scale Quantizer (snaps note to nearest in-scale pitch when scale_en == true)
int gs_scale_quantize(int note);

// MIDI FX: Fretboard Split, One-Note Chords (+ Voicings), 12-Pattern Arpeggiator, Micro-Looper
void gs_fx_note_on(uint8_t ch, uint8_t note, uint8_t vel);
void gs_fx_note_off(uint8_t ch, uint8_t note);
void gs_fx_all_notes_off(uint8_t ch);
void gs_fx_tick_ms(uint8_t ch, float dt_ms);

// External USB MIDI Clock (0xF8 / 0xFA / 0xFC) hooks (safe from Core 0)
void gs_fx_ext_clock_tick(void);
void gs_fx_ext_clock_start(void);
void gs_fx_ext_clock_stop(void);

// Onboard 3-Track MIDI Micro-Looper commands (safe from Core 0)
void gs_looper_cmd_rec_play(void);
void gs_looper_cmd_overdub(void);
void gs_looper_cmd_clear(void);
void gs_looper_cmd_undo(void);

// MPE voice channel helpers (returns active MPE member ch 1..6 when mpe_en, else base_ch)
uint8_t gs_fx_active_expr_ch(uint8_t base_ch);

#ifdef __cplusplus
}
#endif
