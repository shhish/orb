#include "orb_faces_private.h"
#include "orb_faces_measure.h"
#include "orb_faces_data.h"
#include "orb_kit.h"

void orb_faces_build_meridian(orb_faces_t *v)
{
    /* Clock-specific ticks and hands are content primitives, not another
     * control/ring implementation. All subdial discs/gauges use the kit. */
    for (unsigned batch = 0; batch < 10; batch++) ORB_BUILD_PART(v->plan) {
        for (unsigned i = batch * 6; i < batch * 6 + 6; i++) {
            bool hour = i % 5 == 0;
            orb_faces_polar(&v->ticks[i][0], i * 6.f, hour ? 204 : 212);
            orb_faces_polar(&v->ticks[i][1], i * 6.f, 220);
            lv_obj_t *tick = orb_faces_clock_line(v->content, v->ticks[i], hour ? 5 : 2,
                hour ? ORB_LABEL : ORB_KIT_SECONDARY);
            lv_obj_set_style_line_opa(tick, hour ? (v->always_on ? 184 : LV_OPA_COVER) :
                (v->always_on ? 64 : 89), 0);
        }
    }
    int widths[] = {11, 7, 3};
    bool valid = orb_faces_clock_valid(v->snapshot.now);
    for (unsigned i = 0; i < (v->always_on ? 2u : 3u) && valid; i++) ORB_BUILD_PART(v->plan) {
        v->hands[i] = orb_faces_clock_line(v->content, v->hand_points[i], widths[i],
                                  i == 2 ? orb_faces_accent(v) : ORB_LABEL);
    }
    ORB_BUILD_PART(v->plan) {
        orb_faces_hands_update(v);
        if (!valid) v->summary = orb_faces_build_text(v, v->content, "Set time", 233, 233, 122,
                                     ORB_TEXT_FOOTNOTE2, ORB_LABEL, "clock-text");
        /* HIG §7 + the owner's hard non-overlap rule: hands pass behind opaque
         * subdial content. The reference's exposed crossings cannot ship. */
    }
    orb_faces_build_complication(v, 0, (orb_face_provider_t)v->prefs.meridian_slot[0], 233, 128, false);
    if (v->plan && v->plan->yielded) return;
    orb_faces_build_complication(v, 1, (orb_face_provider_t)v->prefs.meridian_slot[1], 128, 233, false);
    if (v->plan && v->plan->yielded) return;
    orb_faces_build_complication(v, 2, (orb_face_provider_t)v->prefs.meridian_slot[2], 338, 233, false);
    if (v->plan && v->plan->yielded) return;
    orb_faces_build_complication(v, 3, (orb_face_provider_t)v->prefs.meridian_slot[3], 233, 338, false);
    if (v->plan && v->plan->yielded) return;
    /* The shared offline cue (polish #15). Orb/Activity carry it in their
     * text lanes; the analog dial's only free lane is above the top subdial. */
    ORB_BUILD_PART(v->plan) {
        v->offline = orb_faces_build_text(v, v->content, "Mac offline", 233, 62, 200, ORB_TEXT_FOOTNOTE2, ORB_KIT_SECONDARY, "offline-text");
        lv_obj_set_style_text_opa(v->offline, ORB_KIT_SECONDARY_OPA, 0);
        /* Like the subdials, an opaque chip: the hands pass behind the words. */
        lv_obj_set_width(v->offline, orb_faces_text_width(v->offline, "Mac offline") + 24);
        orb_faces_at(v->offline, 233, 62);
        lv_obj_set_style_bg_color(v->offline, ORB_GRAY6, 0);
        lv_obj_set_style_bg_opa(v->offline, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(v->offline, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_hidden(v->offline, v->snapshot.online);
        if (v->always_on) {
            lv_obj_t *lock = orb_faces_build_text(v, v->content, ORB_ICON_LOCK, 233, 411, 56, ORB_TEXT_FOOTNOTE1,
                                  ORB_KIT_SECONDARY, "lock-text");
            lv_obj_set_style_text_opa(lock, ORB_KIT_SECONDARY_OPA, 0);
        }
    }
}

void orb_faces_build_activity(orb_faces_t *v)
{
    for (unsigned i = 0; i < 3; i++) ORB_BUILD_PART(v->plan) {
        orb_face_complication_t data;
        orb_faces_complication(v, (orb_face_provider_t)v->prefs.activity_slot[i], &data);
        v->activity[i] = orb_kit_ring_create(v->content, 213 - 20 * (int)i, 14, data.accent);
        int percent = data.percent;
        lv_obj_set_style_arc_color(v->activity[i], data.accent, LV_PART_MAIN);
        lv_obj_set_style_arc_color(v->activity[i], data.accent, LV_PART_INDICATOR);
        orb_kit_ring_set_value(v->activity[i], percent < 0 ? 0 : percent, false);
        v->activity_target[i] = LV_MAX(0, percent);
        v->activity_known[i] = percent >= 0;
        orb_faces_ring_ink(v->activity[i], v->always_on && !v->artwork_scale, data.stale);
        orb_faces_build_remember(v, v->activity[i], "rim-ring");
    }
    char weekday[24], day[8], clock[16];
    orb_faces_day_parts(&v->snapshot, weekday, sizeof(weekday), day, sizeof(day), clock, sizeof(clock));
    orb_faces_weekday_short(weekday);
    /* Date is content inside the three gauges, as in FaceActivity. A rim title
     * on the kit's inset176 baseline would cross the innermost173 gauge. */
    ORB_BUILD_PART(v->plan) {
        v->date = orb_faces_build_text(v, v->content, weekday, 207, 132, 82, ORB_TEXT_FOOTNOTE1, ORB_KIT_DATE, "date-text");
        v->day_label = orb_faces_build_text(v, v->content, day, 278, 132, 48, ORB_TEXT_FOOTNOTE1, ORB_LABEL, "date-text");
    }
    ORB_BUILD_PART(v->plan) { orb_faces_build_clock(v, v->content, clock, 211, true, 310, true); }
    ORB_BUILD_PART(v->plan) {
        v->summary = orb_faces_build_text(v, v->content, "", 233, 290, 1, ORB_TEXT_FOOTNOTE1, ORB_LABEL, "working-text");
        v->weather = orb_faces_build_text(v, v->content, "", 233, 290, 1, ORB_TEXT_FOOTNOTE1, ORB_KIT_SECONDARY, "weather-text");
    }
    for (unsigned i = 0; i < 3; i++) ORB_BUILD_PART(v->plan) {
        v->legend[i] = orb_faces_build_text(v, v->content, "", 233, 333, 1, ORB_TEXT_FOOTNOTE2, ORB_LABEL, "legend-text");
        lv_label_set_long_mode(v->legend[i], LV_LABEL_LONG_MODE_CLIP);
    }
    ORB_BUILD_PART(v->plan) {
        lv_label_set_long_mode(v->summary, LV_LABEL_LONG_MODE_CLIP);
        lv_label_set_long_mode(v->weather, LV_LABEL_LONG_MODE_CLIP);
        v->summary_text[0] = v->weather_text[0] = '\0';
        for (unsigned i = 0; i < 3; i++) v->legend_text[i][0] = '\0';
        orb_faces_activity_text_update(v);
        if (v->always_on) orb_faces_build_text(v, v->content, ORB_ICON_LOCK, 233, 370, 40, ORB_TEXT_FOOTNOTE2, ORB_KIT_SECONDARY, "lock-text");
    }
}

