#pragma once

/*
 * Resting on battery: the chip light-sleeps whenever every task is waiting.
 * Awake, the clock drops between ticks of a still screen, and stays at full
 * speed while anything moves, so frames keep their timing.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

esp_err_t power_init(void);
/* True only while the panel is dark and no cable is attached. */
void power_rest(bool resting);
/* True while the screen animates or a finger, voice or game needs every frame on time. */
void power_moving(bool moving);
/* Time spent in light sleep since boot. */
uint32_t power_slept_ms(void);
