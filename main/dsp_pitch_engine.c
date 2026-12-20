#include "dsp_pitch_engine.h"
#include "gs_config.h"
#include "usb_midi_dev.h"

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
#define MAX_LAG_12K         200   // 12000 / 200 = 60 Hz (Low B1)
#define MIN_LAG_12K         8     // 12000 / 8   = 1500 Hz (High F#6)

static DRAM_ATTR __attribute__((aligned(16))) int16_t  s_hop_48k[GS_HOP_SAMPLES_48K];
static DRAM_ATTR __attribute__((aligned(16))) float    s_decim_hist[DECIM_HIST_LEN];
static DRAM_ATTR __attribute__((aligned(16))) int16_t  s_norm_q15[DECIM_HIST_LEN + 16]; // +16 pad for PIE vld.128 lookahead
static DRAM_ATTR __attribute__((aligned(16))) int32_t  s_prefix_sq[DECIM_HIST_LEN + 1];
static DRAM_ATTR __attribute__((aligned(16))) float    s_nsdf[MAX_LAG_12K + 4];

// ============================================================================
// Minimum-Phase Biquad IIR Filters (sub-0.35 ms group delay!)
// ============================================================================
typedef struct {
    float b0, b1, b2, a1, a2;
    float z1, z2;
} biquad_t;

static DRAM_ATTR biquad_t s_hpf_65;
static DRAM_ATTR biquad_t s_lpf_1500_a;
static DRAM_ATTR biquad_t s_lpf_1500_b;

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

// ============================================================================
// PIE 128-bit SIMD NSDF Evaluation (8x int16 MACs/cycle via dsps_dotprod_s16)
// ============================================================================
static inline float compute_nsdf_single_lag(int base, int W, int tau)
{
    int start_lag = base - tau;
    if (start_lag < 0) return -1.0f;

    int32_t e0   = s_prefix_sq[base + W] - s_prefix_sq[base];
    int32_t elag = s_prefix_sq[start_lag + W] - s_prefix_sq[start_lag];
    int32_t denom = e0 + elag;
    if (denom <= 64) return 0.0f;

    int16_t r_q15 = 0;
    // W is always a multiple of 8 -> executes hand-written ESP32-P4 PIE SIMD assembly!
    dsps_dotprod_s16(&s_norm_q15[base], &s_norm_q15[start_lag], &r_q15, W, 0);
    return (2.0f * ((float)r_q15 * 32768.0f)) / (float)denom;
}

typedef struct {
    float freq_hz;
    float clarity;
    int   best_tau;
    bool  valid;
} pitch_result_t;

// Evaluates McLeod Pitch Method (MPM) key-maximum picker over [tau_min..tau_max]
static pitch_result_t run_mpm_scale(int W, int tau_min, int tau_max, float clarity_thresh)
{
    pitch_result_t res = {0};
    int base = DECIM_HIST_LEN - W;
    if (base - tau_max < 0) {
        tau_max = base;
    }

    int32_t e0 = s_prefix_sq[base + W] - s_prefix_sq[base];
    if (e0 <= 128) return res;

    // 1. Compute NSDF(tau) for all lags in [tau_min - 1 .. tau_max + 1]
    int t_lo = (tau_min > 1) ? (tau_min - 1) : 1;
    int t_hi = (tau_max + 1 <= base) ? (tau_max + 1) : base;

    for (int tau = t_lo; tau <= t_hi; tau++) {
        int start_lag = base - tau;
        int32_t elag = s_prefix_sq[start_lag + W] - s_prefix_sq[start_lag];
        int32_t denom = e0 + elag;
        if (denom <= 64) {
            s_nsdf[tau] = 0.0f;
            continue;
        }
        int16_t r_q15 = 0;
        dsps_dotprod_s16(&s_norm_q15[base], &s_norm_q15[start_lag], &r_q15, W, 0);
        s_nsdf[tau] = (2.0f * ((float)r_q15 * 32768.0f)) / (float)denom;
    }

    // 2. MPM Key-Maximum Picking:
    //    Find the global maximum among positive lobes, then pick the FIRST lobe
    //    whose peak is >= 0.88 * global_max (prevents subharmonic / octave-down errors).
    float global_max = -1.0f;
    int   best_k_tau = -1;

    // Track positive-going zero crossings
    bool in_pos = false;
    int  lobe_peaks_tau[16];
    float lobe_peaks_val[16];
    int  num_lobes = 0;

    float cur_peak_val = -1.0f;
    int   cur_peak_tau = -1;

    for (int tau = tau_min; tau <= tau_max; tau++) {
        float v = s_nsdf[tau];
        if (v > 0.0f) {
            if (!in_pos) {
                in_pos = true;
                cur_peak_val = v;
                cur_peak_tau = tau;
            } else if (v > cur_peak_val) {
                cur_peak_val = v;
                cur_peak_tau = tau;
            }
        } else if (in_pos) {
            in_pos = false;
            if (num_lobes < 16) {
                lobe_peaks_tau[num_lobes] = cur_peak_tau;
                lobe_peaks_val[num_lobes] = cur_peak_val;
                num_lobes++;
            }
            if (cur_peak_val > global_max) {
                global_max = cur_peak_val;
            }
        }
    }
    if (in_pos && cur_peak_tau > 0 && num_lobes < 16) {
        lobe_peaks_tau[num_lobes] = cur_peak_tau;
        lobe_peaks_val[num_lobes] = cur_peak_val;
        num_lobes++;
        if (cur_peak_val > global_max) {
            global_max = cur_peak_val;
        }
    }

    if (num_lobes == 0 || global_max < clarity_thresh) {
        return res;
    }

    float cutoff = global_max * 0.88f;
    float chosen_val = 0.0f;
    for (int i = 0; i < num_lobes; i++) {
        if (lobe_peaks_val[i] >= cutoff) {
            best_k_tau = lobe_peaks_tau[i];
            chosen_val = lobe_peaks_val[i];
            break;
        }
    }

    if (best_k_tau <= t_lo || best_k_tau >= t_hi) {
        return res;
    }

    // 3. Parabolic interpolation around best_k_tau on hardware FPU (sub-cent accuracy)
    float ym1 = s_nsdf[best_k_tau - 1];
    float y0  = s_nsdf[best_k_tau];
    float yp1 = s_nsdf[best_k_tau + 1];
    float denom = 2.0f * (2.0f * y0 - ym1 - yp1);
    float delta = 0.0f;
    if (fabsf(denom) > 1e-6f) {
        delta = (yp1 - ym1) / denom;
        if (delta > 0.5f) delta = 0.5f;
        if (delta < -0.5f) delta = -0.5f;
    }

    float refined_tau = (float)best_k_tau + delta;
    res.freq_hz  = (float)GS_DECIM_RATE_HZ / refined_tau;
    res.clarity  = chosen_val;
    res.best_tau = best_k_tau;
    res.valid    = true;
    return res;
}

// ============================================================================
// Multi-Scale Adaptive Pitch Estimator (Fast -> Mid -> Low with Octave Guard)
// ============================================================================
static pitch_result_t estimate_pitch_multiscale(float clarity_thresh, uint8_t *out_scale)
{
    // Normalize decimated history to peak = 2048 so dsps_dotprod_s16(shift=0)
    // uses full 15-bit precision with zero int16 overflow up to W=224!
    float max_abs = 1e-6f;
    for (int i = 0; i < DECIM_HIST_LEN; i++) {
        float a = fabsf(s_decim_hist[i]);
        if (a > max_abs) max_abs = a;
    }
    float gain = 2048.0f / max_abs;
    s_prefix_sq[0] = 0;
    for (int i = 0; i < DECIM_HIST_LEN; i++) {
        int16_t q = (int16_t)(s_decim_hist[i] * gain);
        s_norm_q15[i] = q;
        s_prefix_sq[i + 1] = s_prefix_sq[i] + ((int32_t)q * (int32_t)q);
    }

    // Scale 1 (Ultra-Fast: W=64 = 5.3 ms, 250..1500 Hz -> high strings B3..E6)
    pitch_result_t r1 = run_mpm_scale(64, 8, 48, clarity_thresh);
    if (r1.valid) {
        // Octave-up guard: check if true fundamental is 2*tau (1 octave lower)
        int dbl_tau = r1.best_tau * 2;
        float n_dbl = compute_nsdf_single_lag(DECIM_HIST_LEN - 96, 96, dbl_tau);
        if (n_dbl < r1.clarity * 0.90f) {
            *out_scale = 1;
            return r1;
        }
    }

    // Scale 2 (Mid: W=128 = 10.6 ms, 125..375 Hz -> mid strings D3..B3)
    pitch_result_t r2 = run_mpm_scale(128, 32, 96, clarity_thresh);
    if (r2.valid) {
        int dbl_tau = r2.best_tau * 2;
        if (dbl_tau <= MAX_LAG_12K) {
            float n_dbl = compute_nsdf_single_lag(DECIM_HIST_LEN - 192, 192, dbl_tau);
            if (n_dbl < r2.clarity * 0.90f) {
                *out_scale = 2;
                return r2;
            }
        } else {
            *out_scale = 2;
            return r2;
        }
    }

    // Scale 3 (Low: W=224 = 18.6 ms, 60..190 Hz -> Low E2, Drop-D, 7-string B1)
    pitch_result_t r3 = run_mpm_scale(224, 62, MAX_LAG_12K, clarity_thresh * 0.96f);
    if (r3.valid) {
        *out_scale = 3;
        return r3;
    }

    *out_scale = 0;
    pitch_result_t empty = {0};
    return empty;
}

// ============================================================================
// Guitar-Aware MIDI State Machine (Expressive & Chromatic Presets)
// ============================================================================
typedef struct {
    bool     note_active;
    int8_t   base_midi_note;       // Note sent in Note On
    float    smoothed_midi;        // Continuous MIDI pitch (float)
    float    med_hist[3];          // Median-of-3 pitch outlier suppressor
    int      med_idx;
    int      med_fill;
    float    slow_rms;
    float    slow_hfc;             // High-Frequency Content (>2 kHz) slow baseline for pick detection
    float    prev_hp_sample;
    float    onset_peak;
    int      transient_blank_hops; // Pick-scrape blanker (2 ms)
    int      onset_cooldown_hops;  // Prevents double-triggering on a single pick stroke (18 ms)
    int      stable_count;
    int8_t   candidate_note;
    int      pb_rate_div;
    int16_t  last_pb_sent;
    uint8_t  last_cc_sent;
} midi_sm_t;

static inline float median3(float a, float b, float c)
{
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    if (a > b) { float t = a; a = b; b = t; }
    return b;
}

static DRAM_ATTR midi_sm_t s_sm = { .base_midi_note = -1, .candidate_note = -1 };

static inline uint8_t rms_to_velocity(float peak)
{
    // Expressive log-ish velocity curve for dry electric guitar pickup
    float v = sqrtf(peak) * 185.0f;
    if (v < 18.0f) v = 18.0f;
    if (v > 127.0f) v = 127.0f;
    return (uint8_t)v;
}

static inline float hz_to_midi_float(float hz)
{
    return 69.0f + 12.0f * log2f(hz / 440.0f);
}

static void update_midi_state_machine(float hop_rms, float hop_peak, float hop_hfc, const pitch_result_t *pr)
{
    const gs_play_mode_t mode   = g_params.mode;
    const uint8_t ch            = g_params.midi_channel;
    const float gate_open       = g_params.gate_open_rms;
    const float gate_close      = g_params.gate_close_rms;
    const float onset_ratio     = g_params.onset_ratio;
    const float pb_range        = (float)g_params.pitch_bend_range;
    const uint8_t expr_cc       = g_params.expr_cc_num;

    // Track slow RMS & High-Frequency Content (~10 ms) for ultra-fast pick-attack detection
    float prev_slow_rms = s_sm.slow_rms;
    float prev_slow_hfc = s_sm.slow_hfc;
    s_sm.slow_rms = 0.88f * s_sm.slow_rms + 0.12f * hop_rms;
    s_sm.slow_hfc = 0.85f * s_sm.slow_hfc + 0.15f * hop_hfc;
    if (s_sm.onset_cooldown_hops > 0) s_sm.onset_cooldown_hops--;

    // 1. Noise Gate / Note Off Check
    if (hop_rms < gate_close) {
        if (s_sm.note_active) {
            gs_midi_note_off(ch, (uint8_t)s_sm.base_midi_note);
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
        return;
    }

    // 2. Dual-Feature Pick Attack / Onset Detection (< 1 ms):
    //    Fires on EITHER an amplitude jump OR a high-frequency pick transient (works on fast alternate picking!)
    bool rms_spike = (hop_rms > prev_slow_rms * onset_ratio) && (hop_rms > prev_slow_rms + 0.008f);
    bool hfc_spike = (hop_hfc > prev_slow_hfc * 2.3f) && (hop_hfc > 0.004f);
    bool is_onset  = (s_sm.onset_cooldown_hops == 0) && (hop_rms > gate_open) && (rms_spike || hfc_spike);

    if (is_onset) {
        s_sm.onset_peak = hop_peak;
        s_sm.transient_blank_hops = 2;   // Skip 2 ms of broadband pick click
        s_sm.onset_cooldown_hops  = 18;  // 18 ms debounce (supports up to 55 notes/sec!)
        s_sm.med_fill = 0;
        if (s_sm.note_active) {
            gs_midi_note_off(ch, (uint8_t)s_sm.base_midi_note);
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

    // Median-of-3 pitch filter: eliminates single-hop octave/harmonic warble
    s_sm.med_hist[s_sm.med_idx] = raw_midi_f;
    s_sm.med_idx = (s_sm.med_idx + 1) % 3;
    if (s_sm.med_fill < 3) s_sm.med_fill++;
    float midi_f = (s_sm.med_fill == 3)
        ? median3(s_sm.med_hist[0], s_sm.med_hist[1], s_sm.med_hist[2])
        : raw_midi_f;

    int8_t nearest = (int8_t)lroundf(midi_f);
    if (nearest < 28 || nearest > 96) return;

    g_telem.detected_hz  = pr->freq_hz;
    g_telem.clarity      = pr->clarity;
    g_telem.cents_offset = (midi_f - (float)nearest) * 100.0f;

    // 3. Note On Trigger
    if (!s_sm.note_active) {
        if (hop_rms < gate_open) return;

        // Require 2 consecutive matching hops (1 ms) to prevent any transient misfire
        if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 1) {
            uint8_t vel = rms_to_velocity(s_sm.onset_peak > hop_peak ? s_sm.onset_peak : hop_peak);
            s_sm.base_midi_note = nearest;
            s_sm.smoothed_midi  = (float)nearest;
            s_sm.note_active    = true;
            s_sm.stable_count   = 0;

            if (s_sm.last_pb_sent != 0) {
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
            }

            gs_midi_note_on(ch, (uint8_t)nearest, vel);
            g_telem.active_note   = nearest;
            g_telem.last_velocity = vel;
        } else {
            s_sm.candidate_note = nearest;
            s_sm.stable_count = 0;
        }
        return;
    }

    // 4. Sustain Tracking: Expressive vs. Chromatic Preset
    if (mode == GS_MODE_EXPRESSIVE) {
        // Reject sudden >2.5 semitone glitches unless confirmed (prevents octave-jump warble)
        float jump = fabsf(midi_f - s_sm.smoothed_midi);
        if (jump > 2.5f) {
            if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 3) {
                // Genuine large jump / slide -> clean legato note switch
                int8_t old_note = s_sm.base_midi_note;
                s_sm.base_midi_note = nearest;
                s_sm.smoothed_midi  = (float)nearest;
                s_sm.stable_count   = 0;
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
                gs_midi_note_on(ch, (uint8_t)nearest, g_telem.last_velocity);
                gs_midi_note_off(ch, (uint8_t)old_note);
                g_telem.active_note = nearest;
            } else {
                s_sm.candidate_note = nearest;
                s_sm.stable_count = 0;
            }
            return;
        }
        s_sm.stable_count = 0;

        // Smooth vibrato/bend tracker (0.72/0.28 eliminates micro-jitter)
        s_sm.smoothed_midi = 0.72f * s_sm.smoothed_midi + 0.28f * midi_f;
        float delta_semis = s_sm.smoothed_midi - (float)s_sm.base_midi_note;

        // 10-cent deadzone around note center keeps fretted notes rock-steady without warble
        if (fabsf(delta_semis) < 0.10f) {
            delta_semis = 0.0f;
        }

        // If bend/slide exceeds pitch-bend range, perform clean legato note handoff
        if (fabsf(delta_semis) > (pb_range - 0.15f)) {
            int8_t old_note = s_sm.base_midi_note;
            s_sm.base_midi_note = nearest;
            s_sm.smoothed_midi  = (float)nearest;
            gs_midi_pitch_bend(ch, 0);
            s_sm.last_pb_sent = 0;
            gs_midi_note_on(ch, (uint8_t)nearest, g_telem.last_velocity);
            gs_midi_note_off(ch, (uint8_t)old_note);
            g_telem.active_note = nearest;
        } else {
            // Emit Pitch Bend every 3 ms (~333 Hz) if changed by > 24 units (~1.5 cents)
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
        // GS_MODE_CHROMATIC: Ultra-fast quantized semitone switching for chromatic scales & arpeggios
        float dist_from_active = fabsf(midi_f - (float)s_sm.base_midi_note);
        if (nearest != s_sm.base_midi_note && dist_from_active > 0.55f) {
            if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 1) {
                int8_t old_note = s_sm.base_midi_note;
                s_sm.base_midi_note = nearest;
                s_sm.stable_count = 0;
                // Legato overlap: Note On new before Note Off old
                gs_midi_note_on(ch, (uint8_t)nearest, rms_to_velocity(hop_peak));
                gs_midi_note_off(ch, (uint8_t)old_note);
                g_telem.active_note = nearest;
            } else {
                s_sm.candidate_note = nearest;
                s_sm.stable_count = 0;
            }
        } else {
            s_sm.stable_count = 0;
        }
    }

    // 5. Optional Continuous Envelope Expression CC (every 4 ms = 250 Hz)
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
// Core 1 Dedicated Real-Time DSP Task (100% Isolated, Zero Jitter)
// ============================================================================
static void dsp_core1_task(void *arg)
{
    (void)arg;
    g_audio_rb.consumer_task = xTaskGetCurrentTaskHandle();

    // Design minimum-phase conditioning filters @ 48 kHz
    biquad_design_hpf(&s_hpf_65,     65.0f,   (float)GS_SAMPLE_RATE_HZ, 0.70710678f);
    biquad_design_lpf(&s_lpf_1500_a, 1500.0f, (float)GS_SAMPLE_RATE_HZ, 0.54119610f); // 4th-order Butterworth stage 1
    biquad_design_lpf(&s_lpf_1500_b, 1500.0f, (float)GS_SAMPLE_RATE_HZ, 1.30656296f); // 4th-order Butterworth stage 2

    ESP_LOGI(TAG, "Core %d PIE-SIMD DSP Engine ACTIVE (48 kHz -> 12 kHz Multi-Scale MPM)", xPortGetCoreID());

    for (;;) {
        // Sleep until Core 0 USB ISOC callback pushes a 1.0 ms (48-sample) hop
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));

        while (gs_audio_rb_available(&g_audio_rb) >= GS_HOP_SAMPLES_48K) {
            uint32_t cyc_start = esp_cpu_get_cycle_count();

            gs_audio_rb_pop(&g_audio_rb, s_hop_48k, GS_HOP_SAMPLES_48K);

            // Stage 1: 48 kHz DC/Hum HPF + RMS/Peak + HFC pick transient + 4th-order LPF + 4x Decimation
            float sum_sq = 0.0f;
            float sum_hfc = 0.0f;
            float peak = 0.0f;
            float decim_new[GS_HOP_SAMPLES_12K];

            for (int i = 0; i < GS_HOP_SAMPLES_48K; i++) {
                float x = (float)s_hop_48k[i] * (1.0f / 32768.0f);
                float hp = biquad_step(&s_hpf_65, x);
                float a = fabsf(hp);
                if (a > peak) peak = a;
                sum_sq += hp * hp;
                sum_hfc += fabsf(hp - s_sm.prev_hp_sample);
                s_sm.prev_hp_sample = hp;

                float lp = biquad_step(&s_lpf_1500_b, biquad_step(&s_lpf_1500_a, hp));
                if ((i & 3) == 3) {
                    decim_new[i >> 2] = lp;
                }
            }

            float hop_rms = sqrtf(sum_sq * (1.0f / (float)GS_HOP_SAMPLES_48K));
            float hop_hfc = sum_hfc * (1.0f / (float)GS_HOP_SAMPLES_48K);
            g_telem.rms  = hop_rms;
            g_telem.peak = peak;

            // Shift decimated history window & append 12 new samples (1.0 ms)
            memmove(s_decim_hist, s_decim_hist + GS_HOP_SAMPLES_12K,
                    (DECIM_HIST_LEN - GS_HOP_SAMPLES_12K) * sizeof(float));
            memcpy(s_decim_hist + (DECIM_HIST_LEN - GS_HOP_SAMPLES_12K),
                   decim_new, GS_HOP_SAMPLES_12K * sizeof(float));

            // Stage 2: Only run PIE-SIMD NSDF when signal is above close gate
            pitch_result_t pr = {0};
            uint8_t scale = 0;
            if (hop_rms >= g_params.gate_close_rms) {
                float ct = s_sm.note_active ? (g_params.clarity_thresh - 0.04f) : g_params.clarity_thresh;
                pr = estimate_pitch_multiscale(ct, &scale);
                g_telem.active_scale = scale;
            }

            // Stage 3: Update Guitar-Aware MIDI State Machine & Emit MIDI Events
            update_midi_state_machine(hop_rms, peak, hop_hfc, &pr);

            // Cycle Profiling @ 400 MHz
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
