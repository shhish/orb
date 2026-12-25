/* A retained chord must track disabled text and identity-disc opacity. */
#include "orb_kit.h"
#include "orb_kit_pages.h"
#include "orb_ui.h"
#include "sim_display.h"
#include <assert.h>
#include <stdint.h>
#include <string.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static void settle(lv_display_t *display)
{
    for (unsigned i = 0; i < 20; i++) { s_now += 20; lv_timer_handler(); }
    lv_refr_now(display);
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    lv_obj_t *screen = lv_screen_active();
    lv_obj_set_style_bg_color(screen, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(screen, LV_OPA_COVER, 0);
    lv_obj_t *list = orb_kit_list_page(screen, &(orb_kit_list_page_config_t){.top = 88, .height = 340});
    lv_obj_set_style_pad_top(list, 100, 0);
    lv_obj_t *row = orb_kit_row_create(list, &(orb_kit_row_config_t){
        .title = "Retained status", .subtitle = "Availability changed", .glyph = ORB_ICON_TERMINAL, .accent = ORB_KIT_CLAUDE});
    orb_kit_list_apply(list); settle(display);
    orb_round_list_cache_stats_t before, disabled;
    assert(orb_round_list_cache_stats(list, &before) && before.source_builds);
    static uint8_t enabled[466 * 466 * 3], dimmed[sizeof(enabled)], restored[sizeof(enabled)];
    sim_display_rgb(enabled);
    orb_kit_row_set_enabled(row, false); settle(display); sim_display_rgb(dimmed);
    assert(orb_round_list_cache_stats(list, &disabled));
    assert(disabled.source_builds > before.source_builds);
    assert(memcmp(enabled, dimmed, sizeof(enabled)));
    uint64_t bright = 0, dark = 0;
    for (unsigned i = 0; i < sizeof(enabled); i++) { bright += enabled[i]; dark += dimmed[i]; }
    assert(dark < bright);
    orb_kit_row_set_enabled(row, true); settle(display); sim_display_rgb(restored);
    assert(!memcmp(enabled, restored, sizeof(enabled)));
    lv_obj_delete(list); lv_display_delete(display); lv_deinit();
    return 0;
}
