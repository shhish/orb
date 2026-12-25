/* Inactive snapshot trees use the same bounded B2 worker as visible controls. */
#include "orb_glass_cache.h"
#include "orb_ui.h"
#include "sim_display.h"
#include "orb_display.h"
#include "../../firmware/components/orb_ui/orb_glass_masks.h"
#include <assert.h>
#include <stdio.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static void pressed(lv_indev_t *input, lv_indev_data_t *data)
{
    (void)input;
    data->point = (lv_point_t){233, 233};
    data->state = LV_INDEV_STATE_PRESSED;
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); assert(display);
    orb_ui_init(NULL);
    lv_obj_t *parent = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(parent);
    lv_obj_set_pos(parent, 0, 0); lv_obj_set_size(parent, 466, 466);
    lv_obj_t *control = lv_obj_create(parent);
    lv_obj_set_size(control, 123, 67);
    orb_glass_apply(control, ORB_GLASS_REGULAR, lv_color_black());
    lv_obj_set_hidden(parent, true);
    assert(!orb_glass_masks_lookup(123, 67, 0));
    orb_glass_open_subtree(parent);
    assert(lv_obj_get_style_opa_layered(control, 0) == LV_OPA_TRANSP && !lv_obj_is_hidden(control));
    orb_glass_build_stats_t before, after;
    orb_glass_build_stats(&before);
    assert(!orb_glass_request_subtree(parent, true));
    orb_glass_build_stats(&after);
    assert(before.builds == after.builds); /* Request is lookup/queue only. */
    static uint16_t pixels[466 * 466];
    lv_draw_buf_t draw;
    assert(lv_draw_buf_init(&draw, 466, 466, LV_COLOR_FORMAT_RGB565, 932,
        pixels, sizeof(pixels)) == LV_RESULT_OK);
    lv_obj_set_hidden(parent, false);
    assert(orb_display_capture_snapshot(parent, &draw));
    lv_obj_set_hidden(parent, true);
    orb_glass_build_stats(&after);
    assert(after.fallback_draws == before.fallback_draws); /* No flat-disc capture. */
    lv_indev_t *input = lv_indev_create();
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(input, display);
    lv_indev_set_read_cb(input, pressed);
    unsigned slices = 0;
    while (!orb_glass_request_subtree(parent, true) && slices++ < 100) {
        s_now += 16; lv_indev_read(input); lv_timer_handler(); lv_refr_now(display);
    }
    assert(slices > 0 && slices < 100);
    uint32_t ready_at = s_now;
    while (!orb_glass_open_ready(parent) && s_now - ready_at <= 150) {
        s_now += 16; lv_timer_handler(); lv_refr_now(display);
    }
    assert(orb_glass_open_ready(parent) && s_now - ready_at <= 150);
    assert(!lv_obj_is_hidden(control) && lv_obj_get_style_opa(control, 0) == LV_OPA_COVER);
    orb_glass_masks_t *mask = orb_glass_masks_lookup(123, 67, 0);
    assert(mask && mask->refs); /* Hidden destination owns an admission lease. */
    orb_glass_cache_clear();
    assert(orb_glass_masks_lookup(123, 67, 0) == mask);
    orb_glass_request_subtree(parent, false);
    assert(!mask->refs);
    orb_glass_cache_clear();
    assert(!orb_glass_masks_lookup(123, 67, 0));
    orb_glass_open_subtree(parent);
    assert(lv_obj_get_style_opa_layered(control, 0) == LV_OPA_TRANSP);
    while (!orb_glass_open_ready(parent) && slices++ < 200) {
        s_now += 16; lv_timer_handler(); lv_refr_now(display);
    }
    assert(orb_glass_open_ready(parent) && slices < 200);
    orb_ui_set_reduce_motion(true);
    lv_obj_t *reduced = lv_obj_create(parent);
    lv_obj_set_size(reduced, 125, 69);
    orb_glass_apply(reduced, ORB_GLASS_REGULAR, lv_color_black());
    orb_glass_open_subtree(parent);
    assert(lv_obj_get_style_opa_layered(reduced, 0) == LV_OPA_TRANSP);
    unsigned reduced_slices = 0;
    while (lv_obj_get_style_opa_layered(reduced, 0) != LV_OPA_COVER && reduced_slices++ < 100) { s_now += 16; lv_timer_handler(); }
    assert(reduced_slices < 100 && lv_obj_get_style_opa_layered(reduced, 0) == LV_OPA_COVER);
    assert(lv_obj_get_style_opa(reduced, 0) == LV_OPA_COVER && orb_glass_open_ready(parent));
    lv_obj_delete(parent); lv_indev_delete(input);
    lv_display_delete(display); lv_deinit();
    puts("glass admission: no flat-disc capture, bounded reveal, Reduce Motion, hidden lease and cancellation passed");
    return 0;
}
