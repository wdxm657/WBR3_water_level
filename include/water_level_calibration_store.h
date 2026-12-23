#ifndef WATER_LEVEL_CALIBRATION_STORE_H
#define WATER_LEVEL_CALIBRATION_STORE_H

#include <stdbool.h>
#include <stdint.h>
#include "water_level_algorithm.h"

/* 启动时从 TuyaOS KV 恢复标定；无记录/损坏时保留编译期默认值。 */
bool water_level_calibration_store_load(void);
/* 将完整空杯/满杯标定作为一个版本化 KV 记录写入。 */
bool water_level_calibration_store_save(void);

#endif
