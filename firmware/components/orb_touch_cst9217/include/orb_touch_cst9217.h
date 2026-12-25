#pragma once

#include "driver/i2c_master.h"
#include "esp_lcd_touch.h"

/* Local CST9217 adaptation: reads have a single 20 ms I/O budget; reset and
 * settling advance on subsequent polls, never by sleeping in a read callback.
 * ESP_OK with zero points is UP; every error means sample unavailable.
 * The PSRAM handle is task-only: the board ISR signals its semaphore without
 * dereferencing the handle. Never pass it to an ISR/cache-off consumer. */
esp_err_t orb_touch_cst9217_new(i2c_master_bus_handle_t bus,
    const esp_lcd_touch_config_t *config, esp_lcd_touch_handle_t *out_touch);
