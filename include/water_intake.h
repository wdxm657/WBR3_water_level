#ifndef WATER_INTAKE_H
#define WATER_INTAKE_H
#include <stdbool.h>
#include <stdint.h>

/* 每下降 1 个百分点对应的毫升数；未来改变容量只改这一项。 */
#ifndef WATER_ML_PER_PERCENT
#define WATER_ML_PER_PERCENT 20u
#endif
/* 水位原始单位为 0.01 个百分点；容量采用整数 mL，向下取整。 */
#define WATER_LEVEL_UNITS_PER_PERCENT 100u
static inline uint32_t water_level_to_ml(uint32_t level)
{
    return level * WATER_ML_PER_PERCENT / WATER_LEVEL_UNITS_PER_PERCENT;
}
#define WATER_INTAKE_MAX_ML 2000u
#define WATER_INTAKE_MAX_DAILY_ML 1000000u
#define WATER_INTAKE_IDLE 0u
#define WATER_INTAKE_BASE 1u
#define WATER_INTAKE_DRINK 2u
#define WATER_INTAKE_KIND_MASK 3u
/* 雷达高转低后满 10 秒，与是否需要建立饮水基准独立。 */
#define WATER_INTAKE_RADAR_EVENT 4u

typedef struct {
    bool enabled, need_base, motion, timing;
    uint32_t low_since, ticket;
} WATER_INTAKE_GATE_T;
/* 大于满量程即表示没有可用于本次事件的基线。 */
#define WATER_INTAKE_NO_LEVEL UINT16_MAX
void water_intake_gate_step(WATER_INTAKE_GATE_T *gate, bool enabled, bool radar_high,
                            uint32_t now, uint32_t ack);
uint16_t water_intake_eval(uint16_t before, uint16_t after);
#endif
