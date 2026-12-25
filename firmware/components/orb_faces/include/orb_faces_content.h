#pragma once
#include "orb_faces.h"

/* Shared presentation projections for capture dependency keys. */
bool orb_faces_complication_data(const orb_faces_snapshot_t *snapshot, bool locked,
    orb_face_provider_t provider, orb_face_complication_t *out);
void orb_faces_day_parts(const orb_faces_snapshot_t *snapshot, char *weekday, size_t weekday_size,
    char *day, size_t day_size, char *clock, size_t clock_size);
void orb_faces_activity_summary(const orb_faces_snapshot_t *snapshot, char *out, size_t capacity);
