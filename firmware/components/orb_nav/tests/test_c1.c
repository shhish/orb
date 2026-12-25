/* Independent frozen pre-dim/scale oracle, through the actual S3 band path. */
#include "orb_nav_compositor.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum { SIDE = 466, ROWS = 84, PLANE = SIDE * SIDE * 2, HEAP = 5 * 1024 * 1024 };

void orb_simd_copy_rgb565(void *dst, const void *src, size_t count)
{
    memcpy(dst, src, count * 2);
}

static uint16_t old_blend(uint16_t a, uint16_t b, unsigned amount)
{
    unsigned r = ((a >> 11) * (256 - amount) + (b >> 11) * amount + 128) >> 8;
    unsigned g = (((a >> 5) & 63) * (256 - amount) + ((b >> 5) & 63) * amount + 128) >> 8;
    unsigned blue = ((a & 31) * (256 - amount) + (b & 31) * amount + 128) >> 8;
    return (uint16_t)((r << 11) | (g << 5) | blue);
}

static void full_range_parity(void)
{
    orb_nav_compositor_t *c = orb_nav_compositor_create(SIDE, SIDE);
    assert(c);
    for (unsigned slot = 0; slot < 2; slot++) {
        assert(orb_nav_compositor_capture_begin(c, slot, 1));
        uint16_t *pixels = orb_nav_compositor_pixels(c, slot);
        /* Every RGB565 value, with different adjacent channel lanes. */
        for (unsigned i = 0; i < SIDE * SIDE; i++) pixels[i] = (uint16_t)(i * 137 + slot * 71);
        assert(orb_nav_compositor_capture_complete(c, slot));
    }
    uint16_t *prepared = malloc(PLANE);
    uint8_t *storage = malloc(SIDE * ROWS * 2 + 32);
    assert(prepared && storage);
    uint8_t *aligned = (uint8_t *)(((uintptr_t)storage + 15) & ~(uintptr_t)15);
    const orb_nav_token_rect_t outside = {-2000, -2000, 1, 1};
    for (unsigned kind = ORB_NAV_TRANSITION_IRIS; kind <= ORB_NAV_TRANSITION_BACK; kind++) {
        for (unsigned reverse = 0; reverse < 2; reverse++) {
            assert(orb_nav_compositor_begin(c, kind, 0, 1, ORB_NAV_DIRECTION_DOWN,
                &outside, reverse, false));
            orb_nav_compositor_drag(c, reverse && kind == ORB_NAV_TRANSITION_IRIS ? .999999f : .000001f);
            const uint16_t *source = orb_nav_compositor_pixels(c,
                kind == ORB_NAV_TRANSITION_BACK || (kind == ORB_NAV_TRANSITION_IRIS && reverse) ? 1 : 0);
            for (int y = 0; y < SIDE; y++) for (int x = 0; x < SIDE; x++) {
                int sx = x, sy = y;
                unsigned opacity = 205;
                if (kind != ORB_NAV_TRANSITION_IRIS) {
                    float scale = kind == ORB_NAV_TRANSITION_BACK ? .96f : .92f;
                    sx = (int)lroundf((x - 232.5f) / scale + 232.5f);
                    sy = (int)lroundf((y - 232.5f) / scale + 232.5f);
                    opacity = kind == ORB_NAV_TRANSITION_BACK ? 256 : 102;
                }
                uint16_t pixel = sx < 0 || sx >= SIDE || sy < 0 || sy >= SIDE ? 0 : source[sy * SIDE + sx];
                prepared[y * SIDE + x] = old_blend(0, pixel, opacity);
            }
            for (unsigned swapped = 0; swapped < 2; swapped++) for (unsigned offset = 0; offset < 4; offset++) {
                for (int y = 0; y < SIDE; y += ROWS) {
                    int rows = SIDE - y < ROWS ? SIDE - y : ROWS;
                    /* Back's moving source is at offset zero at near-zero
                     * progress. Move it beyond the panel to expose backdrop. */
                    if (kind == ORB_NAV_TRANSITION_BACK) orb_nav_compositor_drag(c, .999999f);
                    assert(orb_nav_compositor_render_band(c, 0, y, SIDE, rows,
                        aligned + offset, SIDE * 2, swapped));
                    for (int row = 0; row < rows; row++) for (int x = 0; x < SIDE; x++) {
                        const uint8_t *pixel = aligned + offset + (row * SIDE + x) * 2;
                        uint16_t actual = swapped ? (uint16_t)(pixel[0] << 8 | pixel[1]) :
                            (uint16_t)(pixel[0] | pixel[1] << 8);
                        assert(actual == prepared[(y + row) * SIDE + x]);
                    }
                }
            }
        }
    }
    free(storage); free(prepared); orb_nav_compositor_destroy(c);
    puts("C1 oracle: all 65536 RGB565 values; dim 205/102, scale .92/.96, both byte orders, offsets 0..3 passed");
}

/* An explicitly finite, nav-only simulator heap. This measures free/largest
 * without mislabelling CLIB or process RSS as the board's PSRAM heap. */
typedef struct { unsigned char *arena; bool used[3]; unsigned attempts; bool refuse; } pool_t;
static void *pool_alloc(size_t bytes, void *context)
{
    pool_t *pool = context;
    assert(bytes == PLANE);
    pool->attempts++;
    if (pool->refuse) return NULL;
    for (unsigned i = 0; i < 3; i++) if (!pool->used[i]) {
        pool->used[i] = true; return pool->arena + i * PLANE;
    }
    return NULL;
}
static void pool_free(void *pixels, void *context)
{
    pool_t *pool = context;
    size_t slot = ((unsigned char *)pixels - pool->arena) / PLANE;
    assert(slot < 3 && pool->used[slot]); pool->used[slot] = false;
}
static void heap_line(pool_t *pool, const char *name)
{
    size_t free_bytes = HEAP - 3 * PLANE, largest = free_bytes, run = 0, live = 0;
    for (int i = 2; i >= 0; i--) {
        if (pool->used[i]) { live += PLANE; run = 0; }
        else { free_bytes += PLANE; run += PLANE; }
        size_t block = run + (i == 2 || (i < 2 && !pool->used[2]) ? HEAP - 3 * PLANE : 0);
        if (block > largest) largest = block;
    }
    /* This fixture allocates a contiguous prefix, so all free bytes coalesce. */
    assert(largest == free_bytes);
    printf("C1_HEAP %s nav=%zu free=%zu largest=%zu capacity=%u scope=nav-only\n",
        name, live, free_bytes, largest, HEAP);
}
static double microseconds(void)
{
    struct timespec now; assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return now.tv_sec * 1e6 + now.tv_nsec / 1e3;
}
static void finite_heap_lifecycle(void)
{
    pool_t pool = {.arena = malloc(HEAP)}; assert(pool.arena);
    /* Old implementation held the same three planes at idle and in games. */
    void *old[3]; for (unsigned i = 0; i < 3; i++) old[i] = pool_alloc(PLANE, &pool);
    heap_line(&pool, "before-idle"); heap_line(&pool, "before-game");
    for (unsigned i = 0; i < 3; i++) pool_free(old[i], &pool);
    orb_nav_compositor_t *c = orb_nav_compositor_create_with_allocator(SIDE, SIDE, pool_alloc, pool_free, &pool);
    for (unsigned slot = 0; slot < 2; slot++) {
        assert(orb_nav_compositor_capture_begin(c, slot, 1));
        assert(orb_nav_compositor_capture_complete(c, slot));
    }
    heap_line(&pool, "after-idle");
    orb_nav_compositor_game_mode(true); heap_line(&pool, "after-game");
    unsigned attempts = pool.attempts;
    double begin = microseconds(); orb_nav_compositor_game_mode(false);
    double exit_us = microseconds() - begin;
    assert(attempts == pool.attempts);
    pool.refuse = true; assert(!orb_nav_compositor_reacquire(c));
    assert(!orb_nav_compositor_valid(c, 1, 1));
    pool.refuse = false; begin = microseconds();
    assert(orb_nav_compositor_reacquire(c));
    double acquire_us = microseconds() - begin;
    assert(!orb_nav_compositor_content_present(c, 1));
    printf("C1_LIFECYCLE exit_us=%.3f exit_allocations=0 deferred_allocate_us=%.3f\n", exit_us, acquire_us);
    orb_nav_compositor_destroy(c); free(pool.arena);
}
int main(void)
{
    full_range_parity(); finite_heap_lifecycle(); return 0;
}
