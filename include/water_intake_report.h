#ifndef WATER_INTAKE_REPORT_H
#define WATER_INTAKE_REPORT_H
#include "tuya_cloud_types.h"

/* 采样线程只获取时间和入队，DP 线程独占统计 KV 和网络上报。 */
BOOL_T water_intake_clock(UINT32_T *day, UINT32_T *stamp);
OPERATE_RET water_intake_submit(UINT16_T qml, UINT32_T day, UINT32_T stamp);
VOID_T water_intake_report_add(UINT16_T qml, UINT32_T day, UINT32_T stamp);
VOID_T water_intake_report_poll(VOID_T);
/* 有效结算帧只更新最新水位邮箱；滤芯更换在 DP 线程处理。 */
VOID_T water_intake_report_level(UINT16_T level);
UINT32_T water_intake_filter_replace(VOID_T);
/* 本地换芯状态，不受 MQTT 和早七点上报窗口影响。 */
BOOL_T water_intake_filter_required(VOID_T);
VOID_T water_intake_report_sync(VOID_T);
#endif
