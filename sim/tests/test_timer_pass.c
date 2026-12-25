/* A callback that creates and deletes a timer each run must not keep one
 * lv_timer_handler pass alive forever (warm navigation captures did, on the board). */
#include "orb_ui.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>

static unsigned s_churns, s_others;
static void noop(lv_timer_t *timer) { (void)timer; }
static void churn(lv_timer_t *timer)
{
    (void)timer;
    /* Upstream would restart the walk after this and run us again, forever. */
    assert(++s_churns < 64 && "timer handler pass never ended");
    lv_timer_delete(lv_timer_create(noop, 1000, NULL));
}
static void other(lv_timer_t *timer) { (void)timer; s_others++; }

int main(void)
{
    lv_init();
    lv_display_t *display = sim_display_create();
    assert(display); orb_ui_init(NULL);
    lv_timer_t *busy = lv_timer_create(churn, 0, NULL);
    lv_timer_t *peer = lv_timer_create(other, 0, NULL);
    lv_timer_handler();
    assert(s_churns == 1);
    assert(s_others == 1);
    lv_timer_handler();
    assert(s_churns == 2);
    assert(s_others == 2);
    lv_timer_delete(busy);
    lv_timer_delete(peer);
    puts("timer pass: ok");
    return 0;
}
