#ifndef WATER_INTAKE_H
#define WATER_INTAKE_H
#include <stdbool.h>
#include <stdint.h>

/* 单位：0.01 个百分点，亦即 0.25 mL。默认噪声门限为 5 mL，待实测。 */
#ifndef WATER_INTAKE_NOISE_LEVEL
#define WATER_INTAKE_NOISE_LEVEL 20u
#endif
#define WATER_INTAKE_MAX_QML 8000u
#define WATER_INTAKE_MAX_DAILY_QML 4000000u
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
typedef struct {
    bool valid;
    uint16_t level;
} WATER_INTAKE_BASELINE_T;
void water_intake_gate_step(WATER_INTAKE_GATE_T *gate, bool enabled, bool radar_high,
                            uint32_t now, uint32_t ack);
uint16_t water_intake_eval(WATER_INTAKE_BASELINE_T *baseline, unsigned kind, uint16_t level);
#endif
