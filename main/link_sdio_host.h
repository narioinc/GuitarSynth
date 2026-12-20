#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

void gs_sdio_host_init(void);
void gs_sdio_send_log(const char *msg);
bool gs_sdio_is_ready(void);

#ifdef __cplusplus
}
#endif
