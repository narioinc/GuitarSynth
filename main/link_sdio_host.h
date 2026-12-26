#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

void gs_sdio_host_init(void);
void gs_sdio_send_log(const char *msg);
void gs_sdio_enqueue_midi(const uint8_t pkt4[4]);
bool gs_sdio_is_ready(void);

#ifdef __cplusplus
}
#endif
