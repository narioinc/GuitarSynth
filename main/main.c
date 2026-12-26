#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/uart.h"
#include "driver/gpio.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "gs_config.h"
#include "gs_link_proto.h"
#include "usb_midi_dev.h"
#include "uac2_nux_host.h"
#include "dsp_pitch_engine.h"
#include "midi_fx.h"
#include "link_sdio_host.h"
#include "c6_sdio_flasher.h"

static const char *TAG = "guitar_synth";

// Global shared state (internal SRAM)
gs_params_t    g_params = {0};
gs_telemetry_t g_telem  = { .active_note = -1 };
gs_audio_rb_t  g_audio_rb = {0};
gs_midi_q_t    g_midi_q   = {0};

void gs_params_load_preset(gs_play_mode_t mode)
{
    g_params.mode             = mode;
    g_params.midi_channel     = 0;        // MIDI Ch 1
    g_params.min_freq_hz      = 60.0f;    // Low B1 (7-string)
    g_params.max_freq_hz      = 1400.0f;  // High F6
    g_params.input_chan       = GS_CHAN_MIX;
    g_params.transpose_semis  = 0;
    g_params.harmony_semi     = 0;
    g_params.vel_curve        = (mode == GS_MODE_CHROMATIC) ? 1 : 0;
    g_params.sustain_hold     = false;
    g_params.timbre_cc_en     = false;
    g_params.scale_en         = false;
    g_params.scale_root       = 4;        // E
    g_params.scale_type       = 2;        // Minor Pentatonic
    g_params.arp_en           = false;
    g_params.arp_bpm          = 120;
    g_params.arp_pattern      = 0;        // Up
    g_params.arp_octaves      = 1;
    g_params.arp_div          = 1;        // 1/16 note
    g_params.arp_swing        = 50;       // Straight
    g_params.arp_gate_pct     = 75;       // 75% gate
    g_params.arp_ratchet_en   = false;
    g_params.arp_ext_clk_en   = false;
    g_params.hum_notch_hz     = 0;
    g_params.subhop_en        = false;
    g_params.chord_mode       = 0;
    g_params.chord_voicing    = 0;
    g_params.split_en         = false;
    g_params.split_note       = 50;       // D3
    g_params.split_high_ch    = 1;        // MIDI Ch 2
    g_params.looper_bars      = 2;
    g_params.looper_track     = 0;
    g_params.looper_mute_mask = 0;
    g_params.hw_pedal_en      = false;
    g_params.pickup_type      = 2;        // Active Pickup default (EMG 81/60, Fluence)
    g_params.mpe_en           = false;
    g_params.seq_en           = false;
    g_params.seq_gate_mask    = 0xFFFF;
    g_params.seq_accent_mask  = 0x1111;   // Accent beats 1, 5, 9, 13
    {
        static const int8_t k_def_seq[16] = { 0, 0, 12, 0,  7, 0, 12, 0,  5, 0, 12, 0,  7, 10, 12, 7 };
        memcpy(g_params.seq_offsets, k_def_seq, 16);
    }

    if (mode == GS_MODE_EXPRESSIVE) {
        g_params.pitch_bend_range = 2;    // ±2 semitones (matches Surge XT default!)
        g_params.expr_cc_num      = 0;    // Clean pitch-bend/vibrato without unwanted filter wobble
        g_params.gate_open_rms    = 0.008f; // ~35x above 0.00023 idle floor; catches soft high strings!
        g_params.gate_close_rms   = 0.0025f;
        g_params.onset_ratio      = 1.7f;
        g_params.clarity_thresh   = 0.80f;
    } else {
        // GS_MODE_CHROMATIC (tight quantized synths / fast scales / arpeggios)
        g_params.pitch_bend_range = 2;
        g_params.expr_cc_num      = 0;
        g_params.gate_open_rms    = 0.008f;
        g_params.gate_close_rms   = 0.0025f;
        g_params.onset_ratio      = 1.6f;
        g_params.clarity_thresh   = 0.78f;
    }
}

bool gs_params_save_slot(uint8_t slot)
{
    slot &= 0x07;
    nvs_handle_t h;
    if (nvs_open("gs_cfg", NVS_READWRITE, &h) != ESP_OK) return false;
    gs_wire_params_t wp = {
        .mode             = (uint8_t)g_params.mode,
        .input_chan       = (uint8_t)g_params.input_chan,
        .midi_channel     = g_params.midi_channel,
        .pitch_bend_range = g_params.pitch_bend_range,
        .expr_cc_num      = g_params.expr_cc_num,
        .transpose_semis  = g_params.transpose_semis,
        .harmony_semi     = g_params.harmony_semi,
        .vel_curve        = g_params.vel_curve,
        .timbre_cc_en     = g_params.timbre_cc_en ? 1 : 0,
        .scale_en         = g_params.scale_en ? 1 : 0,
        .scale_root       = g_params.scale_root,
        .scale_type       = g_params.scale_type,
        .arp_en           = g_params.arp_en ? 1 : 0,
        .arp_bpm          = g_params.arp_bpm,
        .arp_pattern      = g_params.arp_pattern,
        .arp_octaves      = g_params.arp_octaves,
        .arp_div          = g_params.arp_div,
        .arp_swing        = g_params.arp_swing,
        .arp_gate_pct     = g_params.arp_gate_pct,
        .arp_ratchet_en   = g_params.arp_ratchet_en ? 1 : 0,
        .arp_ext_clk_en   = g_params.arp_ext_clk_en ? 1 : 0,
        .hum_notch_hz     = g_params.hum_notch_hz,
        .subhop_en        = g_params.subhop_en ? 1 : 0,
        .active_slot      = slot,
        .chord_mode       = g_params.chord_mode,
        .chord_voicing    = g_params.chord_voicing,
        .split_en         = g_params.split_en ? 1 : 0,
        .split_note       = g_params.split_note,
        .split_high_ch    = g_params.split_high_ch,
        .looper_bars      = g_params.looper_bars,
        .looper_track     = g_params.looper_track,
        .looper_mute_mask = g_params.looper_mute_mask,
        .hw_pedal_en      = g_params.hw_pedal_en ? 1 : 0,
        .pickup_type      = g_params.pickup_type,
        .mpe_en           = g_params.mpe_en ? 1 : 0,
        .seq_en           = g_params.seq_en ? 1 : 0,
        .seq_gate_mask    = g_params.seq_gate_mask,
        .seq_accent_mask  = g_params.seq_accent_mask,
        .gate_open_rms    = g_params.gate_open_rms,
        .gate_close_rms   = g_params.gate_close_rms,
        .onset_ratio      = g_params.onset_ratio,
        .clarity_thresh   = g_params.clarity_thresh,
    };
    memcpy(wp.seq_offsets, g_params.seq_offsets, 16);
    char key[12];
    snprintf(key, sizeof(key), "slot_%u", (unsigned)slot);
    esp_err_t e1 = nvs_set_blob(h, key, &wp, sizeof(wp));
    nvs_set_u8(h, "last_slot", slot);
    esp_err_t e2 = nvs_commit(h);
    nvs_close(h);
    g_params.active_slot = slot;
    ESP_LOGI(TAG, "Saved Preset Slot %u to NVS (%s)", (unsigned)(slot + 1), esp_err_to_name(e1 == ESP_OK ? e2 : e1));
    return (e1 == ESP_OK && e2 == ESP_OK);
}

bool gs_params_load_slot(uint8_t slot)
{
    slot &= 0x07;
    nvs_handle_t h;
    if (nvs_open("gs_cfg", NVS_READONLY, &h) != ESP_OK) return false;
    char key[12];
    snprintf(key, sizeof(key), "slot_%u", (unsigned)slot);
    gs_wire_params_t wp = {0};
    size_t sz = sizeof(wp);
    esp_err_t err = nvs_get_blob(h, key, &wp, &sz);
    nvs_close(h);
    if (err != ESP_OK || sz != sizeof(wp)) return false;

    g_params.mode             = (wp.mode <= 2) ? (gs_play_mode_t)wp.mode : GS_MODE_CHROMATIC;
    g_params.input_chan       = (wp.input_chan <= 2) ? (gs_input_chan_t)wp.input_chan : GS_CHAN_MIX;
    g_params.midi_channel     = wp.midi_channel & 0x0F;
    g_params.pitch_bend_range = (wp.pitch_bend_range >= 1 && wp.pitch_bend_range <= 24) ? wp.pitch_bend_range : 2;
    g_params.expr_cc_num      = wp.expr_cc_num;
    g_params.transpose_semis  = (wp.transpose_semis >= -24 && wp.transpose_semis <= 24) ? wp.transpose_semis : 0;
    g_params.harmony_semi     = (wp.harmony_semi >= -12 && wp.harmony_semi <= 12) ? wp.harmony_semi : 0;
    g_params.vel_curve        = (wp.vel_curve <= 2) ? wp.vel_curve : 0;
    g_params.timbre_cc_en     = (wp.timbre_cc_en != 0);
    g_params.scale_en         = (wp.scale_en != 0);
    g_params.scale_root       = wp.scale_root % 12;
    g_params.scale_type       = (wp.scale_type < 6) ? wp.scale_type : 0;
    g_params.arp_en           = (wp.arp_en != 0);
    g_params.arp_bpm          = (wp.arp_bpm >= 40 && wp.arp_bpm <= 240) ? wp.arp_bpm : 120;
    g_params.arp_pattern      = (wp.arp_pattern <= 11) ? wp.arp_pattern : 0;
    g_params.arp_octaves      = (wp.arp_octaves >= 2) ? 2 : 1;
    g_params.arp_div          = (wp.arp_div != 0) ? 1 : 0;
    g_params.arp_swing        = (wp.arp_swing >= 50 && wp.arp_swing <= 75) ? wp.arp_swing : 50;
    g_params.arp_gate_pct     = (wp.arp_gate_pct >= 20 && wp.arp_gate_pct <= 100) ? wp.arp_gate_pct : 75;
    g_params.arp_ratchet_en   = (wp.arp_ratchet_en != 0);
    g_params.arp_ext_clk_en   = (wp.arp_ext_clk_en != 0);
    g_params.hum_notch_hz     = (wp.hum_notch_hz == 50 || wp.hum_notch_hz == 60) ? wp.hum_notch_hz : 0;
    g_params.subhop_en        = (wp.subhop_en != 0);
    g_params.active_slot      = slot;
    g_params.chord_mode       = (wp.chord_mode <= 9) ? wp.chord_mode : 0;
    g_params.chord_voicing    = (wp.chord_voicing <= 4) ? wp.chord_voicing : 0;
    g_params.split_en         = (wp.split_en != 0);
    g_params.split_note       = (wp.split_note >= 40 && wp.split_note <= 72) ? wp.split_note : 50;
    g_params.split_high_ch    = wp.split_high_ch & 0x0F;
    g_params.looper_bars      = (wp.looper_bars == 1 || wp.looper_bars == 2 || wp.looper_bars == 4 || wp.looper_bars == 8) ? wp.looper_bars : 2;
    g_params.looper_track     = wp.looper_track % 3;
    g_params.looper_mute_mask = wp.looper_mute_mask & 0x07;
    g_params.hw_pedal_en      = (wp.hw_pedal_en != 0);
    g_params.pickup_type      = (wp.pickup_type < 4) ? wp.pickup_type : 2;
    g_params.mpe_en           = (wp.mpe_en != 0);
    g_params.seq_en           = (wp.seq_en != 0);
    g_params.seq_gate_mask    = wp.seq_gate_mask;
    g_params.seq_accent_mask  = wp.seq_accent_mask;
    memcpy(g_params.seq_offsets, wp.seq_offsets, 16);
    g_params.gate_open_rms    = wp.gate_open_rms;
    g_params.gate_close_rms   = wp.gate_close_rms;
    g_params.onset_ratio      = wp.onset_ratio;
    g_params.clarity_thresh   = wp.clarity_thresh;
    ESP_LOGI(TAG, "Loaded Preset Slot %u (mode=%u, arp=%u, scale=%u, poly=%d)",
             (unsigned)(slot + 1), wp.mode, wp.arp_en, wp.scale_en, wp.mode == 2);
    return true;
}

void gs_toggle_sustain_hold(void)
{
    bool next = !g_params.sustain_hold;
    g_params.sustain_hold = next;
    gs_midi_cc(g_params.midi_channel, 64, next ? 127 : 0);
    ESP_LOGI(TAG, "MIDI Sustain Hold (CC#64): %s", next ? "ON" : "OFF");
}

static const char *midi_note_name(int8_t note, char buf[6])
{
    static const char *names[12] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    if (note < 0) return "---";
    int oct = (note / 12) - 1;
    snprintf(buf, 6, "%s%d", names[note % 12], oct);
    return buf;
}

void gs_trigger_test_arpeggio(void)
{
    const uint8_t notes[4] = {52, 56, 59, 64}; // E3, G#3, B3, E4 (E major guitar chord arpeggio)
    uint8_t ch = g_params.midi_channel;
    ESP_LOGI(TAG, ">>> Playing MIDI test arpeggio (E3 -> G#3 -> B3 -> E4) to Surge XT!");
    gs_midi_pitch_bend(ch, 0);
    for (int i = 0; i < 4; i++) {
        gs_midi_note_on(ch, notes[i], 100);
        vTaskDelay(pdMS_TO_TICKS(180));
        gs_midi_note_off(ch, notes[i]);
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

static void play_midi_test_chime(void)
{
    gs_trigger_test_arpeggio();
}

// Low-priority UART0 telemetry & live preset/tuning CLI (Core 0, prio 1 — never impacts audio!)
static void telemetry_cli_task(void *arg)
{
    (void)arg;
    bool live_log = true;
    bool played_startup_test = false;
    int tick = 0;

    ESP_LOGI(TAG, "CLI ready: [e]=Expressive  [c]=Chromatic  [p]=PlayTestNotes  [l/r/m]=InCh  [t]=Telemetry  [z]=ResetMax");

    // Configure GPIO 35 (BOOT / External Footswitch, active-low with pull-up)
    gpio_config_t ped_io = {
        .pin_bit_mask = (1ULL << 35),
        .mode         = GPIO_MODE_INPUT,
        .pull_up_en   = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&ped_io);
    int ped_held_ticks = 0;
    int ped_dbl_timer  = 0;
    bool ped_long_done = false;

    for (;;) {
        // Optional Hardware Footswitch polling (50 ms tick on Core 0 prio 1)
        if (g_params.hw_pedal_en) {
            bool pressed = (gpio_get_level(35) == 0);
            if (pressed) {
                ped_held_ticks++;
                if (ped_held_ticks >= 16 && !ped_long_done) { // 800 ms long press -> Panic
                    ped_long_done = true;
                    gs_fx_all_notes_off(g_params.midi_channel);
                    g_params.sustain_hold = false;
                    gs_sdio_send_log("[PEDAL] Long press -> Panic (All Notes Off)");
                }
            } else {
                if (ped_held_ticks >= 1 && !ped_long_done) {
                    if (ped_dbl_timer > 0) {
                        // Double tap -> Next Preset Slot
                        uint8_t next = (g_params.active_slot + 1) & 0x07;
                        gs_params_load_slot(next);
                        ped_dbl_timer = 0;
                        gs_sdio_send_log("[PEDAL] Double press -> Next Preset Slot");
                    } else {
                        ped_dbl_timer = 7; // 350 ms window for double-tap
                    }
                }
                ped_held_ticks = 0;
                ped_long_done = false;
            }
            if (ped_dbl_timer > 0) {
                if (--ped_dbl_timer == 0) {
                    // Single press confirmed -> Toggle Sustain Hold
                    gs_toggle_sustain_hold();
                    gs_sdio_send_log(g_params.sustain_hold ? "[PEDAL] Sustain Hold ON" : "[PEDAL] Sustain Hold OFF");
                }
            }
        }

        if (!played_startup_test && g_telem.midi_mounted) {
            played_startup_test = true;
            vTaskDelay(pdMS_TO_TICKS(400));
            play_midi_test_chime();
        }
        int ch = getchar();
        if (ch != EOF) {
            switch (ch) {
                case 'e':
                case 'E':
                    gs_params_load_preset(GS_MODE_EXPRESSIVE);
                    ESP_LOGI(TAG, ">>> Preset: EXPRESSIVE (Pitch Bend +/-2st, Vibrato)");
                    break;
                case 'c':
                case 'C':
                    gs_params_load_preset(GS_MODE_CHROMATIC);
                    ESP_LOGI(TAG, ">>> Preset: CHROMATIC (Quantized Semitones)");
                    break;
                case 'p':
                case 'P':
                    play_midi_test_chime();
                    break;
                case 'l': g_params.input_chan = GS_CHAN_LEFT;  ESP_LOGI(TAG, ">>> Input: LEFT");  break;
                case 'r': g_params.input_chan = GS_CHAN_RIGHT; ESP_LOGI(TAG, ">>> Input: RIGHT"); break;
                case 'm': g_params.input_chan = GS_CHAN_MIX;   ESP_LOGI(TAG, ">>> Input: L+R MIX"); break;
                case 't': live_log = !live_log; ESP_LOGI(TAG, ">>> Live telemetry: %s", live_log ? "ON" : "OFF"); break;
                case 'z': g_telem.dsp_us_max = 0; g_telem.dsp_cycles_max = 0; ESP_LOGI(TAG, ">>> Max DSP stats reset"); break;
                default: break;
            }
        }

        if (live_log && (++tick >= 10)) { // Print every 500 ms
            tick = 0;
            char nbuf[6];
            ESP_LOGI(TAG, "[%s] AUDIO:%s pkts=%lu err=%lu ovr=%lu | DSP:%luus(max %luus) sc=%u | RMS=%.4f rawL=%ld rawR=%ld | Note=%s(%.1fHz %+.0fc cl=%.2f) MIDI_TX=%lu",
                     (g_params.mode == GS_MODE_EXPRESSIVE) ? "EXPR" : "CHRM",
                     g_telem.nux_streaming ? "RUN" : "WAIT",
                     (unsigned long)g_telem.usb_isoc_pkts,
                     (unsigned long)g_telem.usb_isoc_errors,
                     (unsigned long)g_telem.audio_overruns,
                     (unsigned long)g_telem.dsp_us_last,
                     (unsigned long)g_telem.dsp_us_max,
                     (unsigned)g_telem.active_scale,
                     g_telem.rms,
                     (long)g_telem.raw_l_peak,
                     (long)g_telem.raw_r_peak,
                     midi_note_name(g_telem.active_note, nbuf),
                     g_telem.detected_hz,
                     g_telem.cents_offset,
                     g_telem.clarity,
                     (unsigned long)g_telem.midi_tx_count);
            // Reset per-interval raw peaks so we can watch live guitar signal level
            g_telem.raw_l_peak = 0;
            g_telem.raw_r_peak = 0;
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "========================================================");
    ESP_LOGI(TAG, "  ESP32-P4 GuitarSynth — Ultra-Low-Latency Guitar->MIDI ");
    ESP_LOGI(TAG, "========================================================");

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    gs_params_load_preset(GS_MODE_CHROMATIC);
    // Restore last saved preset slot if present in NVS flash
    {
        uint8_t last_slot = 0;
        nvs_handle_t h;
        if (nvs_open("gs_cfg", NVS_READONLY, &h) == ESP_OK) {
            nvs_get_u8(h, "last_slot", &last_slot);
            nvs_close(h);
        }
        gs_params_load_slot(last_slot);
    }

    // 0. Check if a staged ESP32-C6 firmware bundle is waiting to be flashed over 4-bit SDIO!
    gs_c6_flash_check_and_run();

    // 1. Core 1: Start isolated PIE-SIMD DSP Pitch Engine first
    dsp_pitch_engine_init();

    // 2. Core 0: Start Full-Speed USB MIDI Device (Type-C "USB" port, GPIO24/25)
    usb_midi_dev_init();

    // 3. Core 0: Start Universal USB Audio Host (UAC 1.0 / 2.0 Audio Interface)
    uac2_nux_host_init();

    // 4. Core 0 (low priority): 4-bit SDIO Host Link to ESP32-C6 Web UI (guitarsynth.local)
    gs_sdio_host_init();

    // 5. Core 0 (lowest priority): Live Telemetry & Preset CLI over UART0
    xTaskCreatePinnedToCore(telemetry_cli_task, "cli", 4096, NULL, 1, NULL, 0);
}
