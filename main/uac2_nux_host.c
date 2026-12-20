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

static const char *TAG = "usb_audio";

// Pipelined 1.0 ms ISOC IN URBs for zero-gap, minimum-latency streaming
#define UAC2_NUM_ISOC_URBS      4
#define UAC2_PKTS_PER_URB       1       // 1 packet = 1.0 ms latency (no batching!)
#define UAC2_DEFAULT_MAX_PKT    392     // 48 frames * 2 ch * 4 bytes + 1 frame drift

typedef struct {
    usb_host_client_handle_t client_hdl;
    usb_device_handle_t      dev_hdl;
    uint8_t                  dev_addr;
    uint8_t                  uac_ver;   // 1 = UAC 1.0, 2 = UAC 2.0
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
        int ch = s_uac.num_channels > 0 ? s_uac.num_channels : 2;
        int ss = s_uac.subslot_size;
        int frame_bytes = ch * ss;

        if (frame_bytes > 0 && (ss == 2 || ss == 3 || ss == 4)) {
            int frames = nbytes / frame_bytes;
            if (frames > (int)(sizeof(s_hop_mono) / sizeof(s_hop_mono[0]))) {
                frames = (int)(sizeof(s_hop_mono) / sizeof(s_hop_mono[0]));
            }
            gs_input_chan_t ch_mode = g_params.input_chan;
            int32_t lp = 0, rp = 0;

            for (int i = 0; i < frames; i++) {
                const uint8_t *fp = raw + i * frame_bytes;
                int32_t l32 = 0, r32 = 0;

                if (ss == 4) {
                    // 32-bit slot (24-bit MSB-aligned or 32-bit PCM)
                    const int32_t *s32 = (const int32_t *)fp;
                    l32 = s32[0];
                    r32 = (ch >= 2) ? s32[1] : l32;
                } else if (ss == 3) {
                    // 24-bit packed little-endian -> align to 32-bit MSB
                    l32 = ((int32_t)(int8_t)fp[2] << 24) | ((int32_t)fp[1] << 16) | ((int32_t)fp[0] << 8);
                    if (ch >= 2) {
                        r32 = ((int32_t)(int8_t)fp[5] << 24) | ((int32_t)fp[4] << 16) | ((int32_t)fp[3] << 8);
                    } else {
                        r32 = l32;
                    }
                } else {
                    // 16-bit signed PCM -> align to 32-bit MSB
                    const int16_t *s16 = (const int16_t *)fp;
                    l32 = (int32_t)s16[0] << 16;
                    r32 = (ch >= 2) ? ((int32_t)s16[1] << 16) : l32;
                }

                int32_t al = (l32 < 0) ? -l32 : l32;
                int32_t ar = (r32 < 0) ? -r32 : r32;
                if (al > lp) lp = al;
                if (ar > rp) rp = ar;

                int32_t mono32;
                if (ch_mode == GS_CHAN_LEFT || ch == 1) {
                    mono32 = l32;
                } else if (ch_mode == GS_CHAN_RIGHT) {
                    mono32 = r32;
                } else {
                    mono32 = (l32 >> 1) + (r32 >> 1);
                }

                s_hop_mono[i] = (int16_t)(mono32 >> 16);
            }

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

static bool parse_uac_capture_descriptors(const usb_config_desc_t *cfg)
{
    const uint8_t *p = (const uint8_t *)cfg;
    int total = cfg->wTotalLength;
    int off = 0;

    bool found_ac = false;
    bool in_as_candidate = false;
    uint8_t cur_intf = 0, cur_alt = 0, cur_ver = 2;
    uint8_t cur_ch = 2, cur_subslot = 4;

    s_uac.clock_id = 0x10;
    s_uac.isoc_in_ep = 0;
    s_uac.uac_ver = 2;

    while (off + 2 <= total) {
        uint8_t len = p[off];
        uint8_t type = p[off + 1];
        if (len == 0 || off + len > total) break;

        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *intf = (const usb_intf_desc_t *)(p + off);
            in_as_candidate = false;
            if (intf->bInterfaceClass == 0x01 && intf->bInterfaceSubClass == 0x01 &&
                (intf->bInterfaceProtocol == 0x20 || intf->bInterfaceProtocol == 0x00)) {
                s_uac.ac_intf_num = intf->bInterfaceNumber;
                s_uac.uac_ver     = (intf->bInterfaceProtocol == 0x20) ? 2 : 1;
                found_ac = true;
            } else if (intf->bInterfaceClass == 0x01 && intf->bInterfaceSubClass == 0x02 &&
                       (intf->bInterfaceProtocol == 0x20 || intf->bInterfaceProtocol == 0x00) &&
                       intf->bAlternateSetting > 0 && intf->bNumEndpoints > 0) {
                in_as_candidate = true;
                cur_intf    = intf->bInterfaceNumber;
                cur_alt     = intf->bAlternateSetting;
                cur_ver     = (intf->bInterfaceProtocol == 0x20) ? 2 : 1;
                cur_ch      = 2;
                cur_subslot = (cur_ver == 2) ? 4 : 2;
            }
        } else if (type == 0x24 && found_ac && !in_as_candidate && s_uac.uac_ver == 2 && len >= 4 && p[off + 2] == 0x0A) {
            // UAC 2.0 Clock Source descriptor -> bClockID is at offset 3
            s_uac.clock_id = p[off + 3];
        } else if (type == 0x24 && in_as_candidate) {
            uint8_t sub = p[off + 2];
            if (cur_ver == 2) {
                if (sub == 0x01 && len >= 11) {
                    cur_ch = p[off + 10];      // UAC2 AS_GENERAL bNrChannels
                } else if (sub == 0x02 && len >= 6) {
                    cur_subslot = p[off + 4];  // UAC2 FORMAT_TYPE_I bSubslotSize
                }
            } else {
                // UAC 1.0 FORMAT_TYPE_I descriptor: offset 4 = bNrChannels, offset 5 = bSubframeSize
                if (sub == 0x02 && len >= 7) {
                    cur_ch      = p[off + 4];
                    cur_subslot = p[off + 5];
                }
            }
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT && in_as_candidate) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)(p + off);
            bool is_in = (ep->bEndpointAddress & 0x80) != 0;
            bool is_isoc = (ep->bmAttributes & 0x03) == 0x01;
            // Skip explicit feedback endpoints (maxPkt <= 16)
            if (is_in && is_isoc && ep->wMaxPacketSize > 16) {
                s_uac.uac_ver        = cur_ver;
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
    ESP_LOGW(TAG, "USB Audio Interface detached");
}

static void start_usb_audio_stream(uint8_t dev_addr)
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

    if (!parse_uac_capture_descriptors(cfg)) {
        ESP_LOGW(TAG, "USB dev addr=%u has no UAC 1.0/2.0 capture interface; ignoring", dev_addr);
        usb_host_device_close(s_uac.client_hdl, s_uac.dev_hdl);
        s_uac.dev_hdl = NULL;
        return;
    }

    ESP_LOGI(TAG, "Found UAC %u.0 Audio Interface: AC=%u, AS_IN=%u alt=%u, EP=0x%02X mps=%u, %uch x %uB, clk=0x%02X",
             s_uac.uac_ver, s_uac.ac_intf_num, s_uac.as_in_intf_num, s_uac.as_in_alt,
             s_uac.isoc_in_ep, s_uac.isoc_in_mps, s_uac.num_channels,
             s_uac.subslot_size, s_uac.clock_id);

    // Claim Audio Control and Audio Streaming IN interfaces
    ESP_ERROR_CHECK(usb_host_interface_claim(s_uac.client_hdl, s_uac.dev_hdl, s_uac.ac_intf_num, 0));
    ESP_ERROR_CHECK(usb_host_interface_claim(s_uac.client_hdl, s_uac.dev_hdl, s_uac.as_in_intf_num, s_uac.as_in_alt));

    // Negotiate 48000 Hz sample rate (UAC 2.0 Clock Source OR UAC 1.0 Endpoint SET_CUR)
    if (s_uac.uac_ver == 2) {
        uint32_t sr = GS_SAMPLE_RATE_HZ;
        err = send_control_req(0x21, 0x01, (0x01 << 8), ((uint16_t)s_uac.clock_id << 8) | s_uac.ac_intf_num,
                               (const uint8_t *)&sr, sizeof(sr));
        ESP_LOGI(TAG, "UAC2 SET_CUR 48000 Hz (clk=0x%02X): %s", s_uac.clock_id, esp_err_to_name(err));
    } else {
        uint8_t sr3[3] = {
            (uint8_t)(GS_SAMPLE_RATE_HZ & 0xFF),
            (uint8_t)((GS_SAMPLE_RATE_HZ >> 8) & 0xFF),
            (uint8_t)((GS_SAMPLE_RATE_HZ >> 16) & 0xFF),
        };
        err = send_control_req(0x22, 0x01, 0x0100, s_uac.isoc_in_ep, sr3, sizeof(sr3));
        ESP_LOGI(TAG, "UAC1 SET_CUR 48000 Hz (ep=0x%02X): %s", s_uac.isoc_in_ep, esp_err_to_name(err));
    }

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

    ESP_LOGI(TAG, "USB Audio Interface 48 kHz 1.0 ms Isochronous IN streaming ACTIVE!");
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
    ESP_LOGI(TAG, "Universal USB Audio Host ready on Core 0 (waiting for any UAC 1.0/2.0 audio interface)...");

    for (;;) {
        usb_host_client_handle_events(s_uac.client_hdl, pdMS_TO_TICKS(5));

        if (s_uac.pending_gone) {
            s_uac.pending_gone = false;
            stop_and_close_device();
        }
        if (s_uac.pending_new_addr != 0) {
            uint8_t addr = s_uac.pending_new_addr;
            s_uac.pending_new_addr = 0;
            start_usb_audio_stream(addr);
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
