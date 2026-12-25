/* HIG §2.2: missing geometry is absence, never an opaque substitute. Admission
 * keeps B2's leases/worker; this table owns only the layered reveal opacity,
 * leaving the control's material/disabled opacity under its existing owner. */
#include "orb_glass_cache.h"
#include "orb_glass_masks.h"
#include "orb_ui.h"

#define REVEALS 16
#define REVEAL_MS 96u /* leaves up to three patch opportunities within 150 ms */
typedef struct {
    lv_obj_t *obj;
    uint32_t since, version;
    lv_opa_t original;
    bool local, started, done, serial;
} reveal_t;
static reveal_t s_reveals[REVEALS];
static uint32_t s_version;
static bool s_cold;
static uint32_t s_cold_start, s_frame, s_cold_frame;
static bool s_cold_started;
void orb_glass_reveal_frame(void) { s_frame++; }

void orb_glass_open_subtree(lv_obj_t *root) { orb_glass_open_subtree_mode(root, false); }
void orb_glass_reopen_subtree(lv_obj_t *root)
{
    s_cold = true;
    orb_glass_open_subtree_mode(root, true);
    s_cold = false;
}

static bool within(lv_obj_t *object, lv_obj_t *root)
{
    while (object && object != root) object = lv_obj_get_parent(object);
    return object != NULL;
}
static void deleted(lv_event_t *event)
{
    reveal_t *reveal = lv_event_get_user_data(event);
    *reveal = (reveal_t){0};
}
static void restore(reveal_t *reveal)
{
    if (reveal->local) lv_obj_set_style_opa_layered(reveal->obj, reveal->original, 0);
    else lv_obj_remove_local_style_prop(reveal->obj, LV_STYLE_OPA_LAYERED, 0);
    reveal->done = true;
}

void orb_glass_reveal_request(lv_obj_t *obj, bool ready)
{
    reveal_t *free = NULL;
    for (unsigned i = 0; i < REVEALS; i++) {
        if (s_reveals[i].obj == obj) {
            if (ready) return;
            if (!s_reveals[i].done) {
                if (s_cold) {
                    s_reveals[i].serial = true; s_reveals[i].started = false;
                    lv_obj_set_style_opa_layered(obj, LV_OPA_TRANSP, 0);
                    s_reveals[i].version = ++s_version;
                }
                return;
            }
            /* Persistent controls can return after their unleased geometry
             * was evicted. Re-arm without adding another DELETE callback. */
            free = &s_reveals[i];
            break;
        }
        if (!s_reveals[i].obj) free = &s_reveals[i];
    }
    if (ready || lv_obj_is_hidden(obj) || !free) return;
    lv_style_value_t original;
    free->local = lv_obj_get_local_style_prop(obj, LV_STYLE_OPA_LAYERED, &original, 0) == LV_STYLE_RES_FOUND;
    free->original = free->local ? original.num : LV_OPA_COVER;
    if (!free->obj && !lv_obj_add_event_cb(obj, deleted, LV_EVENT_DELETE, free)) return;
    free->obj = obj;
    free->done = free->started = false;
    free->serial = s_cold;
    lv_obj_set_style_opa_layered(obj, LV_OPA_TRANSP, 0);
    free->version = ++s_version;
}

bool orb_glass_reveal_tick(void)
{
    bool active = false;
    for (unsigned i = 0; i < REVEALS; i++) {
        reveal_t *reveal = &s_reveals[i];
        if (!reveal->obj || reveal->done) continue;
        if (!orb_glass_control_ready(reveal->obj)) {
            reveal->started = false;
            lv_obj_set_style_opa_layered(reveal->obj, LV_OPA_TRANSP, 0);
            continue;
        }
        if (!reveal->started) {
            /* One new backdrop per opportunity, including Reduce Motion.
             * Already admitted controls can continue their 96ms ink reveal. */
            if (reveal->serial && s_cold_started &&
                (s_frame == s_cold_frame || lv_tick_get() - s_cold_start < 16)) { active = true; continue; }
            if (reveal->serial) { s_cold_start = lv_tick_get(); s_cold_frame = s_frame; s_cold_started = true; }
            reveal->since = lv_tick_get(); reveal->started = true;
            lv_obj_set_style_opa_layered(reveal->obj, LV_OPA_TRANSP, 0);
        }
        uint32_t elapsed = lv_tick_get() - reveal->since;
        if (orb_ui_reduce_motion() || elapsed >= REVEAL_MS) restore(reveal);
        else {
            lv_opa_t opacity = reveal->original * elapsed / REVEAL_MS;
            if (lv_obj_get_style_opa_layered(reveal->obj, 0) == opacity) { active = true; continue; }
            lv_obj_set_style_opa_layered(reveal->obj, opacity, 0);
            active = true;
        }
        reveal->version = ++s_version;
        lv_obj_invalidate(reveal->obj);
    }
    return active;
}

bool orb_glass_open_ready(lv_obj_t *root)
{
    for (unsigned i = 0; i < REVEALS; i++)
        if (s_reveals[i].obj && !s_reveals[i].done && within(s_reveals[i].obj, root)) return false;
    return true;
}

bool orb_glass_patch_next(lv_obj_t *root, uint32_t *after, lv_area_t *area)
{
    reveal_t *next = NULL;
    for (unsigned i = 0; i < REVEALS; i++) {
        reveal_t *r = &s_reveals[i];
        if (!r->obj || r->version <= *after || !within(r->obj, root)) continue;
        if (!next || r->version < next->version) next = r;
    }
    if (!next) return false;
    *after = next->version;
    lv_obj_get_coords(next->obj, area);
    lv_area_increase(area, SHADOW_PAD + 4, SHADOW_PAD + 4);
    return true;
}

bool orb_glass_reveal_pending(lv_obj_t *obj)
{
    for (unsigned i = 0; i < REVEALS; i++)
        if (s_reveals[i].obj == obj) return !s_reveals[i].done;
    return false;
}
