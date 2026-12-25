#pragma once
#include "orb_app_host.h"
#include "orb_nav_compositor.h"
#include "orb_neighbour.h"
#include "orb_agents_host.h"
#include "orb_voice_host.h"
#include "orb_settings_host.h"
#include "orb_notifications_host.h"
#include "apps_screen.h"
#include "system/system_views.h"

typedef struct {
    lv_obj_t *parking;
    orb_shell_surface_t surface;
    orb_app_host_t *home, *faces, *apps[6];
    orb_settings_host_t *settings;
    orb_apps_view_t *catalogue;
    orb_notifications_host_t *notifications;
    orb_system_views_t *system;
    orb_agents_host_t *agents;
    orb_voice_host_t *voice;
} orb_workspace_page_hosts_t;

bool orb_workspace_page_dispose(const orb_workspace_page_hosts_t *, lv_obj_t *);
lv_obj_t *orb_workspace_page_candidate(lv_obj_t *);
void orb_workspace_page_layout(lv_obj_t *root, lv_obj_t *page, lv_obj_t *list,
    lv_obj_t *heading, lv_obj_t *notification, bool contrast, bool settings);
void orb_workspace_page_body(lv_obj_t *page, lv_obj_t *content, lv_obj_t *heading, lv_obj_t *disc);
bool orb_workspace_page_interacting(lv_obj_t *list, lv_obj_t *level, bool shown, bool gesture);
bool orb_workspace_page_sliced(orb_shell_surface_t, bool navigation);
bool orb_workspace_apps_preview(orb_nav_compositor_t *, const orb_shell_surface_t *,
    const bool *, uint64_t generation, bool begin);

bool orb_workspace_page_holds_band(lv_event_t *, lv_obj_t *);

void orb_workspace_page_preserve_source(orb_nav_compositor_t *, orb_shell_surface_t,
    orb_shell_surface_t *, bool *, bool);

void orb_workspace_page_feedback(lv_obj_t *, lv_obj_t *, lv_area_t *);

void orb_workspace_page_reveal(lv_obj_t *, bool);

struct orb_settings_host;
void orb_workspace_settings_bind(struct orb_settings_host *, lv_obj_t **heading,
    lv_obj_t **list, lv_event_cb_t scroll, void *context);

float orb_workspace_page_progress(bool held, float prefix, float drag);

struct orb_voice_host;
bool orb_workspace_voice_bind(struct orb_voice_host *, lv_obj_t *page,
    lv_obj_t **list, lv_obj_t **heading, int *scroll);

void orb_workspace_page_metrics(lv_obj_t *root, const orb_shell_open_metrics_t *open,
    bool preview, bool capture, orb_nav_compositor_t *compositor,
    const orb_neighbour_cache_t *cache, unsigned count, orb_shell_open_metrics_t *out);

typedef struct {
    const orb_model_snapshot_t *model;
    const orb_card_t *card;
    orb_shell_surface_t surface;
    int action;
    bool reply, option, exit_game, contrast, pending;
} orb_workspace_action_t;
lv_obj_t *orb_workspace_page_action(lv_obj_t *, const char *, const orb_workspace_action_t *, lv_event_cb_t, void *);

lv_obj_t *orb_workspace_page_arrival(lv_obj_t *, const char *, int, lv_event_cb_t, void *);

lv_obj_t *orb_workspace_page_reader(lv_obj_t *, orb_shell_surface_t, int, int);
void orb_workspace_page_receipt(lv_obj_t *, const orb_notification_record_t *, lv_color_t);

lv_obj_t *orb_workspace_page_header(lv_obj_t *, lv_obj_t *, orb_shell_surface_t, const char *);
