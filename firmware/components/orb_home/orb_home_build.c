/* Budgeted landing admission owns no independent model or renderer. */
#include "orb_home_profile.h"
#include "orb_home_view_private.h"
#include "orb_admission_profile.h"
#include "orb_home_work.h"
#include "orb_fonts.h"
#include "orb_build.h"
#include "src/misc/lv_timer_private.h"
#ifdef ESP_PLATFORM
#include "orb_display.h"
#endif

static void build_tick(lv_timer_t *timer)
{
    orb_home_view_t *v = lv_timer_get_user_data(timer);
    if (orb_home_view_build_step(v)) lv_timer_pause(timer);
}

void orb_home_view_build_begin(orb_home_view_t *v)
{
    if (v->build_phase) return;
    orb_home_motion_cancel(v);
    orb_home_ui_save_scroll(v);
    if (v->detail) { orb_home_detail_destroy(v->detail); v->detail = NULL; }
    v->build_previous = v->current.page;
    v->current = (home_page_t){.surface = ORB_HOME_ROOMS};
    v->lazy_pending = false;
    v->build_phase = 1; v->build_fonts = orb_fonts_revision();
    v->render_pending = true;
    if (!v->build_timer) v->build_timer = lv_timer_create(build_tick, 1, v);
    if (v->build_timer) lv_timer_resume(v->build_timer);
}

bool orb_home_view_build_pending(const orb_home_view_t *v)
{ return v && v->build_phase; }

static bool build_one(orb_home_view_t *v)
{
    ORB_HOME_PROFILE_ATTACH(v->root);
    static const char *const units[] = {"none", "home.page", "home.header", "home.list", "home.geometry",
        "home.pose", "home.row", "home.title", "home.live", "home.lazy", "home.finish", "home.source",
        "home.navigation", "home.commit"};
    ORB_ADMISSION_UNIT(18, units[v->build_phase]);
    (void)units;
    v->rebuilding = true;
    if (v->current.page) lv_obj_set_hidden(v->current.page, false);
    if (v->build_phase == 1) {
        v->current.page = lv_obj_create(v->root);
        lv_obj_remove_style_all(v->current.page);
        lv_obj_set_scrollable(v->current.page, false); lv_obj_set_clickable(v->current.page, false);
        lv_obj_set_event_bubble(v->current.page, true);
        lv_obj_set_size(v->current.page, ORB_SCREEN_D, ORB_SCREEN_D);
        lv_obj_set_style_opa_layered(v->current.page, LV_OPA_TRANSP, 0);
        v->build_phase++;
    } else if (v->build_phase == 2) {
        orb_home_ui_header(v, "Home");
        v->build_phase++;
    } else if (v->build_phase < 12) {
        (void)orb_home_rooms_step(v);
    } else if (v->build_phase == 12) {
        orb_home_ui_navigation(v);
        v->build_phase++;
    } else {
        if (v->build_previous) lv_obj_delete(v->build_previous);
        v->build_previous = NULL;
        lv_obj_remove_local_style_prop(v->current.page, LV_STYLE_OPA_LAYERED, 0);
        v->build_phase = 0;
        v->render_pending = false;
        v->wait.kind = 0;
        if (v->build_timer) lv_timer_pause(v->build_timer);
        if (v->transition_pending && v->transition) {
            v->transition_pending = false;
            v->transition(v->transition_ctx, &v->transition_token, v->transition_reverse, false);
        }
        orb_admission_profile_finish(v, "ready");
    }
    /* Only the objects changed by this operation are dirty. In particular we
     * never leave all labels dirty for an 83 ms end-of-tree layout pass. */
    if (v->current.page) orb_home_profile_layout(v->current.page);

    v->rebuilding = false;
    return !v->build_phase;
}

static int64_t build_now(void) { return orb_build_now(); }
void orb_home_work_begin(void) { orb_build_begin(); }
void orb_home_work_end(void) { orb_build_end(); }
bool orb_home_work_more(unsigned reserve_us, unsigned units)
{
#ifdef ESP_PLATFORM
    bool pressed = false;
    for (lv_indev_t *input = lv_indev_get_next(NULL); input; input = lv_indev_get_next(input))
        pressed |= lv_indev_get_state(input) == LV_INDEV_STATE_PRESSED;
    if ((orb_display_touch_pressed() && !pressed) || orb_display_refresh_pending()) return false;
#endif
    return orb_build_more(reserve_us, units);
}
void orb_home_work_charge(unsigned units) { orb_build_charge(units); }

void orb_home_view_build_revise(orb_home_view_t *v)
{
    if (v->build_phase && v->build_fonts != orb_fonts_revision()) {
        orb_home_view_build_cancel(v);
        orb_home_view_build_begin(v);
    }
}

bool orb_home_view_build_step(orb_home_view_t *v)
{
    if (!v || !v->build_phase) return true;
    orb_home_view_build_revise(v);
    orb_build_slice_begin();
    /* Reserve the next indivisible kit operation before starting it. Small
     * operations yield independently; every source is another bounded operation.
     * Weighted work bounds the host, where wall time cannot model the panel. */
    static const unsigned work[] = {0, 2, 10, 1, 2, 1, 10, 3, 6, 1, 3, 6, 1, 1};
    static const unsigned reserve_us[] = {0, 3000, 15000, 18000, 9000, 6000, 18000, 3000, 6000, 1000, 9000, 12000, 3000, 1000};
    ORB_ADMISSION_SLICE(v, 18, 0, true, "Home", "home.build");
    static unsigned measured[14];
    v->build_slice_units = 0;
    while (v->build_phase) {
        unsigned phase = v->build_phase, cost = work[phase];
        unsigned reserve = LV_MAX(reserve_us[phase], LV_MIN(measured[phase], 20000));
        if (!orb_home_work_more(reserve, cost)) break;
        int64_t at = build_now();
        v->build_slice_units += cost; orb_home_work_charge(cost);
        orb_build_reserve(reserve_us[phase]);
        bool ready = build_one(v);
        if (phase == 4 || phase == 5 || phase == 10) orb_build_cost(ORB_BUILD_LAYOUT);
        if (phase == 9 || phase == 13) orb_build_cost(ORB_BUILD_BOOKKEEP);
        measured[phase] = LV_MAX(measured[phase], (unsigned)(build_now() - at) * 5 / 4 + 500);
        if (ready) break;
    }
    if (v->build_phase && v->current.page) lv_obj_set_hidden(v->current.page, true);
    orb_home_work_end();
    return !v->build_phase;
}

void orb_home_view_admitted(orb_home_view_t *v)
{ orb_home_rooms_admitted(v); }

void orb_home_view_build_cancel(orb_home_view_t *v)
{
    if (!v || !v->build_phase) return;
    if (v->build_timer) lv_timer_pause(v->build_timer);
    orb_home_motion_cancel(v);
    if (v->current.page) lv_obj_delete(v->current.page);
    v->current = (home_page_t){.surface = v->current.surface, .offset = v->current.offset,
        .page = v->build_previous};
    v->build_previous = NULL;
    v->build_phase = 0; v->build_measure = NULL;
    v->lazy_pending = v->render_pending = false;
    orb_admission_profile_finish(v, "cancelled");
}
