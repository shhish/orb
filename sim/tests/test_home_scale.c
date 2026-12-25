#include "home_scale_fixture.h"
#include "orb_home_view_private.h"
#include "orb_model.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static void settle(lv_display_t *display)
{
    for (unsigned i = 0; i < 40; i++) { s_now += 20; lv_timer_handler(); }
    lv_refr_now(display);
}
static void no_request(void)
{
    orb_home_request_t request;
    assert(!orb_home_take_request(&request));
}
static void projection_matches(orb_home_view_t *view)
{
    orb_home_summary_prepare(view);
    for (unsigned r = 0; r < view->model->room_count; r++) {
        unsigned on = 0; bool mixed = false, has_temp = false; float temp = 0;
        for (unsigned i = 0; i < view->model->accessory_count; i++) {
            const orb_home_accessory_t *a = &view->model->accessories[i];
            if (strcmp(a->room, view->model->rooms[r].id)) continue;
            if (orb_home_summary_accessory(a)) {
                on += (a->state.present & ORB_HOME_ON) && a->state.on;
                mixed |= a->kind != ORB_HOME_LIGHT;
            }
            if (a->state.present & ORB_HOME_TEMP) { has_temp = true; temp = a->state.temp; }
        }
        const home_room_summary_t *summary = &view->summary.rooms[r];
        assert(summary->lights == on && summary->mixed == mixed && summary->has_temp == has_temp);
        if (has_temp) assert(summary->temp == temp);
        assert(orb_home_room_is_on(view, r) == (on != 0));
    }
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_model_init(); orb_model_load_demo(); orb_home_init();
    bool ax3 = argc > 1 && !strcmp(argv[1], "ax3");
    bool rt = argc > 1 && !strcmp(argv[1], "rt");
    if (ax3) { assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK); }
    orb_ui_set_reduce_transparency(rt);
    orb_prefs_t prefs; orb_model_prefs_defaults(&prefs);
    prefs.temperature = ORB_TEMPERATURE_F; assert(orb_model_set_prefs(&prefs));
    home_scale_publish();
    orb_home_view_t *view = orb_home_view_create(lv_screen_active(), NULL);
    assert(view); settle(display);
    assert(view->model->accessory_count == 54 && view->model->room_count == 7 && view->model->scene_count == 9);
    assert(view->current.landing && !view->detail && !view->selected[0]);
    for (unsigned r = 0; r < view->model->room_count; r++) {
        assert(strcmp(view->model->rooms[r].name, "Admin") && strcmp(view->model->rooms[r].name, "Server Room"));
        assert(view->current.room_rows[r]);
    }
    for (unsigned i = 0; i < view->model->scene_count; i++)
        assert(strncmp(view->model->scenes[i].name, "Trigger", 7));
    projection_matches(view);
    if (argc > 2) assert(sim_display_save_png(argv[2]));
    if (argc > 3) {
        lv_obj_t *scroll = view->current.room_list;
        int32_t end = lv_obj_get_scroll_y(scroll) + lv_obj_get_scroll_bottom(scroll);
        /* Eager-reference samples use exact positions, independent of timer
         * scheduling or platform throw physics. No settle hides a blank row. */
        for (unsigned i = 0; i <= 6; i++) {
            lv_obj_scroll_to_y(scroll, end * i / 6, LV_ANIM_OFF);
            lv_refr_now(display);
            char path[512]; snprintf(path, sizeof(path), "%s-%u.png", argv[3], i);
            assert(sim_display_save_png(path));
        }
        lv_obj_scroll_to_y(scroll, view->current.rooms_rest, LV_ANIM_OFF);
    }
    lv_obj_t *list = view->current.room_list, *first = view->current.room_rows[0];
    orb_home_view_state_t context;
    orb_home_view_save(view, &context);
    for (unsigned i = 0; i < 4; i++) {
        orb_home_view_restore(view, &context);
        assert(view->current.room_list == list && view->current.room_rows[0] == first);
    }
    lv_obj_scroll_to_y(list, 0, LV_ANIM_OFF); settle(display);
    orb_home_view_save(view, &context); assert(context.rooms_scroll == -1);
    orb_home_view_restore(view, &context); assert(lv_obj_get_scroll_y(list) == 0);
    context.rooms_scroll = 0; orb_home_view_restore(view, &context);
    assert(lv_obj_get_scroll_y(list) == view->current.rooms_rest);
    assert(!view->summary.changed);
    orb_home_rooms_summary(view); assert(!view->summary.changed);
    /* A light update leaves the entire row tree intact; an unrelated room's
     * summary remains identical, including its cached formatted temperature. */
    const orb_home_accessory_t *lamp = NULL;
    for (unsigned i = 0; i < view->model->accessory_count; i++)
        if (view->model->accessories[i].kind == ORB_HOME_LIGHT) { lamp = &view->model->accessories[i]; break; }
    assert(lamp);
    char id[33]; snprintf(id, sizeof(id), "%s", lamp->id);
    int room = view->summary.accessory_room[lamp - view->model->accessories]; assert(room >= 0);
    char old_text[ORB_HOME_MAX_ROOMS][64]; memcpy(old_text, view->summary.text, sizeof(old_text));
    bool on = lamp->state.on;
    assert(orb_home_update(id, &(orb_home_state_t){.present = ORB_HOME_ON, .on = !on}, false, true, 0));
    orb_home_view_poll(view); settle(display);
    assert(view->current.room_list == list && view->current.room_rows[0] == first);
    for (unsigned r = 0; r < view->model->room_count; r++)
        if ((int)r != room) assert(!strcmp(old_text[r], view->summary.text[r]));
    projection_matches(view); no_request();
    assert(orb_home_toggle(id)); orb_home_view_poll(view); settle(display);
    assert(view->summary.rooms[room].pending && !strcmp(view->summary.text[room], "Updating…"));
    orb_home_request_t request; assert(orb_home_take_request(&request));
    orb_home_complete(&request, NULL, "Synthetic failure"); orb_home_view_poll(view); settle(display);
    assert(view->summary.rooms[room].failed && !strcmp(view->summary.text[room], "Couldn’t update"));
    s_now += 4000; orb_home_view_poll(view); settle(display);
    assert(!view->summary.rooms[room].failed && !view->summary.rooms[room].pending);
    assert(view->current.room_list == list); no_request();
    /* Snapshot replacement with unchanged room names may move an accessory.
     * The generation must invalidate membership even though rows are retained. */
    static orb_home_snapshot_t replacement;
    home_scale_fixture(&replacement);
    snprintf(replacement.accessories[0].room, sizeof(replacement.accessories[0].room), "r6");
    assert(orb_home_snapshot_chunk(replacement.rooms, replacement.room_count, replacement.accessories,
        replacement.accessory_count, replacement.scenes, replacement.scene_count, true, false));
    orb_home_view_poll(view); settle(display); projection_matches(view);
    assert(view->current.room_list == list && view->current.room_rows[0] == first);
    assert(view->summary.accessory_room[0] == 6);
    /* A topology rebuild waiting in async must never be mistaken for a
     * same-structure restore, even when its requested page is still Rooms. */
    replacement.rooms[0].name[0] = 'X';
    assert(orb_home_snapshot_chunk(replacement.rooms, replacement.room_count, replacement.accessories,
        replacement.accessory_count, replacement.scenes, replacement.scene_count, true, false));
    orb_home_view_poll(view); assert(view->render_pending);
    orb_home_view_restore(view, &context); settle(display);
    assert(!view->render_pending && view->current.landing);
    projection_matches(view); no_request();
    orb_home_view_destroy(view); lv_display_delete(display); lv_deinit();
    puts("owner-scale Home: projection, retained restore, membership and lazy details passed");
    return 0;
}
