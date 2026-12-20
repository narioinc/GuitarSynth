#include "dsp_poly_engine.h"
#include "gs_config.h"
#include "midi_fx.h"

#include <math.h>
#include <string.h>
#include "esp_attr.h"

// ============================================================================
// Feature #1: 48-Note Semitone Constant-Q Complex Resonator Bank (E2..E6)
// Runs in O(1) per sample per note (~15 us/ms on ESP32-P4 FPU!)
// ============================================================================
#define POLY_MIN_NOTE   40   // E2 (82.4 Hz)
#define POLY_NUM_NOTES  48   // E2 (40) .. D#6 (87)
#define POLY_MAX_VOICES 6

typedef struct {
    float wr, wi;     // Complex pole: r * cos(w0), r * sin(w0)
    float gain;       // (1 - r) normalization gain
    float zr, zi;     // Complex resonator state
    float env;        // Smoothed magnitude envelope
    bool  active;     // Whether this MIDI voice is currently sounding
    int8_t sent_note; // Actual transposed MIDI note sent
    int   on_cnt;
    int   off_cnt;
} poly_res_t;

static DRAM_ATTR poly_res_t s_res[POLY_NUM_NOTES];
static DRAM_ATTR int s_eval_div = 0;

void dsp_poly_init(void)
{
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        int note = POLY_MIN_NOTE + i;
        float f0 = 440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f);
        float w0 = 2.0f * (float)M_PI * f0 / (float)GS_DECIM_RATE_HZ;
        // Constant-Q bandwidth (Q ~ 24 -> ~18-25 ms settling time, crisp semitone separation)
        float bw_hz = f0 / 24.0f;
        if (bw_hz < 4.5f) bw_hz = 4.5f;
        if (bw_hz > 35.0f) bw_hz = 35.0f;
        float r = expf(-(float)M_PI * bw_hz / (float)GS_DECIM_RATE_HZ);
        s_res[i].wr        = r * cosf(w0);
        s_res[i].wi        = r * sinf(w0);
        s_res[i].gain      = 1.0f - r;
        s_res[i].zr        = 0.0f;
        s_res[i].zi        = 0.0f;
        s_res[i].env       = 0.0f;
        s_res[i].active    = false;
        s_res[i].sent_note = -1;
        s_res[i].on_cnt    = 0;
        s_res[i].off_cnt   = 0;
    }
}

void dsp_poly_reset(uint8_t ch)
{
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        if (s_res[i].active && s_res[i].sent_note >= 0) {
            gs_fx_note_off(ch, (uint8_t)s_res[i].sent_note);
        }
        s_res[i].active    = false;
        s_res[i].sent_note = -1;
        s_res[i].zr = s_res[i].zi = s_res[i].env = 0.0f;
        s_res[i].on_cnt = s_res[i].off_cnt = 0;
    }
    g_telem.poly_count = 0;
}

static inline int clamp_note(int n)
{
    if (n < 12) return 12;
    if (n > 115) return 115;
    return n;
}

void dsp_poly_process_block_12k(const float *samples_12k, int count, float hop_rms, uint8_t ch)
{
    // 1. Update all 48 recursive complex resonators (only ~5.8 us for 12 samples!)
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        poly_res_t *r = &s_res[i];
        float zr = r->zr, zi = r->zi;
        const float wr = r->wr, wi = r->wi, g = r->gain;
        for (int n = 0; n < count; n++) {
            float nr = wr * zr - wi * zi + g * samples_12k[n];
            float ni = wi * zr + wr * zi;
            zr = nr;
            zi = ni;
        }
        r->zr = zr;
        r->zi = zi;
        float mag = sqrtf(zr * zr + zi * zi);
        r->env = 0.70f * r->env + 0.30f * mag;
    }

    // Evaluate chord voice picking every 4 ms
    if (++s_eval_div < 4) return;
    s_eval_div = 0;

    float gate_open  = g_params.gate_open_rms * 0.65f;
    float gate_close = g_params.gate_close_rms * 0.55f;

    // 2. Copy magnitudes and apply iterative harmonic de-masking (lowest note first)
    float score[POLY_NUM_NOTES];
    float max_env = 0.0f;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        score[i] = s_res[i].env;
        if (score[i] > max_env) max_env = score[i];
    }

    // Suppress 2nd (+12), 3rd (+19), and 4th (+24) harmonic ghosts from strong lower fundamentals
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        if (score[i] > gate_open) {
            // Check local peak vs immediate semitone neighbors
            bool is_peak = (i == 0 || score[i] >= score[i - 1]) &&
                           (i == POLY_NUM_NOTES - 1 || score[i] >= score[i + 1]);
            if (is_peak) {
                float f = score[i];
                if (i + 12 < POLY_NUM_NOTES) score[i + 12] -= 0.55f * f;
                if (i + 19 < POLY_NUM_NOTES) score[i + 19] -= 0.38f * f;
                if (i + 24 < POLY_NUM_NOTES) score[i + 24] -= 0.28f * f;
            }
        }
    }

    // Dynamic threshold relative to loudest active string (prevents quiet bleed)
    float dyn_on  = (max_env * 0.28f > gate_open)  ? (max_env * 0.28f) : gate_open;
    float dyn_off = (max_env * 0.14f > gate_close) ? (max_env * 0.14f) : gate_close;

    int active_voices = 0;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        if (s_res[i].active) active_voices++;
    }

    uint8_t pcount = 0;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        poly_res_t *r = &s_res[i];
        bool is_peak = (i == 0 || score[i] >= score[i - 1]) &&
                       (i == POLY_NUM_NOTES - 1 || score[i] >= score[i + 1]);

        if (!r->active) {
            if (hop_rms >= gate_close && is_peak && score[i] >= dyn_on && active_voices < POLY_MAX_VOICES) {
                if (++r->on_cnt >= 2) { // 8 ms clean confirmation
                    int note = clamp_note(POLY_MIN_NOTE + i + (int)g_params.transpose_semis);
                    float v = sqrtf(score[i]) * 220.0f;
                    if (g_params.vel_curve == 2) v = 110.0f;
                    if (v < 35.0f) v = 35.0f;
                    if (v > 127.0f) v = 127.0f;
                    r->active    = true;
                    r->sent_note = (int8_t)note;
                    r->on_cnt    = 0;
                    r->off_cnt   = 0;
                    active_voices++;
                    gs_fx_note_on(ch, (uint8_t)note, (uint8_t)v);
                }
            } else {
                r->on_cnt = 0;
            }
        } else {
            if (hop_rms < gate_close * 0.8f || score[i] < dyn_off) {
                if (++r->off_cnt >= 3) { // 12 ms smooth release hysteresis
                    gs_fx_note_off(ch, (uint8_t)r->sent_note);
                    r->active    = false;
                    r->sent_note = -1;
                    r->off_cnt   = 0;
                    active_voices--;
                }
            } else {
                r->off_cnt = 0;
            }
        }

        if (r->active && pcount < 6) {
            g_telem.poly_notes[pcount++] = (uint8_t)r->sent_note;
        }
    }

    g_telem.poly_count = pcount;
    g_telem.active_note = (pcount > 0) ? (int8_t)g_telem.poly_notes[0] : -1;
}
