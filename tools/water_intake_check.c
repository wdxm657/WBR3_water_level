/* 主机回归测试；不参与固件构建。编译方式见 doc/water_intake_debug.md。 */
#include <assert.h>
#include <stdio.h>
#include "water_intake.h"

int main(void)
{
    WATER_INTAKE_GATE_T g = {0};
    uint32_t ack = 0;
    water_intake_gate_step(&g, true, false, 0, ack);
    water_intake_gate_step(&g, true, false, 9999, ack);
    assert(g.ticket == 0);
    water_intake_gate_step(&g, true, false, 10000, ack);
    ack = g.ticket;
    assert((ack & 3u) == WATER_INTAKE_BASE);
    water_intake_gate_step(&g, true, false, 10001, ack);
    water_intake_gate_step(&g, true, true, 11000, ack);
    water_intake_gate_step(&g, true, false, 12000, ack);
    water_intake_gate_step(&g, true, true, 21999, ack);
    water_intake_gate_step(&g, true, false, 22000, ack);
    water_intake_gate_step(&g, true, false, 31999, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_IDLE);
    water_intake_gate_step(&g, true, false, 32000, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_DRINK);
    water_intake_gate_step(&g, false, false, 32001, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_IDLE);
    water_intake_gate_step(&g, true, false, 33000, ack);
    water_intake_gate_step(&g, true, false, 43000, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_BASE);
    WATER_INTAKE_SEGMENT_T seg = {0};
    WATER_INTAKE_SEGMENT_RESULT_E r;
    const uint32_t day = 20261228u;
    /* 开机静置不设段初；首笔从雷达触发前水位算起。 */
    assert(water_intake_segment_step(&seg, day, 0, false, 8000, 7900, &r) == 0 && !seg.valid);
    assert(water_intake_segment_step(&seg, day, 0, true, WATER_INTAKE_NO_LEVEL, 7900, &r) == 0 && !seg.valid);
    assert(water_intake_segment_step(&seg, day, 0, true, 8000, 7900, &r) == WATER_ML_PER_PERCENT && r == WATER_SEGMENT_FIRST);
    /* 回升不回扣；下一笔补计两轮之间的下降，而非只看本轮。 */
    assert(water_intake_segment_step(&seg, day, 0, true, 7900, 7950, &r) == 0);
    assert(water_intake_segment_step(&seg, day, 0, true, 7850, 7800, &r) == WATER_ML_PER_PERCENT);
    const uint16_t threshold = WATER_INTAKE_REFILL_ML * WATER_LEVEL_UNITS_PER_PERCENT / WATER_ML_PER_PERCENT;
    assert(water_intake_segment_step(&seg, day, 0, true, 7800, 7800 + threshold, &r) == 0 && r == WATER_SEGMENT_TRACK);
    assert(water_intake_segment_step(&seg, day, 0, true, 7800, 7800, &r) == 0);
    assert(water_intake_segment_step(&seg, day, 0, true, 7800, 7801 + threshold, &r) == 0 && r == WATER_SEGMENT_REFILL);
    assert(water_intake_segment_step(&seg, day, 0, true, 7801 + threshold, 7701 + threshold, &r) == WATER_ML_PER_PERCENT);
    /* 换桶或标定后重开段，新桶水更少也不作饮水量。 */
    assert(water_intake_segment_step(&seg, day, 1, false, WATER_INTAKE_NO_LEVEL, 5000, &r) == 0 && r == WATER_SEGMENT_RESET);
    assert(water_intake_segment_step(&seg, day, 1, true, 5000, 4900, &r) == WATER_ML_PER_PERCENT);
    assert(water_intake_segment_step(&seg, day + 1, 1, true, 4800, 4700, &r) == WATER_ML_PER_PERCENT && r == WATER_SEGMENT_FIRST);
    assert(water_intake_segment_step(&seg, day, 1, true, 4700, 4600, &r) == 0 && seg.base == 4800);
    /* 多次小于 1 mL 的降幅最后合起来能计量。 */
    seg = (WATER_INTAKE_SEGMENT_T){0};
    uint16_t steps = (WATER_LEVEL_UNITS_PER_PERCENT + WATER_ML_PER_PERCENT - 1) / WATER_ML_PER_PERCENT;
    for (uint16_t i = 1; i < steps; ++i)
        assert(water_intake_segment_step(&seg, day, 0, true, 8000, 8000 - i, &r) == 0);
    assert(water_intake_segment_step(&seg, day, 0, true, 8000, 8000 - steps, &r) == 1);
    puts("water intake checks passed");
    return 0;
}
