#include "orb_game_runtime.h"
#include "orb_games.h"
#ifdef ESP_PLATFORM
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define PHYSICS_STACK_BYTES 2560u /* board high-water: 1616 B used (0.5.23, Marble) */
#define INPUT_PERIOD_MS 10u

typedef struct {
    StaticTask_t tcb;
    _Alignas(16) StackType_t stack[PHYSICS_STACK_BYTES / sizeof(StackType_t)];
    TaskHandle_t task;
    atomic_bool stop;
    void (*tick)(const orb_app_input_t *);
    orb_app_input_t samples[3];
    game_exchange_t sample_exchange;
} game_worker_t;
static orb_games_input_source_t s_input_source;

void orb_games_set_input_source(orb_games_input_source_t source) { s_input_source = source; }

static void physics(void *context)
{
    game_worker_t *worker = context;
    TickType_t deadline = xTaskGetTickCount();
    while (!atomic_load(&worker->stop)) {
        orb_app_input_t input = {.now_us = esp_timer_get_time()};
        bool pending = true;
        if (s_input_source) s_input_source(&input, &pending);
        orb_games_motion_pending(pending);
        worker->samples[worker->sample_exchange.producer] = input;
        game_exchange_publish(&worker->sample_exchange);
        worker->tick(&input);
        /* Keep the original 10ms sensor cadence and 16667us accumulator. The
         * fixed-step catch-up limit remains in the shared game runtime. */
        xTaskDelayUntil(&deadline, pdMS_TO_TICKS(INPUT_PERIOD_MS));
    }
    /* Lifecycle deletes only after suspension, then frees both internal
     * allocations. No idle-task reclamation or PSRAM stack can outlive exit. */
    vTaskSuspend(NULL);
}

bool game_worker_start(game_runtime_t *g, void (*tick)(const orb_app_input_t *))
{
    game_worker_t *worker = heap_caps_calloc(1, sizeof(*worker), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!worker) return false;
    game_exchange_init(&worker->sample_exchange);
    worker->tick = tick;
    g->worker = worker;
    worker->task = xTaskCreateStaticPinnedToCore(physics, "game_physics", PHYSICS_STACK_BYTES,
        worker, 2, worker->stack, &worker->tcb, 0);
    if (worker->task) return true;
    heap_caps_free(worker);
    g->worker = NULL;
    return false;
}

void game_worker_stop(game_runtime_t *g)
{
    game_worker_t *worker = g->worker;
    if (!worker) return;
    atomic_store(&worker->stop, true);
    while (eTaskGetState(worker->task) != eSuspended) vTaskDelay(1);
    unsigned stack_free = uxTaskGetStackHighWaterMark(worker->task);
    vTaskDelete(worker->task);
    ESP_LOGI("orb_games", "physics stack min-free=%u of %u bytes (core 0, priority 2)",
             stack_free, PHYSICS_STACK_BYTES);
    heap_caps_free(worker);
    g->worker = NULL;
}

bool game_worker_sample(game_runtime_t *g, orb_app_input_t *input)
{
    game_worker_t *worker = g->worker;
    if (!worker) return false;
    *input = worker->samples[game_exchange_read(&worker->sample_exchange)];
    return true;
}
#else
void orb_games_set_input_source(orb_games_input_source_t source) { (void)source; }
bool game_worker_start(game_runtime_t *g, void (*tick)(const orb_app_input_t *)) { return true; }
void game_worker_stop(game_runtime_t *g) { (void)g; }
bool game_worker_sample(game_runtime_t *g, orb_app_input_t *input) { return false; }
#endif

bool game_sync_init(game_runtime_t *g)
{
#ifdef ESP_PLATFORM
    g->sync = heap_caps_calloc(1, sizeof(*g->sync), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!g->sync) return false;
#else
    g->sync = &g->host_sync;
#endif
    atomic_init(&g->sync->persisted_score, 0);
    atomic_init(&g->sync->garden_error, false);
    game_exchange_init(&g->sync->pose_exchange);
    game_exchange_init(&g->sync->control_exchange);
    game_exchange_init(&g->sync->save_exchange);
    return true;
}
void game_sync_free(game_runtime_t *g)
{
#ifdef ESP_PLATFORM
    heap_caps_free(g->sync);
#endif
}
