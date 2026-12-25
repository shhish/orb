#pragma once
#include <math.h>

static inline float game_edge_length(float x, float y, float edge)
{
    /* Keep hypotf's exact boundary normalization. The conservative 1px inner
     * radius skips it only where rounding cannot reach the outer wall. */
    return x*x + y*y > (edge - 1)*(edge - 1) ? hypotf(x, y) : 0;
}
