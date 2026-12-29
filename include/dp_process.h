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
    WATER_DP_WATER_INTAKE = 22,
    WATER_DP_DND = 5,
    WATER_DP_WATER_LEFT = 10,
    WATER_DP_FAULT = 23,
    WATER_DP_TODAY_INTAKE = 101,
    WATER_DP_USE_TIME = 102,
    WATER_DP_WEEK_AVG = 103,
    WATER_DP_UV_MODE = 104,
    WATER_DP_UV_INTERVAL = 105,
    WATER_DP_DND_START = 106,
    WATER_DP_DND_END = 107,
    WATER_DP_FILTER_AGE = 109,
    WATER_DP_WEIGHT_CALIBRATE = 108,
    WATER_DP_FILTER_REPLACE = 110,
    WATER_DP_EVENT_LOG = 199, /* 只上报字符串，通过 water_event_log() 发送。 */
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

/* DP2 固件枚举下标，对应产品定义 Continuous / Motion_Activated。 */
enum { WATER_MODE_CONTINUOUS = 0, WATER_MODE_MOTION = 1 };

/* DB 初始化后、注册 SDK 回调前调用，恢复用户设置并启动 DP 线程。 */
OPERATE_RET dp_process_init(VOID_T);
/* OTA 期间暂停应用 DP 发送，业务统计仍可保存。 */
VOID_T dp_set_ota_active(BOOL_T active);
BOOL_T dp_reports_paused(VOID_T);
OPERATE_RET dp_send_intake_event(CONST TY_OBJ_DP_S *event);
/* 对象 DP 下发复制后排入 DP 工作队列；回调不直接执行 SDK 上报。 */
VOID_T dp_obj_process(CONST TY_OBJ_DP_S *dps, UINT_T count);
/* 当前产品没有 Raw DP；复制有限预览后交由 DP 工作线程记录并拒绝。 */
VOID_T dp_raw_process(UINT8_T dpid, CONST UINT8_T *data, UINT_T len);
/* 查询请求复制后排队；count 为 0 时查询全部已知对象状态。 */
VOID_T dp_query_process(CONST UINT8_T *dpids, UINT_T count);
/* MQTT 上线或重连时将状态同步请求排入 DP 工作队列。 */
OPERATE_RET dp_sync_state(VOID_T);

/* 读取缓存中的可写设置；枚举返回的是 JSON 下标。 */
OPERATE_RET dp_get_setting(WATER_DP_ID_E dpid, INT_T *value);
/* 兼容接口：设备始终开机，mode 为用户配置。 */
OPERATE_RET dp_get_pump_settings(BOOL_T *power, INT_T *mode);

/* 水泵读取同一批用户设置；短按事件由 DP 线程执行切换和 KV 写入。 */
/* 同一把锁下读取杀菌模式和定时间隔，沿用 DP104/105 的 KV 设置。 */
OPERATE_RET dp_get_uv_config(INT_T *mode, INT_T *interval);
OPERATE_RET dp_get_pump_config(INT_T *mode, INT_T *dnd, INT_T *start, INT_T *end);
OPERATE_RET dp_toggle_work_mode(VOID_T);
/* 真实水位低阈值和换芯状态供 LED 使用；DP23 合并各自的位。 */
VOID_T dp_update_low_water(BOOL_T low);
BOOL_T dp_low_water(VOID_T);

/* 排队上报本地采集的只读数值或位图；返回值表示入队结果。 */
OPERATE_RET dp_report_telemetry(WATER_DP_ID_E dpid, INT_T value);

/* 排队设置并上报对象 DP；返回值表示入队结果，不接受 DP110 等瞬时动作。 */
OPERATE_RET dp_set_and_report(WATER_DP_ID_E dpid, INT_T value);

/* 仅供 DP 分发线程：发布日统计，并且只更新 DP23 的饮水告警位。 */
OPERATE_RET dp_publish_daily_value(WATER_DP_ID_E id, INT_T value);
OPERATE_RET dp_publish_intake_alarm(UINT32_T bits);
OPERATE_RET dp_publish_filter_alarm(BOOL_T required);

/* 具名业务接口统一复用 DP 工作队列。 */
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

#ifdef __cplusplus
}
#endif
#endif
