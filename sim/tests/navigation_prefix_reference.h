/* Exact pre-optimization pixel oracle, also used to report old/new scan cost. */
#pragma once
#include "../../firmware/components/orb_nav/orb_nav_compositor_private.h"
#include <math.h>
static float reference_reverse_prefix(orb_nav_compositor_t *c)
{
    if (!c) return 0;
    c->release_start = 0;
    if (c->kind != ORB_NAV_TRANSITION_IRIS || !c->reverse || c->reduced_motion || c->glyph_visible) return 0;
    float cx = c->token.x + c->token.width * .5f, cy = c->token.y + c->token.height * .5f;
    float far_x = fmaxf(cx, c->width - 1 - cx), far_y = fmaxf(cy, c->height - 1 - cy);
    float maximum = hypotf(far_x, far_y) + 1;
    float initial = fmaxf(c->token.width, c->token.height) * .5f;
    if (maximum <= initial) return 0;
    /* A panel-edge pixel with nonzero coverage has its centre inside R+.5.
     * Include another pixel for the aperture's AA edge and .125px for float
     * reconstruction. A cancelled drag must return to source-identical ink. */
    float panel_radius = fminf(c->width, c->height) * .5f + .5f;
    float distance = hypotf(cx - (c->width - 1) * .5f, cy - (c->height - 1) * .5f) + panel_radius;
    /* With no decorative rim, a geometric aperture can traverse only black
     * canvas for several frames. Skip that source-identical interval too:
     * compare immutable planes once at admission, never during rendering. */
    const uint16_t *source = c->slots[c->from].pixels;
    const uint16_t *backdrop = c->slots[c->to].pixels;
    int32_t token_x2 = c->token.x * 2 + c->token.width;
    int32_t token_y2 = c->token.y * 2 + c->token.height;
    int64_t panel_diameter = (c->width < c->height ? c->width : c->height) + 1;
    uint64_t farthest_square = 0;
    bool differs = false;
    for (unsigned y = 0; y < c->height; y++) {
        int64_t panel_y2 = (int64_t)y * 2 - (c->height - 1);
        int64_t token_dy2 = (int64_t)y * 2 - token_y2;
        for (unsigned x = 0; x < c->width; x++) {
            size_t index = (size_t)y * c->width + x;
            if (source[index] == orb_nav_dim(backdrop[index], 205)) continue;
            int64_t panel_x2 = (int64_t)x * 2 - (c->width - 1);
            if (panel_x2 * panel_x2 + panel_y2 * panel_y2 >= panel_diameter * panel_diameter) continue;
            int64_t token_dx2 = (int64_t)x * 2 - token_x2;
            uint64_t square = (uint64_t)(token_dx2 * token_dx2 + token_dy2 * token_dy2);
            if (square > farthest_square) farthest_square = square;
            differs = true;
        }
    }
    if (differs) distance = sqrtf((float)farthest_square) * .5f;
    float invisible_radius = distance + 1.125f;
    if (invisible_radius <= initial) return 0;
    c->release_start = fminf(1, fmaxf(0, (maximum - invisible_radius) / (maximum - initial)));
    return c->release_start;
}
