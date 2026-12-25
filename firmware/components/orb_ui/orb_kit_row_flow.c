#include "orb_home_profile.h"
#include "orb_kit_row.h"
#include "orb_ui_private.h"
#include <stdlib.h>

#define ROW_LIST_GAP 12

static void *event_state(lv_obj_t *obj, lv_event_cb_t callback)
{
    if (!obj) return NULL;
    for (uint32_t i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_dsc_t *descriptor = lv_obj_get_event_dsc(obj, i);
        if (lv_event_dsc_get_cb(descriptor) == callback) return lv_event_dsc_get_user_data(descriptor);
    }
    return NULL;
}

/* ---- List flow ---------------------------------------------------------------------- */

static void flow_event(lv_event_t *e)
{
    if (lv_event_reclaim(e, sizeof(kit_flow_t))) return;
    if (lv_event_get_code(e) == LV_EVENT_DELETE) orb_ui_free(lv_event_get_user_data(e));
}

static kit_flow_t *flow_find(lv_obj_t *child, bool create)
{
    kit_row_t *state = orb_kit_row_state(child);
    if (state) {
        if (!state->flowed && !create) return NULL;
        state->flowed = true;
        return &state->flow;
    }
    kit_flow_t *flow = event_state(child, flow_event);
    if (flow || !create) return flow;
    flow = orb_ui_alloc(sizeof(*flow));
    if (!flow) return NULL;
    *flow = (kit_flow_t){0};
    if (!lv_obj_add_event_cb(child, flow_event, LV_EVENT_ALL, flow)) {
        orb_ui_free(flow);
        return NULL;
    }
    return flow;
}

typedef struct {
    lv_obj_t *obj;
    int32_t design, style, delta;
    unsigned index;
} kit_flow_item_t;

static int flow_compare(const void *a, const void *b)
{
    /* Child order breaks ties, so the restack is deterministic. */
    const kit_flow_item_t *x = a, *y = b;
    if (x->design != y->design) return x->design < y->design ? -1 : 1;
    return x->index < y->index ? -1 : x->index > y->index;
}

static void grow_event(lv_event_t *e)
{
    if (lv_event_reclaim(e, sizeof(kit_flow_t))) return;
    if (lv_event_get_code(e) == LV_EVENT_DELETE) orb_ui_free(lv_event_get_user_data(e));
}

/* A plain (non-scrolling) stack sized for 84 px steps, such as a reader's
 * choices, grows with its rows instead of clipping the last ones. The growth
 * is recorded like a push, so a return to 72 px rows restores its height. */
static void row_stack_grow(lv_obj_t *list, int32_t shift, int32_t bottom)
{
    int32_t style = lv_obj_get_style_height(list, 0);
    if (lv_obj_is_scrollable(list) || style <= 0 || style >= LV_COORD_MAX) return;
    kit_flow_t *grow = event_state(list, grow_event);
    int32_t applied = grow && grow->placed_style == style ? grow->delta : 0;
    /* Pushed rows move the stack's end; a last row that grew in place
     * overflows it. Either way the stack keeps its trailing row gap. */
    shift = LV_MAX(shift, bottom + ROW_LIST_GAP - (style - applied));
    shift = LV_MAX(0, shift);
    if (!grow && !shift) return;
    if (!grow) {
        grow = orb_ui_alloc(sizeof(*grow));
        if (!grow) return;
        *grow = (kit_flow_t){0};
        if (!lv_obj_add_event_cb(list, grow_event, LV_EVENT_ALL, grow)) { orb_ui_free(grow); return; }
    }
    int32_t height = style - applied + shift;
    if (height != style) lv_obj_set_height(list, height);
    *grow = (kit_flow_t){.delta = shift, .placed_style = height};
}

/* Callers place rows at fixed 84 px steps or below the previous child. A row
 * that grew pushes everything after it down until the 12 px row gap holds;
 * the push is recorded, so a later return to 72 px rows restores the caller's
 * own positions. Lists whose rows all stay 72 px never move. */
void orb_kit_row_restack(lv_obj_t *list)
{
    if (!list) return;
    /* Lazy slots already reserve exact heights and never change cadence. */
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        kit_row_t *row = orb_kit_row_state(lv_obj_get_child(list, i));
        if (row && row->fixed) return;
    }
    orb_home_profile_layout(list);
    unsigned count = lv_obj_get_child_count(list);
    kit_flow_item_t *items = count ? orb_ui_alloc(count * sizeof(*items)) : NULL;
    if (!items) return;
    unsigned used = 0;
    for (unsigned i = 0; i < count; i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (lv_obj_is_floating(child)) continue;
        kit_flow_t *flow = flow_find(child, false);
        int32_t style = lv_obj_get_style_y(child, 0);
        int32_t delta = flow && flow->placed_style == style ? flow->delta : 0;
        items[used++] = (kit_flow_item_t){child, lv_obj_get_y(child) - delta, style, delta, i};
    }
    qsort(items, used, sizeof(*items), flow_compare);
    int32_t shift = 0, floor = INT32_MIN, bottom = 0;
    for (unsigned i = 0; i < used; i++) {
        kit_flow_item_t *item = &items[i];
        int32_t y = item->design + shift;
        if (y < floor) { shift += floor - y; y = floor; }
        int32_t style = item->style - item->delta + shift;
        kit_flow_t *flow = flow_find(item->obj, shift != 0);
        if (style != item->style) lv_obj_set_y(item->obj, style);
        if (flow) *flow = (kit_flow_t){.delta = shift, .placed_style = style};
        int32_t height = lv_obj_get_height(item->obj);
        bool grown = orb_kit_row_state(item->obj) && height > ORB_KIT_ROW_H && !lv_obj_is_hidden(item->obj);
        floor = grown ? y + height + ROW_LIST_GAP : INT32_MIN;
        if (grown) bottom = LV_MAX(bottom, y + height);
    }
    orb_ui_free(items);
    row_stack_grow(list, shift, bottom);
}


int32_t orb_kit_row_next_y(lv_obj_t *list)
{
    orb_home_profile_layout(list);
    int32_t y = 0;
    for (unsigned i = 0; i < lv_obj_get_child_count(list); i++) {
        lv_obj_t *child = lv_obj_get_child(list, i);
        if (lv_obj_is_floating(child)) continue;
        kit_flow_t *flow = flow_find(child, false);
        int32_t delta = flow && flow->placed_style == lv_obj_get_style_y(child, 0) ? flow->delta : 0;
        int32_t height = orb_kit_row_state(child) ? ORB_KIT_ROW_H : lv_obj_get_height(child);
        y = LV_MAX(y, lv_obj_get_y(child) - delta + height + ROW_LIST_GAP);
    }
    return y;
}
