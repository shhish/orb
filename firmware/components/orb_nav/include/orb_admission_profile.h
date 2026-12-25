#pragma once
#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* UI-owner only. Names are static diagnostic labels, never model text.
 * Cleanup scopes include early returns; nested units log inclusive cost while
 * only outer slices contribute to the admission's summary totals. */
#if defined(CONFIG_ORB_ADMISSION_PROFILE) && CONFIG_ORB_ADMISSION_PROFILE

typedef struct {
    int64_t started;
    uint32_t objects, generation, serial;
    const char *unit;
    bool active, slice, outer;
} orb_admission_scope_t;

orb_admission_scope_t orb_admission_profile_scope(const void *owner, unsigned surface,
    uint32_t sequence, bool admitting, const char *surface_name, const char *unit, bool slice);
void orb_admission_profile_scope_end(orb_admission_scope_t *scope);
void orb_admission_profile_finish(const void *owner, const char *status);

#define ORB_ADMIT_JOIN_(a, b) a##b
#define ORB_ADMIT_JOIN(a, b) ORB_ADMIT_JOIN_(a, b)
#define ORB_ADMISSION_SLICE(owner, surface, seq, active, title, unit) \
    orb_admission_scope_t ORB_ADMIT_JOIN(admit_scope_, __LINE__) \
        __attribute__((cleanup(orb_admission_profile_scope_end))) = \
        orb_admission_profile_scope(owner, surface, seq, active, title, unit, true)
#define ORB_ADMISSION_UNIT(surface, unit) \
    orb_admission_scope_t ORB_ADMIT_JOIN(admit_scope_, __LINE__) \
        __attribute__((cleanup(orb_admission_profile_scope_end))) = \
        orb_admission_profile_scope(NULL, surface, 0, false, NULL, unit, false)
#else
#define ORB_ADMISSION_SLICE(...) ((void)0)
#define ORB_ADMISSION_UNIT(...) ((void)0)
static inline void orb_admission_profile_finish(const void *owner, const char *status)
{
    (void)owner; (void)status;
}
#endif
