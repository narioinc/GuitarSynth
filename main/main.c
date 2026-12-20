#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "driver/uart.h"

#include "gs_config.h"
#include "usb_midi_dev.h"
#include "uac2_nux_host.h"
#include "dsp_pitch_engine.h"
#include "link_sdio_host.h"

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
    g_params.input_chan       = GS_CHAN_MIX; // L+R mix by default (works regardless of L/R dry pan)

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

    for (;;) {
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
                    gs_params_load_preset(GS_MODE_CHROMATIC);
                    ESP_LOGI(TAG, ">>> Preset: EXPRESSIVE (Pitch Bend +/-12st, Vibrato, CC#74)");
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
            ESP_LOGI(TAG, "[%s] NUX:%s pkts=%lu err=%lu ovr=%lu | DSP:%luus(max %luus) sc=%u | RMS=%.4f rawL=%ld rawR=%ld | Note=%s(%.1fHz %+.0fc cl=%.2f) MIDI_TX=%lu",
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

    gs_params_load_preset(GS_MODE_CHROMATIC);

    // 1. Core 1: Start isolated PIE-SIMD DSP Pitch Engine first
    dsp_pitch_engine_init();

    // 2. Core 0: Start Full-Speed USB MIDI Device (Type-C "USB" port, GPIO24/25)
    usb_midi_dev_init();

    // 3. Core 0: Start High-Speed UAC 2.0 Host (Type-A -> NUX Mighty Plug Pro)
    uac2_nux_host_init();

    // 4. Core 0 (low priority): 4-bit SDIO Host Link to ESP32-C6 Web UI (guitarsynth.local)
    gs_sdio_host_init();

    // 5. Core 0 (lowest priority): Live Telemetry & Preset CLI over UART0
    xTaskCreatePinnedToCore(telemetry_cli_task, "cli", 4096, NULL, 1, NULL, 0);
}
