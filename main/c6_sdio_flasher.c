#include "c6_sdio_flasher.h"
#include "gs_link_proto.h"

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "driver/gpio.h"
#include "driver/sdmmc_host.h"
#include "esp32_sdio_port.h"
#include "esp_loader.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define GS_C6_STAGE_MAGIC       0x36435347u /* "GSC6" little-endian */
#define GS_C6_STAGE_VERSION     1u
#define GS_C6_STAGE_MAX_SEGS    4u
#define GS_C6_STAGE_BLOCK_SIZE  1024u

typedef struct __attribute__((packed)) {
    uint32_t target_addr;
    uint32_t data_offset;
    uint32_t data_size;
    uint32_t crc16;
} gs_c6_stage_seg_t;

typedef struct __attribute__((packed)) {
    uint32_t          magic;
    uint16_t          version;
    uint16_t          seg_count;
    gs_c6_stage_seg_t segs[GS_C6_STAGE_MAX_SEGS];
    uint16_t          header_crc16;
    uint16_t          reserved;
} gs_c6_stage_hdr_t;

static const char *TAG = "c6_flasher";

static uint16_t crc16_ccitt(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)data[i] << 8;
        for (int b = 0; b < 8; ++b) {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static esp_loader_error_t c6_sdio_init_no_bootpin(esp_loader_port_t *port)
{
    esp32_sdio_port_t *p = container_of(port, esp32_sdio_port_t, port);

    p->_card_config = (sdmmc_host_t)SDMMC_HOST_DEFAULT();
    p->_card_config.flags = SDMMC_HOST_FLAG_4BIT | SDMMC_HOST_FLAG_ALLOC_ALIGNED_BUF;
    p->_card_config.max_freq_khz = p->max_freq_khz;
    p->_card_config.slot = p->slot;

    if (sdmmc_host_init() != ESP_OK) return ESP_LOADER_ERROR_FAIL;

    sdmmc_slot_config_t slot_cfg = SDMMC_SLOT_CONFIG_DEFAULT();
    slot_cfg.flags = SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    slot_cfg.width = 4;
    slot_cfg.clk   = p->sdio_clk_pin;
    slot_cfg.cmd   = p->sdio_cmd_pin;
    slot_cfg.d0    = p->sdio_d0_pin;
    slot_cfg.d1    = p->sdio_d1_pin;
    slot_cfg.d2    = p->sdio_d2_pin;
    slot_cfg.d3    = p->sdio_d3_pin;

    if (sdmmc_host_init_slot(p->slot, &slot_cfg) != ESP_OK) {
        sdmmc_host_deinit();
        return ESP_LOADER_ERROR_FAIL;
    }
    p->_host_driver_needs_deinit = true;

    gpio_reset_pin(p->reset_pin);
    gpio_set_pull_mode(p->reset_pin, GPIO_PULLUP_ONLY);
    gpio_set_direction(p->reset_pin, GPIO_MODE_OUTPUT);
    gpio_set_level(p->reset_pin, 1);
    return ESP_LOADER_SUCCESS;
}

static void c6_sdio_deinit_no_bootpin(esp_loader_port_t *port)
{
    esp32_sdio_port_t *p = container_of(port, esp32_sdio_port_t, port);
    free(p->_card.host.dma_aligned_buffer);
    p->_card.host.dma_aligned_buffer = NULL;
    if (p->_host_driver_needs_deinit) {
        sdmmc_host_deinit();
        p->_host_driver_needs_deinit = false;
    }
    gpio_reset_pin(p->reset_pin);
}

static void c6_manual_enter_bootloader(esp_loader_port_t *port)
{
    esp32_sdio_port_t *p = container_of(port, esp32_sdio_port_t, port);
    gpio_set_level(p->reset_pin, 0);
    usleep(100 * 1000);
    gpio_set_level(p->reset_pin, 1);
    usleep(50 * 1000);
}

static bool flash_segment(esp_loader_t *loader,
                          const esp_partition_t *part,
                          const gs_c6_stage_seg_t *seg,
                          uint8_t idx,
                          uint8_t total)
{
    static uint8_t buf[GS_C6_STAGE_BLOCK_SIZE];
    if (seg->data_size == 0u || (seg->data_size & 3u) != 0u) return false;

    ESP_LOGI(TAG, "[%u/%u] Flashing %lu bytes -> 0x%06lX...",
             (unsigned)(idx + 1u), (unsigned)total,
             (unsigned long)seg->data_size, (unsigned long)seg->target_addr);

    esp_loader_flash_cfg_t cfg = {
        .offset      = seg->target_addr,
        .image_size  = seg->data_size,
        .block_size  = GS_C6_STAGE_BLOCK_SIZE,
        .skip_verify = false,
        .encrypt     = false,
    };

    esp_loader_error_t err = esp_loader_flash_start(loader, &cfg);
    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "esp_loader_flash_start failed (%d)", (int)err);
        return false;
    }

    uint32_t remaining = seg->data_size;
    uint32_t written = 0u;
    int last_pct = -1;

    while (remaining > 0u) {
        uint32_t chunk = remaining > GS_C6_STAGE_BLOCK_SIZE ? GS_C6_STAGE_BLOCK_SIZE : remaining;
        if (esp_partition_read(part, seg->data_offset + written, buf, chunk) != ESP_OK) return false;
        err = esp_loader_flash_write(loader, &cfg, buf, chunk);
        if (err != ESP_LOADER_SUCCESS) {
            ESP_LOGE(TAG, "esp_loader_flash_write failed (%d)", (int)err);
            return false;
        }
        written += chunk;
        remaining -= chunk;
        int pct = (int)((written * 100u) / seg->data_size);
        if (pct >= last_pct + 20 || pct == 100) {
            ESP_LOGI(TAG, "  -> 0x%06lX: %d%%", (unsigned long)seg->target_addr, pct);
            last_pct = pct;
        }
    }

    err = esp_loader_flash_finish(loader, &cfg);
    if (err != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "esp_loader_flash_finish / MD5 verify failed (%d)", (int)err);
        return false;
    }
    ESP_LOGI(TAG, "[%u/%u] OK (MD5 verified)", (unsigned)(idx + 1u), (unsigned)total);
    return true;
}

bool gs_c6_flash_check_and_run(void)
{
    const esp_partition_t *part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                                           ESP_PARTITION_SUBTYPE_ANY,
                                                           "c6_stage");
    if (!part || sizeof(gs_c6_stage_hdr_t) > part->size) return false;

    gs_c6_stage_hdr_t hdr;
    if (esp_partition_read(part, 0, &hdr, sizeof(hdr)) != ESP_OK) return false;
    if (hdr.magic != GS_C6_STAGE_MAGIC || hdr.version != GS_C6_STAGE_VERSION ||
        hdr.seg_count == 0u || hdr.seg_count > GS_C6_STAGE_MAX_SEGS) {
        return false;
    }
    if (crc16_ccitt((const uint8_t *)&hdr, offsetof(gs_c6_stage_hdr_t, header_crc16)) != hdr.header_crc16) {
        ESP_LOGW(TAG, "Staged C6 bundle CRC mismatch — skipping");
        return false;
    }

    ESP_LOGW(TAG, "==================================================================");
    ESP_LOGW(TAG, "STAGED ESP32-C6 FIRMWARE FOUND (%u segments) — SDIO FLASHER MODE", (unsigned)hdr.seg_count);
    ESP_LOGW(TAG, "Bridge P2 Pin 3 (GND) + Pin 4 (C6_IO9) now!");
    ESP_LOGW(TAG, "(2 adjacent pads on header P2 closest to 'ESP32-P4-WIFI6' silkscreen)");
    ESP_LOGW(TAG, "Waiting up to 60 seconds for ESP32-C6 Download Boot...");
    ESP_LOGW(TAG, "==================================================================");

    esp_loader_port_ops_t custom_ops = esp32_sdio_ops;
    custom_ops.init             = c6_sdio_init_no_bootpin;
    custom_ops.deinit           = c6_sdio_deinit_no_bootpin;
    custom_ops.enter_bootloader = c6_manual_enter_bootloader;

    esp32_sdio_port_t sdio_port = {
        .port.ops     = &custom_ops,
        .slot         = SDMMC_HOST_SLOT_1,
        .max_freq_khz = SDMMC_FREQ_DEFAULT,
        .sdio_clk_pin = (gpio_num_t)GS_PIN_SDIO_CLK,
        .sdio_cmd_pin = (gpio_num_t)GS_PIN_SDIO_CMD,
        .sdio_d0_pin  = (gpio_num_t)GS_PIN_SDIO_D0,
        .sdio_d1_pin  = (gpio_num_t)GS_PIN_SDIO_D1,
        .sdio_d2_pin  = (gpio_num_t)GS_PIN_SDIO_D2,
        .sdio_d3_pin  = (gpio_num_t)GS_PIN_SDIO_D3,
        .reset_pin    = (gpio_num_t)GS_PIN_C6_RESET,
        .boot_pin     = GPIO_NUM_NC,
        .bus_width    = SDIO_4BIT,
    };

    esp_loader_t loader;
    if (esp_loader_init_sdio(&loader, &sdio_port.port) != ESP_LOADER_SUCCESS) {
        ESP_LOGE(TAG, "Failed to initialize SDIO flasher port");
        return false;
    }

    bool connected = false;
    for (int attempt = 1; attempt <= 60; ++attempt) {
        esp_loader_connect_args_t conn = { .sync_timeout = 100, .trials = 5 };
        if (esp_loader_connect(&loader, &conn) == ESP_LOADER_SUCCESS) {
            connected = true;
            break;
        }
        if ((attempt % 3) == 0) {
            ESP_LOGW(TAG, "Waiting for C6 download mode (%d/60)... bridge P2 Pin 3 (GND) + Pin 4 (C6_IO9)", attempt);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    if (!connected) {
        ESP_LOGE(TAG, "Timed out waiting for C6. Staged bundle kept — press RST to retry.");
        esp_loader_deinit(&loader);
        return false;
    }

    ESP_LOGI(TAG, "Connected to ESP32-C6 over 4-bit SDIO! Flashing...");
    bool all_ok = true;
    for (uint16_t i = 0; i < hdr.seg_count; ++i) {
        if (!flash_segment(&loader, part, &hdr.segs[i], (uint8_t)i, (uint8_t)hdr.seg_count)) {
            all_ok = false;
            break;
        }
    }

    if (all_ok) {
        esp_partition_erase_range(part, 0, 4096u);
        ESP_LOGI(TAG, "==================================================================");
        ESP_LOGI(TAG, "SUCCESS! ESP32-C6 flashed & MD5-verified over SDIO!");
        ESP_LOGI(TAG, "REMOVE bridge from P2 Pin 3 + Pin 4 now.");
        ESP_LOGI(TAG, "Booting GuitarSynth in 4 seconds...");
        ESP_LOGI(TAG, "==================================================================");
        vTaskDelay(pdMS_TO_TICKS(4000));
        esp_loader_reset_target(&loader);
        vTaskDelay(pdMS_TO_TICKS(300));
    } else {
        ESP_LOGE(TAG, "C6 flashing failed. Staged bundle kept — press RST to retry.");
    }

    esp_loader_deinit(&loader);
    return all_ok;
}
