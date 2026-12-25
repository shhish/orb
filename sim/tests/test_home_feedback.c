/* Receipt patches must preserve the subpage and match a full composition. */
#include "home_scale_fixture.h"
#include "orb_home_view_private.h"
#include "orb_model.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_now = 1000;
static unsigned s_sample;
static uint32_t tick(void) { return s_now; }
static void frame(lv_display_t *display, orb_home_view_t *view)
{
    orb_kit_arrival_complete(view->root, false); orb_kit_material_finish(view->root);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
static void settle(lv_display_t *display, orb_home_view_t *view)
{
    for (unsigned i = 0; i < 80; i++) { s_now += 16; lv_timer_handler(); }
    frame(display, view);
}
static void fresh_pixels(lv_display_t *display, orb_home_view_t *view)
{
    static uint8_t retained[466 * 466 * 3], fresh[sizeof(retained)];
    s_sample++;
    frame(display, view); sim_display_rgb(retained);
    orb_home_view_refresh(view, true); frame(display, view); sim_display_rgb(fresh);
    unsigned changed = 0;
    for (unsigned i = 0; i < sizeof(fresh); i += 3) changed += memcmp(retained + i, fresh + i, 3) != 0;
    if (changed) fprintf(stderr, "feedback sample %u retained/fresh: %u changed pixels\n", s_sample, changed);
    assert(!changed);
}
static void refresh_covered(orb_home_view_t *view)
{
    lv_obj_t *page = view->current.page, *list = view->current.room_list, *status = view->current.room_status;
    lv_obj_t *action = view->current.room_action, *rows[ORB_HOME_MAX_SCENES] = {0};
    uint32_t errors = view->current.scene_errors;
    if (view->current.scene_list) for (unsigned child = 0; child < lv_obj_get_child_count(list); child++) {
        lv_obj_t *row = lv_obj_get_child(list, child);
        unsigned i = (unsigned)(uintptr_t)lv_obj_get_user_data(row);
        if (!lv_obj_is_floating(row) && i < ORB_HOME_MAX_SCENES) rows[i] = row;
    }
    orb_home_view_refresh(view, false);
    assert(view->current.page == page && view->current.room_list == list && view->current.room_status == status);
    assert(view->current.room_action == action);
    if (view->current.scene_list) for (unsigned child = 0; child < lv_obj_get_child_count(list); child++) {
        lv_obj_t *row = lv_obj_get_child(list, child);
        unsigned i = (unsigned)(uintptr_t)lv_obj_get_user_data(row);
        if (lv_obj_is_floating(row) || i >= ORB_HOME_MAX_SCENES) continue;
        if (!((errors ^ view->current.scene_errors) & (UINT32_C(1) << i))) assert(rows[i] == row);
    }
    lv_obj_set_hidden(view->root, false);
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
    orb_home_view_t *view = orb_home_view_create(lv_screen_active(), NULL); assert(view);
    orb_home_view_state_t context; orb_home_view_save(view, &context); context.scene_page = true; context.scroll = 0;
    orb_home_view_restore(view, &context); settle(display, view);
    char scene[33]; snprintf(scene, sizeof(scene), "%s", view->model->scenes[0].id);
    for (unsigned outcome = 0; outcome < 3; outcome++) {
        bool failure = outcome == 1;
        lv_obj_set_hidden(view->root, true); assert(orb_home_scene(scene));
        refresh_covered(view); fresh_pixels(display, view);
        orb_home_request_t request; assert(orb_home_take_request(&request));
        lv_obj_set_hidden(view->root, true);
        orb_home_complete(&request, NULL, failure ? "Could not run scene" : NULL);
        refresh_covered(view); fresh_pixels(display, view);
    }
    orb_home_view_save(view, &context);
    context.surface = ORB_HOME_ROOM; context.scene_page = false; context.sections = true;
    snprintf(context.room, sizeof(context.room), "%s", view->model->rooms[0].id);
    orb_home_view_restore(view, &context); settle(display, view);
    for (unsigned failure = 0; failure < 2; failure++) {
        lv_obj_set_hidden(view->root, true); assert(orb_home_room_off(context.room));
        refresh_covered(view); fresh_pixels(display, view);
        orb_home_request_t request;
        lv_obj_set_hidden(view->root, true);
        while (orb_home_take_request(&request)) orb_home_complete(&request, &request.values,
            failure ? "Could not turn off" : NULL);
        refresh_covered(view); fresh_pixels(display, view);
    }
    orb_home_view_destroy(view); lv_display_delete(display); lv_deinit();
    puts("Home receipts: scene and All off pending/success/failure patch in place with fresh pixels");
    return 0;
}
