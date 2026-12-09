#include "dp_test.h"
#include "dp_process.h"

/* DP1：总开关，0 关 / 1 开。 */
OPERATE_RET set_power_value(INT_T value)
{
    return dp_set_and_report(WATER_DP_SWITCH, value);
}

/* DP2：出水模式，0 持续 / 1 感应。 */
OPERATE_RET set_work_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_WORK_MODE, value);
}

/* DP3：滤芯剩余天数，0～90。 */
OPERATE_RET set_remain_days(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_DAYS, value);
}

/* DP5：勿扰开关，0 关 / 1 开。 */
OPERATE_RET set_dnd_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND, value);
}

/* DP10：剩余水量百分比，0～100。 */
OPERATE_RET set_water_left(INT_T value)
{
    return dp_set_and_report(WATER_DP_WATER_LEFT, value);
}

/* DP23：故障位图，0～0x3F。 */
OPERATE_RET set_fault_bitmap(INT_T value)
{
    return dp_set_and_report(WATER_DP_FAULT, value);
}

/* DP101：当日饮水量，0～1000000 mL。 */
OPERATE_RET set_today_intake(INT_T value)
{
    return dp_set_and_report(WATER_DP_TODAY_INTAKE, value);
}

/* DP102：剩余水量可用天数，0～360。 */
OPERATE_RET set_use_time(INT_T value)
{
    return dp_set_and_report(WATER_DP_USE_TIME, value);
}

/* DP103：近 7 天平均饮水量，0～99999 mL。 */
OPERATE_RET set_week_avg(INT_T value)
{
    return dp_set_and_report(WATER_DP_WEEK_AVG, value);
}

/* DP104：杀菌模式，传枚举下标 0～1。 */
OPERATE_RET set_uv_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_MODE, value);
}

/* DP105：杀菌间隔，传枚举下标 0～4，对应 40/60/80/100/120 分钟。 */
OPERATE_RET set_uv_interval(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_INTERVAL, value);
}

/* DP106：勿扰开始时间，0～1440 分钟。 */
OPERATE_RET set_dnd_start(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_START, value);
}

/* DP107：勿扰结束时间，0～1439 分钟。 */
OPERATE_RET set_dnd_end(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_END, value);
}

/* DP109：距上次更换滤芯的天数，0～366。 */
OPERATE_RET set_filter_age(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_AGE, value);
}
