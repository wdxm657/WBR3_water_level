#ifndef WATER_OUTPUT_POLICY_H
#define WATER_OUTPUT_POLICY_H
#include <stdbool.h>
#include <stdint.h>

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

/* 定时节点与实际关灯时间独立；无符号差值兼容毫秒计数回绕。 */
static inline bool water_uv_schedule_step(uint32_t now, uint32_t interval, uint32_t *anchor)
{
    uint32_t elapsed = now - *anchor;
    if (elapsed < interval) return false;
    *anchor = now - elapsed % interval;
    return true;
}

/* 算法单位：0.01 个百分点。10.00% 属于见底。 */
static inline bool water_level_is_low(unsigned level)
{
    return level <= 1000u;
}
#endif
