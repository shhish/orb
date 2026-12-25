#pragma once

/*
 * Wi-Fi and network time. Joins the network already stored in NVS (set up by
 * the previous build's provisioning; this writes nothing), reconnects for as
 * long as it runs, and keeps the clock with SNTP.
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

typedef struct {
    bool configured;        /* a network is stored */
    bool connected;         /* has an address */
    bool time_set;          /* SNTP has answered */
    int8_t rssi;            /* 0 when not connected */
    uint32_t reconnects;
} net_status_t;

esp_err_t net_start(void);
void net_status(net_status_t *out);
/* The time from somewhere trusted nearer than SNTP (the paired hub). */
void net_set_time(int64_t unix_ms);
/* Radio off while the Orb rests on battery, and back on: it rejoins the same
 * channel at once. Blocks for the driver, so not from the screen loop. */
void net_rest(bool resting);
/* Drops the connection, to test that it comes back. */
void net_drop(void);
