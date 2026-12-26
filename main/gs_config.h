#pragma once

#include <stdint.h>
#include <stdbool.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef __cplusplus
extern "C" {
#endif

// ============================================================================
// Audio & Timing Constants
// ============================================================================
#define GS_SAMPLE_RATE_HZ       48000
#define GS_DECIM_FACTOR         4
#define GS_DECIM_RATE_HZ        (GS_SAMPLE_RATE_HZ / GS_DECIM_FACTOR) // 12000 Hz
#define GS_HOP_SAMPLES_48K      48   // 1.0 ms per USB HS ISOC frame (bInterval=4)
#define GS_HOP_SAMPLES_12K      12   // 1.0 ms @ 12 kHz

// Lock-free SPSC audio ring buffer (power of 2, holds 1024 samples = 21.3 ms)
#define GS_AUDIO_RB_SIZE        1024
#define GS_AUDIO_RB_MASK        (GS_AUDIO_RB_SIZE - 1)

// Lock-free SPSC MIDI packet queue (power of 2)
#define GS_MIDI_Q_SIZE          64
#define GS_MIDI_Q_MASK          (GS_MIDI_Q_SIZE - 1)

// ============================================================================
// Playing Mode Presets (Toggleable live via UART, MIDI PC, or Phase 2 Web UI)
// ============================================================================
typedef enum {
    GS_MODE_EXPRESSIVE = 0,  // Smooth Pitch Bend / Vibrato / Legato slides
    GS_MODE_CHROMATIC  = 1,  // Quantized semitones (tight for arps/bass synths)
    GS_MODE_POLYPHONIC = 2,  // 48-note Constant-Q Resonator Bank (play real chords!)
} gs_play_mode_t;

typedef enum {
    GS_CHAN_LEFT  = 0,
    GS_CHAN_RIGHT = 1,
    GS_CHAN_MIX   = 2,
} gs_input_chan_t;

// Tunable real-time parameters (updated atomically / snapshot-read by Core 1)
typedef struct {
    volatile gs_play_mode_t  mode;
    volatile gs_input_chan_t input_chan;
    volatile uint8_t         midi_channel;      // 0..15 (default 0 = Ch 1)
    volatile uint8_t         pitch_bend_range;  // semitones: 2, 12, or 24 (default 2)
    volatile uint8_t         expr_cc_num;       // e.g. 1 (Mod) or 74 (Filter), 0 = off
    volatile int8_t          transpose_semis;   // -24, -12, 0, +12, +24
    volatile int8_t          harmony_semi;      // 0=off, -12, +3, +4, +7, +12
    volatile uint8_t         vel_curve;         // 0=Dynamic, 1=Punchy, 2=Fixed 110
    volatile bool            sustain_hold;      // MIDI CC#64 Sustain Pedal Hold
    volatile bool            timbre_cc_en;      // Spectral Centroid -> CC#74 + Aftertouch
    volatile bool            scale_en;          // Scale Quantizer enable
    volatile uint8_t         scale_root;        // 0..11 (C..B)
    volatile uint8_t         scale_type;        // 0..5
    volatile bool            arp_en;            // Guitar-driven MIDI Arpeggiator
    volatile uint8_t         arp_bpm;           // 60..220 BPM
    volatile uint8_t         arp_pattern;       // 0..11
    volatile uint8_t         arp_octaves;       // 1..2
    volatile uint8_t         arp_div;           // 0=1/8, 1=1/16
    volatile uint8_t         arp_swing;         // 50..75 (%)
    volatile uint8_t         arp_gate_pct;      // 20..100 (%)
    volatile bool            arp_ratchet_en;    // Probability & 1/32 ratchets
    volatile bool            arp_ext_clk_en;    // External USB MIDI Clock sync
    volatile uint8_t         hum_notch_hz;      // 0=Off, 50, 60
    volatile bool            subhop_en;         // 0.5 ms overlapped sub-hop mode
    volatile uint8_t         active_slot;       // 0..7 NVS preset slot
    volatile uint8_t         chord_mode;        // 0=Off, 1..9 One-Note Chord Generator
    volatile uint8_t         chord_voicing;     // 0=Close, 1=1stInv, 2=2ndInv, 3=Drop2, 4=Wide
    volatile bool            split_en;          // Fretboard Dual-Zone MIDI Split
    volatile uint8_t         split_note;        // 40..72 (default 50 = D3)
    volatile uint8_t         split_high_ch;     // 0..15 (default 1 = Ch 2)
    volatile uint8_t         looper_bars;       // 1, 2, 4, 8
    volatile uint8_t         looper_track;      // 0..2 active track
    volatile uint8_t         looper_mute_mask;  // bit0..2 mute mask
    volatile bool            hw_pedal_en;       // Hardware footswitch enable
    volatile uint8_t         pickup_type;       // 0=Passive Humbucker, 1=Single-Coil, 2=Active, 3=Piezo
    volatile bool            mpe_en;            // MIDI Polyphonic Expression (Ch 2..7)
    volatile bool            seq_en;            // Custom 16-Step Sequencer
    volatile uint16_t        seq_gate_mask;     // 16-bit step active mask
    volatile uint16_t        seq_accent_mask;   // 16-bit step accent mask
    int8_t                   seq_offsets[16];   // Per-step semitone offset (-12..+12)
    volatile float           gate_open_rms;     // Note-on energy floor (0..1)
    volatile float           gate_close_rms;    // Note-off hysteresis floor (0..1)
    volatile float           onset_ratio;       // Fast/slow RMS ratio for pick retrigger
    volatile float           clarity_thresh;    // NSDF peak clarity threshold (0.70..0.95)
    volatile float           min_freq_hz;       // 60 Hz (Low B1)
    volatile float           max_freq_hz;       // 1400 Hz (High E6)
} gs_params_t;

// Live telemetry written by Core 1 DSP, read by UART / Phase 2 C6 Web UI
typedef struct {
    volatile float    rms;
    volatile float    peak;
    volatile float    detected_hz;
    volatile float    clarity;
    volatile float    cents_offset;
    volatile int8_t   active_note;       // -1 if no note sounding
    volatile uint8_t  last_velocity;
    volatile uint8_t  active_scale;      // 1=fast(5ms), 2=mid(10ms), 3=low(18ms)
    volatile uint32_t dsp_cycles_last;
    volatile uint32_t dsp_cycles_max;
    volatile uint32_t dsp_us_last;
    volatile uint32_t dsp_us_max;
    volatile uint32_t usb_isoc_pkts;
    volatile uint32_t usb_isoc_errors;
    volatile uint32_t audio_overruns;
    volatile uint32_t midi_tx_count;
    volatile int32_t  raw_l_peak;        // Raw 32-bit L peak for bit-alignment check
    volatile int32_t  raw_r_peak;        // Raw 32-bit R peak for bit-alignment check
    volatile bool     nux_streaming;
    volatile bool     midi_mounted;
    volatile bool     calib_busy;
    volatile uint8_t  poly_count;
    volatile uint8_t  poly_notes[6];
    volatile uint8_t  timbre_brightness;
    volatile uint8_t  looper_state;      // 0=IDLE, 1=REC, 2=PLAY, 3=OVERDUB
    volatile uint8_t  ext_clk_bpm;       // 0 if none, else 40..240
    volatile uint16_t looper_events;
    volatile uint8_t  seq_cur_step;      // 0..15 live sequencer step
} gs_telemetry_t;

// ============================================================================
// Lock-Free SPSC Audio Ring Buffer (Core 0 -> Core 1)
// ============================================================================
typedef struct {
    int16_t       buf[GS_AUDIO_RB_SIZE];
    atomic_uint   write_idx;
    atomic_uint   read_idx;
    TaskHandle_t  consumer_task;
} gs_audio_rb_t;

static inline uint32_t gs_audio_rb_available(const gs_audio_rb_t *rb)
{
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_acquire);
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_relaxed);
    return (w - r);
}

static inline uint32_t gs_audio_rb_push(gs_audio_rb_t *rb, const int16_t *samples, uint32_t count)
{
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_acquire);
    uint32_t free_space = GS_AUDIO_RB_SIZE - (w - r);
    if (count > free_space) {
        count = free_space;
    }
    for (uint32_t i = 0; i < count; i++) {
        rb->buf[(w + i) & GS_AUDIO_RB_MASK] = samples[i];
    }
    atomic_store_explicit(&rb->write_idx, w + count, memory_order_release);
    return count;
}

static inline uint32_t gs_audio_rb_pop(gs_audio_rb_t *rb, int16_t *out, uint32_t count)
{
    uint32_t r = atomic_load_explicit(&rb->read_idx, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&rb->write_idx, memory_order_acquire);
    uint32_t avail = w - r;
    if (count > avail) {
        count = avail;
    }
    for (uint32_t i = 0; i < count; i++) {
        out[i] = rb->buf[(r + i) & GS_AUDIO_RB_MASK];
    }
    atomic_store_explicit(&rb->read_idx, r + count, memory_order_release);
    return count;
}

// ============================================================================
// Lock-Free SPSC USB-MIDI Packet Queue (Core 1 -> Core 0)
// ============================================================================
typedef struct {
    uint8_t bytes[4];
} gs_midi_pkt_t;

typedef struct {
    gs_midi_pkt_t buf[GS_MIDI_Q_SIZE];
    atomic_uint   write_idx;
    atomic_uint   read_idx;
    TaskHandle_t  tx_task;
} gs_midi_q_t;

static inline bool gs_midi_q_push(gs_midi_q_t *q, uint8_t b0, uint8_t b1, uint8_t b2, uint8_t b3)
{
    uint32_t w = atomic_load_explicit(&q->write_idx, memory_order_relaxed);
    uint32_t r = atomic_load_explicit(&q->read_idx, memory_order_acquire);
    if ((w - r) >= GS_MIDI_Q_SIZE) {
        return false;
    }
    gs_midi_pkt_t *p = &q->buf[w & GS_MIDI_Q_MASK];
    p->bytes[0] = b0;
    p->bytes[1] = b1;
    p->bytes[2] = b2;
    p->bytes[3] = b3;
    atomic_store_explicit(&q->write_idx, w + 1, memory_order_release);
    if (q->tx_task) {
        xTaskNotifyGive(q->tx_task);
    }
    return true;
}

static inline bool gs_midi_q_pop(gs_midi_q_t *q, gs_midi_pkt_t *out)
{
    uint32_t r = atomic_load_explicit(&q->read_idx, memory_order_relaxed);
    uint32_t w = atomic_load_explicit(&q->write_idx, memory_order_acquire);
    if (r == w) {
        return false;
    }
    *out = q->buf[r & GS_MIDI_Q_MASK];
    atomic_store_explicit(&q->read_idx, r + 1, memory_order_release);
    return true;
}

// Global shared instances (defined in main.c)
extern gs_params_t    g_params;
extern gs_telemetry_t g_telem;
extern gs_audio_rb_t  g_audio_rb;
extern gs_midi_q_t    g_midi_q;

void gs_params_load_preset(gs_play_mode_t mode);
bool gs_params_save_slot(uint8_t slot);
bool gs_params_load_slot(uint8_t slot);
void gs_toggle_sustain_hold(void);
void gs_request_noise_calib(void);

#ifdef __cplusplus
}
#endif
