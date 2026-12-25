/* Owner-scale admission contract. Exact eager-reference pixels are captured
 * separately by test_home_scale's sampled scroll output. */
#include "home_scale_fixture.h"
#include "orb_home_view_private.h"
#include "orb_kit_row_lazy.h"
#include "orb_model.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_now = 1000;
static lv_indev_state_t s_pointer_state;
static uint32_t tick(void) { return s_now; }
static void pointer_read(lv_indev_t *input, lv_indev_data_t *data)
{
    (void)input;
    data->point = (lv_point_t){0, 0}; data->state = s_pointer_state;
}
static void frame(void) { s_now += 16; lv_timer_handler(); }
static unsigned rows(lv_obj_t *list, lv_obj_t **slots)
{
    unsigned count = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *row = lv_obj_get_child(list, i);
        if (!lv_obj_is_floating(row)) slots[count++] = row;
    }
    return count;
}
static unsigned ready(lv_obj_t **slots, unsigned count)
{
    unsigned result = 0;
    for (unsigned i = 0; i < count; i++) result += orb_kit_lazy_row_ready(slots[i]);
    return result;
}
static void visible_ready(lv_obj_t *list, lv_obj_t **slots, unsigned count, bool sources)
{
    lv_obj_update_layout(list);
    lv_area_t viewport; lv_obj_get_coords(list, &viewport);
    for (unsigned i = 0; i < count; i++) {
        lv_area_t area; lv_obj_get_coords(slots[i], &area);
        if (area.y2 < viewport.y1 || area.y1 > viewport.y2) continue;
        assert(orb_kit_lazy_row_ready(slots[i]));
        /* Shoulder rows may correctly be hidden by the round readability
         * policy. Only a row crossing the equator must have composed ink. */
        if (sources && area.y1 <= ORB_SCREEN_R && area.y2 >= ORB_SCREEN_R &&
            !orb_round_list_row_bounds(slots[i], &area)) {
            fprintf(stderr, "missing composed source for visible slot %u during fling\n", i);
            assert(false);
        }
    }
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_model_init(); orb_model_load_demo(); orb_home_init();
    if (argc > 1 && !strcmp(argv[1], "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    home_scale_publish();
    orb_home_view_t *view = orb_home_view_create(lv_screen_active(), NULL);
    lv_obj_t *list = view->current.room_list, *slots[ORB_HOME_MAX_ROOMS + 2];
    unsigned count = rows(list, slots), built = ready(slots, count);
    assert(count == 9 && built < count);
    visible_ready(list, slots, count, false);
    int32_t heights[ORB_HOME_MAX_ROOMS + 2], positions[ORB_HOME_MAX_ROOMS + 2];
    for (unsigned i = 0; i < count; i++) {
        heights[i] = lv_obj_get_height(slots[i]); positions[i] = lv_obj_get_y(slots[i]);
    }
    int32_t extent = lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list);
    lv_obj_send_event(list, LV_EVENT_SCROLL_BEGIN, NULL);
    for (unsigned i = 0; i < 30; i++) frame();
    assert(ready(slots, count) == built); /* No quiet work during a fling. */
    lv_obj_send_event(list, LV_EVENT_SCROLL_END, NULL);
    lv_indev_t *pointer = lv_indev_create();
    lv_indev_set_type(pointer, LV_INDEV_TYPE_POINTER); lv_indev_set_read_cb(pointer, pointer_read);
    s_pointer_state = LV_INDEV_STATE_PRESSED; lv_indev_read(pointer);
    built = ready(slots, count);
    for (unsigned i = 0; i < 30; i++) frame();
    assert(ready(slots, count) == built); /* No quiet work during touch. */
    s_pointer_state = LV_INDEV_STATE_RELEASED; lv_indev_read(pointer);
    for (unsigned i = 0; i < 120 && built < count; i++) {
        frame(); unsigned after = ready(slots, count);
        assert(after >= built && after - built <= 1); built = after;
    }
    assert(built == count);
    for (unsigned i = 0; i < count; i++) {
        assert(lv_obj_get_height(slots[i]) == heights[i]);
        assert(lv_obj_get_y(slots[i]) == positions[i]);
    }
    assert(lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list) == extent);
    orb_content_size_t original = orb_fonts_content_size();
    assert(orb_fonts_set_content_size(original == ORB_CONTENT_SIZE_AX3 ?
        ORB_CONTENT_SIZE_DEFAULT : ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    lv_obj_update_layout(list);
    for (unsigned i = 1; i < count; i++)
        assert(lv_obj_get_y(slots[i]) == lv_obj_get_y(slots[i - 1]) + lv_obj_get_height(slots[i - 1]) + 12);
    assert(orb_fonts_set_content_size(original) == ORB_FONTS_OK);
    lv_obj_update_layout(list);
    for (unsigned i = 0; i < count; i++) {
        assert(lv_obj_get_height(slots[i]) == heights[i]);
        assert(lv_obj_get_y(slots[i]) == positions[i]);
    }

    /* First focus on an unbuilt slot must materialize its semantic subtree.
     * Destroying a half-built list also retires the pending quiet timer. */
    orb_home_view_destroy(view);
    view = orb_home_view_create(lv_screen_active(), NULL);
    list = view->current.room_list; count = rows(list, slots);
    assert(!orb_kit_lazy_row_ready(slots[count - 2]));
    lv_obj_send_event(slots[count - 2], LV_EVENT_FOCUSED, NULL);
    assert(orb_kit_lazy_row_ready(slots[count - 2]));
    /* A single crown sample can jump farther than a physical fling. No quiet
     * frame precedes either endpoint. The optional source assertion is the
     * cross-lane compositor integration gate, not a row-construction check. */
    bool sources = argc > 2 && !strcmp(argv[2], "require-sources");
    /* Simulate a lookahead source captured before its lazy semantic subtree
     * existed. The throw must replace this empty source, not merely find it. */
    if (sources) {
        assert(!orb_kit_lazy_row_ready(slots[count - 1]));
        assert(orb_round_list_prepare_row(list, slots[count - 1]));
    }
    extent = lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list);
    assert(orb_round_list_scroll_to(list, extent));
    assert(lv_obj_get_scroll_y(list) == extent);
    visible_ready(list, slots, count, sources);
    if (sources) {
        /* Paint immediately, with no preparation timer/settle. The equator
         * must contain the Scenes name's white ink, not an empty cached row. */
        static uint8_t rgb[SIM_D * SIM_D * 3];
        lv_refr_now(display); sim_display_rgb(rgb);
        unsigned ink = 0;
        for (unsigned y = 215; y < 250; y++)
            for (unsigned x = 100; x < 220; x++) {
                const uint8_t *pixel = &rgb[3 * (y * SIM_D + x)];
                ink += pixel[0] > 220 && pixel[1] > 220 && pixel[2] > 220;
            }
        assert(ink > 50);
    }
    assert(orb_round_list_scroll_to(list, 0));
    visible_ready(list, slots, count, sources);
    if (sources) {
        orb_round_list_cache_stats_t before, after;
        assert(orb_round_list_cache_stats(list, &before));
        assert(orb_round_list_scroll_to(list, 1));
        assert(orb_round_list_scroll_to(list, 0));
        assert(orb_round_list_cache_stats(list, &after));
        assert(after.source_builds == before.source_builds);
    }
    orb_round_list_scroll_finish(list);
    orb_home_view_destroy(view); lv_indev_delete(pointer);
    for (unsigned i = 0; i < 20; i++) frame();
    lv_display_delete(display); lv_deinit();
    puts("lazy Home: viewport, exact slots, one quiet row, touch/fling gate and focus passed");
    return 0;
}
