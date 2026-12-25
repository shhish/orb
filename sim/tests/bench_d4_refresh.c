/* Same band buffers and refresh collector as the panel. Inspect the collector
 * before its slow-frame filter: host frames usually finish below 50 ms. */
#define PROFILE_LOG(tag, line) ((void)0)
#include "../../firmware/third_party/lvgl__lvgl/src/core/lv_refr_profile.c"
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>

static uint32_t s_now = 1000;
static unsigned s_pass, s_target, s_step;
static uint32_t tick(void) { return s_now; }

static void frame_ready(lv_event_t *event)
{
    (void)event;
    if (!s_target) return;
    unsigned native = 0, page_us = 0;
    for (unsigned i = 0; i < OBJECTS; i++) {
        object_t *obj = &s_frame.objects[i];
        if (!obj->obj || obj->owner >= OWNERS || !obj->us) continue;
        owner_t *owner = &s_owners[obj->owner];
        if (owner->surface == (int)s_target && !strcmp(owner->owner, "screen")) native++;
        if (owner->surface == (int)s_target && !strcmp(owner->owner, "shell")) page_us += obj->us;
    }
    unsigned tasks = s_frame.kinds[LV_REFR_PROF_OTHER].n + s_frame.kinds[LV_REFR_PROF_IMAGE].n +
        s_frame.kinds[LV_REFR_PROF_LABEL].n + s_frame.kinds[LV_REFR_PROF_LAYER_DRAW].n;
    if (!tasks) return;
    printf("D4,%u,%u,%u,%u,%llu,%u,%u,%u,%u,%u\n", s_pass, s_target, s_step, native,
        (unsigned long long)(lv_refr_profile_now() - s_frame.started),
        s_frame.kinds[LV_REFR_PROF_OTHER].n, s_frame.kinds[LV_REFR_PROF_OTHER].us,
        s_frame.kinds[LV_REFR_PROF_IMAGE].us, s_frame.kinds[LV_REFR_PROF_SYNC_DRAW].us, page_us);
}

int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);
    orb_apps_init(ORB_APP_NEEDS_IMU); orb_model_init(); orb_home_init();
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_workspace_t *workspace = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL);
    assert(workspace);
    orb_workspace_update(workspace, &(orb_shell_snapshot_t){.net = ORB_SHELL_NET_CONNECTED,
        .link = ORB_SHELL_LINK_ONLINE, .brightness = 70, .battery_pct = 80, .clock_time = "10:09"});
    lv_display_add_event_cb(display, frame_ready, LV_EVENT_REFR_READY, NULL);
    const unsigned targets[] = {ORB_SHELL_PLAY, ORB_SHELL_HOME, ORB_SHELL_AGENTS};
    puts("kind,pass,surface,step,native_objects,total_us,other_n,other_us,image_us,sync_us,shell_us");
    for (s_pass = 0; s_pass < 12; s_pass++) for (unsigned surface = 0; surface < 3; surface++) {
        s_target = 0; orb_workspace_navigate(workspace, ORB_SHELL_FACE);
        for (unsigned i = 0; i < 120; i++) {
            s_now += 16; lv_timer_handler(); home_prewarm_stop(workspace);
        }
        s_target = targets[surface]; orb_workspace_navigate(workspace, s_target);
        for (s_step = 0; s_step < 120; s_step++) {
            s_now += 16; lv_timer_handler(); home_prewarm_stop(workspace);
        }
        assert(!workspace->opening && !workspace->render_started);
        /* Force comparable complete refreshes, independent of damage cadence. */
        for (s_step = 120; s_step < 130; s_step++) {
            lv_obj_invalidate(workspace->root); lv_refr_now(display);
        }
    }
    s_target = 0;
    orb_workspace_destroy(workspace); lv_display_delete(display); lv_deinit();
    return 0;
}
