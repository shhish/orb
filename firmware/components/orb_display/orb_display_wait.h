#pragma once

/* Minimal recovery port: the project wires this dependency centrally so board,
 * LVGL and display have no mutual component dependency. No UI state is read. */
void orb_watchdog_ui_start(void);
void orb_watchdog_awake(bool awake);
void orb_watchdog_progress(void);
void orb_watchdog_display_complete(void);
_Noreturn void orb_watchdog_display_fault(void);

/* A completion belongs to one generation, never to a reusable semaphore token.
 * On expiry this stack remains alive and no source/descriptor is returned. */
static void queue_job(job_t *job)
{
    job->generation = atomic_fetch_add(&s_generation, 1) + 1;
    if (job->completion) atomic_init(&job->completion->completed, job->generation - 1);
    if (xQueueSend(s_jobs, job, pdMS_TO_TICKS(3000)) != pdTRUE)
        orb_watchdog_display_fault();
}

static bool command_wait(job_t *job)
{
    display_completion_t completion = {0};
    job->completion = &completion;
    queue_job(job);
    int64_t deadline = esp_timer_get_time() + 3000000;
    while (atomic_load_explicit(&completion.completed, memory_order_acquire) != job->generation) {
        if (esp_timer_get_time() >= deadline) orb_watchdog_display_fault();
        vTaskDelay(1);
    }
    return completion.result;
}

static void flush_complete(uint32_t generation)
{
    atomic_store(&s_flush_completed, generation);
    xSemaphoreGive(s_flush_done);
}

