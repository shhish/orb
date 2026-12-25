#pragma once

#include "orb_kit_pages.h"
#include "orb_build.h"

/* One page recipe, replayed by the screen framework. Base row ink, native
 * switches and live lanes are separate <=8-object operations. The caller
 * keeps handles; strings/configuration are borrowed only for this call. */
bool orb_screen_kit_row(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t **row,
    const orb_kit_row_config_t *config);
bool orb_screen_kit_finish(orb_build_plan_t *plan, lv_obj_t *list,
    lv_obj_t *title, int pad_bottom);

/* Source preparation without list setup or an added scroll indicator. */
bool orb_screen_kit_prepare(orb_build_plan_t *plan, lv_obj_t *list, lv_obj_t *title);
bool orb_screen_kit_state(orb_build_plan_t *plan, lv_obj_t *parent, lv_obj_t **state,
    unsigned *phase, const orb_kit_state_config_t *config);
