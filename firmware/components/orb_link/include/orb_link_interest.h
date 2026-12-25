#pragma once

#include "orb_link.h"
#include "orb_power.h"

/* Presentation translates its surface to one of these policy categories. No
 * shell or LVGL dependency, allocation, or socket write on the calling task. */
typedef enum {
    ORB_LINK_SURFACE_OTHER, ORB_LINK_SURFACE_FACE, ORB_LINK_SURFACE_STACK,
    ORB_LINK_SURFACE_AGENTS, ORB_LINK_SURFACE_USAGE, ORB_LINK_SURFACE_WEATHER,
    ORB_LINK_SURFACE_HOME,
} orb_link_surface_t;
enum {
    ORB_LINK_FEED_AGENTS = 1u << 0, ORB_LINK_FEED_USAGE = 1u << 1,
    ORB_LINK_FEED_MEDIA = 1u << 2, ORB_LINK_FEED_WEATHER = 1u << 3,
    ORB_LINK_FEED_HOME = 1u << 4,
};
#define ORB_LINK_VISIBLE_DEFAULT UINT32_MAX
/* DEFAULT uses Face preferences / Stack card feeds. The UI can supply the exact
 * visible card feeds; that override survives main's DEFAULT observations until
 * the surface category changes. Empty (0) is valid. */
void orb_link_observe_surface(orb_link_surface_t surface, orb_link_display_state_t display,
                              uint32_t visible_feeds);
orb_link_display_state_t orb_link_display_state(orb_power_state_t state);
