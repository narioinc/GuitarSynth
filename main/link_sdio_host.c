#include "link_sdio_host.h"
#include "gs_config.h"
#include "gs_link_proto.h"
#include "midi_fx.h"

#include <string.h>
#include <stdatomic.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "sdmmc_cmd.h"
#include "esp_serial_slave_link/essl_sdio.h"
#include "esp_attr.h"
#include "esp_log.h"

static const char *TAG = "gs_sdio_p4";

extern void gs_trigger_test_arpeggio(void);

static essl_handle_t     s_essl = NULL;
static sdmmc_card_t      s_card;
static SemaphoreHandle_t s_mux = NULL;
static TaskHandle_t      s_sdio_task = NULL;
static atomic_bool       s_ready = false;
static bool              s_slot_inited = false;

// Lock-free SPSC ring for forwarding Core-0 MIDI packets -> C6 (BLE-MIDI & RTP-MIDI)
static bool send_sdio_frame(gs_msg_type_t type, const void *payload, uint16_t len);
#define GS_SDIO_MIDI_RING_MASK 63
static uint8_t     s_midi_ring[64][4];
static atomic_uint s_midi_head = 0;
static atomic_uint s_midi_tail = 0;

void gs_sdio_enqueue_midi(const uint8_t pkt4[4])
{
    if (!atomic_load_explicit(&s_ready, memory_order_acquire)) return;
    unsigned h = atomic_load_explicit(&s_midi_head, memory_order_relaxed);
    unsigned t = atomic_load_explicit(&s_midi_tail, memory_order_acquire);
    if (((h - t) & GS_SDIO_MIDI_RING_MASK) >= GS_SDIO_MIDI_RING_MASK) return;
    memcpy(s_midi_ring[h & GS_SDIO_MIDI_RING_MASK], pkt4, 4);
    atomic_store_explicit(&s_midi_head, h + 1, memory_order_release);
    if (s_sdio_task) {
        xTaskNotifyGive(s_sdio_task);
    }
}

static void flush_midi_batch_to_c6(void)
{
    uint8_t batch[32 * 4];
    unsigned count = 0;
    unsigned t = atomic_load_explicit(&s_midi_tail, memory_order_relaxed);
    unsigned h = atomic_load_explicit(&s_midi_head, memory_order_acquire);
    while (t != h && count < 32) {
        memcpy(&batch[count * 4], s_midi_ring[t & GS_SDIO_MIDI_RING_MASK], 4);
        t++;
        count++;
    }
    if (count > 0) {
        atomic_store_explicit(&s_midi_tail, t, memory_order_release);
        send_sdio_frame(GS_MSG_MIDI_BATCH, batch, (uint16_t)(count * 4));
    }
}

static void reset_c6_coprocessor(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << GS_PIN_C6_RESET),
        .mode         = GPIO_MODE_OUTPUT,
        .pull_up_en   = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type    = GPIO_INTR_DISABLE,
    };
    gpio_config(&io);
    gpio_set_level(GS_PIN_C6_RESET, 0);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(GS_PIN_C6_RESET, 1);
    vTaskDelay(pdMS_TO_TICKS(300));
}

static bool init_sdio_bus(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot         = SDMMC_HOST_SLOT_1;
    host.flags        = SDMMC_HOST_FLAG_4BIT | SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF;
    host.max_freq_khz = SDMMC_FREQ_DEFAULT; // 20 MHz 4-bit SDIO

    if (!s_slot_inited) {
        sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
        slot_cfg.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
        slot_cfg.width = 4;
        slot_cfg.clk   = GS_PIN_SDIO_CLK;
        slot_cfg.cmd   = GS_PIN_SDIO_CMD;
        slot_cfg.d0    = GS_PIN_SDIO_D0;
        slot_cfg.d1    = GS_PIN_SDIO_D1;
        slot_cfg.d2    = GS_PIN_SDIO_D2;
        slot_cfg.d3    = GS_PIN_SDIO_D3;

        esp_err_t h_err = sdmmc_host_init();
        if (h_err != ESP_OK && h_err != ESP_ERR_INVALID_STATE) return false;
        esp_err_t s_err = sdmmc_host_init_slot(host.slot, &slot_cfg);
        if (s_err != ESP_OK && s_err != ESP_ERR_INVALID_STATE) return false;
        s_slot_inited = true;
    }

    if (sdmmc_card_init(&host, &s_card) != ESP_OK) {
        return false;
    }

    if (s_essl) {
        essl_sdio_deinit_dev(s_essl);
        s_essl = NULL;
    }
    essl_sdio_config_t essl_cfg = {
        .card             = &s_card,
        .recv_buffer_size = GS_SDIO_BUF_SIZE,
    };
    if (essl_sdio_init_dev(&s_essl, &essl_cfg) != ESP_OK) return false;
    if (essl_init(s_essl, 1000) != ESP_OK) {
        essl_sdio_deinit_dev(s_essl);
        s_essl = NULL;
        return false;
    }
    return true;
}

static bool send_sdio_frame(gs_msg_type_t type, const void *payload, uint16_t len)
{
    if (!atomic_load_explicit(&s_ready, memory_order_acquire) || !s_essl) return false;
    if (sizeof(gs_frame_hdr_t) + len > GS_SDIO_BUF_SIZE) return false;

    static DMA_ATTR __attribute__((aligned(64))) uint8_t tx_buf[GS_SDIO_BUF_SIZE];
    if (xSemaphoreTake(s_mux, pdMS_TO_TICKS(20)) != pdTRUE) return false;

    gs_frame_hdr_t *hdr = (gs_frame_hdr_t *)tx_buf;
    hdr->magic0   = GS_PROTO_MAGIC0;
    hdr->magic1   = GS_PROTO_MAGIC1;
    hdr->type     = (uint8_t)type;
    hdr->reserved = 0;
    hdr->len      = len;
    if (payload && len > 0) {
        memcpy(tx_buf + sizeof(gs_frame_hdr_t), payload, len);
    }

    esp_err_t err = essl_send_packet(s_essl, tx_buf, sizeof(gs_frame_hdr_t) + len, 20);
    xSemaphoreGive(s_mux);
    return (err == ESP_OK);
}

static void handle_rx_frame(const uint8_t *buf, size_t len)
{
    if (len < sizeof(gs_frame_hdr_t)) return;
    const gs_frame_hdr_t *hdr = (const gs_frame_hdr_t *)buf;
    if (hdr->magic0 != GS_PROTO_MAGIC0 || hdr->magic1 != GS_PROTO_MAGIC1) return;
    if (sizeof(gs_frame_hdr_t) + hdr->len > len) return;

    const uint8_t *pl = buf + sizeof(gs_frame_hdr_t);

    if (hdr->type == GS_MSG_SET_PARAMS && hdr->len == sizeof(gs_wire_params_t)) {
        gs_wire_params_t wp;
        memcpy(&wp, pl, sizeof(wp));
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
        for (int i = 0; i < 16; i++) {
            int8_t o = wp.seq_offsets[i];
            if (o < -12) o = -12;
            if (o >  12) o =  12;
            g_params.seq_offsets[i] = o;
        }
        g_params.gate_open_rms    = wp.gate_open_rms;
        g_params.gate_close_rms   = wp.gate_close_rms;
        g_params.onset_ratio      = wp.onset_ratio;
        g_params.clarity_thresh   = wp.clarity_thresh;
        gs_sdio_send_log("[P4] Parameters updated from Web UI");
    } else if (hdr->type == GS_MSG_SLOT_OP && hdr->len >= 2) {
        uint8_t op   = pl[0]; // 0=load, 1=save
        uint8_t slot = pl[1] & 0x07;
        char msg[80];
        if (op == 1) {
            bool ok = gs_params_save_slot(slot);
            snprintf(msg, sizeof(msg), "[P4] %s Preset Slot %u", ok ? "Saved" : "Failed saving", (unsigned)(slot + 1));
        } else {
            bool ok = gs_params_load_slot(slot);
            snprintf(msg, sizeof(msg), "[P4] %s Preset Slot %u", ok ? "Loaded" : "Empty", (unsigned)(slot + 1));
        }
        gs_sdio_send_log(msg);
    } else if (hdr->type == GS_MSG_CMD && hdr->len >= 1) {
        switch (pl[0]) {
            case GS_CMD_PRESET_EXPR:
                gs_params_load_preset(GS_MODE_EXPRESSIVE);
                gs_sdio_send_log("[P4] Mode -> EXPRESSIVE (Pitch Bend / Vibrato)");
                break;
            case GS_CMD_PRESET_CHRM:
                gs_params_load_preset(GS_MODE_CHROMATIC);
                gs_sdio_send_log("[P4] Mode -> CHROMATIC (Quantized)");
                break;
            case GS_CMD_PRESET_POLY:
                gs_params_load_preset(GS_MODE_POLYPHONIC);
                gs_sdio_send_log("[P4] Mode -> POLYPHONIC (48-Note Chord Engine)");
                break;
            case GS_CMD_PLAY_TEST:
                gs_sdio_send_log("[P4] Playing test arpeggio to USB MIDI...");
                gs_trigger_test_arpeggio();
                break;
            case GS_CMD_RESET_DSP_MAX:
                g_telem.dsp_us_max = 0;
                g_telem.dsp_cycles_max = 0;
                gs_sdio_send_log("[P4] Reset max DSP latency counter");
                break;
            case GS_CMD_SAVE_NVS:
                if (gs_params_save_slot(g_params.active_slot)) {
                    gs_sdio_send_log("[P4] Saved active slot to NVS flash!");
                }
                break;
            case GS_CMD_HOLD_TOGGLE:
                gs_toggle_sustain_hold();
                gs_sdio_send_log(g_params.sustain_hold ? "[P4] Sustain Hold (CC#64) -> ON" : "[P4] Sustain Hold (CC#64) -> OFF");
                break;
            case GS_CMD_CALIB_NOISE:
                gs_sdio_send_log("[SYS] Calibrating quiet floor (1s)...");
                gs_request_noise_calib();
                break;
            case GS_CMD_PANIC:
                gs_fx_all_notes_off(g_params.midi_channel);
                g_params.sustain_hold = false;
                gs_sdio_send_log("[SYS] Panic — All Notes Off");
                break;
            case GS_CMD_LOOPER_REC:
                gs_looper_cmd_rec_play();
                gs_sdio_send_log("[SYS] Looper Rec/Play toggled");
                break;
            case GS_CMD_LOOPER_DUB:
                gs_looper_cmd_overdub();
                gs_sdio_send_log("[SYS] Looper Overdub toggled");
                break;
            case GS_CMD_LOOPER_CLEAR:
                gs_looper_cmd_clear();
                gs_sdio_send_log("[SYS] Looper track cleared");
                break;
            case GS_CMD_LOOPER_UNDO:
                gs_looper_cmd_undo();
                gs_sdio_send_log("[SYS] Looper undo last overdub");
                break;
            default:
                break;
        }
    } else if (hdr->type == GS_MSG_LOG && hdr->len > 0) {
        char msg[200];
        size_t n = hdr->len < sizeof(msg) - 1 ? hdr->len : sizeof(msg) - 1;
        memcpy(msg, pl, n);
        msg[n] = '\0';
        ESP_LOGI(TAG, "%s", msg);
    }
}

static void sdio_host_task(void *arg)
{
    (void)arg;
    s_sdio_task = xTaskGetCurrentTaskHandle();
    static DMA_ATTR __attribute__((aligned(64))) uint8_t rx_buf[GS_SDIO_BUF_SIZE];
    TickType_t last_telem_tick = xTaskGetTickCount();
    TickType_t last_rx_tick    = last_telem_tick;

    reset_c6_coprocessor();

    for (;;) {
        if (!atomic_load_explicit(&s_ready, memory_order_acquire)) {
            bool ok = false;
            if (xSemaphoreTake(s_mux, pdMS_TO_TICKS(100)) == pdTRUE) {
                ok = init_sdio_bus();
                xSemaphoreGive(s_mux);
            }
            if (ok) {
                atomic_store_explicit(&s_ready, true, memory_order_release);
                ESP_LOGI(TAG, "SDIO 4-bit link to ESP32-C6 ONLINE (GPIO14-19, RST=54)");
                gs_sdio_send_log("[P4] SDIO link established (400 MHz PIE-SIMD ready)");
            } else {
                vTaskDelay(pdMS_TO_TICKS(500));
            }
            continue;
        }

        // 0. Immediately forward any queued MIDI events to C6 for BLE-MIDI / RTP-MIDI
        flush_midi_batch_to_c6();

        // 1. Poll incoming commands/params from C6 Web UI (every ~10 ms)
        TickType_t now_tick = xTaskGetTickCount();
        if ((now_tick - last_rx_tick) >= pdMS_TO_TICKS(10)) {
            last_rx_tick = now_tick;
            size_t rx_len = 0;
            esp_err_t err = ESP_ERR_TIMEOUT;
            if (xSemaphoreTake(s_mux, pdMS_TO_TICKS(10)) == pdTRUE) {
                err = essl_get_packet(s_essl, rx_buf, sizeof(rx_buf), &rx_len, 2);
                xSemaphoreGive(s_mux);
            }
            if (err == ESP_OK && rx_len > 0) {
                handle_rx_frame(rx_buf, rx_len);
            } else if (err != ESP_ERR_TIMEOUT && err != ESP_ERR_NOT_FOUND) {
                ESP_LOGW(TAG, "SDIO link lost (%s) — reconnecting...", esp_err_to_name(err));
                atomic_store_explicit(&s_ready, false, memory_order_release);
                vTaskDelay(pdMS_TO_TICKS(300));
                continue;
            }
        }

        // 2. Push live telemetry snapshot every ~50 ms (20 Hz)
        if ((now_tick - last_telem_tick) >= pdMS_TO_TICKS(50)) {
            last_telem_tick = now_tick;
            gs_wire_telem_t t = {
                .rms             = g_telem.rms,
                .peak            = g_telem.peak,
                .detected_hz     = g_telem.detected_hz,
                .clarity         = g_telem.clarity,
                .cents_offset    = g_telem.cents_offset,
                .active_note     = g_telem.active_note,
                .last_velocity   = g_telem.last_velocity,
                .active_scale    = g_telem.active_scale,
                .flags           = (uint8_t)((g_telem.nux_streaming ? 1 : 0) |
                                             (g_telem.midi_mounted ? 2 : 0) |
                                             (g_params.sustain_hold ? 4 : 0) |
                                             (g_telem.calib_busy ? 8 : 0)),
                .dsp_us_last     = g_telem.dsp_us_last,
                .dsp_us_max      = g_telem.dsp_us_max,
                .usb_isoc_pkts   = g_telem.usb_isoc_pkts,
                .usb_isoc_errors = g_telem.usb_isoc_errors,
                .audio_overruns  = g_telem.audio_overruns,
                .midi_tx_count   = g_telem.midi_tx_count,
                .raw_l_peak      = g_telem.raw_l_peak,
                .raw_r_peak      = g_telem.raw_r_peak,
                .poly_count      = g_telem.poly_count,
                .timbre_brightness = g_telem.timbre_brightness,
                .looper_state    = g_telem.looper_state,
                .ext_clk_bpm     = g_telem.ext_clk_bpm,
                .looper_events   = g_telem.looper_events,
                .seq_cur_step    = g_telem.seq_cur_step,
                .params = {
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
                    .active_slot      = g_params.active_slot,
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
                },
            };
            memcpy(t.params.seq_offsets, g_params.seq_offsets, 16);
            memcpy(t.poly_notes, (const void *)g_telem.poly_notes, 6);
            send_sdio_frame(GS_MSG_TELEMETRY, &t, sizeof(t));
        }

        // Wake immediately on MIDI event or poll every 10 ms
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(10));
    }
}

void gs_sdio_send_log(const char *msg)
{
    if (!msg) return;
    size_t l = strlen(msg);
    if (l > 200) l = 200;
    send_sdio_frame(GS_MSG_LOG, msg, (uint16_t)l);
}

bool gs_sdio_is_ready(void)
{
    return atomic_load_explicit(&s_ready, memory_order_acquire);
}

void gs_sdio_host_init(void)
{
    s_mux = xSemaphoreCreateMutex();
    // Low priority (2) on Core 0 so it NEVER preempts USB Audio (9-10) or MIDI (7-8) or Core 1 DSP!
    xTaskCreatePinnedToCore(sdio_host_task, "sdio_c6", 4096, NULL, 2, NULL, 0);
}
