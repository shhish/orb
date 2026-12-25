#include "orb_build.h"
#include "include/lvgl/core/lv_refr_profile.h"
#include "orb_home_profile.h"
#include "orb_home_host.h"
#include "orb_admission_profile.h"
#include "orb_home_work.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#endif
#include "orb_home_plane.h"
#include "orb_neighbour.h"
#include "orb_shell.h"
#include "orb_shell_services.h"

#include <string.h>
#include "orb_kit.h"
#include "orb_kit_motion.h"
#include "orb_memory.h"
#include "orb_glass_cache.h"
#include "src/core/lv_obj_material_private.h"

/* UI-owned records follow the instance root, including generic host teardown.
 * A borrowed capture pins the instance until its job is destroyed. */
typedef struct retained_home {
    struct retained_home *next;
    orb_app_host_t *host;
    lv_obj_t *root;
    uint32_t fonts, requested_fonts;
    bool requested_contrast, requested_transparency;
    uint64_t backdrop_misses;
    size_t backdrop_bytes;
    lv_timer_t *admit;
    orb_neighbour_capture_t *local_capture;
    orb_home_host_shell_t local_shell;
    lv_area_t local_token;
    int local_result;
    bool local_reverse;
    unsigned pins;
    bool retained, contrast, transparency, admission, cold, sources_ready, held;
    bool presented;
    orb_home_plane_t *plane;
    size_t bytes;
    uint64_t used;
} retained_home_t;
static retained_home_t *s_homes;
static void first_paint(lv_event_t *event);
static void reopen(retained_home_t *home);

static retained_home_t *find(orb_app_host_t *host)
{
    for (retained_home_t *home = s_homes; home; home = home->next)
        if (home->host == host) return home;
    return NULL;
}

/* Incomplete rows have a requested generation, never an applied one. Use
 * that request for duplicate notifications/eviction, and consume it only once
 * all geometry has committed. */
static uint32_t font_revision(const retained_home_t *home)
{
    return orb_app_home_build_pending(orb_app_host_current(home->host)) ? home->requested_fonts : home->fonts;
}
static unsigned metrics_flags(const retained_home_t *home, bool contrast)
{
    bool building = orb_app_home_build_pending(orb_app_host_current(home->host));
    return (font_revision(home) != orb_fonts_revision() ? 1u : 0u) |
        ((building ? home->requested_contrast : home->contrast) != contrast ? 2u : 0u) |
        ((building ? home->requested_transparency : home->transparency) != orb_ui_reduce_transparency() ? 4u : 0u);
}
static void request_metrics(retained_home_t *home, bool contrast)
{
    home->requested_fonts = orb_fonts_revision(); home->requested_contrast = contrast;
    home->requested_transparency = orb_ui_reduce_transparency();
    if (!orb_app_home_build_pending(orb_app_host_current(home->host))) {
        home->fonts = home->requested_fonts; home->contrast = contrast;
        home->transparency = home->requested_transparency;
    }
}

static void report(void)
{
    size_t bytes = 0, cached = 0;
    for (retained_home_t *home = s_homes; home; home = home->next) if (home->retained) {
        home->bytes = lv_obj_reclaim_bytes(home->root); bytes += home->bytes;
        cached += lv_obj_raster_cache_bytes(home->root) + lv_obj_material_reclaim_bytes(home->root);
    }
    orb_memory_observe_home(bytes, cached);
}

static void deleted(lv_event_t *event)
{
    retained_home_t *home = lv_event_get_user_data(event);
    if (lv_event_reclaim(event, orb_memory_size(home) + lv_mem_get_size(home->admit) + orb_app_host_close_reclaim_bytes(home->host) +
        lv_display_reclaim_callbacks(event, lv_obj_get_display(home->root), home))) return;
    if (lv_event_get_code(event) != LV_EVENT_DELETE) return;
    orb_home_host_cancel_capture(home->host);
    orb_home_plane_destroy(home->plane);
    retained_home_t **link = &s_homes;
    while (*link && *link != home) link = &(*link)->next;
    if (*link) *link = home->next;
    lv_display_remove_event_cb_with_user_data(lv_obj_get_display(home->root), first_paint, home);
    if (home->admit) lv_timer_delete(home->admit);
    orb_memory_free(home);
    report();
}

static uint64_t oldest(void *context)
{
    (void)context;
    uint64_t stamp = UINT64_MAX;
    for (retained_home_t *home = s_homes; home; home = home->next)
        if (home->retained && !home->pins && font_revision(home) == orb_fonts_revision()) stamp = LV_MIN(stamp, home->used);
    return stamp;
}

bool orb_home_host_release(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    if (!home || !home->retained || home->pins) return false;
    /* Closing the router saves B1's opaque scroll/rim context before deletion. */
    home->pins++;
    orb_app_host_detach_page(host, home->root);
    return true;
}

static bool evict(void *context)
{
    (void)context;
    uint64_t stamp = oldest(NULL);
    for (retained_home_t *home = s_homes; home; home = home->next)
        if (home->retained && !home->pins && home->used == stamp)
        {
            lv_refr_profile_note("Home", ORB_SHELL_HOME, "evict-cache-pressure", 0, home->bytes, 0);
            return orb_home_host_release(home->host);
        }
    return false;
}

static void retire_contact(lv_obj_t *root)
{
    orb_kit_press_cancel(root);
    lv_obj_remove_state(root, LV_STATE_FOCUSED | LV_STATE_FOCUS_KEY | LV_STATE_HOVERED | LV_STATE_PRESSED);
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) retire_contact(lv_obj_get_child(root, i));
}

bool orb_home_host_retained(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    return home && home->retained;
}

void orb_home_host_retain(orb_app_host_t *host, lv_obj_t *page, lv_obj_t *parking,
    orb_screen_id_t destination)
{
    retained_home_t *home = find(host);
    if (!home || home->retained || destination == ORB_SHELL_HOME) return;
    lv_obj_t *ancestor = home->root;
    while (ancestor && ancestor != page) ancestor = lv_obj_get_parent(ancestor);
    if (!ancestor) return;
    orb_home_host_cancel_capture(host);
    orb_home_plane_destroy(home->plane);
    orb_home_host_hold(host, false);
    orb_app_home_suspend(orb_app_host_current(host));
    if (home->admit) lv_timer_pause(home->admit);
    retire_contact(home->root);
    lv_obj_set_parent(home->root, parking);
    if (lv_obj_get_parent(home->root) != parking) return;
    lv_obj_set_hidden(home->root, true);
    orb_glass_request_subtree(home->root, false);
    home->retained = true;
    lv_draw_sw_blur_cache_stats_t backdrops; lv_draw_sw_blur_cache_get_stats(&backdrops);
    home->backdrop_misses = backdrops.misses; home->backdrop_bytes = backdrops.bytes;
    home->used = orb_memory_cache_touch();
    report();
}

void orb_home_host_poll(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    /* A font notification can allocate inside a retained row's own callback.
     * Do not evict that row from inside it; retire it at the next UI poll. */
    if (home && home->retained && font_revision(home) != orb_fonts_revision()) {
        (void)orb_home_host_release(host);
        return;
    }
    if (!orb_home_host_retained(host)) {
        orb_app_host_poll(host);
        if (home && !home->held) orb_app_home_admitted(orb_app_host_current(host));
    }
    else report();
}


/* Writes keep the service's own bounded queue, validation and ordering: the
 * request runs now and its acceptance returns to the presenter. */
static bool execute(const orb_intent_t *intent)
{
    orb_home_command_t command;
    return orb_app_home_command_from_intent(intent, &command) && orb_home_command_execute(&command);
}

orb_app_host_t *orb_home_host_create(bool preview, const orb_home_host_shell_t *shell)
{
    orb_home_host_shell_t hooks = shell ? *shell : (orb_home_host_shell_t){0};
    return orb_app_host_create(preview, &(orb_app_host_config_t){
        .descriptor = orb_app_home_descriptor, .name = "Home", .intent = execute, .rim_finish = orb_app_home_rotary_finish, .transition = hooks.transition,
        .nav = hooks.nav, .input = hooks.input, .context = hooks.context});
}

/* Called by shell admission while its previous/scaffold plane remains on
 * screen, and by the private clock for direct host users. Never drains a tree
 * in one callback. Joined drawing is required by the raster API. */
bool orb_home_host_prepare_step(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    if (!home) return true;
    if (orb_app_home_build_pending(orb_app_host_current(host))) {
        /* The view revises itself before its next operation, including when
         * a direct view user has no active-route refresh notification. */
        home->requested_fonts = orb_fonts_revision();
        if (orb_app_home_build_step(orb_app_host_current(host))) {
            reopen(home);
        }
        return false;
    }
    home->fonts = home->requested_fonts; home->contrast = home->requested_contrast;
    home->transparency = home->requested_transparency;
    orb_build_slice_begin();
    while (!home->sources_ready && orb_home_work_more(21000, 6)) {
        orb_home_work_charge(6);
        home->sources_ready = orb_home_sources_step(home->root);
    }
    orb_home_work_end();
    return home->sources_ready;
}
int orb_home_host_prepare_page(lv_obj_t *page)
{
    for (retained_home_t *home = s_homes; home; home = home->next) {
        if (!home->admission) continue;
        lv_obj_t *p = home->root;
        while (p && p != page) p = lv_obj_get_parent(p);
        if (p) {
            if (!orb_home_host_prepare_step(home->host)) return 0;
            /* A borrowed snapshot has no ordinary display REFR_START. */
            if (home->retained && home->cold) { orb_glass_reopen_subtree(home->root); home->cold = false; }
            return 1;
        }
    }
    return -1;
}
static void first_paint(lv_event_t *event)
{
    retained_home_t *home = lv_event_get_user_data(event);
    if (!home->cold || home->retained) return;
    for (lv_obj_t *p = home->root; p; p = lv_obj_get_parent(p)) {
        if (lv_obj_is_hidden(p) || lv_obj_get_style_opa(p, 0) <= LV_OPA_MIN ||
            lv_obj_get_style_opa_layered(p, 0) <= LV_OPA_MIN) return;
    }
    /* Reveal clocks may have run behind a navigation plane. Start from
     * transparent at the actual live paint, after source admission, too. */
    orb_glass_reopen_subtree(home->root);
    if (home->sources_ready) home->cold = false;
}
static void admit(lv_timer_t *timer)
{
    retained_home_t *home = lv_timer_get_user_data(timer);
    if (home->retained || home->pins) return;
    if (home->local_capture) {
        ORB_ADMISSION_SLICE(home, ORB_SHELL_HOME, 0, true, "Home", "home.return.capture");
        int result = orb_neighbour_capture_step(home->local_capture);
        if (!result) return;
        orb_neighbour_capture_destroy(home->local_capture); home->local_capture = NULL;
        home->local_result = result > 0 ? 1 : 2;
        orb_admission_profile_finish(home, result > 0 ? "ready" : "failed");
        home->local_shell.transition(home->local_shell.context, &home->local_token, home->local_reverse, false);
        return;
    }
    if (orb_home_host_prepare_step(home->host)) lv_timer_pause(timer);
}
static void reopen(retained_home_t *home)
{
    home->admission = true;
    lv_draw_sw_blur_cache_stats_t backdrops; lv_draw_sw_blur_cache_get_stats(&backdrops);
    bool cold = orb_round_list_admit_begin(home->root);
    cold |= lv_obj_raster_admit_begin(home->root);
    home->sources_ready = false;
    home->cold = cold || backdrops.misses != home->backdrop_misses || backdrops.bytes != home->backdrop_bytes;
    if (home->cold) orb_glass_reopen_subtree(home->root);
    if (home->admit && !home->pins) lv_timer_resume(home->admit);
}

void orb_home_host_hold(orb_app_host_t *host, bool held)
{
    retained_home_t *home = find(host);
    if (!home || home->held == held) return;
    home->held = held;
    orb_screen_visibility(orb_app_host_current(host), held ? ORB_VISIBILITY_SUSPENDED : ORB_VISIBILITY_ACTIVE);
    if (held) lv_obj_set_style_opa_layered(home->root, LV_OPA_TRANSP, 0);
    else {
        orb_app_home_admitted(orb_app_host_current(host));
        orb_app_home_arrival_prepare(orb_app_host_current(host));
        lv_obj_remove_local_style_prop(home->root, LV_STYLE_OPA_LAYERED, 0);
    }
}

void orb_home_host_cancel_presentation(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    if (!home) return;
    orb_home_plane_destroy(home->plane);
    orb_home_host_hold(host, false);
}

static bool present_step(orb_app_host_t *host, lv_obj_t *page,
    lv_obj_t **content, lv_obj_t **preview, lv_obj_t **disc, lv_obj_t **heading, orb_nav_compositor_t *compositor)
{
    retained_home_t *home = find(host);
    if (!home || home->retained || !home->admission) return true; /* Fresh admission is unchanged. */
    if (home->presented) return true;
    orb_home_host_hold(host, true);
    orb_kit_arrival_complete(home->root, false);
    /* A cached compositor must paint straight into the RGB565 band. The Apps
     * launch's ancestor zoom otherwise makes ~1 MB of transient ARGB layers,
     * even with every composed source resident (device refr_prof seq=117). */
    if (*content) {
        lv_obj_set_parent(home->root, page);
        if (lv_obj_get_parent(home->root) != page) return false;
        if (*preview) lv_obj_set_parent(*preview, page);
        lv_obj_delete(*content); *content = NULL;
    }
    if (*disc) { lv_obj_delete(*disc); *disc = NULL; }
    if (compositor && !home->plane) home->plane = orb_home_plane_create(&home->plane, host, home->root, page, compositor);
    if (!orb_home_host_prepare_page(page)) return false;
    if (compositor) {
        if (home->plane) {
            int ready = orb_home_plane_step(home->plane);
            if (!ready) return false;
            if (ready > 0) {
                if (*preview) { lv_obj_delete(*preview); *preview = NULL; }
                if (*heading) { lv_obj_delete(*heading); *heading = NULL; }
                home->presented = true; return true;
            }
            orb_home_plane_destroy(home->plane);
        }
    }
    /* Allocation failure still uses the settled native pose, never the zoom. */
    if (*preview) { lv_obj_delete(*preview); *preview = NULL; }
    if (*heading) { lv_obj_delete(*heading); *heading = NULL; }
    home->presented = true; orb_home_host_hold(host, false);
    return true;
}

bool orb_home_host_attach(orb_app_host_t *host, lv_obj_t *page, const orb_app_home_model_t *model)
{
    ORB_HOME_PROFILE_ATTACH(page);
    if (!model || !orb_app_host_set_model(host, model, sizeof(*model))) return false;
    retained_home_t *home = find(host);
    if (home && home->pins) return false;
    bool resumed = home && home->retained;
#if defined(CONFIG_ORB_HOME_PROFILE) && CONFIG_ORB_HOME_PROFILE
    orb_home_attach_profile.report.retained = resumed;
#endif
    if (!resumed && orb_app_host_current(host))
        orb_app_host_detach_page(host, orb_screen_root(orb_app_host_current(host)));
    bool attached;
    if (resumed) {
        home->presented = false;
        home->pins++;
        bool rebuild = metrics_flags(home, model->contrast) != 0;
        lv_refr_profile_note("Home", ORB_SHELL_HOME, "attach-retained",
            (home->fonts != orb_fonts_revision() ? 1u : 0u) | (home->contrast != model->contrast ? 2u : 0u) |
            (home->transparency != orb_ui_reduce_transparency() ? 4u : 0u), home->fonts, orb_fonts_revision());
        /* Keep the framework suspended while projecting values. Its update
         * path cannot bind a rim lease, play an arrival or accept a write. */
        orb_app_host_poll(host);
        orb_app_home_refresh(orb_app_host_current(host), rebuild);
        lv_obj_set_parent(home->root, page);
        if (lv_obj_get_parent(home->root) != page) { home->pins--; return false; }
        home->retained = false;
        home->pins--;
        orb_screen_visibility(orb_app_host_current(host), ORB_VISIBILITY_ACTIVE);
        lv_obj_set_hidden(home->root, false);
        reopen(home);
        report();
        attached = true;
    } else {
        lv_refr_profile_note("Home", ORB_SHELL_HOME, "attach-cold", model->deferred, 0, 0);
        attached = orb_app_host_attach(host, page);
    }
    if (attached && !resumed) {
        home = orb_memory_calloc(ORB_MEMORY_WORKSPACE, 1, sizeof(*home));
        if (home) {
            *home = (retained_home_t){.host = host, .root = orb_screen_root(orb_app_host_current(host)),
                .next = s_homes};
            s_homes = home;
            home->admit = lv_timer_create(admit, 1, home);
            if (home->admit) lv_timer_pause(home->admit);
            bool watching = home->admit && lv_display_add_event_cb(lv_obj_get_display(home->root), first_paint, LV_EVENT_REFR_START, home);
            if (!watching || !lv_obj_add_event_cb(home->root, deleted, LV_EVENT_ALL, home)) {
                if (watching) lv_display_remove_event_cb_with_user_data(lv_obj_get_display(home->root), first_paint, home);
                s_homes = home->next; if (home->admit) lv_timer_delete(home->admit); orb_memory_free(home); home = NULL;
            }
            orb_memory_cache_register(ORB_MEMORY_HOME_RETAINED, oldest, evict, NULL);
        }
    }
    if (attached && home) {
        request_metrics(home, model->contrast);
    }
    orb_app_home_model_t retained = *model;
    retained.fixture = NULL;
    (void)orb_app_host_set_model(host, &retained, sizeof(retained));
    if (attached && home && orb_app_home_build_pending(orb_app_host_current(host))) {
        home->admission = true;
        orb_home_host_hold(host, true);
        if (home->admit) lv_timer_resume(home->admit);
    }
    if (attached) orb_app_home_arrival_prepare(orb_app_host_current(host));
    return attached;
}

bool orb_home_host_refresh_active(orb_app_host_t *host, unsigned hour, bool contrast)
{
    retained_home_t *home = find(host);
    if (!home || home->retained || home->pins) return false;
    size_t bytes;
    const orb_app_home_model_t *current = orb_app_host_model(host, &bytes);
    if (!current || bytes != sizeof(*current)) return false;
    orb_app_home_model_t model = *current; model.hour = hour; model.contrast = contrast; model.fixture = NULL;
    unsigned flags = metrics_flags(home, contrast);
    lv_refr_profile_note("Home", ORB_SHELL_HOME, "refresh-active", flags, home->fonts, orb_fonts_revision());
    home->pins++;
    bool ok = orb_app_host_set_model(host, &model, sizeof(model));
    if (ok) {
        orb_app_host_poll(host); orb_app_home_refresh(orb_app_host_current(host), flags != 0);
        request_metrics(home, contrast);
        reopen(home);
    }
    home->pins--;
    if (ok && home->admit) lv_timer_resume(home->admit);
    return ok;
}

void orb_home_host_environment(orb_app_host_t *host, unsigned hour, bool contrast)
{
    if (orb_home_host_retained(host)) return;
    size_t size;
    const void *current = orb_app_host_model(host, &size);
    if (!orb_app_host_current(host) || size != sizeof(orb_app_home_model_t)) return;
    orb_app_home_model_t model;
    memcpy(&model, current, sizeof(model));
    model.hour = hour;
    model.contrast = contrast;
    if (orb_app_host_set_model(host, &model, sizeof(model))) orb_app_host_environment(host);
}

void orb_home_host_departure(orb_app_host_t *host, orb_screen_id_t destination,
                             bool ordinary, bool *fresh_entry)
{
    /* Sheets and voice restore their interrupted Home context. A committed
     * ordinary place makes the next Home entry start at its list top. */
    if (!ordinary || !host || !fresh_entry || destination == ORB_SHELL_HOME ||
        destination == ORB_SHELL_STACK || destination == ORB_SHELL_NOTIFICATIONS ||
        destination == ORB_SHELL_CONTROL_CENTER || destination == ORB_SHELL_VOICE) return;
    *fresh_entry = true;
}

void orb_home_host_enter(orb_app_host_t *host, bool *fresh_entry)
{
    if (!fresh_entry || !*fresh_entry) return;
    orb_app_home_enter(orb_app_host_current(host));
    *fresh_entry = false;
}

lv_obj_t *orb_home_host_borrow(orb_app_host_t *host, lv_obj_t *parking,
    const orb_app_home_model_t *model, bool fresh)
{
    if (!host || !parking || !model) return NULL;
    retained_home_t *home = find(host);
    if (home && (!home->retained || home->pins)) return NULL;
    if (home) {
        home->pins++;
        bool rebuild = metrics_flags(home, model->contrast) != 0;
        orb_app_home_model_t projection = *model; projection.fixture = NULL;
        if (!orb_app_host_set_model(host, &projection, sizeof(projection))) { home->pins--; return NULL; }
        orb_app_host_poll(host);
        orb_app_home_refresh(orb_app_host_current(host), rebuild);
        if (fresh) orb_app_home_enter(orb_app_host_current(host));
        reopen(home);
        request_metrics(home, model->contrast);
    } else {
        /* First-fill constructs the canonical host once. No temporary page or
         * active lifecycle is needed for subsequent borrowed captures. */
        lv_obj_t *page = lv_obj_create(parking);
        if (!page) return NULL;
        lv_obj_remove_style_all(page); lv_obj_set_size(page, 466, 466);
        lv_obj_set_hidden(page, true);
        orb_app_home_model_t projection = *model; projection.fresh_entry = fresh;
        bool attached = orb_home_host_attach(host, page, &projection);
        if (attached && fresh) orb_app_home_enter(orb_app_host_current(host));
        orb_home_host_retain(host, page, parking, ORB_SHELL_FACE);
        lv_obj_delete(page);
        home = find(host);
        if (!attached || !home || !home->retained) return NULL;
        home->pins++;
    }
    return home->root;
}

void orb_home_host_return(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    if (!home || !home->pins) return;
    orb_app_home_suspend(orb_app_host_current(host));
    home->pins--;
    if (home->admit) lv_timer_pause(home->admit);
    lv_obj_set_hidden(home->root, true);
    orb_glass_request_subtree(home->root, false);
    lv_draw_sw_blur_cache_stats_t backdrops; lv_draw_sw_blur_cache_get_stats(&backdrops);
    home->backdrop_misses = backdrops.misses; home->backdrop_bytes = backdrops.bytes;
    report();
}

void orb_home_host_present(orb_app_host_t **host, bool preview, const orb_home_host_shell_t *shell,
    lv_obj_t *page, const orb_app_home_model_t *model, bool *fresh, bool *scenes)
{
    if (!*host) *host = orb_home_host_create(preview, shell);
    retained_home_t *home = find(*host);
    bool attached = false;
    if (home && !home->retained) {
        for (lv_obj_t *p = home->root; p; p = lv_obj_get_parent(p)) if (p == page) { attached = true; break; }
    }
    /* render_started also names Bnav's allocated-but-empty page phase. The
     * canonical root's ancestry, rather than that phase, proves attachment. */
    if (!attached) {
        orb_app_home_model_t projection = *model; projection.fresh_entry = *fresh;
        if (!orb_home_host_attach(*host, page, &projection)) return;
        orb_home_host_enter(*host, fresh);
    }
    if (*scenes) orb_app_home_show_scenes(orb_app_host_current(*host));
    *scenes = false;
}

bool orb_home_host_request_app(orb_app_host_t *host, const char *app)
{
    (void)host; /* Games share the ordinary allocation-pressure eviction path. */
    return orb_shell_app_request(app);
}

bool orb_home_host_twist(orb_app_host_t *host, int detents, bool *changed)
{
    return !orb_home_host_retained(host) && orb_app_host_twist(host, detents, changed);
}


bool orb_home_host_prewarm_eligible(void)
{
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input))
        if (lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED) return false;
    orb_shell_app_state_t app; orb_shell_apps_snapshot(&app);
    if (app.pending || (app.active[0] && strcmp(app.active, "time"))) return false;
    orb_memory_stats_t games; orb_memory_get(ORB_MEMORY_GAMES, &games);
    if (games.used) return false;
#ifdef ESP_PLATFORM
    /* Warming cannot evict another owner just to rebuild an optional tree. */
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < orb_memory_cache_margin() + 192 * 1024) return false;
#endif
    return true;
}

static void prewarm_admit(orb_app_host_t **host, lv_obj_t *parking,
    const orb_home_host_shell_t *shell, const orb_app_home_model_t *model, bool *warming)
{
    if (lv_display_get_inactive_time(lv_obj_get_display(parking)) < 1000 || !orb_home_host_prewarm_eligible()) {
        if (*warming) orb_home_host_return(*host);
        *warming = false; return;
    }
    if (!*warming) {
        if (orb_home_host_retained(*host) && !orb_app_home_build_pending(orb_app_host_current(*host))) return;
        if (!*host) *host = orb_home_host_create(false, shell);
        lv_obj_t *root = orb_home_host_borrow(*host, parking, model, true);
        if (!root) return;
        *warming = true;
        orb_home_host_hold(*host, true);
        return; /* Framework attachment is itself one slice. */
    }
    ORB_ADMISSION_SLICE(*host, ORB_SHELL_HOME, 0, true, "Home", "home.prewarm");
    lv_obj_t *root = orb_screen_root(orb_app_host_current(*host));
    /* Construction scrolls are local to the parked tree. Bubbling them into
     * the live screen starts its default scrolling style transition after
     * the invalidation guard has ended, dirtying the held Face. */
    bool bubble = lv_obj_is_event_bubble(root);
    lv_obj_set_event_bubble(root, false);
    lv_obj_set_hidden(root, false);
    bool ready = orb_home_host_prepare_step(*host);
    lv_obj_set_hidden(root, true);
    lv_obj_set_event_bubble(root, bubble);
    if (ready) { orb_home_host_return(*host); *warming = false; }
}

void orb_home_host_prewarm(orb_app_host_t **host, lv_obj_t *parking,
    const orb_home_host_shell_t *shell, const orb_app_home_model_t *model, bool *warming)
{
    /* A speculative tree cannot dirty Face. Source capture has its own
     * nested invalidation guard; both guards balance on every early return. */
    lv_display_t *display = lv_obj_get_display(parking);
    lv_display_enable_invalidation(display, false);
    orb_build_slice_begin();
    prewarm_admit(host, parking, shell, model, warming);
    orb_build_end();
    lv_display_enable_invalidation(display, true);
}

bool orb_home_host_cancel_capture(orb_app_host_t *host)
{
    retained_home_t *home = find(host);
    if (!home) return false;
    bool pending = home->local_capture || home->local_result;
    orb_neighbour_capture_destroy(home->local_capture); home->local_capture = NULL;
    home->local_result = 0;
    return pending;
}

int orb_home_host_capture_return(orb_app_host_t *host, lv_obj_t *page, orb_nav_compositor_t *compositor,
    const lv_area_t *token, bool reverse, uint64_t revision, const orb_home_host_shell_t *shell)
{
    retained_home_t *home = find(host);
    size_t bytes;
    const orb_app_home_model_t *model = orb_app_host_model(host, &bytes);
    if (!home || !model || !model->deferred || !reverse || orb_app_home_can_back(orb_app_host_current(host))) return -1;
    if (home->local_result) { int result = home->local_result; home->local_result = 0; return result; }
    if (home->local_capture) return 0;
    home->local_shell = *shell; home->local_token = *token; home->local_reverse = reverse;
    home->local_capture = orb_neighbour_capture_begin(page, NULL, compositor, 1, revision);
    if (!home->local_capture) return 2;
    home->admission = true; home->sources_ready = false;
    orb_round_list_admit_begin(home->root); lv_obj_raster_admit_begin(home->root);
    if (home->admit) lv_timer_resume(home->admit);
    return 0;
}

bool orb_home_host_build_ready(orb_app_host_t *host)
{
    if (!orb_app_home_build_pending(orb_app_host_current(host))) return true;
    (void)orb_home_host_prepare_step(host);
    return false;
}

bool orb_home_host_render_band(orb_nav_compositor_t *compositor, unsigned target, bool fade,
    int x, int y, int width, int height, void *pixels, size_t stride, bool swapped)
{
    if (!fade) return orb_nav_compositor_render_band(compositor, x, y, width, height, pixels, stride, swapped);
    if (!pixels || x < 0 || y < 0 || x >= 466 || y >= 466 || width <= 0 || height <= 0 ||
        (size_t)width > stride / 2) return false;
    width = LV_MIN(width, 466 - x); height = LV_MIN(height, 466 - y);
    const uint16_t *source = orb_nav_compositor_pixels(compositor, 0), *destination = orb_nav_compositor_pixels(compositor, target);
    if (!source || !destination) return false;
    /* HIG §6: both real planes remain legible through the RM cross-fade.
     * The shared compositor's fade-through-black would reintroduce an empty
     * Home frame even after its rows were completely prepared. */
    unsigned alpha = LV_CLAMP(0, (int)(orb_nav_compositor_progress(compositor) * 255 + .5f), 255);
    for (int row = 0; row < height; row++) {
        uint8_t *out = (uint8_t *)pixels + row * stride;
        for (int col = 0; col < width; col++) {
            unsigned a = source[(y + row) * 466 + x + col], b = destination[(y + row) * 466 + x + col];
            unsigned r = (((a >> 11) * (255 - alpha) + (b >> 11) * alpha + 127) / 255);
            unsigned g = ((((a >> 5) & 63) * (255 - alpha) + ((b >> 5) & 63) * alpha + 127) / 255);
            unsigned blue = (((a & 31) * (255 - alpha) + (b & 31) * alpha + 127) / 255);
            uint16_t value = (r << 11) | (g << 5) | blue;
            out[col * 2 + (swapped ? 1 : 0)] = value & 255;
            out[col * 2 + (swapped ? 0 : 1)] = value >> 8;
        }
    }
    return true;
}

bool orb_home_host_needs_build(orb_app_host_t *host, bool fresh)
{
    orb_screen_instance_t *screen = orb_app_host_current(host);
    return !screen || orb_app_home_build_pending(screen) || (fresh && orb_app_home_can_back(screen));
}

bool orb_home_host_prewarm_schedule(orb_app_host_t *host, lv_timer_t *timer,
    lv_display_t *display, bool warming, bool allowed)
{
    if (!allowed || !orb_home_host_prewarm_eligible() ||
        (!warming && !orb_home_host_needs_build(host, false))) return false;
    if (!lv_timer_get_paused(timer)) return true;
    unsigned idle = lv_display_get_inactive_time(display);
    lv_timer_set_period(timer, idle < 1000 ? 1000 - idle : 1);
    lv_timer_reset(timer); lv_timer_resume(timer);
    return true;
}

bool orb_home_host_present_step(orb_app_host_t *host, lv_obj_t *page,
    lv_obj_t **content, lv_obj_t **preview, lv_obj_t **disc, lv_obj_t **heading, orb_nav_compositor_t *compositor)
{
    orb_build_slice_begin();
    bool ready = present_step(host, page, content, preview, disc, heading, compositor);
    orb_home_work_end();
    return ready;
}
