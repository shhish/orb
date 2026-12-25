#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "lvgl.h"
#include "src/core/lv_obj_draw_private.h"
#include "src/misc/lv_area_private.h"

/* A job retains geometry and the caller-owned destination, never scratch.
 * Each step borrows the display arena only until its draw tasks have finished;
 * normal input/refresh can safely use the same arena between steps. */
typedef struct {
    lv_obj_t *object;
    lv_draw_buf_t destination;
    lv_area_t bounds, region;
    int32_t next_y;
    bool active;
} orb_display_snapshot_job_t;

typedef enum {
    ORB_SNAPSHOT_FAILED = -1,
    ORB_SNAPSHOT_MORE = 0,
    ORB_SNAPSHOT_DONE = 1,
} orb_display_snapshot_result_t;

static inline bool orb_display_snapshot_begin(orb_display_snapshot_job_t *job,
    lv_obj_t *object, const lv_draw_buf_t *destination)
{
    if (!job) return false;
    memset(job, 0, sizeof(*job));
    if (!object || !destination || !destination->data ||
        destination->header.cf != LV_COLOR_FORMAT_RGB565) return false;
    lv_obj_update_layout(object);
    lv_area_t bounds;
    lv_obj_get_coords(object, &bounds);
    int32_t ext = lv_obj_get_ext_draw_size(object);
    lv_area_increase(&bounds, ext, ext);
    int32_t width = lv_area_get_width(&bounds), height = lv_area_get_height(&bounds);
    if (width <= 0 || height <= 0 || destination->header.w != (uint32_t)width ||
        destination->header.h != (uint32_t)height || destination->header.stride < (uint32_t)width * 2u ||
        (uint64_t)destination->header.stride * height > destination->data_size) return false;
    *job = (orb_display_snapshot_job_t){.object = object, .destination = *destination,
        .bounds = bounds, .region = bounds, .next_y = bounds.y1, .active = true};
    return true;
}

/* A control patch shares the full destination stride and touches only its
 * padded bounds. The same scratch arena is borrowed for one patch band. */
static inline bool orb_display_snapshot_patch_begin(orb_display_snapshot_job_t *job,
    lv_obj_t *object, const lv_draw_buf_t *destination, const lv_area_t *region)
{
    if (!orb_display_snapshot_begin(job, object, destination) ||
        !lv_area_intersect(&job->region, &job->bounds, region)) return false;
    job->next_y = job->region.y1;
    return true;
}

/* One original guarded band, preserving blur regions and byte parity. The
 * guard can shorten a band; it cannot grow beyond the supplied arena. */
static inline orb_display_snapshot_result_t orb_display_snapshot_step(
    orb_display_snapshot_job_t *job, void *scratch, size_t scratch_bytes,
    int32_t (*guard)(int32_t y, int32_t y_last, int32_t max_rows))
{
    if (!job || !job->active || !scratch || scratch_bytes > UINT32_MAX) return ORB_SNAPSHOT_FAILED;
    int32_t width = lv_area_get_width(&job->region), y = job->next_y;
    uint32_t stride = lv_draw_buf_width_to_stride((uint32_t)width, LV_COLOR_FORMAT_RGB565);
    if (!stride || scratch_bytes < stride) goto failed;
    size_t capacity_rows = scratch_bytes / stride;
    int32_t remaining = job->region.y2 - y + 1;
    int32_t rows = capacity_rows < (size_t)remaining ? (int32_t)capacity_rows : remaining;
    if (guard) {
        int32_t guarded = guard(y, job->region.y2, rows);
        if (guarded <= 0 || guarded > rows) goto failed;
        rows = guarded;
    }
    lv_draw_buf_t band;
    if (lv_draw_buf_init(&band, (uint32_t)width, (uint32_t)rows, LV_COLOR_FORMAT_RGB565,
        stride, scratch, (uint32_t)scratch_bytes) != LV_RESULT_OK) goto failed;
    lv_area_t area = {job->region.x1, y, job->region.x2, y + rows - 1};
    if (lv_snapshot_take_area_to_draw_buf(job->object, LV_COLOR_FORMAT_RGB565, &area, &band) != LV_RESULT_OK)
        goto failed;
    for (int32_t row = 0; row < rows; row++) {
        memcpy(job->destination.data + (size_t)(y - job->bounds.y1 + row) * job->destination.header.stride +
            (size_t)(job->region.x1 - job->bounds.x1) * 2,
            band.data + (size_t)row * band.header.stride, (size_t)width * 2u);
    }
    job->next_y += rows;
    if (job->next_y <= job->region.y2) return ORB_SNAPSHOT_MORE;
    job->active = false;
    return ORB_SNAPSHOT_DONE;
failed:
    job->active = false;
    return ORB_SNAPSHOT_FAILED;
}

/* UI-thread entry point: retire transport ownership before borrowing scratch.
 * No scratch ownership survives the call, even when the job returns MORE. */
orb_display_snapshot_result_t orb_display_capture_snapshot_step(orb_display_snapshot_job_t *job);

/* Synchronous compatibility seam for tests and explicitly synchronous callers. */
static inline bool orb_display_snapshot_bands(lv_obj_t *object, lv_draw_buf_t *destination,
    void *scratch, size_t scratch_bytes,
    int32_t (*guard)(int32_t y, int32_t y_last, int32_t max_rows))
{
    orb_display_snapshot_job_t job;
    if (!orb_display_snapshot_begin(&job, object, destination)) return false;
    orb_display_snapshot_result_t result;
    do { result = orb_display_snapshot_step(&job, scratch, scratch_bytes, guard); }
    while (result == ORB_SNAPSHOT_MORE);
    return result == ORB_SNAPSHOT_DONE;
}
