#ifndef WATER_APP_STORE_H
#define WATER_APP_STORE_H
#include "tuya_cloud_types.h"

/* 应用 KV 白名单，不涉及 SDK 配网、授权、OTA 分区。 */
#define WATER_SETTINGS_KV_KEY "water_user_cfg_v1"
#define WATER_CAL_KV_KEY "water_level_cal_v1"
#define WATER_INTAKE_KV_KEY "water_intake_v1"

OPERATE_RET water_app_store_init(VOID_T);
OPERATE_RET water_app_store_write(CONST CHAR_T *key, CONST BYTE_T *data, UINT_T len);
OPERATE_RET water_app_store_reset(VOID_T);
BOOL_T water_app_store_resetting(VOID_T);
#endif
