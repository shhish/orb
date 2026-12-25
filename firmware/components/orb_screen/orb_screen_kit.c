#include "orb_screen_kit.h"
#include "orb_screen_build.h"

static void row_build(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t **row,
    const orb_kit_row_config_t *config)
{
    ORB_BUILD_PART(plan) {
        orb_kit_row_config_t base = *config;
        base.deferred = true;
        *row = orb_kit_row_create(list, &base);
    }
    if (config->show_switch) {
        ORB_BUILD_PART(plan) {
            orb_kit_row_populate_switch(*row, config->checked);
        }
    }
    if (config->live_subtitle) {
        ORB_BUILD_PART(plan) {
            orb_kit_row_set_live_text(*row, ORB_KIT_ROW_TEXT_SUBTITLE, config->subtitle, config->live_subtitle);
        }
    }
    if (config->live_value) {
        ORB_BUILD_PART(plan) {
            orb_kit_row_set_live_value(*row, config->value, config->live_value);
        }
    }
    if (config->live_accent) {
        ORB_BUILD_PART(plan) {
            orb_kit_row_set_live_accent(*row, config->accent, orb_kit_accent_ink(config->accent));
        }
    }
}

bool orb_screen_kit_row(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t **row,
    const orb_kit_row_config_t *config)
{
    row_build(plan, list, row, config);
    return !plan || !plan->yielded;
}

static void list_finish(orb_build_plan_t *plan, lv_obj_t *list, int pad_bottom)
{
    ORB_BUILD_PART(plan) {
        lv_obj_set_style_pad_bottom(list, pad_bottom, 0);
        if (plan && orb_build_active()) orb_kit_list_apply_deferred(list);
        else orb_kit_list_apply(list);
        orb_kit_scroll_arc_attach(list);
    }
}

static void prepare(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t *title)
{
    ORB_BUILD_PART(plan) {
        if (plan && orb_build_active()) orb_build_cost(ORB_BUILD_RASTER);
        while (!orb_kit_rim_prepare_step(title)) {
            if (plan && orb_build_active()) { orb_build_plan_repeat(plan); return; }
        }
    }
    ORB_BUILD_PART(plan) {
        if (plan && orb_build_active()) orb_build_cost(ORB_BUILD_ROW_RASTER);
        while (!orb_round_list_admit_step_now(list)) {
            if (plan && orb_build_active()) { orb_build_plan_repeat(plan); return; }
        }
    }
}

bool orb_screen_kit_prepare(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t *title)
{
    prepare(plan, list, title);
    return !plan || !plan->yielded;
}

bool orb_screen_kit_finish(orb_build_plan_t *plan, lv_obj_t *list,
    lv_obj_t *title, int pad_bottom)
{
    if (list) list_finish(plan, list, pad_bottom);
    if (plan && plan->yielded) return false;
    prepare(plan, list, title);
    return !plan || !plan->yielded;
}

static void state_build(orb_build_plan_t *plan, lv_obj_t *parent, lv_obj_t **state,
    unsigned *phase, const orb_kit_state_config_t *config)
{
    ORB_BUILD_PART(plan) {
        while (!orb_kit_state_create_step(parent, config, state, phase)) {
            if (plan && orb_build_active()) { orb_build_plan_repeat(plan); return; }
        }
    }
}

bool orb_screen_kit_state(orb_build_plan_t *plan, lv_obj_t *parent, lv_obj_t **state,
    unsigned *phase, const orb_kit_state_config_t *config)
{
    state_build(plan, parent, state, phase, config);
    return !plan || !plan->yielded;
}
