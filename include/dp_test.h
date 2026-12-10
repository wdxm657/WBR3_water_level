#ifndef WATER_LEVEL_DP_TEST_H
#define WATER_LEVEL_DP_TEST_H

#include "tuya_cloud_types.h"

/* MQTT 就绪后可直接调用；每次只上报传入的值，没有定时器。
 * 越界值返回 OPRT_INVALID_PARM；枚举参数是产品 JSON 中的下标。
 * DP22 使用普通 dp_set_and_report；DP110 由 App 下发 true 触发，重报 DP3、DP109 并回报 false。
 */
OPERATE_RET set_power_value(INT_T value); /* DP1：总开关，0 关 / 1 开。 */
OPERATE_RET set_work_mode(INT_T value); /* DP2：出水模式，0 持续 / 1 感应。 */
OPERATE_RET set_remain_days(INT_T value); /* DP3：滤芯剩余天数，0～90。 */
OPERATE_RET set_water_intake(INT_T value); /* DP22：单次饮水量事件，0～2000 mL。 */
OPERATE_RET set_dnd_mode(INT_T value); /* DP5：勿扰开关，0 关 / 1 开。 */
OPERATE_RET set_water_left(INT_T value); /* DP10：剩余水量百分比，0～100。 */
OPERATE_RET set_fault_bitmap(INT_T value); /* DP23：故障位图，0～0x3F。 */
OPERATE_RET set_today_intake(INT_T value); /* DP101：当日饮水量，0～1000000 mL。 */
OPERATE_RET set_use_time(INT_T value); /* DP102：剩余水量可用天数，0～360。 */
OPERATE_RET set_week_avg(INT_T value); /* DP103：近 7 天平均饮水量，0～99999 mL。 */
OPERATE_RET set_uv_mode(INT_T value); /* DP104：杀菌模式，传枚举下标 0～1。 */
OPERATE_RET set_uv_interval(INT_T value); /* DP105：杀菌间隔，传枚举下标 0～4，对应 40/60/80/100/120 分钟。 */
OPERATE_RET set_dnd_start(INT_T value); /* DP106：勿扰开始时间，0～1440 分钟。 */
OPERATE_RET set_dnd_end(INT_T value); /* DP107：勿扰结束时间，0～1439 分钟。 */
OPERATE_RET set_filter_age(INT_T value); /* DP109：距上次更换滤芯的天数，0～366。 */

/* 由 UART0 测试任务按接收片段调用，内部组装以 LF 结束的命令。 */
VOID_T dp_test_uart_receive(CONST BYTE_T *data, UINT_T len);

#endif
