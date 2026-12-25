/* Cold and repeated live workspace construction, separate from raster timing. */
#include "../../firmware/components/orb_shell/orb_workspace.c"
#include "sim_display.h"
#include <assert.h>
#include <sys/stat.h>
#include "orb_app_settings.h"
#include "orb_app_settings_display.h"
#include "orb_app_settings_accessibility.h"
#include "orb_app_settings_sound.h"
#include "orb_app_settings_root.h"

static uint32_t s_now = 1000;
static unsigned s_empty;
static bool s_strict, s_calibrated;
static unsigned s_over_budget, s_callbacks_over, s_callback_work;
enum { OBJECT_US = 3000, CALLBACK_US = 25000 };
static uint32_t tick(void) { return s_now; }
static unsigned s_peak, s_before, s_work_peak;
static uint64_t s_cost_before;
static int64_t s_maximum, s_at;
static void observe(lv_timer_cb_t callback, bool entering)
{
    if (callback == lv_display_refr_timer) return;
    if (entering) { s_before = lv_obj_get_created_count(); s_at = orb_build_now(); s_cost_before = orb_build_cost_total(); }
    else {
        s_peak = LV_MAX(s_peak, lv_obj_get_created_count() - s_before);
        unsigned work = (lv_obj_get_created_count() - s_before) * OBJECT_US +
            (unsigned)(orb_build_cost_total() - s_cost_before);
        s_work_peak = LV_MAX(s_work_peak, work);
        s_callback_work = LV_MAX(s_callback_work, work);
        s_callbacks_over += work > CALLBACK_US;
        if (work > CALLBACK_US) fprintf(stderr, "budget callback=%s objects=%u work=%u tick=%u\n",
            callback == nav_tick ? "nav_tick" : callback == admit_tick ? "admit_tick" :
            callback == home_prewarm_tick ? "prewarm" : callback == open_tick ? "open" : "other",
            lv_obj_get_created_count() - s_before, work, s_now);
        s_maximum = LV_MAX(s_maximum, orb_build_now() - s_at);
    }
}
static uint8_t s_rgb[466 * 466 * 3], s_boot_rgb[466 * 466 * 3];

static unsigned frame_ink(lv_display_t *display)
{
    lv_refr_now(display);
    sim_display_rgb(s_rgb);
    unsigned ink = 0;
    for (size_t i = 0; i < sizeof(s_rgb); i++) ink += s_rgb[i] != 0;
    return ink;
}

static void draw(lv_display_t *display, orb_workspace_t *w)
{
    unsigned ink = frame_ink(display);
    if (ink <= 100) {
        s_empty++;
        fprintf(stderr, "empty surface=%u phase=%u pending=%u presenting=%u live=%u building=%u render=%u opening=%u scaffold=%u\n",
            w->surface, w->nav_phase, w->nav_pending, w->nav_presenting, w->nav_live, w->nav_building,
            w->render_started, w->opening, w->nav_scaffold);
    }
    bool converted = orb_workspace_page_sliced(w->surface, false);
    if (s_strict || converted) assert(ink > 100);
    if (w->render_started && w->build_source && converted && !w->nav_building) {
        if (w->render_phase < 5) assert(lv_obj_is_hidden(w->page));
        else assert(lv_obj_get_index(w->build_source) > lv_obj_get_index(w->page));
    }
    orb_screen_instance_t *candidate = orb_settings_host_staged(w->settings);
    if (candidate && orb_screen_build_pending(candidate)) assert(lv_obj_is_hidden(orb_screen_root(candidate)));
}

#include "surface_admission_contexts.inc"

int main(int argc, char **argv)
{
    const char *output = NULL;
    bool rim_only = false;
    unsigned face = ORB_FACE_ORB;
    for (int i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--rim-only")) rim_only = true;
        else if (!strcmp(argv[i], "--strict")) s_strict = true;
        else if (!strcmp(argv[i], "--calibrated")) s_calibrated = true;
        else if (!strcmp(argv[i], "--meridian")) face = ORB_FACE_MERIDIAN;
        else if (!strcmp(argv[i], "--activity")) face = ORB_FACE_ACTIVITY;
        else output = argv[i];
    }
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); orb_ui_init(NULL);
    if (argc > 1 && !strcmp(argv[1], "ax3"))
        assert(orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) == ORB_FONTS_OK);
    orb_apps_init(ORB_APP_NEEDS_IMU); orb_model_init(); orb_home_init();
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_faces_prefs_t prefs; orb_settings_faces_current(&prefs); prefs.face = face;
    assert(orb_settings_faces_accept(&prefs));
    (void)frame_ink(display); memcpy(s_boot_rgb, s_rgb, sizeof(s_boot_rgb));
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    orb_workspace_update(w, &(orb_shell_snapshot_t){.net = ORB_SHELL_NET_CONNECTED,
        .link = ORB_SHELL_LINK_ONLINE, .brightness = 70, .battery_pct = 80, .clock_time = "10:09"});
    lv_timer_set_observer_cb(observe);
    /* A cold boot may stay black until the complete Face is ready. Observe
     * its very first UI callback, before any warm-return route can mask it. */
    for (unsigned i = 0; i < 100; i++) {
        s_now += 16; lv_timer_handler(); home_prewarm_stop(w);
        unsigned ink = frame_ink(display);
        /* Preserve the actual boot canvas/splash until the whole Face exists. */
        if (w->render_started || w->opening) assert(!memcmp(s_rgb, s_boot_rgb, sizeof(s_rgb)));
        else assert(ink > 100);
    }
    assert(!w->render_started && !w->opening && faces_screen(w));
    printf("boot_face=%u max_objects=%u calibrated_us=%u callback_max_us=%lld\n",
        face, s_peak, s_work_peak, (long long)s_maximum);
    assert(s_work_peak <= CALLBACK_US);
    if (output) (void)mkdir(output, 0755);
    if (!rim_only) {
        for (unsigned pass = 0; pass < 2; pass++) for (unsigned surface = 0; surface <= ORB_SHELL_SURFACE_LAST; surface++) {
            orb_workspace_navigate(w, ORB_SHELL_FACE);
            for (unsigned i = 0; i < 100; i++) { s_now += 16; lv_timer_handler(); }
            home_prewarm_stop(w);
            snprintf(w->session, sizeof(w->session), "%s", w->model->sessions[0].id);
            if (w->model->card_count) snprintf(w->card, sizeof(w->card), "%s", w->model->cards[0].id);
            unsigned slices = 0;
            s_peak = s_work_peak = 0; s_maximum = 0; s_empty = 0;
            unsigned before = lv_obj_get_created_count();
            int64_t at = orb_build_now();
            uint64_t cost_at = orb_build_cost_total();
            orb_workspace_navigate(w, surface);
            s_peak = LV_MAX(s_peak, lv_obj_get_created_count() - before);
            s_work_peak = LV_MAX(s_work_peak, (lv_obj_get_created_count() - before) * OBJECT_US +
                (unsigned)(orb_build_cost_total() - cost_at));
            s_maximum = LV_MAX(s_maximum, orb_build_now() - at);
            for (unsigned i = 0; i < 100; i++) {
                home_prewarm_stop(w); /* Isolate this route; Home warming has its own fixture. */
                s_now += 16; lv_timer_handler();
                draw(display, w); slices++;
            }
            assert(w->surface == surface && !w->render_started && !w->opening);
            /* Include explicit S3 layout/text/raster allowances even for callbacks
             * that create no objects. Host wall time remains diagnostic. */
            bool converted = surface == ORB_SHELL_FACE || surface == ORB_SHELL_OFFLINE ||
                surface == ORB_SHELL_STACK || surface == ORB_SHELL_APPS || surface == ORB_SHELL_AGENTS ||
                surface == ORB_SHELL_SESSION || surface == ORB_SHELL_NOTIFICATIONS ||
                surface == ORB_SHELL_NOTIFICATION_DETAIL || surface == ORB_SHELL_DOT ||
                surface == ORB_SHELL_PLAY || surface == ORB_SHELL_CONTROL_CENTER ||
                surface == ORB_SHELL_UPDATES || surface == ORB_SHELL_TIME ||
                surface == ORB_SHELL_SESSIONS || surface == ORB_SHELL_USAGE;
            bool over_budget = s_work_peak > CALLBACK_US;
            s_over_budget += over_budget;
            printf("surface=%u pass=%u slots=%u max_objects=%u calibrated_us=%u callback_max_us=%lld empty_frames=%u\n",
                surface, pass, slices, s_peak, s_work_peak, (long long)s_maximum, s_empty);
            fflush(stdout);
            if (converted) assert(!over_budget);
            if (output && pass == 1) {
                char path[256]; snprintf(path, sizeof(path), "%s/surface-%02u.png", output, surface);
                sim_display_save_png(path);
            }
        }
        if (face == ORB_FACE_ORB) {
            settings_contexts(display, w);
            for (unsigned pass = 0; pass < 2; pass++) time_contexts(display, w);
            time_swipe_context(display, w);
            voice_contexts(display, w);
            settings_preview_context(display, w);
            stack_sheet_context(display, w);
            compass_context(display, w);
        }
    }
    if (face == ORB_FACE_ORB) rim_contexts(display, w);
    lv_timer_set_observer_cb(NULL);
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    if (s_calibrated) assert(!s_over_budget && !s_callbacks_over);
    printf("all callbacks: calibrated_max_us=%u over_budget=%u\n", s_callback_work, s_callbacks_over);
    return 0;
}
