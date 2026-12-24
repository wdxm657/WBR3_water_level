#include "water_daily.h"
#include <string.h>

uint32_t water_daily_sum(const WATER_DAILY_T *state)
{
    uint32_t sum = 0;
    for (uint32_t i = 0; i < state->count; ++i) sum += state->history[i].qml;
    return sum;
}

uint32_t water_daily_days(const WATER_DAILY_T *state, uint32_t qml)
{
    uint32_t sum = water_daily_sum(state);
    /* 直接用平均值的分子/分母相除，不使用 DP103 舍入后的整数。 */
    return sum ? qml * state->count / sum : 0;
}

uint32_t water_daily_next_date(uint32_t day)
{
    static const unsigned days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned year = day / 10000u, month = day / 100u % 100u, date = day % 100u;
    if (!year || month < 1 || month > 12 || date < 1) return 0;
    unsigned end = days[month - 1];
    if (month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0)) ++end;
    if (date < end) return day + 1u;
    return month < 12 ? year * 10000u + (month + 1u) * 100u + 1u : (year + 1u) * 10000u + 101u;
}

void water_daily_close(WATER_DAILY_T *state, uint32_t closed_day, uint32_t total_qml,
                       uint32_t alarm_day)
{
    /* 滤芯消耗计入所有饮水日，低于 50 mL 只不纳入平均。 */
    uint32_t used = total_qml > state->filter_start_qml ? total_qml - state->filter_start_qml : 0;
    state->filter_start_qml = 0;
    state->filter_used_qml += used;
    if (state->filter_used_qml > WATER_FILTER_CAP_QML) state->filter_used_qml = WATER_FILTER_CAP_QML;
    if (total_qml >= WATER_DAILY_MIN_QML) {
        if (state->count == WATER_DAILY_WINDOW) {
            memmove(state->history, state->history + 1, sizeof(state->history[0]) * (WATER_DAILY_WINDOW - 1));
            --state->count;
        }
        state->history[state->count++] = (WATER_DAILY_ENTRY_T){closed_day, total_qml};
    }
    state->alarm_day = alarm_day;
    state->alarm = 0;
    /* 第 7 笔有效日结即开始比较；整型交叉相乘保留严格 0.8 / 1.2 边界。 */
    if (state->count == WATER_DAILY_WINDOW && water_daily_next_date(closed_day) == alarm_day) {
        uint32_t sample = total_qml * state->count * 5u;
        uint32_t sum = water_daily_sum(state);
        if (sample > sum * 6u) state->alarm = WATER_DAILY_HIGH;
        else if (sample < sum * 4u) state->alarm = WATER_DAILY_LOW;
    }
}

void water_daily_replace(WATER_DAILY_T *state, uint32_t today_qml)
{
    state->filter_used_qml = 0;
    state->filter_start_qml = today_qml;
    state->filter_reset = 1;
}

uint32_t water_daily_uv_ms(uint16_t level)
{
    return (level > 10000u ? 10000u : level) * (WATER_UV_FULL_MS / 10000u);
}
