#include "orb_glass_private.h"
#include "orb_ui_private.h"
bool orb_glass_reclaim(lv_event_t *e, glass_t *g, glass_t *const *registry, unsigned count, lv_timer_t *timer)
{
    if (lv_event_get_code(e) != LV_EVENT_GET_RECLAIM_SIZE) return false;
    size_t bytes = orb_ui_reclaim_size(g, sizeof(*g)) + orb_ui_reclaim_size(g->backdrop, g->backdrop_capacity) + lv_display_reclaim_callbacks(e, lv_obj_get_display(g->obj), g);
#if defined(CONFIG_ORB_RENDER_FUSED_GLASS) && CONFIG_ORB_RENDER_FUSED_GLASS
    bytes += g->fused.capacity;
#endif
    (void)lv_event_reclaim(e, bytes);
    lv_reclaim_t *q = lv_event_get_param(e);
    unsigned owned = 0;
    for (unsigned i = 0; i < count; i++) {
        lv_obj_t *p = registry[i]->obj;
        while (p && p != q->root) p = lv_obj_get_parent(p);
        owned += p != NULL;
    }
    if (owned == count) lv_event_reclaim_shared(e, timer, lv_mem_get_size(timer));
    return true;
}
