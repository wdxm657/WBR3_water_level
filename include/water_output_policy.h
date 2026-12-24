#ifndef WATER_OUTPUT_POLICY_H
#define WATER_OUTPUT_POLICY_H
#include <stdbool.h>

/* 时段左闭右开；相同起止视为空时段。1440 作为开始值时等效次日 00:00。 */
static inline bool water_dnd_in_window(unsigned now, unsigned start, unsigned end)
{
    if (start == 1440u) start = 0;
    if (now >= 1440u || start >= 1440u || end >= 1440u || start == end) return false;
    return start < end ? now >= start && now < end : now >= start || now < end;
}

/* 只计算临时实际模式，不读写 DP 或 KV。 */
static inline bool water_effective_motion(bool configured_motion, bool dnd_active)
{
    return configured_motion || dnd_active;
}

/* 算法单位：0.01 个百分点。10.00% 属于见底。 */
static inline bool water_level_is_low(unsigned level)
{
    return level <= 1000u;
}
#endif
