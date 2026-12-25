#pragma once
#include "orb_home.h"

/* Synthetic 70-accessory / 9-room / 12-scene source home. The device fixture
 * models the documented hub projection, not a change to its 64-device cap. */
void home_scale_fixture(orb_home_snapshot_t *out);
void home_scale_publish(void);
