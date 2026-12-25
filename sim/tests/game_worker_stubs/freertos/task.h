#pragma once
#include "FreeRTOS.h"
enum { eRunning, eSuspended };
TaskHandle_t xTaskCreateStaticPinnedToCore(void (*entry)(void *), const char *name,
    uint32_t bytes, void *context, unsigned priority, StackType_t *stack, StaticTask_t *tcb, int core);
TickType_t xTaskGetTickCount(void);
void xTaskDelayUntil(TickType_t *deadline, TickType_t period);
void vTaskDelay(TickType_t ticks);
void vTaskSuspend(TaskHandle_t task);
void vTaskDelete(TaskHandle_t task);
unsigned uxTaskGetStackHighWaterMark(TaskHandle_t task);
int eTaskGetState(TaskHandle_t task);
