#include "orb_voice_host.h"
#include "orb_page.h"
#include "orb_build.h"
#include "orb_settings_host.h"
#include "orb_workspace_page.h"
#include "orb_kit_effects.h"
#include "orb_home_host.h"
#include "orb_neighbour.h"
#include "orb_place_view.h"
#include "orb_kit.h"
#include "orb_kit_pages.h"
#include "orb_kit_shell_controls.h"
#include "orb_ui.h"
#include "orb_feedback.h"
#include "orb_receipt.h"
#include "orb_system_copy.h"
#include "src/draw/lv_draw_private.h"
#include "src/misc/lv_event_private.h"
#include <string.h>

static bool plain_canvas(lv_obj_t *obj)
{
    if (!lv_obj_check_type(obj, &lv_obj_class) || lv_obj_get_style_blur_backdrop(obj, 0) ||
        lv_obj_get_style_blur_radius(obj, 0) || lv_obj_get_style_bg_image_src(obj, 0) ||
        lv_obj_get_style_bg_grad_dir(obj, 0) != LV_GRAD_DIR_NONE || lv_obj_get_style_bg_grad(obj, 0) ||
        lv_obj_get_style_border_width(obj, 0) || lv_obj_get_style_outline_width(obj, 0) ||
        lv_obj_get_style_shadow_width(obj, 0) || lv_obj_get_style_drop_shadow_radius(obj, 0) ||
        lv_obj_get_style_clip_corner(obj, 0) || lv_obj_is_overflow_visible(obj) ||
        lv_obj_get_style_transform_width(obj, 0) || lv_obj_get_style_transform_height(obj, 0) ||
        lv_obj_get_style_transform_rotation(obj, 0) ||
        lv_obj_get_style_transform_skew_x(obj, 0) || lv_obj_get_style_transform_skew_y(obj, 0) ||
        lv_obj_get_style_translate_x(obj, 0) || lv_obj_get_style_translate_y(obj, 0) ||
        lv_obj_get_style_transform_scale_x(obj, 0) != LV_SCALE_NONE ||
        lv_obj_get_style_transform_scale_y(obj, 0) != LV_SCALE_NONE ||
        lv_obj_get_style_bitmap_mask_src(obj, 0) || lv_obj_get_style_color_filter_dsc(obj, 0) ||
        lv_obj_get_style_recolor_opa(obj, 0) || lv_obj_get_style_blend_mode(obj, 0) != LV_BLEND_MODE_NORMAL ||
        lv_obj_get_style_opa(obj, 0) != LV_OPA_COVER || lv_obj_get_style_opa_layered(obj, 0) != LV_OPA_COVER)
        return false;
    /* A callback can paint over a nominally black style, including kit glass. */
    for (unsigned i = 0; i < lv_obj_get_event_count(obj); i++) {
        lv_event_code_t code = lv_obj_get_event_dsc(obj, i)->filter & ~LV_EVENT_PREPROCESS;
        if (code == LV_EVENT_ALL || (code >= LV_EVENT_DRAW_MAIN_BEGIN && code <= LV_EVENT_DRAW_POST_END))
            return false;
    }
    return true;
}

static bool page_black_canvas(lv_obj_t *page)
{
    for (lv_obj_t *obj = page, *parent; (parent = lv_obj_get_parent(obj)); obj = parent) {
        if (!plain_canvas(parent)) return false;
        for (int32_t i = lv_obj_get_index(obj) - 1; i >= 0; i--)
            if (!lv_obj_is_hidden(lv_obj_get_child(parent, i))) return false;
        if (lv_obj_get_style_bg_opa(parent, 0) == LV_OPA_COVER)
            return lv_color_eq(lv_obj_get_style_bg_color(parent, 0), lv_color_black()) &&
                lv_obj_get_style_radius(parent, 0) == 0;
    }
    return false;
}

static void page_background(lv_event_t *event)
{
    lv_obj_t *page = lv_event_get_target_obj(event);
    /* Production admission/motion keeps native opaque coverage. In particular
     * do not walk the source tree for every band of a moving page. */
    if (lv_obj_get_style_bg_opa(page, 0) == LV_OPA_COVER) return;
    lv_layer_t *layer = lv_event_get_layer(event);
    /* A retained source must still hide the candidate below it. Only the
     * bottom page over the shell's black canvas can omit its redundant fill. */
    if (!lv_color_format_has_alpha(layer->color_format) && layer->opa == LV_OPA_COVER &&
        lv_color_eq(lv_obj_get_style_bg_color(page, 0), lv_color_black()) && page_black_canvas(page)) return;
    lv_draw_rect_dsc_t draw;
    lv_draw_rect_dsc_init(&draw);
    draw.base.obj = page;
    draw.bg_color = lv_obj_get_style_bg_color(page, 0);
    lv_area_t area;
    lv_obj_get_coords(page, &area);
    lv_draw_rect(layer, &draw, &area);
}

bool orb_workspace_page_dispose(const orb_workspace_page_hosts_t *hosts, lv_obj_t *page)
{
    if (!orb_settings_host_detach_page(hosts->settings, page)) return false;
    orb_home_host_retain(hosts->home, page, hosts->parking, hosts->surface);
    orb_app_host_detach_page(hosts->home, page);
    for (unsigned i = 0; i < 6; i++) orb_app_host_detach_page(hosts->apps[i], page);
    orb_apps_view_detach(hosts->catalogue, page);
    orb_notifications_host_detach(hosts->notifications, page);
    orb_system_views_detach(hosts->system, page);
    if (!orb_agents_host_detach_page(hosts->agents, page)) return false;
    if (!orb_voice_host_detach_page(hosts->voice, page)) return false;
    (void)orb_neighbour_retain_face(orb_app_host_current(hosts->faces), hosts->parking, hosts->surface);
    orb_app_host_detach_page(hosts->faces, page);
    if (page) lv_obj_delete(page);
    return true;
}

lv_obj_t *orb_workspace_page_candidate(lv_obj_t *root)
{
    lv_obj_t *page = orb_place_layer_create(root);
    lv_obj_set_size(page, 466, 466);
    lv_obj_set_style_bg_color(page, lv_color_black(), 0);
    /* Transparent pages lose LVGL's opaque cover cull. Preserve it throughout
     * admission; a standalone settled canvas can use the guarded skip. */
    if (orb_build_active() || !page_black_canvas(page)) lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    else lv_obj_add_event_cb(page, page_background, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_set_hidden(page, true);
    return page;
}

void orb_workspace_page_body(lv_obj_t *page, lv_obj_t *content, lv_obj_t *heading, lv_obj_t *disc)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(page);) {
        lv_obj_t *obj = lv_obj_get_child(page, i);
        if (obj == heading || obj == content || obj == disc) i++;
        else lv_obj_set_parent(obj, content);
    }
}

void orb_workspace_page_layout(lv_obj_t *root, lv_obj_t *page, lv_obj_t *list,
    lv_obj_t *heading, lv_obj_t *notification, bool contrast, bool settings)
{
    if (contrast) orb_place_increase_contrast(page);
    orb_place_title_lane(heading, notification);
    lv_obj_update_layout(page);
    if (settings) orb_kit_list_refresh(list);
    for (uint32_t i = 0; i < lv_obj_get_child_count(page); i++) {
        lv_obj_t *obj = lv_obj_get_child(page, i);
        if (lv_obj_check_type(obj, &lv_button_class) && (int)(intptr_t)lv_obj_get_user_data(obj) == 100) {
            lv_obj_move_foreground(obj); break;
        }
    }
    /* Settled setters publish old/new bounds, including title visibility and
     * stacking changes. Admission moves whole pages: retain native coverage
     * and the source presentation request instead of scoped settled damage. */
    if (orb_build_active() || lv_obj_is_hidden(page)) {
        lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
        lv_obj_invalidate(root);
    }
}

bool orb_workspace_page_interacting(lv_obj_t *list, lv_obj_t *level, bool shown, bool gesture)
{
    /* Preserve the input owner while a structural replacement is deferred. */
    if (level && lv_obj_has_state(level, LV_STATE_PRESSED)) return true;
    orb_round_list_cache_stats_t cache;
    return shown && list && orb_round_list_cache_stats(list, &cache) && cache.width_table_bytes &&
        (gesture || lv_obj_is_scrolling(list) || orb_round_list_scroll_active(list));
}

bool orb_workspace_page_sliced(orb_shell_surface_t surface, bool navigation)
{
    (void)navigation;
    /* Home owns a source plane; Settings commits a fully prepared candidate
     * before replacing the page. Hiding it would expose its destroyed source. */
    return surface != ORB_SHELL_HOME && !orb_settings_host_surface(surface);
}

bool orb_workspace_apps_preview(orb_nav_compositor_t *compositor, const orb_shell_surface_t *cached,
    const bool *preview, uint64_t generation, bool begin)
{
    if (!compositor) return false;
    for (unsigned slot = 0; slot < ORB_NAV_SNAPSHOT_SLOTS; slot++) {
        if (cached[slot] != ORB_SHELL_APPS || preview[slot] ||
            !orb_nav_compositor_valid(compositor, slot, generation)) continue;
        return !begin || orb_nav_compositor_begin(compositor, ORB_NAV_TRANSITION_BOUNDARY,
            slot, slot, ORB_NAV_DIRECTION_LEFT, NULL, false, false);
    }
    return false;
}

bool orb_workspace_page_holds_band(lv_event_t *event, lv_obj_t *source)
{
    /* Held pixels retain their source route identity until atomic reveal. */
    return source && lv_event_get_code(event) == LV_EVENT_FLUSH_START;
}

void orb_workspace_page_preserve_source(orb_nav_compositor_t *compositor, orb_shell_surface_t surface,
    orb_shell_surface_t *cached, bool *preview, bool valid)
{
    /* A long held build can finish after the normal entrance fence. Preserve
     * its source now, without waiting for an idle neighbour to rebuild it. */
    if (!compositor || !valid || cached[0] != ORB_SHELL_APPS ||
        (surface != ORB_SHELL_FACE && surface != ORB_SHELL_OFFLINE) ||
        !orb_nav_compositor_swap(compositor, 0, 1)) return;
    orb_shell_surface_t previous = cached[0]; cached[0] = cached[1]; cached[1] = previous;
    bool was_preview = preview[0]; preview[0] = preview[1]; preview[1] = was_preview;
}

void orb_workspace_page_feedback(lv_obj_t *page, lv_obj_t *heading, lv_area_t *area)
{
    /* A held candidate has no early heading. Attribute its first visible
     * content at reveal; do not leave profiler response ownership unclaimed. */
    if (lv_area_get_width(area) < 2 || lv_area_get_height(area) < 2)
        lv_obj_get_coords(heading ? heading : page, area);
}

void orb_workspace_page_reveal(lv_obj_t *page, bool catalogue)
{
    if (!page || !lv_obj_is_hidden(page)) return;
    if (catalogue) orb_kit_arrival_complete(page, false);
    lv_obj_set_hidden(page, false);
    /* Named waits could not start while the candidate's ancestor was hidden. */
    orb_kit_breathe_resume(page);
}

void orb_workspace_settings_bind(orb_settings_host_t *settings, lv_obj_t **heading,
    lv_obj_t **list, lv_event_cb_t scroll, void *context)
{
    if (*heading) { lv_obj_delete(*heading); *heading = NULL; }
    orb_screen_visibility(orb_settings_host_current(settings), ORB_VISIBILITY_ACTIVE);
    *list = orb_settings_host_list(settings);
    *heading = orb_settings_host_title(settings);
    if (*list) {
        lv_obj_add_event_cb(*list, scroll, LV_EVENT_SCROLL, context);
        orb_kit_list_refresh(*list);
    }
}

float orb_workspace_page_progress(bool held, float prefix, float drag)
{
    /* The complete source remains the only plane until a cold destination is
     * publishable. Finger motion never reveals a scaffold or partial preview. */
    return orb_nav_compositor_presented_drag(prefix, held ? 0 : drag);
}

bool orb_workspace_voice_bind(orb_voice_host_t *host, lv_obj_t *page,
    lv_obj_t **list, lv_obj_t **heading, int *scroll)
{
    orb_screen_instance_t *screen = orb_voice_host_current(host);
    *list = orb_screen_page_viewport(screen); *heading = orb_screen_page_title(screen);
    if (*heading) lv_obj_set_parent(*heading, page);
    return orb_app_voice_restore_scroll(screen, scroll);
}

void orb_workspace_page_metrics(lv_obj_t *root, const orb_shell_open_metrics_t *open,
    bool preview, bool capture, orb_nav_compositor_t *compositor,
    const orb_neighbour_cache_t *cache, unsigned count, orb_shell_open_metrics_t *out)
{
    const size_t pixels = 466u * 466u * 2u;
    *out = *open;
    out->active |= orb_kit_motion_settling(root);
    out->active |= preview;
    out->retaining_snapshot = capture;
    if (compositor) {
        orb_nav_compositor_stats_t stats = {0};
        orb_nav_compositor_stats(compositor, &stats);
        out->cache_bytes = stats.snapshot_bytes;
        out->cache_entries = (uint32_t)(stats.snapshot_bytes / pixels);
        out->snapshot_captures = stats.captures;
        out->background_prepares = stats.background_prepares;
        out->background_hits = stats.background_hits;
        return;
    }
    for (unsigned i = 0; i < count; i++) {
        if (cache[i].image.data) {
            out->cache_entries++;
            out->cache_bytes += pixels;
        }
    }
}

/* Existing Home/card and active-game fallback capsules share identity policy. */
lv_obj_t *orb_workspace_page_action(lv_obj_t *page, const char *caption,
    const orb_workspace_action_t *config, lv_event_cb_t clicked, void *context)
{
    lv_obj_t *obj = orb_kit_card_action_create(page);
    lv_obj_set_user_data(obj, (void *)(intptr_t)config->action);
    lv_obj_set_event_bubble(obj, true);
    orb_feedback_press(obj, false);
    lv_obj_add_event_cb(obj, clicked, LV_EVENT_CLICKED, context);
    bool disabled = (config->option || config->reply) && !(config->model->online && config->model->synced);
    bool primary = (config->reply || config->exit_game) && !disabled;
    orb_shell_surface_t identity = config->surface;
    if (config->reply && (identity == ORB_SHELL_CARD || identity == ORB_SHELL_STACK)) {
        identity = ORB_SHELL_DOT;
        if (config->card) for (unsigned i = 0; i < config->model->session_count; i++)
            if (!strcmp(config->model->sessions[i].id, config->card->session))
                identity = config->model->sessions[i].agent == ORB_AGENT_DOT ? ORB_SHELL_DOT : ORB_SHELL_AGENTS;
    }
    lv_color_t accent = orb_color_from_rgb(orb_delight_color(orb_system_surface_accent(identity),
        config->contrast || orb_ui_reduce_transparency()));
    orb_kit_card_action_finish(obj, caption, primary, disabled, accent, config->pending);
    return obj;
}

lv_obj_t *orb_workspace_page_arrival(lv_obj_t *page, const char *text, int action,
    lv_event_cb_t clicked, void *context)
{
    lv_obj_t *obj = orb_kit_button_secondary_create(page, text);
    lv_obj_update_layout(obj);
    lv_obj_set_pos(obj, 233 - lv_obj_get_width(obj) / 2, 54 - lv_obj_get_height(obj) / 2);
    lv_obj_set_user_data(obj, (void *)(intptr_t)action);
    lv_obj_set_event_bubble(obj, true);
    lv_obj_add_event_cb(obj, clicked, LV_EVENT_CLICKED, context);
    return obj;
}

lv_obj_t *orb_workspace_page_reader(lv_obj_t *page, orb_shell_surface_t surface, int y, int height)
{
    return orb_kit_detail_page(page, &(orb_kit_detail_page_config_t){
        .top = y, .height = height, .system = orb_system_surface_uses_system_chrome(surface),
        .arc = orb_system_surface_uses_system_chrome(surface) && surface != ORB_SHELL_STACK,
    });
}

void orb_workspace_page_receipt(lv_obj_t *area, const orb_notification_record_t *record, lv_color_t green)
{
    orb_home_receipt_copy_t copy = orb_home_event_receipt(record);
    if (copy.delivered) orb_feedback_check(orb_kit_receipt_mark(area), green, false);
    orb_kit_receipt_content(area, &(orb_kit_receipt_config_t){
        .title = copy.title, .decision = copy.decision, .explanation = copy.explanation,
        .answer = copy.answer, .secondary = ORB_KIT_SECONDARY,
    });
}

lv_obj_t *orb_workspace_page_header(lv_obj_t *page, lv_obj_t *previous,
    orb_shell_surface_t surface, const char *title)
{
    /* HIG §7: even the opening scaffold uses the shared rim identity. */
    if (previous) lv_obj_delete(previous);
    lv_color_t colour = surface == ORB_SHELL_AGENTS ? ORB_KIT_CLAUDE :
        surface == ORB_SHELL_DOT ? ORB_KIT_DOT : ORB_KIT_SECONDARY;
    return orb_kit_rim_title_create(page, title, colour);
}
