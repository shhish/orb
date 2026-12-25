#pragma once

#include <stdbool.h>
#include <stdint.h>

/* Caller holds the short producer/consumer critical section. No allocation,
 * LVGL calls or I/O may occur inside it. A full edge queue cancels the entire
 * undelivered burst rather than turning an orphaned release into a click. */
enum { ORB_TOUCH_RING_SIZE = 32 };
typedef enum { ORB_TOUCH_DOWN, ORB_TOUCH_MOVE, ORB_TOUCH_UP, ORB_TOUCH_CANCEL } orb_touch_kind_t;
typedef struct {
    int32_t x, y;
    int64_t at_us;
    orb_touch_kind_t kind;
} orb_touch_event_t;
typedef struct {
    orb_touch_event_t events[ORB_TOUCH_RING_SIZE], delivered;
    unsigned read, count;
    bool pressed, blocked;
} orb_touch_ring_t;

static inline void orb_touch_ring_cancel(orb_touch_ring_t *ring, int64_t at_us)
{
    ring->read = 0;
    ring->count = 1;
    ring->events[0] = (orb_touch_event_t){.x = ring->delivered.x, .y = ring->delivered.y,
        .at_us = at_us, .kind = ORB_TOUCH_CANCEL};
    ring->blocked = true;
    ring->pressed = false;
}

static inline bool orb_touch_ring_sample(orb_touch_ring_t *ring, int32_t x, int32_t y,
                                         bool pressed, int64_t at_us)
{
    bool was_pressed = ring->pressed;
    ring->pressed = pressed;
    if (ring->blocked) {
        if (!pressed) ring->blocked = false;
        return false;
    }
    if (!pressed && !was_pressed) return false;
    orb_touch_event_t sample = {x, y, at_us,
        pressed ? (was_pressed ? ORB_TOUCH_MOVE : ORB_TOUCH_DOWN) : ORB_TOUCH_UP};
    unsigned tail = (ring->read + ring->count + ORB_TOUCH_RING_SIZE - 1) % ORB_TOUCH_RING_SIZE;
    if (!pressed) {
        sample.x = ring->count ? ring->events[tail].x : ring->delivered.x;
        sample.y = ring->count ? ring->events[tail].y : ring->delivered.y;
    }
    if (ring->count && sample.kind == ORB_TOUCH_MOVE && ring->events[tail].kind == ORB_TOUCH_MOVE) {
        ring->events[tail] = sample;
        return true;
    }
    if (ring->count == ORB_TOUCH_RING_SIZE) {
        /* Reclaim a MOVE first; all DOWN/UP transitions keep their order. */
        unsigned i = 0;
        while (i < ring->count && ring->events[(ring->read + i) % ORB_TOUCH_RING_SIZE].kind != ORB_TOUCH_MOVE) i++;
        if (i == ring->count) {
            orb_touch_ring_cancel(ring, at_us);
            ring->blocked = pressed;
            return true;
        }
        for (; i + 1 < ring->count; i++)
            ring->events[(ring->read + i) % ORB_TOUCH_RING_SIZE] =
                ring->events[(ring->read + i + 1) % ORB_TOUCH_RING_SIZE];
        ring->count--;
    }
    ring->events[(ring->read + ring->count++) % ORB_TOUCH_RING_SIZE] = sample;
    return true;
}

static inline bool orb_touch_ring_pop(orb_touch_ring_t *ring, orb_touch_event_t *event)
{
    if (!ring->count) return false;
    *event = ring->events[ring->read];
    ring->read = (ring->read + 1) % ORB_TOUCH_RING_SIZE;
    ring->count--;
    ring->delivered = *event;
    return true;
}
