#pragma once
#include "orb_neighbour.h"

typedef uint64_t (*orb_neighbour_key_fn)(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
uint64_t orb_neighbour_face_key(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
uint64_t orb_neighbour_stack_key(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
uint64_t orb_neighbour_charging_key(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
uint64_t orb_neighbour_control_key(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
uint64_t orb_neighbour_updates_key(const orb_model_snapshot_t *, const orb_home_snapshot_t *,
    const orb_time_snapshot_t *, const orb_shell_snapshot_t *, orb_app_host_t *);
bool orb_neighbour_settings_key(orb_screen_id_t, const orb_model_snapshot_t *,
    const orb_shell_snapshot_t *, uint64_t *);
uint64_t orb_neighbour_key_bytes(uint64_t key, const void *value, size_t size);
#define ORB_KEY_INIT UINT64_C(14695981039346656037)
#define KEY(value) key = orb_neighbour_key_bytes(key, &(value), sizeof(value))
#define TEXT(value) key = orb_neighbour_key_bytes(key, (value), strlen(value) + 1)
