#ifndef WATER_LEVEL_DP_PROCESS_H
#define WATER_LEVEL_DP_PROCESS_H

#include "tuya_cloud_com_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 产品 JSON 中的 DP ID；编号必须与 App 和云端定义一致。 */
typedef enum {
    WATER_DP_SWITCH = 1,
    WATER_DP_WORK_MODE = 2,
    WATER_DP_FILTER_DAYS = 3,
    WATER_DP_PUMP_TIME = 4,
    WATER_DP_DND = 5,
    WATER_DP_PUMP_RESET = 6,
    WATER_DP_FILTER_LIFE = 7,
    WATER_DP_TIME_CLEAN = 8,
    WATER_DP_WATER_LEFT = 10,
    WATER_DP_WATER_INTAKE = 22,
    WATER_DP_FAULT = 23,
    WATER_DP_TODAY_INTAKE = 101,
    WATER_DP_USE_TIME = 102,
    WATER_DP_WEEK_AVG = 103,
    WATER_DP_UV_MODE = 104,
    WATER_DP_UV_INTERVAL = 105,
    WATER_DP_DND_START = 106,
    WATER_DP_DND_END = 107,
    WATER_DP_FILTER_REPLACE = 108,
    WATER_DP_FILTER_AGE = 109,
} WATER_DP_ID_E;

/* DP23 告警位图，位号按 JSON 中的 label 数组顺序排列。 */
enum {
    WATER_FAULT_LOW_WATER            = 1u << 0,
    WATER_FAULT_FILTER_REPLACE       = 1u << 1,
    WATER_FAULT_TANK_NOT_SEATED      = 1u << 2,
    WATER_FAULT_LOW_INTAKE           = 1u << 3,
    WATER_FAULT_LOW_WATER_PUMP_STOP  = 1u << 4,
    WATER_FAULT_EXCESSIVE_INTAKE     = 1u << 5,
};

/* 注册 SDK 回调前调用一次，初始化状态互斥锁。 */
OPERATE_RET dp_process_init(VOID_T);
/* 处理对象 DP 下发并回报通过校验的值。 */
VOID_T dp_obj_process(CONST TY_OBJ_DP_S *dps, UINT_T count);
/* 校验并原样回报 DP108 Raw，不执行滤芯更换。 */
VOID_T dp_raw_process(UINT8_T dpid, CONST UINT8_T *data, UINT_T len);
/* 按指定 ID 回复当前状态；count 为 0 时查询全部已知对象状态。 */
VOID_T dp_query_process(CONST UINT8_T *dpids, UINT_T count);
/* MQTT 上线或重连时同步已知对象状态。 */
OPERATE_RET dp_sync_state(VOID_T);

/* 读取缓存中的可写设置；枚举返回的是 JSON 下标。 */
OPERATE_RET dp_get_setting(WATER_DP_ID_E dpid, INT_T *value);

/* 上报本地采集的只读数值、位图或 DP22 饮水事件。
 * 普通遥测即使上报失败也更新缓存；DP22 不缓存、不重放。
 */
OPERATE_RET dp_report_telemetry(WATER_DP_ID_E dpid, INT_T value);

/* 按当前状态推进指定对象 DP，并单独上报，不触发硬件动作。
 * next_value 在锁内调用，不能阻塞，必须返回 0 到 max 之间的合法值。
 */
typedef INT_T (*DP_NEXT_VALUE_CB)(DP_PROP_TP_E type, INT_T current, INT_T max);
OPERATE_RET dp_advance_and_report(WATER_DP_ID_E dpid, DP_NEXT_VALUE_CB next_value);

#ifdef __cplusplus
}
#endif
#endif
