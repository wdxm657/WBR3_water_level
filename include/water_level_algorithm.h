#ifndef WATER_LEVEL_ALGORITHM_H
#define WATER_LEVEL_ALGORITHM_H

#include <stdint.h>

#define WATER_LEVEL_CHANNEL_COUNT 3u

/* 输入按 C2、C3、C4 排列，单位 fF，与串口显示的三位小数对应。
 * 每个有效采样调用一次，返回百分之一百分点（0～10000）。 */
uint16_t water_level_update(const uint32_t cap_ff[WATER_LEVEL_CHANNEL_COUNT]);

/* 至少更新一次后读取，返回最近最多 30 个有效结果的平均值（0～100）。 */
uint8_t water_level_report_percent(void);

#endif
