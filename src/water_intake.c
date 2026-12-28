#include "water_intake.h"

static void set_ticket(WATER_INTAKE_GATE_T *gate, uint32_t kind)
{
    /* 低两位是结算类型，第 2 位记录雷达来源，其余位区分票据。 */
    const uint32_t flags = WATER_INTAKE_KIND_MASK | WATER_INTAKE_RADAR_EVENT;
    gate->ticket = ((gate->ticket & ~flags) + flags + 1u) | kind;
    if (kind != WATER_INTAKE_IDLE && gate->motion) gate->ticket |= WATER_INTAKE_RADAR_EVENT;
}

void water_intake_gate_step(WATER_INTAKE_GATE_T *gate, bool enabled, bool radar_high,
                            uint32_t now, uint32_t ack)
{
    if (!enabled) {
        if (gate->enabled) set_ticket(gate, WATER_INTAKE_IDLE);
        gate->enabled = gate->motion = gate->timing = false;
        gate->need_base = true;
        return;
    }
    if (!gate->enabled) gate->need_base = gate->enabled = true;
    uint32_t kind = gate->ticket & WATER_INTAKE_KIND_MASK;
    if (kind != WATER_INTAKE_IDLE && ack == gate->ticket) {
        if (kind == WATER_INTAKE_BASE) gate->need_base = false;
        gate->timing = gate->motion = false;
        set_ticket(gate, WATER_INTAKE_IDLE);
        kind = WATER_INTAKE_IDLE;
    }
    if (radar_high) {
        if (kind != WATER_INTAKE_IDLE) set_ticket(gate, WATER_INTAKE_IDLE);
        gate->motion = true;
        gate->timing = false;
        return;
    }
    if ((!gate->need_base && !gate->motion) || kind != WATER_INTAKE_IDLE) return;
    if (!gate->timing) {
        gate->timing = true;
        gate->low_since = now;
    } else if (now - gate->low_since >= 10000u) {
        set_ticket(gate, gate->need_base ? WATER_INTAKE_BASE : WATER_INTAKE_DRINK);
    }
}

uint16_t water_intake_eval(uint16_t before, uint16_t after)
{
    if (before > 10000u || after >= before) return 0;
    uint32_t ml = water_level_to_ml(before - after);
    /* 本次下降直接换算为整数毫升，不设额外最小量门限。 */
    return ml <= WATER_INTAKE_MAX_ML ? (uint16_t)ml : 0;
}
