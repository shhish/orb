#pragma once
#include <stdbool.h>
#include <stdint.h>

#define ORB_WATCHDOG_LIMIT_US INT64_C(4000000)

static inline unsigned orb_watchdog_expired(bool awake, int64_t progress_age,
                                             unsigned depth, int64_t lock_age, bool display_fault)
{
    if (display_fault) return 3;
    if (depth && lock_age > ORB_WATCHDOG_LIMIT_US) return 2;
    if (awake && progress_age > ORB_WATCHDOG_LIMIT_US) return 1;
    return 0;
}
