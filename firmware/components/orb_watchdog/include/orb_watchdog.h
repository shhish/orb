#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint32_t fault, progress, progress_age_ms, lock_hold_ms, display_age_ms, uptime_ms;
    uint32_t cache_illegal, cache_access0, cache_access1;
    char lock_owner[17];
} orb_watchdog_breadcrumb_t;

esp_err_t orb_watchdog_start(void);
void orb_watchdog_ui_start(void);
void orb_watchdog_progress(void);
void orb_watchdog_awake(bool awake);
void orb_watchdog_display_complete(void);
bool orb_watchdog_breadcrumb(orb_watchdog_breadcrumb_t *out);
/* A timed-out fence must never return to code that can recycle DMA storage. */
_Noreturn void orb_watchdog_display_fault(void);
