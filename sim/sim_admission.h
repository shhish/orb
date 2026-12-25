#pragma once
#include "orb_shell.h"

/* Settled-state assertions wait for admission, not an arbitrary old build
 * duration. Transition and per-callback tests deliberately do not call this. */
static inline bool sim_admission_wait(orb_shell_t *shell, void (*advance)(unsigned))
{
    orb_shell_open_metrics_t metrics = {0};
    orb_shell_open_metrics(shell, &metrics);
    for (unsigned elapsed = 0; elapsed < 3000 && metrics.admission_pending; elapsed += 16) {
        advance(16); orb_shell_open_metrics(shell, &metrics);
    }
    return !metrics.admission_pending;
}
