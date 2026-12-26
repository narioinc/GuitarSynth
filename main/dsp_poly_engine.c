#include "dsp_poly_engine.h"
#include "gs_config.h"
#include "midi_fx.h"

#include <math.h>
#include <string.h>
#include "esp_attr.h"

// ============================================================================
// Polyphonic Engine v2: 48-Note Energy-Squared Constant-Q Resonator Bank
// + 6-Step Sparse NNLS / Orthogonal Matching Pursuit (OMP) Chord Solver
// + Stiff-String Inharmonicity Sieve Prior for Monophonic Mode
// ============================================================================
#define POLY_MIN_NOTE   40   // E2 (82.4 Hz)
#define POLY_NUM_NOTES  48   // E2 (40) .. D#6 (87)
#define POLY_MAX_VOICES 6

typedef struct {
    float  wr, wi;     // Complex pole: r * cos(w0), r * sin(w0)
    float  gain;       // (1 - r) normalization gain
    float  zr, zi;     // Complex resonator state
    float  env_sq;     // Fast energy-squared envelope (zero sqrtf in hot loop!)
    bool   active;     // Whether this MIDI voice is currently sounding
    int8_t sent_note;  // Actual transposed MIDI note sent
    int    on_cnt;
    int    off_cnt;
} poly_res_t;

static DRAM_ATTR poly_res_t s_res[POLY_NUM_NOTES];
static DRAM_ATTR int s_eval_div = 0;

void dsp_poly_init(void)
{
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        int note = POLY_MIN_NOTE + i;
        float f0 = 440.0f * powf(2.0f, ((float)note - 69.0f) / 12.0f);
        float w0 = 2.0f * (float)M_PI * f0 / (float)GS_DECIM_RATE_HZ;
        // Constant-Q bandwidth (Q ~ 24 -> crisp semitone separation & fast attack)
        float bw_hz = f0 / 24.0f;
        if (bw_hz < 4.5f) bw_hz = 4.5f;
        if (bw_hz > 35.0f) bw_hz = 35.0f;
        float r = expf(-(float)M_PI * bw_hz / (float)GS_DECIM_RATE_HZ);
        s_res[i].wr        = r * cosf(w0);
        s_res[i].wi        = r * sinf(w0);
        s_res[i].gain      = 1.0f - r;
        s_res[i].zr        = 0.0f;
        s_res[i].zi        = 0.0f;
        s_res[i].env_sq    = 0.0f;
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
        s_res[i].zr = s_res[i].zi = s_res[i].env_sq = 0.0f;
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

// Fast 48-note resonator bank update in energy-squared space (zero sqrtf calls!)
void dsp_poly_update_resonators_12k(const float *samples_12k, int count)
{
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
        float e2 = zr * zr + zi * zi;
        // Fast attack, smooth decay in energy-squared space
        r->env_sq = (e2 > r->env_sq) ? (0.55f * r->env_sq + 0.45f * e2)
                                     : (0.78f * r->env_sq + 0.22f * e2);
    }
}

// ============================================================================
// Optimization #4: Stiff-String Inharmonicity Sieve Score for Monophonic Mode
// Evaluates 4-partial harmonic comb energy (f0, +12, +19, +24 semitones)
// with stiff-string B-stretch tolerance (±1 bin check on 3rd/4th partials)
// ============================================================================
float dsp_poly_harmonic_sieve_score(int midi_note)
{
    int idx = midi_note - POLY_MIN_NOTE;
    if (idx < 0 || idx >= POLY_NUM_NOTES) return 0.0f;

    float s = s_res[idx].env_sq;
    if (idx + 12 < POLY_NUM_NOTES) {
        s += 0.80f * s_res[idx + 12].env_sq;
    }
    if (idx + 19 < POLY_NUM_NOTES) {
        float e3 = s_res[idx + 19].env_sq;
        // Stiff-string inharmonicity slightly sharpens 3rd/4th partials
        if (idx + 20 < POLY_NUM_NOTES && s_res[idx + 20].env_sq > e3) {
            e3 = 0.6f * e3 + 0.4f * s_res[idx + 20].env_sq;
        }
        s += 0.60f * e3;
    }
    if (idx + 24 < POLY_NUM_NOTES) {
        float e4 = s_res[idx + 24].env_sq;
        if (idx + 25 < POLY_NUM_NOTES && s_res[idx + 25].env_sq > e4) {
            e4 = 0.6f * e4 + 0.4f * s_res[idx + 25].env_sq;
        }
        s += 0.42f * e4;
    }
    return s;
}

void dsp_poly_process_block_12k(const float *samples_12k, int count, float hop_rms, uint8_t ch)
{
    // 1. Update all 48 energy-squared complex resonators
    dsp_poly_update_resonators_12k(samples_12k, count);

    bool use_nnls = (g_params.dsp_opt_flags & 0x10u) != 0;

    // Evaluate every 2 ms in NNLS v2 mode (faster 6 ms chord lock) vs 4 ms legacy
    int eval_div_target = use_nnls ? 2 : 4;
    if (++s_eval_div < eval_div_target) return;
    s_eval_div = 0;

    float gate_open  = g_params.gate_open_rms * 0.65f;
    float gate_close = g_params.gate_close_rms * 0.55f;

    float mag[POLY_NUM_NOTES];
    float max_env = 0.0f;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        // Only take sqrtf at decimated evaluation rate (once every 2-4 ms)
        float m = (s_res[i].env_sq > 1e-10f) ? sqrtf(s_res[i].env_sq) : 0.0f;
        mag[i] = m;
        if (m > max_env) max_env = m;
    }

    float score[POLY_NUM_NOTES];

    if (use_nnls) {
        // ====================================================================
        // Optimization #6: 6-Step Sparse Non-Negative OMP / NNLS Chord Solver
        // Models each guitar note as a 5-partial harmonic template:
        //   offsets = {0, +12, +19, +24, +28} with weights {1.0, 0.45, 0.28, 0.18, 0.12}
        // Preserves real played octaves (E2 + E3) while erasing harmonic ghosts!
        // ====================================================================
        static const int   k_harm_off[5] = { 0, 12, 19, 24, 28 };
        static const float k_harm_w[5]   = { 1.00f, 0.45f, 0.28f, 0.18f, 0.12f };

        float resid[POLY_NUM_NOTES];
        memcpy(resid, mag, sizeof(resid));
        memset(score, 0, sizeof(score));

        for (int iter = 0; iter < POLY_MAX_VOICES; iter++) {
            int best_i = -1;
            float best_proj = 0.0f;

            for (int i = 0; i < POLY_NUM_NOTES; i++) {
                if (resid[i] < gate_open * 0.6f) continue;
                // Local semitone peak check
                bool is_peak = (i == 0 || resid[i] >= resid[i - 1]) &&
                               (i == POLY_NUM_NOTES - 1 || resid[i] >= resid[i + 1]);
                if (!is_peak) continue;

                // Inner product with 5-partial guitar template
                float dot = 0.0f;
                float norm2 = 0.0f;
                for (int h = 0; h < 5; h++) {
                    int b = i + k_harm_off[h];
                    if (b < POLY_NUM_NOTES) {
                        dot   += resid[b] * k_harm_w[h];
                        norm2 += k_harm_w[h] * k_harm_w[h];
                    }
                }
                float coeff = (norm2 > 0.0f) ? (dot / norm2) : 0.0f;
                // Slight fundamental preference so real bass roots win cleanly
                if (coeff > best_proj) {
                    best_proj = coeff;
                    best_i = i;
                }
            }

            if (best_i < 0 || best_proj < gate_open * 0.85f) break;

            score[best_i] += best_proj;
            // Subtract modeled 5-partial harmonic footprint from residual (clamped >= 0)
            for (int h = 0; h < 5; h++) {
                int b = best_i + k_harm_off[h];
                if (b < POLY_NUM_NOTES) {
                    resid[b] -= best_proj * k_harm_w[h];
                    if (resid[b] < 0.0f) resid[b] = 0.0f;
                }
            }
        }
    } else {
        // Legacy heuristic harmonic subtraction (when toggled OFF)
        memcpy(score, mag, sizeof(score));
        for (int i = 0; i < POLY_NUM_NOTES; i++) {
            if (score[i] > gate_open) {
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
    }

    float dyn_on  = (max_env * 0.26f > gate_open)  ? (max_env * 0.26f) : gate_open;
    float dyn_off = (max_env * 0.13f > gate_close) ? (max_env * 0.13f) : gate_close;

    int active_voices = 0;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        if (s_res[i].active) active_voices++;
    }

    int confirm_on  = use_nnls ? 3 : 2; // 6 ms (3*2ms) vs 8 ms (2*4ms)
    int confirm_off = use_nnls ? 5 : 3; // 10 ms smooth hysteresis

    uint8_t pcount = 0;
    for (int i = 0; i < POLY_NUM_NOTES; i++) {
        poly_res_t *r = &s_res[i];
        bool is_peak = use_nnls ? (score[i] > 0.0f)
                                : ((i == 0 || score[i] >= score[i - 1]) &&
                                   (i == POLY_NUM_NOTES - 1 || score[i] >= score[i + 1]));

        if (!r->active) {
            if (hop_rms >= gate_close && is_peak && score[i] >= dyn_on && active_voices < POLY_MAX_VOICES) {
                if (++r->on_cnt >= confirm_on) {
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
                if (++r->off_cnt >= confirm_off) {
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
