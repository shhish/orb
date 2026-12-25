#undef CONFIG_ORB_ADMISSION_PROFILE
#include "orb_admission_profile.h"
#include <assert.h>

int main(void)
{
    int effects = 0;
    ORB_ADMISSION_SLICE((void *)(long)++effects, ++effects, ++effects, ++effects, "surface", "unit");
    ORB_ADMISSION_UNIT(++effects, "unit");
    assert(effects == 0);
    orb_admission_profile_finish(NULL, "settled");
    return 0;
}
