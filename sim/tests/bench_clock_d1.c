/* D1 host text-cost fixture. The 51 ms wait occurs before drawing, solely to
 * cross the profiler's logging threshold. Compare text_us, never total_us:
 * this diagnostic wait is not a device or frame-time measurement. */
#include "orb_kit.h"
#include "sim_display.h"
#include "lvgl/core/lv_refr_profile.h"
#include <stdio.h>
#include <time.h>
static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static void frame(void) {
    bool owned = lv_refr_profile_begin(lv_display_get_default());
    struct timespec delay = {0, 51000000}; nanosleep(&delay, NULL);
    lv_refr_now(NULL); lv_refr_profile_end(owned);
}
int main(void) {
    lv_init(); lv_tick_set_cb(tick); sim_display_create(); orb_ui_init(NULL);
    lv_obj_t *root = lv_screen_active(); lv_obj_set_style_bg_color(root, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(root, 255, 0); lv_obj_set_scrollable(root, false);
    lv_obj_t *label = lv_label_create(root); orb_clock_apply(label, ORB_CLOCK_LARGE, 0);
    lv_obj_set_style_text_color(label, lv_color_white(), 0); lv_obj_set_pos(label, 60, 160);
    orb_kit_value_set_rolling(label, "12:34", "88:88"); lv_obj_update_layout(root); frame();
    puts("D1 phase=full");
    for (unsigned i = 0; i < 20; i++) { lv_obj_invalidate(root); frame(); }
    puts("D1 phase=tick");
    for (unsigned i = 0; i < 20; i++) {
        s_now += 60000; orb_kit_value_set_rolling(label, i % 2 ? "12:34" : "12:35", NULL);
        frame(); orb_kit_motion_finish(label); frame();
    }
    puts("D1 phase=roll");
    for (unsigned i = 0; i < 20; i++) {
        s_now += 60000; orb_kit_value_set_rolling(label, i % 2 ? "12:34" : "12:35", NULL);
        s_now += 80; lv_timer_handler(); lv_obj_invalidate(label); frame();
        orb_kit_motion_finish(label); frame();
    }
    lv_display_delete(lv_display_get_default()); lv_deinit(); return 0;
}
