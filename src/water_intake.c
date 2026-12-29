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

uint16_t water_intake_segment_step(WATER_INTAKE_SEGMENT_T *segment, uint32_t day,
                                   uint32_t epoch, bool radar, uint16_t before,
                                   uint16_t level, WATER_INTAKE_SEGMENT_RESULT_E *result)
{
    *result = WATER_SEGMENT_WAIT;
    if (day == 0u || day < segment->day || level > 10000u) return 0;

    /* 离线手动满杯可先开段，首次获得日期时归入当天；取桶换代仍会废弃旧段。 */
    if (segment->valid && segment->day == 0u && epoch == segment->epoch) segment->day = day;
    bool reset = epoch != segment->epoch;
    if (day != segment->day || reset) {
        *segment = (WATER_INTAKE_SEGMENT_T){ .day = day, .epoch = epoch };
        if (reset) {
            /* 取桶或标定前后的读数不可比较，以恢复后的有效水位开段。 */
            segment->valid = true;
            segment->base = segment->last = level;
            *result = WATER_SEGMENT_RESET;
            return 0;
        }
    }

    if (!radar) return 0;
    if (!segment->valid) {
        if (before > 10000u) return 0;
        segment->valid = true;
        segment->base = segment->last = before;
        *result = WATER_SEGMENT_FIRST;
    } else {
        *result = WATER_SEGMENT_TRACK;
    }

    /* 直接比较水位差的精确换算结果，严格大于 100 mL 才判为补水。 */
    if (level > segment->last && (uint32_t)(level - segment->last) * WATER_ML_PER_PERCENT >
                                  WATER_INTAKE_REFILL_ML * WATER_LEVEL_UNITS_PER_PERCENT) {
        segment->base = segment->last = level;
        segment->counted_ml = 0;
        *result = WATER_SEGMENT_REFILL;
        return 0;
    }
    segment->last = level;
    uint32_t used = level < segment->base ? water_level_to_ml(segment->base - level) : 0u;
    /* 只增加超过本段已计量的部分，小幅回升不回扣，也不重复累计。 */
    if (used <= segment->counted_ml) return 0;
    uint16_t delta = (uint16_t)(used - segment->counted_ml);
    segment->counted_ml = (uint16_t)used;
    return delta;
}
