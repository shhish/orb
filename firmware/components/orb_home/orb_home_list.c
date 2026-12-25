/* Home's rim/list preparation, split to preserve the view size ratchet. */
#include "orb_home_profile.h"
#include "orb_home_view_private.h"

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *object = lv_obj_create(parent);
    lv_obj_remove_style_all(object);
    lv_obj_set_scrollable(object, false); lv_obj_set_clickable(object, false);
    lv_obj_set_event_bubble(object, true);
    return object;
}

lv_obj_t *orb_home_ui_header(orb_home_view_t *v, const char *title)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_HEADER);
    lv_obj_t *label = orb_kit_rim_title_create(v->current.page, title, ORB_KIT_HOME);
    orb_kit_rim_title_set_max_degrees(label, 90); /* one Home rim budget (HIG §3) */
    lv_obj_set_event_bubble(label, true);
    return label;
}
lv_obj_t *orb_home_ui_list(orb_home_view_t *v, int top, int bottom)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_LIST);
    lv_obj_t *list = plain(v->current.page);
    v->current.room_list = list;
    lv_obj_set_pos(list, 0, top);
    lv_obj_set_size(list, ORB_SCREEN_D, bottom - top);
    lv_obj_set_clickable(list, true);
    lv_obj_set_scrollable(list, true);
    lv_obj_set_scroll_dir(list, LV_DIR_VER);
    lv_obj_set_scroll_momentum(list, true);
    lv_obj_set_scrollbar_mode(list, LV_SCROLLBAR_MODE_OFF);
    return list;
}

static void list_finish(lv_obj_t *list, int scroll, bool apply)
{
    ORB_HOME_PROFILE_STAGE(ORB_HOME_PROF_FINISH);
    /* Settings' 78px tail must fit inside the shorter AX3 Rooms viewport;
     * otherwise its final row can never bring both stacked lines into view. */
    int tail = LV_MIN(78, LV_MAX(0, (lv_obj_get_height(list)-orb_home_ui_row_height())/2));
    lv_obj_set_style_pad_bottom(list, LV_MAX(tail, lv_obj_get_style_pad_bottom(list, 0)), 0);
    if (apply) orb_kit_list_apply(list);
    orb_kit_scroll_arc_attach(list);
    orb_home_profile_layout(list);
    lv_obj_scroll_to_y(list, scroll, LV_ANIM_OFF);
    orb_round_list_update(list);
    lv_obj_send_event(list, LV_EVENT_SCROLL, NULL);
    /* HIG §2: dissolve departing content below the fixed Home header and
     * above scene controls/the bezel, rather than cutting a preview's text. */
    orb_scroll_edge_follow(list, 24, 52);
}


void orb_home_ui_list_finish(lv_obj_t *list, int scroll)
{ list_finish(list, scroll, true); }
void orb_home_ui_list_finish_prepared(lv_obj_t *list, int scroll)
{ list_finish(list, scroll, false); }
