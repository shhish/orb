/* Equality oracle: retained values must render exactly like fresh composition. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>

static uint32_t s_now;
static unsigned s_deletes;
static uint32_t tick(void) { return s_now; }
static void deleted_value(lv_event_t *event) { (void)event; s_deletes++; }
static void watch(lv_obj_t *object)
{
    lv_obj_add_event_cb(object, deleted_value, LV_EVENT_DELETE, NULL);
    for (uint32_t i = 0; i < lv_obj_get_child_count(object); i++) watch(lv_obj_get_child(object, i));
}
static void settle(lv_display_t *display, orb_workspace_t *w)
{
    for (unsigned i = 0; i < 80; i++) { s_now += 20; lv_timer_handler(); }
    orb_kit_arrival_complete(w->page, false); orb_kit_material_finish(w->page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
int main(int argc, char **argv)
{
    assert(argc == 3);
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (!strncmp(argv[2], "ax3", 3)) assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    if (!strcmp(argv[2], "ax3-bold-rt")) { assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK); orb_ui_set_reduce_transparency(true); }
    if (!strcmp(argv[2], "reduce-motion")) orb_ui_set_reduce_motion(true);
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_model_snapshot_t *model = calloc(1, sizeof(*model));
    orb_home_snapshot_t *home = calloc(1, sizeof(*home));
    assert(orb_model_snapshot(model) && orb_home_snapshot(home));
    model->card_count = 0;
    orb_workspace_t *w = orb_workspace_create_fixture(lv_screen_active(), model, home); assert(w);
    w->status.net = ORB_SHELL_NET_CONNECTED; w->status.link = ORB_SHELL_LINK_ONLINE;
    w->surface = !strcmp(argv[1], "agents") ? ORB_SHELL_AGENTS :
        !strcmp(argv[1], "rows") ? ORB_SHELL_SESSIONS : !strcmp(argv[1], "usage") ? ORB_SHELL_USAGE : ORB_SHELL_STACK;
    w->navigation_pending = true; render(w); settle(display, w);
    watch(w->page); s_deletes = 0;
    orb_model_snapshot_t *next = &w->snapshots.model->value;
    snprintf(next->sessions[0].reason, sizeof(next->sessions[0].reason), "Running updated checks");
    for (unsigned i = 0; i < next->stream_count; i++) {
        snprintf(next->streams[i].assistant.text, sizeof(next->streams[i].assistant.text), "Updated response");
        if (next->streams[i].steps_count) snprintf(next->streams[i].steps[0].label, sizeof(next->streams[i].steps[0].label), "Updated step");
    }
    if (next->usage.count) next->usage.windows[0].used_percent = 43;
    if (!strcmp(argv[1], "stack")) {
        w->snapshots.home->value.accessories[0].state.on = !w->snapshots.home->value.accessories[0].state.on;
    }
    unsigned before = w->value_updates;
    /* A burst inside one frame must produce exactly one descriptor pass. */
    render_values(w); render_values(w); render_values(w); settle(display, w);
    assert(w->value_updates == before + 1); assert(s_deletes == 0);
    static uint8_t retained[466 * 466 * 3], fresh[sizeof(retained)];
    sim_display_rgb(retained);
    render(w); settle(display, w); sim_display_rgb(fresh);
    unsigned changed = 0;
    for (unsigned i = 0; i < sizeof(fresh); i += 3) changed += memcmp(retained + i, fresh + i, 3) != 0;
    if (changed) fprintf(stderr, "%s/%s: %u changed pixels\n", argv[1], argv[2], changed);
    assert(!changed);
    /* Pure values land on the next frame during both touch and transition. */
    before = w->value_updates;
    w->nav.touch.down = true;
    render_values(w); render_values(w); s_now += 20; lv_timer_handler();
    assert(w->value_updates == before + 1);
    w->nav.touch.down = false; w->nav_presenting = true;
    render_values(w); s_now += 20; lv_timer_handler();
    assert(w->value_updates == before + 2);
    w->nav_presenting = false;
    /* Unrelated structure waits for lift, then runs once with the latest model. */
    unsigned builds = w->page_rebuilds;
    w->nav.touch.down = true; render(w); settle(display, w);
    assert(w->page_rebuilds == builds);
    w->nav.touch.down = false; settle(display, w);
    assert(w->page_rebuilds == builds + 1);
    orb_workspace_destroy(w); free(model); free(home); lv_display_delete(display); lv_deinit();
    return 0;
}
