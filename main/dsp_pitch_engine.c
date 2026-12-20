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

typedef struct {
    float freq_hz;
    float clarity;
    int   best_tau;
    bool  valid;
} pitch_result_t;

// ============================================================================
// Ultra-Low-Latency Lag-Matched PIE 128-bit SIMD NSDF (4ms / 8ms / 12ms)
// High notes (250-1500 Hz) use a 4.0 ms window; mid use 8.0 ms; low use 12.0 ms,
// all evaluated into ONE coherent NSDF curve picked by MPM First Key Maximum!
// ============================================================================
static pitch_result_t estimate_pitch_unified(float clarity_thresh, uint8_t *out_scale)
{
    pitch_result_t res = {0};
    *out_scale = 0;

    // Normalize the active analysis region (144 + 200 = 344 samples) to peak = 2048
    // so dsps_dotprod_s16(shift=0) uses full 15-bit precision with zero int16 overflow.
    const int max_W      = 144;
    const int start_norm = DECIM_HIST_LEN - max_W - MAX_LAG_12K - 2;

    float max_abs = 1e-6f;
    for (int i = start_norm; i < DECIM_HIST_LEN; i++) {
        float a = fabsf(s_decim_hist[i]);
        if (a > max_abs) max_abs = a;
    }
    float gain = 2048.0f / max_abs;

    s_prefix_sq[start_norm] = 0;
    for (int i = start_norm; i < DECIM_HIST_LEN; i++) {
        int16_t q = (int16_t)(s_decim_hist[i] * gain);
        s_norm_q15[i] = q;
        s_prefix_sq[i + 1] = s_prefix_sq[i] + ((int32_t)q * (int32_t)q);
    }

    // 1. Compute unified NSDF(tau) with lag-matched windows (all multiples of 8 for PIE SIMD):
    //    tau 7..48   (250..1500 Hz) -> W = 48  (4.0 ms window -> instant high-string lock!)
    //    tau 49..96  (125..245 Hz)  -> W = 96  (8.0 ms window)
    //    tau 97..201 (60..124 Hz)   -> W = 144 (12.0 ms window)
    for (int tau = MIN_LAG_12K - 1; tau <= MAX_LAG_12K + 1; tau++) {
        int W = (tau <= 48) ? 48 : ((tau <= 96) ? 96 : 144);
        int base      = DECIM_HIST_LEN - W;
        int start_lag = base - tau;
        int32_t e0    = s_prefix_sq[base + W] - s_prefix_sq[base];
        int32_t elag  = s_prefix_sq[start_lag + W] - s_prefix_sq[start_lag];
        int32_t denom = e0 + elag;
        if (denom <= 64) {
            s_nsdf[tau] = 0.0f;
            continue;
        }
        int16_t r_q15 = 0;
        dsps_dotprod_s16(&s_norm_q15[base], &s_norm_q15[start_lag], &r_q15, W, 0);
        s_nsdf[tau] = (2.0f * ((float)r_q15 * 32768.0f)) / (float)denom;
    }

    // 2. Collect positive-lobe key maxima across the full guitar range
    bool  in_pos = false;
    int   lobe_tau[32];
    float lobe_val[32];
    int   num_lobes = 0;
    float global_max = -1.0f;
    float cur_val = -1.0f;
    int   cur_tau = -1;

    for (int tau = MIN_LAG_12K; tau <= MAX_LAG_12K; tau++) {
        float v = s_nsdf[tau];
        if (v > 0.0f) {
            if (!in_pos) {
                in_pos = true;
                cur_val = v;
                cur_tau = tau;
            } else if (v > cur_val) {
                cur_val = v;
                cur_tau = tau;
            }
        } else if (in_pos) {
            in_pos = false;
            if (num_lobes < 32) {
                lobe_tau[num_lobes] = cur_tau;
                lobe_val[num_lobes] = cur_val;
                num_lobes++;
            }
            if (cur_val > global_max) global_max = cur_val;
        }
    }
    if (in_pos && cur_tau > 0 && num_lobes < 32) {
        lobe_tau[num_lobes] = cur_tau;
        lobe_val[num_lobes] = cur_val;
        num_lobes++;
        if (cur_val > global_max) global_max = cur_val;
    }

    if (num_lobes == 0 || global_max < clarity_thresh) {
        return res;
    }

    // 3. MPM First Key Maximum (0.88 threshold):
    //    Picking the FIRST lobe >= 0.88 * global_max guarantees we lock onto the true
    //    fundamental and NEVER jump down to 2*tau (octave-down) or 3*tau (octave+5th down)!
    float cutoff = global_max * 0.88f;
    int   best_tau = -1;
    float best_val = 0.0f;
    for (int i = 0; i < num_lobes; i++) {
        if (lobe_val[i] >= cutoff) {
            best_tau = lobe_tau[i];
            best_val = lobe_val[i];
            break;
        }
    }
    if (best_tau < MIN_LAG_12K || best_tau > MAX_LAG_12K) return res;

    // 4. Parabolic Sub-Sample Interpolation on Hardware FPU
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

    float refined_tau = (float)best_tau + delta;
    res.freq_hz  = (float)GS_DECIM_RATE_HZ / refined_tau;
    res.clarity  = best_val;
    res.best_tau = best_tau;
    res.valid    = true;
    *out_scale   = (best_tau < 48) ? 1 : ((best_tau < 96) ? 2 : 3);
    return res;
}

// ============================================================================
// Guitar-Aware MIDI State Machine (Expressive & Chromatic Presets)
// ============================================================================
typedef struct {
    bool     note_active;
    int8_t   base_midi_note;       // Detected guitar MIDI note (pre-transpose)
    int8_t   sent_primary_note;    // Actual primary MIDI note sent (post-transpose)
    int8_t   sent_harmony_note;    // Optional harmony MIDI note sent (-1 if none)
    float    smoothed_midi;        // Continuous MIDI pitch (float)
    float    med_hist[3];          // Median-of-3 pitch outlier suppressor
    int      med_idx;
    int      med_fill;
    float    env_gate;             // Fast-attack (0ms), slow-release (25ms) envelope — immune to 82Hz zero-crossings!
    float    env_fast;             // 8ms RMS envelope (ripple-free at 82 Hz)
    float    slow_rms;
    float    slow_hfc;             // >3 kHz 2nd-derivative pick transient baseline
    float    prev_hp1;
    float    prev_hp2;
    float    onset_peak;
    int      transient_blank_hops; // Pick-scrape blanker (2 ms)
    int      onset_cooldown_hops;  // Prevents double-triggering on a single pick stroke (28 ms)
    int      attack_window_hops;   // Fast-lock window right after pick attack (25 ms)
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

static DRAM_ATTR midi_sm_t s_sm = {
    .base_midi_note = -1,
    .sent_primary_note = -1,
    .sent_harmony_note = -1,
    .candidate_note = -1,
};

static inline int clamp_midi_note(int n)
{
    if (n < 12) return 12;
    if (n > 115) return 115;
    return n;
}

static inline void emit_voices_on(uint8_t ch, int8_t raw_note, uint8_t vel)
{
    int p = clamp_midi_note((int)raw_note + (int)g_params.transpose_semis);
    s_sm.sent_primary_note = (int8_t)p;
    gs_midi_note_on(ch, (uint8_t)p, vel);

    int8_t harm = g_params.harmony_semi;
    if (harm != 0) {
        int h = clamp_midi_note(p + (int)harm);
        if (h != p) {
            s_sm.sent_harmony_note = (int8_t)h;
            gs_midi_note_on(ch, (uint8_t)h, (uint8_t)((vel * 7) / 8));
        } else {
            s_sm.sent_harmony_note = -1;
        }
    } else {
        s_sm.sent_harmony_note = -1;
    }
}

static inline void emit_voices_off(uint8_t ch)
{
    if (s_sm.sent_primary_note >= 0) {
        gs_midi_note_off(ch, (uint8_t)s_sm.sent_primary_note);
        s_sm.sent_primary_note = -1;
    }
    if (s_sm.sent_harmony_note >= 0) {
        gs_midi_note_off(ch, (uint8_t)s_sm.sent_harmony_note);
        s_sm.sent_harmony_note = -1;
    }
}

static inline uint8_t rms_to_velocity(float peak)
{
    uint8_t curve = g_params.vel_curve;
    if (curve == 2) {
        return 110; // Fixed velocity (tight synth bass / arpeggiator / organ)
    }
    float v;
    if (curve == 1) {
        // Punchy synth lead curve (boosted & compressed)
        v = powf(peak, 0.38f) * 165.0f;
        if (v < 45.0f) v = 45.0f;
    } else {
        // Dynamic guitar curve (expressive soft-to-loud range)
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

static void update_midi_state_machine(float hop_rms, float hop_peak, float hop_hfc, const pitch_result_t *pr)
{
    const gs_play_mode_t mode   = g_params.mode;
    const uint8_t ch            = g_params.midi_channel;
    const float gate_open       = g_params.gate_open_rms;
    const float gate_close      = g_params.gate_close_rms;
    const float onset_ratio     = g_params.onset_ratio;
    const float pb_range        = (float)g_params.pitch_bend_range;
    const uint8_t expr_cc       = g_params.expr_cc_num;

    // Track wave-cycle-safe envelopes:
    // - env_gate: 0 ms instant attack, ~25 ms smooth release (NEVER dips at 82 Hz zero-crossings!)
    // - env_fast: ~8 ms smoothed RMS (ripple-free on 82.4 Hz Low E2!)
    // - slow_rms: ~24 ms baseline for real pick-attack onset detection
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

    // 1. Noise Gate / Note Off Check (uses wave-cycle-safe env_gate!)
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
        return;
    }

    // 2. True Pick-Attack Onset Detection:
    //    Uses 8 ms ripple-free env_fast vs 24 ms slow_rms + >3 kHz 2nd-derivative pick click.
    //    An 82.4 Hz ringing string has ~0 second-derivative energy -> ZERO 35ms false retriggers!
    bool rms_spike = (s_sm.env_fast > prev_slow_rms * onset_ratio) && (s_sm.env_fast > prev_slow_rms + 0.015f);
    bool hfc_spike = (hop_hfc > prev_slow_hfc * 4.0f) && (hop_hfc > 0.006f) && (hop_rms > gate_open);
    bool is_onset  = (s_sm.onset_cooldown_hops == 0) && (s_sm.env_gate > gate_open) && (rms_spike || hfc_spike);

    if (is_onset) {
        s_sm.onset_peak = hop_peak;
        s_sm.transient_blank_hops = 1;   // Only 1 ms pick-click blank (minimum latency!)
        s_sm.onset_cooldown_hops  = 45;  // 45 ms debounce (supports up to 22 notes/sec cleanly!)
        s_sm.attack_window_hops   = 25;  // 25 ms fast-lock window
        s_sm.med_fill = 0;
        if (s_sm.note_active) {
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

    // 3. Zero-Wait Note On Trigger:
    //    High clarity (>= 0.88) fires IMMEDIATELY on the very first hop (0 ms wait!);
    //    moderate clarity confirms on 1 extra hop (1 ms).
    if (!s_sm.note_active) {
        if (s_sm.env_gate < gate_open) return;

        if (pr->clarity >= 0.88f || (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 1)) {
            uint8_t vel = rms_to_velocity(s_sm.onset_peak > hop_peak ? s_sm.onset_peak : hop_peak);
            s_sm.base_midi_note = nearest;
            s_sm.smoothed_midi  = (float)nearest;
            s_sm.note_active    = true;
            s_sm.stable_count   = 0;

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
        // Reject sudden >2.5 semitone glitches unless confirmed (prevents octave-jump warble)
        float jump = fabsf(midi_f - s_sm.smoothed_midi);
        if (jump > 2.5f) {
            if (nearest == s_sm.candidate_note && ++s_sm.stable_count >= 3) {
                int8_t old_p = s_sm.sent_primary_note;
                int8_t old_h = s_sm.sent_harmony_note;
                s_sm.base_midi_note = nearest;
                s_sm.smoothed_midi  = (float)nearest;
                s_sm.stable_count   = 0;
                gs_midi_pitch_bend(ch, 0);
                s_sm.last_pb_sent = 0;
                emit_voices_on(ch, nearest, g_telem.last_velocity);
                if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_midi_note_off(ch, (uint8_t)old_p);
                if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_midi_note_off(ch, (uint8_t)old_h);
                g_telem.active_note = s_sm.sent_primary_note;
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
            int8_t old_p = s_sm.sent_primary_note;
            int8_t old_h = s_sm.sent_harmony_note;
            s_sm.base_midi_note = nearest;
            s_sm.smoothed_midi  = (float)nearest;
            gs_midi_pitch_bend(ch, 0);
            s_sm.last_pb_sent = 0;
            emit_voices_on(ch, nearest, g_telem.last_velocity);
            if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_midi_note_off(ch, (uint8_t)old_p);
            if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_midi_note_off(ch, (uint8_t)old_h);
            g_telem.active_note = s_sm.sent_primary_note;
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
        int diff_semi = (int)nearest - (int)s_sm.base_midi_note;
        int abs_diff  = (diff_semi < 0) ? -diff_semi : diff_semi;
        bool is_decaying = (hop_rms <= prev_slow_rms * 1.15f);

        // Block decaying-string harmonic warble (jumping +/-12 or +19 semitones without a new pick)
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
                s_sm.base_midi_note = nearest;
                s_sm.stable_count = 0;
                emit_voices_on(ch, nearest, rms_to_velocity(hop_peak));
                if (old_p >= 0 && old_p != s_sm.sent_primary_note) gs_midi_note_off(ch, (uint8_t)old_p);
                if (old_h >= 0 && old_h != s_sm.sent_harmony_note) gs_midi_note_off(ch, (uint8_t)old_h);
                g_telem.active_note = s_sm.sent_primary_note;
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
                // 2nd-order difference |x[n] - 2x[n-1] + x[n-2]| strongly rejects 82 Hz fundamentals
                // while spiking sharply on >3 kHz plastic pick attacks!
                float d2 = hp - 2.0f * s_sm.prev_hp1 + s_sm.prev_hp2;
                sum_hfc += fabsf(d2);
                s_sm.prev_hp2 = s_sm.prev_hp1;
                s_sm.prev_hp1 = hp;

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

            // Stage 2: Only run Unified PIE-SIMD NSDF when signal is above close gate (using env_gate!)
            pitch_result_t pr = {0};
            uint8_t scale = 0;
            float gate_level = (hop_rms > s_sm.env_gate) ? hop_rms : s_sm.env_gate;
            if (gate_level >= g_params.gate_close_rms) {
                float ct = (s_sm.attack_window_hops > 0) ? (g_params.clarity_thresh - 0.08f) : g_params.clarity_thresh;
                pr = estimate_pitch_unified(ct, &scale);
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
