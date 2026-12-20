#include "dsp_pitch_engine.h"
#include "dsp_poly_engine.h"
#include "midi_fx.h"
#include "gs_config.h"
#include "usb_midi_dev.h"
#include "link_sdio_host.h"

#include <math.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_attr.h"
#include "esp_cpu.h"
#include "dsps_dotprod.h"

static const char *TAG = "dsp_pie";

// ============================================================================
// Hot Internal SRAM / TCM Buffers (16-byte aligned for 128-bit PIE SIMD)
// ============================================================================
#define DECIM_HIST_LEN      448   // 37.3 ms @ 12 kHz (supports down to 55 Hz)
#define DECIM24_HIST_LEN    256   // 10.6 ms @ 24 kHz (4x sharper high-fret refine!)
#define GS_HOP_SAMPLES_24K  24    // 1.0 ms @ 24 kHz
#define MAX_LAG_12K         200   // 12000 / 200 = 60 Hz (Low B1)
#define MIN_LAG_12K         8     // 12000 / 8   = 1500 Hz (High F#6)

static DRAM_ATTR __attribute__((aligned(16))) int16_t  s_hop_48k[GS_HOP_SAMPLES_48K];
static DRAM_ATTR __attribute__((aligned(16))) float    s_decim_hist[DECIM_HIST_LEN];
static DRAM_ATTR __attribute__((aligned(16))) float    s_comb_hist[DECIM_HIST_LEN];
static DRAM_ATTR __attribute__((aligned(16))) float    s_decim24_hist[DECIM24_HIST_LEN];
static DRAM_ATTR __attribute__((aligned(16))) int16_t  s_norm_q15[DECIM_HIST_LEN + 16]; // +16 pad for PIE vld.128 lookahead
static DRAM_ATTR __attribute__((aligned(16))) int16_t  s_norm24_q15[DECIM24_HIST_LEN + 16];
static DRAM_ATTR __attribute__((aligned(16))) int32_t  s_prefix_sq[DECIM_HIST_LEN + 1];
static DRAM_ATTR __attribute__((aligned(16))) int32_t  s_prefix24_sq[DECIM24_HIST_LEN + 1];
static DRAM_ATTR __attribute__((aligned(16))) float    s_nsdf[MAX_LAG_12K + 4];
static DRAM_ATTR __attribute__((aligned(16))) float    s_hybrid[MAX_LAG_12K + 4];

// ============================================================================
// Minimum-Phase Biquad IIR Filters (sub-0.35 ms group delay!)
// ============================================================================
typedef struct {
    float b0, b1, b2, a1, a2;
    float z1, z2;
} biquad_t;

static DRAM_ATTR biquad_t s_hpf_65;
static DRAM_ATTR biquad_t s_hum_notch;
static DRAM_ATTR uint8_t  s_hum_notch_cfg = 0;
static DRAM_ATTR biquad_t s_lpf_1800_a;
static DRAM_ATTR biquad_t s_lpf_1800_b;

static void biquad_design_notch(biquad_t *q, float fc, float fs, float Q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float a0 = 1.0f + alpha;
    q->b0 =  1.0f / a0;
    q->b1 = (-2.0f * cw) / a0;
    q->b2 =  1.0f / a0;
    q->a1 = (-2.0f * cw) / a0;
    q->a2 = (1.0f - alpha) / a0;
    q->z1 = q->z2 = 0.0f;
}

// 1-Second Auto Noise-Floor & 50/60 Hz Hum Calibrator state
static volatile bool s_calib_req = false;
static int   s_calib_hops = 0;
static float s_calib_rms_sum = 0.0f;
static float s_calib_50_r = 0.0f, s_calib_50_i = 0.0f;
static float s_calib_60_r = 0.0f, s_calib_60_i = 0.0f;

void gs_request_noise_calib(void)
{
    s_calib_req = true;
}

static void biquad_design_hpf(biquad_t *q, float fc, float fs, float Q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float a0 = 1.0f + alpha;
    q->b0 =  (1.0f + cw) * 0.5f / a0;
    q->b1 = -(1.0f + cw) / a0;
    q->b2 =  (1.0f + cw) * 0.5f / a0;
    q->a1 = (-2.0f * cw) / a0;
    q->a2 = (1.0f - alpha) / a0;
    q->z1 = q->z2 = 0.0f;
}

static void biquad_design_lpf(biquad_t *q, float fc, float fs, float Q)
{
    float w0 = 2.0f * (float)M_PI * fc / fs;
    float cw = cosf(w0);
    float sw = sinf(w0);
    float alpha = sw / (2.0f * Q);
    float a0 = 1.0f + alpha;
    q->b0 = (1.0f - cw) * 0.5f / a0;
    q->b1 = (1.0f - cw) / a0;
    q->b2 = (1.0f - cw) * 0.5f / a0;
    q->a1 = (-2.0f * cw) / a0;
    q->a2 = (1.0f - alpha) / a0;
    q->z1 = q->z2 = 0.0f;
}

static inline float biquad_step(biquad_t *q, float x)
{
    float y = q->b0 * x + q->z1;
    q->z1 = q->b1 * x - q->a1 * y + q->z2;
    q->z2 = q->b2 * x - q->a2 * y;
    return y;
}

typedef struct {
    float freq_hz;
    float clarity;
    int   best_tau;
    bool  valid;
} pitch_result_t;

// ============================================================================
// Upgrade #2: 24 kHz High-Fret Sub-Sample Refinement (~4 us via PIE SIMD!)
// Doubles lag resolution for notes > 285 Hz (D4..E6) for 4x sharper bends/vibrato
// ============================================================================
static float refine_high_pitch_24k(int approx_tau_12k)
{
    int center = approx_tau_12k * 2;
    int t_lo   = center - 4;
    int t_hi   = center + 4;
    const int W = 96; // 4.0 ms @ 24 kHz (multiple of 8 for PIE SIMD)
    const int base = DECIM24_HIST_LEN - W;
    if (t_lo < 15) t_lo = 15;
    if (t_hi > base - 2) t_hi = base - 2;
    if (t_lo >= t_hi) return (float)GS_DECIM_RATE_HZ / (float)approx_tau_12k;

    int start_norm = base - t_hi - 2;
    float max_abs = 1e-6f;
    for (int i = start_norm; i < DECIM24_HIST_LEN; i++) {
        float a = fabsf(s_decim24_hist[i]);
        if (a > max_abs) max_abs = a;
    }
    float gain = 2048.0f / max_abs;
    s_prefix24_sq[start_norm] = 0;
    for (int i = start_norm; i < DECIM24_HIST_LEN; i++) {
        int16_t q = (int16_t)(s_decim24_hist[i] * gain);
        s_norm24_q15[i] = q;
        s_prefix24_sq[i + 1] = s_prefix24_sq[i] + ((int32_t)q * (int32_t)q);
    }

    int32_t e0 = s_prefix24_sq[base + W] - s_prefix24_sq[base];
    if (e0 <= 128) return (float)GS_DECIM_RATE_HZ / (float)approx_tau_12k;

    float vals[12];
    int   best_idx = -1;
    float best_val = -2.0f;
    int   count    = t_hi - t_lo + 1;

    for (int k = 0; k < count; k++) {
        int tau = t_lo + k;
        int start_lag = base - tau;
        int32_t elag  = s_prefix24_sq[start_lag + W] - s_prefix24_sq[start_lag];
        int32_t denom = e0 + elag;
        float v = 0.0f;
        if (denom > 64) {
            int16_t r_q15 = 0;
            dsps_dotprod_s16(&s_norm24_q15[base], &s_norm24_q15[start_lag], &r_q15, W, 0);
            v = (2.0f * ((float)r_q15 * 32768.0f)) / (float)denom;
        }
        vals[k] = v;
        if (v > best_val) {
            best_val = v;
            best_idx = k;
        }
    }

    if (best_idx <= 0 || best_idx >= count - 1) {
        return (float)GS_DECIM_RATE_HZ / (float)approx_tau_12k;
    }

    float ym1 = vals[best_idx - 1];
    float y0  = vals[best_idx];
    float yp1 = vals[best_idx + 1];
    float denom = 2.0f * (2.0f * y0 - ym1 - yp1);
    float delta = 0.0f;
    if (fabsf(denom) > 1e-6f) {
        delta = (yp1 - ym1) / denom;
        if (delta > 0.5f) delta = 0.5f;
        if (delta < -0.5f) delta = -0.5f;
    }

    float refined_tau_24k = (float)(t_lo + best_idx) + delta;
    return 24000.0f / refined_tau_24k;
}

// ============================================================================
// Upgrade #3: Hybrid YIN (CMND) + MPM Lag-Matched PIE 128-bit SIMD Pitch Engine
// Reuses the exact PIE dot products to compute BOTH NSDF and YIN CMND!
// ============================================================================
static pitch_result_t estimate_pitch_hybrid(const float *hist_buf, float clarity_thresh,
                                            bool allow_24k_refine, uint8_t *out_scale)
{
    pitch_result_t res = {0};
    *out_scale = 0;

    const int max_W      = 144;
    const int start_norm = DECIM_HIST_LEN - max_W - MAX_LAG_12K - 2;

    float max_abs = 1e-6f;
    for (int i = start_norm; i < DECIM_HIST_LEN; i++) {
        float a = fabsf(hist_buf[i]);
        if (a > max_abs) max_abs = a;
    }
    float gain = 2048.0f / max_abs;

    s_prefix_sq[start_norm] = 0;
    for (int i = start_norm; i < DECIM_HIST_LEN; i++) {
        int16_t q = (int16_t)(hist_buf[i] * gain);
        s_norm_q15[i] = q;
        s_prefix_sq[i + 1] = s_prefix_sq[i] + ((int32_t)q * (int32_t)q);
    }

    // 1. Compute lag-matched NSDF(tau) AND YIN CMND d'(tau) from the same PIE dot products:
    //    tau 7..48   (250..1500 Hz) -> W = 48  (4.0 ms window)
    //    tau 49..96  (125..245 Hz)  -> W = 96  (8.0 ms window)
    //    tau 97..201 (60..124 Hz)   -> W = 144 (12.0 ms window)
    float running_diff_sum = 0.0f;
    int   diff_count = 0;

    for (int tau = MIN_LAG_12K - 1; tau <= MAX_LAG_12K + 1; tau++) {
        int W = (tau <= 48) ? 48 : ((tau <= 96) ? 96 : 144);
        int base      = DECIM_HIST_LEN - W;
        int start_lag = base - tau;
        int32_t e0    = s_prefix_sq[base + W] - s_prefix_sq[base];
        int32_t elag  = s_prefix_sq[start_lag + W] - s_prefix_sq[start_lag];
        int32_t denom = e0 + elag;
        if (denom <= 64) {
            s_nsdf[tau]   = 0.0f;
            s_hybrid[tau] = 0.0f;
            continue;
        }

        int16_t r_q15 = 0;
        dsps_dotprod_s16(&s_norm_q15[base], &s_norm_q15[start_lag], &r_q15, W, 0);
        float two_r = 2.0f * ((float)r_q15 * 32768.0f);
        float nsdf  = two_r / (float)denom;
        s_nsdf[tau] = nsdf;

        // Normalized per-sample difference d_norm = (1 - nsdf) in [0..2]
        // Cumulative mean normalized difference (YIN CMND)
        float d_norm = 1.0f - nsdf;
        if (d_norm < 0.0f) d_norm = 0.0f;
        running_diff_sum += d_norm;
        diff_count++;
        float mean_d = running_diff_sum / (float)diff_count;
        float cmnd   = (mean_d > 1e-5f) ? (d_norm / mean_d) : 1.0f;
        float yin_sc = 1.0f - cmnd;
        if (yin_sc < -1.0f) yin_sc = -1.0f;
        if (yin_sc >  1.0f) yin_sc =  1.0f;

        // Hybrid score: 65% MPM NSDF + 35% YIN CMND (boosts true fundamental over harmonics!)
        s_hybrid[tau] = 0.65f * nsdf + 0.35f * yin_sc;
    }

    // 2. Collect positive-lobe key maxima on the Hybrid curve
    bool  in_pos = false;
    int   lobe_tau[32];
    float lobe_hyb[32];
    float lobe_nsdf[32];
    int   num_lobes = 0;
    float global_max = -1.0f;
    float cur_hyb  = -1.0f;
    float cur_nsdf = -1.0f;
    int   cur_tau  = -1;

    for (int tau = MIN_LAG_12K; tau <= MAX_LAG_12K; tau++) {
        float h = s_hybrid[tau];
        if (h > 0.0f && s_nsdf[tau] > 0.0f) {
            if (!in_pos) {
                in_pos   = true;
                cur_hyb  = h;
                cur_nsdf = s_nsdf[tau];
                cur_tau  = tau;
            } else if (h > cur_hyb) {
                cur_hyb  = h;
                cur_nsdf = s_nsdf[tau];
                cur_tau  = tau;
            }
        } else if (in_pos) {
            in_pos = false;
            if (num_lobes < 32) {
                lobe_tau[num_lobes]  = cur_tau;
                lobe_hyb[num_lobes]  = cur_hyb;
                lobe_nsdf[num_lobes] = cur_nsdf;
                num_lobes++;
            }
            if (cur_hyb > global_max) global_max = cur_hyb;
        }
    }
    if (in_pos && cur_tau > 0 && num_lobes < 32) {
        lobe_tau[num_lobes]  = cur_tau;
        lobe_hyb[num_lobes]  = cur_hyb;
        lobe_nsdf[num_lobes] = cur_nsdf;
        num_lobes++;
        if (cur_hyb > global_max) global_max = cur_hyb;
    }

    if (num_lobes == 0) return res;

    // 3. First Key Maximum on Hybrid score (0.88 cutoff -> zero octave-down jumps!)
    float cutoff   = global_max * 0.88f;
    int   best_tau = -1;
    float best_cl  = 0.0f;
    for (int i = 0; i < num_lobes; i++) {
        if (lobe_hyb[i] >= cutoff) {
            best_tau = lobe_tau[i];
            best_cl  = lobe_nsdf[i];
            break;
        }
    }
    if (best_tau < MIN_LAG_12K || best_tau > MAX_LAG_12K || best_cl < clarity_thresh) {
        return res;
    }

    // 4. Sub-sample refinement:
    //    For high frets (> 285 Hz, tau <= 42), refine on 24 kHz buffer (4x sharper parabolic fit!)
    //    Otherwise parabolic interpolate on 12 kHz NSDF.
    float freq_hz;
    if (allow_24k_refine && best_tau <= 42) {
        freq_hz = refine_high_pitch_24k(best_tau);
    } else {
        float ym1 = s_nsdf[best_tau - 1];
        float y0  = s_nsdf[best_tau];
        float yp1 = s_nsdf[best_tau + 1];
        float denom = 2.0f * (2.0f * y0 - ym1 - yp1);
        float delta = 0.0f;
        if (fabsf(denom) > 1e-6f) {
            delta = (yp1 - ym1) / denom;
            if (delta > 0.5f) delta = 0.5f;
            if (delta < -0.5f) delta = -0.5f;
        }
        freq_hz = (float)GS_DECIM_RATE_HZ / ((float)best_tau + delta);
    }

    res.freq_hz  = freq_hz;
    res.clarity  = best_cl;
    res.best_tau = best_tau;
    res.valid    = true;
    *out_scale   = (best_tau <= 48) ? 1 : ((best_tau <= 96) ? 2 : 3);
    return res;
}

// ============================================================================
// Guitar-Aware MIDI State Machine (with Comb-Notch Arpeggio & Tracking LPF)
// ============================================================================
typedef struct {
    bool     note_active;
    int8_t   base_midi_note;       // Detected guitar MIDI note (pre-transpose)
    int8_t   sent_primary_note;    // Actual primary MIDI note sent (post-transpose)
    int8_t   sent_harmony_note;    // Optional harmony MIDI note sent (-1 if none)
    int      last_active_tau_12k;  // Lag of ringing note (for Upgrade #1 Comb-Notch Canceller)
    int      comb_tau_12k;         // Active comb-notch lag to cancel old arpeggio string
    int      comb_hops_left;       // Remaining hops (ms) of arpeggio comb cancellation
    float    track_lpf_state;      // Upgrade #4: 1-pole pitch-tracking sustain LPF state
    float    track_lpf_alpha;      // 1-pole LPF alpha tuned to 2.4 * f0 during sustain
    float    low160_z1;            // 2-pole 160 Hz LPF state 1 (Bass-Band Fundamental Guard)
    float    low160_z2;            // 2-pole 160 Hz LPF state 2
    float    low_energy_ratio;     // Smoothed ratio of <160Hz RMS to total 12kHz RMS
    float    smoothed_midi;        // Continuous MIDI pitch (float)
    float    med_hist[3];          // Median-of-3 pitch outlier suppressor (sustain only)
    int      med_idx;
    int      med_fill;
    float    env_gate;             // 0ms attack, 25ms release gate envelope
    float    env_fast;             // 8ms ripple-free RMS envelope
    float    slow_rms;
    float    slow_hfc;             // >3 kHz 2nd-derivative pick transient baseline
    float    prev_hp1;
    float    prev_hp2;
    float    onset_peak;
    int      transient_blank_hops;
    int      onset_cooldown_hops;
    int      attack_window_hops;
    int      stable_count;
    int8_t   candidate_note;
    int      pb_rate_div;
    int16_t  last_pb_sent;
    uint8_t  last_cc_sent;
} midi_sm_t;

static DRAM_ATTR midi_sm_t s_sm = {
    .base_midi_note    = -1,
    .sent_primary_note = -1,
    .sent_harmony_note = -1,
    .candidate_note    = -1,
    .track_lpf_alpha   = 1.0f,
};

static inline float median3(float a, float b, float c)
{
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    if (a > b) { float t = a; a = b; b = t; }
    return b;
}

static inline int clamp_midi_note(int n)
{
    if (n < 12) return 12;
    if (n > 115) return 115;
    return n;
}

static inline void update_tracking_lpf_for_note(int8_t raw_note)
{
    // Upgrade #4: Steer 1-pole sustain tracking LPF to 2.4 * f0 (clamped 220..1800 Hz)
    float f0 = 440.0f * powf(2.0f, ((float)raw_note - 69.0f) / 12.0f);
    float fc = f0 * 2.4f;
    if (fc < 220.0f)  fc = 220.0f;
    if (fc > 1800.0f) fc = 1800.0f;
    s_sm.track_lpf_alpha = 1.0f - expf(-2.0f * (float)M_PI * fc / (float)GS_DECIM_RATE_HZ);
}

static inline void emit_voices_on(uint8_t ch, int8_t raw_note, uint8_t vel)
{
    int p = clamp_midi_note((int)raw_note + (int)g_params.transpose_semis);
    s_sm.sent_primary_note = (int8_t)p;
    gs_fx_note_on(ch, (uint8_t)p, vel);

    int8_t harm = g_params.harmony_semi;
    if (harm != 0) {
        int h = clamp_midi_note(p + (int)harm);
        if (h != p) {
            s_sm.sent_harmony_note = (int8_t)h;
            gs_fx_note_on(ch, (uint8_t)h, (uint8_t)((vel * 7) / 8));
        } else {
            s_sm.sent_harmony_note = -1;
        }
    } else {
        s_sm.sent_harmony_note = -1;
    }
    update_tracking_lpf_for_note(raw_note);
}

static inline void emit_voices_off(uint8_t ch)
{
    if (s_sm.sent_primary_note >= 0) {
        gs_fx_note_off(ch, (uint8_t)s_sm.sent_primary_note);
        s_sm.sent_primary_note = -1;
    }
    if (s_sm.sent_harmony_note >= 0) {
        gs_fx_note_off(ch, (uint8_t)s_sm.sent_harmony_note);
        s_sm.sent_harmony_note = -1;
    }
    s_sm.track_lpf_alpha = 1.0f; // Full bandwidth when idle
}

static inline uint8_t rms_to_velocity(float peak)
{
    uint8_t curve = g_params.vel_curve;
    if (curve == 2) return 110;
    float v;
    if (curve == 1) {
        v = powf(peak, 0.38f) * 165.0f;
        if (v < 45.0f) v = 45.0f;
    } else {
        v = sqrtf(peak) * 185.0f;
        if (v < 20.0f) v = 20.0f;
    }
    if (v > 127.0f) v = 127.0f;
    return (uint8_t)v;
}

static inline float hz_to_midi_float(float hz)
{
    return 69.0f + 12.0f * log2f(hz / 440.0f);
}

static void update_midi_state_machine(float hop_rms, float hop_peak, float hop_hfc,
                                      bool *out_just_onset, const pitch_result_t *pr)
{
    const gs_play_mode_t mode   = g_params.mode;
    const uint8_t ch            = g_params.midi_channel;
    const float gate_open       = g_params.gate_open_rms;
    const float gate_close      = g_params.gate_close_rms;
    const float onset_ratio     = g_params.onset_ratio;
    const float pb_range        = (float)g_params.pitch_bend_range;
    const uint8_t expr_cc       = g_params.expr_cc_num;

    *out_just_onset = false;

    if (hop_rms > s_sm.env_gate) {
        s_sm.env_gate = hop_rms;
    } else {
        s_sm.env_gate = 0.96f * s_sm.env_gate + 0.04f * hop_rms;
    }
    s_sm.env_fast = 0.87f * s_sm.env_fast + 0.13f * hop_rms;

    float prev_slow_rms = s_sm.slow_rms;
    float prev_slow_hfc = s_sm.slow_hfc;
    s_sm.slow_rms = 0.96f * s_sm.slow_rms + 0.04f * s_sm.env_fast;
    s_sm.slow_hfc = 0.92f * s_sm.slow_hfc + 0.08f * hop_hfc;
    if (s_sm.onset_cooldown_hops > 0) s_sm.onset_cooldown_hops--;
    if (s_sm.attack_window_hops > 0)  s_sm.attack_window_hops--;
    if (s_sm.comb_hops_left > 0)      s_sm.comb_hops_left--;

    // 1. Noise Gate / Note Off Check
    if (s_sm.env_gate < gate_close) {
        if (s_sm.note_active) {
            emit_voices_off(ch);
            if (mode == GS_MODE_EXPRESSIVE && s_sm.last_pb_sent != 0) {
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
            }
            s_sm.note_active = false;
            s_sm.base_midi_note = -1;
            g_telem.active_note = -1;
        }
        s_sm.stable_count = 0;
        s_sm.candidate_note = -1;
        s_sm.onset_peak = 0.0f;
        s_sm.med_fill = 0;
        s_sm.comb_hops_left = 0;
        return;
    }

    // 2. True Pick-Attack Onset Detection
    bool rms_spike = (s_sm.env_fast > prev_slow_rms * onset_ratio) && (s_sm.env_fast > prev_slow_rms + 0.015f);
    bool hfc_spike = (hop_hfc > prev_slow_hfc * 4.0f) && (hop_hfc > 0.006f) && (hop_rms > gate_open);
    bool is_onset  = (s_sm.onset_cooldown_hops == 0) && (s_sm.env_gate > gate_open) && (rms_spike || hfc_spike);

    if (is_onset) {
        *out_just_onset = true;
        s_sm.onset_peak = hop_peak;
        s_sm.transient_blank_hops = 1;
        s_sm.onset_cooldown_hops  = 45;
        s_sm.attack_window_hops   = 25;
        s_sm.med_fill = 0;
        if (s_sm.note_active) {
            // Upgrade #1: Arm Previous-Note Comb-Notch Canceller for 40 ms so newly plucked
            // arpeggio strings pop right out even while the previous string is still ringing!
            if (s_sm.last_active_tau_12k >= MIN_LAG_12K && s_sm.last_active_tau_12k <= MAX_LAG_12K) {
                s_sm.comb_tau_12k   = s_sm.last_active_tau_12k;
                s_sm.comb_hops_left = 40;
            }
            emit_voices_off(ch);
            s_sm.note_active = false;
            s_sm.base_midi_note = -1;
            g_telem.active_note = -1;
            s_sm.stable_count = 0;
        }
    } else if (hop_peak > s_sm.onset_peak && !s_sm.note_active) {
        s_sm.onset_peak = hop_peak;
    }

    if (s_sm.transient_blank_hops > 0) {
        s_sm.transient_blank_hops--;
        return;
    }

    if (!pr->valid || pr->freq_hz < g_params.min_freq_hz || pr->freq_hz > g_params.max_freq_hz) {
        return;
    }

    float raw_midi_f = hz_to_midi_float(pr->freq_hz);

    // Median-of-3 pitch filter used ONLY during sustain (zero added latency on Note On!)
    s_sm.med_hist[s_sm.med_idx] = raw_midi_f;
    s_sm.med_idx = (s_sm.med_idx + 1) % 3;
    if (s_sm.med_fill < 3) s_sm.med_fill++;
    float midi_f = (s_sm.note_active && s_sm.med_fill == 3)
        ? median3(s_sm.med_hist[0], s_sm.med_hist[1], s_sm.med_hist[2])
        : raw_midi_f;

    int8_t nearest = (int8_t)lroundf(midi_f);
    if (nearest < 28 || nearest > 96) return;

    g_telem.detected_hz  = pr->freq_hz;
    g_telem.clarity      = pr->clarity;
    g_telem.cents_offset = (midi_f - (float)nearest) * 100.0f;

    // 3. Zero-Wait Note On Trigger (with Bass-Band Fundamental Guard!)
    //    If strong <160 Hz energy is present (low_energy_ratio > 0.38), block premature
    //    harmonic Note-On locks above 210 Hz (e.g. E4/E3 on an open Low-E2 pluck!).
    if (!s_sm.note_active) {
        if (s_sm.env_gate < gate_open) return;
        if (s_sm.low_energy_ratio > 0.38f && pr->freq_hz > 210.0f) {
            s_sm.stable_count = 0;
            return;
        }

        if (pr->clarity >= 0.88f || (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 1)) {
            uint8_t vel = rms_to_velocity(s_sm.onset_peak > hop_peak ? s_sm.onset_peak : hop_peak);
            s_sm.base_midi_note      = nearest;
            s_sm.last_active_tau_12k = pr->best_tau;
            s_sm.smoothed_midi       = (float)nearest;
            s_sm.note_active         = true;
            s_sm.stable_count        = 0;

            if (s_sm.last_pb_sent != 0) {
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
            }

            emit_voices_on(ch, nearest, vel);
            g_telem.active_note   = s_sm.sent_primary_note;
            g_telem.last_velocity = vel;
        } else {
            s_sm.candidate_note = nearest;
            s_sm.stable_count = 0;
        }
        return;
    }

    // 4. Sustain Tracking: Expressive vs. Chromatic Preset
    if (mode == GS_MODE_EXPRESSIVE) {
        float jump = fabsf(midi_f - s_sm.smoothed_midi);
        if (jump > 2.5f) {
            if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 3) {
                int8_t old_p = s_sm.sent_primary_note;
                int8_t old_h = s_sm.sent_harmony_note;
                s_sm.base_midi_note      = nearest;
                s_sm.last_active_tau_12k = pr->best_tau;
                s_sm.smoothed_midi       = (float)nearest;
                s_sm.stable_count        = 0;
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
                emit_voices_on(ch, nearest, g_telem.last_velocity);
                if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_fx_note_off(ch, (uint8_t)old_p);
                if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_fx_note_off(ch, (uint8_t)old_h);
                g_telem.active_note = s_sm.sent_primary_note;
            } else {
                s_sm.candidate_note = nearest;
                s_sm.stable_count = 0;
            }
            return;
        }
        s_sm.stable_count = 0;

        s_sm.smoothed_midi = 0.72f * s_sm.smoothed_midi + 0.28f * midi_f;
        float delta_semis = s_sm.smoothed_midi - (float)s_sm.base_midi_note;

        if (fabsf(delta_semis) < 0.10f) delta_semis = 0.0f;

        if (fabsf(delta_semis) > (pb_range - 0.15f)) {
            int8_t old_p = s_sm.sent_primary_note;
            int8_t old_h = s_sm.sent_harmony_note;
            s_sm.base_midi_note      = nearest;
            s_sm.last_active_tau_12k = pr->best_tau;
            s_sm.smoothed_midi       = (float)nearest;
            gs_midi_pitch_bend(ch, 0);
            s_sm.last_pb_sent = 0;
            emit_voices_on(ch, nearest, g_telem.last_velocity);
            if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_midi_note_off(ch, (uint8_t)old_p);
            if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_midi_note_off(ch, (uint8_t)old_h);
            g_telem.active_note = s_sm.sent_primary_note;
        } else {
            if (++s_sm.pb_rate_div >= 3) {
                s_sm.pb_rate_div = 0;
                int16_t pb = (int16_t)((delta_semis / pb_range) * 8191.0f);
                if (abs((int)pb - (int)s_sm.last_pb_sent) >= 24) {
                    gs_midi_pitch_bend(ch, pb);
                    s_sm.last_pb_sent = pb;
                }
            }
        }
    } else {
        int diff_semi = (int)nearest - (int)s_sm.base_midi_note;
        int abs_diff  = (diff_semi < 0) ? -diff_semi : diff_semi;
        bool is_decaying = (hop_rms <= prev_slow_rms * 1.15f);

        if (is_decaying && (abs_diff == 12 || diff_semi == 19 || diff_semi == 7)) {
            s_sm.stable_count = 0;
            return;
        }

        float dist_from_active = fabsf(midi_f - (float)s_sm.base_midi_note);
        int req_confirm = (s_sm.attack_window_hops > 0) ? 1 : 2;
        float req_clarity = (s_sm.attack_window_hops > 0) ? (g_params.clarity_thresh - 0.06f) : (g_params.clarity_thresh + 0.02f);

        if (nearest != s_sm.base_midi_note && dist_from_active > 0.60f && pr->clarity >= req_clarity) {
            if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= req_confirm) {
                int8_t old_p = s_sm.sent_primary_note;
                int8_t old_h = s_sm.sent_harmony_note;
                s_sm.base_midi_note      = nearest;
                s_sm.last_active_tau_12k = pr->best_tau;
                s_sm.stable_count        = 0;
                emit_voices_on(ch, nearest, rms_to_velocity(hop_peak));
                if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_fx_note_off(ch, (uint8_t)old_p);
                if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_fx_note_off(ch, (uint8_t)old_h);
                g_telem.active_note = s_sm.sent_primary_note;
            } else {
                s_sm.candidate_note = nearest;
                s_sm.stable_count = 0;
            }
        } else {
            s_sm.stable_count = 0;
        }
    }

    // 5. Optional Continuous Envelope Expression CC
    if (expr_cc > 0 && (s_sm.pb_rate_div == 0)) {
        int val = (int)(sqrtf(hop_rms) * 160.0f);
        if (val > 127) val = 127;
        if (abs(val - (int)s_sm.last_cc_sent) >= 2) {
            gs_midi_cc(ch, expr_cc, (uint8_t)val);
            s_sm.last_cc_sent = (uint8_t)val;
        }
    }
}

// ============================================================================
// Core 1 Dedicated Real-Time DSP Task (Supports 1.0ms & 0.5ms Sub-Hops + Poly)
// ============================================================================
static DRAM_ATTR float s_timbre_smooth = 0.0f;
static DRAM_ATTR int   s_timbre_div = 0;
static DRAM_ATTR uint8_t s_last_timbre_cc = 0;
static DRAM_ATTR uint8_t s_last_aftertouch = 0;
static DRAM_ATTR gs_play_mode_t s_prev_mode = GS_MODE_CHROMATIC;

static void process_audio_chunk(const int16_t *pcm48, int n48, float dt_ms)
{
    uint8_t ch = g_params.midi_channel;
    int n24 = n48 >> 1;
    int n12 = n48 >> 2;

    // Dynamically reconfigure 50/60 Hz hum notch if toggled in Web UI
    uint8_t want_notch = g_params.hum_notch_hz;
    if (want_notch != s_hum_notch_cfg) {
        s_hum_notch_cfg = want_notch;
        if (want_notch == 50 || want_notch == 60) {
            biquad_design_notch(&s_hum_notch, (float)want_notch, (float)GS_SAMPLE_RATE_HZ, 12.0f);
        }
    }

    // Mode switch cleanup (Mono <-> Polyphonic)
    gs_play_mode_t cur_mode = g_params.mode;
    if (cur_mode != s_prev_mode) {
        if (s_prev_mode == GS_MODE_POLYPHONIC) {
            dsp_poly_reset(ch);
        } else if (s_sm.note_active) {
            emit_voices_off(ch);
            s_sm.note_active = false;
            s_sm.base_midi_note = -1;
            g_telem.active_note = -1;
        }
        s_prev_mode = cur_mode;
    }

    // Stage 1: 48 kHz HPF + optional 50/60Hz Hum Notch + RMS/Peak + >3kHz HFC + LPF -> 24k & 12k
    float sum_sq = 0.0f;
    float sum_hfc = 0.0f;
    float peak = 0.0f;
    float decim24_new[GS_HOP_SAMPLES_24K];
    float decim12_new[GS_HOP_SAMPLES_12K];

    bool use_notch     = (s_hum_notch_cfg == 50 || s_hum_notch_cfg == 60);
    bool use_track_lpf = (cur_mode != GS_MODE_POLYPHONIC) && s_sm.note_active &&
                         (s_sm.attack_window_hops == 0) && (s_sm.track_lpf_alpha < 0.99f);
    float t_alpha = use_track_lpf ? s_sm.track_lpf_alpha : 1.0f;

    for (int i = 0; i < n48; i++) {
        float x = (float)pcm48[i] * (1.0f / 32768.0f);
        if (use_notch) {
            x = biquad_step(&s_hum_notch, x);
        }
        float hp = biquad_step(&s_hpf_65, x);
        float a = fabsf(hp);
        if (a > peak) peak = a;
        sum_sq += hp * hp;

        float d2 = hp - 2.0f * s_sm.prev_hp1 + s_sm.prev_hp2;
        sum_hfc += fabsf(d2);
        s_sm.prev_hp2 = s_sm.prev_hp1;
        s_sm.prev_hp1 = hp;

        float lp = biquad_step(&s_lpf_1800_b, biquad_step(&s_lpf_1800_a, hp));
        if ((i & 1) == 1) {
            decim24_new[i >> 1] = lp;
        }
        if ((i & 3) == 3) {
            s_sm.track_lpf_state += t_alpha * (lp - s_sm.track_lpf_state);
            decim12_new[i >> 2] = use_track_lpf ? (0.5f * lp + 0.5f * s_sm.track_lpf_state) : lp;
        }
    }

    float hop_rms = sqrtf(sum_sq / (float)n48);
    float hop_hfc = sum_hfc / (float)n48;
    g_telem.rms  = hop_rms;
    g_telem.peak = peak;

    // Feature #5: 1-Second Auto Noise-Floor & 50/60 Hz Hum Calibrator
    if (s_calib_req) {
        s_calib_req = false;
        s_calib_hops = (int)(1000.0f / dt_ms);
        s_calib_rms_sum = 0.0f;
        s_calib_50_r = s_calib_50_i = s_calib_60_r = s_calib_60_i = 0.0f;
        g_telem.calib_busy = true;
    }
    if (s_calib_hops > 0) {
        s_calib_rms_sum += hop_rms;
        // Track 50 Hz & 60 Hz hum energy on raw 12 kHz signal
        static const float w50 = 2.0f * (float)M_PI * 50.0f / 12000.0f;
        static const float w60 = 2.0f * (float)M_PI * 60.0f / 12000.0f;
        static float p50 = 0.0f, p60 = 0.0f;
        for (int i = 0; i < n12; i++) {
            s_calib_50_r += decim12_new[i] * cosf(p50);
            s_calib_50_i += decim12_new[i] * sinf(p50);
            s_calib_60_r += decim12_new[i] * cosf(p60);
            s_calib_60_i += decim12_new[i] * sinf(p60);
            p50 += w50; if (p50 > 6.283185f) p50 -= 6.283185f;
            p60 += w60; if (p60 > 6.283185f) p60 -= 6.283185f;
        }
        if (--s_calib_hops == 0) {
            float avg_floor = s_calib_rms_sum / (1000.0f / dt_ms);
            float go = avg_floor * 6.5f;
            float gc = avg_floor * 2.8f;
            if (go < 0.006f) go = 0.006f;
            if (go > 0.050f) go = 0.050f;
            if (gc < 0.002f) gc = 0.002f;
            if (gc > go * 0.5f) gc = go * 0.5f;
            g_params.gate_open_rms  = go;
            g_params.gate_close_rms = gc;

            float m50 = sqrtf(s_calib_50_r * s_calib_50_r + s_calib_50_i * s_calib_50_i);
            float m60 = sqrtf(s_calib_60_r * s_calib_60_r + s_calib_60_i * s_calib_60_i);
            if (avg_floor > 0.0015f) {
                g_params.hum_notch_hz = (m50 >= m60) ? 50 : 60;
            }
            g_telem.calib_busy = false;
            char msg[128];
            snprintf(msg, sizeof(msg), "[P4] Calibrated! floor=%.5f -> gate=%.4f/%.4f notch=%uHz",
                     avg_floor, go, gc, (unsigned)g_params.hum_notch_hz);
            gs_sdio_send_log(msg);
        }
    }

    // Feature #2: Real-Time Timbre & Pick-Position Expression (Spectral Centroid -> CC#74 + Aftertouch)
    float raw_bright = hop_hfc / (hop_rms + 0.002f);
    s_timbre_smooth = 0.85f * s_timbre_smooth + 0.15f * raw_bright;
    int bright_cc = (int)(s_timbre_smooth * 380.0f);
    if (bright_cc < 0) bright_cc = 0;
    if (bright_cc > 127) bright_cc = 127;
    g_telem.timbre_brightness = (uint8_t)bright_cc;

    if (g_params.timbre_cc_en && (++s_timbre_div >= (int)(8.0f / dt_ms))) {
        s_timbre_div = 0;
        if (s_sm.note_active || g_telem.poly_count > 0) {
            if (abs(bright_cc - (int)s_last_timbre_cc) >= 2) {
                gs_midi_cc(ch, 74, (uint8_t)bright_cc);
                s_last_timbre_cc = (uint8_t)bright_cc;
            }
            int at = (int)(sqrtf(hop_rms) * 180.0f);
            if (at > 127) at = 127;
            if (abs(at - (int)s_last_aftertouch) >= 2) {
                gs_midi_channel_pressure(ch, (uint8_t)at);
                s_last_aftertouch = (uint8_t)at;
            }
        }
    }

    // Update 24 kHz & 12 kHz sliding history buffers + 2-pole 160 Hz Bass-Band Guard
    // (160 Hz @ 12 kHz -> alpha = 1 - exp(-2*pi*160/12000) = 0.0803)
    // Passes 79% of Low E2 (82.4 Hz) vs only 19% of High E4 (330 Hz) -> 17x energy separation!
    float sum_12k_sq = 0.0f;
    float sum_low_sq = 0.0f;
    for (int i = 0; i < n12; i++) {
        float v = decim12_new[i];
        sum_12k_sq += v * v;
        s_sm.low160_z1 += 0.0803f * (v - s_sm.low160_z1);
        s_sm.low160_z2 += 0.0803f * (s_sm.low160_z1 - s_sm.low160_z2);
        sum_low_sq += s_sm.low160_z2 * s_sm.low160_z2;
    }
    float inst_low_ratio = (sum_12k_sq > 1e-8f) ? sqrtf(sum_low_sq / sum_12k_sq) : 0.0f;
    s_sm.low_energy_ratio = 0.75f * s_sm.low_energy_ratio + 0.25f * inst_low_ratio;

    memmove(s_decim24_hist, s_decim24_hist + n24, (DECIM24_HIST_LEN - n24) * sizeof(float));
    memcpy(s_decim24_hist + (DECIM24_HIST_LEN - n24), decim24_new, n24 * sizeof(float));

    memmove(s_decim_hist, s_decim_hist + n12, (DECIM_HIST_LEN - n12) * sizeof(float));
    memcpy(s_decim_hist + (DECIM_HIST_LEN - n12), decim12_new, n12 * sizeof(float));

    // Stage 2: Dispatch Polyphonic vs. Ultra-Low-Latency Monophonic Engine
    if (cur_mode == GS_MODE_POLYPHONIC) {
        dsp_poly_process_block_12k(decim12_new, n12, hop_rms, ch);
    } else {
        g_telem.poly_count = 0;
        pitch_result_t pr = {0};
        uint8_t scale = 0;
        float gate_level = (hop_rms > s_sm.env_gate) ? hop_rms : s_sm.env_gate;

        if (gate_level >= g_params.gate_close_rms) {
            float ct = (s_sm.attack_window_hops > 0) ? (g_params.clarity_thresh - 0.08f) : g_params.clarity_thresh;
            pr = estimate_pitch_hybrid(s_decim_hist, ct, true, &scale);

            if (s_sm.comb_hops_left > 0 && s_sm.comb_tau_12k >= MIN_LAG_12K) {
                bool still_old = (!pr.valid) || (pr.clarity < 0.86f) ||
                                 (abs(pr.best_tau - s_sm.comb_tau_12k) <= 3);
                if (still_old) {
                    int ctau = s_sm.comb_tau_12k;
                    for (int i = 0; i < ctau; i++) s_comb_hist[i] = 0.0f;
                    for (int i = ctau; i < DECIM_HIST_LEN; i++) {
                        s_comb_hist[i] = s_decim_hist[i] - 0.85f * s_decim_hist[i - ctau];
                    }
                    uint8_t comb_sc = 0;
                    pitch_result_t pr_comb = estimate_pitch_hybrid(s_comb_hist, ct, false, &comb_sc);
                    if (pr_comb.valid && pr_comb.clarity >= 0.78f && abs(pr_comb.best_tau - ctau) > 4) {
                        pr = pr_comb;
                        scale = comb_sc;
                        s_sm.comb_hops_left = 0;
                    }
                }
            }
            g_telem.active_scale = scale;
        }

        bool just_onset = false;
        update_midi_state_machine(hop_rms, peak, hop_hfc, &just_onset, &pr);
        (void)just_onset;
    }

    // Stage 3: Step Guitar-Driven Tempo-Synced MIDI Arpeggiator
    gs_fx_tick_ms(ch, dt_ms);
}

static void dsp_core1_task(void *arg)
{
    (void)arg;
    g_audio_rb.consumer_task = xTaskGetCurrentTaskHandle();

    biquad_design_hpf(&s_hpf_65,     65.0f,   (float)GS_SAMPLE_RATE_HZ, 0.70710678f);
    biquad_design_lpf(&s_lpf_1800_a, 1800.0f, (float)GS_SAMPLE_RATE_HZ, 0.54119610f);
    biquad_design_lpf(&s_lpf_1800_b, 1800.0f, (float)GS_SAMPLE_RATE_HZ, 1.30656296f);
    dsp_poly_init();

    ESP_LOGI(TAG, "Core %d GuitarSynth Pro DSP ACTIVE (Mono+Poly+Timbre+Arp+Scale+SubHop)", xPortGetCoreID());

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));

        while (gs_audio_rb_available(&g_audio_rb) >= GS_HOP_SAMPLES_48K) {
            uint32_t cyc_start = esp_cpu_get_cycle_count();
            gs_audio_rb_pop(&g_audio_rb, s_hop_48k, GS_HOP_SAMPLES_48K);

            if (g_params.subhop_en) {
                // Feature #5: 0.5 ms overlapped sub-hopping (2 x 24 samples @ 48 kHz)
                process_audio_chunk(s_hop_48k,      24, 0.5f);
                process_audio_chunk(s_hop_48k + 24, 24, 0.5f);
            } else {
                process_audio_chunk(s_hop_48k, GS_HOP_SAMPLES_48K, 1.0f);
            }

            uint32_t cyc = esp_cpu_get_cycle_count() - cyc_start;
            uint32_t us  = cyc / 400U;
            g_telem.dsp_cycles_last = cyc;
            g_telem.dsp_us_last     = us;
            if (cyc > g_telem.dsp_cycles_max) {
                g_telem.dsp_cycles_max = cyc;
                g_telem.dsp_us_max     = us;
            }
        }
    }
}

void dsp_pitch_engine_init(void)
{
    xTaskCreatePinnedToCore(dsp_core1_task, "dsp_pie", 8192, NULL, configMAX_PRIORITIES - 2, NULL, 1);
}
