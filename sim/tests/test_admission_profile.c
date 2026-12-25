#include "orb_admission_profile.h"
#include "sim_display.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int64_t s_now;
static unsigned s_lines;
static char s_logs[32][384];
static int s_owner, s_other;
int64_t admission_test_now(void) { return s_now; }
void admission_test_log(const char *line)
{
    assert(s_lines < 32);
    snprintf(s_logs[s_lines++], sizeof(s_logs[0]), "%s", line);
}

static void early_unit(lv_obj_t *parent)
{
    ORB_ADMISSION_UNIT(3, "agents.glance.caption");
    lv_label_create(parent);
    lv_obj_t *transient = lv_obj_create(parent);
    lv_obj_delete(transient);
    s_now += 9001;
    return; /* Cleanup must count the deleted object and log this unit once. */
}

static void nested(void)
{
    ORB_ADMISSION_SLICE(&s_owner, 3, 7, true, "Agents", "workspace.render");
    lv_obj_t *page = lv_obj_create(lv_screen_active());
    {
        ORB_ADMISSION_SLICE(&s_owner, 3, 7, true, "Agents", "screen.compose");
        early_unit(page);
    }
    orb_admission_profile_finish(&s_owner, "settled");
    /* The summary is deferred until the final slice's cleanup, so it includes
     * work and creations after a finish requested inside the callback. */
    assert(s_lines == 2);
    lv_obj_create(page);
    s_now += 11;
    lv_obj_delete(page);
}

int main(void)
{
    lv_init();
    lv_display_t *display = sim_display_create();
    assert(display);
    nested();
    assert(s_lines == 4);
    assert(strstr(s_logs[0], "unit=agents.glance.caption us=9001 objects_created=2"));
    assert(strstr(s_logs[1], "slice surface=Agents id=3 admission=7 unit=screen.compose"));
    assert(strstr(s_logs[2], "unit=workspace.render us=9012 objects_created=4"));
    assert(strstr(s_logs[3], "summary surface=Agents id=3 admission=7 slices=1 max_slice_us=9012 total_us=9012 objects_created=4"));
    assert(strstr(s_logs[3], "max_unit_us=9001 max_unit=agents.glance.caption status=settled"));
    {
        ORB_ADMISSION_SLICE(&s_owner, 2, 8, true, "Apps", "workspace.render");
        ORB_ADMISSION_UNIT(2, "apps.row");
        s_now += 8000; /* Strictly longer than 8 ms, not >= 8 ms. */
        orb_admission_profile_finish(&s_owner, "cancelled");
    }
    assert(s_lines == 5 && strstr(s_logs[4], "surface=Apps") && strstr(s_logs[4], "status=cancelled"));
    {
        ORB_ADMISSION_SLICE(&s_owner, 3, 9, true, "Agents", "workspace.render");
    }
    {
        ORB_ADMISSION_SLICE(&s_other, 12, 10, true, "Dot", "workspace.render");
        orb_admission_profile_finish(&s_other, "destroyed");
    }
    assert(s_lines == 7 && strstr(s_logs[5], "status=superseded") && strstr(s_logs[6], "status=destroyed"));
    {
        ORB_ADMISSION_SLICE(&s_owner, 3, 11, false, "Agents", "not_an_admission");
        ORB_ADMISSION_UNIT(3, "quiet.value_update");
        s_now += 12000;
    }
    assert(s_lines == 7);
    lv_display_delete(display); lv_deinit();
    puts("admission profiler: thresholds, gross creations, early returns, nested totals and lifetime passed");
    return 0;
}
