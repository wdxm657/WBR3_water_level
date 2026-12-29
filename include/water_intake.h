#ifndef WATER_INTAKE_H
#define WATER_INTAKE_H
#include <stdbool.h>
#include <stdint.h>

/* 每下降 1 个百分点对应的毫升数；未来改变容量只改这一项。 */
#ifndef WATER_ML_PER_PERCENT
#define WATER_ML_PER_PERCENT 18u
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
#define WATER_INTAKE_REFILL_ML 100u

typedef enum {
    WATER_SEGMENT_WAIT, WATER_SEGMENT_FIRST, WATER_SEGMENT_RESET,
    WATER_SEGMENT_REFILL, WATER_SEGMENT_TRACK
} WATER_INTAKE_SEGMENT_RESULT_E;

typedef struct {
    uint32_t day, epoch;
    uint16_t base, last, counted_ml;
    bool valid;
} WATER_INTAKE_SEGMENT_T;

/* 每次有效结算更新段状态，返回本笔应增加的整数毫升。 */
uint16_t water_intake_segment_step(WATER_INTAKE_SEGMENT_T *segment, uint32_t day,
                                   uint32_t epoch, bool radar, uint16_t before,
                                   uint16_t level, WATER_INTAKE_SEGMENT_RESULT_E *result);
#endif
