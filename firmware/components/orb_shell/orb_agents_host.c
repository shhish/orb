#include "orb_agents_host.h"
#include "orb_app_agents_registry.h"
#include "orb_kit_effects.h"
#include "orb_admission_profile.h"
#include "orb_build.h"
#include "orb_screen_build.h"

#include <string.h>

struct orb_agents_host {
    orb_agents_host_config_t config;
    orb_screen_registry_t registry;
    orb_screen_host_t host;
    /* The shell keeps the real navigation graph and its rotary trace policy. */
    orb_nav_t nav;
    orb_router_t router;
    orb_context_store_t saved;
    orb_app_agents_model_t projection;
    orb_screen_model_t model_view;
    orb_ui_environment_t environment;
    uint64_t revision;
    bool admitting;
};

static bool intent(void *context, const orb_intent_t *value)
{
    orb_agents_host_t *host = context;
    return !host->host.config.preview && host->config.accept &&
        host->config.accept(host->config.context, value);
}

static bool allow_synthetic(void *context, const orb_intent_t *value)
{
    (void)context;
    return orb_app_agents_allow_synthetic(value);
}

static void synthetic_refused(void *context, const orb_intent_t *value)
{
    orb_agents_host_t *host = context;
    if (!host->host.config.preview && host->config.synthetic_refused)
        host->config.synthetic_refused(host->config.context, value);
}

static void release_projection(orb_agents_host_t *host)
{
    /* Descriptors only inspect the borrowed fields during their callback. The
     * next update/input obtains the workspace's current COW generation anew. */
    memset(&host->projection, 0, sizeof(host->projection));
    host->model_view = (orb_screen_model_t){0};
}

static bool project(void *context, orb_screen_id_t screen, orb_screen_update_t *update)
{
    orb_agents_host_t *host = context;
    release_projection(host);
    if (!orb_app_agents_screen(screen) ||
        !host->config.project(host->config.context, screen, &host->projection)) return false;
    host->projection.sliced = host->admitting;
    host->model_view = (orb_screen_model_t){&host->projection, sizeof(host->projection)};
    *update = (orb_screen_update_t){.revisions.model = host->revision,
        .revisions.time = host->revision, .revisions.device = host->revision,
        .model = &host->model_view, .environment = &host->environment};
    return true;
}

orb_agents_host_t *orb_agents_host_create(bool preview, const orb_agents_host_config_t *config)
{
    if (!config || !config->project) return NULL;
    orb_agents_host_t *host = orb_memory_calloc(ORB_MEMORY_WORKSPACE, 1, sizeof(*host));
    if (!host) return NULL;
    host->config = *config;
    orb_screen_registry_init(&host->registry);
    if (!orb_screen_registry_add(&host->registry, orb_app_agents_manifest(), NULL)) {
        orb_memory_free(host);
        return NULL;
    }
    orb_screen_host_init(&host->host, &(orb_screen_host_config_t){
        .nav = &host->nav, .project = project, .intent = intent, .context = host,
        .preview = preview, .defer_rim = true, .hold_staged_source = true, .allow_synthetic = allow_synthetic,
        .synthetic_refused = synthetic_refused});
    return host;
}

static bool detach(orb_agents_host_t *host)
{
    if (!host->router.registry) return true;
    orb_router_cancel_staged(&host->router);
    host->admitting = false;
    /* Closing transfers the already reserved context without an allocation.
     * A failed save leaves the live source available to the caller. */
    if (orb_screen_alive(host->router.current) &&
        !orb_context_store_close_route(&host->router.contexts, host->router.current,
            &host->router.route.args)) {
        release_projection(host);
        return false;
    }
    orb_context_store_clear(&host->saved);
    host->saved = host->router.contexts;
    orb_context_store_init(&host->router.contexts);
    orb_router_destroy(&host->router);
    release_projection(host);
    return true;
}

void orb_agents_host_destroy(orb_agents_host_t *host)
{
    if (!host) return;
    /* Final destruction needs no saved return record and cannot be refused. */
    orb_router_destroy(&host->router);
    orb_context_store_clear(&host->saved);
    orb_memory_free(host);
}

orb_screen_instance_t *orb_agents_host_current(orb_agents_host_t *host)
{
    return host && orb_screen_alive(host->router.current) ? host->router.current : NULL;
}

bool orb_agents_host_attach(orb_agents_host_t *host, lv_obj_t *page, orb_screen_id_t screen)
{
    ORB_ADMISSION_UNIT(screen, "agents.attach.sync");
    if (!host || !page || !orb_app_agents_screen(screen)) return false;
    host->admitting = false;
    if (!host->router.registry) {
        host->router.registry = &host->registry;
        host->router.host = &host->host;
        host->router.contexts = host->saved;
        orb_context_store_init(&host->saved);
    }
    host->revision++;
    host->environment.revision++;
    /* Stage is synchronous and covered: failure releases only the candidate,
     * leaving the current instance and its opaque return contexts untouched. */
    bool attached = orb_router_stage(&host->router, &host->registry, &host->host,
        page, screen, &(orb_screen_args_t){0}, true) &&
        orb_router_commit_staged(&host->router, page);
    if (!attached) orb_router_cancel_staged(&host->router);
    release_projection(host);
    return attached;
}

static int attach_step(orb_agents_host_t *host, lv_obj_t *page, orb_screen_id_t screen)
{
    if (!host || !page || !orb_app_agents_screen(screen)) return -1;
    if (!host->router.registry) {
        host->router.registry = &host->registry;
        host->router.host = &host->host;
        host->router.contexts = host->saved;
        orb_context_store_init(&host->saved);
    }
    host->admitting = true;
    int result = 0;
    if (!host->router.staged) {
        ORB_ADMISSION_UNIT(screen, "agents.stage");
        host->revision++;
        host->environment.revision++;
        if (!orb_router_stage(&host->router, &host->registry, &host->host,
                page, screen, &(orb_screen_args_t){0}, true)) result = -1;
    } else if (host->router.staged_parent != page || host->router.staged_route.id != screen) {
        result = -1;
    }
    if (!result && host->router.staged) {
        /* Raster/layout work can dominate even a zero-object step. Admit
         * one indivisible operation, including title ink and final binding. */
        orb_build_slice_begin();
        if (orb_screen_build_pending(host->router.staged)) {
            result = orb_router_resume_staged(&host->router);
        } else if (orb_build_more(18000, 24)) {
            orb_build_charge(24);
            result = orb_app_agents_build_step(host->router.staged);
        }
        orb_build_end();
        if (result > 0) {
            ORB_ADMISSION_UNIT(screen, "agents.commit");
            if (!orb_router_commit_staged(&host->router, page)) result = -1;
            else orb_kit_breathe_resume(orb_screen_root(host->router.current));
        }
    }
    if (result < 0) orb_router_cancel_staged(&host->router);
    host->admitting = result == 0;
    release_projection(host);
    return result;
}

int orb_agents_host_admit(orb_agents_host_t *host, lv_obj_t *page, orb_screen_id_t screen, bool sliced)
{
    return sliced ? attach_step(host, page, screen) : orb_agents_host_attach(host, page, screen) ? 1 : -1;
}

bool orb_agents_host_build_pending(const orb_agents_host_t *host)
{
    return host && host->admitting && host->router.staged;
}

bool orb_agents_host_detach_page(orb_agents_host_t *host, lv_obj_t *page)
{
    if (!host) return true;
    if (orb_screen_alive(host->router.staged))
        for (lv_obj_t *ancestor = orb_screen_root(host->router.staged); ancestor; ancestor = lv_obj_get_parent(ancestor))
            if (ancestor == page) {
                orb_router_cancel_staged(&host->router);
                host->admitting = false;
                release_projection(host);
                break;
            }
    if (!orb_agents_host_current(host)) return true;
    for (lv_obj_t *ancestor = orb_screen_root(host->router.current); ancestor; ancestor = lv_obj_get_parent(ancestor))
        if (ancestor == page) return detach(host);
    return true;
}

bool orb_agents_host_refresh_mode(orb_agents_host_t *host, bool defer_structure)
{
    orb_screen_instance_t *current = orb_agents_host_current(host);
    if (!current) return true;
    host->revision++;
    host->environment.revision++;
    orb_screen_update_t update = {0};
    bool refreshed = project(host, orb_screen_descriptor(current)->id, &update);
    update.defer_structure = defer_structure;
    refreshed = refreshed && orb_screen_update(current, &update) && orb_app_agents_refreshable(current);
    release_projection(host);
    return refreshed;
}

bool orb_agents_host_clone_contexts(orb_agents_host_t *destination, orb_agents_host_t *source)
{
    if (!destination) return false;
    if (destination == source) return true;
    if (source && orb_agents_host_current(source)) {
        bool saved = orb_context_store_save_route(&source->router.contexts, source->router.current,
            &source->router.route.args);
        release_projection(source);
        if (!saved) return false;
    }
    orb_context_store_t copy = {0};
    if (source) {
        const orb_context_store_t *store = source->router.registry ? &source->router.contexts : &source->saved;
        if (!orb_context_store_copy(&copy, store)) return false;
    }
    if (!detach(destination)) {
        orb_context_store_clear(&copy);
        return false;
    }
    orb_context_store_clear(&destination->saved);
    destination->saved = copy;
    return true;
}

bool orb_agents_host_refresh(orb_agents_host_t *host)
{
    return orb_agents_host_refresh_mode(host, false);
}
