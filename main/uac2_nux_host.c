#include "uac2_nux_host.h"
#include "gs_config.h"

#include <string.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_err.h"
#include "usb/usb_host.h"

static const char *TAG = "uac2_nux";

// Pipelined 1.0 ms ISOC IN URBs for zero-gap, minimum-latency streaming
#define UAC2_NUM_ISOC_URBS      4
#define UAC2_PKTS_PER_URB       1       // 1 packet = 1.0 ms latency (no batching!)
#define UAC2_DEFAULT_MAX_PKT    392     // 48 frames * 2 ch * 4 bytes + 1 frame drift

typedef struct {
    usb_host_client_handle_t client_hdl;
    usb_device_handle_t      dev_hdl;
    uint8_t                  dev_addr;
    uint8_t                  ac_intf_num;
    uint8_t                  as_in_intf_num;
    uint8_t                  as_in_alt;
    uint8_t                  isoc_in_ep;
    uint16_t                 isoc_in_mps;
    uint8_t                  clock_id;
    uint8_t                  subslot_size;
    uint8_t                  num_channels;
    bool                     streaming;
    usb_transfer_t          *isoc_urbs[UAC2_NUM_ISOC_URBS];
    volatile bool            ctrl_done;
    usb_transfer_status_t    ctrl_status;
    volatile uint8_t         pending_new_addr;
    volatile bool            pending_gone;
} uac2_ctx_t;

static uac2_ctx_t s_uac = {0};

// Temporary stack-free mono hop conversion buffer (Core 0 only)
static int16_t s_hop_mono[128];

static void ctrl_xfer_cb(usb_transfer_t *xfer)
{
    s_uac.ctrl_status = xfer->status;
    s_uac.ctrl_done = true;
}

static esp_err_t send_control_req(uint8_t bmRequestType, uint8_t bRequest,
                                  uint16_t wValue, uint16_t wIndex,
                                  const uint8_t *data, uint16_t wLength)
{
    usb_transfer_t *xfer = NULL;
    esp_err_t err = usb_host_transfer_alloc(sizeof(usb_setup_packet_t) + wLength, 0, &xfer);
    if (err != ESP_OK) return err;

    usb_setup_packet_t *setup = (usb_setup_packet_t *)xfer->data_buffer;
    setup->bmRequestType = bmRequestType;
    setup->bRequest      = bRequest;
    setup->wValue        = wValue;
    setup->wIndex        = wIndex;
    setup->wLength       = wLength;
    if (data && wLength > 0) {
        memcpy(xfer->data_buffer + sizeof(usb_setup_packet_t), data, wLength);
    }

    s_uac.ctrl_done        = false;
    xfer->device_handle    = s_uac.dev_hdl;
    xfer->bEndpointAddress = 0;
    xfer->callback         = ctrl_xfer_cb;
    xfer->context          = NULL;
    xfer->num_bytes        = sizeof(usb_setup_packet_t) + wLength;
    xfer->timeout_ms       = 500;

    err = usb_host_transfer_submit_control(s_uac.client_hdl, xfer);
    if (err == ESP_OK) {
        // Must pump usb_host_client_handle_events() on this task so ctrl_xfer_cb runs!
        TickType_t deadline = xTaskGetTickCount() + pdMS_TO_TICKS(1000);
        while (!s_uac.ctrl_done && xTaskGetTickCount() < deadline) {
            usb_host_client_handle_events(s_uac.client_hdl, pdMS_TO_TICKS(10));
        }
        if (!s_uac.ctrl_done) {
            err = ESP_ERR_TIMEOUT;
        } else if (s_uac.ctrl_status != USB_TRANSFER_STATUS_COMPLETED) {
            err = ESP_FAIL;
        }
    }
    usb_host_transfer_free(xfer);
    return err;
}

// ============================================================================
// Hot Path: 1.0 ms Isochronous IN Audio Callback (Core 0)
// ============================================================================
static void isoc_in_cb(usb_transfer_t *xfer)
{
    if (!s_uac.streaming) {
        return;
    }

    g_telem.usb_isoc_pkts++;

    const usb_isoc_packet_desc_t *pkt = &xfer->isoc_packet_desc[0];
    if (pkt->status == USB_TRANSFER_STATUS_COMPLETED && pkt->actual_num_bytes > 0) {
        const uint8_t *raw = xfer->data_buffer;
        int nbytes = pkt->actual_num_bytes;

        if (s_uac.subslot_size == 4 && s_uac.num_channels == 2) {
            // Stereo 32-bit slots (24-bit PCM MSB-aligned in int32_t, standard UAC2)
            int frames = nbytes / 8;
            if (frames > (int)(sizeof(s_hop_mono) / sizeof(s_hop_mono[0]))) {
                frames = (int)(sizeof(s_hop_mono) / sizeof(s_hop_mono[0]));
            }
            const int32_t *s32 = (const int32_t *)raw;
            gs_input_chan_t ch_mode = g_params.input_chan;
            int32_t lp = 0, rp = 0;

            for (int i = 0; i < frames; i++) {
                int32_t l = s32[i * 2];
                int32_t r = s32[i * 2 + 1];
                int32_t al = (l < 0) ? -l : l;
                int32_t ar = (r < 0) ? -r : r;
                if (al > lp) lp = al;
                if (ar > rp) rp = ar;

                int32_t mono32;
                if (ch_mode == GS_CHAN_LEFT) {
                    mono32 = l;
                } else if (ch_mode == GS_CHAN_RIGHT) {
                    mono32 = r;
                } else {
                    mono32 = (l >> 1) + (r >> 1);
                }

                // NUX NMP-03 UAC2 24-bit in 32-bit slot is LSB-aligned (bits 23..0 sign-extended).
                // Shift >> 8 maps 24-bit signed [-8388608..+8388607] -> Q15 int16_t [-32768..+32767].
                // If an MSB-aligned device ever exceeds 24-bit range, clamp cleanly.
                int32_t s16 = mono32 >> 8;
                if (s16 > 32767) s16 = 32767;
                else if (s16 < -32768) s16 = -32768;
                s_hop_mono[i] = (int16_t)s16;
            }

            // Track peak raw 32-bit amplitudes (decays slowly in telemetry reader)
            if (lp > g_telem.raw_l_peak) g_telem.raw_l_peak = lp;
            if (rp > g_telem.raw_r_peak) g_telem.raw_r_peak = rp;

            uint32_t pushed = gs_audio_rb_push(&g_audio_rb, s_hop_mono, (uint32_t)frames);
            if (pushed < (uint32_t)frames) {
                g_telem.audio_overruns++;
            }
            if (g_audio_rb.consumer_task) {
                xTaskNotifyGive(g_audio_rb.consumer_task);
            }
        }
    } else if (pkt->status != USB_TRANSFER_STATUS_COMPLETED) {
        g_telem.usb_isoc_errors++;
    }

    // Re-submit immediately to keep the HS ISOC pipeline full
    if (s_uac.streaming) {
        xfer->isoc_packet_desc[0].num_bytes = s_uac.isoc_in_mps;
        esp_err_t err = usb_host_transfer_submit(xfer);
        if (err != ESP_OK) {
            g_telem.usb_isoc_errors++;
        }
    }
}

static bool parse_uac2_capture_descriptors(const usb_config_desc_t *cfg)
{
    const uint8_t *p = (const uint8_t *)cfg;
    int total = cfg->wTotalLength;
    int off = 0;

    bool found_ac = false;
    bool in_as_candidate = false;
    uint8_t cur_intf = 0, cur_alt = 0;
    uint8_t cur_ch = 2, cur_subslot = 4;

    s_uac.clock_id = 0x10;
    s_uac.isoc_in_ep = 0;

    while (off + 2 <= total) {
        uint8_t len = p[off];
        uint8_t type = p[off + 1];
        if (len == 0 || off + len > total) break;

        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *intf = (const usb_intf_desc_t *)(p + off);
            in_as_candidate = false;
            if (intf->bInterfaceClass == 0x01 && intf->bInterfaceSubClass == 0x01 && intf->bInterfaceProtocol == 0x20) {
                s_uac.ac_intf_num = intf->bInterfaceNumber;
                found_ac = true;
            } else if (intf->bInterfaceClass == 0x01 && intf->bInterfaceSubClass == 0x02 &&
                       intf->bInterfaceProtocol == 0x20 && intf->bAlternateSetting > 0 && intf->bNumEndpoints > 0) {
                in_as_candidate = true;
                cur_intf = intf->bInterfaceNumber;
                cur_alt  = intf->bAlternateSetting;
                cur_ch   = 2;
                cur_subslot = 4;
            }
        } else if (type == 0x24 && found_ac && !in_as_candidate && len >= 4 && p[off + 2] == 0x0A) {
            // UAC2 Clock Source descriptor -> bClockID is at offset 3
            s_uac.clock_id = p[off + 3];
        } else if (type == 0x24 && in_as_candidate) {
            uint8_t sub = p[off + 2];
            if (sub == 0x01 && len >= 11) {
                cur_ch = p[off + 10]; // UAC2 AS_GENERAL bNrChannels
            } else if (sub == 0x02 && len >= 6) {
                cur_subslot = p[off + 4]; // UAC2 FORMAT_TYPE_I bSubslotSize
            }
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && in_as_candidate) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)(p + off);
            bool is_in = (ep->bEndpointAddress & 0x80) != 0;
            bool is_isoc = (ep->bmAttributes & 0x03) == 0x01;
            // Skip explicit feedback endpoints (maxPkt <= 8)
            if (is_in && is_isoc && ep->wMaxPacketSize > 16) {
                s_uac.as_in_intf_num = cur_intf;
                s_uac.as_in_alt      = cur_alt;
                s_uac.isoc_in_ep     = ep->bEndpointAddress;
                s_uac.isoc_in_mps    = ep->wMaxPacketSize;
                s_uac.num_channels   = cur_ch;
                s_uac.subslot_size   = cur_subslot;
                return true;
            }
        }
        off += len;
    }
    return false;
}

static void stop_and_close_device(void)
{
    s_uac.streaming = false;
    g_telem.nux_streaming = false;
    vTaskDelay(pdMS_TO_TICKS(10));

    for (int i = 0; i < UAC2_NUM_ISOC_URBS; i++) {
        if (s_uac.isoc_urbs[i]) {
            usb_host_transfer_free(s_uac.isoc_urbs[i]);
            s_uac.isoc_urbs[i] = NULL;
        }
    }
    if (s_uac.dev_hdl) {
        usb_host_interface_release(s_uac.client_hdl, s_uac.dev_hdl, s_uac.as_in_intf_num);
        usb_host_interface_release(s_uac.client_hdl, s_uac.dev_hdl, s_uac.ac_intf_num);
        usb_host_device_close(s_uac.client_hdl, s_uac.dev_hdl);
        s_uac.dev_hdl = NULL;
    }
    ESP_LOGW(TAG, "NUX UAC2 device detached");
}

static void start_nux_uac2_stream(uint8_t dev_addr)
{
    if (s_uac.dev_hdl) {
        stop_and_close_device();
    }

    esp_err_t err = usb_host_device_open(s_uac.client_hdl, dev_addr, &s_uac.dev_hdl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open USB dev addr=%u: %s", dev_addr, esp_err_to_name(err));
        return;
    }
    s_uac.dev_addr = dev_addr;

    const usb_config_desc_t *cfg = NULL;
    if (usb_host_get_active_config_descriptor(s_uac.dev_hdl, &cfg) != ESP_OK || !cfg) {
        usb_host_device_close(s_uac.client_hdl, s_uac.dev_hdl);
        s_uac.dev_hdl = NULL;
        return;
    }

    if (!parse_uac2_capture_descriptors(cfg)) {
        ESP_LOGW(TAG, "USB dev addr=%u has no UAC2 capture interface; ignoring", dev_addr);
        usb_host_device_close(s_uac.client_hdl, s_uac.dev_hdl);
        s_uac.dev_hdl = NULL;
        return;
    }

    ESP_LOGI(TAG, "Found UAC2 Capture: AC=%u, AS_IN=%u alt=%u, EP=0x%02X mps=%u, %uch x %uB, clk=0x%02X",
             s_uac.ac_intf_num, s_uac.as_in_intf_num, s_uac.as_in_alt,
             s_uac.isoc_in_ep, s_uac.isoc_in_mps, s_uac.num_channels,
             s_uac.subslot_size, s_uac.clock_id);

    // Claim Audio Control (0) and Audio Streaming IN (1, alt 1)
    ESP_ERROR_CHECK(usb_host_interface_claim(s_uac.client_hdl, s_uac.dev_hdl, s_uac.ac_intf_num, 0));
    ESP_ERROR_CHECK(usb_host_interface_claim(s_uac.client_hdl, s_uac.dev_hdl, s_uac.as_in_intf_num, s_uac.as_in_alt));

    // UAC2 SET_CUR sample rate = 48000 Hz on Clock Source Entity (CS_SAM_FREQ_CONTROL = 0x01)
    uint32_t sr = GS_SAMPLE_RATE_HZ;
    err = send_control_req(0x21, 0x01, (0x01 << 8), ((uint16_t)s_uac.clock_id << 8) | s_uac.ac_intf_num,
                           (const uint8_t *)&sr, sizeof(sr));
    ESP_LOGI(TAG, "UAC2 SET_CUR 48000 Hz (clk=0x%02X): %s", s_uac.clock_id, esp_err_to_name(err));

    // Standard SET_INTERFACE(as_in_intf_num, as_in_alt) to start Isochronous IN stream
    err = send_control_req(0x01, 0x0B, s_uac.as_in_alt, s_uac.as_in_intf_num, NULL, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SET_INTERFACE(%u, %u) failed: %s", s_uac.as_in_intf_num, s_uac.as_in_alt, esp_err_to_name(err));
        stop_and_close_device();
        return;
    }

    // Allocate & submit 4 pipelined 1.0 ms ISOC IN URBs
    s_uac.streaming = true;
    g_telem.nux_streaming = true;

    for (int i = 0; i < UAC2_NUM_ISOC_URBS; i++) {
        err = usb_host_transfer_alloc(s_uac.isoc_in_mps, UAC2_PKTS_PER_URB, &s_uac.isoc_urbs[i]);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to alloc ISOC URB %d", i);
            stop_and_close_device();
            return;
        }
        usb_transfer_t *x = s_uac.isoc_urbs[i];
        x->device_handle                  = s_uac.dev_hdl;
        x->bEndpointAddress               = s_uac.isoc_in_ep;
        x->callback                       = isoc_in_cb;
        x->context                        = NULL;
        x->num_bytes                      = s_uac.isoc_in_mps;
        x->isoc_packet_desc[0].num_bytes  = s_uac.isoc_in_mps;

        err = usb_host_transfer_submit(x);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to submit ISOC URB %d: %s", i, esp_err_to_name(err));
            stop_and_close_device();
            return;
        }
    }

    ESP_LOGI(TAG, "NUX UAC2 48 kHz 1.0 ms Isochronous IN streaming ACTIVE!");
}

static void client_event_cb(const usb_host_client_event_msg_t *msg, void *arg)
{
    (void)arg;
    switch (msg->event) {
        case USB_HOST_CLIENT_EVENT_NEW_DEV:
            s_uac.pending_new_addr = msg->new_dev.address;
            break;
        case USB_HOST_CLIENT_EVENT_DEV_GONE:
            s_uac.pending_gone = true;
            break;
        default:
            break;
    }
}

static void uac2_client_task(void *arg)
{
    (void)arg;

    usb_host_client_config_t cli_cfg = {
        .is_synchronous    = false,
        .max_num_event_msg = 8,
        .async = {
            .client_event_callback = client_event_cb,
            .callback_arg          = NULL,
        },
    };
    ESP_ERROR_CHECK(usb_host_client_register(&cli_cfg, &s_uac.client_hdl));
    ESP_LOGI(TAG, "UAC2 Host client ready on Core 0 (waiting for NUX NMP-03)...");

    for (;;) {
        usb_host_client_handle_events(s_uac.client_hdl, pdMS_TO_TICKS(5));

        if (s_uac.pending_gone) {
            s_uac.pending_gone = false;
            stop_and_close_device();
        }
        if (s_uac.pending_new_addr != 0) {
            uint8_t addr = s_uac.pending_new_addr;
            s_uac.pending_new_addr = 0;
            start_nux_uac2_stream(addr);
        }
    }
}

static void usb_host_lib_task(void *arg)
{
    (void)arg;
    usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags     = ESP_INTR_FLAG_LEVEL2,
        .peripheral_map = 0, // Default High-Speed OTG peripheral (480 Mbps)
    };
    ESP_ERROR_CHECK(usb_host_install(&host_cfg));

    xTaskCreatePinnedToCore(uac2_client_task, "uac2_cli", 4096, NULL, 9, NULL, 0);

    for (;;) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
        if (flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

void uac2_nux_host_init(void)
{
    xTaskCreatePinnedToCore(usb_host_lib_task, "usb_host", 4096, NULL, 10, NULL, 0);
}
