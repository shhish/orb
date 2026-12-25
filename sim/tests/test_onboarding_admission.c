/* Mandatory boot entry uses the shell poll's actual redirect, rather than a
 * fixture route. Only the persisted first-run decision is replaced here. */
#define orb_system_onboarding_needed onboarding_needed
#include "../../firmware/components/orb_shell/orb_shell.c"
#undef orb_system_onboarding_needed
#include "orb_build.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>

static uint32_t s_now = 1000, s_before;
static uint64_t s_cost;
static unsigned s_objects, s_work;
static uint32_t tick(void) { return s_now; }
bool onboarding_needed(void) { return true; }
static void observe(lv_timer_cb_t callback, bool entering)
{
    if (callback == lv_display_refr_timer) return;
    if (entering) { s_before = lv_obj_get_created_count(); s_cost = orb_build_cost_total(); }
    else {
        unsigned objects = lv_obj_get_created_count() - s_before;
        s_objects = LV_MAX(s_objects, objects);
        unsigned work = objects * 3000 + (unsigned)(orb_build_cost_total() - s_cost);
        s_work = LV_MAX(s_work, work);
        if (work > 25000) fprintf(stderr, "onboard work tick=%u objects=%u work=%u callback=%p\n", s_now, objects, work, (void *)callback);
    }
}
static bool visible_text(lv_obj_t *root, const char *text)
{
    if (lv_obj_is_hidden(root) || !lv_obj_get_style_opa(root, 0) || !lv_obj_get_style_opa_layered(root, 0)) return false;
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++)
        if (visible_text(lv_obj_get_child(root, i), text)) return true;
    return false;
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); assert(sim_display_create()); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3"))
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    assert(orb_model_init() && orb_home_init()); orb_apps_init(ORB_APP_NEEDS_IMU);
    orb_model_set_connection(true, true);
    orb_shell_t *shell = orb_shell_create(lv_screen_active(), NULL, NULL); assert(shell);
    orb_shell_update(shell, &(orb_shell_snapshot_t){.net = ORB_SHELL_NET_CONNECTED,
        .link = ORB_SHELL_LINK_ONLINE, .brightness = 70, .battery_pct = 80});
    lv_timer_set_observer_cb(observe);
    for (unsigned frame = 0; frame < 100; frame++) {
        s_now += 16;
        observe(NULL, true); orb_shell_poll(shell); observe(NULL, false);
        lv_timer_handler(); lv_refr_now(lv_display_get_default());
        if (visible_text(orb_shell_root(shell), "Got it")) {
            assert(visible_text(orb_shell_root(shell), "Notifications"));
            assert(visible_text(orb_shell_root(shell), "Lock"));
            assert(visible_text(orb_shell_root(shell), "Talk"));
            orb_shell_open_metrics_t metrics;
            orb_shell_open_metrics(shell, &metrics);
            if (!metrics.admission_pending) break;
        }
    }
    assert(orb_workspace_surface(shell->workspace) == ORB_SHELL_ONBOARDING);
    assert(visible_text(orb_shell_root(shell), "Got it"));
    assert(s_objects <= 8 && s_work <= 25000);
    printf("mandatory onboarding: max_objects=%u calibrated_us=%u complete entrance passed\n", s_objects, s_work);
    lv_timer_set_observer_cb(NULL); orb_shell_destroy(shell); lv_deinit();
    return 0;
}
