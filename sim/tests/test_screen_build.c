#include "orb_app.h"
#include "orb_screen_build.h"
#include <assert.h>
#include <stdio.h>

static unsigned s_created, s_updated, s_restored, s_destroyed;
static bool create(orb_screen_instance_t *instance, const orb_screen_args_t *args)
{
    unsigned chunk = 0;
    for (unsigned i = 0; i < 12; i++) ORB_SCREEN_BUILD(instance, chunk, 10) {
        lv_obj_t *label = lv_label_create(orb_screen_root(instance));
        lv_label_set_text_fmt(label, "%u:%u", args->page, i);
        s_created++;
    }
    return true;
}
static void update(orb_screen_instance_t *i, const orb_screen_update_t *u) { (void)i; (void)u; s_updated++; }
static void destroy(orb_screen_instance_t *i) { (void)i; s_destroyed++; }
static bool save(const orb_screen_instance_t *i, orb_screen_context_t *c, size_t n)
{ (void)i; (void)c; return n >= sizeof(*c); }
static bool restore(orb_screen_instance_t *i, const orb_screen_context_t *c)
{ (void)i; (void)c; s_restored++; return true; }
static orb_back_result_t back(orb_screen_instance_t *i) { (void)i; return ORB_BACK_LEAVE_SCREEN; }
static bool rim(orb_screen_instance_t *i, orb_rim_binding_t *b) { (void)i; (void)b; return false; }
static void visibility(orb_screen_instance_t *i, orb_visibility_t v) { (void)i; (void)v; }
static void chrome(const orb_screen_instance_t *i, orb_screen_chrome_t *c) { (void)i; (void)c; }
static bool project(void *c, orb_screen_id_t id, orb_screen_update_t *u)
{ (void)c; (void)id; *u = (orb_screen_update_t){.revisions.model = 1}; return true; }

int main(void)
{
    lv_init();
    lv_display_t *display = lv_display_create(466, 466);
    lv_obj_t *parent = lv_screen_active();
    static const orb_screen_ops_t ops = {create, update, destroy, save, restore, back, rim, visibility, chrome};
    static const orb_screen_descriptor_t d = {.id = 1, .parent_id = 0, .ops = &ops,
        .context_bytes = sizeof(orb_screen_context_t), .context_version = 1,
        .memory = {.owner = ORB_MEMORY_WORKSPACE, .context_bytes = sizeof(orb_screen_context_t), .declared = true},
        .privacy = ORB_PRIVACY_PRIVATE, .always_on = ORB_AOD_HIDDEN,
        .feedback = ORB_FEEDBACK_STANDARD, .nav_role = ORB_NAV_ROLE_SCREEN};
    const orb_screen_descriptor_t *screens[] = {&d};
    orb_screen_registry_t registry = {0};
    assert(orb_screen_registry_add(&registry, &(orb_app_manifest_t){.id = 1, .name = "build",
        .screens = screens, .screen_count = 1, .entry = 1}, NULL));
    orb_nav_t nav;
    orb_screen_host_t host;
    orb_screen_host_init(&host, &(orb_screen_host_config_t){.nav = &nav, .project = project, .defer_rim = true});
    orb_router_t router = {0};
    assert(orb_router_init(&router, &registry, &host, parent, 1, NULL));
    assert(s_created == 12 && s_updated == 1);
    orb_screen_instance_t *source = router.current;
    unsigned slices = 0;
    orb_build_begin();
    assert(!orb_build_more(22000, 1));
    orb_build_charge(1);
    assert(!orb_build_more(22000, 1)); /* Bookkeeping cannot waive the reserve. */
    orb_build_end();
    orb_build_slice_begin();
    assert(orb_router_stage(&router, &registry, &host, parent, 1, &(orb_screen_args_t){.page = 3}, true));
    assert(orb_screen_build_pending(router.staged));
    assert(!orb_screen_update(router.staged, &(orb_screen_update_t){.revisions.model = 2}));
    assert(s_updated == 1);
    assert(!orb_router_commit_staged(&router, parent));
    orb_build_end();
    assert(router.current == source && s_updated == 1 && !s_restored);
    int result;
    do {
        unsigned before = s_created;
        orb_build_slice_begin();
        orb_build_charge(1); /* Bnav bookkeeping must not starve its nested builder. */
        /* Nested callers cannot reset the allowance. */
        orb_build_begin();
        result = orb_router_resume_staged(&router);
        orb_build_end(); orb_build_end();
        assert(s_created - before == 1);
        assert(router.current == source && orb_screen_alive(source));
        assert(++slices < 12);
    } while (!result);
    assert(result == 1 && s_created == 24 && s_updated == 2);
    assert(orb_router_commit_staged(&router, parent));
    assert(!orb_screen_alive(source) && s_destroyed == 1);
    orb_build_slice_begin();
    assert(orb_router_stage(&router, &registry, &host, parent, 1, NULL, true));
    orb_build_end();
    orb_router_cancel_staged(&router);
    assert(s_destroyed == 2 && orb_screen_alive(router.current));
    orb_router_destroy(&router);
    assert(s_destroyed == 3);
    host.config.hold_staged_source = true;
    lv_obj_t *held = lv_obj_create(parent), *destination = lv_obj_create(parent);
    assert(orb_router_init(&router, &registry, &host, held, 1, NULL));
    source = router.current;
    do {
        orb_build_slice_begin();
        if (!router.staged) assert(orb_router_stage(&router, &registry, &host, destination, 1, NULL, true));
        result = orb_router_resume_staged(&router);
        if (result > 0) assert(orb_router_commit_staged(&router, destination));
        orb_build_end();
    } while (!result);
    assert(result > 0 && router.current != source && orb_screen_alive(source));
    assert(lv_obj_get_parent(orb_screen_root(source)) == held);
    orb_screen_instance_t *intermediate = router.current;
    lv_obj_t *replacement = lv_obj_create(parent);
    do {
        orb_build_slice_begin();
        if (!router.staged) assert(orb_router_stage(&router, &registry, &host, replacement, 1, NULL, true));
        result = orb_router_resume_staged(&router);
        if (result > 0) assert(orb_router_commit_staged(&router, replacement));
        orb_build_end();
    } while (!result);
    assert(result > 0 && orb_screen_alive(source) && orb_screen_alive(intermediate));
    /* The host can spend later slots on geometry/rim without losing source
     * pixels. Deleting that page retires its instance exactly once. */
    lv_obj_delete(held);
    assert(!orb_screen_alive(source) && orb_screen_alive(router.current));
    lv_obj_delete(destination); assert(!orb_screen_alive(intermediate));
    orb_router_destroy(&router); lv_obj_delete(replacement);
    assert(s_destroyed == 6);
    orb_build_slice_begin();
    uint64_t cost = orb_build_cost_total();
    orb_build_cost(ORB_BUILD_RASTER);
    orb_build_slice_begin();
    assert(!orb_build_more(ORB_BUILD_RASTER, 1));
    assert(orb_build_cost_total() == cost + ORB_BUILD_RASTER);
    orb_build_end(); orb_build_end();
    lv_display_delete(display); lv_deinit();
    puts("shared admission: bounded nested slices, covered candidates, deferred updates and cancellation passed");
    return 0;
}
