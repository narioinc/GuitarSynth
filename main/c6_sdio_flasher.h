#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Checks if a staged ESP32-C6 firmware bundle ("GSC6") exists in the `c6_stage`
 * partition (0xE00000). If present and CRC-valid, initializes SDIO Host Slot 1,
 * prompts the user over UART0 to briefly bridge P2 Pin 3 (GND) + Pin 4 (C6_IO9),
 * flashes the ESP32-C6 over 4-bit SDIO with MD5 verification, clears the staging
 * header on success, and deinitializes SDIO so normal startup proceeds.
 */
bool gs_c6_flash_check_and_run(void);

#ifdef __cplusplus
}
#endif
