#include "orb_build.h"
/* HIG §§3/6: the first retained paint reads a settled RGB565 plane, never a
 * transformed live list. Reuse C1's spare; no third framebuffer is allocated. */
#include "orb_home_plane.h"
#include "orb_home_work.h"
#include "orb_neighbour.h"
#include "orb_memory.h"
#include "include/lvgl/core/lv_refr_profile.h"
#include "orb_shell.h"
#include "src/core/lv_obj_private.h"
#include "src/misc/cache/instance/lv_image_cache.h"

struct orb_home_plane {
    orb_home_plane_t **owner;
    orb_app_host_t *host;
    lv_obj_t *image;
    lv_display_t *display;
    orb_nav_compositor_t *compositor;
    orb_neighbour_capture_t *capture;
    lv_image_dsc_t source;
    bool published;
};

static void image_deleted(lv_event_t *event)
{
    orb_home_plane_t *plane = lv_event_get_user_data(event);
    plane->image = NULL;
}

static void painted(lv_event_t *event)
{
    orb_home_plane_t *plane = lv_event_get_user_data(event);
    if (!plane->published || !plane->image || !plane->image->rendered) return;
    lv_refr_profile_note("Home", ORB_SHELL_HOME, "plane-presented", 0, 0, 0);
    orb_app_host_t *host = plane->host;
    orb_home_plane_destroy(plane);
    orb_home_host_hold(host, false);
}

void orb_home_plane_destroy(orb_home_plane_t *plane)
{
    if (!plane) return;
    *plane->owner = NULL;
    lv_display_remove_event_cb_with_user_data(plane->display, painted, plane);
    orb_neighbour_capture_destroy(plane->capture);
    if (plane->image) lv_obj_delete(plane->image);
    lv_image_cache_drop(&plane->source);
    orb_nav_compositor_invalidate(plane->compositor, 1);
    orb_memory_free(plane);
}

orb_home_plane_t *orb_home_plane_create(orb_home_plane_t **owner, orb_app_host_t *host,
    lv_obj_t *root, lv_obj_t *page, orb_nav_compositor_t *compositor)
{
    orb_home_plane_t *plane = orb_memory_calloc(ORB_MEMORY_WORKSPACE, 1, sizeof(*plane));
    if (!plane) return NULL;
    *owner = plane;
    *plane = (orb_home_plane_t){.owner = owner, .host = host,
        .display = lv_obj_get_display(root), .compositor = compositor};
    /* The existing private capture preserves pending glass on hidden roots. */
    lv_obj_set_hidden(root, true);
    plane->capture = orb_neighbour_capture_begin(root, NULL, compositor, 1, orb_memory_cache_touch());
    lv_obj_set_hidden(root, false);
    /* A transparent full-page input cover prevents a press begun behind the
     * scaffold from becoming a Home command when the prepared plane retires. */
    plane->image = lv_image_create(page);
    if (plane->image) {
        lv_obj_set_size(plane->image, 466, 466); lv_obj_set_pos(plane->image, 0, 0);
        lv_obj_set_clickable(plane->image, true); lv_obj_set_event_bubble(plane->image, true);
        lv_obj_add_event_cb(plane->image, image_deleted, LV_EVENT_DELETE, plane);
    }
    if (!plane->capture || !plane->image || !lv_display_add_event_cb(plane->display, painted, LV_EVENT_REFR_READY, plane)) {
        orb_home_plane_destroy(plane); return NULL;
    }
    return plane;
}

int orb_home_plane_step(orb_home_plane_t *plane)
{
    if (plane->published) return 1;
    orb_build_slice_begin();
    int result = 0;
    while (orb_home_work_more(11000, 6)) {
        orb_home_work_charge(6);
        result = orb_neighbour_capture_step(plane->capture);
        if (result) break;
    }
    orb_home_work_end();
    if (result <= 0) return result;
    orb_neighbour_capture_destroy(plane->capture); plane->capture = NULL;
    plane->source = (lv_image_dsc_t){.header = {.magic = LV_IMAGE_HEADER_MAGIC,
        .cf = LV_COLOR_FORMAT_RGB565, .w = 466, .h = 466, .stride = 932},
        .data_size = 466u * 466u * 2u,
        .data = (const uint8_t *)orb_nav_compositor_pixels(plane->compositor, 1)};
    lv_image_set_src(plane->image, &plane->source);
    plane->image->rendered = 0;
    plane->published = true;
    lv_refr_profile_note("Home", ORB_SHELL_HOME, "plane-ready", 0, 0, 0);
    return 1;
}
