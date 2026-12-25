/* Dense A8 oracle versus production compact masks. Restored random input,
 * guarded padded bands, exact bytes before timing, warm 501-call median/p95. */
#define main blur_regressions_main
#include "test_blur.c"
#undef main
#include "../../orb_glass_masks.h"
#include <time.h>

static double now_seconds(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC_RAW, &t);
    return t.tv_sec + t.tv_nsec * 1e-9;
}
static int compare_time(const void *a, const void *b)
{
    double x = *(const double *)a, y = *(const double *)b;
    return (x > y) - (x < y);
}
static void dense_draw(fixture_t *f, lv_draw_buf_t *mask, const lv_area_t *area, lv_color_t color, lv_opa_t opa)
{
    lv_draw_image_dsc_t d;
    lv_draw_image_dsc_init(&d);
    d.src = mask; d.recolor = color; d.opa = opa;
    d.rgb565_neutral_shadow = lv_color_to_u16(color) == 0;
    lv_draw_sw_image(&f->task, &d, area);
}
static uint32_t s_random = 42;
static uint32_t random_word(void)
{
    s_random ^= s_random << 13; s_random ^= s_random >> 17; s_random ^= s_random << 5;
    return s_random;
}
static void exercise(int w, int h, int step, bool timing)
{
    CHECK(orb_glass_masks_begin(w, h, step));
    while (!orb_glass_masks_slice()) {}
    orb_glass_masks_t *m = orb_glass_masks_lookup(w, h, step);
    CHECK(m != NULL); if (!m) exit(1);
    int dw = m->dark.w, dh = m->dark.h;
    uint8_t *dark = calloc(dw * dh, 1), *rim = calloc(m->w * m->h, 1);
    orb_rim_px_t *normals = calloc(6 * (m->w + m->h), sizeof(*normals));
    orb_capsule_t glass = {SHADOW_PAD, SHADOW_PAD, m->w, m->h};
    orb_capsule_t rest = {SHADOW_PAD + (m->w - w) / 2, SHADOW_PAD + (m->h - h) / 2, w, h};
    int n = orb_sdf_masks(dark, dw, dw, dh, normals, 6 * (m->w + m->h), rest, glass,
                          SHADOW_OFF_Y, SHADOW_SIGMA, SHADOW_OPA, EDGE_OPA);
    bool normals_match = n == m->rim_n;
    for (int i = 0; normals_match && i < n; i++) {
        const orb_rim_px_t *a = &normals[i], *b = &m->rim_px[i];
        normals_match = a->x == b->x && a->y == b->y && a->ring == b->ring && a->nx == b->nx && a->ny == b->ny;
    }
    CHECK(normals_match); /* Struct padding is not part of the encoded normals. */
    uint8_t *row = malloc(dw);
    for (int y = 0; y < dh; y++) {
        orb_glass_plane_read(&m->dark, y, 0, dw, row);
        CHECK(!memcmp(row, dark + y * dw, dw));
    }
    const lv_color_format_t formats[] = {LV_COLOR_FORMAT_RGB565, LV_COLOR_FORMAT_RGB565_SWAPPED,
        LV_COLOR_FORMAT_ARGB8888, LV_COLOR_FORMAT_RGB888, LV_COLOR_FORMAT_A8};
    const unsigned opacities[] = {0, 2, 3, 64, 127, 252, 253, 254, 255};
    lv_draw_buf_t buffers[2];
    CHECK(lv_draw_buf_init(&buffers[0], dw, dh, LV_COLOR_FORMAT_A8, dw, dark, dw * dh) == LV_RESULT_OK);
    CHECK(lv_draw_buf_init(&buffers[1], m->w, m->h, LV_COLOR_FORMAT_A8, m->w, rim, m->w * m->h) == LV_RESULT_OK);
    /* Unaligned origins, clipped left/right/rows and layer padding must all
     * preserve LVGL's format-specific rounding (including neutral shadows). */
    for (unsigned fmt = 0; fmt < sizeof(formats) / sizeof(formats[0]); fmt++) {
        fixture_t f;
        fixture_init(&f, dw, dh, formats[fmt], 7, 31);
        f.layer.color_format = formats[fmt];
        for (int y = 0; y < dh; y++) for (int x = 0; x < dw; x++)
            for (int c = 0; c < f.bytes; c++) pixel(&f, x, y)[c] = random_word();
        save_before(&f);
        uint8_t *expected = malloc(f.size);
        for (unsigned angle = 0; angle < 4; angle++) {
            float degrees = angle * 91.25f, amount = angle / 3.f, lx, ly;
            orb_glass_masks_light_vector(degrees, &lx, &ly);
            orb_sdf_rim_light(rim, m->w, normals, n, lx, ly, amount);
            orb_glass_masks_relight(m, degrees, amount);
            for (int y = 0; y < m->h; y++) {
                orb_glass_plane_read(&m->rim, y, 0, m->w, row);
                CHECK(!memcmp(row, rim + y * m->w, m->w));
            }
            for (unsigned op = 0; op < sizeof(opacities) / sizeof(opacities[0]); op++) {
                lv_area_t areas[2] = {f.layer.buf_area, {7 + SHADOW_PAD, 31 + SHADOW_PAD,
                    7 + SHADOW_PAD + m->w - 1, 31 + SHADOW_PAD + m->h - 1}};
                for (unsigned clipped = 0; clipped < 2; clipped++) {
                    f.task.clip_area = f.layer.buf_area;
                    if (clipped) {
                        f.task.clip_area.x1 += dw / 3; f.task.clip_area.x2 -= dw / 4;
                        f.task.clip_area.y1 += dh / 4; f.task.clip_area.y2 -= dh / 3;
                    }
                    for (unsigned compact = 0; compact < 2; compact++) {
                        memcpy(f.allocation, f.before, f.size);
                        for (unsigned plane = 0; plane < 2; plane++) {
                            lv_color_t color = plane ? lv_color_white() : lv_color_black();
                            if (!compact) dense_draw(&f, &buffers[plane], &areas[plane], color, opacities[op]);
                            else orb_glass_plane_blend(&f.layer, &f.task.clip_area, plane ? &m->rim : &m->dark,
                                                      &areas[plane], color, opacities[op]);
                        }
                        if (!compact) memcpy(expected, f.allocation, f.size);
                        else CHECK(!memcmp(expected, f.allocation, f.size));
                    }
                }
            }
        }
        if (timing && fmt < 2) {
            enum {SAMPLES = 501};
            double samples[2][SAMPLES];
            lv_area_t areas[2] = {f.layer.buf_area, {7 + SHADOW_PAD, 31 + SHADOW_PAD,
                7 + SHADOW_PAD + m->w - 1, 31 + SHADOW_PAD + m->h - 1}};
            f.task.clip_area = f.layer.buf_area;
            for (int i = -16; i < SAMPLES; i++) for (unsigned order = 0; order < 2; order++) {
                unsigned compact = order ^ (i & 1);
                memcpy(f.allocation, f.before, f.size);
                double start = now_seconds();
                for (unsigned plane = 0; plane < 2; plane++) {
                    lv_color_t color = plane ? lv_color_white() : lv_color_black();
                    if (compact) orb_glass_plane_blend(&f.layer, &f.task.clip_area, plane ? &m->rim : &m->dark,
                                                     &areas[plane], color, 255);
                    else dense_draw(&f, &buffers[plane], &areas[plane], color, 255);
                }
                if (i >= 0) samples[compact][i] = (now_seconds() - start) * 1e6;
            }
            for (unsigned compact = 0; compact < 2; compact++) {
                qsort(samples[compact], SAMPLES, sizeof(double), compare_time);
                printf("%dx%d RGB565%s %s pair-draw median=%.3f us p95=%.3f us\n", w, h, fmt ? " swapped" : "",
                    compact ? "compact" : "dense", samples[compact][SAMPLES / 2], samples[compact][SAMPLES * 95 / 100]);
            }
        }
        free(expected); fixture_free(&f);
    }
    free(row); free(dark); free(rim); free(normals);
    orb_glass_masks_clear(true);
}
int main(void)
{
    lv_init();
    const int sizes[][2] = {{56,56}, {72,72}, {250,72}, {466,104}, {144,64}, {73,91}, {1,1}};
    for (unsigned i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++)
        for (int step = -3; step <= 3; step++) exercise(sizes[i][0], sizes[i][1], step, step == 0);
    lv_deinit();
    printf("compact masks: %d checks, %d failures\n", s_checks, s_failed);
    return s_failed ? 1 : 0;
}
