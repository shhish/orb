/* Real host Play -> game and Home/Agents/Apps under the device cache policy.
 * Finite payload model, not an assertion about board fragmentation or timing. */
#include "c5_heap.h"
#include "emu_fixture.h"
#include "orb_apps.h"
#include "orb_game_view.h"
#include "orb_memory.h"
#include "orb_ui.h"
#include "orb_glass_cache.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static uint32_t s_now;
static lv_display_t *s_display;
static emu_input_t *s_input;
static void action(emu_input_action_t kind, int value, void *context)
{ (void)context; emu_fixture_input(kind, value); }
static uint32_t tick(void) { return s_now; }
static void advance(unsigned ms)
{
    for (unsigned i = 0; i < ms; i += 16) {
        s_now += 16;
        if (s_input) emu_input_step(s_input, s_now);
        emu_fixture_step(s_now, 0, true, 0, 0, 1);
        lv_timer_handler();
        lv_refr_now(s_display);
    }
}
static lv_obj_t *control(lv_obj_t *root, const char *caption)
{
    if (!lv_obj_is_visible(root)) return NULL;
    if (lv_obj_check_type(root, &lv_label_class)) {
        const char *text = lv_label_get_text(root);
        size_t n = strlen(text), v = strlen(caption);
        bool match = !strcmp(text, caption) || (n > v && text[n - v - 1] == ' ' && !strcmp(text + n - v, caption));
        lv_area_t area; lv_obj_get_coords(root, &area);
        if (!strcmp(caption, "Play") && area.y1 < 200) match = false;
        if (match) {
        for (lv_obj_t *p = root; p; p = lv_obj_get_parent(p))
            if (lv_obj_is_clickable(p)) return p;
        }
    }
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) {
        lv_obj_t *found = control(lv_obj_get_child(root, i), caption);
        if (found) return found;
    }
    return NULL;
}
static void report(const char *phase)
{
    printf("C5_PRESSURE phase=%s free=%zu low=%zu margin=%zu allocation_failures=%u", phase,
        c5_heap_free(), c5_heap_low(), orb_memory_cache_margin(), c5_heap_failures());
    for (orb_memory_owner_t owner = ORB_MEMORY_GLASS; owner <= ORB_MEMORY_ROW_FONTS; owner++) {
        orb_memory_stats_t stats;
        orb_memory_get(owner, &stats);
        printf(" %s=%u", orb_memory_name(owner), stats.rejections);
    }
    orb_glass_cache_stats_t glass;
    orb_glass_cache_stats(&glass);
    lv_obj_raster_stats_t raster;
    lv_obj_raster_get_stats(&raster);
    printf(" mask_evictions=%u raster_evictions=%u\n", glass.evictions, raster.evictions);
    fflush(stdout);
}
static void redraw_oracle(void)
{
    c5_heap_limit(4u * 1024u * 1024u);
    lv_obj_t *row = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(row);
    lv_obj_set_pos(row, 130, 190); lv_obj_set_size(row, 200, 80);
    lv_obj_set_style_bg_color(row, lv_color_hex(0x315479), 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_t *label = lv_label_create(row);
    lv_label_set_text(label, "Cache eviction"); lv_obj_center(label);
    lv_obj_set_raster_matte(row, lv_color_black());
    lv_obj_raster_prepare(row); assert(lv_obj_raster_ready(row));
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(s_display);
    static uint8_t cached[466 * 466 * 3], fallback[sizeof(cached)];
    sim_display_rgb(cached);
    lv_obj_set_hidden(row, true); lv_obj_raster_cache_release_frame();
    assert(orb_memory_cache_trim(SIZE_MAX) > 0);
    assert(!lv_obj_raster_ready(row));
    size_t physical = 4u * 1024u * 1024u - c5_heap_free();
    c5_heap_limit(physical + 64u * 1024u);
    lv_obj_set_hidden(row, false); lv_obj_raster_prepare(row);
    assert(!lv_obj_raster_ready(row)); /* deliberately refused, native draw */
    lv_obj_invalidate(lv_screen_active()); lv_refr_now(s_display);
    sim_display_rgb(fallback);
    assert(!memcmp(cached, fallback, sizeof(cached)));
    assert(c5_heap_failures() == 0);
    c5_heap_limit(4u * 1024u * 1024u);
    lv_obj_delete(row);
    puts("C5_REDRAW evicted and refused raster: 651468 RGB bytes identical, no allocation failure");
}

int main(int argc, char **argv)
{
    bool soak = argc > 1 && !strcmp(argv[1], "soak");
    lv_init(); lv_tick_set_cb(tick);
    s_display = sim_display_create(); assert(s_display);
    orb_ui_config_t config = {.alloc = c5_raw_alloc, .free = c5_raw_free};
    orb_ui_init(&config);
    lv_obj_raster_set_allocator(c5_raster_alloc, c5_raw_free);
    /* Charge the physical navigation resident that the host compositor uses
     * plain malloc for. The real LVGL/mask/raster payloads are bounded below. */
    void *nav = orb_memory_alloc(ORB_MEMORY_NAV, 2u * 466u * 466u * 2u); assert(nav);
#ifdef C5_BASELINE
    /* Default board typography maps 888077 bitmap bytes; the old publisher
     * raised its fixed 640 KiB floor to 768 KiB for this configuration. */
    extern void orb_memory_cache_set_flash_backing(size_t bytes);
    orb_memory_cache_set_flash_backing(888077);
#endif
    c5_heap_limit(2048u * 1024u);
    assert(emu_fixture_init(s_display));
    s_input = emu_input_create(s_display, action, NULL); assert(s_input);
    emu_input_viewport(s_input, 0, 0, 466, 466);
    advance(1200);
    orb_shell_t *shell = emu_fixture_shell(); assert(shell);
    report("boot");
    if (soak) {
        const orb_shell_surface_t chain[] = {ORB_SHELL_HOME, ORB_SHELL_AGENTS, ORB_SHELL_APPS};
        for (unsigned round = 0; round < 12; round++) {
            for (unsigned i = 0; i < 3; i++) {
                orb_shell_navigate(shell, chain[i]); advance(1200);
                assert(orb_shell_surface(shell) == chain[i]);
            }
        }
        report("soak-36-nav");
    } else {
        orb_shell_navigate(shell, ORB_SHELL_PLAY); advance(1200);
        lv_obj_t *play = control(lv_screen_active(), "Play"); assert(play);
        /* Charge 128 KiB for the host's untracked controller/view/sprites.
         * Real presentation descriptors still charge GAMES normally. The
         * separate finite policy test consumes the entire 160 KiB declaration
         * plus all remaining LVGL scene space, down to a 36 KiB physical low. */
        void *game = orb_memory_alloc(ORB_MEMORY_GAMES, 128u * 1024u); assert(game);
        lv_area_t box; lv_obj_get_coords(play, &box);
        SDL_Event event = {.button = {.type = SDL_MOUSEBUTTONDOWN, .button = SDL_BUTTON_LEFT,
            .x = (box.x1 + box.x2) / 2, .y = (box.y1 + box.y2) / 2}};
        emu_input_event(s_input, &event, s_now); advance(80);
        event.button.type = SDL_MOUSEBUTTONUP;
        emu_input_event(s_input, &event, s_now); advance(1200);
        assert(orb_apps_active() && !strcmp(orb_apps_active()->id, "marble"));
        orb_apps_request_pause(true); advance(400);
        assert(orb_apps_paused() && control(lv_screen_active(), "Resume"));
        report("play-game-pause");
        orb_apps_exit(); advance(1200); assert(!orb_apps_active());
        /* Cold scene allocation for every game, including lazy pause/result
         * controls. State is frozen, so only allocation and rendering run. */
        lv_obj_t *shell_screen = lv_screen_active();
        for (orb_game_kind_t kind = 0; kind < ORB_GAME_COUNT; kind++) {
            orb_game_state_t state;
            orb_game_init(&state, kind, 0x4f5242u);
            lv_obj_t *root = lv_obj_create(NULL); assert(root);
            lv_screen_load(root);
            orb_game_view_t *view = orb_game_view_create(root, kind, NULL, NULL); assert(view);
            state.started = true;
            orb_game_view_update(view, &state, 40, false, false); advance(320);
            orb_game_view_update(view, &state, 40, true, false); advance(320);
            state.game_over = true;
            orb_game_view_update(view, &state, 40, false, false); advance(320);
            orb_game_view_destroy(view);
            lv_screen_load(shell_screen);
            lv_obj_delete(root);
        }
        report("five-games-scenes");
        orb_memory_free(game);
    }
    assert(c5_heap_failures() == 0);
    emu_input_destroy(s_input); emu_fixture_shutdown();
    redraw_oracle();
    orb_memory_free(nav);
    lv_display_delete(s_display); lv_deinit();
    return 0;
}
