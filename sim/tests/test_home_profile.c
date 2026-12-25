#include "home_scale_fixture.h"
#include "orb_home_host.h"
#include "orb_shell.h"
#include "orb_home_profile.h"
#include "orb_home_view_private.h"
#include "orb_model.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>

static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static void accounted(const orb_home_profile_report_t *report)
{
    uint64_t sum = 0;
    for (unsigned i = 0; i < ORB_HOME_PROF_COUNT; i++) sum += report->exclusive[i];
    assert(sum == report->total_us);
}
static void transient_objects(lv_obj_t *page)
{
    ORB_HOME_PROFILE_ATTACH(page);
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_SCENE);
    lv_obj_t *temporary = lv_obj_create(page);
    lv_label_create(temporary);
    lv_obj_delete(temporary);
    lv_obj_t *survivor = lv_obj_create(page);
    lv_obj_delete(survivor);
}
int main(void)
{
    lv_init(); lv_tick_set_cb(tick); lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_model_init(); orb_model_load_demo(); orb_home_init();
    home_scale_publish();
    lv_obj_t *page = lv_screen_active();
    transient_objects(page);
    orb_home_profile_report_t report = *orb_home_profile_last(); accounted(&report);
    assert(report.objects == 3 && report.rows == 0);
    orb_app_host_t *host = orb_home_host_create(false, NULL); assert(host);
    orb_app_home_model_t model = {.hour = 19, .system_navigation = true};
    for (unsigned run = 0; run < 2; run++) {
        assert(orb_home_host_attach(host, page, &model));
        report = *orb_home_profile_last(); accounted(&report);
        assert(report.rows == 5 && report.objects > 60);
        assert(report.inclusive[ORB_HOME_PROF_VIEW] && report.inclusive[ORB_HOME_PROF_ROW]);
        /* Quiet frames must not print another attach line or mutate receipt. */
        for (unsigned frame = 0; frame < 80; frame++) { s_now += 16; lv_timer_handler(); }
        const orb_home_profile_report_t *last = orb_home_profile_last();
        assert(last->total_us == report.total_us && last->objects == report.objects);
    }
    orb_home_host_retain(host, page, page, ORB_SHELL_FACE);
    assert(orb_home_host_retained(host));
    lv_obj_t *destination = lv_obj_create(page);
    lv_obj_set_size(destination, 466, 466);
    assert(orb_home_host_attach(host, destination, &model));
    report = *orb_home_profile_last(); accounted(&report);
    assert(report.retained && report.rows == 0 && report.objects == 0);
    assert(!orb_home_host_attach(host, page, NULL));
    report = *orb_home_profile_last(); accounted(&report);
    assert(report.rows == 0 && report.objects == 0);
    orb_app_host_destroy(host);
    lv_display_delete(display); lv_deinit();
    puts("Home profiling: exact partition, transient objects, success/early-return and quiet isolation passed");
    return 0;
}
