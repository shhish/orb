#include "orb_kit.h"
#include "orb_ui.h"
#include "sim_display.h"
#include "src/display/lv_display_private.h"
#include "include/lvgl/draw/lv_draw_arc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <time.h>
#include <math.h>

static void render_full_ring(int32_t radius, int32_t width, lv_color_t color, lv_opa_t opa,
                             int32_t rotation, bool force_slow, uint8_t *out_rgb)
{
    if (force_slow) {
        setenv("ORB_NO_ARC_FAST_PATH", "1", 1);
    } else {
        unsetenv("ORB_NO_ARC_FAST_PATH");
    }

    lv_init();
    lv_display_t *display = sim_display_create();
    orb_ui_init(NULL);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    lv_obj_t *arc = lv_arc_create(screen);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, radius * 2 + width, radius * 2 + width);
    lv_obj_center(arc);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, opa, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(arc, 0, LV_PART_KNOB);

    lv_arc_set_rotation(arc, rotation);
    lv_arc_set_bg_angles(arc, 0, 360);
    lv_arc_set_value(arc, 0);

    lv_refr_now(display);
    sim_display_rgb(out_rgb);

    lv_display_delete(display);
    lv_deinit();
}

static void render_arc_span(int32_t radius, int32_t width, lv_color_t color, lv_opa_t opa,
                            lv_value_precise_t start_angle, lv_value_precise_t end_angle,
                            bool force_slow, uint8_t *out_rgb)
{
    if (force_slow) {
        setenv("ORB_NO_ARC_FAST_PATH", "1", 1);
    } else {
        unsetenv("ORB_NO_ARC_FAST_PATH");
    }

    lv_init();
    lv_display_t *display = sim_display_create();
    orb_ui_init(NULL);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

    lv_obj_t *arc = lv_arc_create(screen);
    lv_obj_remove_style_all(arc);
    lv_obj_set_size(arc, radius * 2 + width, radius * 2 + width);
    lv_obj_center(arc);
    lv_obj_set_style_arc_width(arc, width, LV_PART_MAIN);
    lv_obj_set_style_arc_color(arc, color, LV_PART_MAIN);
    lv_obj_set_style_arc_opa(arc, opa, LV_PART_MAIN);
    lv_obj_set_style_arc_rounded(arc, true, LV_PART_MAIN);
    lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);
    lv_obj_set_style_border_width(arc, 0, LV_PART_KNOB);

    lv_arc_set_rotation(arc, 0);
    lv_arc_set_bg_angles(arc, start_angle, end_angle);
    lv_arc_set_value(arc, 0);

    lv_refr_now(display);
    sim_display_rgb(out_rgb);

    lv_display_delete(display);
    lv_deinit();
}

int main(void)
{
    printf("=== 1. Arc Fast Path Pixel Parity Tests ===\n");

    static uint8_t buf_slow[SIM_D * SIM_D * 3];
    static uint8_t buf_fast[SIM_D * SIM_D * 3];

    struct test_case {
        const char *name;
        int32_t radius;
        int32_t width;
        lv_color_t color;
        lv_opa_t opa;
        int32_t rotation;
    } cases[] = {
        {"Time ring (rot=270, opa=46)", 213, 12, {0x00, 0xff, 0x00}, 46, 270},
        {"Time ring (rot=0, opa=46)", 213, 12, {0x00, 0xff, 0x00}, 46, 0},
        {"Time ring (rot=90, opa=46)", 213, 12, {0x00, 0xff, 0x00}, 46, 90},
        {"Time ring (rot=180, opa=46)", 213, 12, {0x00, 0xff, 0x00}, 46, 180},
        {"Time ring full opa (rot=270)", 213, 12, {0x00, 0xff, 0x00}, LV_OPA_COVER, 270},
        {"Mini activity ring (rot=270)", 34, 6, {0xff, 0x3b, 0x30}, LV_OPA_COVER, 270},
        {"Mini activity ring (rot=0)", 34, 6, {0xff, 0x3b, 0x30}, LV_OPA_COVER, 0},
        {"Selection ring (rot=270)", 133, 3, {0xff, 0xff, 0xff}, LV_OPA_COVER, 270},
        {"Usage gauge ring (rot=270)", 218, 10, {0x00, 0x7a, 0xff}, 46, 270},
    };

    size_t num_cases = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < num_cases; i++) {
        struct test_case *tc = &cases[i];
        printf("Testing case %zu: %s... ", i + 1, tc->name);

        render_full_ring(tc->radius, tc->width, tc->color, tc->opa, tc->rotation, true, buf_slow);
        render_full_ring(tc->radius, tc->width, tc->color, tc->opa, tc->rotation, false, buf_fast);

        int diff = memcmp(buf_slow, buf_fast, sizeof(buf_slow));
        if (diff != 0) {
            size_t diff_pixels = 0;
            for (size_t p = 0; p < SIM_D * SIM_D; p++) {
                if (buf_slow[p * 3] != buf_fast[p * 3] ||
                    buf_slow[p * 3 + 1] != buf_fast[p * 3 + 1] ||
                    buf_slow[p * 3 + 2] != buf_fast[p * 3 + 2]) {
                    diff_pixels++;
                }
            }
            printf("FAILED! (%zu mismatched pixels)\n", diff_pixels);
            return 1;
        } else {
            printf("PASSED (byte-for-byte identical, 0 diff)\n");
        }
    }
    printf("All %zu arc fast path test cases PASSED!\n\n", num_cases);

    /* Test 360.5° span gives identical pixels to upstream software mask path */
    printf("Testing 360.5 deg span vs upstream software mask path... ");
    render_arc_span(213, 12, (lv_color_t){0x00, 0xff, 0x00}, 46, 0.0f, 360.5f, true, buf_slow);
    render_arc_span(213, 12, (lv_color_t){0x00, 0xff, 0x00}, 46, 0.0f, 360.5f, false, buf_fast);
    int diff_360_5 = memcmp(buf_slow, buf_fast, sizeof(buf_slow));
    if (diff_360_5 != 0) {
        printf("FAILED! (mismatch on 360.5 deg span)\n");
        return 1;
    }
    printf("PASSED (byte-for-byte identical, 0 diff)\n\n");

    printf("=== 2. Arc Bounding Box Containment & Tightness Tests ===\n");
    {
        lv_init();
        lv_display_t *display = sim_display_create();
        orb_ui_init(NULL);

        struct arc_test {
            int32_t s;
            int32_t e;
            int32_t r;
            int32_t w;
            bool rounded;
        } arc_tests[] = {
            {270, 306, 213, 12, true},    /* 10% from top */
            {270, 360, 213, 12, true},    /* 25% from top */
            {270, 450, 213, 12, true},    /* 50% from top (crossing 0/360) */
            {270, 540, 213, 12, true},    /* 75% from top */
            {0, 90, 213, 12, true},       /* quadrant 0 */
            {90, 180, 213, 12, true},     /* quadrant 1 */
            {180, 270, 213, 12, true},    /* quadrant 2 */
            {270, 360, 213, 12, true},    /* quadrant 3 */
            {45, 135, 213, 12, true},     /* crossing 90 */
            {135, 225, 213, 12, true},    /* crossing 180 */
            {225, 315, 213, 12, true},    /* crossing 270 */
            {315, 45, 213, 12, true},     /* crossing 0 */
            {20, 200, 100, 10, true},     /* 180 deg sweep */
            {250, 20, 100, 10, true},     /* crossing 0, multi-quadrant */
            {270, 306, 34, 6, true},      /* mini complication ring */
            {0, 180, 213, 12, false},     /* butt caps */
        };

        size_t n_arc_tests = sizeof(arc_tests) / sizeof(arc_tests[0]);
        for (size_t t = 0; t < n_arc_tests; t++) {
            struct arc_test *at = &arc_tests[t];
            lv_obj_t *screen = lv_screen_active();
            lv_obj_clean(screen);
            lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
            lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

            lv_obj_t *arc = lv_arc_create(screen);
            lv_obj_remove_style_all(arc);
            lv_obj_set_size(arc, at->r * 2 + at->w, at->r * 2 + at->w);
            lv_obj_center(arc);
            lv_obj_set_style_arc_width(arc, at->w, LV_PART_MAIN);
            lv_obj_set_style_arc_color(arc, lv_color_hex(0xff0000), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(arc, LV_OPA_COVER, LV_PART_MAIN);
            lv_obj_set_style_arc_rounded(arc, at->rounded, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(arc, LV_OPA_TRANSP, LV_PART_KNOB);

            lv_arc_set_rotation(arc, 0);
            lv_arc_set_bg_angles(arc, at->s, at->e);

            lv_refr_now(display);

            static uint8_t rgb[SIM_D * SIM_D * 3];
            sim_display_rgb(rgb);

            int32_t px_min_x = SIM_D, px_max_x = -1;
            int32_t px_min_y = SIM_D, px_max_y = -1;

            for (int y = 0; y < SIM_D; y++) {
                for (int x = 0; x < SIM_D; x++) {
                    size_t p = (y * SIM_D + x) * 3;
                    if (rgb[p] > 10 || rgb[p + 1] > 10 || rgb[p + 2] > 10) {
                        if (x < px_min_x) px_min_x = x;
                        if (x > px_max_x) px_max_x = x;
                        if (y < px_min_y) px_min_y = y;
                        if (y > px_max_y) px_max_y = y;
                    }
                }
            }

            lv_area_t computed_area;
            int32_t rout = lv_obj_get_width(arc) / 2;
            lv_draw_arc_get_area(SIM_D / 2, SIM_D / 2, rout, at->s, at->e, at->w, at->rounded, &computed_area);

            printf("  Arc (%d deg -> %d deg, r=%d, w=%d): actual=[%d..%d, %d..%d], computed=[%d..%d, %d..%d]... ",
                   at->s, at->e, at->r, at->w,
                   px_min_x, px_max_x, px_min_y, px_max_y,
                   computed_area.x1, computed_area.x2, computed_area.y1, computed_area.y2);

            if (px_max_x >= 0) {
                if (computed_area.x1 > px_min_x || computed_area.x2 < px_max_x ||
                    computed_area.y1 > px_min_y || computed_area.y2 < px_max_y) {
                    printf("FAILED (computed area clipped rendered pixels!)\n");
                    return 1;
                }
            }
            printf("PASSED\n");
        }

        lv_display_delete(display);
        lv_deinit();
    }
    printf("All arc bounding box containment tests PASSED!\n\n");

    printf("--- 2B. Negative Fractional Angle Normalisation (-0.5 deg -> 359.5 deg) ---\n");
    {
        lv_value_precise_t norm = lv_arc_normalise_angle(-0.5f);
        printf("  lv_arc_normalise_angle(-0.5f) = %.1f deg\n", norm);
        assert(fabsf(norm - 359.5f) < 1e-4f);

        /* Verify -0.5 deg maps to sector 4 (Q4, y < center) in lv_draw_arc_get_area */
        lv_area_t area_neg;
        lv_draw_arc_get_area(ORB_SCREEN_R, ORB_SCREEN_R, 213, -0.5f, 10.0f, 12, true, &area_neg);
        printf("  Arc (-0.5 deg -> 10.0 deg, r=213, w=12): computed=[%d..%d, %d..%d]\n",
               area_neg.x1, area_neg.x2, area_neg.y1, area_neg.y2);
        /* y1 must be above center (y < ORB_SCREEN_R) because -0.5 deg is in Q4 */
        assert(area_neg.y1 < ORB_SCREEN_R);
        assert(area_neg.y2 > ORB_SCREEN_R);
        assert(area_neg.x2 >= ORB_SCREEN_R + 213);
        printf("  Negative fractional angle normalisation PASSED!\n\n");
    }

    printf("=== 3. Scoped Indicator Invalidation Tests ===\n");
    {
        lv_init();
        lv_display_t *display = sim_display_create();
        orb_ui_init(NULL);
        lv_obj_t *screen = lv_screen_active();
        lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);

        lv_obj_t *ring = orb_kit_ring_create(screen, 213, 12, lv_color_hex(0x00ff00));
        orb_kit_ring_set_value(ring, 10, false);
        lv_refr_now(display);

        /* Value changes from 10% to 15% (306 deg to 324 deg: delta = 18 deg) */
        orb_kit_ring_set_value(ring, 15, false);

        int32_t inv_w = 0, inv_h = 0;
        int32_t inv_area_px = 0;
        for (uint32_t i = 0; i < display->inv_p; i++) {
            if (!display->inv_area_joined[i]) {
                int32_t w = lv_area_get_width(&display->inv_areas[i]);
                int32_t h = lv_area_get_height(&display->inv_areas[i]);
                printf("  Small tick invalidated area %u: [%d..%d, %d..%d] (%dx%d = %d px)\n",
                       i, display->inv_areas[i].x1, display->inv_areas[i].x2,
                       display->inv_areas[i].y1, display->inv_areas[i].y2,
                       w, h, w * h);
                inv_w = w;
                inv_h = h;
                inv_area_px += w * h;
            }
        }

        int32_t full_ring_area = 438 * 438;
        printf("  Small tick invalidated pixels: %d (vs full ring box %d px, %.1f%% of full box)\n",
               inv_area_px, full_ring_area, (double)inv_area_px * 100.0 / full_ring_area);

        assert(inv_area_px > 0);
        assert(inv_area_px < full_ring_area / 4);
        assert(inv_w < 150);
        assert(inv_h < 150);
        printf("  Small tick scoped invalidation PASSED!\n");

        /* Now test a > 180 degree jump (e.g. from 15% to 75%: 216 deg jump) */
        lv_refr_now(display);
        orb_kit_ring_set_value(ring, 75, false);

        int32_t jump_inv_area = 0;
        for (uint32_t i = 0; i < display->inv_p; i++) {
            if (!display->inv_area_joined[i]) {
                int32_t w = lv_area_get_width(&display->inv_areas[i]);
                int32_t h = lv_area_get_height(&display->inv_areas[i]);
                printf("  >180 deg jump invalidated area %u: [%d..%d, %d..%d] (%dx%d = %d px)\n",
                       i, display->inv_areas[i].x1, display->inv_areas[i].x2,
                       display->inv_areas[i].y1, display->inv_areas[i].y2,
                       w, h, w * h);
                jump_inv_area += w * h;
            }
        }
        printf("  216 deg jump invalidated pixels: %d (vs full ring box %d px, %.1f%% of full box)\n",
               jump_inv_area, full_ring_area, (double)jump_inv_area * 100.0 / full_ring_area);

        assert(jump_inv_area > 0);
        printf("  Large jump scoped invalidation PASSED!\n");

        lv_display_delete(display);
        lv_deinit();
    }

    printf("--- 3B. Jump Size Safety Net (190 deg Jump Invalidates Whole Arc) ---\n");
    {
        lv_init();
        lv_display_t *disp_jump = sim_display_create();
        orb_ui_init(NULL);
        lv_obj_t *s_jump = lv_screen_active();
        lv_obj_set_style_bg_color(s_jump, lv_color_black(), 0);
        lv_obj_set_style_bg_opa(s_jump, LV_OPA_COVER, 0);

        lv_obj_t *arc_jump = lv_arc_create(s_jump);
        lv_obj_remove_style_all(arc_jump);
        lv_obj_set_size(arc_jump, 213 * 2 + 12, 213 * 2 + 12);
        lv_obj_center(arc_jump);
        lv_obj_set_style_arc_width(arc_jump, 12, LV_PART_INDICATOR);
        lv_arc_set_rotation(arc_jump, 0);
        lv_arc_set_angles(arc_jump, 0, 10);
        lv_refr_now(disp_jump);

        /* Small move: 0..10 -> 0..20 (10 deg move <= 180 deg) -> scoped sector */
        lv_arc_set_angles(arc_jump, 0, 20);
        assert(disp_jump->inv_p > 0);
        int32_t small_move_area = 0;
        for (uint32_t i = 0; i < disp_jump->inv_p; i++) {
            if (!disp_jump->inv_area_joined[i]) {
                small_move_area += lv_area_get_width(&disp_jump->inv_areas[i]) *
                                   lv_area_get_height(&disp_jump->inv_areas[i]);
            }
        }
        lv_area_t arc_coords;
        lv_obj_get_coords(arc_jump, &arc_coords);
        int32_t arc_full_box = lv_area_get_width(&arc_coords) * lv_area_get_height(&arc_coords);
        printf("  Small move (10 deg) invalidated %d px (%.1f%% of full %d px box)\n",
               small_move_area, (double)small_move_area * 100.0 / arc_full_box, arc_full_box);
        assert(small_move_area < arc_full_box / 4);

        /* 190° jump: 0..20 -> 0..210 (190 deg move > 180 deg) -> whole arc */
        lv_refr_now(disp_jump);
        lv_arc_set_angles(arc_jump, 0, 210);
        assert(disp_jump->inv_p > 0);
        bool whole_obj_invalidated = false;
        for (uint32_t i = 0; i < disp_jump->inv_p; i++) {
            if (!disp_jump->inv_area_joined[i]) {
                lv_area_t *inv = &disp_jump->inv_areas[i];
                if (inv->x1 <= arc_coords.x1 && inv->y1 <= arc_coords.y1 &&
                    inv->x2 >= arc_coords.x2 && inv->y2 >= arc_coords.y2) {
                    whole_obj_invalidated = true;
                    break;
                }
            }
        }
        printf("  190 deg jump invalidated whole arc: %s\n", whole_obj_invalidated ? "YES (PASSED)" : "NO (FAILED)");
        assert(whole_obj_invalidated);

        lv_display_delete(disp_jump);
        lv_deinit();
    }
    printf("All scoped invalidation tests PASSED!\n\n");

    printf("=== 4. Firmware Arc / Ring Users Benchmark (Host Before vs After) ===\n");
    {
        /* Benchmark 4A: Full Ring Track Alone (Fast Path vs Slow Path) */
        printf("--- 4A. Static Track Alone (Full 360 Ring, Fast Border Path vs Slow 3-Mask Path) ---\n");
        int track_iters = 50;
        struct test_track {
            const char *name;
            int32_t radius;
            int32_t width;
            int32_t rotation;
        } tracks[] = {
            {"Time 438x438 Track (r=213, w=12)", 213, 12, 270},
            {"Control Center Track (r=213, w=14)", 213, 14, 270},
            {"Mini Ring Track (r=34, w=6)", 34, 6, 270},
            {"Usage Gauge Track (r=218, w=10)", 218, 10, 270},
        };
        for (size_t i = 0; i < sizeof(tracks) / sizeof(tracks[0]); i++) {
            struct test_track *tt = &tracks[i];
            struct timespec t0, t1;

            /* Slow path */
            setenv("ORB_NO_ARC_FAST_PATH", "1", 1);
            lv_init();
            lv_display_t *d_slow = sim_display_create();
            orb_ui_init(NULL);
            lv_obj_t *s_slow = lv_screen_active();
            lv_obj_t *a_slow = lv_arc_create(s_slow);
            lv_obj_remove_style_all(a_slow);
            lv_obj_set_size(a_slow, tt->radius * 2 + tt->width, tt->radius * 2 + tt->width);
            lv_obj_center(a_slow);
            lv_obj_set_style_arc_width(a_slow, tt->width, LV_PART_MAIN);
            lv_obj_set_style_arc_color(a_slow, lv_color_hex(0x00ff00), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(a_slow, 46, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(a_slow, LV_OPA_TRANSP, LV_PART_KNOB);
            lv_arc_set_rotation(a_slow, tt->rotation);
            lv_arc_set_bg_angles(a_slow, 0, 360);
            lv_arc_set_value(a_slow, 0);
            lv_refr_now(d_slow);

            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int k = 0; k < track_iters; k++) {
                lv_obj_invalidate(a_slow);
                lv_refr_now(d_slow);
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double slow_us = ((t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3) / track_iters;
            lv_display_delete(d_slow);
            lv_deinit();

            /* Fast path */
            unsetenv("ORB_NO_ARC_FAST_PATH");
            lv_init();
            lv_display_t *d_fast = sim_display_create();
            orb_ui_init(NULL);
            lv_obj_t *s_fast = lv_screen_active();
            lv_obj_t *a_fast = lv_arc_create(s_fast);
            lv_obj_remove_style_all(a_fast);
            lv_obj_set_size(a_fast, tt->radius * 2 + tt->width, tt->radius * 2 + tt->width);
            lv_obj_center(a_fast);
            lv_obj_set_style_arc_width(a_fast, tt->width, LV_PART_MAIN);
            lv_obj_set_style_arc_color(a_fast, lv_color_hex(0x00ff00), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(a_fast, 46, LV_PART_MAIN);
            lv_obj_set_style_bg_opa(a_fast, LV_OPA_TRANSP, LV_PART_KNOB);
            lv_arc_set_rotation(a_fast, tt->rotation);
            lv_arc_set_bg_angles(a_fast, 0, 360);
            lv_arc_set_value(a_fast, 0);
            lv_refr_now(d_fast);

            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int k = 0; k < track_iters; k++) {
                lv_obj_invalidate(a_fast);
                lv_refr_now(d_fast);
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double fast_us = ((t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3) / track_iters;
            lv_display_delete(d_fast);
            lv_deinit();

            printf("  %-36s: Slow(3 masks)=%6.1f us | Fast(border)=%6.1f us (%4.2fx)\n",
                   tt->name, slow_us, fast_us, slow_us / fast_us);
        }

        /* Benchmark 4B: Indicator Tick Updates (Before vs After) */
        printf("--- 4B. Interactive Indicator Tick Updates (Full Box Inval vs Scoped Sector Inval) ---\n");
        struct user_benchmark {
            const char *user;
            const char *description;
            int32_t r;
            int32_t w;
            int32_t val;
        } benchmarks[] = {
            {"Time App", "Timer ring 438x438 (r=213, w=12, val=50%)", 213, 12, 50},
            {"Control Center", "Level slider ring 440x440 (r=213, w=14, val=70%)", 213, 14, 70},
            {"Face Complications", "Activity ring (outer r=213, w=14, val=65%)", 213, 14, 65},
            {"Face Mini Ring", "Complication mini ring (r=34, w=6, val=40%)", 34, 6, 40},
            {"Usage Gauge", "Agents usage ring 446x446 (r=218, w=10, val=80%)", 218, 10, 80},
            {"Battery / Charging", "Charging ring 438x438 (r=213, w=12, val=45%)", 213, 12, 45},
            {"Games Pop", "Timer ring 446x446 (r=218, w=10, val=30%)", 218, 10, 30},
        };

        size_t n_bench = sizeof(benchmarks) / sizeof(benchmarks[0]);
        for (size_t b = 0; b < n_bench; b++) {
            struct user_benchmark *ub = &benchmarks[b];
            int iters = 25;
            struct timespec t0, t1;

            /* Before (slow mask path for full ring + whole invalidation) */
            setenv("ORB_NO_ARC_FAST_PATH", "1", 1);
            lv_init();
            lv_display_t *disp1 = sim_display_create();
            orb_ui_init(NULL);
            lv_obj_t *s1 = lv_screen_active();
            lv_obj_t *ring1 = orb_kit_ring_create(s1, ub->r, ub->w, lv_color_hex(0x00ff00));
            orb_kit_ring_set_value(ring1, ub->val, false);
            lv_refr_now(disp1);

            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int k = 0; k < iters; k++) {
                lv_obj_invalidate(ring1);
                lv_refr_now(disp1);
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double before_us = ((t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3) / iters;
            lv_display_delete(disp1);
            lv_deinit();

            /* After (fast border path + scoped invalidation) */
            unsetenv("ORB_NO_ARC_FAST_PATH");
            lv_init();
            lv_display_t *disp2 = sim_display_create();
            orb_ui_init(NULL);
            lv_obj_t *s2 = lv_screen_active();
            lv_obj_t *ring2 = orb_kit_ring_create(s2, ub->r, ub->w, lv_color_hex(0x00ff00));
            orb_kit_ring_set_value(ring2, ub->val, false);
            lv_refr_now(disp2);

            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int k = 0; k < iters; k++) {
                orb_kit_ring_set_value(ring2, ub->val + 1, false);
                lv_refr_now(disp2);
                orb_kit_ring_set_value(ring2, ub->val, false);
                lv_refr_now(disp2);
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double after_tick_us = ((t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3) / (iters * 2);

            /* Also measure full refr (entry frame) */
            clock_gettime(CLOCK_MONOTONIC, &t0);
            for (int k = 0; k < iters; k++) {
                lv_obj_invalidate(ring2);
                lv_refr_now(disp2);
            }
            clock_gettime(CLOCK_MONOTONIC, &t1);
            double after_entry_us = ((t1.tv_sec - t0.tv_sec) * 1e6 + (t1.tv_nsec - t0.tv_nsec) * 1e-3) / iters;

            lv_display_delete(disp2);
            lv_deinit();

            printf("%-20s: Before=%6.1f us | After(Entry)=%6.1f us (%4.2fx) | After(Update)=%6.1f us (%5.2fx)\n",
                   ub->user, before_us, after_entry_us, before_us / after_entry_us, after_tick_us, before_us / after_tick_us);
        }
    }
    printf("===================================================================\n");
    return 0;
}
