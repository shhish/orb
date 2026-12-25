/* Candidates enumerate one immutable projection. Changes are injected at exact
 * resume boundaries so these races do not depend on host scheduling. */
#include "orb_screen_build.h"
#include "orb_page.h"
#include "orb_app_agents.h"
#include "orb_agents_host.h"
#include "orb_app_voice.h"
#include "orb_notifications_view.h"
#include "orb_voice_host.h"
#include "orb_settings_host.h"
#include "orb_app_settings.h"
#include "orb_app_settings_root.h"
#include "orb_app_settings_display.h"
#include "orb_app_settings_accessibility.h"
#include "orb_app_settings_sound.h"
#include "orb_app_settings_sources.h"
#include "orb_app_settings_units.h"
#include "orb_app_settings_battery.h"
#include "orb_icons.h"
#include "orb_kit.h"
#include "orb_ui.h"
#include "orb_time.h"
#include "orb_time_view.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ORB_EPOCH_LEGACY_GOVERNOR
static uint64_t orb_build_cost_total(void) { return 0; }
#endif
static uint32_t s_now = 1000;
static uint32_t tick(void) { return s_now; }
static orb_model_snapshot_t *s_model;
static orb_idle_page_t s_idle;
static orb_voice_flow_t *s_flow;
static orb_screen_model_t s_view;
static bool s_fail;
static unsigned s_max_objects, s_max_work, s_deleted;
static void deleted(lv_event_t *event) { (void)event; s_deleted++; }
static unsigned labels(lv_obj_t *root, const char *text)
{
    const char *rim = orb_kit_rim_text_get(root);
    unsigned count = (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), text)) ||
        (rim && !strcmp(rim, text));
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++) count += labels(lv_obj_get_child(root, i), text);
    return count;
}
static void check_work(unsigned before, uint64_t cost)
{
    unsigned objects = lv_obj_get_created_count() - before;
    unsigned work = objects * 3000 + (unsigned)(orb_build_cost_total() - cost);
    s_max_objects = LV_MAX(s_max_objects, objects); s_max_work = LV_MAX(s_max_work, work);
    assert(objects <= 8 && work <= 25000);
    s_now += 16;
}
static void finish(orb_screen_instance_t *screen)
{
    int result = 0;
    for (unsigned slice = 0; slice < 500 && !result; slice++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        orb_build_slice_begin(); result = orb_screen_build_resume(screen); orb_build_end();
        check_work(before, cost);
    }
    assert(result == 1 && !orb_screen_build_pending(screen) && !orb_screen_restore_pending(screen));
}
static bool project(void *context, orb_screen_id_t id, orb_screen_update_t *update)
{
    (void)context; (void)id;
    *update = (orb_screen_update_t){.model = &s_view, .revisions.settings = 1}; return true;
}
static bool accept(void *context, const orb_intent_t *intent) { (void)context; (void)intent; return true; }
static void direct(orb_screen_instance_t *screen, orb_screen_host_t *host,
    const orb_screen_descriptor_t *descriptor, const void *model, size_t size, unsigned page)
{
    s_view = (orb_screen_model_t){model, size};
    orb_screen_host_init(host, &(orb_screen_host_config_t){.project = project, .defer_rim = true});
    unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
    orb_build_slice_begin();
    assert(orb_screen_create(screen, host, descriptor, lv_screen_active(), &(orb_screen_args_t){.page = page}, false));
    orb_build_end(); check_work(before, cost);
}
static void restore_page(orb_screen_instance_t *screen, unsigned page)
{
    size_t size = orb_screen_descriptor(screen)->context_bytes;
    orb_screen_context_t *context = calloc(1, size); assert(context);
    assert(orb_screen_save(screen, context, size)); memcpy(context->payload, &page, sizeof(page));
    unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
    orb_build_slice_begin(); assert(orb_screen_restore(screen, context, size)); orb_build_end();
    check_work(before, cost); finish(screen); free(context);
}
static void settings_restores(void)
{
    orb_settings_root_model_t root = {.interactive = true};
    orb_settings_display_model_t display = {.brightness = 43, .interactive = true};
    orb_settings_accessibility_model_t access = {.interactive = true};
    orb_settings_about_model_t about = {.ready = true};
    orb_settings_sound_model_t sound = {.interactive = true};
    const struct { const orb_screen_descriptor_t *descriptor; const void *model; size_t size; unsigned pages; } cases[] = {
        {orb_app_settings_root_descriptor(), &root, sizeof(root), 1},
        {orb_app_settings_display_descriptor(), &display, sizeof(display), 2},
        {orb_app_settings_accessibility_descriptor(), &access, sizeof(access), 5},
        {orb_app_settings_about_descriptor(), &about, sizeof(about), 1},
        {orb_app_settings_sound_descriptor(), &sound, sizeof(sound), 5},
    };
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++) {
        orb_screen_instance_t screen = {0}; orb_screen_host_t host;
        direct(&screen, &host, cases[i].descriptor, cases[i].model, cases[i].size, 0); finish(&screen);
        orb_screen_visibility(&screen, ORB_VISIBILITY_COVERED);
        for (unsigned page = 1; page <= cases[i].pages; page++) { restore_page(&screen, page); restore_page(&screen, 0); }
        orb_screen_destroy(&screen);
    }
}
static void sources_feedback(void)
{
    orb_settings_sources_model_t model = {.sources = {true, true, true}, .known = true, .ready = true,
        .pending = true, .interactive = true, .hub_pref_operation = 1, .hub_pref_key = ORB_SETTING_SOURCE_CODEX};
    orb_screen_instance_t screen = {0}; orb_screen_host_t host;
    direct(&screen, &host, orb_app_settings_sources_descriptor(), &model, sizeof(model), 0); finish(&screen);
    assert(orb_app_settings_sources_changed(&screen) == 1);
    assert(labels(orb_screen_root(&screen), "Saving…") >= 1);
    lv_obj_t *list = orb_app_settings_sources_scroll(&screen);
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++)
        lv_obj_add_event_cb(lv_obj_get_child(list, i), deleted, LV_EVENT_DELETE, NULL);
    s_deleted = 0;
    model.idle_minutes = 10;
    assert(orb_screen_update(&screen, &(orb_screen_update_t){.model = &s_view, .revisions.settings = 2}));
    assert(!s_deleted); /* A value-only update must not replace a subtitle lane. */
    orb_screen_destroy(&screen);
}
static bool agent_project(void *context, orb_screen_id_t id, orb_app_agents_model_t *model)
{
    (void)context; (void)id;
    *model = (orb_app_agents_model_t){.model = s_model, .idle = &s_idle, .interactive = true}; return true;
}
static void idle_membership(void)
{
    s_idle = (orb_idle_page_t){.count = 2, .sessions = {
        {.id = "epoch-a", .title = "Epoch A", .agent = ORB_AGENT_CLAUDE},
        {.id = "epoch-b", .title = "Epoch B", .agent = ORB_AGENT_CODEX}}};
    orb_agents_host_t *host = orb_agents_host_create(false, &(orb_agents_host_config_t){.project = agent_project}); assert(host);
    lv_obj_t *page = lv_obj_create(lv_screen_active()); int result = 0;
    for (unsigned slice = 0; slice < 200 && !result; slice++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        orb_build_slice_begin(); result = orb_agents_host_admit(host, page, ORB_APP_AGENTS_IDLE, true); orb_build_end();
        check_work(before, cost);
        if (labels(page, "Epoch A")) s_idle.count = 0;
    }
    assert(result == 1 && labels(page, "Epoch A") == 1 && labels(page, "Epoch B") == 1);
    assert(orb_screen_page_viewport(orb_agents_host_current(host)));
    orb_agents_host_destroy(host); lv_obj_delete(page);
}
static bool voice_project(void *context, orb_screen_id_t id, orb_app_voice_model_t *model)
{
    (void)context; (void)id;
    if (s_fail) return false;
    *model = (orb_app_voice_model_t){.model = s_model, .flow = s_flow, .notice = "", .interactive = true, .touch_allowed = true}; return true;
}
static void voice_touch(void)
{
    s_model->voice.phase = ORB_VOICE_RECORDING; snprintf(s_model->voice.target, sizeof(s_model->voice.target), "dot");
    orb_voice_flow_touch(s_flow, true);
    orb_voice_host_t *host = orb_voice_host_create(false, &(orb_voice_host_config_t){.project = voice_project}); assert(host);
    lv_obj_t *page = lv_obj_create(lv_screen_active()); bool ready = false;
    for (unsigned slice = 0; slice < 200 && !ready; slice++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        orb_build_slice_begin(); ready = orb_voice_host_attach(host, page, ORB_APP_VOICE_SCREEN); orb_build_end();
        check_work(before, cost);
        orb_voice_flow_boot(s_flow);
    }
    assert(ready && labels(page, "Release to review") == 1 && labels(page, ORB_ICON_STOP) == 1);
    orb_voice_host_destroy(host); lv_obj_delete(page);
}
static void failed_resume(void)
{
    orb_voice_host_t *host = orb_voice_host_create(false, &(orb_voice_host_config_t){.project = voice_project}); assert(host);
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    assert(orb_voice_host_attach(host, page, ORB_APP_VOICE_SCREEN));
    orb_screen_instance_t *source = orb_voice_host_current(host);
    lv_obj_t *candidate = lv_obj_create(lv_screen_active());
    orb_build_slice_begin(); assert(!orb_voice_host_attach(host, candidate, ORB_APP_VOICE_SCREEN)); orb_build_end();
    assert(lv_obj_get_child_count(candidate));
    s_fail = true;
    orb_build_slice_begin(); assert(!orb_voice_host_attach(host, candidate, ORB_APP_VOICE_SCREEN)); orb_build_end();
    /* -1 is truthy: the existing !ready test reaches cancellation. */
    assert(!lv_obj_get_child_count(candidate) && orb_voice_host_current(host) == source && orb_screen_alive(source));
    s_fail = false;
    orb_build_slice_begin(); assert(!orb_voice_host_attach(host, candidate, ORB_APP_VOICE_SCREEN)); orb_build_end();
    assert(orb_voice_host_current(host) == source); /* Recovery starts a fresh recipe. */
    bool ready = false;
    for (unsigned i = 0; i < 200 && !ready; i++) {
        orb_build_slice_begin(); ready = orb_voice_host_attach(host, candidate, ORB_APP_VOICE_SCREEN); orb_build_end();
    }
    assert(ready && orb_voice_host_current(host) != source);
    orb_voice_host_destroy(host); lv_obj_delete(candidate); lv_obj_delete(page);
}
static void replace_model(void)
{
    orb_model_snapshot_t *previous = s_model;
    s_model = malloc(sizeof(*s_model)); assert(s_model);
    *s_model = *previous; s_model->revision++;
    free(previous);
}
static void model_generations(void)
{
    s_model->revision = 1; s_model->voice.phase = ORB_VOICE_CONFIRMING;
    snprintf(s_model->voice.text, sizeof(s_model->voice.text), "Original transcript");
    orb_voice_host_t *voice = orb_voice_host_create(false, &(orb_voice_host_config_t){.project = voice_project}); assert(voice);
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    orb_build_slice_begin(); assert(!orb_voice_host_attach(voice, page, ORB_APP_VOICE_SCREEN)); orb_build_end();
    replace_model(); snprintf(s_model->voice.text, sizeof(s_model->voice.text), "Latest transcript");
    orb_build_slice_begin(); assert(!orb_voice_host_attach(voice, page, ORB_APP_VOICE_SCREEN)); orb_build_end();
    assert(!lv_obj_get_child_count(page) && !orb_voice_host_current(voice));
    bool ready = false;
    for (unsigned i = 0; i < 200 && !ready; i++) {
        orb_build_slice_begin(); ready = orb_voice_host_attach(voice, page, ORB_APP_VOICE_SCREEN); orb_build_end();
    }
    assert(ready && labels(page, "Latest transcript") == 1);
    orb_voice_host_destroy(voice); lv_obj_delete(page);
    s_idle = (orb_idle_page_t){.count = 1, .sessions = {{.id = "epoch-a", .title = "Epoch A", .agent = ORB_AGENT_CLAUDE}}};
    orb_agents_host_t *agents = orb_agents_host_create(false, &(orb_agents_host_config_t){.project = agent_project}); assert(agents);
    page = lv_obj_create(lv_screen_active());
    orb_build_slice_begin(); assert(!orb_agents_host_admit(agents, page, ORB_APP_AGENTS_IDLE, true)); orb_build_end();
    replace_model();
    orb_build_slice_begin(); assert(orb_agents_host_admit(agents, page, ORB_APP_AGENTS_IDLE, true) == -1); orb_build_end();
    assert(!lv_obj_get_child_count(page) && !orb_agents_host_current(agents));
    int result = 0;
    for (unsigned i = 0; i < 200 && !result; i++) {
        orb_build_slice_begin(); result = orb_agents_host_admit(agents, page, ORB_APP_AGENTS_IDLE, true); orb_build_end();
    }
    assert(result == 1 && labels(page, "Epoch A") == 1);
    orb_agents_host_destroy(agents); lv_obj_delete(page);
}
static void stage_finish(orb_settings_host_t *host)
{
    int result = 0;
    for (unsigned i = 0; i < 500 && !result; i++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        orb_build_slice_begin(); result = orb_settings_host_resume_staged(host); orb_build_end(); check_work(before, cost);
    }
    assert(result == 1);
}
static void new_projection(void)
{
    orb_settings_host_t *host = orb_settings_host_create(false, NULL, accept, NULL); assert(host);
    orb_settings_host_budgeted(host, true);
    orb_settings_display_model_t model = {.brightness = 10, .interactive = true};
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    assert(orb_settings_host_stage(host, lv_screen_active(), ORB_SETTINGS_DISPLAY_SCREEN_ID, &(orb_screen_model_t){&model, sizeof(model)}));
    assert(orb_screen_build_pending(orb_settings_host_staged(host)));
    model.brightness = 20;
    assert(orb_settings_host_stage(host, lv_screen_active(), ORB_SETTINGS_DISPLAY_SCREEN_ID, &(orb_screen_model_t){&model, sizeof(model)}));
    stage_finish(host); assert(orb_settings_host_commit_staged(host, page));
    assert(labels(page, "20%") == 1 && !labels(page, "10%"));
    orb_settings_host_destroy(host); lv_obj_delete(page);
}
static void temperature_projection(void)
{
    for (unsigned fahrenheit = 0; fahrenheit < 2; fahrenheit++) {
        orb_settings_host_t *host = orb_settings_host_create(false, NULL, accept, NULL); assert(host);
        orb_settings_host_budgeted(host, true);
        lv_obj_t *page = lv_obj_create(lv_screen_active());
        orb_settings_units_model_t model = {0};
        assert(orb_settings_host_stage(host, lv_screen_active(), ORB_SETTINGS_TEMPERATURE_SCREEN_ID,
            &(orb_screen_model_t){&model, sizeof(model)}));
        model = (orb_settings_units_model_t){.temperature = fahrenheit ? ORB_TEMPERATURE_F : ORB_TEMPERATURE_C,
            .temperature_owner = true, .known = true, .ready = true};
        assert(orb_settings_host_stage(host, lv_screen_active(), ORB_SETTINGS_TEMPERATURE_SCREEN_ID,
            &(orb_screen_model_t){&model, sizeof(model)}));
        stage_finish(host); assert(orb_settings_host_commit_staged(host, page));
        orb_screen_instance_t *screen = orb_settings_host_current(host);
        assert(orb_app_settings_temperature_selection(screen) ==
            (fahrenheit ? ORB_SETTINGS_TEMPERATURE_F : ORB_SETTINGS_TEMPERATURE_C));
        /* The admitted owner's choice receives the existing initial focus;
         * the obsolete Automatic epoch must not leave its zero scroll behind. */
        assert(lv_obj_get_scroll_y(orb_app_settings_units_scroll(screen)) > 0);
        orb_settings_host_destroy(host); lv_obj_delete(page);
    }
}
static void sound_group(void)
{
    orb_settings_host_t *host = orb_settings_host_create(false, NULL, accept, NULL); assert(host);
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    assert(orb_settings_host_stage_sound(host, lv_screen_active(), false, "", ""));
    assert(orb_settings_host_commit_staged(host, page));
    assert(orb_app_settings_sound_open(orb_settings_host_current(host), ORB_SETTINGS_SOUND_QUIET_PAGE, ORB_INPUT_TOUCH, true, NULL));
    assert(orb_settings_host_stage_sound(host, lv_screen_active(), false, "", "")); stage_finish(host);
    assert(orb_settings_host_commit_staged(host, page));
    assert(orb_app_settings_sound_toggle(orb_settings_host_current(host), ORB_SETTING_SOUND_QUIET_ENABLED, ORB_INPUT_TOUCH, true));
    assert(orb_settings_host_back_for(host, ORB_SETTINGS_SOUND_SCREEN_ID));
    assert(orb_settings_host_stage_sound(host, lv_screen_active(), false, "", "")); stage_finish(host);
    assert(orb_settings_host_commit_staged(host, page));
    assert(orb_app_settings_sound_open(orb_settings_host_current(host), ORB_SETTINGS_SOUND_PALETTE_PAGE, ORB_INPUT_TOUCH, true, NULL));
    orb_settings_host_budgeted(host, true);
    unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
    assert(orb_settings_host_stage_sound(host, lv_screen_active(), false, "", "")); check_work(before, cost);
    stage_finish(host); assert(orb_settings_host_commit_staged(host, page));
    assert(orb_app_settings_sound_page(orb_settings_host_current(host)) == ORB_SETTINGS_SOUND_PALETTE_PAGE);
    assert(orb_app_settings_sound_changed(orb_settings_host_current(host)) == ORB_SETTINGS_SOUND_QUIET_PAGE);
    assert(labels(page, "Tap") == 1); /* A full palette must not be duplicated by restore. */
    orb_settings_host_destroy(host); lv_obj_delete(page);
}
static void event(lv_event_t *value) { (void)value; }
static void notification_membership(void)
{
    s_model->card_count = 2;
    s_model->cards[0] = (orb_card_t){.id = "epoch-notice-a", .title = "Epoch notice A"};
    s_model->cards[1] = (orb_card_t){.id = "epoch-notice-b", .title = "Epoch notice B"};
    orb_notification_history_t *history = orb_notification_history_create(); assert(history);
    orb_notification_history_seed(history, s_model);
    orb_notifications_view_t *view = orb_notifications_view_create(); assert(view);
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    orb_notifications_view_config_t config = {.page = page, .model = s_model, .history = history,
        .now = s_now, .clicked = event, .scrolled = event, .actions = {.recent = 100, .clear = 2, .undo = 3}};
    bool ready = false;
    for (unsigned slice = 0; slice < 200 && !ready; slice++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        orb_build_slice_begin(); (void)orb_notifications_view_list(view, &config);
        ready = !orb_build_deferred(); orb_build_end(); check_work(before, cost);
        if (labels(page, "Epoch notice B")) orb_notification_history_clear(history);
    }
    assert(ready && labels(page, "Epoch notice A") == 1 && labels(page, "Epoch notice B") == 1);
    orb_notifications_view_destroy(view); orb_notification_history_destroy(history); lv_obj_delete(page);
    s_model->card_count = 0;
}
static void reminder_membership(void)
{
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, 1700000040);
    uint32_t a, b;
    assert(orb_time_reminder_set("Epoch reminder A", 1700003640, &a));
    assert(orb_time_reminder_set("Epoch reminder B", 1700007240, &b));
    orb_build_slice_begin();
    orb_time_view_t *view = orb_time_view_create_scaffold(lv_screen_active(), NULL); assert(view);
    orb_time_view_select(view, ORB_TIME_PAGE_REMINDER); orb_build_end();
    for (unsigned slice = 0; slice < 200 && orb_time_view_build_pending(view); slice++) {
        unsigned before = lv_obj_get_created_count(); uint64_t cost = orb_build_cost_total();
        s_now += 16; lv_timer_handler(); check_work(before, cost);
        if (labels(orb_time_view_root(view), "Epoch reminder A")) {
            (void)orb_time_reminder_done(b);
            lv_obj_t *list = orb_time_view_scroll(view);
            if (orb_time_view_build_pending(view) && list)
                for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
                    lv_obj_t *row = lv_obj_get_child(list, i);
                    if ((uintptr_t)lv_obj_get_user_data(row) == a) lv_obj_send_event(row, LV_EVENT_CLICKED, NULL);
                }
        }
    }
    assert(!orb_time_view_build_pending(view));
    assert(labels(orb_time_view_root(view), "Epoch reminder A") == 1);
    assert(labels(orb_time_view_root(view), "Epoch reminder B") == 1);
    orb_time_view_destroy(view); orb_time_init();
}
int main(int argc, char **argv)
{
    lv_init(); lv_tick_set_cb(tick); assert(sim_display_create()); orb_ui_init(NULL); assert(orb_model_init());
    s_model = calloc(1, sizeof(*s_model)); assert(s_model);
    s_model->online = s_model->synced = true;
    for (unsigned i = 0; i < 3; i++) s_model->prefs.sources[i] = true;
    s_flow = orb_voice_flow_create(); assert(s_flow);
    const struct { const char *name; void (*run)(void); } cases[] = {
        {"failure", failed_resume}, {"models", model_generations}, {"idle", idle_membership}, {"voice", voice_touch},
        {"projection", new_projection}, {"temperature", temperature_projection}, {"restore", settings_restores}, {"sources", sources_feedback}, {"sound", sound_group},
        {"notifications", notification_membership}, {"reminders", reminder_membership}};
    for (unsigned i = 0; i < sizeof(cases) / sizeof(*cases); i++)
        if (argc == 1 || !strcmp(argv[1], cases[i].name)) { cases[i].run(); printf("epoch %s passed\n", cases[i].name); }
    orb_voice_flow_destroy(s_flow); free(s_model); lv_deinit();
    printf("build epochs: max_objects=%u calibrated_us=%u\n", s_max_objects, s_max_work);
    return 0;
}
