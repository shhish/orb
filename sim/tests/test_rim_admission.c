#include "orb_ui.h"
#include "orb_kit.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static lv_obj_t *page(void)
{
    lv_obj_t *p = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(p);
    lv_obj_set_size(p, 466, 466);
    lv_obj_set_style_bg_color(p, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, 0);
    return p;
}
int main(void)
{
    static uint8_t reference[466 * 466 * 3], actual[sizeof(reference)];
    const char *text = "Firmware session with long streaming activity";
    lv_init();
    lv_display_t *display = sim_display_create();
    assert(display);
    orb_ui_init(NULL);
    lv_obj_t *p = page();
    orb_kit_rim_title_create(p, text, ORB_KIT_CODEX);
    lv_refr_now(display); sim_display_rgb(reference);
    lv_obj_delete(p);
    p = page();
    lv_obj_raster_stats_t before, after;
    lv_obj_raster_get_stats(&before);
    lv_obj_t *title = orb_kit_rim_title_create_lazy(p, text, ORB_KIT_CODEX);
    lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds);
    assert(!orb_kit_rim_prepare_step(title));
    lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds + 1);
    assert(orb_kit_rim_prepare_step(title));
    lv_obj_raster_get_stats(&after);
    assert(after.builds == before.builds + 2);
    assert(orb_kit_rim_prepare_step(title));
    lv_refr_now(display); sim_display_rgb(actual);
    assert(!memcmp(reference, actual, sizeof(actual)));
    lv_obj_delete(p);
    p = page();
    title = orb_kit_rim_title_create_lazy(p, text, ORB_KIT_CODEX);
    assert(!orb_kit_rim_prepare_step(title));
    lv_obj_delete(p); /* No detached job may reference a partially prepared title. */
    lv_timer_handler();
    lv_display_delete(display); lv_deinit();
    puts("rim admission: no eager ink, one half per step, exact pixels and partial cancellation passed");
    return 0;
}
