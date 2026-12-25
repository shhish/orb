#include "orb_app_host_private.h"
#include "orb_build.h"

static void page_deleted(lv_event_t *event)
{
    orb_app_host_t *host = lv_event_get_user_data(event);
    host->admit_page = NULL;
    if (host->admit_timer) lv_timer_pause(host->admit_timer);
}

static void admit(lv_timer_t *timer)
{
    orb_app_host_t *host = lv_timer_get_user_data(timer);
    orb_build_slice_begin();
    bool ready = orb_app_host_attach(host, host->admit_page);
    if (ready) {
        lv_obj_set_hidden(host->admit_page, false);
        lv_timer_pause(timer);
    } else if (!orb_build_deferred()) {
        host->admit_failed = true;
        lv_timer_pause(timer);
    }
    orb_build_end();
}

bool orb_app_host_attach_async(orb_app_host_t *host, lv_obj_t *parent)
{
    if (!host || !parent || host->admit_page) return false;
    host->admit_page = lv_obj_create(parent);
    if (!host->admit_page) return false;
    lv_obj_set_hidden(host->admit_page, true);
    lv_obj_remove_style_all(host->admit_page);
    lv_obj_set_size(host->admit_page, 466, 466);
    lv_obj_set_scrollable(host->admit_page, false);
    lv_obj_set_style_bg_color(host->admit_page, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(host->admit_page, LV_OPA_COVER, 0);
    lv_obj_add_event_cb(host->admit_page, page_deleted, LV_EVENT_DELETE, host);
    host->admit_timer = lv_timer_create(admit, 1, host);
    if (host->admit_timer) return true;
    orb_app_host_admission_cancel(host);
    return false;
}

bool orb_app_host_admission_failed(const orb_app_host_t *host)
{
    return host && host->admit_failed;
}

void orb_app_host_admission_cancel(orb_app_host_t *host)
{
    if (host->admit_timer) lv_timer_delete(host->admit_timer);
    host->admit_timer = NULL;
    if (host->admit_page) lv_obj_delete(host->admit_page);
    host->admit_page = NULL;
}

void orb_app_host_foreground(orb_app_host_t *host)
{
    orb_screen_instance_t *current = orb_app_host_current(host);
    if (current) lv_obj_move_foreground(host->admit_page ? host->admit_page : orb_screen_root(current));
}
