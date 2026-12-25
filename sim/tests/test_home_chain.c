/* Reproduce the multi-screen dwell and a delayed/coalesced shell render.
 * Neither may delete or construct an unchanged, already active Home. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>
static uint32_t s_chain_now = 1000;
static uint32_t tick(void) { return s_chain_now; }
static void settle(lv_display_t *display, orb_workspace_t *w)
{
    for (unsigned i = 0; i < 125; i++) { s_chain_now += 20; lv_timer_handler(); }
    orb_kit_arrival_complete(w->page, false); orb_kit_material_finish(w->page);
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(display);
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3")) {
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
        assert(orb_fonts_set_bold_text(true) == ORB_FONTS_OK);
    }
    orb_ui_set_reduce_transparency(argc > 1 && !strcmp(argv[1], "rt"));
    orb_ui_set_reduce_motion(argc > 1 && !strcmp(argv[1], "rm"));
    orb_model_init(); orb_home_init(); orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_model_snapshot_t *model = calloc(1, sizeof(*model)); orb_home_snapshot_t *home = calloc(1, sizeof(*home));
    assert(model && home && orb_model_snapshot(model) && orb_home_snapshot(home));
    orb_workspace_t *w = orb_workspace_create_fixture(lv_screen_active(), model, home); assert(w);
    w->fixture = false; /* Production Home host and deferred admission, isolated services. */
    const orb_shell_surface_t chain[] = {ORB_SHELL_HOME, ORB_SHELL_AGENTS, ORB_SHELL_SETTINGS, ORB_SHELL_TIME, ORB_SHELL_APPS, ORB_SHELL_HOME};
    uint32_t fonts = orb_fonts_revision();
    lv_obj_t *canonical = NULL;
    for (unsigned i = 0; i < sizeof(chain) / sizeof(chain[0]); i++) {
        orb_workspace_navigate(w, chain[i]); settle(display, w);
        assert(w->surface == chain[i]);
        assert(fonts == orb_fonts_revision());
        if (!i) { canonical = orb_screen_root(orb_app_host_current(w->home_host)); assert(canonical); }
        assert(orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    }
    unsigned pages = w->page_rebuilds;
    static uint8_t before[466 * 466 * 3], after[sizeof(before)]; sim_display_rgb(before);
    render(w); settle(display, w);
    assert(w->page_rebuilds == pages && orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    sim_display_rgb(after); assert(!memcmp(before, after, sizeof(after)));
    /* A request deferred by the navigation/input guard must also stay in place. */
    w->nav.touch.down = true; render(w); assert(w->render_retry);
    w->nav.touch.down = false; settle(display, w);
    assert(w->page_rebuilds == pages && orb_screen_root(orb_app_host_current(w->home_host)) == canonical);
    sim_display_rgb(after); assert(!memcmp(before, after, sizeof(after)));
    orb_workspace_destroy(w); free(model); free(home); lv_display_delete(display); lv_deinit();
    puts("Home chain: font revision stable; root/page/pixels survive immediate and delayed structural requests");
    return 0;
}
