#include "orb_build.h"
#include "lvgl.h"
#include "src/misc/lv_timer_private.h"
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#else
#include <time.h>
#endif

static unsigned s_depth, s_units;
static bool s_deferred;
static int64_t s_started;
static unsigned s_cost, s_reserved;
static uint64_t s_cost_total;
#ifndef ESP_PLATFORM
static bool s_quota_only;
#endif

int64_t orb_build_now(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

void orb_build_begin(void)
{
    if (!s_depth++) {
        s_started = orb_build_now(); s_units = 0; s_deferred = false;
        s_cost = s_reserved = 0;
#ifndef ESP_PLATFORM
        s_quota_only = false;
#endif
    }
}
void orb_build_slice_begin(void)
{
#ifndef ESP_PLATFORM
    bool outermost = !s_depth;
#endif
    orb_build_begin();
#ifndef ESP_PLATFORM
    if (outermost) s_quota_only = true;
#endif
}
void orb_build_end(void) { if (s_depth) s_depth--; }
bool orb_build_active(void) { return s_depth != 0; }
void orb_build_charge(unsigned units) { s_units += units; }
void orb_build_cost(orb_build_cost_t cost)
{
    s_cost_total += cost;
    if (s_depth) s_cost += cost;
}
void orb_build_reserve(unsigned microseconds) { if (s_depth) s_reserved += microseconds; }
uint64_t orb_build_cost_total(void) { return s_cost_total; }

bool orb_build_more(unsigned reserve_us, unsigned units)
{
    if (!s_depth) return true;
    /* Input already due at this boundary wins over another construction unit. */
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input)) {
        lv_timer_t *read = lv_indev_get_read_timer(input);
        if (lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED && read && !lv_timer_get_paused(read) &&
            lv_tick_elaps(read->last_run) >= read->period) return false;
    }
    if (s_units + units > 30) return false;
    if (LV_MAX(s_cost, s_reserved) + reserve_us > 25000) return false;
#ifndef ESP_PLATFORM
    if (s_quota_only) return true;
#endif
    /* The first operation needs its reserve too: prior shell bookkeeping
     * already consumed elapsed time even when it charged only one unit. */
    return orb_build_now() - s_started + reserve_us < 22000;
}

void orb_build_defer(void) { if (s_depth) s_deferred = true; }
bool orb_build_deferred(void) { return s_depth && s_deferred; }

void orb_build_plan_begin(orb_build_plan_t *plan)
{
    if (plan) { plan->ordinal = 0; plan->yielded = false; }
}
int orb_build_plan_chunk(orb_build_plan_t *plan)
{
    if (!plan) return 1;
    if (plan->yielded) return -1;
    if (++plan->ordinal <= plan->completed) return 0;
    if (!orb_build_more(18000, 24)) { plan->yielded = true; orb_build_defer(); return -1; }
    orb_build_charge(24);
    plan->completed++;
    return 1;
}

void orb_build_plan_repeat(orb_build_plan_t *plan)
{
    if (!plan) return;
    if (plan->completed) plan->completed--;
    plan->yielded = true;
    orb_build_defer();
}
