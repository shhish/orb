#include "orb_home_profile.h"
#if defined(CONFIG_ORB_HOME_PROFILE) && CONFIG_ORB_HOME_PROFILE
#include <inttypes.h>
#include <string.h>
#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#else
#include <stdio.h>
#include <time.h>
#endif

/* Only the UI thread enters attach or creates its objects. Nesting is scoped
 * on that thread; quiet slices after attach never log or change its receipt. */
static orb_home_profile_attach_t *s_current;
static orb_home_profile_report_t s_last;

static uint64_t clock_us(void)
{
#ifdef ESP_PLATFORM
    return (uint64_t)esp_timer_get_time();
#else
    struct timespec now; clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000000 + now.tv_nsec / 1000;
#endif
}

static void object_created(lv_event_t *event)
{
    /* CHILD_CREATED always bubbles, even for non-bubbling passive labels.
     * Counting at the screen includes short-lived fitter/source objects. */
    orb_home_profile_attach_t *attach = lv_event_get_user_data(event);
    /* Construction supplies the new child. Reparenting publishes the same
     * event with NULL; it must not look like a retained-entry allocation. */
    if (lv_event_get_param(event)) attach->report.objects++;
}

void orb_home_profile_begin(orb_home_profile_attach_t *attach, lv_obj_t *page)
{
    uint64_t now = clock_us();
    memset(attach, 0, sizeof(*attach));
    attach->previous = s_current; attach->started = attach->changed = now;
    attach->stage = ORB_HOME_PROF_OTHER;
    s_current = attach;
#ifdef ESP_PLATFORM
    attach->psram_before = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#endif
    if (page) {
        attach->screen = lv_obj_get_screen(page);
        lv_obj_add_event_cb(attach->screen, object_created, LV_EVENT_CHILD_CREATED, attach);
    }
}

static void charge(orb_home_profile_attach_t *attach, uint64_t now)
{
    attach->report.exclusive[attach->stage] += now - attach->changed;
    attach->changed = now;
}

orb_home_profile_scope_t orb_home_profile_enter(orb_home_profile_stage_t stage)
{
    orb_home_profile_scope_t scope = {.attach = s_current, .stage = stage};
    if (s_current) {
        scope.started = clock_us(); charge(s_current, scope.started);
        scope.previous = s_current->stage; s_current->stage = stage;
    }
    return scope;
}

void orb_home_profile_leave(orb_home_profile_scope_t *scope)
{
    if (!scope->attach) return;
    uint64_t now = clock_us();
    charge(scope->attach, now);
    scope->attach->report.inclusive[scope->stage] += now - scope->started;
    scope->attach->stage = scope->previous;
}

void orb_home_profile_row_built(void)
{
    if (s_current) s_current->report.rows++;
}

void orb_home_profile_layout(lv_obj_t *object)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_LAYOUT);
    lv_obj_update_layout(object);
}

const orb_home_profile_report_t *orb_home_profile_last(void) { return &s_last; }

void orb_home_profile_end(orb_home_profile_attach_t *attach)
{
    if (attach->screen)
        lv_obj_remove_event_cb_with_user_data(attach->screen, object_created, attach);
#ifdef ESP_PLATFORM
    attach->report.psram_sampled = true;
    attach->report.psram_delta_bytes = (int64_t)attach->psram_before -
        (int64_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
#endif
    uint64_t now = clock_us(); charge(attach, now);
    attach->report.total_us = now - attach->started;
    s_last = attach->report; s_current = attach->previous;
    const uint64_t *us = attach->report.exclusive, *all = attach->report.inclusive;
#ifdef ESP_PLATFORM
#define HOME_PROFILE_LOG(...) ESP_LOGI("home_prof", __VA_ARGS__)
#else
#define HOME_PROFILE_LOG(...) do { printf("I home_prof "); printf(__VA_ARGS__); putchar('\n'); } while (0)
#endif
    /* Exclusive fields sum exactly to total_us. Logging itself is excluded. */
    HOME_PROFILE_LOG("total_us=%" PRIu64 " view_us=%" PRIu64 " scene_us=%" PRIu64
        " header_us=%" PRIu64 " list_us=%" PRIu64 " geometry_us=%" PRIu64
        " row_us=%" PRIu64 " text_us=%" PRIu64 " disc_us=%" PRIu64
        " finish_us=%" PRIu64 " layout_us=%" PRIu64 " glass_us=%" PRIu64
        " source_us=%" PRIu64 " unaccounted_us=%" PRIu64 " view_incl_us=%" PRIu64
        " row_incl_us=%" PRIu64 " geometry_incl_us=%" PRIu64 " finish_incl_us=%" PRIu64 " rows=%u objects=%u psram_delta_bytes=%" PRIi64 " psram_sampled=%u retained=%u",
        attach->report.total_us, us[ORB_HOME_PROF_VIEW], us[ORB_HOME_PROF_SCENE],
        us[ORB_HOME_PROF_HEADER], us[ORB_HOME_PROF_LIST], us[ORB_HOME_PROF_GEOMETRY],
        us[ORB_HOME_PROF_ROW], us[ORB_HOME_PROF_TEXT], us[ORB_HOME_PROF_DISC],
        us[ORB_HOME_PROF_FINISH], us[ORB_HOME_PROF_LAYOUT], us[ORB_HOME_PROF_GLASS],
        us[ORB_HOME_PROF_SOURCE], us[ORB_HOME_PROF_OTHER],
        all[ORB_HOME_PROF_VIEW], all[ORB_HOME_PROF_ROW],
        all[ORB_HOME_PROF_GEOMETRY], all[ORB_HOME_PROF_FINISH], attach->report.rows, attach->report.objects,
        attach->report.psram_delta_bytes, (unsigned)attach->report.psram_sampled, (unsigned)attach->report.retained);
}
#endif
