#pragma once

#include <stdbool.h>
#include <stdint.h>

/* UI-owner-only nested scope: every builder reached by one callback shares the
 * same 22 ms deadline and finite host work allowance. No timer, task or model
 * pointer is owned here. A caller retries pending work on its next UI slot. */
/* Strict elapsed budget, also available to host contract tests. */
void orb_build_begin(void);
/* Production callback: ESP keeps the elapsed deadline; host uses finite work
 * so OS preemption cannot change a deterministic reveal frame. */
void orb_build_slice_begin(void);
void orb_build_end(void);
bool orb_build_active(void);
bool orb_build_more(unsigned reserve_us, unsigned units);
void orb_build_charge(unsigned units);
/* S3 allowances for work that creates no LVGL objects. These are additive to
 * the board's 3 ms/object construction allowance, shared by nested builders. */
typedef enum { ORB_BUILD_BOOKKEEP = 1000, ORB_BUILD_LAYOUT = 6000, ORB_BUILD_TEXT = 6000,
    ORB_BUILD_ROW_RASTER = 11000,
    ORB_BUILD_RASTER = 18000, ORB_BUILD_BIND = 6000 } orb_build_cost_t;
void orb_build_cost(orb_build_cost_t cost);
/* Estimated total operation work, including creation, for small-batch builders. */
void orb_build_reserve(unsigned microseconds);
uint64_t orb_build_cost_total(void);
int64_t orb_build_now(void);

void orb_build_defer(void);
bool orb_build_deferred(void);

/* Legacy presenters use the same governor without owning a framework handle.
 * Re-enumeration reconstructs locals; only completed operation indices persist. */
typedef struct { unsigned completed, ordinal; bool yielded; } orb_build_plan_t;
void orb_build_plan_begin(orb_build_plan_t *);
int orb_build_plan_chunk(orb_build_plan_t *);
/* Retry the current operation when its bounded sub-builder is not ready. */
void orb_build_plan_repeat(orb_build_plan_t *);
#define ORB_BUILD_PART(plan) \
    for (int orb_part = orb_build_plan_chunk(plan); orb_part; orb_part = 0) \
        if (orb_part < 0) return; else
