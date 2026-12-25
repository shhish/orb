/* Deterministic real-shell/cache soak, not a model of the cache. */
#include "lvgl.h"
#include "orb_ui.h"
#include "orb_glass_cache.h"
#include "orb_shell.h"
#include "orb_apps.h"
#include "orb_games.h"
#include "orb_app_play.h"
#include "orb_fs.h"
#include "orb_fonts.h"
#include "orb_home.h"
#include "orb_model.h"
#include "sim_display.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool orb_fs_valid_app_id(const char *id) { return id && *id; }
bool orb_fs_ready(void) { return false; }
esp_err_t orb_fs_app_prepare(const char *id) { return ESP_OK; }

/* Throwaway unavailable storage: the soak never reads or writes owner data. */
esp_err_t orb_fs_read(const char *id, const char *key, void *data, size_t capacity, size_t *size)
{
    *size = 0;
    return ESP_ERR_NOT_FOUND;
}
esp_err_t orb_fs_write(const char *id, const char *key, const void *data, size_t size) { return ESP_OK; }
static uint32_t s_now;
static uint32_t tick(void) { return s_now; }
static void advance(lv_display_t *display, unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 20) {
        s_now += 20;
        orb_apps_poll((int64_t)s_now * 1000, false, true, 0, 0, 1, true);
        orb_games_service((int64_t)s_now * 1000);
        lv_timer_handler();
    }
    lv_refr_now(display);
}
static void inventory(const char *phase, unsigned run)
{
    orb_glass_build_stats_t build;
    orb_glass_cache_stats_t cache;
    orb_glass_build_stats(&build); orb_glass_cache_stats(&cache);
    printf("phase=%s run=%u bytes=%zu peak=%zu entries=%u pinned=%u builds=%u evictions=%u failures=%u budget=%zu\n",
        phase, run, build.bytes, build.peak_bytes, build.entries, cache.pinned,
        build.builds, cache.evictions, build.failures, cache.budget_bytes);
    orb_glass_mask_info_t info[32];
    size_t count = orb_glass_masks_inventory(info, 32);
    for (unsigned i = 0; i < count; i++) {
        orb_glass_mask_info_t *m = &info[i];
        printf("mask phase=%s run=%u rest=%dx%d size=%dx%d class=%s bytes=%zu lookups=%u draws=%u leases=%u\n",
            phase, run, m->rest_width, m->rest_height, m->width, m->height,
            m->width == m->height ? "circle" : "capsule", m->bytes, m->lookups, m->draw_pins, m->leases);
    }
}
int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_app_play_init(); orb_apps_init(ORB_APP_NEEDS_IMU | ORB_APP_NEEDS_STORAGE); orb_model_init(); orb_home_init();
    if (argc > 1) {
        if (argc != 2 || strcmp(argv[1], "--ax3")) return 2;
        if (orb_fonts_set_content_size(ORB_CONTENT_SIZE_AX3) != ORB_FONTS_OK) return 1;
    }
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_glass_cache_prewarm(); inventory("prewarm", 0);
    orb_shell_t *shell = orb_shell_create(lv_screen_active(), NULL, NULL);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80};
    snprintf(status.clock_time, sizeof(status.clock_time), "10:09");
    orb_shell_update(shell, &status); advance(display, 2400); inventory("idle", 0);
    static const struct {const char *name; orb_shell_surface_t surface;} routes[] = {
        {"apps", ORB_SHELL_APPS}, {"play", ORB_SHELL_PLAY},
        {"agents", ORB_SHELL_AGENTS}, {"home", ORB_SHELL_HOME},
        {"time", ORB_SHELL_TIME}, {"settings", ORB_SHELL_SETTINGS},
        {"face", ORB_SHELL_FACE},
    };
    for (unsigned run = 0; run < 5; run++) {
        for (unsigned route = 0; route < sizeof(routes) / sizeof(routes[0]); route++) {
            orb_shell_navigate(shell, routes[route].surface); advance(display, 2400);
            inventory(routes[route].name, run);
            if (routes[route].surface == ORB_SHELL_PLAY) {
                esp_err_t result = orb_apps_enter("marble");
                if (result != ESP_OK) { fprintf(stderr, "marble enter failed: %d\n", result); return 1; }
                advance(display, 2400); inventory("game", run);
                orb_apps_request_pause(true); advance(display, 1600); inventory("pause", run);
                orb_apps_exit(); advance(display, 1600); inventory("back", run);
            }
        }
    }
    orb_glass_cache_stats_t cache;
    orb_glass_cache_stats(&cache);
    if (cache.evictions || cache.pending) return 1;
    orb_glass_build_stats_t build;
    orb_glass_build_stats(&build);
    if (build.failures || build.peak_bytes > cache.budget_bytes) return 1;
    orb_shell_destroy(shell); lv_display_delete(display); lv_deinit();
    return 0;
}
