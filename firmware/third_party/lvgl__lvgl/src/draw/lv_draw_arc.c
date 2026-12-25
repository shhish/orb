/**
 * @file lv_draw_arc.c
 *
 */

/*********************
 *      INCLUDES
 *********************/

#include "lv_draw_private.h"
#include "../misc/lv_area_private.h"
#include <math.h>

/*********************
 *      DEFINES
 *********************/

/**********************
 *      TYPEDEFS
 **********************/

/**********************
 *  STATIC PROTOTYPES
 **********************/

/**********************
 *  STATIC VARIABLES
 **********************/

/**********************
 *      MACROS
 **********************/

/**********************
 *   GLOBAL FUNCTIONS
 **********************/

void lv_draw_arc_dsc_init(lv_draw_arc_dsc_t * dsc)
{
    LV_CHECK_ARG(dsc != NULL, return);

    lv_memzero(dsc, sizeof(lv_draw_arc_dsc_t));
    dsc->width = 1;
    dsc->opa = LV_OPA_COVER;
    dsc->color = lv_color_black();
    dsc->base.dsc_size = sizeof(lv_draw_arc_dsc_t);
}

lv_draw_arc_dsc_t * lv_draw_task_get_arc_dsc(lv_draw_task_t * task)
{
    LV_CHECK_ARG(task != NULL, return NULL);

    return task->type == LV_DRAW_TASK_TYPE_ARC ? (lv_draw_arc_dsc_t *)task->draw_dsc : NULL;
}

void lv_draw_arc(lv_layer_t * layer, const lv_draw_arc_dsc_t * dsc)
{
    LV_CHECK_ARG(layer != NULL, return);
    LV_CHECK_ARG(dsc != NULL, return);

    if(dsc->opa <= LV_OPA_MIN) return;
    if(dsc->width == 0) return;
    if(dsc->start_angle == dsc->end_angle) return;

    LV_PROFILER_DRAW_BEGIN;
    lv_area_t a;
    a.x1 = dsc->center.x - dsc->radius;
    a.y1 = dsc->center.y - dsc->radius;
    a.x2 = dsc->center.x + dsc->radius - 1;
    a.y2 = dsc->center.y + dsc->radius - 1;

    if(dsc->base.drop_shadow_opa) {
        lv_layer_t * ds_layer = lv_draw_layer_create_drop_shadow(layer, &dsc->base, &a);
        LV_ASSERT_NULL(ds_layer);
        lv_draw_arc_dsc_t ds_dsc = *dsc;
        ds_dsc.base.drop_shadow_opa = 0; /*Disable drop shadow so rendering below will render plain arc*/
        lv_draw_arc(ds_layer, &ds_dsc);
        lv_draw_layer_finish_drop_shadow(ds_layer, &dsc->base);
    }

    /* ORB PATCH: queue a partial arc only where it can have pixels. The SW
     * renderer already clips to this bounding box and rebuilds the circle from
     * centre/radius, so pixels are identical; a short rim indicator no longer
     * enters, and serialises behind, every band of its full-circle square. */
    lv_area_t task_area = a;
    lv_value_precise_t start_norm = dsc->start_angle;
    lv_value_precise_t end_norm = dsc->end_angle;
    while(start_norm < 0.0f) { start_norm += 360.0f; end_norm += 360.0f; }
    while(start_norm >= 360.0f) { start_norm -= 360.0f; end_norm -= 360.0f; }
    bool is_full_ring = (dsc->img_src == NULL && (start_norm + 360.0f == end_norm));
    if(!is_full_ring) {
        int32_t width = dsc->width > dsc->radius ? dsc->radius : dsc->width;
        lv_area_t arc_area;
        lv_draw_arc_get_area(dsc->center.x, dsc->center.y, dsc->radius, dsc->start_angle, dsc->end_angle,
                             width, dsc->rounded, &arc_area);
        if(!lv_area_intersect(&task_area, &a, &arc_area)) {
            LV_PROFILER_DRAW_END;
            return;
        }
    }

    lv_draw_task_t * t = lv_draw_add_task(layer, &task_area, LV_DRAW_TASK_TYPE_ARC);

    lv_memcpy(t->draw_dsc, dsc, sizeof(*dsc));

    lv_draw_finalize_task_creation(layer, t);

    LV_PROFILER_DRAW_END;
}

static inline bool angle_in_sweep_deg(int32_t a, int32_t s, int32_t e)
{
    if(s <= e) return a >= s && a <= e;
    return a >= s || a <= e;
}

void lv_draw_arc_get_area(int32_t x, int32_t y, uint16_t radius,  lv_value_precise_t start_angle,
                          lv_value_precise_t end_angle,
                          int32_t w, bool rounded, lv_area_t * area)
{
    LV_CHECK_ARG(area != NULL, return);

    int32_t rout = radius;

    /*Guard: radius too small for stroke width — return outer-radius bounding box*/
    if(radius <= w) {
        area->x1 = x - rout;
        area->y1 = y - rout;
        area->x2 = x + rout;
        area->y2 = y + rout;
        return;
    }

    /*Special case: full arc*/
    lv_value_precise_t s_norm = start_angle;
    lv_value_precise_t e_norm = end_angle;
    while(s_norm < 0.0f) { s_norm += 360.0f; e_norm += 360.0f; }
    while(s_norm >= 360.0f) { s_norm -= 360.0f; e_norm -= 360.0f; }
    if(s_norm + 360.0f == e_norm) {
        area->x1 = x - rout;
        area->y1 = y - rout;
        area->x2 = x + rout;
        area->y2 = y + rout;
        return;
    }

    lv_value_precise_t start_norm = lv_arc_normalise_angle(start_angle);
    lv_value_precise_t end_norm = lv_arc_normalise_angle(end_angle);
    int32_t s = (int32_t)floorf(start_norm);
    int32_t e = (int32_t)floorf(end_norm);

    int32_t rin = radius - w;
    int32_t rmid = radius - w / 2;
    int32_t extra = rounded ? (w / 2 + 2) : 1;

    /* Compute endpoints */
    int32_t sx_out = x + ((lv_trigo_sin(s + 90) * rout) >> LV_TRIGO_SHIFT);
    int32_t sy_out = y + ((lv_trigo_sin(s) * rout) >> LV_TRIGO_SHIFT);
    int32_t sx_in  = x + ((lv_trigo_sin(s + 90) * rin) >> LV_TRIGO_SHIFT);
    int32_t sy_in  = y + ((lv_trigo_sin(s) * rin) >> LV_TRIGO_SHIFT);
    int32_t sx_mid = x + ((lv_trigo_sin(s + 90) * rmid) >> LV_TRIGO_SHIFT);
    int32_t sy_mid = y + ((lv_trigo_sin(s) * rmid) >> LV_TRIGO_SHIFT);

    int32_t ex_out = x + ((lv_trigo_sin(e + 90) * rout) >> LV_TRIGO_SHIFT);
    int32_t ey_out = y + ((lv_trigo_sin(e) * rout) >> LV_TRIGO_SHIFT);
    int32_t ex_in  = x + ((lv_trigo_sin(e + 90) * rin) >> LV_TRIGO_SHIFT);
    int32_t ey_in  = y + ((lv_trigo_sin(e) * rin) >> LV_TRIGO_SHIFT);
    int32_t ex_mid = x + ((lv_trigo_sin(e + 90) * rmid) >> LV_TRIGO_SHIFT);
    int32_t ey_mid = y + ((lv_trigo_sin(e) * rmid) >> LV_TRIGO_SHIFT);

    int32_t min_x = LV_MIN4(sx_out, sx_in, ex_out, ex_in);
    int32_t max_x = LV_MAX4(sx_out, sx_in, ex_out, ex_in);
    int32_t min_y = LV_MIN4(sy_out, sy_in, ey_out, ey_in);
    int32_t max_y = LV_MAX4(sy_out, sy_in, ey_out, ey_in);

    if(rounded) {
        min_x = LV_MIN3(min_x, sx_mid - extra, ex_mid - extra);
        max_x = LV_MAX3(max_x, sx_mid + extra, ex_mid + extra);
        min_y = LV_MIN3(min_y, sy_mid - extra, ey_mid - extra);
        max_y = LV_MAX3(max_y, sy_mid + extra, ey_mid + extra);
    } else {
        min_x -= 1;
        max_x += 1;
        min_y -= 1;
        max_y += 1;
    }

    /* Check cardinal directions */
    if(angle_in_sweep_deg(0, s, e)) {
        max_x = x + rout + (rounded ? 1 : 0);
    }
    if(angle_in_sweep_deg(90, s, e)) {
        max_y = y + rout + (rounded ? 1 : 0);
    }
    if(angle_in_sweep_deg(180, s, e)) {
        min_x = x - rout - (rounded ? 1 : 0);
    }
    if(angle_in_sweep_deg(270, s, e)) {
        min_y = y - rout - (rounded ? 1 : 0);
    }

    /* Clamp to outer bounding box */
    area->x1 = LV_MAX(min_x, x - rout - extra);
    area->y1 = LV_MAX(min_y, y - rout - extra);
    area->x2 = LV_MIN(max_x, x + rout + extra);
    area->y2 = LV_MIN(max_y, y + rout + extra);
}

/**********************
 *   STATIC FUNCTIONS
 **********************/
