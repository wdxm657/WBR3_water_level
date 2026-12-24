#ifndef WATER_DAILY_H
#define WATER_DAILY_H
#include <stdint.h>

#define WATER_DAILY_WINDOW 7u
#define WATER_DAILY_MIN_QML 200u /* 50 mL；所有内部容量使用 1/4 mL。 */
#define WATER_FILTER_CAP_QML 48000u
#define WATER_TANK_CAP_QML 10000u /* 100 个百分点 × 25 mL。 */
#define WATER_UV_FULL_MS 2400000u
#define WATER_DAILY_LOW 1u
#define WATER_DAILY_HIGH 2u

typedef struct {
    uint32_t day, qml;
} WATER_DAILY_ENTRY_T;
typedef struct {
    WATER_DAILY_ENTRY_T history[WATER_DAILY_WINDOW];
    uint32_t count;
    uint32_t filter_used_qml;
    uint32_t filter_start_qml; /* 更换当天，换之前的饮水量不计入新滤芯。 */
    uint32_t alarm_day, alarm;
    uint32_t filter_reset; /* 无平均值时，只有手动换新才显示默认 30 天。 */
} WATER_DAILY_T;

uint32_t water_daily_sum(const WATER_DAILY_T *state);
void water_daily_close(WATER_DAILY_T *state, uint32_t closed_day, uint32_t total_qml,
                       uint32_t alarm_day);
void water_daily_replace(WATER_DAILY_T *state, uint32_t today_qml);
uint32_t water_daily_days(const WATER_DAILY_T *state, uint32_t qml);
uint32_t water_daily_uv_ms(uint16_t level);
uint32_t water_daily_next_date(uint32_t day);
#endif
