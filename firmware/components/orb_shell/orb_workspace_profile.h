#pragma once
#include "orb_admission_profile.h"
#include "orb_shell.h"

#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE
static inline const char *workspace_profile_surface(orb_shell_surface_t surface)
{
    static const char *const names[] = {
        "Face", "Stack", "Apps", "Agents", "Session", "Card", "Notifications",
        "ControlCenter", "Settings", "Display", "Accessibility", "About", "Dot",
        "Voice", "Play", "Updates", "IdleSessions", "AgentSettings", "Home",
        "Units", "Temperature", "Sound", "Time", "Offline", "Charging",
        "NotificationDetail", "Compass", "Usage", "Sessions", "Battery", "Onboarding", "Weather",
    };
    _Static_assert(sizeof(names) / sizeof(*names) == ORB_SHELL_SURFACE_LAST + 1, "profile surface names");
    return (unsigned)surface <= ORB_SHELL_SURFACE_LAST ? names[surface] : "Unknown";
}
#endif
#define WORKSPACE_ADMISSION(unit) ORB_ADMISSION_SLICE(w, w->open.surface, w->open.sequence, \
    w->open.active, workspace_profile_surface(w->open.surface), unit)

/* Motion/receipts use virtual simulator time; profiler durations use wall time. */
#ifdef ESP_PLATFORM
#include "esp_timer.h"
#endif
static inline int64_t open_now(void)
{
#ifdef ESP_PLATFORM
    return esp_timer_get_time();
#else
    return (int64_t)lv_tick_get() * 1000;
#endif
}

/* Kept outside the size-limited workspace: every request records its real
 * caller before coalescing, and every execution retains that queue origin. */
#include "include/lvgl/core/lv_refr_profile.h"
static void render_impl(orb_workspace_t *w);
static void render_now_impl(orb_workspace_t *w, const char *caller, unsigned line);
#define render(w_) (lv_refr_profile_request((w_) ? (w_)->root : NULL, (w_) ? (int)(w_)->surface : -1, __func__, __LINE__), render_impl(w_))
#define render_now(w_) (lv_refr_profile_surface((w_) ? (int)(w_)->surface : -1), render_now_impl((w_), __func__, __LINE__))
