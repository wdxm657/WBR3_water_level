/* 主机测试，不参与固件编译。 */
#include <assert.h>
#include "water_output_policy.h"

int main(void)
{
    assert(!water_dnd_in_window(479, 480, 600));
    assert(water_dnd_in_window(480, 480, 600));
    assert(!water_dnd_in_window(600, 480, 600));
    assert(water_dnd_in_window(1320, 1320, 420));
    assert(water_dnd_in_window(0, 1320, 420));
    assert(!water_dnd_in_window(420, 1320, 420));
    assert(!water_dnd_in_window(0, 0, 0));
    assert(water_dnd_in_window(0, 1440, 420));
    /* 勿扰期间两种用户设置都感应；结束后各自回到用户最新设置。 */
    assert(water_effective_motion(false, true));
    assert(water_effective_motion(true, true));
    assert(!water_effective_motion(false, false));
    assert(water_effective_motion(true, false));
    assert(water_level_is_low(999));
    assert(water_level_is_low(1000));
    assert(!water_level_is_low(1001));
    return 0;
}
