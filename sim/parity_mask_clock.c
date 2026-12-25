#include <stdint.h>

/* Screenshot scheduling uses work units, not the host scheduler. A geometry
 * still occupies at least one preparation callback, while CPU preemption can
 * no longer postpone only its last row and move a reveal between two captures.
 * Firmware and benchmarks retain the production monotonic clock. Do not use
 * this visual executable's synthetic mask durations as performance evidence. */
uint64_t orb_glass_masks_clock_us(void)
{
    static uint64_t work;
    return ++work;
}
