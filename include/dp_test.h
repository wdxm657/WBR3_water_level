#ifndef WATER_LEVEL_DP_TEST_H
#define WATER_LEVEL_DP_TEST_H

#include "tuya_cloud_types.h"

/* MQTT 就绪时调用；仅启动一次 10 秒周期上报定时器。 */
VOID_T dp_test_start(VOID_T);


/* 每个函数只推进并上报对应的一个对象 DP，请在 MQTT 就绪的任务上下文调用。
 * DP108 不周期发送，通过 App 下发 Raw 验证原样回报。
 */
OPERATE_RET dp_test_01_switch(VOID_T); /* 总开关 */
OPERATE_RET dp_test_02_work_mode(VOID_T); /* 出水模式 */
OPERATE_RET dp_test_03_filter_days(VOID_T); /* 滤芯剩余天数 */
OPERATE_RET dp_test_04_pump_time(VOID_T); /* 清洗剩余天数 */
OPERATE_RET dp_test_05_dnd(VOID_T); /* 勿扰开关 */
OPERATE_RET dp_test_06_pump_reset(VOID_T); /* 清洗重置状态（只上报，不执行重置） */
OPERATE_RET dp_test_07_filter_life(VOID_T); /* 滤芯寿命设置 */
OPERATE_RET dp_test_08_time_clean(VOID_T); /* 清洗提醒时长 */
OPERATE_RET dp_test_10_water_left(VOID_T); /* 剩余水量百分比 */
OPERATE_RET dp_test_22_water_intake(VOID_T); /* 单次饮水量事件 */
OPERATE_RET dp_test_23_fault(VOID_T); /* 故障告警位图 */
OPERATE_RET dp_test_101_today_intake(VOID_T); /* 当日饮水量 */
OPERATE_RET dp_test_102_use_time(VOID_T); /* 剩余水量可用天数 */
OPERATE_RET dp_test_103_week_avg(VOID_T); /* 近 7 天平均饮水量 */
OPERATE_RET dp_test_104_uv_mode(VOID_T); /* 杀菌模式 */
OPERATE_RET dp_test_105_uv_interval(VOID_T); /* 杀菌间隔 */
OPERATE_RET dp_test_106_dnd_start(VOID_T); /* 勿扰开始时间 */
OPERATE_RET dp_test_107_dnd_end(VOID_T); /* 勿扰结束时间 */
OPERATE_RET dp_test_109_filter_age(VOID_T); /* 距上次更换滤芯的天数 */

#endif
