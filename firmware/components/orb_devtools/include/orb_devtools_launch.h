#pragma once

#include <stdbool.h>
#include "orb_shell.h"

typedef bool (*orb_devtools_reply_t)(const char *format, ...);

bool orb_devtools_benchmark_launch(orb_shell_t *shell, bool shell_busy,
                                   orb_devtools_reply_t reply, const char *name);
