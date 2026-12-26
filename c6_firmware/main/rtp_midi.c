#include "rtp_midi.h"

#include <string.h>
#include <arpa/inet.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "lwip/sockets.h"

static const char *TAG = "gs_rtpmidi";

#define RTP_MIDI_CTRL_PORT  5004
#define RTP_MIDI_DATA_PORT  5005
#define RTP_MIDI_MAX_PEERS  4
#define RTP_MIDI_SSRC       0x4753594EU  // "GSYN"
#define RTP_MIDI_NAME       "GuitarSynth"

typedef struct {
    bool               active;
    uint32_t           ssrc;
    struct sockaddr_in ctrl_addr;
    struct sockaddr_in data_addr;
    bool               has_data_addr;
    int64_t            last_seen_us;
} rtp_peer_t;

static rtp_peer_t s_peers[RTP_MIDI_MAX_PEERS];
static int        s_ctrl_sock = -1;
static int        s_data_sock = -1;
static uint16_t   s_seq_num   = 1;
static volatile bool s_enabled = true;

static uint32_t rtp_now_10khz(void)
{
    return (uint32_t)(esp_timer_get_time() / 100LL);
}

static uint64_t rtp_now_10khz_64(void)
{
    return (uint64_t)(esp_timer_get_time() / 100LL);
}

static void write_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)(v);
}

static uint32_t read_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void write_be64(uint8_t *p, uint64_t v)
{
    write_be32(p,     (uint32_t)(v >> 32));
    write_be32(p + 4, (uint32_t)(v & 0xFFFFFFFFU));
}

static rtp_peer_t *find_or_alloc_peer(uint32_t ssrc, const struct sockaddr_in *addr, bool is_data)
{
    int64_t now = esp_timer_get_time();
    rtp_peer_t *free_slot = NULL;
    for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) {
        if (s_peers[i].active) {
            if (s_peers[i].ssrc == ssrc ||
                (s_peers[i].ctrl_addr.sin_addr.s_addr == addr->sin_addr.s_addr &&
                 ((is_data && s_peers[i].data_addr.sin_port == addr->sin_port) ||
                  (!is_data && s_peers[i].ctrl_addr.sin_port == addr->sin_port)))) {
                s_peers[i].last_seen_us = now;
                return &s_peers[i];
            }
            if ((now - s_peers[i].last_seen_us) > 90000000LL) {
                s_peers[i].active = false;
                if (!free_slot) free_slot = &s_peers[i];
            }
        } else if (!free_slot) {
            free_slot = &s_peers[i];
        }
    }
    if (free_slot) {
        memset(free_slot, 0, sizeof(*free_slot));
        free_slot->active       = true;
        free_slot->ssrc         = ssrc;
        free_slot->last_seen_us = now;
    }
    return free_slot;
}

static void send_apple_ok(int sock, const struct sockaddr_in *to, uint32_t initiator_token)
{
    uint8_t resp[16 + sizeof(RTP_MIDI_NAME)];
    resp[0] = 0xFF;
    resp[1] = 0xFF;
    resp[2] = 'O';
    resp[3] = 'K';
    write_be32(resp + 4, 2); // AppleMIDI protocol v2
    write_be32(resp + 8, initiator_token);
    write_be32(resp + 12, RTP_MIDI_SSRC);
    memcpy(resp + 16, RTP_MIDI_NAME, sizeof(RTP_MIDI_NAME)); // includes NUL
    sendto(sock, resp, sizeof(resp), 0, (const struct sockaddr *)to, sizeof(*to));
}

static void handle_apple_pkt(int sock, bool is_data, const uint8_t *buf, int len,
                             const struct sockaddr_in *from)
{
    if (len < 12 || buf[0] != 0xFF || buf[1] != 0xFF) return;
    uint16_t cmd = ((uint16_t)buf[2] << 8) | buf[3];

    if (cmd == (('I' << 8) | 'N') && len >= 16) {
        // Invitation: [FFFF "IN" ver(4) token(4) ssrc(4) name...]
        uint32_t token = read_be32(buf + 8);
        uint32_t ssrc  = read_be32(buf + 12);
        rtp_peer_t *p = find_or_alloc_peer(ssrc, from, is_data);
        if (p) {
            p->ssrc = ssrc;
            if (is_data) {
                p->data_addr     = *from;
                p->has_data_addr = true;
            } else {
                p->ctrl_addr = *from;
            }
            send_apple_ok(sock, from, token);
            ESP_LOGI(TAG, "RTP-MIDI %s peer connected (ssrc=0x%08lx)",
                     is_data ? "DATA" : "CTRL", (unsigned long)ssrc);
        }
    } else if (cmd == (('C' << 8) | 'K') && len >= 36) {
        // Clock Sync: [FFFF "CK" ssrc(4) count(1) pad(3) ts1(8) ts2(8) ts3(8)]
        uint32_t ssrc  = read_be32(buf + 4);
        uint8_t  count = buf[8];
        rtp_peer_t *p = find_or_alloc_peer(ssrc, from, is_data);
        if (p && is_data) {
            p->data_addr     = *from;
            p->has_data_addr = true;
        }
        if (count == 0) {
            uint8_t reply[36];
            memcpy(reply, buf, 36);
            write_be32(reply + 4, RTP_MIDI_SSRC);
            reply[8] = 1;
            write_be64(reply + 20, rtp_now_10khz_64());
            sendto(sock, reply, sizeof(reply), 0, (const struct sockaddr *)from, sizeof(*from));
        }
    } else if (cmd == (('B' << 8) | 'Y') && len >= 16) {
        uint32_t ssrc = read_be32(buf + 12);
        for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) {
            if (s_peers[i].active && s_peers[i].ssrc == ssrc) {
                s_peers[i].active = false;
                ESP_LOGI(TAG, "RTP-MIDI peer disconnected (ssrc=0x%08lx)", (unsigned long)ssrc);
            }
        }
    }
}

static void rtp_midi_task(void *arg)
{
    (void)arg;
    uint8_t buf[256];
    for (;;) {
        fd_set rfds;
        FD_ZERO(&rfds);
        int maxfd = -1;
        if (s_ctrl_sock >= 0) { FD_SET(s_ctrl_sock, &rfds); if (s_ctrl_sock > maxfd) maxfd = s_ctrl_sock; }
        if (s_data_sock >= 0) { FD_SET(s_data_sock, &rfds); if (s_data_sock > maxfd) maxfd = s_data_sock; }
        if (maxfd < 0) {
            vTaskDelay(pdMS_TO_TICKS(200));
            continue;
        }
        struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
        int r = select(maxfd + 1, &rfds, NULL, NULL, &tv);
        if (r <= 0) continue;

        struct sockaddr_in from;
        socklen_t fromlen = sizeof(from);
        if (s_ctrl_sock >= 0 && FD_ISSET(s_ctrl_sock, &rfds)) {
            int n = recvfrom(s_ctrl_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fromlen);
            if (n > 0 && s_enabled) handle_apple_pkt(s_ctrl_sock, false, buf, n, &from);
        }
        if (s_data_sock >= 0 && FD_ISSET(s_data_sock, &rfds)) {
            fromlen = sizeof(from);
            int n = recvfrom(s_data_sock, buf, sizeof(buf), 0, (struct sockaddr *)&from, &fromlen);
            if (n > 0 && s_enabled) handle_apple_pkt(s_data_sock, true, buf, n, &from);
        }
    }
}

static int bind_udp_port(uint16_t port)
{
    int s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s < 0) return -1;
    int reuse = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in addr = {
        .sin_family      = AF_INET,
        .sin_port        = htons(port),
        .sin_addr.s_addr = INADDR_ANY,
    };
    if (bind(s, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        close(s);
        return -1;
    }
    return s;
}

void rtp_midi_init(bool enabled)
{
    s_enabled   = enabled;
    s_ctrl_sock = bind_udp_port(RTP_MIDI_CTRL_PORT);
    s_data_sock = bind_udp_port(RTP_MIDI_DATA_PORT);
    if (s_ctrl_sock >= 0 && s_data_sock >= 0) {
        xTaskCreate(rtp_midi_task, "rtp_midi", 4096, NULL, 7, NULL);
        ESP_LOGI(TAG, "RTP-MIDI (AppleMIDI) listening on UDP %d/%d",
                 RTP_MIDI_CTRL_PORT, RTP_MIDI_DATA_PORT);
    } else {
        ESP_LOGE(TAG, "Failed to bind RTP-MIDI UDP sockets");
    }
}

void rtp_midi_set_enabled(bool enabled)
{
    s_enabled = enabled;
    if (!enabled) {
        for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) s_peers[i].active = false;
    }
}

bool rtp_midi_is_enabled(void)
{
    return s_enabled;
}

int rtp_midi_peer_count(void)
{
    int c = 0;
    for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) {
        if (s_peers[i].active && s_peers[i].has_data_addr) c++;
    }
    return c;
}

void rtp_midi_send_batch(const uint8_t *usb_midi_pkts, size_t count)
{
    if (!s_enabled || s_data_sock < 0 || count == 0) return;

    bool any_peer = false;
    for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) {
        if (s_peers[i].active && s_peers[i].has_data_addr) { any_peer = true; break; }
    }
    if (!any_peer) return;

    // Build MIDI command list (RFC 6295 Section 3)
    uint8_t midi_buf[160];
    size_t  mlen = 0;
    for (size_t i = 0; i < count && mlen + 4 < sizeof(midi_buf); i++) {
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
        if (mlen > 0) midi_buf[mlen++] = 0x00; // delta-time = 0 for subsequent events
        midi_buf[mlen++] = p[1];
        if (msg_len >= 2) midi_buf[mlen++] = p[2];
        if (msg_len >= 3) midi_buf[mlen++] = p[3];
    }
    if (mlen == 0) return;

    // Build RTP-MIDI packet: 12-byte RTP header + 1-or-2-byte MIDI header + midi_buf
    uint8_t pkt[180];
    size_t  pos = 0;
    uint16_t seq = s_seq_num++;
    uint32_t ts  = rtp_now_10khz();

    pkt[pos++] = 0x80; // V=2, P=0, X=0, CC=0
    pkt[pos++] = 0x61; // M=0, PT=97 (RTP-MIDI)
    pkt[pos++] = (uint8_t)(seq >> 8);
    pkt[pos++] = (uint8_t)(seq & 0xFF);
    write_be32(pkt + pos, ts);            pos += 4;
    write_be32(pkt + pos, RTP_MIDI_SSRC); pos += 4;

    if (mlen < 16) {
        pkt[pos++] = (uint8_t)(mlen & 0x0F); // B=0, J=0, Z=0, P=0, LEN
    } else {
        pkt[pos++] = (uint8_t)(0x80 | ((mlen >> 8) & 0x0F)); // B=1 (12-bit LEN)
        pkt[pos++] = (uint8_t)(mlen & 0xFF);
    }
    memcpy(pkt + pos, midi_buf, mlen);
    pos += mlen;

    for (int i = 0; i < RTP_MIDI_MAX_PEERS; i++) {
        if (s_peers[i].active && s_peers[i].has_data_addr) {
            sendto(s_data_sock, pkt, pos, 0,
                   (const struct sockaddr *)&s_peers[i].data_addr,
                   sizeof(s_peers[i].data_addr));
        }
    }
}
