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
    /* 静置期间从约 81.81% 降到 74.17%，只比较本轮 74.17% → 74.08%。 */
    assert(water_intake_eval(7417, 7408) == 1);
    assert(water_intake_eval(8000, 7860) == 28);
    assert(water_intake_eval(7860, 7780) == 16);
    assert(water_intake_eval(8000, 7976) == 4);
    assert(water_intake_eval(8000, 7996) == 0);
    assert(water_intake_eval(8000, 7995) == 1);
    assert(water_intake_eval(8000, 7975) == 5);
    assert(water_intake_eval(7400, 7600) == 0);
    assert(water_intake_eval(WATER_INTAKE_NO_LEVEL, 7400) == 0);
    assert(water_intake_eval(10000, 0) == 2000);
    puts("water intake checks passed");
    return 0;
}
