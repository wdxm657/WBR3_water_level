#include "water_app_store.h"
#include "tal_mutex.h"
#include "tal_log.h"
#include "tuya_ws_db.h"

static MUTEX_HANDLE sg_store_lock;
static UINT32_T sg_resetting;

OPERATE_RET water_app_store_init(VOID_T)
{
    if (sg_store_lock) return OPRT_OK;
    return tal_mutex_create_init(&sg_store_lock);
}

BOOL_T water_app_store_resetting(VOID_T)
{
    return __atomic_load_n(&sg_resetting, __ATOMIC_ACQUIRE) != 0u;
}

OPERATE_RET water_app_store_write(CONST CHAR_T *key, CONST BYTE_T *data, UINT_T len)
{
    if (!sg_store_lock || water_app_store_resetting()) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tal_mutex_lock(sg_store_lock);
    if (rt != OPRT_OK) return rt;
    /* 解绑可能发生在等待锁期间；锁内复查，阻止旧数据回写。 */
    rt = water_app_store_resetting() ? OPRT_RESOURCE_NOT_READY : wd_common_write(key, data, len);
    tal_mutex_unlock(sg_store_lock);
    return rt;
}

OPERATE_RET water_app_store_reset(VOID_T)
{
    static const CHAR_T *const keys[] = {WATER_SETTINGS_KV_KEY, WATER_CAL_KV_KEY, WATER_INTAKE_KV_KEY};
    if (!sg_store_lock) return OPRT_RESOURCE_NOT_READY;
    __atomic_store_n(&sg_resetting, 1u, __ATOMIC_RELEASE);
    OPERATE_RET rt = tal_mutex_lock(sg_store_lock);
    if (rt != OPRT_OK) return rt;
    OPERATE_RET first = OPRT_OK;
    for (UINT_T i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        rt = wd_common_delete(keys[i]);
        if (rt != OPRT_OK && rt != OPRT_NOT_FOUND && first == OPRT_OK) first = rt;
        TAL_PR_NOTICE("APP KV reset key=%s rt=%d", keys[i], rt);
    }
    /* 当前 SDK 未启用 KV 写缓存，使用同步的 wd_common_delete，不调用可选缓存接口。 */
    tal_mutex_unlock(sg_store_lock);
    return first;
}
