/* Exercise local routes through the same hosts used by physical navigation. */
static void context_frames(lv_display_t *display, orb_workspace_t *w, unsigned frames)
{
    for (unsigned i = 0; i < frames; i++) {
        home_prewarm_stop(w);
        s_now += 16; lv_timer_handler(); draw(display, w);
    }
}

static void context_begin(void)
{
    s_peak = s_work_peak = s_empty = 0; s_maximum = 0;
    s_before = lv_obj_get_created_count(); s_at = orb_build_now(); s_cost_before = orb_build_cost_total();
}

static void context_called(void)
{
    s_peak = LV_MAX(s_peak, lv_obj_get_created_count() - s_before);
    s_work_peak = LV_MAX(s_work_peak, (lv_obj_get_created_count() - s_before) * OBJECT_US +
        (unsigned)(orb_build_cost_total() - s_cost_before));
    s_maximum = LV_MAX(s_maximum, orb_build_now() - s_at);
}

static void context_end(const char *name)
{
    bool over = s_work_peak > CALLBACK_US;
    s_over_budget += over;
    printf("context=%s max_objects=%u calibrated_us=%u callback_max_us=%lld empty_frames=%u\n",
        name, s_peak, s_work_peak, (long long)s_maximum, s_empty);
    fflush(stdout);
    if (s_calibrated) assert(!over);
}

static bool local_page(orb_screen_instance_t *screen, unsigned surface, unsigned page)
{
    orb_intent_t intent = {.kind = ORB_INTENT_NAVIGATE, .origin = ORB_INPUT_BUTTON, .physical = true};
    intent.value.navigate.screen = surface;
    intent.value.navigate.args.page = page;
    return orb_screen_emit(screen, &intent);
}

static void settings_contexts(lv_display_t *display, orb_workspace_t *w)
{
    static const struct { const char *name; unsigned item, surface, page; } cases[] = {
        {"settings.glass", ORB_SETTINGS_ITEM_GLASS, ORB_SHELL_SETTINGS, ORB_SETTINGS_GLASS_PAGE},
        {"display.brightness", ORB_SETTINGS_ITEM_DISPLAY, ORB_SHELL_DISPLAY, ORB_SETTINGS_BRIGHTNESS_PAGE},
        {"display.always-on-brightness", ORB_SETTINGS_ITEM_DISPLAY, ORB_SHELL_DISPLAY, ORB_SETTINGS_ALWAYS_BRIGHTNESS_PAGE},
        {"accessibility.text-size", ORB_SETTINGS_ITEM_ACCESSIBILITY, ORB_SHELL_ACCESSIBILITY, ORB_SETTINGS_ACCESS_TEXT_SIZE_PAGE},
        {"accessibility.bold", ORB_SETTINGS_ITEM_ACCESSIBILITY, ORB_SHELL_ACCESSIBILITY, ORB_SETTINGS_ACCESS_BOLD_PAGE},
        {"accessibility.reduce-motion", ORB_SETTINGS_ITEM_ACCESSIBILITY, ORB_SHELL_ACCESSIBILITY, ORB_SETTINGS_ACCESS_MOTION_PAGE},
        {"accessibility.reduce-transparency", ORB_SETTINGS_ITEM_ACCESSIBILITY, ORB_SHELL_ACCESSIBILITY, ORB_SETTINGS_ACCESS_TRANSPARENCY_PAGE},
        {"accessibility.contrast", ORB_SETTINGS_ITEM_ACCESSIBILITY, ORB_SHELL_ACCESSIBILITY, ORB_SETTINGS_ACCESS_CONTRAST_PAGE},
        {"sound.volume", ORB_SETTINGS_ITEM_SOUND, ORB_SHELL_SOUND, ORB_SETTINGS_SOUND_VOLUME_PAGE},
        {"sound.quiet", ORB_SETTINGS_ITEM_SOUND, ORB_SHELL_SOUND, ORB_SETTINGS_SOUND_QUIET_PAGE},
        {"sound.quiet-start", ORB_SETTINGS_ITEM_SOUND, ORB_SHELL_SOUND, ORB_SETTINGS_SOUND_START_PAGE},
        {"sound.quiet-end", ORB_SETTINGS_ITEM_SOUND, ORB_SHELL_SOUND, ORB_SETTINGS_SOUND_END_PAGE},
        {"sound.palette", ORB_SETTINGS_ITEM_SOUND, ORB_SHELL_SOUND, ORB_SETTINGS_SOUND_PALETTE_PAGE},
        {"about.licenses", ORB_SETTINGS_ITEM_ABOUT, ORB_SHELL_ABOUT, ORB_SETTINGS_LICENCES_PAGE},
        {"units.temperature", ORB_SETTINGS_ITEM_UNITS, ORB_SHELL_TEMPERATURE, 0},
    };
    for (unsigned pass = 0; pass < 2; pass++) for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        printf("context_begin=%s pass=%u\n", cases[i].name, pass); fflush(stdout);
        orb_workspace_navigate(w, ORB_SHELL_SETTINGS); context_frames(display, w, 160);
        assert(local_page(orb_settings_host_current(w->settings), ORB_SHELL_SETTINGS, ORB_SETTINGS_ROOT_PAGE));
        context_frames(display, w, 160);
        context_begin();
        assert(orb_app_settings_root_activate(orb_settings_host_current(w->settings), cases[i].item,
            ORB_INPUT_BUTTON, true, NULL));
        context_called(); context_frames(display, w, 160);
        if (cases[i].surface != ORB_SHELL_SETTINGS) {
            s_before = lv_obj_get_created_count(); s_at = orb_build_now();
            assert(local_page(orb_settings_host_current(w->settings), cases[i].surface, cases[i].page));
            context_called(); context_frames(display, w, 160);
        }
        assert(w->surface == cases[i].surface && !w->render_started && !w->opening);
        const orb_screen_descriptor_t *descriptor = orb_screen_descriptor(orb_settings_host_current(w->settings));
        assert(descriptor && descriptor->id == cases[i].surface);
        assert(!orb_settings_host_staged(w->settings));
        assert(orb_settings_host_page_for(w->settings, cases[i].surface) == cases[i].page);
        context_end(cases[i].name);
    }
}

typedef struct {
    uint32_t page;
    int32_t scroll[4], sheet_scroll[4], detail_scroll;
    uint32_t fields[4], sheet, field, reminder_id;
    bool reminder_detail;
} admission_time_context_t;

static void time_context(lv_display_t *display, orb_workspace_t *w, const char *name,
    unsigned page, unsigned sheet, uint32_t reminder)
{
    orb_workspace_navigate(w, ORB_SHELL_FACE); context_frames(display, w, 160);
    orb_workspace_navigate(w, ORB_SHELL_TIME); context_frames(display, w, 160);
    orb_screen_instance_t *screen = orb_app_host_current(w->time_host); assert(screen);
    _Alignas(orb_screen_context_t) unsigned char bytes[sizeof(orb_screen_context_t) + sizeof(admission_time_context_t)];
    const orb_screen_descriptor_t *descriptor = orb_screen_descriptor(screen);
    assert(descriptor->context_bytes == sizeof(bytes));
    orb_screen_context_t *context = (orb_screen_context_t *)bytes;
    assert(orb_screen_save(screen, context, sizeof(bytes)));
    admission_time_context_t value; memcpy(&value, context->payload, sizeof(value));
    value.page = page; value.sheet = sheet; value.field = sheet ? 3 : 1;
    value.reminder_id = reminder; value.reminder_detail = reminder != 0;
    memcpy(context->payload, &value, sizeof(value));
    (void)frame_ink(display); memcpy(s_boot_rgb, s_rgb, sizeof(s_boot_rgb));
    context_begin();
    assert(orb_screen_restore(screen, context, sizeof(bytes))); context_called();
    for (unsigned i = 0; i < 160; i++) {
        home_prewarm_stop(w); s_now += 16; lv_timer_handler();
        if (orb_screen_restore_pending(screen)) {
            s_before = lv_obj_get_created_count(); s_at = orb_build_now();
            assert(orb_screen_restore(screen, context, sizeof(bytes))); context_called();
        }
        draw(display, w);
        if (orb_screen_restore_pending(screen)) assert(!memcmp(s_rgb, s_boot_rgb, sizeof(s_rgb)));
    }
    assert(!orb_screen_restore_pending(screen));
    assert(orb_app_time_page(screen) == page);
    context_end(name);
}

static void time_alert(lv_display_t *display, orb_workspace_t *w, const char *name)
{
    orb_app_host_t *alert = NULL;
    context_begin();
    assert(orb_time_host_present(&alert, lv_display_get_layer_top(display))); context_called();
    context_frames(display, w, 160);
    assert(orb_app_host_current(alert) && !orb_app_host_admission_failed(alert));
    context_end(name);
    orb_app_host_destroy(alert);
}

static void time_contexts(lv_display_t *display, orb_workspace_t *w)
{
    time_t wall = 1700000040;
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, wall);
    time_context(display, w, "time.quick-timers", ORB_TIME_PAGE_TIMER, 1, 0);
    time_context(display, w, "time.alarm-options", ORB_TIME_PAGE_ALARM, 2, 0);
    time_context(display, w, "time.custom-days", ORB_TIME_PAGE_ALARM, 3, 0);
    time_context(display, w, "time.alarm-restore", ORB_TIME_PAGE_ALARM, 0, 0);
    time_context(display, w, "time.reminders-empty", ORB_TIME_PAGE_REMINDER, 0, 0);
    uint32_t first = 0;
    for (unsigned i = 0; i < ORB_TIME_REMINDERS_MAX; i++) {
        uint32_t id;
        assert(orb_time_reminder_set("A reminder with a complete readable title", wall + 3600 + i * 60, &id));
        if (!i) first = id;
    }
    time_context(display, w, "time.reminders-full", ORB_TIME_PAGE_REMINDER, 0, 0);
    time_context(display, w, "time.reminder-detail", ORB_TIME_PAGE_REMINDER, 0, first);
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, wall);
    assert(orb_time_stopwatch_start((int64_t)s_now * 1000));
    for (unsigned i = 0; i < 8; i++) assert(orb_time_stopwatch_lap(((int64_t)s_now + (i + 1) * 1000) * 1000));
    orb_time_stopwatch_pause(((int64_t)s_now + 9000) * 1000);
    time_context(display, w, "time.stopwatch-laps", ORB_TIME_PAGE_STOPWATCH, 0, 0);
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, wall);
    assert(orb_time_timer_set(1) && orb_time_timer_start((int64_t)s_now * 1000));
    orb_time_poll(((int64_t)s_now + 2000) * 1000, wall + 2);
    time_alert(display, w, "time.finished-timer-alert");
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, wall - 60);
    struct tm local; assert(localtime_r(&wall, &local));
    assert(orb_time_alarm_set(local.tm_hour, local.tm_min) && orb_time_alarm_enable(true, wall - 60));
    orb_time_poll(((int64_t)s_now + 1000) * 1000, wall);
    orb_time_snapshot_t snapshot; orb_time_snapshot(orb_time_now_us(), &snapshot); assert(snapshot.alarm_ringing);
    time_alert(display, w, "time.ringing-alarm-alert");
    orb_time_init(); orb_time_poll((int64_t)s_now * 1000, wall);
    assert(orb_time_reminder_set("Due reminder", wall + 1, &first));
    orb_time_poll(((int64_t)s_now + 2000) * 1000, wall + 2);
    time_alert(display, w, "time.due-reminder-alert");
    orb_time_init();
}

/* A prepared reader's native range and crown range must agree. In part 1
 * these bindings used pre-snap heights (44/242), although its completed trees
 * already needed 49/291: the last content could not reach the viewport. */
static void rim_range(lv_display_t *display, orb_workspace_t *w)
{
    lv_obj_t *list = nav_rotary_scroll_owner(w); assert(list);
    lv_obj_update_layout(list);
    int maximum = LV_MAX(0, lv_obj_get_scroll_y(list) + lv_obj_get_scroll_bottom(list));
    if (!w->nav.rotary.bound || w->nav.rotary.owner.maximum != maximum)
        fprintf(stderr, "rim mismatch surface=%u bound=%u actual=%g expected=%d viewport=%d phase=%u\n",
            w->surface, w->nav.rotary.bound, w->nav.rotary.owner.maximum, maximum, lv_obj_get_height(list), w->render_phase);
    assert(w->nav.rotary.bound && w->nav.rotary.owner.maximum == maximum);
    lv_obj_t *last = NULL;
    int bottom = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (lv_obj_is_hidden(child) || lv_obj_is_floating(child)) continue;
        int end = lv_obj_get_y(child) + lv_obj_get_height(child);
        if (end > bottom) { bottom = end; last = child; }
    }
    assert(last && maximum > 0);
    int top = lv_obj_get_scroll_y(list);
    lv_obj_scroll_to_y(list, maximum, LV_ANIM_OFF);
    lv_obj_update_layout(list);
    lv_area_t viewport, end;
    lv_obj_get_coords(list, &viewport); lv_obj_get_coords(last, &end);
    assert(end.y2 <= viewport.y2);
    printf("rim surface=%u viewport_height=%d content_bottom=%d maximum=%d last_bottom=%d viewport_bottom=%d\n",
        w->surface, lv_obj_get_height(list), bottom, maximum, end.y2, viewport.y2);
    lv_obj_scroll_to_y(list, top, LV_ANIM_OFF);
    draw(display, w);
}

static void rim_contexts(lv_display_t *display, orb_workspace_t *w)
{
    orb_time_init();
    snprintf(w->session, sizeof(w->session), "%s", w->model->sessions[0].id);
    orb_agent_stream_t stream = {.seq = 400, .state = ORB_SESSION_BUSY,
        .assistant = {.id = "admission-range", .text = "The complete final row must remain reachable. "
            "This reader keeps every word after its title and controls have been laid out.", .final = true}};
    snprintf(stream.session, sizeof(stream.session), "%s", w->session);
    for (unsigned i = 0; i < sizeof(stream.assistant.text) - 1; i++) stream.assistant.text[i] = "complete content "[i % 17];
    stream.assistant.text[sizeof(stream.assistant.text) - 1] = 0;
    assert(orb_model_apply_stream(&stream)); orb_workspace_poll(w);
    context_begin(); orb_workspace_navigate(w, ORB_SHELL_SESSION); context_called();
    context_frames(display, w, 160); rim_range(display, w); context_end("rim.session");
    orb_card_t card = w->model->cards[0];
    for (unsigned i = 0; i < sizeof(card.body) - 1; i++) card.body[i] = "complete content "[i % 17];
    card.body[sizeof(card.body) - 1] = 0;
    assert(orb_model_upsert_card(&card)); orb_workspace_poll(w);
    snprintf(w->card, sizeof(w->card), "%s", card.id);
    context_begin(); orb_workspace_navigate(w, ORB_SHELL_NOTIFICATION_DETAIL); context_called();
    context_frames(display, w, 160); rim_range(display, w); context_end("rim.notification-long");
}

static lv_indev_data_t s_context_pointer;
static void context_pointer_read(lv_indev_t *input, lv_indev_data_t *value)
{ (void)input; *value = s_context_pointer; }

static void time_swipe_context(lv_display_t *display, orb_workspace_t *w)
{
    orb_time_init();
    time_context(display, w, "time.swipe-reset", ORB_TIME_PAGE_TIMER, 0, 0);
    lv_indev_t *input = lv_indev_create(); assert(input);
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER); lv_indev_set_display(input, display);
    lv_indev_set_read_cb(input, context_pointer_read); lv_indev_set_mode(input, LV_INDEV_MODE_EVENT);
    context_begin();
    for (unsigned i = 0; i < 10; i++) {
        s_context_pointer = (lv_indev_data_t){.point = {330 - 24 * (int)i, 230},
            .state = i == 9 ? LV_INDEV_STATE_RELEASED : LV_INDEV_STATE_PRESSED};
        s_before = lv_obj_get_created_count(); s_at = orb_build_now();
        lv_indev_read(input); context_called(); context_frames(display, w, 1);
    }
    context_frames(display, w, 160);
    assert(orb_app_time_page(time_screen(w)) == ORB_TIME_PAGE_STOPWATCH);
    context_end("time.swipe-neighbour");
    lv_indev_delete(input);
}

static bool context_text(lv_obj_t *root, const char *value)
{
    if (!lv_obj_is_visible(root)) return false;
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), value)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++)
        if (context_text(lv_obj_get_child(root, i), value)) return true;
    return false;
}

static void voice_contexts(lv_display_t *display, orb_workspace_t *w)
{
    orb_time_init();
    for (unsigned pass = 0; pass < 2; pass++) {
        orb_workspace_navigate(w, ORB_SHELL_FACE); context_frames(display, w, 160);
        orb_voice_state_t voice = {.phase = ORB_VOICE_CONFIRMING, .stream = 91,
            .text = "Review the complete receipt after admission."};
        snprintf(voice.target, sizeof(voice.target), "%s", w->model->sessions[0].id);
        assert(orb_model_voice_focus(voice.target, NULL)); assert(orb_model_set_voice(&voice));
        orb_workspace_poll(w);
        context_begin(); orb_workspace_navigate(w, ORB_SHELL_VOICE); context_called();
        context_frames(display, w, 160);
        assert(context_text(w->page, "Send")); context_end("voice.review");
        /* A newer route can supersede a partial candidate in the same host.
         * It must cancel that candidate and retain a complete visible source. */
        voice.phase = ORB_VOICE_SENDING; assert(orb_model_set_voice(&voice)); orb_workspace_poll(w);
        context_begin(); orb_workspace_navigate(w, ORB_SHELL_VOICE); context_called();
        context_frames(display, w, 4);
        orb_message_t message = {.stream = 91};
        snprintf(message.target, sizeof(message.target), "%s", voice.target);
        snprintf(message.text, sizeof(message.text), "%s", voice.text);
        orb_model_complete_message_receipt(&message, ORB_SEND_QUEUED, "Waiting for the session inbox", NULL);
        voice.phase = ORB_VOICE_IDLE; assert(orb_model_set_voice(&voice)); orb_workspace_poll(w);
        s_before = lv_obj_get_created_count(); s_at = orb_build_now();
        orb_workspace_navigate(w, ORB_SHELL_VOICE); context_called(); context_frames(display, w, 160);
        assert(context_text(w->page, "Sent") && context_text(w->page, "Done"));
        context_end("voice.receipt-supersedes-build");
    }
}

static bool candidate_text(lv_obj_t *root, const char *value)
{
    if (lv_obj_check_type(root, &lv_label_class) && !strcmp(lv_label_get_text(root), value)) return true;
    for (unsigned i = 0; i < lv_obj_get_child_count(root); i++)
        if (candidate_text(lv_obj_get_child(root, i), value)) return true;
    return false;
}

static void settings_preview_context(lv_display_t *display, orb_workspace_t *w)
{
    orb_workspace_navigate(w, ORB_SHELL_DISPLAY); context_frames(display, w, 160);
    orb_screen_instance_t *source = orb_settings_host_current(w->settings); assert(source);
    context_begin();
    assert(orb_settings_host_stage_root(w->settings, w->root, &w->status, w->silent)); context_called();
    int ready = 0;
    for (unsigned i = 0; i < 160; i++) {
        /* Display receives ordinary value updates while the shared host also
         * prepares a Settings neighbour. These are different projection types. */
        orb_workspace_poll(w); context_frames(display, w, 1);
        if (!ready) {
            s_before = lv_obj_get_created_count(); s_at = orb_build_now();
            orb_build_slice_begin(); ready = orb_settings_host_resume_staged(w->settings); orb_build_end();
            context_called(); assert(ready >= 0);
        }
    }
    assert(ready == 1 && orb_settings_host_current(w->settings) == source);
    orb_screen_instance_t *candidate = orb_settings_host_staged(w->settings); assert(candidate);
    assert(candidate_text(orb_screen_root(candidate), "Sound"));
    assert(candidate_text(orb_screen_root(candidate), w->silent ? "Off" : "On"));
    orb_settings_host_cancel_staged(w->settings);
    context_end("settings.preview-with-live-updates");
}

static void stack_sheet_context(lv_display_t *display, orb_workspace_t *w)
{
    orb_time_init();
    orb_workspace_navigate(w, ORB_SHELL_FACE); context_frames(display, w, 160);
    snprintf(w->card, sizeof(w->card), "%s", w->model->cards[0].id); w->page_index = 0;
    lv_indev_t *input = lv_indev_create(); assert(input);
    lv_indev_set_type(input, LV_INDEV_TYPE_POINTER); lv_indev_set_display(input, display);
    lv_indev_set_read_cb(input, context_pointer_read); lv_indev_set_mode(input, LV_INDEV_MODE_EVENT);
    context_begin();
    for (unsigned i = 0; i < 10; i++) {
        s_context_pointer = (lv_indev_data_t){.point = {233, 430 - 39 * (int)i},
            .state = i == 9 ? LV_INDEV_STATE_RELEASED : LV_INDEV_STATE_PRESSED};
        s_before = lv_obj_get_created_count(); s_at = orb_build_now();
        lv_indev_read(input); context_called(); context_frames(display, w, 1);
    }
    context_frames(display, w, 160);
    assert(w->surface == ORB_SHELL_STACK && !w->nav_pending && !w->nav_presenting);
    unsigned body_ink = 0;
    for (unsigned y = 166; y < 300; y++) for (unsigned x = 99; x < 367; x++) {
        const uint8_t *pixel = &s_rgb[(y * 466 + x) * 3];
        body_ink += pixel[0] > 130 && pixel[1] > 130 && pixel[2] > 130;
    }
    /* A provider sash and Review alone are not a complete destination. */
    assert(body_ink > 100);
    context_end("stack.sheet-reader-body");
    lv_indev_delete(input);
}

static void compass_context(lv_display_t *display, orb_workspace_t *w)
{
    orb_workspace_navigate(w, ORB_SHELL_FACE); context_frames(display, w, 160);
    context_begin();
    /* Centre-hold Compass is retired in the current gesture policy. Exercise
     * its compatibility preview entry directly, one UI opportunity at a time. */
    for (unsigned i = 0; i < 20; i++) {
        s_before = lv_obj_get_created_count(); s_at = orb_build_now();
        nav_compass_show(w); context_called(); context_frames(display, w, 1);
    }
    assert(w->compass && !w->compass_build.yielded && !lv_obj_is_hidden(w->compass));
    s_before = lv_obj_get_created_count(); s_at = orb_build_now();
    nav_handle(w, (orb_nav_event_t){.gesture = ORB_NAV_GESTURE_COMPASS, .type = ORB_NAV_EVENT_CANCEL});
    context_called(); context_frames(display, w, 160);
    context_end("compass.preview-admission");
}
