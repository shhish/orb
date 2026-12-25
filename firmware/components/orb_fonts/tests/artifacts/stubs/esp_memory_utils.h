#pragma once
#include <stdbool.h>
/* Host stacks have no ESP memory capabilities; worker caps are checked by
 * xTaskCreateWithCaps in the adapter, without pretending to map ESP memory. */
static inline bool esp_ptr_internal(const void *pointer) { return pointer != NULL; }
