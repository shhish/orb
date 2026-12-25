#pragma once

#include "orb_app_host.h"
#include "orb_home_host.h"
#include "orb_workspace_snapshot.h"
#include "orb_route_context.h"
#include "orb_shell.h"
#include "apps_screen.h"
#include "orb_time.h"
#include "orb_nav.h"
#include "orb_nav_compositor.h"
#include "orb_agents_host.h"

/* A capture-only scene owns one registered descriptor and its opaque context.
 * Source values are consumed synchronously; retained COW generations keep the
 * scene independent of later live polling or source destruction. */
typedef struct orb_neighbour orb_neighbour_t;
typedef struct {
    const workspace_snapshots_t *snapshots;
    orb_app_host_t *context;
    orb_agents_host_t *agents_context;
    const orb_app_agents_model_t *agents_model;
    /* Source cache attribution is sampled only after scene allocation. */
    void (*prepare)(void *);
    void *prepare_context;
    const orb_shell_snapshot_t *status;
    const orb_route_context_t *place;
    orb_apps_view_t *apps;
    const orb_time_snapshot_t *time;
    const char *card;
    unsigned hour, usage_page;
    bool face_launch, deferred;
    bool contrast, alarm_ringing, reminder_due, silent, control_volume, home_fresh_entry;
} orb_neighbour_source_t;

bool orb_neighbour_supported(orb_screen_id_t route);
orb_neighbour_t *orb_neighbour_home_borrow(orb_app_host_t *host, lv_obj_t *parking,
    const orb_app_home_model_t *model, bool fresh);
bool orb_neighbour_borrowed(const orb_neighbour_t *scene);
orb_neighbour_t *orb_neighbour_create(lv_obj_t *parent, orb_screen_id_t route,
    const orb_neighbour_source_t *source);
int orb_neighbour_build_step(orb_neighbour_t *scene);
lv_obj_t *orb_neighbour_page(const orb_neighbour_t *scene);
orb_screen_instance_t *orb_neighbour_screen(const orb_neighbour_t *scene);
/* Run after the shell's contrast pass, before freezing the capture. */
void orb_neighbour_settle(orb_neighbour_t *scene);
void orb_neighbour_destroy(orb_neighbour_t *scene);

/* The job owns an optional neighbour. A NULL scene borrows the live page;
 * callers must cancel before changing/deleting that page. Partial pixels are
 * never published to the compositor. */
typedef struct orb_neighbour_capture orb_neighbour_capture_t;
struct orb_nav_compositor;
orb_neighbour_capture_t *orb_neighbour_capture_begin(lv_obj_t *page, orb_neighbour_t *scene,
    struct orb_nav_compositor *compositor, unsigned slot, uint64_t revision);
/* -1 failed, 0 needs another timer opportunity, 1 atomically published. */
int orb_neighbour_capture_step(orb_neighbour_capture_t *capture);
void orb_neighbour_capture_destroy(orb_neighbour_capture_t *capture);

/* Stable surface-specific content key. Local route/layout changes are mixed
 * separately by the workspace; unrelated telemetry does not retire all planes. */
uint64_t orb_neighbour_content_revision(orb_screen_id_t route, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status);

typedef struct {
    orb_neighbour_capture_t *job;
    uint64_t revision, model, home;
    orb_shell_surface_t surface;
    unsigned slot;
    uint32_t quiet_at;
    struct {
        uint64_t key;
        uint32_t started_at, structure;
        orb_shell_surface_t surface;
        bool started;
    } history[ORB_NAV_SNAPSHOT_SLOTS];
} orb_neighbour_warm_t;
void orb_neighbour_warm_cancel(orb_neighbour_warm_t *warm);
void orb_neighbour_warm_begin(orb_neighbour_warm_t *warm, lv_obj_t *page, orb_neighbour_t *scene,
    struct orb_nav_compositor *compositor, orb_shell_surface_t surface, unsigned slot,
    uint64_t generation, uint64_t revision, uint64_t model, uint64_t home);
int orb_neighbour_warm_step(orb_neighbour_warm_t *warm, uint64_t revision, uint64_t model, uint64_t home);

int orb_neighbour_warm_next(orb_shell_surface_t current, orb_shell_surface_t previous, bool has_previous,
    const orb_shell_surface_t *cached, const bool *valid, const bool *preview, orb_shell_surface_t *surface);
bool orb_neighbour_final_pose(lv_obj_t *page, struct orb_nav_compositor *compositor,
    bool current, bool *preview);

/* Shared snapshot/retention plumbing; caller owns compositor transactions. */
bool orb_neighbour_capture_sync(lv_obj_t *page, struct orb_nav_compositor *compositor, unsigned slot);
lv_obj_t *orb_neighbour_overlay(lv_obj_t *root);
bool orb_neighbour_copy_band(void *pixels, int *next_y, const lv_area_t *area, const lv_draw_buf_t *buf);

void orb_neighbour_launch_frame(lv_obj_t *root, lv_obj_t *content, lv_obj_t *disc,
    lv_point_t origin, bool reverse, uint32_t elapsed);
void orb_neighbour_clear_heading(void *pixels, lv_obj_t *heading);

int orb_neighbour_open_scale(uint32_t elapsed, uint32_t *previous, float *position, float *velocity);

bool orb_neighbour_cacheable(orb_shell_surface_t surface);

typedef struct {
    lv_image_dsc_t image;
    orb_shell_snapshot_t status;
    uint64_t revision;
    orb_shell_surface_t surface;
    uint32_t used;
    bool valid, reduced_transparency, reduced_motion, contrast;
} orb_neighbour_cache_t;

bool orb_neighbour_cache_matches(const orb_neighbour_cache_t *cache, orb_shell_surface_t surface,
    uint64_t revision, const orb_shell_snapshot_t *status, bool contrast);

int orb_neighbour_cache_prepare(orb_neighbour_cache_t *cache, unsigned count,
    orb_shell_surface_t surface, uint64_t revision, const orb_shell_snapshot_t *status,
    bool contrast, uint32_t sequence);

void orb_neighbour_cache_clear(orb_neighbour_cache_t *cache, unsigned count);

orb_neighbour_capture_t *orb_neighbour_capture_follow(lv_obj_t *page,
    struct orb_nav_compositor *compositor, unsigned slot, uint64_t revision);

/* Rest layout prepares Home's floating value lanes and Stack's whole-line
 * reader before retaining pixels; their live arrival is fitted separately. */
bool orb_neighbour_native_begin(lv_obj_t *page, lv_obj_t *overlay, struct orb_nav_compositor *compositor,
    unsigned slot, uint64_t revision, int x, int y, bool rest_layout);
bool orb_neighbour_native_band(struct orb_nav_compositor *compositor, unsigned slot,
    const lv_area_t *area, lv_draw_buf_t *buffer);
orb_neighbour_capture_t *orb_neighbour_native_end(lv_obj_t *page, lv_obj_t *overlay,
    struct orb_nav_compositor *compositor, unsigned slot, uint64_t revision, bool failed, bool rest_layout);

void orb_neighbour_prepare_back(struct orb_nav_compositor *compositor, const orb_nav_t *nav,
    orb_shell_surface_t surface, const orb_shell_surface_t *cached, const bool *valid, bool *preview);

lv_obj_t *orb_neighbour_overlay_begin(lv_obj_t *root, lv_obj_t *page);

void orb_neighbour_arrival(lv_obj_t *root, lv_obj_t *page, orb_screen_instance_t *apps, bool fresh);

void orb_neighbour_native_pose(lv_obj_t *page, int x, int y);
void orb_neighbour_live_position(lv_obj_t *page, struct orb_nav_compositor *compositor, int x, int y, bool restore);
void orb_neighbour_retain_band(struct orb_nav_compositor *compositor, lv_display_t *display,
    const lv_area_t *area, uint64_t revision, bool preserve_content);

lv_obj_t *orb_neighbour_retained_face(orb_app_host_t *host, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_shell_snapshot_t *status);
bool orb_neighbour_warm_due(const orb_neighbour_warm_t *warm, unsigned slot,
    orb_shell_surface_t surface, uint64_t key, uint32_t structure, uint32_t now);
void orb_neighbour_warm_capture(orb_neighbour_warm_t *warm, lv_obj_t *page, orb_neighbour_t *scene,
    struct orb_nav_compositor *compositor, orb_shell_surface_t surface, unsigned slot, uint64_t key, uint32_t structure, const workspace_snapshots_t *sources, orb_shell_surface_t cached);
int orb_neighbour_warm_candidate(const orb_nav_t *nav, orb_shell_surface_t current,
    const orb_shell_surface_t *cached, const bool *valid, const bool *preview, orb_shell_surface_t *surface);

void orb_neighbour_warm_content_changed(orb_neighbour_warm_t *warm, uint64_t key, lv_timer_t *timer);

uint64_t orb_neighbour_content_revision_for_host(orb_screen_id_t route, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status,
    orb_app_host_t *faces_host);

bool orb_neighbour_retain_face(orb_screen_instance_t *screen, lv_obj_t *root, orb_shell_surface_t destination);

orb_neighbour_t *orb_neighbour_home_acquire(orb_app_host_t **host, bool preview,
    const orb_home_host_shell_t *shell, lv_obj_t *parking, const orb_app_home_model_t *model, bool fresh);

/* Initial launch pose, shared with the per-frame helper in this module. */
typedef struct {
    lv_obj_t *root, *page, *content, *heading, *disc;
    lv_point_t origin, launch;
    bool reverse, pending;
    int position;
    lv_color_t accent;
} orb_neighbour_launch_t;
lv_obj_t *orb_neighbour_launch_begin(const orb_neighbour_launch_t *launch);

orb_neighbour_capture_t *orb_neighbour_capture_scene_begin(orb_neighbour_t *scene,
    struct orb_nav_compositor *compositor, unsigned slot, uint64_t revision);

/* Prepare a borrowed destination; its first native frame supplies the pixels. */
int orb_neighbour_capture_prepare_step(orb_neighbour_capture_t *capture);
