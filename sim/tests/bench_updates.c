/* Production workspace update stream; wall clock excludes raster/flush work. */
#ifndef ORB_B3_WORKSPACE_SOURCE
#define ORB_B3_WORKSPACE_SOURCE "../../firmware/components/orb_shell/orb_workspace.c"
#endif
#include ORB_B3_WORKSPACE_SOURCE
#include "sim_display.h"
#include <assert.h>
#include <time.h>

static uint32_t s_now;
static unsigned s_rebuilds;
static uint32_t tick(void) { return s_now; }
static double wall_us(void)
{
    struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e6 + t.tv_nsec / 1e3;
}
static void deleted_page(lv_event_t *event) { (void)event; s_rebuilds++; }
static double drain(orb_workspace_t *w)
{
    double worst = 0;
    for (unsigned n = 0; n < 20 && (w->render_pending || w->render_retry || w->render_started
#ifndef ORB_B3_BASELINE
        || w->values_pending || w->values_queued
#endif
        ); n++) {
        bool pending = w->render_pending;
        lv_async_call_cancel(render_async, w);
#ifndef ORB_B3_BASELINE
        lv_async_call_cancel(values_async, w);
#endif
        double start = wall_us();
#ifndef ORB_B3_BASELINE
        if (w->values_queued && !pending) values_async(w);
        else
#endif
        if (pending) render_async(w); else admit_tick(w->admit_timer);
        worst = fmax(worst, wall_us() - start);
    }
    return worst;
}
int main(int argc, char **argv)
{
    bool mixed = argc == 2 && !strcmp(argv[1], "--mixed");
    lv_init(); lv_tick_set_cb(tick);
    lv_display_t *display = sim_display_create();
    orb_ui_init(NULL); orb_apps_init(ORB_APP_NEEDS_IMU); orb_model_init(); orb_home_init();
    orb_model_load_demo(); orb_home_load_demo(); orb_model_set_connection(true, true);
    orb_workspace_t *w = orb_workspace_create(lv_screen_active(), NULL, NULL, NULL);
    orb_shell_snapshot_t status = {.net = ORB_SHELL_NET_CONNECTED, .link = ORB_SHELL_LINK_ONLINE,
        .brightness = 70, .battery_pct = 80};
    snprintf(status.clock_time, sizeof(status.clock_time), "10:09");
    orb_workspace_update(w, &status); drain(w);
    static const struct { const char *name; orb_shell_surface_t surface; unsigned page; } cases[] = {
        {"Agents", ORB_SHELL_AGENTS, 0}, {"Session", ORB_SHELL_SESSION, 0},
        {"Dot", ORB_SHELL_DOT, 0}, {"Sessions", ORB_SHELL_SESSIONS, 0},
        {"Usage", ORB_SHELL_USAGE, 0}, {"Stack", ORB_SHELL_STACK, 0},
        {"Home", ORB_SHELL_HOME, 0}, {"Settings", ORB_SHELL_SETTINGS, 0},
        {"About", ORB_SHELL_ABOUT, 0}, {"Battery", ORB_SHELL_BATTERY, 0},
        {"Display", ORB_SHELL_DISPLAY, 0}, {"Sound", ORB_SHELL_SOUND, 0},
        {"Accessibility", ORB_SHELL_ACCESSIBILITY, 0}, {"Sources", ORB_SHELL_SESSION_SETTINGS, 0},
        {"Units", ORB_SHELL_UNITS, 0}, {"Temperature", ORB_SHELL_TEMPERATURE, 0},
        {"Control", ORB_SHELL_CONTROL_CENTER, 0}, {"ControlHome", ORB_SHELL_CONTROL_CENTER, 1},
        {"Updates", ORB_SHELL_UPDATES, 0},
    };
    for (unsigned c = 0; c < sizeof(cases) / sizeof(*cases); c++) {
        w->surface = cases[c].surface; w->page_index = cases[c].page;
        snprintf(w->session, sizeof(w->session), "%s", w->model->sessions[0].id);
        w->navigation_pending = true; render(w); drain(w);
        unsigned rebuilds = 0, retained = 0; double worst = 0;
        for (unsigned frame = 0; frame < 120; frame++) {
            s_now += 500;
            lv_obj_t *page = w->page;
            s_rebuilds = 0;
            lv_obj_add_event_cb(page, deleted_page, LV_EVENT_DELETE, NULL);
            double start = wall_us();
            orb_session_t session = w->model->sessions[0];
            snprintf(session.reason, sizeof(session.reason), "Testing change %u", frame);
            orb_model_upsert_session(&session);
            orb_agent_stream_t stream = {.seq = c * 120 + frame + 1, .at = s_now,
                .state = ORB_SESSION_BUSY, .steps_count = 1};
            snprintf(stream.steps[0].id, sizeof(stream.steps[0].id), "test");
            snprintf(stream.steps[0].label, sizeof(stream.steps[0].label), "Checking change %u", frame);
            stream.steps[0].state = ORB_STEP_RUNNING;
            snprintf(stream.assistant.id, sizeof(stream.assistant.id), "reply");
            snprintf(stream.session, sizeof(stream.session), "%s", session.id);
            snprintf(stream.assistant.text, sizeof(stream.assistant.text), "Progress %u", frame);
            assert(orb_model_apply_stream(&stream));
            snprintf(stream.session, sizeof(stream.session), "dot");
            (void)orb_model_apply_stream(&stream);
            if (!(frame % 4) && w->home->accessory_count) {
                orb_home_state_t patch = {.present = ORB_HOME_BRIGHTNESS, .brightness = (float)(frame % 100)};
                (void)orb_home_update(w->home->accessories[0].id, &patch, false, true, s_now);
            }
            if (mixed && frame % 30 == 10) {
                orb_card_t card = {.kind = ORB_CARD_MESSAGE, .priority = ORB_PRIORITY_NORMAL};
                snprintf(card.id, sizeof(card.id), "bench-arrival");
                snprintf(card.title, sizeof(card.title), "Build complete");
                snprintf(card.body, sizeof(card.body), "Change %u passed", frame);
                assert(orb_model_upsert_card(&card));
            }
            if (mixed && frame % 30 == 25) (void)orb_model_cancel_card("bench-arrival");
            orb_usage_snapshot_t usage = w->model->usage;
            if (usage.count) usage.windows[0].used_percent = 20 + frame % 60;
            orb_model_set_usage(&usage);
            if (!(frame % 2)) {
                status.battery_pct = 80 + frame % 3;
                status.battery_detail.present = true; status.battery_detail.battery_pct = status.battery_pct;
                status.battery_detail.temperature_valid = true; status.battery_detail.temperature_c = 25 + frame % 2;
                status.rssi = -50 - (int)(frame % 7);
                status.net = frame % 20 == 0 ? ORB_SHELL_NET_FAILED : ORB_SHELL_NET_CONNECTED;
                status.link = frame % 16 == 0 ? ORB_SHELL_LINK_OFFLINE : ORB_SHELL_LINK_ONLINE;
                orb_workspace_update(w, &status);
            }
            orb_workspace_poll(w);
            worst = fmax(worst, wall_us() - start);
            worst = fmax(worst, drain(w));
            if (s_rebuilds) rebuilds += s_rebuilds;
            else { retained++; lv_obj_remove_event_cb(page, deleted_page); }
        }
        printf("%s stream=%s rebuilds_per_min=%u retained_passes=%u worst_callback_us=%.0f\n",
            cases[c].name, mixed ? "mixed" : "values", rebuilds, retained, worst);
    }
    orb_workspace_destroy(w); lv_display_delete(display); lv_deinit();
    return 0;
}
