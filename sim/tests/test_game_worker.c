#include "orb_game_runtime.h"
#include "orb_games.h"
#include "esp_heap_caps.h"
#include "freertos/task.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <stdarg.h>

static _Thread_local TaskHandle_t s_self;
static atomic_uint s_ticks, s_samples;
static unsigned s_allocations, s_tasks, s_stack_queries, s_stack_logs;
static bool s_fail_alloc, s_fail_task;
static pthread_t s_main;
void *heap_caps_calloc(size_t count, size_t bytes, unsigned caps)
{
    assert(caps == (MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (s_fail_alloc) return NULL;
    void *memory = calloc(count, bytes);
    if (memory) ++s_allocations;
    return memory;
}
void heap_caps_free(void *memory) { if (memory) { assert(s_allocations); --s_allocations; free(memory); } }
static void *run(void *context)
{
    s_self = context;
    s_self->entry(s_self->context);
    abort();
}
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*entry)(void *), const char *name,
    uint32_t bytes, void *context, unsigned priority, StackType_t *stack, StaticTask_t *tcb, int core)
{
    assert(!strcmp(name, "game_physics") && bytes == 2560 && priority == 2 && core == 0);
    assert(stack && ((uintptr_t)stack % 16) == 0 && s_tasks == 0);
    if (s_fail_task) return NULL;
    tcb->entry = entry; tcb->context = context;
    atomic_store(&tcb->state, eRunning);
    assert(pthread_create(&tcb->thread, NULL, run, tcb) == 0);
    ++s_tasks;
    return tcb;
}
TickType_t xTaskGetTickCount(void) { return 0; }
void vTaskDelay(TickType_t ticks)
{
    struct timespec delay = {.tv_nsec = ticks * 1000000};
    nanosleep(&delay, NULL);
}
void xTaskDelayUntil(TickType_t *deadline, TickType_t period)
{
    assert(period == 10);
    *deadline += period;
    vTaskDelay(1);
}
void vTaskSuspend(TaskHandle_t task)
{
    assert(!task && s_self);
    atomic_store(&s_self->state, eSuspended);
    pthread_exit(NULL);
}
void vTaskDelete(TaskHandle_t task)
{
    assert(atomic_load(&task->state) == eSuspended);
    assert(pthread_join(task->thread, NULL) == 0);
    --s_tasks;
}
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t task)
{
    assert(pthread_equal(pthread_self(), s_main));
    assert(task && atomic_load(&task->state) == eSuspended);
    ++s_stack_queries;
    return 512;
}
void orb_test_log_info(const char *tag, const char *format, ...)
{
    assert(pthread_equal(pthread_self(), s_main) && !s_tasks);
    assert(!strcmp(tag, "orb_games") && strstr(format, "stack min-free=%u of %u bytes"));
    va_list values;
    va_start(values, format);
    assert(va_arg(values, unsigned) == 512 && va_arg(values, unsigned) == 2560);
    va_end(values);
    ++s_stack_logs;
}
int eTaskGetState(TaskHandle_t task) { return atomic_load(&task->state); }
int64_t esp_timer_get_time(void) { return (int64_t)atomic_load(&s_samples) * 10000; }
void orb_games_motion_pending(bool pending) { assert(!pending); }
static void sample(orb_app_input_t *input, bool *pending)
{
    assert(!pthread_equal(pthread_self(), s_main));
    unsigned count = atomic_fetch_add(&s_samples, 1) + 1;
    *input = (orb_app_input_t){.now_us = count * 10000, .accel_z = 1, .motion_valid = true};
    *pending = false;
}
static void tick(const orb_app_input_t *input)
{
    assert(!pthread_equal(pthread_self(), s_main));
    assert(input->motion_valid && input->accel_z == 1 && input->now_us > 0);
    atomic_fetch_add(&s_ticks, 1);
}
int main(void)
{
    s_main = pthread_self();
    orb_games_set_input_source(sample);
    game_runtime_t *game = calloc(1, sizeof(*game));
    assert(game);
    s_fail_alloc = true;
    assert(!game_sync_init(game));
    s_fail_alloc = false;
    assert(game_sync_init(game));
    s_fail_task = true;
    assert(!game_worker_start(game, tick) && !game->worker && s_allocations == 1);
    s_fail_task = false;
    for (unsigned cycle = 0; cycle < 20; ++cycle) {
        unsigned before = atomic_load(&s_ticks);
        assert(game_worker_start(game, tick));
        while (atomic_load(&s_ticks) == before) vTaskDelay(1);
        orb_app_input_t input;
        assert(game_worker_sample(game, &input) && input.motion_valid);
        game_worker_stop(game);
        game_worker_stop(game); /* A repeated cleanup must not log twice. */
        assert(s_stack_queries == cycle + 1 && s_stack_logs == cycle + 1);
        unsigned stopped = atomic_load(&s_ticks);
        vTaskDelay(1);
        assert(!game->worker && !s_tasks && s_allocations == 1 && atomic_load(&s_ticks) == stopped);
    }
    game_sync_free(game);
    free(game);
    assert(!s_allocations && !s_tasks);
    puts("physics worker: 20 lifecycles, internal allocations, core 0 / priority 2 / 2560 bytes, clean stop and failures");
    return 0;
}
