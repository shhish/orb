/* Landing build continuation. The kit stays the single source of row pixels;
 * its public operations separate geometry, immutable ink and live lanes. */
static void landing_geometry(orb_home_view_t *v)
{
    lv_obj_t *list = v->current.room_list;
    lv_obj_t *first = v->current.room_rows[0], *last = lv_obj_get_child(list, v->build_count - 1);
    int height = lv_obj_get_height(first);
    int pad = LV_MAX(0, 233 - ROOMS_LIST_TOP - height / 2);
    lv_obj_set_style_pad_top(list, pad, 0);
    lv_obj_set_style_pad_bottom(list, LV_MAX(0, ROOMS_LIST_BOTTOM - 233 - lv_obj_get_height(last) / 2), 0);
    if (v->model->room_count > 1) {
        int pitch = lv_obj_get_style_y(v->current.room_rows[1], 0) - lv_obj_get_style_y(first, 0);
        int rest_top = LV_MAX(ROOMS_REST_TOP_MIN, 233 - height / 2 - pitch);
        v->current.rooms_rest = LV_MAX(0, ROOMS_LIST_TOP + pad - rest_top);
    }
    orb_home_profile_layout(list);
    int scroll = v->rooms_scroll ? LV_MAX(0, v->rooms_scroll) : v->current.rooms_rest;
    lv_obj_scroll_to_y(list, scroll, LV_ANIM_OFF);
    orb_home_profile_layout(list);
    lv_area_t viewport; lv_obj_get_coords(list, &viewport);
    v->build_first = v->build_count; v->build_last = 0;
    for (unsigned i = 0; i < v->build_count; i++) {
        lv_area_t area; lv_obj_get_coords(lv_obj_get_child(list, i), &area);
        if (area.y2 < viewport.y1 || area.y1 > viewport.y2) continue;
        v->build_first = LV_MIN(v->build_first, i); v->build_last = i;
    }
    if (v->build_first) v->build_first--;
    if (v->build_last + 1 < v->build_count) v->build_last++;
    v->build_index = v->build_first;
}

bool orb_home_rooms_step(orb_home_view_t *v)
{
    lv_obj_t *list = v->current.room_list;
    switch (v->build_phase) {
    case 3:
        if (!orb_home_ui_ready(v->model) || !v->model->room_count) {
            /* Empty/offline is a small fixed tree, with no list or sources. */
            orb_home_status_t status = orb_home_status_home(v->model);
            const char *title = orb_home_ui_ready(v->model) ? "No rooms" : orb_home_status_text(status);
            const char *detail = status == ORB_HOME_STATUS_OFFLINE ? "Connect your Mac to load Home." :
                status == ORB_HOME_STATUS_UNAVAILABLE ? "Your Mac can't reach Home right now." :
                orb_home_ui_ready(v->model) ? "Add rooms in the Home app." : NULL;
            orb_home_ui_state(v, status == ORB_HOME_STATUS_OFFLINE ? ORB_ICON_DESKTOP : ORB_ICON_HOUSE, title, detail);
            v->build_phase = 12;
            break;
        }
        orb_home_summary_prepare(v);
        list = orb_home_ui_list(v, ROOMS_LIST_TOP, ROOMS_LIST_BOTTOM);
        lv_obj_set_user_data(list, "rooms:list");
        v->current.landing = true;
        v->build_measure = orb_kit_row_measure_begin(list);
        v->build_count = v->model->room_count + orb_home_rooms_has_climate(v->model) + orb_home_rooms_has_scenes(v->model);
        v->build_index = 0;
        /* Install the compositor on an empty tree. Applying after population
         * would synchronously capture every visible source in this callback. */
        orb_kit_list_apply(list);
        orb_round_list_admit_begin(list);
        v->build_phase++;
        break;
    case 4:
        reserve_row(v, list, v->build_index++);
        if (v->build_index == v->build_count) v->build_phase++;
        break;
    case 5:
        lv_obj_delete(v->build_measure); v->build_measure = NULL;
        landing_geometry(v);
        v->build_phase++;
        break;
    case 6: {
        char name[33]; orb_kit_row_config_t config = row_config(v, v->build_index, name);
        config.full_title = false; config.live_subtitle = config.live_value = NULL;
        orb_kit_row_populate(lv_obj_get_child(list, v->build_index), &config);
        v->build_phase++;
        break;
    }
    case 7:
        if (v->build_index < v->model->room_count)
            orb_kit_row_show_full_title(lv_obj_get_child(list, v->build_index), ORB_TEXT_REGULAR);
        v->build_phase++;
        break;
    case 8: {
        char name[33]; orb_kit_row_config_t config = row_config(v, v->build_index, name);
        project_row(v, v->build_index, lv_obj_get_child(list, v->build_index), config);
        if (++v->build_index <= v->build_last) v->build_phase = 6;
        else v->build_phase++;
        break;
    }
    case 9:
        /* Admission releases the lazy idle clock only after source recovery
         * and the first composed plane; it cannot build behind a scaffold. */
        v->lazy_pending = true;
        v->build_phase++;
        break;
    case 10: {
        int scroll = v->rooms_scroll ? LV_MAX(0, v->rooms_scroll) : v->current.rooms_rest;
        orb_home_ui_list_finish_prepared(list, scroll);
        v->build_phase++;
        break;
    }
    case 11:
        if (orb_home_sources_step(list)) v->build_phase++;
        break;
    default: break;
    }
    return v->build_phase >= 12;
}
