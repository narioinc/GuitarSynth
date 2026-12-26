#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_log.h"
#include "esp_err.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_ota_ops.h"
#include "esp_http_server.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "mdns.h"
#include "driver/sdio_slave.h"
#include "lwip/sockets.h"

#include "gs_link_proto.h"
#include "rtp_midi.h"
#include "ble_midi.h"

extern const char webui_html_start[] asm("_binary_webui_html_start");
extern const char webui_html_end[]   asm("_binary_webui_html_end");

static const char *TAG = "gs_c6";

// Default Wi-Fi credentials (stored in NVS; reconfigurable via Captive Portal or Web UI)
#define DEFAULT_WIFI_SSID   "CerebrumCortex"
#define DEFAULT_WIFI_PASS   "Cerebrum123"
#define AP_FALLBACK_SSID    "GuitarSynth-Setup"
#define MDNS_HOSTNAME       "guitarsynth"

// ============================================================================
// Shared State (SDIO Telemetry + Ring Log Buffer)
// ============================================================================
static gs_wire_telem_t s_telem = { .active_note = -1 };
static volatile uint32_t s_sdio_rx_cnt = 0;
static volatile int64_t  s_last_sdio_rx_us = 0;

#define LOG_RING_SIZE 2048
static char s_log_ring[LOG_RING_SIZE];
static size_t s_log_len = 0;

static void append_log_line(const char *line)
{
    size_t l = strlen(line);
    if (l == 0) return;
    if (s_log_len + l + 2 >= LOG_RING_SIZE) {
        // Keep newest half
        size_t keep = LOG_RING_SIZE / 2;
        memmove(s_log_ring, s_log_ring + (s_log_len - keep), keep);
        s_log_len = keep;
    }
    memcpy(s_log_ring + s_log_len, line, l);
    s_log_len += l;
    if (line[l - 1] != '\n') s_log_ring[s_log_len++] = '\n';
    s_log_ring[s_log_len] = '\0';
}

// ============================================================================
// 4-bit SDIO Slave Link to ESP32-P4
// ============================================================================
#define SDIO_RX_BUFS 8
#define SDIO_TX_BUFS 16

static WORD_ALIGNED_ATTR DMA_ATTR uint8_t s_rx_bufs[SDIO_RX_BUFS][GS_SDIO_BUF_SIZE];
static WORD_ALIGNED_ATTR DMA_ATTR uint8_t s_tx_bufs[SDIO_TX_BUFS][GS_SDIO_BUF_SIZE];
static bool s_tx_in_use[SDIO_TX_BUFS];
static bool s_sdio_started = false;

static void reclaim_tx_bufs(void)
{
    void *arg = NULL;
    while (sdio_slave_send_get_finished(&arg, 0) == ESP_OK) {
        uintptr_t idx = (uintptr_t)arg;
        if (idx < SDIO_TX_BUFS) s_tx_in_use[idx] = false;
    }
}

static bool sdio_send_frame(gs_msg_type_t type, const void *payload, uint16_t len)
{
    if (!s_sdio_started || sizeof(gs_frame_hdr_t) + len > GS_SDIO_BUF_SIZE) return false;
    reclaim_tx_bufs();
    int slot = -1;
    for (int i = 0; i < SDIO_TX_BUFS; i++) {
        if (!s_tx_in_use[i]) { slot = i; break; }
    }
    if (slot < 0) return false;

    gs_frame_hdr_t *hdr = (gs_frame_hdr_t *)s_tx_bufs[slot];
    hdr->magic0   = GS_PROTO_MAGIC0;
    hdr->magic1   = GS_PROTO_MAGIC1;
    hdr->type     = (uint8_t)type;
    hdr->reserved = 0;
    hdr->len      = len;
    if (payload && len > 0) {
        memcpy(s_tx_bufs[slot] + sizeof(gs_frame_hdr_t), payload, len);
    }

    size_t total = sizeof(gs_frame_hdr_t) + len;
    if (sdio_slave_send_queue(s_tx_bufs[slot], total, (void *)(uintptr_t)slot, 0) != ESP_OK) {
        return false;
    }
    s_tx_in_use[slot] = true;
    return true;
}

static char s_ip_str[20]   = "0.0.0.0";
static char s_wifi_mode[8] = "INIT";
static int  s_retry_cnt    = 0;
static int  s_last_disc_reason = 0;
static bool s_http_started = false;
static char s_wifi_ssid_used[33] = DEFAULT_WIFI_SSID;

static void sdio_slave_rx_task(void *arg)
{
    (void)arg;
    for (;;) {
        sdio_slave_buf_handle_t hdl = NULL;
        size_t rx_len = 0;
        if (sdio_slave_recv(&hdl, NULL, &rx_len, pdMS_TO_TICKS(100)) == ESP_OK && hdl) {
            uint8_t *buf = sdio_slave_recv_get_buf(hdl, &rx_len);
            if (buf && rx_len >= sizeof(gs_frame_hdr_t)) {
                const gs_frame_hdr_t *hdr = (const gs_frame_hdr_t *)buf;
                if (hdr->magic0 == GS_PROTO_MAGIC0 && hdr->magic1 == GS_PROTO_MAGIC1 &&
                    sizeof(gs_frame_hdr_t) + hdr->len <= rx_len) {
                    const uint8_t *pl = buf + sizeof(gs_frame_hdr_t);
                    s_sdio_rx_cnt++;
                    s_last_sdio_rx_us = esp_timer_get_time();
                    if (hdr->type == GS_MSG_TELEMETRY && hdr->len == sizeof(gs_wire_telem_t)) {
                        memcpy(&s_telem, pl, sizeof(gs_wire_telem_t));
                    } else if (hdr->type == GS_MSG_MIDI_BATCH && hdr->len >= 4) {
                        size_t cnt = hdr->len / 4;
                        rtp_midi_send_batch(pl, cnt);
                        ble_midi_send_batch(pl, cnt);
                    } else if (hdr->type == GS_MSG_LOG && hdr->len > 0) {
                        char tmp[256];
                        size_t n = hdr->len < sizeof(tmp) - 1 ? hdr->len : sizeof(tmp) - 1;
                        memcpy(tmp, pl, n);
                        tmp[n] = '\0';
                        append_log_line(tmp);
                    }
                    // Send periodic C6 Wi-Fi/HTTP status heartbeat to P4 console every ~5s
                    if ((s_sdio_rx_cnt % 100) == 15) {
                        char hb[160];
                        snprintf(hb, sizeof(hb), "[C6] mode=%s ip=%s ssid='%s' http=%d retries=%d disc=%d",
                                 s_wifi_mode, s_ip_str, s_wifi_ssid_used,
                                 s_http_started ? 1 : 0, s_retry_cnt, s_last_disc_reason);
                        sdio_send_frame(GS_MSG_LOG, hb, (uint16_t)strlen(hb));
                    }
                }
            }
            sdio_slave_recv_load_buf(hdl);
        }
    }
}

static void init_sdio_slave(void)
{
    sdio_slave_config_t cfg = {
        .sending_mode     = SDIO_SLAVE_SEND_PACKET,
        .send_queue_size  = SDIO_TX_BUFS,
        .recv_buffer_size = GS_SDIO_BUF_SIZE,
    };
    if (sdio_slave_initialize(&cfg) != ESP_OK) {
        ESP_LOGE(TAG, "sdio_slave_initialize failed");
        return;
    }
    for (int i = 0; i < SDIO_RX_BUFS; i++) {
        sdio_slave_buf_handle_t hdl = sdio_slave_recv_register_buf(s_rx_bufs[i]);
        ESP_ERROR_CHECK(sdio_slave_recv_load_buf(hdl));
    }
    sdio_slave_set_host_intena(SDIO_SLAVE_HOSTINT_SEND_NEW_PACKET);
    ESP_ERROR_CHECK(sdio_slave_start());
    s_sdio_started = true;
    xTaskCreate(sdio_slave_rx_task, "sdio_rx", 4096, NULL, 10, NULL);
    ESP_LOGI(TAG, "SDIO Slave online");
}

// ============================================================================
// Wi-Fi Manager (STA + AP Captive Portal Fallback + mDNS guitarsynth.local)
// ============================================================================
static EventGroupHandle_t s_wifi_ev;
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = (wifi_event_sta_disconnected_t *)data;
        s_last_disc_reason = d ? d->reason : -1;
        if (s_retry_cnt < 10) {
            s_retry_cnt++;
            esp_wifi_connect();
        } else {
            xEventGroupSetBits(s_wifi_ev, WIFI_FAIL_BIT);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *ev = (ip_event_got_ip_t *)data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&ev->ip_info.ip));
        strcpy(s_wifi_mode, "STA");
        s_retry_cnt = 0;
        xEventGroupSetBits(s_wifi_ev, WIFI_CONNECTED_BIT);
        ESP_LOGI(TAG, "Connected to Wi-Fi! IP: %s (http://%s.local)", s_ip_str, MDNS_HOSTNAME);
    }
}

// Minimal Captive Portal DNS server (only active in AP fallback mode)
static void captive_dns_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock < 0) vTaskDelete(NULL);

    struct sockaddr_in addr = { .sin_family = AF_INET, .sin_port = htons(53), .sin_addr.s_addr = INADDR_ANY };
    bind(sock, (struct sockaddr *)&addr, sizeof(addr));

    uint8_t buf[256];
    for (;;) {
        struct sockaddr_in cli;
        socklen_t clilen = sizeof(cli);
        int len = recvfrom(sock, buf, sizeof(buf) - 16, 0, (struct sockaddr *)&cli, &clilen);
        if (len > 12) {
            buf[2] = 0x81; buf[3] = 0x80; // Standard response, no error
            buf[7] = 1;                   // 1 answer
            // Append pointer to query name + Type A + Class IN + TTL 60 + 192.168.4.1
            static const uint8_t ans[16] = {
                0xC0, 0x0C, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00,
                0x00, 0x3C, 0x00, 0x04, 192, 168, 4, 1
            };
            memcpy(buf + len, ans, sizeof(ans));
            sendto(sock, buf, len + sizeof(ans), 0, (struct sockaddr *)&cli, clilen);
        }
    }
}

static void start_mdns(void)
{
    ESP_ERROR_CHECK(mdns_init());
    ESP_ERROR_CHECK(mdns_hostname_set(MDNS_HOSTNAME));
    ESP_ERROR_CHECK(mdns_instance_name_set("GuitarSynth"));
    mdns_service_add("GuitarSynth Web UI", "_http", "_tcp", 80, NULL, 0);
    mdns_service_add("GuitarSynth", "_apple-midi", "_udp", 5004, NULL, 0);
    ESP_LOGI(TAG, "mDNS active: http://%s.local (+ _apple-midi._udp:5004)", MDNS_HOSTNAME);
}

static void init_wifi(void)
{
    s_wifi_ev = xEventGroupCreate();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL));

    // Load SSID/PASS from NVS, defaulting to CerebrumCortex / Cerebrum123
    char ssid[33] = DEFAULT_WIFI_SSID;
    char pass[65] = DEFAULT_WIFI_PASS;
    nvs_handle_t nvs;
    if (nvs_open("wifi_cfg", NVS_READONLY, &nvs) == ESP_OK) {
        size_t sl = sizeof(ssid), pl = sizeof(pass);
        if (nvs_get_str(nvs, "ssid", ssid, &sl) != ESP_OK) strcpy(ssid, DEFAULT_WIFI_SSID);
        if (nvs_get_str(nvs, "pass", pass, &pl) != ESP_OK) strcpy(pass, DEFAULT_WIFI_PASS);
        nvs_close(nvs);
    }

    wifi_config_t sta_cfg = {0};
    snprintf(s_wifi_ssid_used, sizeof(s_wifi_ssid_used), "%s", ssid);
    snprintf((char *)sta_cfg.sta.ssid, sizeof(sta_cfg.sta.ssid), "%s", ssid);
    snprintf((char *)sta_cfg.sta.password, sizeof(sta_cfg.sta.password), "%s", pass);
    sta_cfg.sta.threshold.authmode = WIFI_AUTH_OPEN;

    ESP_LOGI(TAG, "Connecting Wi-Fi STA to '%s'...", ssid);
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    EventBits_t bits = xEventGroupWaitBits(s_wifi_ev, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                           pdFALSE, pdFALSE, pdMS_TO_TICKS(15000));
    if (bits & WIFI_CONNECTED_BIT) {
        start_mdns();
        char msg[128];
        snprintf(msg, sizeof(msg), "[C6] Wi-Fi STA connected -> http://%s (http://guitarsynth.local)", s_ip_str);
        append_log_line(msg);
        sdio_send_frame(GS_MSG_LOG, msg, (uint16_t)strlen(msg));
    } else {
        // Fallback to AP + Captive Portal!
        ESP_LOGW(TAG, "STA connect failed; starting AP Captive Portal '%s'", AP_FALLBACK_SSID);
        wifi_config_t ap_cfg = {
            .ap = {
                .ssid = AP_FALLBACK_SSID,
                .ssid_len = strlen(AP_FALLBACK_SSID),
                .channel = 1,
                .max_connection = 4,
                .authmode = WIFI_AUTH_OPEN,
            },
        };
        esp_wifi_stop();
        ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));
        ESP_ERROR_CHECK(esp_wifi_start());
        strcpy(s_wifi_mode, "AP");
        strcpy(s_ip_str, "192.168.4.1");
        xTaskCreate(captive_dns_task, "dns_cp", 3072, NULL, 3, NULL);
        start_mdns();
        const char *ap_msg = "[C6] AP Captive Portal active: GuitarSynth-Setup (http://192.168.4.1)";
        append_log_line(ap_msg);
        sdio_send_frame(GS_MSG_LOG, ap_msg, (uint16_t)strlen(ap_msg));
    }
}

// ============================================================================
// HTTP Server: Web UI + REST API + Captive Portal + Wireless C6 OTA
// ============================================================================
static void delayed_reboot_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(500));
    esp_restart();
}

static esp_err_t index_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store, no-cache, must-revalidate");
    return httpd_resp_send(req, webui_html_start, webui_html_end - webui_html_start - 1);
}

static bool json_get_num(const char *json, const char *key, double *out)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    *out = strtod(p + 1, NULL);
    return true;
}

static bool json_get_str(const char *json, const char *key, char *out, size_t max_len)
{
    char pat[48];
    snprintf(pat, sizeof(pat), "\"%s\"", key);
    const char *p = strstr(json, pat);
    if (!p) return false;
    p = strchr(p + strlen(pat), ':');
    if (!p) return false;
    p = strchr(p, '"');
    if (!p) return false;
    p++;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < max_len) {
        out[i++] = *p++;
    }
    out[i] = '\0';
    return true;
}

static esp_err_t status_get_handler(httpd_req_t *req)
{
    bool sdio_ok = (s_sdio_rx_cnt > 0) && ((esp_timer_get_time() - s_last_sdio_rx_us) < 2000000);
    // Escape log newlines for JSON string
    static char esc_logs[LOG_RING_SIZE + 256];
    size_t ei = 0;
    for (size_t i = 0; i < s_log_len && ei + 3 < sizeof(esc_logs); i++) {
        char c = s_log_ring[i];
        if (c == '\n') { esc_logs[ei++] = '\\'; esc_logs[ei++] = 'n'; }
        else if (c == '"' || c == '\\') { esc_logs[ei++] = '\\'; esc_logs[ei++] = c; }
        else if ((unsigned char)c >= 0x20) { esc_logs[ei++] = c; }
    }
    esc_logs[ei] = '\0';

    char poly_arr[64] = "[]";
    if (s_telem.poly_count > 0) {
        int po = snprintf(poly_arr, sizeof(poly_arr), "[");
        for (int i = 0; i < s_telem.poly_count && i < 6; i++) {
            po += snprintf(poly_arr + po, sizeof(poly_arr) - po, "%s%u", i ? "," : "", (unsigned)s_telem.poly_notes[i]);
        }
        snprintf(poly_arr + po, sizeof(poly_arr) - po, "]");
    }

    char seq_arr[96] = "[0,0,12,0,7,0,12,0,5,0,12,0,7,10,12,7]";
    {
        int so = snprintf(seq_arr, sizeof(seq_arr), "[");
        for (int i = 0; i < 16; i++) {
            so += snprintf(seq_arr + so, sizeof(seq_arr) - so, "%s%d", i ? "," : "", (int)s_telem.params.seq_offsets[i]);
        }
        snprintf(seq_arr + so, sizeof(seq_arr) - so, "]");
    }

    static char resp[LOG_RING_SIZE + 2304];
    int n = snprintf(resp, sizeof(resp),
        "{\"sdio_ok\":%s,\"wifi_mode\":\"%s\",\"ip\":\"%s\","
        "\"nux_streaming\":%s,\"midi_mounted\":%s,\"sustain_hold\":%s,\"calib_busy\":%s,"
        "\"ble_midi_en\":%u,\"rtp_midi_en\":%u,\"ble_peers\":%d,\"rtp_peers\":%d,"
        "\"rms\":%.5f,\"peak\":%.5f,\"detected_hz\":%.2f,\"clarity\":%.3f,\"cents_offset\":%.1f,"
        "\"active_note\":%d,\"active_scale\":%u,\"timbre_brightness\":%u,\"poly_notes\":%s,"
        "\"looper_state\":%u,\"ext_clk_bpm\":%u,\"looper_events\":%u,\"seq_cur_step\":%u,"
        "\"dsp_us_last\":%lu,\"dsp_us_max\":%lu,"
        "\"usb_isoc_pkts\":%lu,\"usb_isoc_errors\":%lu,\"midi_tx_count\":%lu,"
        "\"raw_l_peak\":%ld,\"raw_r_peak\":%ld,"
        "\"params\":{\"mode\":%u,\"input_chan\":%u,\"midi_channel\":%u,\"pitch_bend_range\":%u,"
        "\"expr_cc_num\":%u,\"transpose_semis\":%d,\"harmony_semi\":%d,\"vel_curve\":%u,"
        "\"timbre_cc_en\":%u,\"scale_en\":%u,\"scale_root\":%u,\"scale_type\":%u,"
        "\"arp_en\":%u,\"arp_bpm\":%u,\"arp_pattern\":%u,\"arp_octaves\":%u,\"arp_div\":%u,"
        "\"arp_swing\":%u,\"arp_gate_pct\":%u,\"arp_ratchet_en\":%u,\"arp_ext_clk_en\":%u,"
        "\"hum_notch_hz\":%u,\"subhop_en\":%u,\"chord_mode\":%u,\"chord_voicing\":%u,"
        "\"split_en\":%u,\"split_note\":%u,\"split_high_ch\":%u,\"looper_bars\":%u,"
        "\"looper_track\":%u,\"looper_mute_mask\":%u,\"hw_pedal_en\":%u,\"pickup_type\":%u,"
        "\"mpe_en\":%u,\"seq_en\":%u,\"seq_gate_mask\":%u,\"seq_accent_mask\":%u,\"seq_offsets\":%s,"
        "\"active_slot\":%u,"
        "\"gate_open_rms\":%.4f,\"gate_close_rms\":%.4f,"
        "\"onset_ratio\":%.2f,\"clarity_thresh\":%.3f},"
        "\"logs\":\"%s\"}",
        sdio_ok ? "true" : "false", s_wifi_mode, s_ip_str,
        (s_telem.flags & 0x01) ? "true" : "false",
        (s_telem.flags & 0x02) ? "true" : "false",
        (s_telem.flags & 0x04) ? "true" : "false",
        (s_telem.flags & 0x08) ? "true" : "false",
        ble_midi_is_enabled() ? 1U : 0U,
        rtp_midi_is_enabled() ? 1U : 0U,
        ble_midi_peer_count(),
        rtp_midi_peer_count(),
        s_telem.rms, s_telem.peak, s_telem.detected_hz, s_telem.clarity, s_telem.cents_offset,
        (int)s_telem.active_note, (unsigned)s_telem.active_scale,
        (unsigned)s_telem.timbre_brightness, poly_arr,
        (unsigned)s_telem.looper_state, (unsigned)s_telem.ext_clk_bpm, (unsigned)s_telem.looper_events,
        (unsigned)s_telem.seq_cur_step,
        (unsigned long)s_telem.dsp_us_last, (unsigned long)s_telem.dsp_us_max,
        (unsigned long)s_telem.usb_isoc_pkts, (unsigned long)s_telem.usb_isoc_errors,
        (unsigned long)s_telem.midi_tx_count,
        (long)s_telem.raw_l_peak, (long)s_telem.raw_r_peak,
        (unsigned)s_telem.params.mode, (unsigned)s_telem.params.input_chan,
        (unsigned)s_telem.params.midi_channel, (unsigned)s_telem.params.pitch_bend_range,
        (unsigned)s_telem.params.expr_cc_num,
        (int)s_telem.params.transpose_semis, (int)s_telem.params.harmony_semi,
        (unsigned)s_telem.params.vel_curve,
        (unsigned)s_telem.params.timbre_cc_en, (unsigned)s_telem.params.scale_en,
        (unsigned)s_telem.params.scale_root, (unsigned)s_telem.params.scale_type,
        (unsigned)s_telem.params.arp_en, (unsigned)s_telem.params.arp_bpm,
        (unsigned)s_telem.params.arp_pattern, (unsigned)s_telem.params.arp_octaves,
        (unsigned)s_telem.params.arp_div,
        (unsigned)s_telem.params.arp_swing, (unsigned)s_telem.params.arp_gate_pct,
        (unsigned)s_telem.params.arp_ratchet_en, (unsigned)s_telem.params.arp_ext_clk_en,
        (unsigned)s_telem.params.hum_notch_hz,
        (unsigned)s_telem.params.subhop_en, (unsigned)s_telem.params.chord_mode,
        (unsigned)s_telem.params.chord_voicing, (unsigned)s_telem.params.split_en,
        (unsigned)s_telem.params.split_note, (unsigned)s_telem.params.split_high_ch,
        (unsigned)s_telem.params.looper_bars,
        (unsigned)s_telem.params.looper_track, (unsigned)s_telem.params.looper_mute_mask,
        (unsigned)s_telem.params.hw_pedal_en, (unsigned)s_telem.params.pickup_type,
        (unsigned)s_telem.params.mpe_en, (unsigned)s_telem.params.seq_en,
        (unsigned)s_telem.params.seq_gate_mask, (unsigned)s_telem.params.seq_accent_mask, seq_arr,
        (unsigned)s_telem.params.active_slot,
        s_telem.params.gate_open_rms, s_telem.params.gate_close_rms,
        s_telem.params.onset_ratio, s_telem.params.clarity_thresh,
        esc_logs);

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, resp, n);
}

static esp_err_t cmd_post_handler(httpd_req_t *req)
{
    char q[32] = {0}, val[8] = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "id", val, sizeof(val)) == ESP_OK) {
        uint8_t cmd = (uint8_t)atoi(val);
        sdio_send_frame(GS_MSG_CMD, &cmd, 1);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t slot_post_handler(httpd_req_t *req)
{
    char q[48] = {0}, op_s[8] = {0}, sl_s[8] = {0};
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK &&
        httpd_query_key_value(q, "op", op_s, sizeof(op_s)) == ESP_OK &&
        httpd_query_key_value(q, "slot", sl_s, sizeof(sl_s)) == ESP_OK) {
        uint8_t pl[2] = { (uint8_t)atoi(op_s), (uint8_t)atoi(sl_s) };
        sdio_send_frame(GS_MSG_SLOT_OP, pl, 2);
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t params_post_handler(httpd_req_t *req)
{
    char body[1024] = {0};
    int len = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    int r = httpd_req_recv(req, body, len);
    if (r > 0) {
        gs_wire_params_t wp = s_telem.params;
        double v;
        if (json_get_num(body, "mode", &v))             wp.mode = (uint8_t)v;
        if (json_get_num(body, "input_chan", &v))       wp.input_chan = (uint8_t)v;
        if (json_get_num(body, "midi_channel", &v))     wp.midi_channel = (uint8_t)v;
        if (json_get_num(body, "pitch_bend_range", &v)) wp.pitch_bend_range = (uint8_t)v;
        if (json_get_num(body, "expr_cc_num", &v))      wp.expr_cc_num = (uint8_t)v;
        if (json_get_num(body, "transpose_semis", &v))  wp.transpose_semis = (int8_t)v;
        if (json_get_num(body, "harmony_semi", &v))     wp.harmony_semi = (int8_t)v;
        if (json_get_num(body, "vel_curve", &v))        wp.vel_curve = (uint8_t)v;
        if (json_get_num(body, "timbre_cc_en", &v))     wp.timbre_cc_en = (uint8_t)v;
        if (json_get_num(body, "scale_en", &v))         wp.scale_en = (uint8_t)v;
        if (json_get_num(body, "scale_root", &v))       wp.scale_root = (uint8_t)v;
        if (json_get_num(body, "chord_mode", &v))       wp.chord_mode = (uint8_t)v;
        if (json_get_num(body, "chord_voicing", &v))    wp.chord_voicing = (uint8_t)v;
        if (json_get_num(body, "scale_type", &v))       wp.scale_type = (uint8_t)v;
        if (json_get_num(body, "arp_en", &v))           wp.arp_en = (uint8_t)v;
        if (json_get_num(body, "arp_bpm", &v))          wp.arp_bpm = (uint8_t)v;
        if (json_get_num(body, "arp_pattern", &v))      wp.arp_pattern = (uint8_t)v;
        if (json_get_num(body, "arp_octaves", &v))      wp.arp_octaves = (uint8_t)v;
        if (json_get_num(body, "arp_div", &v))          wp.arp_div = (uint8_t)v;
        if (json_get_num(body, "arp_swing", &v))        wp.arp_swing = (uint8_t)v;
        if (json_get_num(body, "arp_gate_pct", &v))     wp.arp_gate_pct = (uint8_t)v;
        if (json_get_num(body, "arp_ratchet_en", &v))   wp.arp_ratchet_en = (uint8_t)v;
        if (json_get_num(body, "arp_ext_clk_en", &v))   wp.arp_ext_clk_en = (uint8_t)v;
        if (json_get_num(body, "hum_notch_hz", &v))     wp.hum_notch_hz = (uint8_t)v;
        if (json_get_num(body, "subhop_en", &v))        wp.subhop_en = (uint8_t)v;
        if (json_get_num(body, "split_en", &v))         wp.split_en = (uint8_t)v;
        if (json_get_num(body, "split_note", &v))       wp.split_note = (uint8_t)v;
        if (json_get_num(body, "split_high_ch", &v))    wp.split_high_ch = (uint8_t)v;
        if (json_get_num(body, "looper_bars", &v))      wp.looper_bars = (uint8_t)v;
        if (json_get_num(body, "looper_track", &v))     wp.looper_track = (uint8_t)v;
        if (json_get_num(body, "looper_mute_mask", &v)) wp.looper_mute_mask = (uint8_t)v;
        if (json_get_num(body, "hw_pedal_en", &v))      wp.hw_pedal_en = (uint8_t)v;
        if (json_get_num(body, "pickup_type", &v))      wp.pickup_type = (uint8_t)v;
        if (json_get_num(body, "mpe_en", &v))           wp.mpe_en = (uint8_t)v;
        if (json_get_num(body, "seq_en", &v))           wp.seq_en = (uint8_t)v;
        if (json_get_num(body, "seq_gate_mask", &v))    wp.seq_gate_mask = (uint16_t)v;
        if (json_get_num(body, "seq_accent_mask", &v))  wp.seq_accent_mask = (uint16_t)v;
        const char *sa = strstr(body, "\"seq_offsets\"");
        if (sa) {
            const char *br = strchr(sa, '[');
            if (br) {
                br++;
                for (int i = 0; i < 16 && *br; i++) {
                    char *endp = NULL;
                    long val = strtol(br, &endp, 10);
                    if (endp == br) break;
                    if (val < -12) val = -12;
                    if (val >  12) val =  12;
                    wp.seq_offsets[i] = (int8_t)val;
                    br = endp;
                    while (*br == ',' || *br == ' ') br++;
                }
            }
        }
        if (json_get_num(body, "gate_open_rms", &v))    wp.gate_open_rms = (float)v;
        if (json_get_num(body, "gate_close_rms", &v))   wp.gate_close_rms = (float)v;
        if (json_get_num(body, "onset_ratio", &v))      wp.onset_ratio = (float)v;
        if (json_get_num(body, "clarity_thresh", &v))   wp.clarity_thresh = (float)v;
        sdio_send_frame(GS_MSG_SET_PARAMS, &wp, sizeof(wp));
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t wireless_post_handler(httpd_req_t *req)
{
    char body[160] = {0};
    int len = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    if (httpd_req_recv(req, body, len) > 0) {
        double v;
        nvs_handle_t nvs;
        bool has_nvs = (nvs_open("wmidi_cfg", NVS_READWRITE, &nvs) == ESP_OK);
        if (json_get_num(body, "ble_midi_en", &v)) {
            bool en = (v != 0);
            ble_midi_set_enabled(en);
            if (has_nvs) nvs_set_u8(nvs, "ble_en", en ? 1 : 0);
        }
        if (json_get_num(body, "rtp_midi_en", &v)) {
            bool en = (v != 0);
            rtp_midi_set_enabled(en);
            if (has_nvs) nvs_set_u8(nvs, "rtp_en", en ? 1 : 0);
        }
        if (has_nvs) {
            nvs_commit(nvs);
            nvs_close(nvs);
        }
    }
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, "{\"ok\":true}", HTTPD_RESP_USE_STRLEN);
}

static esp_err_t wifi_post_handler(httpd_req_t *req)
{
    char body[256] = {0};
    int len = req->content_len < (int)sizeof(body) - 1 ? req->content_len : (int)sizeof(body) - 1;
    if (httpd_req_recv(req, body, len) > 0) {
        char ssid[33] = {0}, pass[65] = {0};
        if (json_get_str(body, "ssid", ssid, sizeof(ssid)) && ssid[0] != '\0') {
            json_get_str(body, "pass", pass, sizeof(pass));
            nvs_handle_t nvs;
            if (nvs_open("wifi_cfg", NVS_READWRITE, &nvs) == ESP_OK) {
                nvs_set_str(nvs, "ssid", ssid);
                nvs_set_str(nvs, "pass", pass);
                nvs_commit(nvs);
                nvs_close(nvs);
            }
        }
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true,\"rebooting\":true}", HTTPD_RESP_USE_STRLEN);
    xTaskCreate(delayed_reboot_task, "reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t ota_c6_post_handler(httpd_req_t *req)
{
    if (req->content_len <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Empty body");
        return ESP_FAIL;
    }
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "No OTA partition");
        return ESP_FAIL;
    }
    esp_ota_handle_t ota = 0;
    if (esp_ota_begin(part, (size_t)req->content_len, &ota) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "esp_ota_begin failed");
        return ESP_FAIL;
    }

    uint8_t buf[1024];
    int rem = req->content_len;
    while (rem > 0) {
        int r = httpd_req_recv(req, (char *)buf, rem < (int)sizeof(buf) ? rem : (int)sizeof(buf));
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            esp_ota_abort(ota);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Recv failed");
            return ESP_FAIL;
        }
        if (esp_ota_write(ota, buf, (size_t)r) != ESP_OK) {
            esp_ota_abort(ota);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Write failed");
            return ESP_FAIL;
        }
        rem -= r;
    }

    if (esp_ota_end(ota) != ESP_OK || esp_ota_set_boot_partition(part) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "OTA verify failed");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"ok\":true,\"rebooting\":true}", HTTPD_RESP_USE_STRLEN);
    xTaskCreate(delayed_reboot_task, "ota_reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t captive_redirect_handler(httpd_req_t *req, httpd_err_code_t err)
{
    (void)err;
    httpd_resp_set_status(req, "302 Temporary Redirect");
    httpd_resp_set_hdr(req, "Location", "/");
    httpd_resp_send(req, NULL, 0);
    return ESP_OK;
}

static void start_http_server(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 12;
    cfg.stack_size = 6144;
    httpd_handle_t srv = NULL;
    ESP_ERROR_CHECK(httpd_start(&srv, &cfg));

    static const httpd_uri_t u_idx  = { .uri = "/",             .method = HTTP_GET,  .handler = index_get_handler };
    static const httpd_uri_t u_stat = { .uri = "/api/status",   .method = HTTP_GET,  .handler = status_get_handler };
    static const httpd_uri_t u_cmd  = { .uri = "/api/cmd",      .method = HTTP_POST, .handler = cmd_post_handler };
    static const httpd_uri_t u_slot = { .uri = "/api/slot",     .method = HTTP_POST, .handler = slot_post_handler };
    static const httpd_uri_t u_prm  = { .uri = "/api/params",   .method = HTTP_POST, .handler = params_post_handler };
    static const httpd_uri_t u_wles = { .uri = "/api/wireless", .method = HTTP_POST, .handler = wireless_post_handler };
    static const httpd_uri_t u_wifi = { .uri = "/api/wifi",     .method = HTTP_POST, .handler = wifi_post_handler };
    static const httpd_uri_t u_ota  = { .uri = "/api/ota/c6",   .method = HTTP_POST, .handler = ota_c6_post_handler };

    httpd_register_uri_handler(srv, &u_idx);
    httpd_register_uri_handler(srv, &u_stat);
    httpd_register_uri_handler(srv, &u_cmd);
    httpd_register_uri_handler(srv, &u_slot);
    httpd_register_uri_handler(srv, &u_prm);
    httpd_register_uri_handler(srv, &u_wles);
    httpd_register_uri_handler(srv, &u_wifi);
    httpd_register_uri_handler(srv, &u_ota);
    httpd_register_err_handler(srv, HTTPD_404_NOT_FOUND, captive_redirect_handler);
    s_http_started = true;
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }
    // Mark newly OTA-booted image valid so rollback doesn't revert it
    esp_ota_mark_app_valid_cancel_rollback();

    uint8_t ble_en = 1, rtp_en = 1;
    nvs_handle_t wnvs;
    if (nvs_open("wmidi_cfg", NVS_READONLY, &wnvs) == ESP_OK) {
        nvs_get_u8(wnvs, "ble_en", &ble_en);
        nvs_get_u8(wnvs, "rtp_en", &rtp_en);
        nvs_close(wnvs);
    }

    init_sdio_slave();
    init_wifi();
    rtp_midi_init(rtp_en != 0);
    ble_midi_init(ble_en != 0);
    start_http_server();
    ESP_LOGI(TAG, "GuitarSynth Wireless MIDI (BLE + RTP-MIDI) & Web UI ready!");
}
