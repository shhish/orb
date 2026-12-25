#include "orb_admission_profile.h"

#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE
#include "lvgl.h"
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#ifdef ESP_PLATFORM
#define LOG_LOCAL_LEVEL ESP_LOG_INFO
#include "esp_log.h"
#include "esp_timer.h"
#elif !defined(ORB_ADMISSION_PROFILE_TEST)
#include <time.h>
#endif

#define SLOW_UNIT_US 8000
static struct {
    const void *owner;
    const char *surface_name, *status;
    unsigned surface, depth, slice_depth;
    uint32_t sequence, generation, slices, objects, serial;
    uint64_t max_unit;
    const char *max_unit_name;
    uint64_t maximum, total;
    bool active, finishing;
} s_admission;
static uint32_t s_generation;

static int64_t now_us(void)
{
#ifdef ORB_ADMISSION_PROFILE_TEST
    extern int64_t admission_test_now(void);
    return admission_test_now();
#elif defined(ESP_PLATFORM)
    return esp_timer_get_time();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

static void report(const char *format, ...)
{
    char line[256];
    va_list args;
    va_start(args, format);
    vsnprintf(line, sizeof(line), format, args);
    va_end(args);
#ifdef ORB_ADMISSION_PROFILE_TEST
    extern void admission_test_log(const char *line);
    admission_test_log(line);
#elif defined(ESP_PLATFORM)
    static bool configured;
    if (!configured) { esp_log_level_set("admit_prof", ESP_LOG_INFO); configured = true; }
    ESP_LOGI("admit_prof", "%s", line);
#else
    fprintf(stderr, "I admit_prof: %s\n", line);
#endif
}

static void summary(void)
{
    report("summary surface=%s id=%u admission=%" PRIu32 " slices=%" PRIu32
        " max_slice_us=%" PRIu64 " total_us=%" PRIu64 " objects_created=%" PRIu32
        " max_unit_us=%" PRIu64 " max_unit=%s status=%s",
        s_admission.surface_name, s_admission.surface, s_admission.sequence,
        s_admission.slices, s_admission.maximum, s_admission.total,
        s_admission.objects, s_admission.max_unit,
        s_admission.max_unit_name ? s_admission.max_unit_name : "none", s_admission.status);
    s_admission.active = false;
}

orb_admission_scope_t orb_admission_profile_scope(const void *owner, unsigned surface,
    uint32_t sequence, bool admitting, const char *surface_name, const char *unit, bool slice)
{
    if (owner && admitting && !s_admission.depth) {
        if (s_admission.active && (s_admission.owner != owner || s_admission.sequence != sequence)) {
            s_admission.status = "superseded";
            summary();
        }
        if (!s_admission.active) {
            memset(&s_admission, 0, sizeof(s_admission));
            s_admission.owner = owner;
            s_admission.surface = surface;
            s_admission.surface_name = surface_name;
            s_admission.sequence = sequence;
            s_admission.generation = ++s_generation;
            s_admission.active = true;
        }
    }
    if (!s_admission.active || s_admission.surface != surface || (owner && !admitting))
        return (orb_admission_scope_t){0};
    orb_admission_scope_t scope = {.started = now_us(), .objects = lv_obj_get_created_count(),
        .generation = s_admission.generation, .serial = ++s_admission.serial, .unit = unit, .active = true, .slice = slice,
        .outer = slice && !s_admission.slice_depth};
    s_admission.depth++;
    if (slice) s_admission.slice_depth++;
    return scope;
}

void orb_admission_profile_scope_end(orb_admission_scope_t *scope)
{
    if (!scope->active || !s_admission.active || scope->generation != s_admission.generation) return;
    uint64_t elapsed = now_us() - scope->started;
    uint32_t objects = lv_obj_get_created_count() - scope->objects;
    if (scope->outer) {
        s_admission.slices++;
        s_admission.total += elapsed;
        s_admission.objects += objects;
        if (elapsed > s_admission.maximum) s_admission.maximum = elapsed;
    }
    if (!scope->slice && scope->serial == s_admission.serial && elapsed > s_admission.max_unit) {
        s_admission.max_unit = elapsed;
        s_admission.max_unit_name = scope->unit;
    }
    if (elapsed > SLOW_UNIT_US)
        report("%s surface=%s id=%u admission=%" PRIu32 " unit=%s us=%" PRIu64 " objects_created=%" PRIu32,
            scope->slice ? "slice" : "unit", s_admission.surface_name, s_admission.surface,
            s_admission.sequence, scope->unit, elapsed, objects);
    if (scope->slice) s_admission.slice_depth--;
    if (!--s_admission.depth && s_admission.finishing) summary();
}

void orb_admission_profile_finish(const void *owner, const char *status)
{
    if (!s_admission.active || s_admission.owner != owner) return;
    s_admission.status = status;
    s_admission.finishing = true;
    if (!s_admission.depth) summary();
}
#endif
