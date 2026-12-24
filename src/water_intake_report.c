#include "water_intake_report.h"
#include "water_intake.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_time_service.h"
#include "tuya_iot_com_api.h"
#include "tuya_ws_db.h"
#include <stddef.h>
#include <string.h>

#define INTAKE_KEY "water_intake_v1"
#define INTAKE_MAGIC 0x57494E31u
#define INTAKE_CAPACITY 32u
#define INTAKE_RETRY_MS 5000u
/* APP 未验证按对象 DP 时间戳归档前，禁止向云端投递跨日事件。 */
#ifndef WATER_INTAKE_HISTORY_REPORT
#define WATER_INTAKE_HISTORY_REPORT 0
#endif

typedef struct {
    UINT32_T day, stamp, ml;
} INTAKE_EVENT_T;
typedef struct {
    UINT32_T magic, day, total_qml, count;
    INTAKE_EVENT_T events[INTAKE_CAPACITY];
    UINT32_T checksum;
} INTAKE_RECORD_T;

/* 静态空间保存记录，避免把离线队列压到线程栈上。 */
static INTAKE_RECORD_T sg_record;
static BOOL_T sg_loaded, sg_dirty, sg_today_dirty, sg_online;
static UINT32_T sg_last_try;
static BOOL_T sg_attempted;

BOOL_T water_intake_clock(UINT32_T *day, UINT32_T *stamp)
{
    POSIX_TM_S local;
    if (tal_time_check_time_sync() != OPRT_OK || tal_time_check_time_zone_sync() != OPRT_OK)
        return FALSE;
    TIME_T now = tal_time_get_posix();
    if (now < 1577836800u || tal_time_get_local_time_custom(now, &local) != OPRT_OK ||
        local.tm_year < 120 || local.tm_year > 210) return FALSE;
    *day = (UINT32_T)(1900 + local.tm_year) * 10000u +
           (UINT32_T)(1 + local.tm_mon) * 100u + (UINT32_T)local.tm_mday;
    *stamp = (UINT32_T)now;
    return TRUE;
}

static UINT32_T checksum(const INTAKE_RECORD_T *record)
{
    const BYTE_T *p = (const BYTE_T *)record;
    UINT32_T hash = 2166136261u;
    for (size_t i = 0; i < offsetof(INTAKE_RECORD_T, checksum); ++i)
        hash = (hash ^ p[i]) * 16777619u;
    return hash;
}

static VOID_T load_record(VOID_T)
{
    if (sg_loaded) return;
    BYTE_T *p = NULL;
    UINT_T len = 0;
    OPERATE_RET rt = wd_common_read(INTAKE_KEY, &p, &len);
    if (rt == OPRT_OK && p != NULL && len == sizeof(sg_record)) {
        memcpy(&sg_record, p, sizeof(sg_record));
        if (sg_record.magic != INTAKE_MAGIC || sg_record.count > INTAKE_CAPACITY ||
            sg_record.total_qml > WATER_INTAKE_MAX_DAILY_QML || sg_record.checksum != checksum(&sg_record)) {
            TAL_PR_WARN("INTAKE KV invalid; initialize empty record");
            memset(&sg_record, 0, sizeof(sg_record));
        } else {
            TAL_PR_NOTICE("INTAKE restored day=%u total_qml=%u pending=%u",
                          sg_record.day, sg_record.total_qml, sg_record.count);
        }
    } else if (rt == OPRT_OK) {
        TAL_PR_WARN("INTAKE KV invalid size=%u", len);
    }
    if (p != NULL) (void)wd_common_free_data(p);
    sg_record.magic = INTAKE_MAGIC;
    sg_loaded = TRUE;
    sg_today_dirty = TRUE;
}

static BOOL_T save_record(VOID_T)
{
    if (!sg_dirty) return TRUE;
    sg_record.checksum = checksum(&sg_record);
    OPERATE_RET rt = wd_common_write(INTAKE_KEY, (const BYTE_T *)&sg_record, sizeof(sg_record));
    if (rt != OPRT_OK) {
        TAL_PR_ERR("INTAKE KV write failed rt=%d", rt);
        return FALSE;
    }
    sg_dirty = FALSE;
    return TRUE;
}

static VOID_T advance_day(UINT32_T day)
{
    /* 不用回拨日期清除累计，等可信日期追上再继续。 */
    if (day <= sg_record.day) return;
    TAL_PR_NOTICE("INTAKE day rollover from=%u to=%u", sg_record.day, day);
    sg_record.day = day;
    sg_record.total_qml = 0;
    sg_dirty = sg_today_dirty = TRUE;
}

static VOID_T remove_event(UINT_T i)
{
    --sg_record.count;
    memmove(&sg_record.events[i], &sg_record.events[i + 1u],
            (sg_record.count - i) * sizeof(sg_record.events[0]));
    memset(&sg_record.events[sg_record.count], 0, sizeof(sg_record.events[0]));
    sg_dirty = TRUE;
}

VOID_T water_intake_report_add(UINT16_T qml, UINT32_T day, UINT32_T stamp)
{
    load_record();
    advance_day(day);
    if (day < sg_record.day) {
        TAL_PR_WARN("INTAKE stale settlement day=%u active=%u; not added to today", day, sg_record.day);
        return;
    }
    UINT32_T prev_ml = sg_record.total_qml / 4u;
    UINT32_T total = sg_record.total_qml + qml;
    sg_record.total_qml = total > WATER_INTAKE_MAX_DAILY_QML ? WATER_INTAKE_MAX_DAILY_QML : total;
    UINT32_T today_ml = sg_record.total_qml / 4u;
    UINT32_T delta = today_ml - prev_ml;
    sg_dirty = TRUE;
    if (delta != 0u) {
        if (sg_record.count == INTAKE_CAPACITY) {
            TAL_PR_WARN("INTAKE outbox full; drop oldest DP22 day=%u ml=%u",
                        sg_record.events[0].day, sg_record.events[0].ml);
            remove_event(0);
        }
        sg_record.events[sg_record.count++] = (INTAKE_EVENT_T){ day, stamp, delta };
        sg_today_dirty = TRUE;
    }
    TAL_PR_NOTICE("INTAKE settle day=%u qml=%u DP22=%u DP101=%u pending=%u",
                  day, (UINT_T)qml, delta, today_ml, sg_record.count);
    (void)save_record();
}

VOID_T water_intake_report_sync(VOID_T)
{
    sg_today_dirty = TRUE;
}

VOID_T water_intake_report_poll(VOID_T)
{
    UINT32_T day, stamp;
    if (!water_intake_clock(&day, &stamp)) return;
    load_record();
    advance_day(day);
    BOOL_T online = get_mqc_conn_stat();
    if (!online || !sg_online) sg_today_dirty = TRUE;
    if (online && !sg_online) sg_attempted = FALSE;
    sg_online = online;
    UINT32_T now = (UINT32_T)tal_system_get_millisecond();
    if (sg_attempted && now - sg_last_try < INTAKE_RETRY_MS) return;
    sg_attempted = TRUE;
    sg_last_try = now;
    if (!save_record() || !online || day != sg_record.day) return;
    if (sg_today_dirty) {
        TY_OBJ_DP_S today = { .dpid = WATER_DP_TODAY_INTAKE, .type = PROP_VALUE };
        today.value.dp_value = sg_record.total_qml / 4u;
        OPERATE_RET rt = dev_report_dp_json_async_force(NULL, &today, 1);
        TAL_PR_DEBUG("INTAKE DP101 submit day=%u ml=%d rt=%d", day, today.value.dp_value, rt);
        if (rt == OPRT_OK) sg_today_dirty = FALSE;
    }
    for (UINT_T i = 0; i < sg_record.count; ++i) {
        const INTAKE_EVENT_T *e = &sg_record.events[i];
        if (e->day != day && (!WATER_INTAKE_HISTORY_REPORT || e->day > day)) continue;
        TY_OBJ_DP_S event = { .dpid = WATER_DP_WATER_INTAKE, .type = PROP_VALUE, .time_stamp = e->stamp };
        event.value.dp_value = e->ml;
        /* 只在 DP 线程同步发送，一轮最多一笔；不用普通遥测缓存，也不启用 SDK 自动重传。 */
        OPERATE_RET rt = dev_report_dp_stat_sync_extend(NULL, &event, 1, 2u, FALSE);
        TAL_PR_NOTICE("INTAKE DP22 send day=%u stamp=%u ml=%u rt=%d", e->day, e->stamp, e->ml, rt);
        if (rt == OPRT_OK) {
            remove_event(i);
            (void)save_record();
        }
        break;
    }
}
