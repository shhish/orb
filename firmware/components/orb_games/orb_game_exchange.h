#pragma once
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#if defined(ESP_PLATFORM) && !defined(ORB_GAME_WORKER_HOST_TEST)
#include "xt_utils.h"
/* ESP-IDF's PSRAM atomic workaround cannot use S32C1I on external memory.
 * Mailbox metadata is allocated internally, payloads may remain in PSRAM. */
typedef volatile uint32_t game_middle_t;
static inline unsigned game_middle_load(game_middle_t *word)
{
    unsigned value = *word;
    __asm__ __volatile__("memw" ::: "memory");
    return value;
}
static inline bool game_middle_swap(game_middle_t *word, unsigned expected, unsigned value)
{
    __asm__ __volatile__("memw" ::: "memory");
    bool changed = xt_utils_compare_and_set(word, expected, value);
    __asm__ __volatile__("memw" ::: "memory");
    return changed;
}
#else
typedef atomic_uint game_middle_t;
static inline unsigned game_middle_load(game_middle_t *word)
{
    return atomic_load_explicit(word, memory_order_acquire);
}
static inline bool game_middle_swap(game_middle_t *word, unsigned expected, unsigned value)
{
    return atomic_compare_exchange_strong_explicit(word, &expected, value,
        memory_order_acq_rel, memory_order_acquire);
}
#endif

/* SPSC triple buffer: each side owns one slot and exchanges the third.
 * A reader losing a CAS race keeps its last complete pose. A writer makes
 * at most two attempts: only the reader can change middle, and its swap
 * clears dirty, so it cannot race the second attempt. No side waits for the
 * other or reads a payload being written. */
typedef struct { game_middle_t middle; unsigned producer, consumer; } game_exchange_t;
static inline void game_exchange_init(game_exchange_t *box)
{
    box->middle = 1;
    box->producer = 2;
    box->consumer = 0;
}
static inline bool game_exchange_pending(game_exchange_t *box)
{
    return (game_middle_load(&box->middle) & 4u) != 0;
}
static inline void game_exchange_publish(game_exchange_t *box)
{
    unsigned middle = game_middle_load(&box->middle);
    if (!game_middle_swap(&box->middle, middle, box->producer | 4u)) {
        middle = game_middle_load(&box->middle);
        (void)game_middle_swap(&box->middle, middle, box->producer | 4u);
    }
    box->producer = middle & 3u;
}
static inline unsigned game_exchange_read(game_exchange_t *box)
{
    unsigned middle = game_middle_load(&box->middle);
    if ((middle & 4u) && game_middle_swap(&box->middle, middle, box->consumer))
        box->consumer = middle & 3u;
    return box->consumer;
}
