#pragma once

#include "orb_nav_compositor.h"

/* Slot lifetime and transition rendering share one owner and allocation
 * contract. Keeping this state private avoids exposing mutable planes. */
typedef struct {
    uint16_t *pixels;
    uint64_t revision;
    unsigned next_y;
    bool valid, capturing, filled;
    /* Conservative non-black bounds per 32 scanlines. Updated with plane
     * retention, so reverse admission skips empty canvas without reading it. */
    struct { uint16_t left, right; } ink[32];
} snapshot_t;

struct orb_nav_compositor {
    snapshot_t slots[ORB_NAV_PLANES];
    uint16_t width, height;
    unsigned from, to;
    orb_nav_transition_kind_t kind;
    orb_nav_direction_t direction;
    orb_nav_token_rect_t token;
    float position, velocity, target, accumulator, fade_start;
    float release_start;
    uint32_t fade_elapsed;
    bool active, dragging, reverse, reduced_motion, provisional;
    bool prepared_valid, suspended;
    struct orb_nav_compositor *next;
    void (*game_hook)(void *, bool);
    void *game_context;
    orb_nav_transition_kind_t prepared_kind;
    const uint16_t *prepared_source;
    orb_nav_snapshot_alloc_fn allocate;
    orb_nav_snapshot_free_fn release;
    void *allocator_context;
    uint8_t *glyph;
    size_t glyph_capacity;
    orb_nav_token_rect_t glyph_source, glyph_target;
    uint16_t glyph_ink;
    bool glyph_visible;
    orb_nav_compositor_stats_t stats;
};

static inline bool slot_exists(const orb_nav_compositor_t *c, unsigned slot)
{
    return c && slot < ORB_NAV_PLANES;
}

/* Plane admission never allocates a backdrop or per-frame output. */
bool orb_nav_compositor_admit_slot(orb_nav_compositor_t *c, unsigned slot);

bool orb_nav_compositor_prepare_background(orb_nav_compositor_t *c);
void orb_nav_compositor_patch_background(orb_nav_compositor_t *c, int y, int rows);

/* Separate rounding is mandatory: dim first, then blend the iris AA edge. */
static inline uint16_t orb_nav_dim(uint16_t pixel, unsigned amount)
{
    unsigned r = ((pixel >> 11) * amount + 128) >> 8;
    unsigned g = (((pixel >> 5) & 63) * amount + 128) >> 8;
    unsigned b = ((pixel & 31) * amount + 128) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | b);
}
