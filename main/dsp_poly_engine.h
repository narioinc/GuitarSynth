#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void  dsp_poly_init(void);
void  dsp_poly_reset(uint8_t ch);
void  dsp_poly_update_resonators_12k(const float *samples_12k, int count);
float dsp_poly_harmonic_sieve_score(int midi_note);
void  dsp_poly_process_block_12k(const float *samples_12k, int count, float hop_rms, uint8_t ch);

#ifdef __cplusplus
}
#endif
