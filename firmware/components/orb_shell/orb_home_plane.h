#pragma once
#include "orb_home_host.h"
#include "orb_nav_compositor.h"
typedef struct orb_home_plane orb_home_plane_t;
orb_home_plane_t *orb_home_plane_create(orb_home_plane_t **owner, orb_app_host_t *host,
    lv_obj_t *root, lv_obj_t *page, orb_nav_compositor_t *compositor);
int orb_home_plane_step(orb_home_plane_t *plane);
void orb_home_plane_destroy(orb_home_plane_t *plane);
