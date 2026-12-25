#include "orb_screen_build.h"
#include "orb_screen_kit.h"
#include "agents_internal.h"

int agents_mono_command(lv_obj_t *chip, const char *command)
{
    /* HIG §4: use the signed Inter face with its normal tracking. Artificial
     * fixed glyph cells separated narrow letters and obscured command syntax. */
    lv_obj_t *text = lv_label_create(chip);
    orb_text_apply(text, ORB_TEXT_FOOTNOTE2, ORB_TEXT_EMPHASIZED, 0);
    lv_obj_set_style_text_color(text, ORB_LABEL, 0);
    lv_obj_set_style_text_align(text, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_letter_space(text, 0, 0);
    lv_obj_set_width(text, 278);
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_WRAP);
    orb_kit_label_set_command(text, command);
    lv_obj_set_pos(text, 16, 14);
    lv_obj_update_layout(text);
    return LV_MAX(60, 28 + lv_obj_get_height(text));
}

void agents_nested_rows_scroll(lv_event_t *event)
{
    /* Forward travel through the kit's allocation-free scroll path. A direct
     * update can prepare sources inside an outer viewport's released fling. */
    if (lv_event_get_target_obj(event) == lv_event_get_current_target_obj(event))
        lv_obj_send_event(lv_event_get_user_data(event), LV_EVENT_SCROLL, NULL);
}

/* Choice rows keep their original reading flow. Preparing each source follows
 * row creation, so neither an extra grant nor a long question is a giant unit. */
static void options(agents_state_t *w, const orb_card_t *c, bool grants, int skip, int second_skip)
{
    orb_build_plan_t *plan = orb_screen_build_plan(w->instance);
    ORB_BUILD_PART(plan) {
        w->card_choices = agents_plain(w->card_area);
        unsigned count = c->options_count - (skip >= 0) - (second_skip >= 0);
        lv_obj_set_pos(w->card_choices, 0, w->card_y + 12);
        lv_obj_set_size(w->card_choices, 466, count * 84);
    }
    const orb_session_t *session = agents_target(w, c->session);
    for (unsigned i = 0; i < c->options_count; i++) {
        if ((int)i == skip || (int)i == second_skip) continue;
        ORB_BUILD_PART(plan) {
            lv_obj_t *row = orb_kit_row_create(w->card_choices, &(orb_kit_row_config_t){
                .title = c->options[i].label, .glyph = grants ? ORB_ICON_LOCK_OPEN : ORB_ICON_CHAT,
                .accent = grants || !session ? ORB_KIT_GREY : agents_colour(session->agent)});
            lv_obj_set_user_data(row, (void *)(intptr_t)(ACT_OPTION + i));
            lv_obj_set_event_bubble(row, true);
            lv_obj_add_event_cb(row, agents_clicked, LV_EVENT_CLICKED, w);
            if (!agents_ready(w)) orb_kit_row_set_enabled(row, false);
        }
    }
    ORB_BUILD_PART(plan) {
        if (plan && orb_build_active()) orb_kit_list_apply_deferred(w->card_choices);
        else orb_kit_list_apply(w->card_choices);
        lv_obj_add_event_cb(w->card_area, agents_nested_rows_scroll, LV_EVENT_SCROLL, w->card_choices);
        lv_obj_update_layout(w->card_choices);
        w->card_y = lv_obj_get_y(w->card_choices) + lv_obj_get_height(w->card_choices);
    }
    (void)orb_screen_kit_prepare(plan, w->card_choices, NULL);
}

void agents_card_gone(agents_state_t *w, const orb_notification_record_t *recent)
{
    orb_build_plan_t *plan = orb_screen_build_plan(w->instance);
    ORB_BUILD_PART(plan) {
        agents_chrome_clear(w);
        if (recent && recent->source[0])
            w->heading = orb_kit_rim_title_create_lazy(w->page, recent->source, ORB_KIT_SECONDARY);
    }
    orb_card_gone_t gone = orb_card_gone(w->model, w->card, agents_ready(w));
    bool final = !strcmp(gone.title, "Expired") || !strcmp(gone.title, "Canceled");
    if (!orb_screen_kit_state(plan, w->page, &w->agent_empty, &w->state_phase, &(orb_kit_state_config_t){
        .glyph = gone.glyph, .title = gone.title, .detail = gone.detail,
        .secondary = ORB_KIT_SECONDARY, .secondary_opa = ORB_KIT_SECONDARY_OPA,
        .top = 88, .bottom = final ? 292 : 378,
    })) return;
    ORB_BUILD_PART(plan) {
        agents_state_wait(w, w->agent_empty, gone.title, 0);
        if (final) agents_capsule(w, "Done", ACT_RESULT_DONE, 233, 380, false, ORB_KIT_GREY);
    }
}

void agents_card_result(agents_state_t *w, const orb_card_t *c, const orb_notification_record_t *receipt)
{
    orb_answer_result_t none = {0};
    bool resolved = receipt && receipt->resolved, queued = receipt && receipt->queued;
    orb_result_copy_t copy = orb_answer_result(queued, resolved, resolved ? &receipt->result : &none);
    char identity[ORB_MODEL_CARD_ID_MAX + 12];
    snprintf(identity, sizeof(identity), "result:%s", c ? c->id : w->card);
    agents_result(w, &copy, receipt ? receipt->decision : NULL,
        resolved ? receipt->result.answer.text : NULL, ORB_SHELL_CARD, identity, agents_ready(w));
}

static void approval_review(agents_state_t *w, const orb_card_t *c, int deny, int allow)
{
    orb_build_plan_t *plan = orb_screen_build_plan(w->instance);
    unsigned extras = c->options_count - (deny >= 0) - (allow >= 0);
    ORB_BUILD_PART(plan) {
        w->card_bottom = deny >= 0 ? agents_capsule(w, "Deny", ACT_OPTION + deny, 233, 380, false, ORB_KIT_GREY) : NULL;
    }
    ORB_BUILD_PART(plan) {
        w->card_other = allow >= 0 ? agents_capsule(w, c->options[allow].label, ACT_OPTION + allow,
            233, 380, false, ORB_KIT_GREY) : NULL;
    }
    ORB_BUILD_PART(plan) {
        int top = w->card_bottom && w->card_other ? agents_pair(w->card_bottom, w->card_other) : 380 - ORB_KIT_SECONDARY_H / 2;
        int reading_top = agents_ready(w) ? 112 : 148;
        w->card_area = agents_reading(w, extras ? 0 : 60, reading_top, extras ? 466 : 346, top - 12 - reading_top);
        w->card_content = w->card_area;
        if (extras) {
            w->card_content = agents_plain(w->card_area);
            lv_obj_set_width(w->card_content, 346); lv_obj_set_pos(w->card_content, 60, 0);
        }
    }
    ORB_BUILD_PART(plan) {
        w->card_y = agents_orb_kit_paragraph(w->card_content, c->title, ORB_TEXT_HEADLINE, true, 0, ORB_LABEL, true) + 12;
    }
    ORB_BUILD_PART(plan) {
        w->card_chip = agents_plain(w->card_content);
        lv_obj_set_width(w->card_chip, 310); lv_obj_set_pos(w->card_chip, 18, w->card_y);
        int height = agents_mono_command(w->card_chip, c->body[0] ? c->body : c->detail);
        lv_obj_set_height(w->card_chip, height); w->card_y += height + 10;
    }
    ORB_BUILD_PART(plan) {
        if (c->body[0] && c->detail[0])
            w->card_y = agents_orb_kit_paragraph(w->card_content, c->detail, ORB_TEXT_FOOTNOTE2, false, w->card_y, ORB_KIT_SECONDARY, true);
    }
    ORB_BUILD_PART(plan) {
        if (c->reply && agents_ready(w))
            w->card_y = agents_orb_kit_paragraph(w->card_content, "Hold BOOT to talk", ORB_TEXT_FOOTNOTE2, false, w->card_y + 8, ORB_KIT_SECONDARY, true);
        if (extras) lv_obj_set_height(w->card_content, w->card_y);
    }
    if (extras) {
        options(w, c, true, deny, allow);
        if (plan && plan->yielded) return;
    }
    ORB_BUILD_PART(plan) {
        orb_kit_scroll_arc_attach(w->card_area);
        agents_reading_restore(w, w->card_area, ORB_SHELL_CARD, c->id);
        if (!w->card_bottom) w->card_bottom = w->card_other;
    }
}

static void question_review(agents_state_t *w, const orb_card_t *c, int cancel)
{
    orb_build_plan_t *plan = orb_screen_build_plan(w->instance);
    bool message = c->kind == ORB_CARD_MESSAGE || c->kind == ORB_CARD_ATTENTION;
    bool fixed_cancel = cancel >= 0 && !(message && c->reply);
    ORB_BUILD_PART(plan) {
        w->card_bottom = NULL;
        if (fixed_cancel) w->card_bottom = agents_capsule(w, "Dismiss", ACT_OPTION + cancel, 233, 380, false, ORB_KIT_GREY);
        if (message && c->reply) w->card_bottom = agents_capsule(w, "Reply", ACT_REPLY, 233, 380, false, ORB_KIT_GREY);
    }
    ORB_BUILD_PART(plan) {
        w->card_area = agents_reading(w, 0, 140, 466, w->card_bottom ? 190 : 266);
        w->card_content = agents_plain(w->card_area);
        lv_obj_set_pos(w->card_content, 60, 0); lv_obj_set_width(w->card_content, 346);
        w->card_y = agents_orb_kit_paragraph(w->card_content, c->title, ORB_TEXT_HEADLINE, true, 0, ORB_LABEL, true);
        w->card_long = w->card_y > 96;
        if (w->card_long) {
            lv_obj_clean(w->card_content);
            w->card_y = agents_orb_kit_paragraph(w->card_content, "Choose an option", ORB_TEXT_HEADLINE, true, 0, ORB_LABEL, true);
        }
        lv_obj_set_height(w->card_content, w->card_y);
    }
    options(w, c, false, fixed_cancel ? cancel : -1, -1);
    if (plan && plan->yielded) return;
    ORB_BUILD_PART(plan) {
        w->card_y += 4;
        if (w->card_long || c->body[0] || c->detail[0]) {
            w->card_context = agents_plain(w->card_area);
            lv_obj_set_pos(w->card_context, 60, w->card_y); lv_obj_set_width(w->card_context, 346);
            int z = 0;
            if (w->card_long) z = agents_orb_kit_paragraph(w->card_context, c->title, ORB_TEXT_HEADLINE, true, z, ORB_LABEL, true);
            if (c->body[0]) z = agents_orb_kit_paragraph(w->card_context, c->body, ORB_TEXT_CAPTION1, false, z, ORB_LABEL, true);
            if (c->detail[0]) z = agents_orb_kit_paragraph(w->card_context, c->detail, ORB_TEXT_FOOTNOTE2, false, z + 4, ORB_KIT_SECONDARY, true);
            lv_obj_set_height(w->card_context, z);
        }
        orb_kit_scroll_arc_attach(w->card_area);
        agents_reading_restore(w, w->card_area, ORB_SHELL_CARD, c->id);
    }
}

static void approval(agents_state_t *w, const orb_card_t *c)
{
    ORB_ADMISSION_UNIT(w->surface, "agents.card");
    orb_build_plan_t *plan = orb_screen_build_plan(w->instance);
    const orb_notification_record_t *receipt = w->receipt;
    bool has_receipt = receipt && (receipt->queued || receipt->resolved);
    if (!c && !has_receipt && w->surface == ORB_SHELL_CARD) {
        agents_card_gone(w, receipt);
        if (plan && plan->yielded) return;
        (void)orb_screen_kit_prepare(plan, NULL, w->heading);
        return;
    }
    const orb_session_t *session = c ? agents_target(w, c->session) : NULL;
    lv_color_t colour = session ? agents_colour(session->agent) : ORB_KIT_GREY;
    ORB_BUILD_PART(plan) {
        agents_chrome_clear(w);
        w->heading = orb_kit_rim_title_create_lazy(w->page, session ? session->title :
            !c && receipt ? receipt->source : c && c->kind == ORB_CARD_APPROVAL ? "Approval" :
            c && c->kind == ORB_CARD_MESSAGE ? "Message" : "Question", colour);
    }
    if (has_receipt || (c && c->answered)) {
        agents_card_result(w, c, receipt);
        if (plan && plan->yielded) return;
        (void)orb_screen_kit_prepare(plan, NULL, w->heading);
        return;
    }
    bool is_approval = c->kind == ORB_CARD_APPROVAL;
    int deny = -1, allow = -1;
    for (unsigned i = 0; i < c->options_count; i++) {
        if (c->options[i].role == ORB_OPTION_CANCEL || !strcmp(c->options[i].id, "deny")) deny = i;
        else if (allow < 0) allow = i;
    }
    if (is_approval) approval_review(w, c, deny, allow);
    else question_review(w, c, deny);
    if (plan && plan->yielded) return;
    ORB_BUILD_PART(plan) {
        if (!agents_ready(w)) orb_kit_status_caption_create(w->page, orb_agents_unavailable(w->model->online, false), 100);
    }
    unsigned index = 0, count = 0;
    for (unsigned i = 0; i < w->model->card_count; i++) {
        const orb_card_t *pending = &w->model->cards[i];
        if (pending->answered || (pending->kind != ORB_CARD_APPROVAL && pending->kind != ORB_CARD_CHOICE)) continue;
        if (!strcmp(pending->id, c->id)) index = count;
        count++;
    }
    ORB_BUILD_PART(plan) {
        if (count > 1 && (is_approval || c->kind == ORB_CARD_CHOICE)) {
            lv_obj_t *position = orb_kit_page_dots_create(w->page, count);
            orb_kit_page_dots_set_active(position, index, colour);
            lv_obj_t *target = agents_plain(w->page);
            int width = (int)count * 14 + 38;
            lv_obj_set_size(target, width, 46); lv_obj_set_pos(target, (466 - width) / 2, 396);
            lv_obj_set_clickable(target, true);
            lv_obj_set_user_data(target, (void *)(intptr_t)ACT_APPROVAL_NEXT);
            lv_obj_set_event_bubble(target, true);
            orb_kit_press_apply(target);
            lv_obj_add_event_cb(target, agents_clicked, LV_EVENT_CLICKED, w);
            if (w->card_bottom) lv_obj_move_foreground(w->card_bottom);
        }
    }
    (void)orb_screen_kit_prepare(plan, NULL, w->heading);
}

bool agents_approval(agents_state_t *w, const orb_card_t *c)
{
    bool receipt = w->receipt && (w->receipt->queued || w->receipt->resolved);
    if (!c && !receipt && w->surface != ORB_SHELL_CARD) return false;
    approval(w, c);
    return true;
}
