#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Two physical RGB565 planes. Keep three cache descriptor indices for the
 * shell/neighbour ABI; index 2 is permanently unavailable, never allocated.
 * render_band writes directly into DMA bands, including backdrop dim/scale. */
#define ORB_NAV_SNAPSHOT_SLOTS 3
#define ORB_NAV_PLANES 2
#define ORB_NAV_WARM_SURFACES 32
typedef enum { ORB_NAV_WARM_KEY_CHANGED, ORB_NAV_WARM_STRUCTURAL,
    ORB_NAV_WARM_FIRST_FILL, ORB_NAV_WARM_REASONS } orb_nav_warm_reason_t;

typedef struct orb_nav_compositor orb_nav_compositor_t;
typedef enum {
    ORB_NAV_TRANSITION_SLIDE,
    ORB_NAV_TRANSITION_IRIS,
    ORB_NAV_TRANSITION_SHEET,
    ORB_NAV_TRANSITION_BACK,
    ORB_NAV_TRANSITION_FADE,
    /* An unavailable map neighbour: move just the current plane, then return. */
    ORB_NAV_TRANSITION_BOUNDARY,
} orb_nav_transition_kind_t;
typedef enum {
    ORB_NAV_DIRECTION_LEFT,
    ORB_NAV_DIRECTION_RIGHT,
    ORB_NAV_DIRECTION_UP,
    ORB_NAV_DIRECTION_DOWN,
} orb_nav_direction_t;
typedef struct { int16_t x, y, width, height; } orb_nav_token_rect_t;
typedef struct {
    uint32_t captures, bands, frames;
    uint32_t warm_captures[ORB_NAV_WARM_SURFACES][ORB_NAV_WARM_REASONS];
    uint32_t background_prepares, background_hits;
    uint64_t pixels;
    size_t snapshot_bytes, sprite_bytes;
} orb_nav_compositor_stats_t;
typedef void *(*orb_nav_snapshot_alloc_fn)(size_t bytes, void *context);
typedef void (*orb_nav_snapshot_free_fn)(void *pixels, void *context);

orb_nav_compositor_t *orb_nav_compositor_create(uint16_t width, uint16_t height);
/* Called before fonts, caches or network startup. The first matching create
 * claims these already allocated planes; allocation failure is a boot error. */
bool orb_nav_compositor_reserve_boot(uint16_t width, uint16_t height);
/* Optional admission allocator for controlled memory pools and failure tests. */
orb_nav_compositor_t *orb_nav_compositor_create_with_allocator(uint16_t width, uint16_t height,
    orb_nav_snapshot_alloc_fn allocate, orb_nav_snapshot_free_fn release, void *context);
void orb_nav_compositor_destroy(orb_nav_compositor_t *c);
/* Default create reserves both planes before any capture/cache activity.
 * Controlled allocators may use lazy admission for fault-injection tests. */
bool orb_nav_compositor_capture_begin(orb_nav_compositor_t *c, unsigned slot, uint64_t revision);
/* Retain the previous place for Back without copying/re-rasterizing it. */
bool orb_nav_compositor_swap(orb_nav_compositor_t *c, unsigned a, unsigned b);
uint16_t *orb_nav_compositor_pixels(orb_nav_compositor_t *c, unsigned slot);
bool orb_nav_compositor_capture_band(orb_nav_compositor_t *c, unsigned slot,
                                    int x, int y, int width, int height,
                                    const void *pixels, size_t stride, bool swapped);
/* Complete is for a full off-screen raster directly into pixels(slot). */
bool orb_nav_compositor_capture_complete(orb_nav_compositor_t *c, unsigned slot);
bool orb_nav_compositor_capture_end(orb_nav_compositor_t *c, unsigned slot);
bool orb_nav_compositor_valid(const orb_nav_compositor_t *c, unsigned slot, uint64_t revision);
void orb_nav_compositor_invalidate(orb_nav_compositor_t *c, unsigned slot);
void orb_nav_compositor_invalidate_all(orb_nav_compositor_t *c);

bool orb_nav_compositor_begin(orb_nav_compositor_t *c, orb_nav_transition_kind_t kind,
                             unsigned from, unsigned to, orb_nav_direction_t direction,
                             const orb_nav_token_rect_t *token, bool reverse, bool reduce_motion);
/* Configure/return the proven-invisible reverse-Iris prefix on a round panel,
 * including antialiased panel-edge pixels and the rim. Cancellation settles
 * at this source-identical endpoint; the rendering math is unchanged. */
float orb_nav_compositor_reverse_iris_round_start(orb_nav_compositor_t *c);
/* Isolate the adaptive black/white glyph from the flat launch disc. Its tiny
 * cached A8 sprite rides to the real destination header; no disc covers text. */
bool orb_nav_compositor_token_glyph(orb_nav_compositor_t *c,
                                  const orb_nav_token_rect_t *header, uint16_t ink);
/* Progress is normalized displacement, with a diminishing response past bounds.
 * Grabbing an in-flight transition preserves its current presentation. */
void orb_nav_compositor_drag(orb_nav_compositor_t *c, float progress);
void orb_nav_compositor_release(orb_nav_compositor_t *c, bool commit, float velocity_per_second);
void orb_nav_compositor_retarget(orb_nav_compositor_t *c, bool commit);
bool orb_nav_compositor_tick(orb_nav_compositor_t *c, uint32_t elapsed_ms);
void orb_nav_compositor_cancel(orb_nav_compositor_t *c);
bool orb_nav_compositor_active(const orb_nav_compositor_t *c);
float orb_nav_compositor_progress(const orb_nav_compositor_t *c);
bool orb_nav_compositor_committed(const orb_nav_compositor_t *c);
/* Hit geometry follows exactly the admitted presentation, without LVGL. */
bool orb_nav_compositor_destination_visible(const orb_nav_compositor_t *c, int x, int y);
void orb_nav_compositor_incoming_offset(const orb_nav_compositor_t *c, int *x, int *y);
/* This only reads admitted immutable snapshots. No LVGL tree or allocations. */
bool orb_nav_compositor_render_band(orb_nav_compositor_t *c, int x, int y,
                                   int width, int height, void *pixels,
                                   size_t stride, bool swapped);
void orb_nav_compositor_stats(const orb_nav_compositor_t *c, orb_nav_compositor_stats_t *stats);

#ifdef __cplusplus
}
#endif

/* Begin motion with a black destination. UI-owner capture steps may patch it
 * between joined refreshes; no extra plane or task owns these pixels. */
bool orb_nav_compositor_scaffold_begin(orb_nav_compositor_t *c, orb_nav_transition_kind_t kind,
    unsigned from, unsigned to, uint64_t revision, orb_nav_direction_t direction,
    const orb_nav_token_rect_t *token, bool reverse, bool reduced);
bool orb_nav_compositor_patch_begin(orb_nav_compositor_t *c, unsigned slot, uint64_t revision);
void orb_nav_compositor_patch_background(orb_nav_compositor_t *c, int y, int rows);
bool orb_nav_compositor_refresh_band(orb_nav_compositor_t *c, unsigned slot,
    int x, int y, int width, int height, const void *pixels, size_t stride, bool swapped, uint64_t revision);

void orb_nav_compositor_patch_end(orb_nav_compositor_t *c, unsigned slot);

bool orb_nav_compositor_retain_source(orb_nav_compositor_t *c, unsigned slot, uint64_t revision);
/* Complete resident content can survive a material-only invalidation. */
bool orb_nav_compositor_resident(const orb_nav_compositor_t *c, unsigned slot, uint64_t revision);

bool orb_nav_compositor_scaffold(const orb_nav_compositor_t *c, unsigned slot);

bool orb_nav_compositor_live_band(orb_nav_compositor_t *c, unsigned slot,
    int x, int y, int width, int height, const void *pixels, size_t stride, bool swapped);
void orb_nav_compositor_seal(orb_nav_compositor_t *c);

/* Started captures (including canceled work), indexed by stable shell route.
 * The UI owner writes; devtools reads under the LVGL lock. */
void orb_nav_compositor_warm_started(orb_nav_compositor_t *c, unsigned surface, orb_nav_warm_reason_t reason);
void orb_nav_compositor_warm_report(int (*report)(const char *, ...));

bool orb_nav_compositor_content_present(const orb_nav_compositor_t *c, unsigned slot);

/* UI-lock lifecycle port. The shell callback retires capture jobs before any
 * plane is freed. Resume only schedules quiet reacquisition, never allocates
 * on the game exit path. Unready/OOM captures retain B1b live admission. */
void orb_nav_compositor_set_game_hook(orb_nav_compositor_t *c,
    void (*hook)(void *context, bool entering), void *context);
void orb_nav_compositor_game_mode(bool entering);
void orb_nav_compositor_suspend(orb_nav_compositor_t *c);
bool orb_nav_compositor_suspended(const orb_nav_compositor_t *c);
bool orb_nav_compositor_reacquire(orb_nav_compositor_t *c);

/* Map drag displacement across the invisible reverse-iris prefix. */
static inline float orb_nav_compositor_presented_drag(float prefix, float progress)
{
    return prefix + (1 - prefix) * progress;
}
static inline float orb_nav_compositor_logical_drag(float prefix, float presentation)
{
    return (presentation - prefix) / (1 - prefix);
}
