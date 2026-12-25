#include "orb_round_list_private.h"
#include "orb_ui_private.h"

static round_list_t *list_state(lv_obj_t *obj)
{
    for (unsigned i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_dsc_t *d = lv_obj_get_event_dsc(obj, i);
        if (lv_event_dsc_get_cb(d) == round_list_event) return lv_event_dsc_get_user_data(d);
    }
    return NULL;
}
unsigned orb_round_list_dot_refs(lv_obj_t *obj, const lv_draw_buf_t *dots)
{
    unsigned refs = 0;
    round_list_t *list = list_state(obj);
    if (list) for (round_chord_row_t *r = list->rows; r; r = r->next)
        for (unsigned i = 0; i < r->count; i++) refs += r->children[i].dots == dots;
    for (unsigned i = 0; i < lv_obj_get_child_count(obj); i++)
        refs += orb_round_list_dot_refs(lv_obj_get_child(obj, i), dots);
    return refs;
}
void orb_round_list_reclaim_event(lv_event_t *e)
{
    if (lv_event_get_current_target(e) != lv_event_get_target(e)) return;
    round_list_t *list = lv_event_get_user_data(e);
    size_t bytes = orb_ui_reclaim_size(list, sizeof(*list)) + lv_mem_get_size(list->prepare_timer);
    for (round_shape_t *s = list->shapes; s; s = s->next) bytes += orb_ui_reclaim_size(s, sizeof(*s));
    for (round_chord_row_t *r = list->rows; r; r = r->next) {
        bytes += orb_ui_reclaim_size(r, sizeof(*r) + r->count * sizeof(r->children[0]) + r->height * sizeof(uint16_t)) +
            orb_ui_reclaim_size(r->pixels, r->bytes) + orb_ui_reclaim_size(r->source_run_index, r->source_run_index_bytes) +
            orb_ui_reclaim_size(r->draw_pose, r->draw_pose_bytes);
        for (unsigned i = 0; i < r->count; i++) bytes += orb_ui_reclaim_size(r->children[i].cut, CHORD_TEXT_BUCKETS * r->children[i].lines * sizeof(uint16_t));
        for (unsigned i = 0; i < r->count; i++) orb_round_text_reclaim(e, r->children[i].dots);
    }
    (void)lv_event_reclaim(e, bytes);
}
