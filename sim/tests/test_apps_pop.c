/* D2: real Apps admission, sampled motion and per-refresh layer accounting.
 * Include the collector to read every frame, including sub-50 ms host frames;
 * the production logger deliberately reports only slow refreshes. */
#include "apps_screen.h"
#include "orb_fonts.h"
#include "orb_kit_effects.h"
#include "orb_ui.h"
#include "sim_display.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROFILE_LOG(tag, line) ((void)0)
#include "../../firmware/third_party/lvgl__lvgl/src/core/lv_refr_profile.c"

static uint32_t s_now = 100000;
static uint8_t s_incremental[SIM_D * SIM_D * 3], s_full[SIM_D * SIM_D * 3];
static uint32_t tick(void) { return s_now; }
static uint32_t defer_refresh(lv_display_t *display) { (void)display; return 1; }

static lv_obj_t *disc(lv_obj_t *root, unsigned index)
{
    unsigned found = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *child = lv_obj_get_child(root, i);
        if (lv_obj_is_clickable(child) && found++ == index) return child;
    }
    return NULL;
}

static void raster_spring_damage(lv_obj_t *page, lv_display_t *display)
{
    /* A full-ink source exposes the extra pixel outside its native rectangle.
     * Apps' larger circle damage must not hide a raster invalidation bug. */
    lv_obj_t *ink = lv_obj_create(page);
    lv_obj_remove_style_all(ink); lv_obj_set_pos(ink, 200, 200); lv_obj_set_size(ink, 32, 32);
    lv_obj_set_style_bg_color(ink, lv_color_white(), 0);
    lv_obj_set_style_bg_opa(ink, LV_OPA_COVER, 0);
    lv_obj_set_raster(ink, true);
    lv_obj_raster_prepare(ink);
    lv_obj_invalidate(page); lv_refr_now(display);
    const uint16_t scales[] = {272, 256, 264, 0, 257, 256};
    for (unsigned i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        lv_obj_set_raster_scale_spring(ink, scales[i]); lv_refr_now(display);
        sim_display_rgb(s_incremental);
        lv_obj_invalidate(page); lv_refr_now(display); sim_display_rgb(s_full);
        assert(!memcmp(s_incremental, s_full, sizeof(s_full)));
    }
    lv_obj_delete(ink);
}

int main(int argc, char **argv)
{
    const char *profile = argc > 1 ? argv[1] : "default";
    const char *out = argc > 2 && strcmp(argv[2], "-") ? argv[2] : NULL;
    bool legacy = argc > 3 && !strcmp(argv[3], "legacy");
    bool cold = argc > 4 && !strcmp(argv[4], "cold");
    bool pressure = argc > 4 && !strcmp(argv[4], "pressure");
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); assert(display);
    orb_ui_init(NULL);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    if (!strcmp(profile, "ax3")) assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    if (!strcmp(profile, "reduce-motion")) orb_ui_set_reduce_motion(true);
    orb_apps_view_t *view = orb_apps_view_create(false, NULL, NULL, NULL); assert(view);
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(page); lv_obj_set_size(page, SIM_D, SIM_D);
    lv_obj_set_scrollable(page, false);
    assert(orb_apps_view_build(view, page, false, true));
    orb_screen_instance_t *instance = orb_apps_view_current(view);
    lv_obj_t *root = orb_screen_root(instance);
    orb_screen_visibility(instance, ORB_VISIBILITY_ACTIVE);
    orb_kit_arrival_complete(root, false); orb_kit_motion_finish(root);
    orb_kit_motion_set_active(root, true);
    lv_obj_update_layout(root); lv_refr_now(display);
    sim_display_rgb(s_full);
    uint8_t settled[sizeof(s_full)]; memcpy(settled, s_full, sizeof(settled));
    lv_area_t bounds[7];
    for (unsigned i = 0; i < 7; i++) lv_obj_get_coords(disc(root, i), &bounds[i]);
    if (cold || pressure) lv_obj_raster_drop_subtree(root);
    if (pressure) lv_obj_raster_cache_set_paused(true);
    lv_timer_pause(lv_display_get_refr_timer(display));
    /* Style damage resumes LVGL's timer. Defer its automatic callback so the
     * explicit refresh below measures the actual dirty frame exactly once. */
    lv_display_set_refresh_gate_cb(display, defer_refresh);
    if (legacy) {
        for (unsigned i = 0; i < 7; i++) orb_kit_pop_in_arrival(disc(root, i));
    } else (void)orb_apps_arrival_prepare(instance, true);
    orb_kit_arrival_complete(root, true);
    assert(orb_ui_reduce_motion() || orb_kit_motion_settling(root));
    puts("ms,total_us,layers,layer_bytes,layer_draw_us,draw_us,raster_bytes");
    for (unsigned frame = 0; frame <= 24; frame++) {
        unsigned ms = frame * 16;
        if (pressure && ms >= 320) lv_obj_raster_cache_set_paused(false);
        if (frame) { s_now += 16; lv_timer_handler(); }
        lv_refr_now(display);
        printf("%u,%llu,%u,%u,%u,%u,", ms,
            (unsigned long long)(lv_refr_profile_now() - s_frame.started),
            s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].n,
            s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].bytes,
            s_frame.kinds[LV_REFR_PROF_LAYER_DRAW].us,
            s_frame.kinds[LV_REFR_PROF_LABEL].us + s_frame.kinds[LV_REFR_PROF_IMAGE].us +
                s_frame.kinds[LV_REFR_PROF_LAYER_DRAW].us + s_frame.kinds[LV_REFR_PROF_OTHER].us);
        lv_obj_raster_stats_t raster; lv_obj_raster_get_stats(&raster);
        printf("%u\n", raster.bytes);
        if (!legacy && !pressure) assert(!s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].n);
        if (pressure) assert(s_frame.kinds[LV_REFR_PROF_LAYER_ALLOC].bytes < 300000);
        for (unsigned i = 0; i < 7; i++) {
            lv_area_t current; lv_obj_get_coords(disc(root, i), &current);
            assert(!memcmp(&current, &bounds[i], sizeof(current)));
            if (!legacy && !pressure) assert(lv_obj_get_style_transform_scale_x(disc(root, i), 0) == 256);
        }
        sim_display_rgb(s_incremental);
        if (out && (ms == 0 || ms == 16 || ms == 48 || ms == 80 || ms == 144 ||
                    ms == 224 || ms == 320 || ms == 352 || ms == 384)) {
            char path[512]; snprintf(path, sizeof(path), "%s/%s-%03u.png", out, profile, ms);
            assert(sim_display_save_png(path));
        }
        lv_obj_invalidate(page); lv_refr_now(display); sim_display_rgb(s_full);
        assert(!memcmp(s_incremental, s_full, sizeof(s_full)));
        if (ms >= 352) assert(!memcmp(settled, s_full, sizeof(settled)));
    }
    assert(!orb_kit_motion_settling(root));
    /* A fresh arm can be interrupted without leaving a contracted target. */
    (void)orb_apps_arrival_prepare(instance, true);
    orb_kit_arrival_complete(root, true);
    s_now += 48; lv_timer_handler();
    orb_kit_motion_finish(root);
    lv_obj_invalidate(page); lv_refr_now(display); sim_display_rgb(s_full);
    assert(!memcmp(settled, s_full, sizeof(settled)));
    orb_apps_view_destroy(view);
    raster_spring_damage(page, display);
    lv_obj_delete(page);
    puts("apps pop: sampled damage, exact settled endpoint and interruption passed");
    return 0;
}
