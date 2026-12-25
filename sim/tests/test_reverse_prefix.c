/* Compare the sparse chord search with the original full-plane oracle after
 * raw fills, band patches, erasure, partial refreshes and ownership swaps. */
#include "navigation_prefix_reference.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint32_t s_random = 1;
static uint32_t random_value(void)
{
    s_random = s_random * 1664525u + 1013904223u;
    return s_random;
}

static void compare(orb_nav_compositor_t *c)
{
    const orb_nav_token_rect_t tokens[] = {
        {0, 0, 1, 1}, {-6, -6, 16, 16}, {c->width / 2, c->height / 2, 56, 56},
        {c->width - 20, c->height / 3, 24, 24}, {0, c->height - 60, 56, 56},
    };
    for (unsigned i = 0; i < sizeof(tokens) / sizeof(*tokens); i++) {
        assert(orb_nav_compositor_begin(c, ORB_NAV_TRANSITION_IRIS, 0, 1,
            ORB_NAV_DIRECTION_RIGHT, &tokens[i], true, false));
        float reference = reference_reverse_prefix(c);
        assert(orb_nav_compositor_reverse_iris_round_start(c) == reference);
        orb_nav_compositor_cancel(c);
    }
}

static void exercise(unsigned width, unsigned height)
{
    orb_nav_compositor_t *c = orb_nav_compositor_create(width, height);
    assert(c);
    size_t count = (size_t)width * height;
    uint16_t *band = calloc(count, sizeof(*band));
    assert(band);
    for (unsigned pattern = 0; pattern < 5; pattern++) {
        for (unsigned slot = 0; slot < 2; slot++) {
            assert(orb_nav_compositor_capture_begin(c, slot, pattern + 1));
            uint16_t *pixels = orb_nav_compositor_pixels(c, slot);
            for (size_t i = 0; i < count; i++) {
                uint32_t random = random_value();
                pixels[i] = pattern == 0 ? 0 : pattern == 1 ? 0x001f :
                    pattern == 2 ? (random % 997 == 0 ? (uint16_t)random : 0) :
                    pattern == 3 ? (random % 3 == 0 ? (uint16_t)random : 0) : (uint16_t)random;
                if (!slot && pattern == 1) pixels[i] = orb_nav_dim(0x001f, 205);
            }
            assert(orb_nav_compositor_capture_complete(c, slot));
        }
        compare(c);
        /* Erase across summary boundaries; stale bounds must remain harmless,
         * and new ink outside the old bounds must become visible immediately. */
        unsigned y = height > 34 ? 30 : 0, rows = height - y > 5 ? 5 : height - y;
        assert(orb_nav_compositor_refresh_band(c, 0, 0, y, width, rows,
            band, width * 2, false, 20));
        compare(c);
        memset(band, 0xff, count * sizeof(*band));
        assert(orb_nav_compositor_patch_begin(c, 1, 21));
        assert(orb_nav_compositor_capture_band(c, 1, width - 1, 0, 1, height,
            band, 2, true));
        orb_nav_compositor_patch_end(c, 1);
        compare(c);
        assert(orb_nav_compositor_swap(c, 0, 1));
        compare(c);
        memset(band, 0, count * sizeof(*band));
    }
    free(band);
    orb_nav_compositor_destroy(c);
}

int main(void)
{
    static const unsigned sizes[] = {1, 31, 32, 33, 64, 97, 466, 1024};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(*sizes); i++)
        exercise(sizes[i], sizes[i]);
    exercise(73, 127);
    puts("reverse prefix: exact full-plane oracle across fills, patches, erasure and swaps passed");
    return 0;
}
