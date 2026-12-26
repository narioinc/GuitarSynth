#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void rtp_midi_init(bool enabled);
void rtp_midi_set_enabled(bool enabled);
bool rtp_midi_is_enabled(void);
int  rtp_midi_peer_count(void);
void rtp_midi_send_batch(const uint8_t *usb_midi_pkts, size_t count);

#ifdef __cplusplus
}
#endif
