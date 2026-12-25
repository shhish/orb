#include "orb_time_view_internal.h"

static void build_step(orb_time_view_t *v)
{
    tv_build_content(v);
    if (v->build_plan->yielded) return;
    ORB_BUILD_PART(v->build_plan) {
        if (v->contrast) tv_contrast_apply(v->content);
    }
    ORB_BUILD_PART(v->build_plan) {
        lv_obj_set_event_bubble(v->content, true);
        lv_obj_set_hidden(v->content, false);
        if (v->build_source) lv_obj_delete(v->build_source);
        v->build_source = NULL;
        if (v->build_peer_source) tv_peer_delete(v);
        v->build_peer_source = false;
        v->build_pending = false;
        v->arrival = false;
        if (v->build_timer) lv_timer_pause(v->build_timer);
    }
}

static void build_tick(lv_timer_t *timer)
{
    orb_time_view_t *v = lv_timer_get_user_data(timer);
    orb_build_slice_begin();
    orb_build_plan_begin(&v->admission);
    v->build_plan = &v->admission;
    build_step(v);
    v->build_plan = NULL;
    orb_build_end();
}

void tv_build(orb_time_view_t *v)
{
    if (!v->budgeted) {
        tv_build_content(v);
        if (v->contrast) tv_contrast_apply(v->content);
        return;
    }
    /* A local structural request keeps its complete old content. The same
     * recipe serves framework admission, sheets, alerts and context restore. */
    if (!v->build_pending) v->build_source = v->content;
    /* The service can change reminder membership between timer callbacks.
     * Capture it once with the model whose row count enumerates this recipe. */
    v->build_reminder_count = 0;
    for (unsigned i = 0; i < v->model.reminder_count && i < ORB_TIME_REMINDERS_MAX; i++) {
        if (!orb_time_reminder_get(i, &v->build_reminders[i])) break;
        v->build_reminder_count++;
    }
    v->model.reminder_count = v->build_reminder_count;
    v->build_pending = true;
    v->admission = (orb_build_plan_t){0};
    if (!v->build_timer) v->build_timer = lv_timer_create(build_tick, 1, v);
    if (v->build_timer) { lv_timer_reset(v->build_timer); lv_timer_resume(v->build_timer); }
}

bool orb_time_view_build_pending(const orb_time_view_t *v)
{
    return v && (v->build_pending || (v->peer && v->peer->build_pending));
}

void tv_admission_cancel(orb_time_view_t *v)
{
    if (v->build_timer) lv_timer_delete(v->build_timer);
    v->build_timer = NULL;
}

bool tv_reminder_get(const orb_time_view_t *v, unsigned index, orb_reminder_t *out)
{
    if (!v->build_pending) return orb_time_reminder_get(index, out);
    if (index >= v->build_reminder_count) return false;
    *out = v->build_reminders[index];
    return true;
}
