#pragma once

#include <stddef.h>
#include <stdint.h>

/* Fixed type registry: unknown names are aggregated, never allocated. Rates
 * are normalized from the interval since the previous diagnostic sample. */
typedef struct {
    const char *type;
    uint64_t messages_rx, bytes_rx, messages_tx, bytes_tx;
} orb_link_traffic_t;
#define ORB_LINK_TRAFFIC_TYPES 20
size_t orb_link_traffic_sample(orb_link_traffic_t *out, size_t capacity, uint64_t *interval_ms);
