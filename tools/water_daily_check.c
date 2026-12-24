/* 主机回归测试，不参与固件构建。 */
#include "water_daily.h"
#include <assert.h>
#include <stdio.h>

static WATER_DAILY_T last_day(uint32_t first_six, uint32_t seventh)
{
    WATER_DAILY_T s = {0};
    for (uint32_t i = 1; i <= 6; ++i) water_daily_close(&s, 20261200u+i, first_six, 20261201u+i);
    assert(!s.alarm);
    water_daily_close(&s, 20261207u, seventh, 20261208u);
    assert(s.count == 7 && s.alarm_day == 20261208u);
    return s;
}

int main(void)
{
    WATER_DAILY_T s = {0};
    water_daily_close(&s, 20261201u, 199u, 20261202u);
    assert(!s.count && s.filter_used_qml == 199u);
    water_daily_close(&s, 20261202u, 200u, 20261203u);
    assert(s.count == 1 && water_daily_sum(&s) == 200u);
    assert(water_daily_days(&s, 10000u) == 50u);
    water_daily_replace(&s, 1000u);
    assert(s.filter_used_qml == 0 && s.filter_reset);
    water_daily_close(&s, 20261203u, 1400u, 20261204u);
    assert(s.count == 2 && water_daily_sum(&s) == 1600u && s.filter_used_qml == 400u);
    assert(last_day(580u, 720u).alarm == 0);
    assert(last_day(580u, 721u).alarm == WATER_DAILY_HIGH);
    assert(last_day(620u, 480u).alarm == 0);
    assert(last_day(620u, 479u).alarm == WATER_DAILY_LOW);
    s = last_day(580u, 721u);
    water_daily_close(&s, 20261208u, 200u, 20261209u);
    assert(s.history[0].day == 20261202u && s.history[6].day == 20261208u);
    assert(water_daily_next_date(20240229u) == 20240301u);
    assert(water_daily_next_date(20261231u) == 20270101u);
    assert(water_daily_uv_ms(0) == 0 && water_daily_uv_ms(5000) == 1200000u && water_daily_uv_ms(10000) == 2400000u);
    puts("water daily checks passed");
    return 0;
}
