#include "water_level_calibration_store.h"
#include "tuya_ws_db.h"
#include "tal_log.h"
#include "water_level_algorithm.h"

#include <stddef.h>
#include <string.h>

#define WATER_CAL_KV_KEY "water_level_cal_v1"
#define WATER_CAL_KV_MAGIC 0x574C4341u /* "WLCA" */
#define WATER_CAL_KV_VERSION 1u

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
    uint32_t empty_ff[WATER_LEVEL_CHANNEL_COUNT];
    uint32_t full_ff[WATER_LEVEL_CHANNEL_COUNT];
    uint32_t checksum;
} WATER_CAL_KV_RECORD_T;

/* FNV-1a 校验完整记录（不包含 checksum 本身），识别不完整或错误格式数据。 */
static uint32_t record_checksum(const WATER_CAL_KV_RECORD_T *record)
{
    const BYTE_T *bytes = (const BYTE_T *)record;
    uint32_t hash = 2166136261u;
    for (size_t i = 0; i < offsetof(WATER_CAL_KV_RECORD_T, checksum); ++i) {
        hash ^= bytes[i];
        hash *= 16777619u;
    }
    return hash;
}

bool water_level_calibration_store_load(void)
{
    BYTE_T *data = NULL;
    UINT_T len = 0;
    WATER_CAL_KV_RECORD_T record;
    OPERATE_RET rt = wd_common_read(WATER_CAL_KV_KEY, &data, &len);
    if (rt != OPRT_OK) {
        if (data != NULL) (void)wd_common_free_data(data);
        /* 首次启动没有 KV 属正常情况，保留编译期默认标定。 */
        TAL_PR_NOTICE("water calibration KV not found; use firmware defaults rt=%d", rt);
        return false;
    }
    if (len != sizeof(record)) {
        TAL_PR_WARN("water calibration KV size invalid len=%u expected=%u",
                    (unsigned)len, (unsigned)sizeof(record));
        (void)wd_common_free_data(data);
        return false;
    }
    memcpy(&record, data, sizeof(record));
    (void)wd_common_free_data(data);
    if (record.magic != WATER_CAL_KV_MAGIC || record.version != WATER_CAL_KV_VERSION ||
        record.checksum != record_checksum(&record)) {
        TAL_PR_WARN("water calibration KV header/checksum invalid; use firmware defaults");
        return false;
    }
    if (!water_level_set_calibration(record.empty_ff, record.full_ff)) {
        TAL_PR_WARN("water calibration KV values invalid; use firmware defaults");
        return false;
    }
    TAL_PR_NOTICE("water calibration restored from KV empty=%u,%u,%u full=%u,%u,%u fF",
                  (unsigned)record.empty_ff[0], (unsigned)record.empty_ff[1], (unsigned)record.empty_ff[2],
                  (unsigned)record.full_ff[0], (unsigned)record.full_ff[1], (unsigned)record.full_ff[2]);
    return true;
}

bool water_level_calibration_store_save(void)
{
    WATER_CAL_KV_RECORD_T record = {0};
    water_level_get_calibration(WATER_LEVEL_CAL_EMPTY, record.empty_ff);
    water_level_get_calibration(WATER_LEVEL_CAL_FULL, record.full_ff);
    record.magic = WATER_CAL_KV_MAGIC;
    record.version = WATER_CAL_KV_VERSION;
    record.checksum = record_checksum(&record);
    OPERATE_RET rt = wd_common_write(WATER_CAL_KV_KEY, (const BYTE_T *)&record, sizeof(record));
    if (rt != OPRT_OK) {
        TAL_PR_ERR("water calibration KV write failed rt=%d", rt);
        return false;
    }
    TAL_PR_NOTICE("water calibration saved to KV empty=%u,%u,%u full=%u,%u,%u fF",
                  (unsigned)record.empty_ff[0], (unsigned)record.empty_ff[1], (unsigned)record.empty_ff[2],
                  (unsigned)record.full_ff[0], (unsigned)record.full_ff[1], (unsigned)record.full_ff[2]);
    return true;
}
