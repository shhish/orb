#pragma once

#include <stddef.h>
#include <stdint.h>

/* UI-owner counters. Query under the LVGL lock, between completed refreshes.
 * A miss is a lookup without geometry, not a failed allocation. Deferrals
 * count queued requests and idle slices skipped for input/animation. */
typedef struct {
    uint32_t hits, misses, evictions, deferrals, cancellations;
    uint32_t pending, pinned;
    uint64_t worst_slice_us;
    size_t budget_bytes;
} orb_glass_cache_stats_t;
void orb_glass_cache_stats(orb_glass_cache_stats_t *out);

#include "lvgl.h"
/* UI owner, outside drawing. Request rest masks for a retained subtree,
 * including inactive snapshot pages. false releases the temporary lease.
 * true result means all requested rest geometry is published. */
bool orb_glass_request_subtree(lv_obj_t *root, bool request);

/* Admission policy: never draw a missing-mask control. Reveals use <=150 ms
 * of ink opacity (Reduce Motion is immediate). Geometry remains B2-owned. */
void orb_glass_open_subtree(lv_obj_t *root);
/* A retained tree may have masks but no backdrop pixels. Re-arm the same
 * transparent/reveal policy, admitting only one cold control per frame. */
void orb_glass_reopen_subtree(lv_obj_t *root);
void orb_glass_open_subtree_mode(lv_obj_t *root, bool cold);
bool orb_glass_open_ready(lv_obj_t *root);
bool orb_glass_patch_next(lv_obj_t *root, uint32_t *after, lv_area_t *area);
bool orb_glass_control_ready(lv_obj_t *obj);
/* Shared UI-owner seams, not independent work queues. */
void orb_glass_reveal_request(lv_obj_t *obj, bool ready);
bool orb_glass_reveal_tick(void);
/* One new backdrop per completed foreground/sliced private capture opportunity. */
void orb_glass_reveal_frame(void);

bool orb_glass_reveal_pending(lv_obj_t *obj);

/* Resident inventory, read on the UI owner after draw workers complete.
 * Lookups include preparation/lease probes; draw_pins counts queued material uses. */
typedef struct {
    int32_t width, height, rest_width, rest_height;
    size_t bytes;
    uint32_t lookups, draw_pins;
    unsigned leases;
} orb_glass_mask_info_t;
size_t orb_glass_masks_inventory(orb_glass_mask_info_t *out, size_t capacity);
