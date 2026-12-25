/*
 * Draws random rings and writes every pixel to stdout. Built twice, with and
 * without GFX_ARC_EXACT, the two streams must match: the solid-run fast path
 * may not change a pixel.
 */
#include <stdio.h>
#include <stdlib.h>

#include "gfx.h"

static gfx_frame_t f;

static float rnd(float lo, float hi) { return lo + (hi - lo) * (float)rand() / (float)RAND_MAX; }

int main(void)
{
    static gfx_color_t buf[GFX_SIZE * GFX_BAND_ROWS];
    gfx_frame_init(&f, NULL, 0);
    srand(7);
    for (int n = 0; n < 1500; n++) {
        gfx_begin(&f);
        float sweep = n % 5 == 0 ? 1 : rnd(0.001f, 1);
        gfx_arc(&f, rnd(100, 366), rnd(100, 366), rnd(2, 232), rnd(1, 30), rnd(0, 1), sweep, GFX_RGB(255, 255, 255),
                n % 3 ? 255 : 180);
        gfx_end(&f);
        for (int band = 0; band < GFX_BANDS; band++) {
            int x0, x1, y0, y1;
            gfx_band_span(band, &x0, &x1, &y0, &y1);
            gfx_draw_band(&f, band, buf);
            fwrite(buf, sizeof(gfx_color_t), (size_t)(x1 - x0 + 1) * (y1 - y0 + 1), stdout);
        }
    }
    return 0;
}
