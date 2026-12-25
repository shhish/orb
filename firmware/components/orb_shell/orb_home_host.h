#pragma once

#include "orb_app_host.h"
#include "orb_app_home.h"
#include "orb_home_work.h"
#include "orb_nav_compositor.h"

/* Home on the shared single-route host. The shell supplies its iris
 * presentation, navigation and pointer; Home writes run here, through the
 * service's unchanged request calls. */
typedef struct {
    void (*transition)(void *context, const lv_area_t *token, bool reverse, bool before);
    orb_nav_t *nav;
    lv_indev_t *const *input;
    void *context;
} orb_home_host_shell_t;

orb_app_host_t *orb_home_host_create(bool preview, const orb_home_host_shell_t *shell);
/* model->fixture is borrowed by creation only; later projections omit it. */
bool orb_home_host_attach(orb_app_host_t *host, lv_obj_t *page, const orb_app_home_model_t *model);
bool orb_home_host_refresh_active(orb_app_host_t *host, unsigned hour, bool contrast);
void orb_home_host_environment(orb_app_host_t *host, unsigned hour, bool contrast);
/* Only ordinary committed routes make the next Home entry fresh. */
void orb_home_host_departure(orb_app_host_t *host, orb_screen_id_t destination,
                             bool ordinary, bool *fresh_entry);
void orb_home_host_enter(orb_app_host_t *host, bool *fresh_entry);

/* The canonical screen is retained outside an active presentation. */
bool orb_home_host_retained(orb_app_host_t *host);
void orb_home_host_retain(orb_app_host_t *host, lv_obj_t *page, lv_obj_t *parking,
    orb_screen_id_t destination);
bool orb_home_host_release(orb_app_host_t *host);
void orb_home_host_poll(orb_app_host_t *host);
bool orb_home_host_prepare_step(orb_app_host_t *host);
void orb_home_host_hold(orb_app_host_t *host, bool held);
void orb_home_host_cancel_presentation(orb_app_host_t *host);
bool orb_home_host_present_step(orb_app_host_t *host, lv_obj_t *page,
    lv_obj_t **content, lv_obj_t **preview, lv_obj_t **disc, lv_obj_t **heading, orb_nav_compositor_t *compositor);
/* -1: ordinary fresh/non-Home tree; 0: another slice; 1: retained sources ready. */
int orb_home_host_prepare_page(lv_obj_t *page);
/* Borrowers pin against cache eviction; return on every success/failure path. */
lv_obj_t *orb_home_host_borrow(orb_app_host_t *host, lv_obj_t *parking,
    const orb_app_home_model_t *model, bool fresh);
void orb_home_host_return(orb_app_host_t *host);

void orb_home_host_present(orb_app_host_t **host, bool preview, const orb_home_host_shell_t *shell,
    lv_obj_t *page, const orb_app_home_model_t *model, bool *fresh, bool *scenes);

bool orb_home_host_request_app(orb_app_host_t *host, const char *app);

bool orb_home_host_twist(orb_app_host_t *host, int detents, bool *changed);

/* One optional settled-idle opportunity. Caller checks route/transition policy;
 * this layer checks actual input, games and allocation headroom. */
bool orb_home_host_prewarm_eligible(void);
void orb_home_host_prewarm(orb_app_host_t **host, lv_obj_t *parking,
    const orb_home_host_shell_t *shell, const orb_app_home_model_t *model, bool *warming);

/* A cold local return uses the same band capture as outer admission.
 * -1: ordinary warm local capture; 0: pending; 1: ready; 2: failed. */
int orb_home_host_capture_return(orb_app_host_t *host, lv_obj_t *page, orb_nav_compositor_t *compositor,
    const lv_area_t *token, bool reverse, uint64_t revision, const orb_home_host_shell_t *shell);
bool orb_home_host_cancel_capture(orb_app_host_t *host);

/* A constructor opportunity yields even when its last operation completes. */
bool orb_home_host_build_ready(orb_app_host_t *host);

/* Home's Reduce Motion change cross-fades real content instead of dipping to black. */
bool orb_home_host_render_band(orb_nav_compositor_t *compositor, unsigned target, bool fade,
    int x, int y, int width, int height, void *pixels, size_t stride, bool swapped);

bool orb_home_host_needs_build(orb_app_host_t *host, bool fresh);

bool orb_home_host_prewarm_schedule(orb_app_host_t *host, lv_timer_t *timer,
    lv_display_t *display, bool warming, bool allowed);
