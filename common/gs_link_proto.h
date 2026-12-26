#pragma once

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Waveshare ESP32-P4-WIFI6-DEV-KIT onboard 4-bit SDIO interconnect (P4 <-> C6)
#define GS_PIN_SDIO_CLK     18
#define GS_PIN_SDIO_CMD     19
#define GS_PIN_SDIO_D0      14
#define GS_PIN_SDIO_D1      15
#define GS_PIN_SDIO_D2      16
#define GS_PIN_SDIO_D3      17
#define GS_PIN_C6_RESET     54

#define GS_SDIO_BUF_SIZE    1088
#define GS_PROTO_MAGIC0     0xA5
#define GS_PROTO_MAGIC1     0x5A

typedef enum {
    GS_MSG_TELEMETRY  = 0x01, // P4 -> C6: live DSP/USB telemetry + current params
    GS_MSG_SET_PARAMS = 0x02, // C6 -> P4: update DSP/MIDI parameters live
    GS_MSG_CMD        = 0x03, // C6 -> P4: one-shot commands
    GS_MSG_LOG        = 0x04, // P4 -> C6: text log line
    GS_MSG_SLOT_OP    = 0x05, // C6 -> P4: {op: 0=load, 1=save, slot: 0..7}
    GS_MSG_MIDI_BATCH = 0x06, // P4 -> C6: N * 4-byte USB-MIDI packets for BLE/RTP-MIDI
} gs_msg_type_t;

typedef enum {
    GS_CMD_PRESET_EXPR   = 1,
    GS_CMD_PRESET_CHRM   = 2,
    GS_CMD_PLAY_TEST     = 3,
    GS_CMD_RESET_DSP_MAX = 4,
    GS_CMD_SAVE_NVS      = 5,
    GS_CMD_HOLD_TOGGLE   = 6,
    GS_CMD_PRESET_POLY   = 7,
    GS_CMD_CALIB_NOISE   = 8,
    GS_CMD_PANIC         = 9,
    GS_CMD_LOOPER_REC    = 10,
    GS_CMD_LOOPER_DUB    = 11,
    GS_CMD_LOOPER_CLEAR  = 12,
    GS_CMD_LOOPER_UNDO   = 13,
} gs_cmd_id_t;

typedef struct __attribute__((packed)) {
    uint8_t  magic0;
    uint8_t  magic1;
    uint8_t  type;
    uint8_t  reserved;
    uint16_t len;
} gs_frame_hdr_t;

typedef struct __attribute__((packed)) {
    uint8_t  mode;             // 0=EXPRESSIVE, 1=CHROMATIC, 2=POLYPHONIC
    uint8_t  input_chan;       // 0=L, 1=R, 2=MIX
    uint8_t  midi_channel;     // 0..15
    uint8_t  pitch_bend_range; // 2, 12, 24
    uint8_t  expr_cc_num;      // 0=off, 1=Mod, 74=Filter
    int8_t   transpose_semis;  // -24, -12, 0, +12, +24
    int8_t   harmony_semi;     // 0=off, -12, +3, +4, +7, +12
    uint8_t  vel_curve;        // 0=Dynamic, 1=Punchy, 2=Fixed110
    uint8_t  timbre_cc_en;     // 0/1: Spectral Centroid -> CC#74 + Aftertouch
    uint8_t  scale_en;         // 0/1: Scale Quantizer
    uint8_t  scale_root;       // 0..11 (C..B)
    uint8_t  scale_type;       // 0=Major, 1=Minor, 2=MinPent, 3=MajPent, 4=Dorian, 5=Phrygian
    uint8_t  arp_en;           // 0/1: Built-in Tempo-Synced Arpeggiator
    uint8_t  arp_bpm;          // 60..220
    uint8_t  arp_pattern;      // 0..11 (Up, Down, UpDn, Rand, UpDnEx, Conv, Div, Thumb, Order, Pulse, Euclid, Strum)
    uint8_t  arp_octaves;      // 1..2
    uint8_t  arp_div;          // 0=1/8, 1=1/16
    uint8_t  arp_swing;        // 50..75 (%)
    uint8_t  arp_gate_pct;     // 20..100 (%)
    uint8_t  arp_ratchet_en;   // 0/1: Probability & 1/32 Ratchet fills
    uint8_t  arp_ext_clk_en;   // 0/1: External USB MIDI Clock (0xF8) Sync
    uint8_t  hum_notch_hz;     // 0=Off, 50=50Hz, 60=60Hz
    uint8_t  subhop_en;        // 0/1: 0.5 ms overlapped sub-hop mode
    uint8_t  active_slot;      // 0..7 preset slot
    uint8_t  chord_mode;       // 0=Off, 1..9 One-Note Chord Generator
    uint8_t  chord_voicing;    // 0=Close, 1=1stInv, 2=2ndInv, 3=Drop2, 4=Wide
    uint8_t  split_en;         // 0/1: Fretboard Dual-Zone MIDI Split
    uint8_t  split_note;       // 40..72 (default 50 = D3)
    uint8_t  split_high_ch;    // 0..15 (default 1 = Ch 2)
    uint8_t  looper_bars;      // 1, 2, 4, 8
    uint8_t  looper_track;     // 0..2 active looper track (Track 1..3)
    uint8_t  looper_mute_mask; // bit0=T1, bit1=T2, bit2=T3 mute flags
    uint8_t  hw_pedal_en;      // 0/1: Hardware Footswitch (GPIO35)
    uint8_t  pickup_type;      // 0=Passive Humbucker, 1=Passive Single-Coil, 2=Active, 3=Piezo/Acoustic
    uint8_t  mpe_en;           // 0/1: MIDI Polyphonic Expression (Member Ch 2..7)
    uint8_t  seq_en;           // 0/1: Custom 16-Step Guitar-Driven Sequencer
    uint16_t seq_gate_mask;    // 16-bit step active mask
    uint16_t seq_accent_mask;  // 16-bit step accent mask
    int8_t   seq_offsets[16];  // Per-step semitone offset (-12..+12)
    float    gate_open_rms;
    float    gate_close_rms;
    float    onset_ratio;
    float    clarity_thresh;
} gs_wire_params_t;

typedef struct __attribute__((packed)) {
    float    rms;
    float    peak;
    float    detected_hz;
    float    clarity;
    float    cents_offset;
    int8_t   active_note;
    uint8_t  last_velocity;
    uint8_t  active_scale;
    uint8_t  flags;            // bit0=nux, bit1=midi, bit2=hold, bit3=calib_busy
    uint32_t dsp_us_last;
    uint32_t dsp_us_max;
    uint32_t usb_isoc_pkts;
    uint32_t usb_isoc_errors;
    uint32_t audio_overruns;
    uint32_t midi_tx_count;
    int32_t  raw_l_peak;
    int32_t  raw_r_peak;
    uint8_t  poly_count;
    uint8_t  poly_notes[6];
    uint8_t  timbre_brightness; // 0..127 live spectral centroid
    uint8_t  looper_state;      // 0=IDLE, 1=REC, 2=PLAY, 3=OVERDUB
    uint8_t  ext_clk_bpm;       // 0 if no external MIDI clock, else 40..240
    uint16_t looper_events;     // Recorded MIDI note events in looper
    uint8_t  seq_cur_step;      // 0..15 live sequencer playhead step
    gs_wire_params_t params;
} gs_wire_telem_t;

#ifdef __cplusplus
}
#endif
