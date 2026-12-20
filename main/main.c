#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_timer.h"

#include "tinyusb.h"
#include "tinyusb_default_config.h"
#include "usb/usb_host.h"
#include "hal/usb_wrap_ll.h"
#include "hal/gpio_ll.h"
#include "soc/usb_wrap_struct.h"

static const char *TAG = "p4_probe";

// ============================================================================
// 1. TinyUSB Full-Speed Device (USB MIDI on Type-C "USB" Port - GPIO24/25)
// ============================================================================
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

static void midi_rx_drain_task(void *arg)
{
    uint8_t packet[4];
    bool was_mounted = false;
    for (;;) {
        bool mounted = tud_midi_mounted();
        if (mounted != was_mounted) {
            was_mounted = mounted;
            ESP_LOGI(TAG, "[MIDI] USB MIDI %s by host PC", mounted ? "MOUNTED" : "UNMOUNTED");
        }
        while (tud_midi_available()) {
            if (tud_midi_packet_read(packet)) {
                ESP_LOGI(TAG, "[MIDI RX] %02X %02X %02X %02X",
                         packet[0], packet[1], packet[2], packet[3]);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void init_usb_midi_device(void)
{
    ESP_LOGI(TAG, "Initializing TinyUSB MIDI Device on FULL_SPEED_0 (GPIO24/25)...");
    tinyusb_config_t tusb_cfg = TINYUSB_DEFAULT_CONFIG();
    tusb_cfg.port = TINYUSB_PORT_FULL_SPEED_0;
    tusb_cfg.task.xCoreID = 0;
    tusb_cfg.task.priority = 6;
    tusb_cfg.descriptor.string = s_midi_str_desc;
    tusb_cfg.descriptor.string_count = sizeof(s_midi_str_desc) / sizeof(s_midi_str_desc[0]);
    tusb_cfg.descriptor.full_speed_config = s_midi_fs_cfg_desc;

    ESP_ERROR_CHECK(tinyusb_driver_install(&tusb_cfg));
    // Route USB OTG 1.1 (Full-Speed TinyUSB) to FSLS PHY 0 (GPIO24/25 = Type-C "USB" port on Waveshare board)
    usb_wrap_ll_phy_select(&USB_WRAP, 0);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), 24, GPIO_DRIVE_CAP_3);
    gpio_ll_set_drive_capability(GPIO_LL_GET_HW(0), 25, GPIO_DRIVE_CAP_3);
    xTaskCreatePinnedToCore(midi_rx_drain_task, "midi_rx", 3072, NULL, 3, NULL, 0);
    ESP_LOGI(TAG, "TinyUSB MIDI Device initialized on FSLS PHY 0 (GPIO24/25).");
}

// ============================================================================
// 2. USB High-Speed Host (Type-A Ports / CH334 Hub -> NUX Mighty Plug Pro)
// ============================================================================
static const char *speed_to_str(usb_speed_t speed)
{
    switch (speed) {
        case USB_SPEED_LOW:  return "LOW (1.5 Mbps)";
        case USB_SPEED_FULL: return "FULL (12 Mbps)";
        case USB_SPEED_HIGH: return "HIGH (480 Mbps)";
        default:             return "UNKNOWN";
    }
}

static void dump_config_descriptor_detailed(const usb_config_desc_t *cfg)
{
    const uint8_t *p = (const uint8_t *)cfg;
    int total_len = cfg->wTotalLength;
    int offset = 0;

    ESP_LOGI(TAG, "--- Configuration Descriptor (wTotalLength=%d, bNumInterfaces=%d) ---",
             total_len, cfg->bNumInterfaces);

    while (offset + 2 <= total_len) {
        uint8_t len = p[offset];
        uint8_t type = p[offset + 1];
        if (len == 0 || offset + len > total_len) {
            break;
        }

        if (type == USB_B_DESCRIPTOR_TYPE_INTERFACE) {
            const usb_intf_desc_t *intf = (const usb_intf_desc_t *)(p + offset);
            ESP_LOGI(TAG, "  [INTF] num=%d alt=%d eps=%d class=0x%02X subclass=0x%02X proto=0x%02X",
                     intf->bInterfaceNumber, intf->bAlternateSetting, intf->bNumEndpoints,
                     intf->bInterfaceClass, intf->bInterfaceSubClass, intf->bInterfaceProtocol);
        } else if (type == USB_B_DESCRIPTOR_TYPE_ENDPOINT) {
            const usb_ep_desc_t *ep = (const usb_ep_desc_t *)(p + offset);
            const char *dir = (ep->bEndpointAddress & 0x80) ? "IN" : "OUT";
            uint8_t xfer = ep->bmAttributes & 0x03;
            const char *xfer_str = (xfer == 0) ? "CTRL" : (xfer == 1) ? "ISOC" : (xfer == 2) ? "BULK" : "INTR";
            ESP_LOGI(TAG, "    [EP] addr=0x%02X (%s) type=%s attr=0x%02X maxPkt=%u interval=%u",
                     ep->bEndpointAddress, dir, xfer_str, ep->bmAttributes,
                     ep->wMaxPacketSize, ep->bInterval);
        } else if (type == 0x24 || type == 0x25) {
            // Class-specific Interface (0x24) or Endpoint (0x25) - crucial for UAC1/UAC2!
            char hex[128] = {0};
            int pos = 0;
            for (int i = 0; i < len && pos < (int)sizeof(hex) - 4; i++) {
                pos += snprintf(hex + pos, sizeof(hex) - pos, "%02X ", p[offset + i]);
            }
            ESP_LOGI(TAG, "    [CS_%s sub=0x%02X len=%u] %s",
                     (type == 0x24) ? "INTF" : "EP",
                     (len >= 3) ? p[offset + 2] : 0, len, hex);
        } else if (type == 0x0B) {
            // Interface Association Descriptor (IAD - standard in UAC2)
            ESP_LOGI(TAG, "  [IAD] firstIntf=%u count=%u class=0x%02X sub=0x%02X proto=0x%02X",
                     p[offset + 2], p[offset + 3], p[offset + 4], p[offset + 5], p[offset + 6]);
        }

        offset += len;
    }
}

static void inspect_usb_device(usb_host_client_handle_t client_hdl, uint8_t dev_addr)
{
    usb_device_handle_t dev_hdl = NULL;
    esp_err_t err = usb_host_device_open(client_hdl, dev_addr, &dev_hdl);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open USB dev addr=%u: %s", dev_addr, esp_err_to_name(err));
        return;
    }

    usb_device_info_t dev_info;
    ESP_ERROR_CHECK(usb_host_device_info(dev_hdl, &dev_info));

    const usb_device_desc_t *dev_desc = NULL;
    ESP_ERROR_CHECK(usb_host_get_device_descriptor(dev_hdl, &dev_desc));

    ESP_LOGI(TAG, "============================================================");
    ESP_LOGI(TAG, "USB DEVICE CONNECTED: addr=%u, speed=%s", dev_addr, speed_to_str(dev_info.speed));
    ESP_LOGI(TAG, "  VID=0x%04X PID=0x%04X bcdUSB=0x%04X class=0x%02X sub=0x%02X proto=0x%02X",
             dev_desc->idVendor, dev_desc->idProduct, dev_desc->bcdUSB,
             dev_desc->bDeviceClass, dev_desc->bDeviceSubClass, dev_desc->bDeviceProtocol);
    if (dev_info.str_desc_manufacturer) {
        usb_print_string_descriptor(dev_info.str_desc_manufacturer);
    }
    if (dev_info.str_desc_product) {
        usb_print_string_descriptor(dev_info.str_desc_product);
    }

    const usb_config_desc_t *cfg_desc = NULL;
    if (usb_host_get_active_config_descriptor(dev_hdl, &cfg_desc) == ESP_OK && cfg_desc) {
        dump_config_descriptor_detailed(cfg_desc);
    }
    ESP_LOGI(TAG, "============================================================");

    usb_host_device_close(client_hdl, dev_hdl);
}

static void host_client_event_cb(const usb_host_client_event_msg_t *event_msg, void *arg)
{
    usb_host_client_handle_t client_hdl = *(usb_host_client_handle_t *)arg;
    switch (event_msg->event) {
        case USB_HOST_CLIENT_EVENT_NEW_DEV:
            ESP_LOGI(TAG, "[USB HOST] NEW_DEV addr=%u", event_msg->new_dev.address);
            inspect_usb_device(client_hdl, event_msg->new_dev.address);
            break;
        case USB_HOST_CLIENT_EVENT_DEV_GONE:
            ESP_LOGW(TAG, "[USB HOST] DEV_GONE");
            break;
        case USB_HOST_CLIENT_EVENT_DEV_REMOVED:
            ESP_LOGW(TAG, "[USB HOST] DEV_REMOVED addr=%u", event_msg->dev_removed.address);
            break;
        default:
            break;
    }
}

static void usb_host_client_task(void *arg)
{
    static usb_host_client_handle_t client_hdl = NULL;
    usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 8,
        .async = {
            .client_event_callback = host_client_event_cb,
            .callback_arg = &client_hdl,
        },
    };
    ESP_ERROR_CHECK(usb_host_client_register(&client_cfg, &client_hdl));
    ESP_LOGI(TAG, "[USB HOST] Client registered; waiting for NUX Mighty Plug Pro...");

    while (1) {
        usb_host_client_handle_events(client_hdl, portMAX_DELAY);
    }
}

static void usb_host_lib_task(void *arg)
{
    ESP_LOGI(TAG, "Installing USB Host Library on default HIGH_SPEED OTG peripheral...");
    usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LOWMED,
        .peripheral_map = 0, // 0 = default HS peripheral on ESP32-P4
    };
    ESP_ERROR_CHECK(usb_host_install(&host_cfg));
    ESP_LOGI(TAG, "USB Host Library installed.");

    xTaskCreatePinnedToCore(usb_host_client_task, "usb_client", 4096, NULL, 5, NULL, 0);

    while (1) {
        uint32_t event_flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &event_flags);
        if (event_flags & USB_HOST_LIB_EVENT_FLAGS_NO_CLIENTS) {
            usb_host_device_free_all();
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "=== ESP32-P4 GuitarSynth Phase 1 USB Probe ===");
    init_usb_midi_device();
    xTaskCreatePinnedToCore(usb_host_lib_task, "usb_host", 4096, NULL, 7, NULL, 0);
}
