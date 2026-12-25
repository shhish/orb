/* Real shell + game lifecycle, with no filesystem, board or owner state. */
#include "../../orb_shell/orb_workspace.c"
#include "../orb_nav_compositor_private.h"
#include "orb_app_play.h"
#include "orb_fs.h"
#include "sim_display.h"
#include <assert.h>
#include <time.h>

static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static double s_exit_max_us, s_acquire_max_us;
static double now_us(void)
{
    struct timespec now; assert(!clock_gettime(CLOCK_MONOTONIC, &now));
    return now.tv_sec * 1e6 + now.tv_nsec / 1e3;
}
bool orb_fs_valid_app_id(const char *id) { return id && *id && strlen(id) <= ORB_FS_APP_ID_MAX; }
bool orb_fs_ready(void) { return false; }
esp_err_t orb_fs_app_prepare(const char *id) { return orb_fs_valid_app_id(id) ? ESP_OK : ESP_ERR_INVALID_ARG; }
esp_err_t orb_fs_read(const char *id, const char *key, void *data, size_t capacity, size_t *size)
{
    (void)id; (void)key; (void)data; (void)capacity; *size = 0;
    return ESP_ERR_NOT_FOUND;
}
esp_err_t orb_fs_write(const char *id, const char *key, const void *data, size_t size)
{
    (void)id; (void)key; (void)data; (void)size; return ESP_OK;
}
static void advance(lv_display_t *display, unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 16) {
        s_now += 16; lv_timer_handler(); lv_refr_now(display);
    }
}
static void *refuse(size_t bytes, void *context)
{
    (void)bytes; (void)context; return NULL;
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create(); assert(display);
    orb_ui_init(NULL); assert(orb_model_init()); assert(orb_home_init());
    assert(orb_app_play_init()); orb_apps_init(ORB_APP_NEEDS_IMU | ORB_APP_NEEDS_STORAGE);
    orb_model_set_connection(true, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL); assert(w);
    advance(display, 1200);
    static const char *const games[] = {"marble", "beads", "orbit", "ring-snake", "pop"};
    for (unsigned i = 0; i < 5; i++) {
        nav_cancel(w);
        assert(orb_nav_compositor_reacquire(w->compositor));
        /* Entry while a warm writer exists must retire its borrowed pixels. */
        nav_capture_warm_begin(w, ORB_SHELL_AGENTS, 1); assert(w->nav_warm.job);
        uint16_t *saved = orb_nav_compositor_pixels(w->compositor, 0);
        assert(orb_apps_enter(games[i]) == ESP_OK);
        assert(!w->nav_warm.job && !w->nav_pending && !w->nav_presenting);
        assert(orb_nav_compositor_pixels(w->compositor, 0) == saved);
        assert(!orb_nav_compositor_pixels(w->compositor, 1));
        assert(w->compositor->stats.snapshot_bytes == 466u * 466u * 2u);
        advance(display, 64);
        assert(!orb_nav_compositor_pixels(w->compositor, 1));
        double started = now_us(); orb_apps_exit();
        s_exit_max_us = fmax(s_exit_max_us, now_us() - started);
        assert(!orb_nav_compositor_pixels(w->compositor, 1)); /* Exit never allocated. */
        advance(display, 64); /* The saved screen refreshes before quiet allocation. */
        assert(!orb_nav_compositor_pixels(w->compositor, 1));
        if (!i) {
            /* Beat the scheduled reacquisition and deny the first navigation's
             * allocation. B1b keeps its live route, never stale slot content. */
            orb_nav_snapshot_alloc_fn allocate = w->compositor->allocate;
            w->compositor->allocate = refuse;
            assert(nav_start(w, ORB_SHELL_PLAY, ORB_NAV_TRANSITION_SLIDE,
                ORB_NAV_DIRECTION_LEFT, false, NULL, false));
            for (unsigned step = 0; w->nav_pending && step < 100; step++) advance(display, 16);
            assert(!w->nav_pending && w->surface == ORB_SHELL_PLAY);
            assert(!w->nav_presenting && !orb_nav_compositor_content_present(w->compositor, 1));
            w->compositor->allocate = allocate;
        }
        started = now_us(); assert(orb_nav_compositor_reacquire(w->compositor));
        s_acquire_max_us = fmax(s_acquire_max_us, now_us() - started);
        assert(!orb_nav_compositor_valid(w->compositor, 1, 0));
        advance(display, 1200);
    }
    printf("C1 games: five actual game entries/exits, active warm writer retirement, immediate OOM live fallback passed; "
        "exit_max_us=%.3f deferred_malloc_max_us=%.3f\n", s_exit_max_us, s_acquire_max_us);
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit(); return 0;
}
