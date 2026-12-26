#include "ble_midi.h"

#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/util/util.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

static const char *TAG = "gs_blemidi";

// Official Apple/MMA BLE-MIDI 1.0 UUIDs (little-endian byte order for NimBLE)
// Service: 03B80E5A-EDE8-4B33-A751-6CE34EC4C700
static const ble_uuid128_t BLE_MIDI_SVC_UUID =
    BLE_UUID128_INIT(0x00, 0xC7, 0xC4, 0x4E, 0xE3, 0x6C, 0x51, 0xA7,
                     0x33, 0x4B, 0xE8, 0xED, 0x5A, 0x0E, 0xB8, 0x03);

// Characteristic: 7772E5DB-3868-4112-A1A9-F2669D106BF3
static const ble_uuid128_t BLE_MIDI_CHR_UUID =
    BLE_UUID128_INIT(0xF3, 0x6B, 0x10, 0x9D, 0x66, 0xF2, 0xA9, 0xA1,
                     0x12, 0x41, 0x68, 0x38, 0xDB, 0xE5, 0x72, 0x77);

static uint16_t      s_midi_chr_val_handle = 0;
static uint8_t       s_own_addr_type       = 0;
static volatile bool s_enabled             = true;
static volatile bool s_synced              = false;
static volatile bool s_connected           = false;
static volatile bool s_subscribed          = false;
static uint16_t      s_conn_handle         = BLE_HS_CONN_HANDLE_NONE;

static void start_advertising(void);

static int ble_midi_chr_access(uint16_t conn_handle, uint16_t attr_handle,
                               struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn_handle; (void)attr_handle; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        // BLE-MIDI spec: reads return empty payload
        return 0;
    }
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        // Accept incoming BLE-MIDI writes cleanly
        return 0;
    }
    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &BLE_MIDI_SVC_UUID.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid       = &BLE_MIDI_CHR_UUID.u,
                .access_cb  = ble_midi_chr_access,
                .val_handle = &s_midi_chr_val_handle,
                .flags      = BLE_GATT_CHR_F_READ |
                              BLE_GATT_CHR_F_WRITE_NO_RSP |
                              BLE_GATT_CHR_F_NOTIFY,
            },
            { 0 }
        },
    },
    { 0 }
};

static int ble_gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
        case BLE_GAP_EVENT_CONNECT:
            if (event->connect.status == 0) {
                s_connected   = true;
                s_conn_handle = event->connect.conn_handle;
                s_subscribed  = false;
                // Request ultra-low-latency 7.5-15 ms BLE connection interval
                struct ble_gap_upd_params upd = {
                    .itvl_min            = 6,   // 7.5 ms
                    .itvl_max            = 12,  // 15.0 ms
                    .latency             = 0,
                    .supervision_timeout = 200, // 2.0 s
                };
                ble_gap_update_params(s_conn_handle, &upd);
                ESP_LOGI(TAG, "BLE-MIDI peer connected (handle=%u)", s_conn_handle);
            } else {
                s_connected = false;
                if (s_enabled) start_advertising();
            }
            break;

        case BLE_GAP_EVENT_DISCONNECT:
            ESP_LOGI(TAG, "BLE-MIDI peer disconnected (reason=%d)", event->disconnect.reason);
            s_connected   = false;
            s_subscribed  = false;
            s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
            if (s_enabled) start_advertising();
            break;

        case BLE_GAP_EVENT_SUBSCRIBE:
            if (event->subscribe.attr_handle == s_midi_chr_val_handle) {
                s_subscribed = (event->subscribe.cur_notify != 0);
                ESP_LOGI(TAG, "BLE-MIDI notifications %s", s_subscribed ? "SUBSCRIBED" : "UNSUBSCRIBED");
            }
            break;

        case BLE_GAP_EVENT_ADV_COMPLETE:
            if (s_enabled && !s_connected) start_advertising();
            break;

        default:
            break;
    }
    return 0;
}

static void start_advertising(void)
{
    if (!s_synced || !s_enabled) return;

    // Adv payload: Flags + 128-bit BLE-MIDI Service UUID (fits in 31 bytes)
    struct ble_hs_adv_fields fields = {0};
    fields.flags                 = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128              = (ble_uuid128_t *)&BLE_MIDI_SVC_UUID;
    fields.num_uuids128          = 1;
    fields.uuids128_is_complete  = 1;
    ble_gap_adv_set_fields(&fields);

    // Scan Response: Complete Local Name "GuitarSynth"
    struct ble_hs_adv_fields rsp = {0};
    const char *name             = "GuitarSynth";
    rsp.name                     = (uint8_t *)name;
    rsp.name_len                 = strlen(name);
    rsp.name_is_complete         = 1;
    ble_gap_adv_rsp_set_fields(&rsp);

    struct ble_gap_adv_params adv_params = {0};
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;
    adv_params.itvl_min  = 0x0040; // 40 ms
    adv_params.itvl_max  = 0x0080; // 80 ms

    int rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                               &adv_params, ble_gap_event, NULL);
    if (rc == 0) {
        ESP_LOGI(TAG, "BLE-MIDI advertising as 'GuitarSynth'");
    }
}

static void ble_on_sync(void)
{
    ble_hs_util_ensure_addr(0);
    ble_hs_id_infer_auto(0, &s_own_addr_type);
    s_synced = true;
    if (s_enabled) {
        start_advertising();
    }
}

static void ble_host_task(void *param)
{
    (void)param;
    nimble_port_run();
    nimble_port_freertos_deinit();
}

void ble_midi_init(bool enabled)
{
    s_enabled = enabled;
    esp_err_t err = nimble_port_init();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(err));
        return;
    }

    ble_hs_cfg.sync_cb = ble_on_sync;
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set("GuitarSynth");
    ble_gatts_count_cfg(s_gatt_svcs);
    ble_gatts_add_svcs(s_gatt_svcs);

    nimble_port_freertos_init(ble_host_task);
    ESP_LOGI(TAG, "BLE-MIDI (NimBLE) initialized (enabled=%d)", enabled ? 1 : 0);
}

void ble_midi_set_enabled(bool enabled)
{
    s_enabled = enabled;
    if (!s_synced) return;
    if (enabled) {
        if (!s_connected) start_advertising();
    } else {
        ble_gap_adv_stop();
        if (s_connected && s_conn_handle != BLE_HS_CONN_HANDLE_NONE) {
            ble_gap_terminate(s_conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }
    }
}

bool ble_midi_is_enabled(void)
{
    return s_enabled;
}

int ble_midi_peer_count(void)
{
    return (s_connected && s_subscribed) ? 1 : 0;
}

void ble_midi_send_batch(const uint8_t *usb_midi_pkts, size_t count)
{
    if (!s_enabled || !s_connected || !s_subscribed || count == 0) return;

    // BLE-MIDI 1.0 packet: [header_byte, (ts_lo, status, data1, [data2])...]
    uint32_t ms = (uint32_t)(esp_timer_get_time() / 1000LL) & 0x1FFFU;
    uint8_t  hdr_hi = (uint8_t)(0x80 | ((ms >> 7) & 0x3F));
    uint8_t  ts_lo  = (uint8_t)(0x80 | (ms & 0x7F));

    uint8_t buf[64];
    size_t  pos = 0;
    buf[pos++] = hdr_hi;

    for (size_t i = 0; i < count; i++) {
        const uint8_t *p = usb_midi_pkts + i * 4;
        uint8_t cin = p[0] & 0x0F;
        uint8_t msg_len = 0;
        if (cin == 0x08 || cin == 0x09 || cin == 0x0A || cin == 0x0B || cin == 0x0E) {
            msg_len = 3;
        } else if (cin == 0x0C || cin == 0x0D) {
            msg_len = 2;
        } else if (cin == 0x0F) {
            msg_len = 1;
        } else {
            continue;
        }

        if (pos + 1 + msg_len > 20) {
            // Flush current BLE-MIDI packet to stay within default 23-byte ATT MTU
            struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, pos);
            if (om) ble_gatts_notify_custom(s_conn_handle, s_midi_chr_val_handle, om);
            pos = 0;
            buf[pos++] = hdr_hi;
        }

        buf[pos++] = ts_lo;
        buf[pos++] = p[1];
        if (msg_len >= 2) buf[pos++] = p[2];
        if (msg_len >= 3) buf[pos++] = p[3];
    }

    if (pos > 1) {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(buf, pos);
        if (om) ble_gatts_notify_custom(s_conn_handle, s_midi_chr_val_handle, om);
    }
}
