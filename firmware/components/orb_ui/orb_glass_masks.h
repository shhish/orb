#pragma once

#include "lvgl.h"

#define SWELL_STEPS 4             /* sizes a press swells through, rest included */
#define SWELL 0.06f               /* pressed glass is this much bigger, as Apple's controls */

uint64_t orb_glass_masks_clock_us(void);
void orb_glass_masks_light_vector(float degrees, float *lx, float *ly);
void orb_glass_masks_size(int32_t w, int32_t h, int step, int32_t *mw, int32_t *mh);

#include "orb_glass_cache.h"
#include "orb_glass_sdf.h"
#include "orb_ui.h"

#define SHADOW_SIGMA ORB_PT(4)
#define SHADOW_OFF_Y ORB_PT(2)
#define SHADOW_PAD (5 * SHADOW_SIGMA / 2 + SHADOW_OFF_Y)
#define SHADOW_OPA 46
#define EDGE_OPA 46

#include "orb_glass_plane.h"

/* Shared exact alpha samples and immutable normals; only rim lighting mutates. */
typedef struct {
    int32_t w, h, rest_w, rest_h;
    unsigned refs;
    uint32_t lookups, draw_pins;
    bool ready, drawing;
    uint64_t used;
    size_t bytes;
    orb_glass_plane_t dark, rim;
    orb_rim_px_t *rim_px;
    int rim_n;
    float lit_deg, lit_amt;
} orb_glass_masks_t;

orb_glass_masks_t *orb_glass_masks_lookup(int32_t w, int32_t h, int step);
/* One deduplicated in-flight geometry; the bounded owner list is the queue. */
bool orb_glass_masks_begin(int32_t w, int32_t h, int step);
bool orb_glass_masks_matches(int32_t w, int32_t h, int step);
bool orb_glass_masks_pending(void);
/* true: job finished (success or failure). Nothing partial is ever looked up. */
bool orb_glass_masks_slice(void);
void orb_glass_masks_cancel(void);
void orb_glass_masks_clear(bool release_table);
void orb_glass_masks_stats(orb_glass_build_stats_t *out);
void orb_glass_masks_defer(void);
/* The shared UI cache arbiter may need hidden leases released before the next
 * refresh. The callback drops object leases only; draw pins remain untouched. */
void orb_glass_masks_set_lease_sync(void (*sync)(void));
void orb_glass_masks_record_slice(uint64_t started);
/* A refresh may queue draws after a control releases its current-state lease.
 * Keep those buffers pinned until the next UI-owner boundary after rendering. */
void orb_glass_masks_draw_pin(orb_glass_masks_t *m);
void orb_glass_masks_draw_done(void);

void orb_glass_masks_relight(orb_glass_masks_t *m, float degrees, float amount);
void orb_glass_masks_prewarm(void);
