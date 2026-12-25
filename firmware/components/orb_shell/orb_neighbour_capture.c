#include "orb_neighbour.h"
#include "orb_faces_host.h"
#include "orb_home_host.h"
#include <math.h>
#include "src/misc/cache/instance/lv_image_cache.h"

#include "orb_display_snapshot.h"
#include "orb_nav_compositor.h"
#include "orb_kit.h"
#include "orb_place_view.h"
#include "orb_glass_cache.h"

struct orb_neighbour_capture {
    orb_display_snapshot_job_t raster;
    orb_neighbour_t *scene;
    workspace_snapshots_t sources;
    orb_nav_compositor_t *compositor;
    unsigned slot;
    lv_display_t *display;
    bool published, preserve_glass;
    unsigned phase;
    uint32_t glass_version;
    lv_obj_t *page;
    int32_t rest_x, rest_y;
    lv_draw_buf_t draw;
    uint32_t requested_at;
};

static void capture_page_deleted(lv_event_t *event)
{
    orb_neighbour_capture_t *capture = lv_event_get_user_data(event);
    capture->page = NULL;
    capture->raster.active = false;
}

orb_neighbour_capture_t *orb_neighbour_capture_begin(lv_obj_t *page, orb_neighbour_t *scene,
    orb_nav_compositor_t *compositor, unsigned slot, uint64_t revision)
{
    orb_neighbour_capture_t *capture = orb_workspace_payload_alloc(sizeof(*capture));
    if (!capture) { orb_neighbour_destroy(scene); return NULL; }
    capture->scene = scene;
    capture->display = page ? lv_obj_get_display(page) : lv_display_get_default();
    capture->compositor = compositor;
    capture->slot = slot;
    capture->page = page;
    capture->preserve_glass = page && (!scene || orb_neighbour_borrowed(scene)) && lv_obj_is_hidden(page);
    capture->rest_x = page ? lv_obj_get_style_translate_x(page, 0) : 0;
    capture->rest_y = page ? lv_obj_get_style_translate_y(page, 0) : 0;
    capture->requested_at = lv_tick_get();
    bool ok = page && (orb_nav_compositor_scaffold(compositor, slot) ?
        orb_nav_compositor_patch_begin(compositor, slot, revision) :
        orb_nav_compositor_capture_begin(compositor, slot, revision)) &&
        lv_draw_buf_init(&capture->draw, 466, 466, LV_COLOR_FORMAT_RGB565, 932,
            orb_nav_compositor_pixels(compositor, slot), 466u * 466u * 2u) == LV_RESULT_OK;
    if (ok) ok = lv_obj_add_event_cb(page, capture_page_deleted, LV_EVENT_DELETE, capture) != NULL;
    if (ok && !capture->preserve_glass) orb_glass_open_subtree(page);
    /* Private trees must never participate in the next normal refresh. They
     * are visible only while this job owns the UI task and invalidation is off. */
    if (scene && !orb_neighbour_borrowed(scene) && lv_obj_get_parent(orb_neighbour_page(scene))) lv_obj_set_hidden(lv_obj_get_parent(orb_neighbour_page(scene)), true);
    if (ok) return capture;
    orb_neighbour_capture_destroy(capture);
    return NULL;
}

orb_neighbour_capture_t *orb_neighbour_capture_follow(lv_obj_t *page,
    orb_nav_compositor_t *compositor, unsigned slot, uint64_t revision)
{
    orb_neighbour_capture_t *capture = orb_neighbour_capture_begin(page, NULL, compositor, slot, revision);
    if (!capture) return NULL;
    orb_nav_compositor_patch_end(compositor, slot);
    capture->published = true;
    capture->phase = 2;
    return capture;
}

static int capture_slice(orb_neighbour_capture_t *capture)
{
    if (!capture->phase) {
        int built = orb_neighbour_build_step(capture->scene);
        if (built <= 0) return built;
        lv_obj_update_layout(capture->page);
        int admitted = orb_home_host_prepare_page(capture->page);
        if (!admitted) return 0;
        if (admitted < 0) lv_obj_raster_prepare(capture->page);
        if (!orb_display_snapshot_begin(&capture->raster, capture->page, &capture->draw)) return -1;
        capture->phase = 1;
        return 0;
    }
    if (capture->phase == 2) {
        lv_area_t area;
        if (orb_glass_patch_next(capture->page, &capture->glass_version, &area)) {
            if (!orb_nav_compositor_patch_begin(capture->compositor, capture->slot, 0) ||
                !orb_display_snapshot_patch_begin(&capture->raster, capture->page, &capture->draw, &area)) return -1;
            capture->phase = 3;
        } else return orb_glass_open_ready(capture->page) || lv_tick_get() - capture->requested_at >= 300 ? 1 : 0;
    }
    int y = capture->raster.next_y;
    orb_display_snapshot_result_t result = orb_display_capture_snapshot_step(&capture->raster);
    if (result == ORB_SNAPSHOT_FAILED) return -1;
    orb_nav_compositor_patch_background(capture->compositor, y, capture->raster.next_y - y);
    if (result == ORB_SNAPSHOT_MORE) return 0;
    if (capture->phase == 1) {
        capture->published = orb_nav_compositor_capture_complete(capture->compositor, capture->slot);
        if (!capture->published) return -1;
    } else orb_nav_compositor_patch_end(capture->compositor, capture->slot);
    capture->phase = 2;
    return 0;
}

int orb_neighbour_capture_step(orb_neighbour_capture_t *capture)
{
    if (!capture || !capture->page) return -1;
    /* LVGL counts nesting: pair every disable with an enable, even under an outer guard. */
    lv_display_enable_invalidation(capture->display, false);
    bool hidden = lv_obj_is_hidden(capture->page);
    if (hidden) lv_obj_set_hidden(capture->page, false);
    if (capture->scene && !orb_neighbour_borrowed(capture->scene) && lv_obj_get_parent(capture->page)) lv_obj_set_hidden(lv_obj_get_parent(capture->page), false);
    int32_t x = lv_obj_get_style_translate_x(capture->page, 0), y = lv_obj_get_style_translate_y(capture->page, 0);
    lv_obj_set_style_translate_x(capture->page, capture->rest_x, 0);
    lv_obj_set_style_translate_y(capture->page, capture->rest_y, 0);
    lv_opa_t opacity = lv_obj_get_style_opa(capture->page, 0);
    lv_obj_set_style_opa(capture->page, LV_OPA_COVER, 0);
    lv_obj_update_layout(capture->page);
    /* A parked Home has no native refresh-start. Project its floating state
     * lanes in the capture viewport before every band; otherwise the prepared
     * row backgrounds arrive without their subtitles and identity discs. */
    if (capture->scene && orb_neighbour_borrowed(capture->scene))
        orb_kit_list_refresh(orb_app_home_scroll(orb_neighbour_screen(capture->scene)));
    if (capture->preserve_glass) orb_glass_reveal_frame();
    int result = capture_slice(capture);
    lv_obj_set_style_translate_x(capture->page, x, 0);
    lv_obj_set_style_translate_y(capture->page, y, 0);
    lv_obj_set_style_opa(capture->page, opacity, 0);
    if (capture->scene && !orb_neighbour_borrowed(capture->scene) && lv_obj_get_parent(capture->page)) lv_obj_set_hidden(lv_obj_get_parent(capture->page), true);
    if (hidden) lv_obj_set_hidden(capture->page, true);
    lv_display_enable_invalidation(capture->display, true);
    return result;
}

void orb_neighbour_capture_destroy(orb_neighbour_capture_t *capture)
{
    if (!capture) return;
    lv_display_t *display = capture->display;
    lv_display_enable_invalidation(display, false);
    if (!capture->published) orb_nav_compositor_invalidate(capture->compositor, capture->slot);
    else orb_nav_compositor_patch_end(capture->compositor, capture->slot);
    if (capture->page) lv_obj_remove_event_cb_with_user_data(capture->page, capture_page_deleted, capture);
    if (!capture->preserve_glass) orb_glass_request_subtree(capture->page, false);
    orb_neighbour_destroy(capture->scene);
    orb_workspace_snapshots_release(&capture->sources);
    lv_display_enable_invalidation(display, true);
    orb_workspace_payload_free(capture);
}

void orb_neighbour_warm_cancel(orb_neighbour_warm_t *warm)
{
    orb_neighbour_capture_destroy(warm->job);
    warm->job = NULL;
    warm->quiet_at = lv_tick_get();
}

void orb_neighbour_warm_begin(orb_neighbour_warm_t *warm, lv_obj_t *page, orb_neighbour_t *scene,
    orb_nav_compositor_t *compositor, orb_shell_surface_t surface, unsigned slot,
    uint64_t generation, uint64_t revision, uint64_t model, uint64_t home)
{
    warm->job = orb_neighbour_capture_begin(page, scene, compositor, slot, generation);
    warm->surface = surface; warm->slot = slot;
    warm->revision = revision; warm->model = model; warm->home = home;
    if (!warm->job) warm->quiet_at = lv_tick_get();
}

int orb_neighbour_warm_step(orb_neighbour_warm_t *warm, uint64_t revision, uint64_t model, uint64_t home)
{
    int result = -1;
    if (warm->revision == revision && warm->model == model && warm->home == home)
        result = orb_neighbour_capture_step(warm->job);
    if (result) orb_neighbour_warm_cancel(warm);
    return result;
}

int orb_neighbour_warm_next(orb_shell_surface_t current, orb_shell_surface_t previous, bool has_previous,
    const orb_shell_surface_t *cached, const bool *valid, const bool *preview, orb_shell_surface_t *surface)
{
    *surface = current;
    if (cached[0] != current || !valid[0]) return 0;
    bool back_valid = false;
    for (unsigned slot = 1; slot < ORB_NAV_SNAPSHOT_SLOTS; slot++)
        back_valid |= has_previous && cached[slot] == previous && !preview[slot] && valid[slot];
    if (has_previous && !back_valid && orb_neighbour_supported(previous)) { *surface = previous; return 1; }
    if (current == ORB_SHELL_FACE) {
        if (!valid[1]) { *surface = ORB_SHELL_AGENTS; return 1; }
        if (!valid[2]) { *surface = ORB_SHELL_HOME; return 2; }
    }
    return -1;
}

bool orb_neighbour_final_pose(lv_obj_t *page, orb_nav_compositor_t *compositor, bool current, bool *preview)
{
    bool ready = !orb_kit_motion_settling(page);
    if (!ready || (*preview && current)) {
        *preview = !ready;
        orb_nav_compositor_invalidate(compositor, 0);
    }
    return ready;
}

/* Compatibility snapshots are intentionally synchronous (developer benches
 * and app-local transitions). Production shell admission uses the job above. */
bool orb_neighbour_capture_sync(lv_obj_t *page, orb_nav_compositor_t *compositor, unsigned slot)
{
    lv_draw_buf_t draw;
    if (!page || lv_draw_buf_init(&draw, 466, 466, LV_COLOR_FORMAT_RGB565, 932,
        orb_nav_compositor_pixels(compositor, slot), 466u * 466u * 2u) != LV_RESULT_OK) return false;
    lv_obj_update_layout(page);
    lv_obj_raster_prepare(page);
    extern bool orb_display_capture_snapshot(lv_obj_t *, lv_draw_buf_t *);
    return orb_display_capture_snapshot(page, &draw);
}

lv_obj_t *orb_neighbour_overlay(lv_obj_t *root)
{
    lv_obj_t *overlay = orb_place_layer_create(root);
    lv_obj_set_size(overlay, 466, 466);
    lv_obj_set_style_bg_color(overlay, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    return overlay;
}

bool orb_neighbour_copy_band(void *pixels, int *next_y, const lv_area_t *area, const lv_draw_buf_t *buf)
{
    if (area->y1 != *next_y || area->y2 >= 466 || area->x1 < 0 || area->x2 >= 466 ||
        !buf || (buf->header.cf != LV_COLOR_FORMAT_RGB565 && buf->header.cf != LV_COLOR_FORMAT_RGB565_SWAPPED)) return false;
    *next_y = area->y2 + 1;
    const uint8_t *src = buf->data;
    size_t width = lv_area_get_width(area);
    for (int y = area->y1; y <= area->y2; y++) {
        uint8_t *row = (uint8_t *)pixels + ((size_t)y * 466 + area->x1) * 2;
        if (buf->header.cf == LV_COLOR_FORMAT_RGB565) memcpy(row, src, width * 2);
        else for (size_t x = 0; x < width; x++) {
            row[x * 2] = src[x * 2 + 1]; row[x * 2 + 1] = src[x * 2];
        }
        src += buf->header.stride;
    }
    return true;
}

void orb_neighbour_launch_frame(lv_obj_t *root, lv_obj_t *content, lv_obj_t *disc,
    lv_point_t origin, bool reverse, uint32_t elapsed)
{
    if (!disc || orb_ui_reduce_motion()) return;
    float t = LV_MIN(1.f, elapsed / 250.f);
    t = (1-(1+6.2831853f*t)*expf(-6.2831853f*t)) / (1-7.2831853f*expf(-6.2831853f));
    if (reverse) t = 1.f - t;
    int radius = 42 + (int)(550 * t);
    int cx = origin.x + (int)((233 - origin.x) * t);
    int cy = origin.y + (int)((233 - origin.y) * t);
    lv_obj_set_size(disc, radius * 2, radius * 2);
    lv_obj_set_pos(disc, cx - radius, cy - radius);
    /* Transient launch disc, never a resting app background (delight §2). */
    unsigned fade = elapsed > 32 ? LV_MIN(255, (elapsed - 32) * 255 / 118) : 0;
    if (reverse) fade = LV_MIN(255, elapsed * 255 / 250);
    lv_obj_set_style_opa(disc, 255 - fade, 0);
    if (content) lv_obj_set_style_opa(content, LV_MIN(255, elapsed * 255 / 150), 0);
    lv_obj_invalidate(root);
}


void orb_neighbour_clear_heading(void *pixels, lv_obj_t *heading)
{
    lv_area_t area;
    lv_obj_get_coords(heading, &area);
    area.x1 = LV_MAX(0, area.x1); area.y1 = LV_MAX(0, area.y1);
    area.x2 = LV_MIN(465, area.x2); area.y2 = LV_MIN(465, area.y2);
    for (int y = area.y1; y <= area.y2; y++)
        memset((uint8_t *)pixels + (y * 466 + area.x1) * 2, 0, (area.x2 - area.x1 + 1) * 2);
}

int orb_neighbour_open_scale(uint32_t elapsed, uint32_t *previous, float *position, float *velocity)
{
    /* HIG §6: .5s, zero bounce, 240Hz substeps, preserving retarget velocity. */
    float remaining = (LV_MIN(elapsed, 500) - *previous) / 1000.f;
    const float omega = 2.f * (float)M_PI / .5f;
    while (remaining > 0) {
        float dt = LV_MIN(remaining, 1.f / 240.f);
        *velocity += (omega * omega * (256.f - *position) - 2.f * omega * *velocity) * dt;
        *position += *velocity * dt;
        remaining -= dt;
    }
    *previous = LV_MIN(elapsed, 500);
    return elapsed >= 500 ? 256 : (int)*position;
}

bool orb_neighbour_cacheable(orb_shell_surface_t surface)
{
    /* No approval, recording, answer receipt or other consequential surface is
     * ever replaced by a frozen image, even for the first navigation frame. */
    return surface == ORB_SHELL_APPS ||
           surface == ORB_SHELL_AGENTS || surface == ORB_SHELL_DOT || surface == ORB_SHELL_PLAY;
}


bool orb_neighbour_cache_matches(const orb_neighbour_cache_t *c, orb_shell_surface_t surface,
    uint64_t revision, const orb_shell_snapshot_t *status, bool contrast)
{
    bool static_content = surface == ORB_SHELL_APPS || surface == ORB_SHELL_PLAY;
    return c->valid && c->surface == surface && (static_content ||
        (c->revision == revision && !memcmp(&c->status, status, sizeof(*status)))) &&
        c->reduced_transparency == orb_ui_reduce_transparency() &&
        c->reduced_motion == orb_ui_reduce_motion() && c->contrast == contrast;
}

int orb_neighbour_cache_prepare(orb_neighbour_cache_t *cache, unsigned count,
    orb_shell_surface_t surface, uint64_t revision, const orb_shell_snapshot_t *status,
    bool contrast, uint32_t sequence)
{
    int slot = -1;
    for (unsigned i = 0; i < count; i++) {
        if (orb_neighbour_cache_matches(&cache[i], surface, revision, status, contrast)) return -1;
        if (slot < 0 || !cache[i].image.data ||
            (cache[slot].image.data && cache[i].used < cache[slot].used)) slot = i;
    }
    orb_neighbour_cache_t *c = &cache[slot];
    lv_image_cache_drop(&c->image);
    /* Exactly two RGB565 planes, 868,624 payload bytes. Never retain hidden
     * LVGL trees or a third full-screen scratch plane (architecture §transitions). */
    if (!c->image.data) c->image.data = orb_workspace_payload_alloc((466u * 466u * 2u));
    if (!c->image.data) return -1; /* Skeleton/live rendering remains available. */
    c->image.header = (lv_image_header_t){.magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565, .w = 466, .h = 466, .stride = 932};
    c->image.data_size = (466u * 466u * 2u);
    c->valid = false;
    c->surface = surface;
    c->status = *status;
    c->revision = revision;
    c->used = sequence;
    c->contrast = contrast;
    c->reduced_motion = orb_ui_reduce_motion();
    c->reduced_transparency = orb_ui_reduce_transparency();
    return slot;
}

void orb_neighbour_cache_clear(orb_neighbour_cache_t *cache, unsigned count)
{
    for (unsigned i = 0; i < count; i++) {
        lv_image_cache_drop(&cache[i].image);
        orb_workspace_payload_free((void *)cache[i].image.data);
        memset(&cache[i], 0, sizeof(cache[i]));
    }
}

extern void orb_display_set_snapshot_transition(bool active);

bool orb_neighbour_native_begin(lv_obj_t *page, lv_obj_t *overlay, orb_nav_compositor_t *compositor,
    unsigned slot, uint64_t revision, int x, int y, bool rest_layout)
{
    if (!orb_nav_compositor_patch_begin(compositor, slot, revision)) return false;
    lv_obj_set_style_opa(page, LV_OPA_COVER, 0);
    /* Refresh-start readers and floating row ink must be fitted in the same
     * rest pose as the retained destination. Fitting at the incoming offset
     * and stripping it only at RENDER_START captures clipped/ellipsis ink. */
    int dx = 0, dy = 0;
    if (!rest_layout) orb_nav_compositor_incoming_offset(compositor, &dx, &dy);
    lv_obj_set_style_translate_x(page, x + dx, 0);
    lv_obj_set_style_translate_y(page, y + dy, 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_TRANSP, 0);
    lv_obj_update_layout(page);
    orb_display_set_snapshot_transition(false); /* Real glass needs its native backdrop. */
    lv_obj_invalidate(lv_obj_get_parent(page));
    return true;
}

bool orb_neighbour_native_band(orb_nav_compositor_t *compositor, unsigned slot,
    const lv_area_t *area, lv_draw_buf_t *buffer)
{
    if (!buffer) return false;
    bool swapped = buffer->header.cf == LV_COLOR_FORMAT_RGB565_SWAPPED;
    /* FLUSH_START is after draw workers join, before the transport receives
     * ownership. Retain the native band, then compose the visible transition;
     * later frames keep using the pre-draw compositor fast path. */
    return orb_nav_compositor_live_band(compositor, slot, area->x1, area->y1,
        lv_area_get_width(area), lv_area_get_height(area), buffer->data, buffer->header.stride, swapped) &&
        orb_nav_compositor_render_band(compositor, area->x1, area->y1,
            lv_area_get_width(area), lv_area_get_height(area), buffer->data, buffer->header.stride, swapped);
}

orb_neighbour_capture_t *orb_neighbour_native_end(lv_obj_t *page, lv_obj_t *overlay,
    orb_nav_compositor_t *compositor, unsigned slot, uint64_t revision, bool failed, bool rest_layout)
{
    lv_obj_set_style_opa(page, LV_OPA_TRANSP, 0);
    lv_obj_set_style_bg_opa(overlay, LV_OPA_COVER, 0);
    orb_display_set_snapshot_transition(true);
    if (failed || !orb_nav_compositor_capture_end(compositor, slot)) return NULL;
    orb_neighbour_capture_t *capture = orb_neighbour_capture_follow(page, compositor, slot, revision);
    int dx, dy; orb_nav_compositor_incoming_offset(compositor, &dx, &dy);
    lv_obj_set_style_translate_x(page, lv_obj_get_style_translate_x(page, 0) + dx, 0);
    lv_obj_set_style_translate_y(page, lv_obj_get_style_translate_y(page, 0) + dy, 0);
    /* The normal live arrival still fits its viewports in incoming geometry,
     * as before retention. Keep that independent of the complete plane above. */
    if (rest_layout && (dx || dy)) lv_obj_refresh_style(page, LV_PART_ANY, LV_STYLE_PROP_ANY);
    return capture;
}

void orb_neighbour_prepare_back(orb_nav_compositor_t *compositor, const orb_nav_t *nav,
    orb_shell_surface_t surface, const orb_shell_surface_t *cached, const bool *valid, bool *preview)
{
    orb_nav_back_entry_t previous;
    if (!orb_nav_back_peek(nav, &previous) || previous.id == surface) return;
    for (unsigned slot = 1; slot < ORB_NAV_SNAPSHOT_SLOTS; slot++) {
        if (cached[slot] != previous.id || !valid[slot]) continue;
        orb_nav_token_rect_t token = {previous.token.x, previous.token.y, previous.token.width, previous.token.height};
        /* Prepare the existing spare plane at settle so Back's first response
         * reads retained pixels rather than paying a fresh depth preparation. */
        if (orb_nav_compositor_begin(compositor,
            previous.iris ? ORB_NAV_TRANSITION_IRIS : ORB_NAV_TRANSITION_BACK,
            0, slot, ORB_NAV_DIRECTION_RIGHT, &token, previous.iris, false)) {
            unsigned spare = 1;
            while (spare == slot) spare++;
            preview[spare] = false;
            orb_nav_compositor_cancel(compositor);
        }
        break;
    }
}

lv_obj_t *orb_neighbour_overlay_begin(lv_obj_t *root, lv_obj_t *page)
{
    lv_obj_set_style_opa(page, LV_OPA_TRANSP, 0);
    lv_obj_t *overlay = orb_neighbour_overlay(root);
    lv_obj_set_clickable(overlay, true);
    /* HIG §2.2: this opaque plane has no live blur dependency. */
    orb_display_set_snapshot_transition(true);
    return overlay;
}

void orb_neighbour_arrival(lv_obj_t *root, lv_obj_t *page, orb_screen_instance_t *apps, bool fresh)
{
    orb_glass_request_subtree(page, false);
    if (apps) orb_apps_arrival_prepare(apps, fresh);
    orb_kit_arrival_complete(root, fresh);
}

void orb_neighbour_native_pose(lv_obj_t *page, int x, int y)
{
    /* Prepare native raster sources after the rest-pose refresh-start pass. */
    lv_obj_set_style_translate_x(page, x, 0);
    lv_obj_set_style_translate_y(page, y, 0);
    lv_obj_update_layout(page);
    lv_obj_raster_prepare(page);
}

void orb_neighbour_live_position(lv_obj_t *page, orb_nav_compositor_t *compositor, int x, int y, bool restore)
{
    int dx = 0, dy = 0;
    if (!restore && !orb_ui_reduce_motion()) orb_nav_compositor_incoming_offset(compositor, &dx, &dy);
    /* Hit geometry follows the retained plane; its transparent tree does not
     * draw. Layout for retention is prepared independently at the rest pose. */
    lv_obj_set_style_translate_x(page, x + dx, 0);
    lv_obj_set_style_translate_y(page, y + dy, 0);
}

void orb_neighbour_retain_band(orb_nav_compositor_t *compositor, lv_display_t *display,
    const lv_area_t *area, uint64_t revision, bool preserve_content)
{
    /* Stack's live reader can legitimately snap shorter after admission.
     * Retain the complete content plane for its reverse sheet, not that clip.
     * A content revision invalidates it and requires fresh source admission. */
    if (preserve_content) return;
    lv_draw_buf_t *buf = lv_display_get_buf_active(display);
    if (buf) orb_nav_compositor_refresh_band(compositor, 0, area->x1, area->y1,
        lv_area_get_width(area), lv_area_get_height(area), buf->data, buf->header.stride,
        buf->header.cf == LV_COLOR_FORMAT_RGB565_SWAPPED, revision);
}

lv_obj_t *orb_neighbour_retained_face(orb_app_host_t *host, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_shell_snapshot_t *status)
{
    orb_screen_instance_t *screen = orb_app_host_current(host);
    if (!orb_app_faces_retained(screen)) return NULL;
    lv_obj_t *root = orb_screen_root(screen);
    bool hidden = lv_obj_is_hidden(root);
    lv_display_enable_invalidation(lv_obj_get_display(root), false);
    lv_obj_set_hidden(root, false);
    orb_faces_snapshot_t snapshot;
    orb_faces_host_project(&snapshot, model, home, status);
    orb_faces_host_update(host, &snapshot);
    lv_obj_update_layout(root);
    lv_obj_set_hidden(root, hidden);
    lv_display_enable_invalidation(lv_obj_get_display(root), true);
    return root;
}

bool orb_neighbour_warm_due(const orb_neighbour_warm_t *warm, unsigned slot,
    orb_shell_surface_t surface, uint64_t key, uint32_t structure, uint32_t now)
{
    return !warm->history[slot].started || warm->history[slot].surface != surface ||
        warm->history[slot].structure != structure || warm->history[slot].key == key ||
        now - warm->history[slot].started_at >= 10000;
}

static void warm_started(orb_neighbour_warm_t *warm, orb_nav_compositor_t *compositor, uint32_t structure, orb_nav_warm_reason_t reason)
{
    unsigned slot = warm->slot;
    orb_nav_compositor_warm_started(compositor, warm->surface, reason);
    warm->history[slot].started = true;
    warm->history[slot].started_at = lv_tick_get();
    warm->history[slot].surface = warm->surface;
    warm->history[slot].structure = structure;
    warm->history[slot].key = warm->revision;
}

void orb_neighbour_warm_capture(orb_neighbour_warm_t *warm, lv_obj_t *page, orb_neighbour_t *scene,
    orb_nav_compositor_t *compositor, orb_shell_surface_t surface, unsigned slot, uint64_t key, uint32_t structure,
    const workspace_snapshots_t *sources, orb_shell_surface_t cached)
{
    orb_nav_warm_reason_t reason = !orb_nav_compositor_content_present(compositor, slot) ? ORB_NAV_WARM_FIRST_FILL :
        cached != surface || (warm->history[slot].started && warm->history[slot].surface == surface &&
            (warm->history[slot].structure != structure || warm->history[slot].key == key)) ?
                ORB_NAV_WARM_STRUCTURAL : ORB_NAV_WARM_KEY_CHANGED;
    orb_neighbour_warm_begin(warm, page, scene, compositor, surface, slot, key, key, 0, 0);
    if (warm->job) {
        /* Borrowing the renderer must preserve the same immutable source
         * lifetime as a descriptor scene, without building another tree. */
        if (!scene && page && lv_obj_is_hidden(page))
            orb_workspace_snapshots_init(&warm->job->sources, sources, NULL, NULL);
        warm_started(warm, compositor, structure, reason);
    }
}

int orb_neighbour_warm_candidate(const orb_nav_t *nav, orb_shell_surface_t current,
    const orb_shell_surface_t *cached, const bool *valid, const bool *preview, orb_shell_surface_t *surface)
{
    orb_nav_back_entry_t previous = {0};
    bool back = orb_nav_back_peek(nav, &previous) && previous.id != current;
    return orb_neighbour_warm_next(current, previous.id, back, cached, valid, preview, surface);
}

void orb_neighbour_warm_content_changed(orb_neighbour_warm_t *warm, uint64_t key, lv_timer_t *timer)
{
    /* A wire-only publication is not input, and must not restart quiet time. */
    if (warm->job && warm->revision != key) orb_neighbour_warm_cancel(warm);
    if (timer) lv_timer_resume(timer);
}

bool orb_neighbour_retain_face(orb_screen_instance_t *screen, lv_obj_t *root, orb_shell_surface_t destination)
{
    /* A same-place structural replacement still needs its fresh renderer
     * (e.g. online -> offline type metrics). Retain ordinary faces only on
     * departure; editor lifetimes keep their existing preservation contract. */
    if (orb_app_faces_mode(screen) == ORB_FACES_FACE &&
        (destination == ORB_SHELL_FACE || destination == ORB_SHELL_OFFLINE)) return false;
    return orb_app_faces_retain(screen, root);
}

orb_neighbour_capture_t *orb_neighbour_capture_scene_begin(orb_neighbour_t *scene,
    orb_nav_compositor_t *compositor, unsigned slot, uint64_t revision)
{
    return orb_neighbour_capture_begin(orb_neighbour_page(scene), scene, compositor, slot, revision);
}

int orb_neighbour_capture_prepare_step(orb_neighbour_capture_t *capture)
{
    int result = orb_neighbour_capture_step(capture);
    return result < 0 ? -1 : capture->phase == 1 ? 1 : 0;
}
