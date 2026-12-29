#ifndef WATER_EVENT_LOG_H
#define WATER_EVENT_LOG_H

#include "tuya_cloud_types.h"

/* 包含结尾 NUL；云端 DP199 字符串长度需至少支持 127 字节。 */
#define WATER_EVENT_LOG_BYTES 128u
/* DP199 两次发送尝试的最短间隔；DP 线程的空闲等待也使用此值。 */
#define WATER_EVENT_SEND_INTERVAL_MS 500u

/* 业务线程只提交日志，不在调用线程访问 MQTT。短事件名和字段使用 ASCII。 */
OPERATE_RET water_event_log(CONST CHAR_T *format, ...) __attribute__((format(printf, 1, 2)));
/* 初始化和发送由 DP 模块管理。 */
OPERATE_RET water_event_log_init(VOID_T);
VOID_T water_event_log_poll(VOID_T);

#endif
