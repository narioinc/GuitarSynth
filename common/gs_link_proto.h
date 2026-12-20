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
} gs_msg_type_t;

typedef enum {
    GS_CMD_PRESET_EXPR   = 1,
    GS_CMD_PRESET_CHRM   = 2,
    GS_CMD_PLAY_TEST     = 3,
    GS_CMD_RESET_DSP_MAX = 4,
    GS_CMD_SAVE_NVS      = 5,
    GS_CMD_HOLD_TOGGLE   = 6,
} gs_cmd_id_t;

typedef struct __attribute__((packed)) {
    uint8_t  magic0;
    uint8_t  magic1;
    uint8_t  type;
    uint8_t  reserved;
    uint16_t len;
} gs_frame_hdr_t;

typedef struct __attribute__((packed)) {
    uint8_t  mode;             // 0=EXPRESSIVE, 1=CHROMATIC
    uint8_t  input_chan;       // 0=L, 1=R, 2=MIX
    uint8_t  midi_channel;     // 0..15
    uint8_t  pitch_bend_range; // 2, 12, 24
    uint8_t  expr_cc_num;      // 0=off, 1=Mod, 74=Filter
    int8_t   transpose_semis;  // -24, -12, 0, +12, +24
    int8_t   harmony_semi;     // 0=off, -12=SubOct, +7=5th, +12=OctUp, +4=Maj3, +3=Min3
    uint8_t  vel_curve;        // 0=Dynamic, 1=Punchy, 2=Fixed110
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
    uint8_t  flags;            // bit0=nux_streaming, bit1=midi_mounted, bit2=sustain_hold
    uint32_t dsp_us_last;
    uint32_t dsp_us_max;
    uint32_t usb_isoc_pkts;
    uint32_t usb_isoc_errors;
    uint32_t audio_overruns;
    uint32_t midi_tx_count;
    int32_t  raw_l_peak;
    int32_t  raw_r_peak;
    gs_wire_params_t params;
} gs_wire_telem_t;

#ifdef __cplusplus
}
#endif
