#include "orb_game_view_private.h"

#include <stdint.h>
#include <string.h>

static lv_obj_t *action_button(orb_game_view_t *v, const char *value, int action, bool primary)
{
    lv_obj_t *obj = primary ? orb_kit_button_primary_create(v->root, value, game_accent(v->kind)) :
        orb_kit_button_secondary_create(v->root, value);
    lv_obj_set_user_data(obj, (void *)(intptr_t)action);
    lv_obj_add_event_cb(obj, game_clicked, LV_EVENT_CLICKED, v);
    return obj;
}

/* Kit ink is immutable. Only visible reading-scene captions need replacing;
 * live play never creates an action or prepares its hidden font raster. */
void game_action_content(orb_game_view_t *v, lv_obj_t **slot,
                         const char *caption, int action, bool primary)
{
    if (!*slot) return;
    if (strcmp(orb_kit_button_get_text(*slot), caption)) {
        lv_obj_delete(*slot);
        *slot = action_button(v, caption, action, primary);
        orb_glass_set_amount(*slot, 0);
        lv_obj_set_hidden(*slot, true);
    }
    lv_obj_set_user_data(*slot, (void *)(intptr_t)action);
}

static void controls_changed(lv_event_t *event)
{
    orb_game_view_t *v = lv_event_get_user_data(event);
    if (v->callback) v->callback(ORB_GAME_CONTROLS, 0, 0, v->context);
}

static void scene_settings(orb_game_view_t *v, game_scene_t scene)
{
    if (!game_tilt(v->kind)) return;
    if (v->kind == ORB_GAME_MARBLE && (scene == SCENE_START || scene == SCENE_END) && !v->garden) {
        v->garden = orb_kit_disc_create(v->root, ORB_KIT_DISC_KIND_MINI,
            ORB_KIT_NEUTRAL_GLASS, ORB_KIT_GREY, ORB_ICON_STAR);
        game_place(v->garden, 365, 101);
        lv_obj_set_user_data(v->garden, (void *)(intptr_t)ORB_GAME_GARDEN);
        lv_obj_add_event_cb(v->garden, game_clicked, LV_EVENT_CLICKED, v);
    }
    if (scene != SCENE_PAUSE || v->settings_list) return;
    v->settings_list = game_plain(v->root);
    lv_obj_set_size(v->settings_list, 466, ORB_KIT_ROW_H);
    lv_obj_set_y(v->settings_list, 184);
    lv_obj_set_clickable(v->settings_list, false);
    /* HIG §7: input choice remains the same named native row on Pause. */
    v->settings = game_plain(v->settings_list);
    lv_obj_set_style_radius(v->settings, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(v->settings, ORB_GRAY6, 0);
    lv_obj_set_style_bg_opa(v->settings, LV_OPA_COVER, 0);
    lv_obj_set_clickable(v->settings, true);
    orb_kit_press_apply(v->settings);
    v->settings_icon = orb_kit_disc_create(v->settings, ORB_KIT_DISC_KIND_ROW,
        ORB_KIT_ACCENT_FILL, game_accent(v->kind), ORB_ICON_HAND_TAP);
    lv_obj_set_clickable(v->settings_icon, false);
    v->settings_label = game_text(v->settings, "Touch controls", 0, 0, 240, ORB_TEXT_FOOTNOTE2);
    lv_obj_set_style_text_align(v->settings_label, LV_TEXT_ALIGN_LEFT, 0);
    v->controls_track = orb_kit_switch_create(v->settings, false, game_accent(v->kind));
    lv_obj_add_event_cb(v->settings, controls_changed, LV_EVENT_CLICKED, v);
    lv_obj_add_event_cb(v->controls_track, controls_changed, LV_EVENT_VALUE_CHANGED, v);
}

static void scene_actions(orb_game_view_t *v, game_scene_t scene)
{
    if (scene != SCENE_PLAY && scene != SCENE_END && !v->primary) {
        const char *caption = scene == SCENE_START ? "Play" : scene == SCENE_PAUSE ? "Resume" :
            scene == SCENE_GARDEN ? "Done" : v->stage + 1u == ORB_MARBLE_STAGES ? "Finish" : "Next stage";
        v->primary = action_button(v, caption, ORB_GAME_START, true);
    }
    if (scene == SCENE_PAUSE && v->kind != ORB_GAME_BEADS && !v->finish)
        v->finish = action_button(v, "End round", ORB_GAME_FINISH, false);
    if ((scene == SCENE_PAUSE || scene == SCENE_END) && !v->done)
        v->done = action_button(v, scene == SCENE_PAUSE ? "Exit" : "Done", ORB_GAME_CLOSE, false);
    if (scene == SCENE_END && !v->replay)
        v->replay = action_button(v, "Play again", ORB_GAME_RESTART, true);
}

void game_scene_prepare(orb_game_view_t *v, game_scene_t scene)
{
    unsigned bit = 1u << scene;
    if (v->scenes_ready & bit) return;
    v->scenes_ready |= bit;
    if (scene != SCENE_PLAY) {
        if (!v->detail) v->detail = game_text(v->root, "", 233, 274, 346, ORB_TEXT_FOOTNOTE1);
        if (!v->best && (scene == SCENE_END || scene == SCENE_GARDEN))
            v->best = game_text(v->root, v->best_text, 233, 247, 326, ORB_TEXT_CAPTION2);
    }
    if (scene == SCENE_START && !v->art) {
        v->art = orb_kit_disc_create(v->root, ORB_KIT_DISC_ART, ORB_KIT_ACCENT_FILL, ORB_GRAY6, NULL);
        lv_obj_set_clickable(v->art, false);
        game_place(v->art, 233, ART_Y);
        lv_obj_move_to_index(v->art, 0);
        v->close = orb_kit_disc_create(v->root, ORB_KIT_DISC_KIND_MINI,
            ORB_KIT_NEUTRAL_GLASS, ORB_KIT_GREY, ORB_ICON_X);
        game_place(v->close, 101, 101);
        lv_obj_set_user_data(v->close, (void *)(intptr_t)ORB_GAME_CLOSE);
        lv_obj_add_event_cb(v->close, game_clicked, LV_EVENT_CLICKED, v);
    }
    scene_actions(v, scene);
    scene_settings(v, scene);
    if (scene == SCENE_END && !v->big_score) {
        v->big_score = game_text(v->root, v->big_score_text, 233, 171, 326, ORB_TEXT_TITLE1);
        lv_obj_set_style_text_color(v->big_score, ORB_LABEL, 0);
    }
    if (v->kind == ORB_GAME_POP && scene == SCENE_PLAY && !v->bonus) {
        v->bonus = game_text(v->root, v->bonus_text, 233, 233, 120, ORB_TEXT_FOOTNOTE2);
        lv_obj_set_style_text_color(v->bonus, game_accent(v->kind), 0);
    }
    if (scene == SCENE_START) orb_game_preview(&v->preview, v->kind);
    /* Scene admission happens once. Live frames retain these widgets. */
    for (uint32_t i = 0; i < lv_obj_get_child_count(v->root); ++i) {
        lv_obj_t *child = lv_obj_get_child(v->root, (int32_t)i);
        if (child != v->canvas) lv_obj_set_hidden(child, true);
    }
}
