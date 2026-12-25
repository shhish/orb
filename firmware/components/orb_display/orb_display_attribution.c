#include <stdbool.h>
#include <stdint.h>
#include "esp_attr.h"
#include "esp_log.h"
#include "orb_display.h"

/* Always-on attribution: which LVGL callback the UI task is running and since
 * when. A slow callback is the usual reason the UI stops answering; its address
 * names it from the archived ELF. Internal RAM, so a panic can still read it. */
#define SLOW_CALLBACK_US 300000
static const char *TAG = "display";
static DRAM_ATTR volatile uintptr_t s_callback;
static DRAM_ATTR volatile int64_t s_since;

void orb_display_attribute(uintptr_t callback, bool entering, int64_t now)
{
    if (entering) {
        s_callback = callback;
        s_since = now;
        return;
    }
    int64_t elapsed = now - s_since;
    if (elapsed >= SLOW_CALLBACK_US)
        ESP_LOGW(TAG, "slow ui callback %p: %lld ms", (void *)callback, (long long)(elapsed / 1000));
    s_callback = 0;
}

uintptr_t orb_display_ui_callback(int64_t *since_us)
{
    if (since_us) *since_us = s_since;
    return s_callback;
}
