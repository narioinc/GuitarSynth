#include "usb_midi_dev.h"
#include "gs_config.h"
#include "midi_fx.h"
#include "link_sdio_host.h"

#include "esp_log.h"
#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "hal/usb_wrap_ll.h"
#include "hal/gpio_ll.h"
#include "soc/usb_wrap_struct.h"

static const char *TAG = "usb_midi";

enum {
    ITF_NUM_MIDI = 0,
    ITF_NUM_MIDI_STREAMING,
    ITF_COUNT
};

enum {
    EP_EMPTY = 0,
    EPNUM_MIDI,
};

#define TUSB_DESCRIPTOR_TOTAL_LEN (TUD_CONFIG_DESC_LEN + TUD_MIDI_DESC_LEN)

static const char *s_midi_str_desc[] = {
    (const char[]){0x09, 0x04},       // 0: English (US)
    "GuitarSynth",                    // 1: Manufacturer
    "ESP32-P4 GuitarSynth MIDI",      // 2: Product
    "P4-GS-0001",                     // 3: Serial
    "GuitarSynth MIDI Port",          // 4: MIDI Interface
};

static const uint8_t s_midi_fs_cfg_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, ITF_COUNT, 0, TUSB_DESCRIPTOR_TOTAL_LEN, 0, 100),
    TUD_MIDI_DESCRIPTOR(ITF_NUM_MIDI, 4, EPNUM_MIDI, (0x80 | EPNUM_MIDI), 64),
};

// High-priority MIDI TX/RX task pinned to Core 0 (wakes immediately on Core 1 notify)
static void midi_io_task(void *arg)
{
    (void)arg;
    g_midi_q.tx_task = xTaskGetCurrentTaskHandle();

    bool was_mounted = false;
    gs_midi_pkt_t pkt;
    uint8_t rx_pkt[4];

    for (;;) {
        // Wait for Core 1 MIDI event OR 5 ms timeout to poll mount & RX
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));

        bool mounted = tud_midi_mounted();
        if (mounted != was_mounted) {
            was_mounted = mounted;
            g_telem.midi_mounted = mounted;
            ESP_LOGI(TAG, "USB MIDI %s by host", mounted ? "MOUNTED" : "UNMOUNTED");
        }

        // 1. Drain TX queue immediately (zero batching latency!)
        while (gs_midi_q_pop(&g_midi_q, &pkt)) {
            if (mounted) {
                tud_midi_packet_write(pkt.bytes);
            }
            // Mirror MIDI packet over SDIO to C6 for wireless BLE-MIDI & RTP-MIDI
            gs_sdio_enqueue_midi(pkt.bytes);
            g_telem.midi_tx_count++;
        }

        // 2. Drain RX packets (MIDI Program Change preset switching + External MIDI Clock!)
        while (mounted && tud_midi_available()) {
            if (tud_midi_packet_read(rx_pkt)) {
                uint8_t b1 = rx_pkt[1];
                if (b1 == 0xF8) {
                    gs_fx_ext_clock_tick();
                    continue;
                } else if (b1 == 0xFA) {
                    gs_fx_ext_clock_start();
                    continue;
                } else if (b1 == 0xFC) {
                    gs_fx_ext_clock_stop();
                    continue;
                }
                uint8_t status = b1 & 0xF0;
                if (status == 0xC0) {
                    // Program Change: 0..7 loads NVS preset slot (falls back to Expressive/Chromatic/Poly)
                    uint8_t prog = rx_pkt[2];
                    if (prog < 8) {
                        if (!gs_params_load_slot(prog)) {
                            gs_params_load_preset(prog == 0 ? GS_MODE_EXPRESSIVE :
                                                  (prog == 2 ? GS_MODE_POLYPHONIC : GS_MODE_CHROMATIC));
                        }
                        ESP_LOGI(TAG, "MIDI PC %u -> Loaded Preset Slot %u", prog, prog);
                    }
                }
            }
        }
    }
}

void usb_midi_dev_init(void)
{
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    tusb_cfg.task.xCoreID = 0;
    tusb_cfg.task.priority = 7;
    tusb_cfg.descriptor.string = s_midi_str_desc;
    tusb_cfg.descriptor.string_count = sizeof(s_midi_str_desc) / sizeof(s_midi_str_desc[0]);
    tusb_cfg.descriptor.full_speed_config = s_midi_fs_cfg_desc;

    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));

    // Swap USB OTG 1.1 onto FSLS PHY 0 (GPIO24/25 -> Waveshare Type-C "USB" port)
    // and pulse D+ disconnect/connect so the host PC always cleanly re-enumerates
    // from ROM USB-JTAG (303a:1001) to USB-MIDI (303a:4008) on every reset.
    tud_disconnect();
    usb_wrap_ll_phy_select(&USB_WRAP, 0);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), 24, GPIO_DRIVE_CAP_3);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), 25, GPIO_DRIVE_CAP_3);
    vTaskDelay(pdMS_TO_TICKS(40));
    tud_connect();

    xTaskCreatePinnedToCore(midi_io_task, "midi_io", 3072, NULL, 8, NULL, 0);
    ESP_LOGI(TAG, "USB MIDI Device ready on GPIO24/25 (Core 0)");
}

// ============================================================================
// USB-MIDI 1.0 4-byte Event Packet Encoders (Cable 0)
// ============================================================================
void gs_midi_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    gs_midi_q_push(&g_midi_q, 0x09, (uint8_t)(0x90 | (ch & 0x0F)), note & 0x7F, vel & 0x7F);
}

void gs_midi_note_off(uint8_t ch, uint8_t note)
{
    gs_midi_q_push(&g_midi_q, 0x08, (uint8_t)(0x80 | (ch & 0x0F)), note & 0x7F, 0);
}

void gs_midi_pitch_bend(uint8_t ch, int16_t bend_14bit)
{
    int32_t v = (int32_t)bend_14bit + 8192;
    if (v < 0) v = 0;
    if (v > 16383) v = 16383;
    uint8_t lsb = (uint8_t)(v & 0x7F);
    uint8_t msb = (uint8_t)((v >> 7) & 0x7F);
    gs_midi_q_push(&g_midi_q, 0x0E, (uint8_t)(0xE0 | (ch & 0x0F)), lsb, msb);
}

void gs_midi_cc(uint8_t ch, uint8_t cc, uint8_t val)
{
    gs_midi_q_push(&g_midi_q, 0x0B, (uint8_t)(0xB0 | (ch & 0x0F)), cc & 0x7F, val & 0x7F);
}

void gs_midi_channel_pressure(uint8_t ch, uint8_t pressure)
{
    // USB-MIDI CIN 0x0D = 2-byte Channel Pressure (Aftertouch)
    gs_midi_q_push(&g_midi_q, 0x0D, (uint8_t)(0xD0 | (ch & 0x0F)), pressure & 0x7F, 0);
}
