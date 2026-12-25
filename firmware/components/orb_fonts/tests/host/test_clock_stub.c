/* These synthetic loader records have no clock roles or real glyph pixels.
 * The real LVGL clock decoder is exercised by sim/tests/test_clock_d1.c. */
#include "orb_fonts_private.h"
#include <assert.h>
size_t orb_fonts_clock_prepare(lv_font_t *font) { (void)font; assert(false); return 0; }
void orb_fonts_clock_release(lv_font_t *font) { (void)font; }
