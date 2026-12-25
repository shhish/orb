#pragma once
#include "orb_app_host.h"
#include "orb_app.h"

struct orb_app_host {
    orb_app_host_config_t config;
    orb_screen_id_t screen;
    const orb_screen_descriptor_t *screens[1];
    orb_app_manifest_t manifest;
    orb_screen_registry_t registry;
    orb_screen_host_t host;
    /* The router's own navigation value. The shell keeps the real graph. */
    orb_nav_t nav;
    orb_router_t router;
    orb_context_store_t saved;
    size_t projection_size;
    orb_screen_model_t model_view;
    orb_ui_environment_t environment;
    uint64_t poll_revision;
    lv_timer_t *admit_timer;
    lv_obj_t *admit_page;
    bool admit_failed;
    size_t projection_capacity;
    _Alignas(max_align_t) unsigned char projection[];
};
void orb_app_host_admission_cancel(orb_app_host_t *host);
