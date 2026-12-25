#include "orb_neighbour.h"
#include "orb_build.h"
#include "orb_kit.h"
#include "orb_glass_cache.h"
#include "orb_neighbour_keys.h"
#include "orb_fonts.h"
#include <string.h>
#include "orb_home_host.h"
#include "orb_time_host.h"
#include "orb_faces_host.h"
#include "orb_time.h"
#include "control_screen.h"
#include "system/charging_screen.h"
#include "system/system_views.h"
#include "orb_place_view.h"
#include "orb_page.h"
#include "orb_ui.h"
#include "orb_sound.h"
#include "orb_system_copy.h"
#include "orb_apps.h"
#include "stack_screen.h"

#include <stddef.h>
#include <stdio.h>

struct orb_neighbour {
    workspace_snapshots_t snapshots;
    orb_app_host_t *host;
    orb_apps_view_t *apps;
    orb_system_views_t *system;
    orb_agents_host_t *agents;
    bool borrowed, building, finalized;
    orb_neighbour_source_t source;
    orb_shell_snapshot_t status;
    orb_route_context_t place;
    char card[ORB_MODEL_CARD_ID_MAX + 1];
    unsigned apps_focus;
    orb_screen_id_t route;
    lv_obj_t *root, *page;
    _Alignas(max_align_t) unsigned char state[];
};

typedef struct {
    orb_stack_read_t read;
    orb_time_snapshot_t time;
    char clock_time[16], clock_date[32], card[ORB_MODEL_CARD_ID_MAX + 1];
} stack_neighbour_t;

static orb_app_host_t *home_create(void)
{
    return orb_home_host_create(true, NULL);
}

static orb_app_host_t *time_create(void)
{
    return orb_time_host_create(true);
}

static bool home_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    if (!orb_app_host_current(scene->host) && !orb_home_host_attach(scene->host, scene->page, &(orb_app_home_model_t){
        .hour = source->hour, .contrast = source->contrast,
        .fixture = &scene->snapshots.home->value, .deferred = orb_build_active()})) return false;
    if (orb_build_active() && !orb_home_host_prepare_step(scene->host)) {
        orb_build_defer(); return false;
    }
    orb_home_host_hold(scene->host, false);
    if (source->home_fresh_entry) orb_app_home_enter(orb_app_host_current(scene->host));
    return true;
}

static bool time_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    return orb_time_host_attach(scene->host, scene->page, &(orb_app_time_model_t){.contrast = source->contrast},
        source->alarm_ringing, source->reminder_due);
}

static orb_app_host_t *charging_create(void)
{
    return orb_charging_host_create(true);
}

static orb_app_host_t *control_create(void)
{
    return orb_control_host_create(true, NULL, NULL);
}

static bool charging_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    orb_charging_model_t model = orb_charging_project(source->status, source->contrast);
    return orb_charging_host_attach(scene->host, scene->page, &model);
}

static bool control_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    /* Cold previews omitted the live shell policy and torch state. Only the
     * selected property and destination page cross this context boundary. */
    orb_control_model_t model = orb_control_project(source->status, orb_sound_volume(),
        source->silent, false, false, source->control_volume);
    orb_route_location_t place = orb_route_context_read(source->place);
    if (place.valid && place.page == 1)
        orb_control_home_project(&model, &scene->snapshots.home->value, source->hour);
    return orb_control_host_attach(scene->host, scene->page, &model);
}

static bool apps_admit(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    (void)source;
    /* This owner was mandatory in the cold workspace constructor, before
     * source attribution. Its later descriptor admission was optional. */
    scene->apps = orb_apps_view_create(true, NULL, NULL, NULL);
    return scene->apps != NULL;
}

static bool apps_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    orb_route_location_t place = orb_route_context_read(source->place);
    /* A preview inherits focus alone. The fresh owner's cancellation focus
     * remains zero; copying the full live context would change that contract. */
    orb_apps_view_select(scene->apps, place.valid ? place.focus : scene->apps_focus);
    bool ready = orb_apps_view_build(scene->apps, scene->page, orb_build_active(), orb_apps_find("time") != NULL);
    if (!ready) orb_build_defer();
    return ready;
}

static void restore_scroll(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    lv_obj_t *list = orb_screen_page_viewport(orb_neighbour_screen(scene));
    orb_route_location_t place = orb_route_context_read(source->place);
    if (list && place.valid) {
        lv_obj_scroll_to_y(list, place.scroll, LV_ANIM_OFF);
        orb_round_list_update(list);
    }
}

static bool system_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    /* A cold owner samples current tutorial saving/error state, but never
     * inherits the live save observer or pending update-check latch. */
    if (!scene->system) scene->system = orb_system_views_create(true, NULL, NULL);
    if (!orb_system_views_attach(scene->system, scene->page, scene->route, source->status)) return false;
    restore_scroll(scene, source);
    return true;
}

static orb_app_host_t *faces_create(void)
{
    return orb_faces_host_create(true, NULL, NULL);
}

static bool faces_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    /* Ordinary cold Faces read current preferences, never an editor context.
     * Attach starts empty; activity precedes the first current projection. */
    orb_faces_snapshot_t seed;
    orb_faces_host_project(&seed, &scene->snapshots.model->value,
        &scene->snapshots.home->value, source->status);
    if (orb_build_active()) {
        orb_app_faces_model_t model = {.snapshot = seed};
        (void)orb_app_host_set_model(scene->host, &model, sizeof(model));
    }
    if (!orb_faces_host_attach(scene->host, scene->page)) return false;
    orb_screen_instance_t *screen = orb_faces_host_current(scene->host);
    orb_app_faces_active(screen, true, false);
    if (!screen) return false;
    orb_faces_snapshot_t snapshot;
    orb_faces_host_project(&snapshot, &scene->snapshots.model->value,
        &scene->snapshots.home->value, source->status);
    orb_faces_host_update(scene->host, &snapshot);
    return true;
}

static bool stack_admit(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    /* Time was copied before the source's page-attribution callback. The
     * constructor's separate deadline sample above is still discarded. */
    stack_neighbour_t *stack = (stack_neighbour_t *)scene->state;
    if (source->time) stack->time = *source->time;
    return true;
}

static orb_app_host_t *stack_create(void)
{
    return orb_stack_host_create(true, NULL, NULL);
}

static bool stack_read(void *context, orb_stack_read_t *read)
{
    const stack_neighbour_t *stack = context;
    *read = stack->read;
    return true;
}

static bool stack_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    stack_neighbour_t *stack = (stack_neighbour_t *)scene->state;
    orb_route_location_t place = orb_route_context_read(source->place);
    snprintf(stack->card, sizeof(stack->card), "%s", source->card ? source->card : "");
    stack->read = orb_stack_project(&scene->snapshots.model->value, &scene->snapshots.home->value,
        &stack->time, source->status, stack->card, "", place.valid ? place.page : 0, ORB_SHELL_STACK);
    /* The descriptor retains its source port. Own the small value inputs and
     * borrow only this scene's retained generations; live notices were omitted. */
    snprintf(stack->clock_time, sizeof(stack->clock_time), "%s", stack->read.clock_time);
    snprintf(stack->clock_date, sizeof(stack->clock_date), "%s", stack->read.clock_date);
    stack->read.clock_time = stack->clock_time; stack->read.clock_date = stack->clock_date;
    unsigned count = orb_stack_screen_entries(&stack->read, NULL);
    stack->read.page_index = LV_MIN(stack->read.page_index, LV_MAX(1u, count) - 1);
    if (!orb_stack_host_attach(scene->host, scene->page,
        &(orb_stack_source_t){.read = stack_read, .context = stack})) return false;
    restore_scroll(scene, source);
    return true;
}

typedef struct {
    orb_app_agents_model_t model;
    orb_idle_page_t idle;
    orb_session_t selection;
    orb_notification_record_t receipt;
} agents_neighbour_t;

static bool agents_project(void *context, orb_screen_id_t route, orb_app_agents_model_t *model)
{
    (void)route;
    orb_neighbour_t *scene = context;
    *model = ((agents_neighbour_t *)scene->state)->model;
    return true;
}

static bool agents_admit(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    if (!source->agents_model) return false;
    agents_neighbour_t *state = (agents_neighbour_t *)scene->state;
    state->model = *source->agents_model;
    orb_route_location_t place = orb_route_context_read(source->place);
    state->model.page = source->face_launch && scene->route == ORB_SHELL_USAGE ? source->usage_page : place.valid ? place.page : 0;
    state->model.fixture = true;
    state->model.materialise = state->model.interactive = state->model.outcome_live = false;
    state->model.model = &scene->snapshots.model->value;
    if (state->model.idle) { state->idle = *state->model.idle; state->model.idle = &state->idle; }
    if (state->model.selection) { state->selection = *state->model.selection; state->model.selection = &state->selection; }
    if (state->model.receipt) { state->receipt = *state->model.receipt; state->model.receipt = &state->receipt; }
    scene->agents = orb_agents_host_create(true, &(orb_agents_host_config_t){.context = scene, .project = agents_project});
    return scene->agents && orb_agents_host_clone_contexts(scene->agents, source->agents_context);
}

static bool agents_compose(orb_neighbour_t *scene, const orb_neighbour_source_t *source)
{
    int result = orb_agents_host_admit(scene->agents, scene->page, scene->route, orb_build_active());
    if (!result) orb_build_defer();
    if (result != 1) return false;
    orb_screen_instance_t *screen = orb_agents_host_current(scene->agents);
    lv_obj_t *title = orb_screen_page_title(screen);
    if (title) lv_obj_set_parent(title, scene->page);
    int scroll = 0;
    bool restore = orb_app_agents_restore_scroll(screen, &scroll);
    orb_route_location_t place = orb_route_context_read(source->place);
    lv_obj_t *list = orb_screen_page_viewport(screen);
    if (list && (restore || place.valid)) {
        lv_obj_scroll_to_y(list, restore ? scroll : place.scroll, LV_ANIM_OFF);
        orb_round_list_update(list);
    }
    return true;
}

typedef struct {
    orb_screen_id_t route;
    orb_app_host_t *(*create)(void);
    bool (*compose)(orb_neighbour_t *, const orb_neighbour_source_t *);
    bool (*admit)(orb_neighbour_t *, const orb_neighbour_source_t *);
    size_t state_bytes;
    orb_neighbour_key_fn content_key;
} neighbour_descriptor_t;

/* The shared hosts register and validate each production screen descriptor.
 * This table selects only its preview projection, never another renderer. */
static const neighbour_descriptor_t s_registry[] = {
    {ORB_SHELL_AGENTS, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_SHELL_SESSION, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_SHELL_DOT, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_SHELL_IDLE_SESSIONS, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_SHELL_USAGE, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_SHELL_SESSIONS, NULL, agents_compose, agents_admit, sizeof(agents_neighbour_t), NULL},
    {ORB_APP_HOME_SCREEN_ID, home_create, home_compose, NULL, 0, NULL},
    {ORB_APP_TIME_SCREEN_ID, time_create, time_compose, NULL, 0, NULL},
    {ORB_SHELL_CHARGING, charging_create, charging_compose, NULL, 0, orb_neighbour_charging_key},
    {ORB_SHELL_CONTROL_CENTER, control_create, control_compose, NULL, 0, orb_neighbour_control_key},
    {ORB_SHELL_APPS, NULL, apps_compose, apps_admit, 0, NULL},
    {ORB_SHELL_ONBOARDING, NULL, system_compose, NULL, 0, NULL},
    {ORB_SHELL_UPDATES, NULL, system_compose, NULL, 0, orb_neighbour_updates_key},
    {ORB_SHELL_FACE, faces_create, faces_compose, NULL, 0, orb_neighbour_face_key},
    {ORB_SHELL_OFFLINE, faces_create, faces_compose, NULL, 0, orb_neighbour_face_key},
    {ORB_SHELL_STACK, stack_create, stack_compose, stack_admit, sizeof(stack_neighbour_t), orb_neighbour_stack_key},
};

static const neighbour_descriptor_t *find(orb_screen_id_t route)
{
    for (unsigned i = 0; i < sizeof(s_registry) / sizeof(s_registry[0]); i++)
        if (s_registry[i].route == route) return &s_registry[i];
    return NULL;
}

bool orb_neighbour_supported(orb_screen_id_t route)
{
    return find(route) != NULL;
}

static lv_obj_t *plain(lv_obj_t *parent)
{
    lv_obj_t *object = lv_obj_create(parent);
    lv_obj_remove_style_all(object);
    lv_obj_set_scrollable(object, false);
    lv_obj_set_clickable(object, false);
    lv_obj_set_event_bubble(object, true);
    return object;
}

static void deleted(lv_event_t *event)
{
    orb_neighbour_t *scene = lv_event_get_user_data(event);
    scene->root = scene->page = NULL;
}

orb_neighbour_t *orb_neighbour_create(lv_obj_t *parent, orb_screen_id_t route,
    const orb_neighbour_source_t *source)
{
    const neighbour_descriptor_t *descriptor = find(route);
    if (!parent || !descriptor || !source || !source->snapshots ||
        !source->snapshots->model || !source->snapshots->home) return NULL;
    orb_neighbour_t *scene = orb_workspace_payload_alloc(sizeof(*scene) + descriptor->state_bytes);
    if (!scene) return NULL;
    scene->route = route;
    /* The old constructor sampled Time before copying the source projection.
     * Even its discarded value advances deadlines; retain that service tick. */
    orb_time_snapshot_t time;
    orb_time_snapshot(orb_time_now_us(), &time);
    if (!orb_workspace_snapshots_init(&scene->snapshots, source->snapshots, NULL, NULL)) {
        orb_neighbour_destroy(scene);
        return NULL;
    }
    if (descriptor->admit && !descriptor->admit(scene, source)) {
        orb_neighbour_destroy(scene);
        return NULL;
    }
    if (source->prepare) source->prepare(source->prepare_context);
    if (!orb_app_host_clone(&scene->host, source->context, true)) {
        orb_neighbour_destroy(scene);
        return NULL;
    }
    /* Cold neighbour workspaces never ran their queued scaffold. Keep exactly
     * their plain root and black page, without shell timers/input/listeners. */
    scene->root = plain(parent);
    lv_obj_set_size(scene->root, 466, 466);
    lv_obj_set_clickable(scene->root, true);
    lv_obj_add_event_cb(scene->root, deleted, LV_EVENT_DELETE, scene);
    scene->page = plain(scene->root);
    lv_obj_set_size(scene->page, 466, 466);
    lv_obj_set_style_bg_color(scene->page, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(scene->page, LV_OPA_COVER, 0);
    if (!scene->host && descriptor->create) scene->host = descriptor->create();
    /* Preserve the compatibility host's construction-failure presentation:
     * its caller previously ignored attach refusal and captured the page. */
    scene->source = *source;
    if (source->status) scene->status = *source->status;
    scene->source.status = &scene->status;
    if (source->place) { scene->place = *source->place; scene->source.place = &scene->place; }
    snprintf(scene->card, sizeof(scene->card), "%s", source->card ? source->card : "");
    scene->source.card = scene->card;
    scene->apps_focus = orb_apps_view_focus(source->apps);
    scene->building = true;
    /* Test fixtures may explicitly compose synchronously; production callers
     * enter through the capture job and never drain a preview in one slot. */
    if (!source->deferred) {
        (void)descriptor->compose(scene, &scene->source);
        scene->building = false;
        scene->finalized = true;
    }
    return scene;
}

int orb_neighbour_build_step(orb_neighbour_t *scene)
{
    if (!scene || scene->borrowed || scene->finalized) return 1;
    orb_build_slice_begin();
    int result = 0;
    if (scene->building) {
        scene->building = !find(scene->route)->compose(scene, &scene->source);
        if (scene->building && !orb_build_deferred()) result = -1;
    } else {
        /* Final layout and material admission have their own callback too. */
        if (scene->source.contrast) orb_place_increase_contrast(scene->page);
        orb_neighbour_settle(scene);
        orb_glass_open_subtree(scene->page);
        scene->finalized = true;
        result = 1;
    }
    orb_build_end();
    return result;
}

lv_obj_t *orb_neighbour_page(const orb_neighbour_t *scene)
{
    return scene ? scene->page : NULL;
}

orb_screen_instance_t *orb_neighbour_screen(const orb_neighbour_t *scene)
{
    if (scene && scene->agents) return orb_agents_host_current(scene->agents);
    if (scene && scene->system) return orb_system_views_current(scene->system, scene->route);
    return scene ? (scene->apps ? orb_apps_view_current(scene->apps) : orb_app_host_current(scene->host)) : NULL;
}

void orb_neighbour_settle(orb_neighbour_t *scene)
{
    if (!scene || (!scene->system && !scene->agents && scene->route != ORB_SHELL_STACK) || !scene->page) return;
    orb_screen_instance_t *screen = orb_neighbour_screen(scene);
    orb_place_title_lane(orb_screen_page_title(screen), NULL);
    lv_obj_update_layout(scene->page);
    lv_obj_t *list = orb_screen_page_viewport(screen);
    /* Curved typography feeds measured sizes back into layout. Keep the old
     * bounded settlement after scroll restoration and shell contrast. */
    if (list) for (unsigned pass = 0; pass < 3; pass++) {
        lv_obj_update_layout(scene->page);
        lv_obj_send_event(list, LV_EVENT_SCROLL, NULL);
        orb_round_list_update(list);
    }
}

orb_neighbour_t *orb_neighbour_home_borrow(orb_app_host_t *host, lv_obj_t *parking,
    const orb_app_home_model_t *model, bool fresh)
{
    orb_neighbour_t *scene = orb_workspace_payload_alloc(sizeof(*scene));
    if (!scene) return NULL;
    scene->page = orb_home_host_borrow(host, parking, model, fresh);
    if (!scene->page) { orb_workspace_payload_free(scene); return NULL; }
    scene->host = host; scene->route = ORB_SHELL_HOME; scene->borrowed = true;
    return scene;
}

bool orb_neighbour_borrowed(const orb_neighbour_t *scene) { return scene && scene->borrowed; }

void orb_neighbour_destroy(orb_neighbour_t *scene)
{
    if (!scene) return;
    if (scene->borrowed) {
        orb_home_host_return(scene->host);
        orb_workspace_payload_free(scene);
        return;
    }
    orb_agents_host_destroy(scene->agents);
    orb_system_views_destroy(scene->system);
    orb_apps_view_destroy(scene->apps);
    orb_app_host_destroy(scene->host);
    if (scene->root) lv_obj_delete(scene->root);
    orb_workspace_snapshots_release(&scene->snapshots);
    orb_workspace_payload_free(scene);
}

uint64_t orb_neighbour_content_revision_for_host(orb_screen_id_t route, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status,
    orb_app_host_t *faces_host)
{
    uint64_t key = UINT64_C(14695981039346656037);
#define MIX(value) key = orb_neighbour_key_bytes(key, &(value), sizeof(value))
    const neighbour_descriptor_t *descriptor = find(route);
    if (descriptor && descriptor->content_key) {
        key = descriptor->content_key(model, home, time, status, faces_host);
    } else if (orb_neighbour_settings_key(route, model, status, &key)) {
        /* Descriptor-owned settings context is mixed by the workspace. */
    } else if (route == ORB_SHELL_HOME) {
        MIX(home->revision);
        unsigned hour = orb_system_home_hour(status->clock_time);
        MIX(hour);
    } else if (route == ORB_SHELL_TIME) {
        MIX(time->generation);
    } else if (route == ORB_SHELL_USAGE) {
        MIX(model->usage); MIX(model->online); MIX(model->synced);
        MIX(status->net); MIX(status->link);
    } else if (orb_app_agents_screen(route)) {
        MIX(model->session_count); MIX(model->sessions);
        MIX(model->stream_count); MIX(model->streams);
        MIX(model->card_count); MIX(model->cards);
        MIX(model->prefs); MIX(model->prefs_known); MIX(model->prefs_pending); MIX(model->prefs_error);
        MIX(model->idle_count); MIX(model->hidden_by_source);
        MIX(model->last_answer); MIX(model->last_message);
        MIX(model->online); MIX(model->synced); MIX(status->net); MIX(status->link);
    } else if (route != ORB_SHELL_APPS && route != ORB_SHELL_PLAY) {
        /* Only routes without a presentation descriptor use the conservative
         * fallback. Registered mixed surfaces never hash transport epochs. */
        MIX(model->revision); MIX(home->revision); MIX(time->generation); MIX(*status);
    }
    orb_content_size_t size = orb_fonts_content_size();
    bool bold = orb_fonts_bold_text();
    MIX(size); MIX(bold);
    bool transparency = orb_ui_reduce_transparency(), motion = orb_ui_reduce_motion();
    MIX(transparency); MIX(motion);
#undef MIX
    return key;
}

uint64_t orb_neighbour_content_revision(orb_screen_id_t route, const orb_model_snapshot_t *model,
    const orb_home_snapshot_t *home, const orb_time_snapshot_t *time, const orb_shell_snapshot_t *status)
{
    return orb_neighbour_content_revision_for_host(route, model, home, time, status, NULL);
}

orb_neighbour_t *orb_neighbour_home_acquire(orb_app_host_t **host, bool preview,
    const orb_home_host_shell_t *shell, lv_obj_t *parking, const orb_app_home_model_t *model, bool fresh)
{
    if (!*host) *host = orb_home_host_create(preview, shell);
    return orb_neighbour_home_borrow(*host, parking, model, fresh);
}

lv_obj_t *orb_neighbour_launch_begin(const orb_neighbour_launch_t *p)
{
    lv_obj_t *disc = p->disc;
    /* Keep the heading and Back at their readable, tappable resting geometry
     * from the first frame. Only content zooms or cross-fades (HIG §§3/6/8). */
    if ((p->pending || p->reverse) && !orb_ui_reduce_motion()) {
        disc = orb_place_layer_create(p->page);
        lv_obj_set_style_radius(disc, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(disc, p->accent, 0);
        lv_obj_set_style_bg_opa(disc, LV_OPA_COVER, 0);
        lv_obj_move_foreground(disc);
        if (p->heading) lv_obj_move_foreground(p->heading);
        orb_neighbour_launch_frame(p->root, p->content, disc, p->origin, p->reverse, 0);
    }
    if (orb_ui_reduce_motion() && p->content) {
        lv_obj_set_style_opa(p->content, 1, 0);
    } else if (p->pending && p->content) {
        lv_obj_set_style_transform_pivot_x(p->content, p->launch.x, 0);
        lv_obj_set_style_transform_pivot_y(p->content, p->launch.y, 0);
        lv_obj_set_style_transform_scale(p->content, (int)p->position, 0);
    }
    return disc;
}
