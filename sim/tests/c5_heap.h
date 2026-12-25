#pragma once
#include <stddef.h>
#include "lvgl.h"
void c5_heap_limit(size_t bytes);
size_t c5_heap_free(void);
size_t c5_heap_low(void);
unsigned c5_heap_failures(void);
void *c5_raw_alloc(size_t bytes);
void c5_raw_free(void *pointer);
void *c5_raster_alloc(size_t bytes, lv_color_format_t format);
