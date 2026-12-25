#include "orb_build.h"
#pragma once
#include "orb_workspace.h"
#include "orb_agents_host.h"
#include "orb_settings_host.h"
#include "system/system_views.h"
#include "orb_app_host.h"
#include "stack_screen.h"

/* Call-scoped projection. No workspace/model pointers survive an update. */
typedef struct {
    orb_shell_surface_t surface;
    const orb_shell_snapshot_t *status;
    const orb_model_snapshot_t *model;
    const orb_home_snapshot_t *home;
    const char *notice;
    char *home_scene_id;
    unsigned page;
    bool silent, contrast, flashlight, control_volume, defer_structure;
    uint32_t home_wait;
    void *shell;
    orb_app_host_t *stack, *control, *charging;
    orb_settings_host_t *settings;
    orb_system_views_t *system;
} orb_workspace_refresh_t;
/* False means the visible screen's structure no longer matches its data. */
bool orb_workspace_refresh_values(const orb_workspace_refresh_t *);
/* Returns true when a newly created list needed the workspace observer. */
bool orb_workspace_bind_scroll(lv_obj_t *, lv_event_cb_t, void *);
bool orb_workspace_status_values_changed(orb_shell_surface_t,
    const orb_shell_snapshot_t *, const orb_shell_snapshot_t *);

bool orb_workspace_idle_retained(orb_shell_surface_t surface, const orb_nav_t *nav);

void orb_workspace_voice_focus(orb_shell_surface_t surface, const orb_session_t *session, const orb_card_t *card);

const orb_session_t *orb_workspace_find_session(const orb_model_snapshot_t *model, const char *id, const orb_session_t *fallback);

bool orb_workspace_home_doorbell(const orb_card_t *card);

const orb_card_t *orb_workspace_find_card(const orb_model_snapshot_t *model, const char *id,
    const orb_stack_source_t *stack, unsigned *page);

orb_stack_entry_t orb_workspace_stack_selected(const orb_stack_source_t *source);

void orb_workspace_compass_compose(lv_obj_t *layer, orb_shell_surface_t surface, const lv_color_t colors[4],
    bool down, lv_point_t origin, lv_event_cb_t clicked, void *context, orb_build_plan_t *plan);

void orb_workspace_compass_admit(lv_obj_t **layer, lv_obj_t *parent, orb_build_plan_t *plan,
    orb_shell_surface_t surface, const lv_color_t colors[4], bool down, lv_point_t origin,
    lv_event_cb_t clicked, lv_event_cb_t deleted, void *context, bool sliced);
