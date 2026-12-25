/*
 * Draws the scenes on the Mac with the board's own renderer, band by band,
 * and writes them as PPM. Also reports what each frame would cost on the wire.
 *
 *   render OUTDIR
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gfx.h"
#include "scenes.h"

static gfx_frame_t frame;
static gfx_color_t pool[64 * 1024];

static void write_ppm(const char *path)
{
    static uint8_t rgb[GFX_SIZE * GFX_SIZE * 3];
    static gfx_color_t band_buf[GFX_SIZE * GFX_BAND_ROWS];
    memset(rgb, 0, sizeof(rgb));
    for (int band = 0; band < GFX_BANDS; band++) {
        int x0, x1, y0, y1;
        gfx_band_span(band, &x0, &x1, &y0, &y1);
        gfx_draw_band(&frame, band, band_buf);
        const gfx_color_t *p = band_buf;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++, p++) {
                uint16_t c = (uint16_t)(*p << 8 | *p >> 8);
                float dx = x + 0.5f - GFX_SIZE / 2.0f, dy = y + 0.5f - GFX_SIZE / 2.0f;
                if (dx * dx + dy * dy > GFX_SIZE * GFX_SIZE / 4.0f) {
                    continue;
                }
                uint8_t *out = rgb + (y * GFX_SIZE + x) * 3;
                out[0] = (uint8_t)((c >> 11) * 255 / 31);
                out[1] = (uint8_t)((c >> 5 & 63) * 255 / 63);
                out[2] = (uint8_t)((c & 31) * 255 / 31);
            }
        }
    }
    FILE *f = fopen(path, "wb");
    if (!f) {
        perror(path);
        exit(1);
    }
    fprintf(f, "P6\n%d %d\n255\n", GFX_SIZE, GFX_SIZE);
    fwrite(rgb, 1, sizeof(rgb), f);
    fclose(f);
}

int main(int argc, char **argv)
{
    if (argc != 2) {
        fprintf(stderr, "usage: %s OUTDIR\n", argv[0]);
        return 2;
    }
    gfx_frame_init(&frame, pool, sizeof(pool) / sizeof(pool[0]));
    for (int s = 0; s < SCENE_COUNT; s++) {
        scene_draw(&frame, (scene_t)s, 12.3f, 137.0f);
        char path[1024];
        snprintf(path, sizeof(path), "%s/%s.ppm", argv[1], scene_name((scene_t)s));
        write_ppm(path);
        struct timespec a, b;
        clock_gettime(CLOCK_MONOTONIC, &a);
        static gfx_color_t buf[GFX_SIZE * GFX_BAND_ROWS];
        for (int n = 0; n < 200; n++) {
            scene_draw(&frame, (scene_t)s, n / 60.0f, n * 6.0f);
            for (int band = 0; band < GFX_BANDS; band++) {
                gfx_draw_band(&frame, band, buf);
            }
        }
        clock_gettime(CLOCK_MONOTONIC, &b);
        double ms = (b.tv_sec - a.tv_sec) * 1e3 + (b.tv_nsec - a.tv_nsec) / 1e6;
        printf("%-6s items %3d dropped %d glass_px %zu host %.3f ms/frame\n", scene_name((scene_t)s), frame.count,
               frame.dropped, frame.glass_pool_used, ms / 200);
    }
    return 0;
}
