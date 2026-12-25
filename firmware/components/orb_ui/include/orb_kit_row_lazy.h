#pragma once
#include "orb_kit.h"

/* Stable slots retain geometry, semantic data, event handlers and child/focus
 * order. The caller populates a slot once, using orb_kit_row_populate(). All
 * slots must be reserved before start; only this list owns its timer/state. */
typedef int32_t (*orb_kit_lazy_measure_t)(void *context, unsigned index);
typedef void (*orb_kit_lazy_build_t)(void *context, unsigned index, lv_obj_t *slot);
lv_obj_t *orb_kit_lazy_list_reserve(lv_obj_t *list, int32_t height);
bool orb_kit_lazy_list_start(lv_obj_t *list, orb_kit_lazy_build_t build,
                             orb_kit_lazy_measure_t measure, void *context);
bool orb_kit_lazy_row_ready(lv_obj_t *slot);

/* Prepared-row builder and exact geometry for lazy list clients. */
lv_obj_t *orb_kit_row_populate(lv_obj_t *row, const orb_kit_row_config_t *config);
/* Caller owns and deletes the floating scratch subtree after its build job. */
lv_obj_t *orb_kit_row_measure_begin(lv_obj_t *list);
int32_t orb_kit_row_measure_cached(lv_obj_t *scratch, const orb_kit_row_config_t *config);
int32_t orb_kit_row_measure(lv_obj_t *list, const orb_kit_row_config_t *config);
