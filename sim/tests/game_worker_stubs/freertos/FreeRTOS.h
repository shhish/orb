#pragma once
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
typedef uint8_t StackType_t;
typedef uint32_t TickType_t;
typedef struct { pthread_t thread; atomic_int state; void (*entry)(void *); void *context; } StaticTask_t;
typedef StaticTask_t *TaskHandle_t;
#define pdMS_TO_TICKS(ms) (ms)
