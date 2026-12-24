#ifndef WATER_LEVEL_ALGORITHM_H
#define WATER_LEVEL_ALGORITHM_H

#include <stdbool.h>
#include <stdint.h>

#define WATER_LEVEL_CHANNEL_COUNT 3u

/* 输入按 C2、C3、C4 排列，单位 fF，与串口显示的三位小数对应。
 * 每个有效采样调用一次，返回百分之一百分点（0～10000）。 */
/* 清除历史窗口，不改变空杯/满杯标定。 */
void water_level_reset_filters(void);
uint16_t water_level_update(const uint32_t cap_ff[WATER_LEVEL_CHANNEL_COUNT]);

/* 至少更新一次后读取，返回最近最多 30 个有效结果的平均值（0～100）。 */
uint8_t water_level_report_percent(void);

typedef enum { WATER_LEVEL_CAL_EMPTY = 0, WATER_LEVEL_CAL_FULL = 1 } WATER_LEVEL_CAL_POINT_E;
/* UART 投递单条请求；已有请求时返回 false，不覆盖。 */
bool water_level_request_calibration(WATER_LEVEL_CAL_POINT_E point);
int water_level_take_calibration_request(void);
/* 仅采样任务调用；无效标定不修改当前基准与滤波状态。 */
bool water_level_apply_calibration(const uint32_t cap_ff[WATER_LEVEL_CHANNEL_COUNT], WATER_LEVEL_CAL_POINT_E point);
/* 读取当前空杯/满杯标定值，单位为 fF；用于调试日志和上位机显示。 */
void water_level_get_calibration(WATER_LEVEL_CAL_POINT_E point, uint32_t cap_ff[WATER_LEVEL_CHANNEL_COUNT]);
/* 原子替换空杯/满杯两组基准；只接受合理且总跨度为正的数据。 */
bool water_level_set_calibration(const uint32_t empty_ff[WATER_LEVEL_CHANNEL_COUNT],
                                 const uint32_t full_ff[WATER_LEVEL_CHANNEL_COUNT]);

#endif
