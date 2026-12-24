/* 主机回归测试；不参与固件构建。编译方式见 doc/water_intake_debug.md。 */
#include <assert.h>
#include <stdio.h>
#include "water_intake.h"

int main(void)
{
    WATER_INTAKE_GATE_T g = {0};
    WATER_INTAKE_BASELINE_T b = {0};
    uint32_t ack = 0;
    water_intake_gate_step(&g, true, false, 0, ack);
    water_intake_gate_step(&g, true, false, 9999, ack);
    assert(g.ticket == 0);
    water_intake_gate_step(&g, true, false, 10000, ack);
    ack = g.ticket;
    assert((ack & 3u) == WATER_INTAKE_BASE);
    assert(water_intake_eval(&b, WATER_INTAKE_BASE, 8000) == 0);
    water_intake_gate_step(&g, true, false, 10001, ack);
    water_intake_gate_step(&g, true, true, 11000, ack);
    water_intake_gate_step(&g, true, false, 12000, ack);
    water_intake_gate_step(&g, true, true, 21999, ack);
    water_intake_gate_step(&g, true, false, 22000, ack);
    water_intake_gate_step(&g, true, false, 31999, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_IDLE);
    water_intake_gate_step(&g, true, false, 32000, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_DRINK);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 7860) == 140);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 7780) == 80);
    water_intake_gate_step(&g, false, false, 32001, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_IDLE);
    water_intake_gate_step(&g, true, false, 33000, ack);
    water_intake_gate_step(&g, true, false, 43000, ack);
    assert((g.ticket & 3u) == WATER_INTAKE_BASE);
    assert(water_intake_eval(&b, WATER_INTAKE_BASE, 6000) == 0);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 6400) == 0 && b.level == 6000);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 6401) == 0 && b.level == 6401);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 6382) == 0 && b.level == 6401);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 6381) == 20);
    assert(water_intake_eval(&b, WATER_INTAKE_BASE, 9500) == 0);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 1499) == 0 && b.level == 1499);
    assert(water_intake_eval(&b, WATER_INTAKE_BASE, 9500) == 0);
    assert(water_intake_eval(&b, WATER_INTAKE_DRINK, 1500) == 8000);
    puts("water intake checks passed");
    return 0;
}
