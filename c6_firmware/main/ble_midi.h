#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void ble_midi_init(bool enabled);
void ble_midi_set_enabled(bool enabled);
bool ble_midi_is_enabled(void);
int  ble_midi_peer_count(void);
void ble_midi_send_batch(const uint8_t *usb_midi_pkts, size_t count);

#ifdef __cplusplus
}
#endif
