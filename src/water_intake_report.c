#include "water_intake_report.h"
#include "water_event_log.h"
#include "water_intake.h"
#include "water_daily.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_time_service.h"
#include "tuya_iot_com_api.h"
#include "tuya_ws_db.h"
#include "water_app_store.h"
#include <stddef.h>
#include <string.h>

#define INTAKE_MAGIC 0x57494E32u /* 整数 mL 格式。 */
#define INTAKE_MAGIC_LEGACY 0x57494E31u /* 旧版以 1/4 mL 存储。 */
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
    UINT32_T magic, day, total_ml, count;
    INTAKE_EVENT_T events[INTAKE_CAPACITY];
    UINT32_T legacy_checksum; /* 保持旧记录前缀长度，便于升级迁移。 */
    WATER_DAILY_T daily;
    UINT32_T checksum;
} INTAKE_RECORD_T;

/* 静态空间保存记录，避免把离线队列压到线程栈上。 */
static INTAKE_RECORD_T sg_record;
static BOOL_T sg_loaded, sg_dirty, sg_today_dirty, sg_online;
static UINT32_T sg_last_try;
static BOOL_T sg_attempted;
static BOOL_T sg_daily_dirty, sg_avg_dirty, sg_alarm_dirty;
static BOOL_T sg_filter_alarm_dirty;
static UINT32_T sg_level_mailbox, sg_level_done;

static UINT32_T sg_filter_required;

BOOL_T water_intake_filter_required(VOID_T)
{
    return __atomic_load_n(&sg_filter_required, __ATOMIC_ACQUIRE) != 0u;
}

/* 按剩余耗水容量判断，不以是否已向云端上报为准。 */
static VOID_T update_filter_required(VOID_T)
{
    const WATER_DAILY_T *daily = &sg_record.daily;
    BOOL_T required = daily->count && water_daily_days(daily, WATER_FILTER_CAP_ML - daily->filter_used_ml) == 0u;
    __atomic_store_n(&sg_filter_required, required ? 1u : 0u, __ATOMIC_RELEASE);
}

VOID_T water_intake_report_level(UINT16_T level)
{
    /* 单生产者邮箱，低位保存水位；序号变化即表示有新的有效结算帧。 */
    const UINT32_T mask = 0xffffu;
    UINT32_T prev = __atomic_load_n(&sg_level_mailbox, __ATOMIC_RELAXED);
    __atomic_store_n(&sg_level_mailbox, ((prev & ~mask) + mask + 1u) | level, __ATOMIC_RELEASE);
}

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

static UINT32_T checksum(const INTAKE_RECORD_T *record, size_t len)
{
    const BYTE_T *p = (const BYTE_T *)record;
    UINT32_T hash = 2166136261u;
    for (size_t i = 0; i < len; ++i)
        hash = (hash ^ p[i]) * 16777619u;
    return hash;
}

static VOID_T load_record(VOID_T)
{
    if (sg_loaded) return;
    BYTE_T *p = NULL;
    UINT_T len = 0;
    OPERATE_RET rt = wd_common_read(WATER_INTAKE_KV_KEY, &p, &len);
    const size_t legacy_len = offsetof(INTAKE_RECORD_T, daily);
    if (rt == OPRT_OK && p != NULL && (len == sizeof(sg_record) || len == legacy_len)) {
        memcpy(&sg_record, p, len);
        BOOL_T legacy = len == legacy_len;
        BOOL_T valid = legacy ? sg_record.legacy_checksum == checksum(&sg_record, offsetof(INTAKE_RECORD_T, legacy_checksum))
                              : sg_record.checksum == checksum(&sg_record, offsetof(INTAKE_RECORD_T, checksum));
        BOOL_T migrate = sg_record.magic == INTAKE_MAGIC_LEGACY;
        UINT32_T units = migrate ? 4u : 1u;
        if (!valid || (!migrate && (legacy || sg_record.magic != INTAKE_MAGIC)) ||
            sg_record.count > INTAKE_CAPACITY || sg_record.daily.count > WATER_DAILY_WINDOW ||
            sg_record.total_ml > WATER_INTAKE_MAX_DAILY_ML * units ||
            sg_record.daily.filter_used_ml > WATER_FILTER_CAP_ML * units) {
            TAL_PR_WARN("INTAKE KV invalid; initialize empty record");
            memset(&sg_record, 0, sizeof(sg_record));
        } else {
            if (migrate) {
                /* 历史保留原来的毫升数；待发 DP22 原本就是整数 mL。 */
                sg_record.total_ml /= units;
                sg_record.daily.filter_used_ml /= units;
                sg_record.daily.filter_start_ml /= units;
                for (UINT_T i = 0; i < sg_record.daily.count; ++i) sg_record.daily.history[i].ml /= units;
                sg_record.legacy_checksum = 0;
                sg_dirty = TRUE;
                TAL_PR_NOTICE("INTAKE KV migrated to mL");
            }
            TAL_PR_NOTICE("INTAKE restored day=%u total_ml=%u pending=%u history=%u",
                          sg_record.day, sg_record.total_ml, sg_record.count, sg_record.daily.count);
        }
    } else if (rt == OPRT_OK) {
        TAL_PR_WARN("INTAKE KV invalid size=%u", len);
    }
    if (p != NULL) (void)wd_common_free_data(p);
    sg_record.magic = INTAKE_MAGIC;
    sg_loaded = TRUE;
    update_filter_required();
    sg_today_dirty = sg_daily_dirty = sg_avg_dirty = sg_alarm_dirty = sg_filter_alarm_dirty = TRUE;
}

static BOOL_T save_record(VOID_T)
{
    static BOOL_T kv_failed;
    if (!sg_dirty) return TRUE;
    sg_record.checksum = checksum(&sg_record, offsetof(INTAKE_RECORD_T, checksum));
    OPERATE_RET rt = water_app_store_write(WATER_INTAKE_KV_KEY, (const BYTE_T *)&sg_record, sizeof(sg_record));
    if (rt != OPRT_OK) {
        if (!kv_failed) (void)water_event_log("INTAKE_KV rt=%d", rt);
        kv_failed = TRUE;
        TAL_PR_ERR("INTAKE KV write failed rt=%d", rt);
        return FALSE;
    }
    if (kv_failed) (void)water_event_log("INTAKE_KV rt=0");
    kv_failed = FALSE;
    sg_dirty = FALSE;
    return TRUE;
}

static VOID_T advance_day(UINT32_T day)
{
    /* 不用回拨日期清除累计，等可信日期追上再继续。 */
    if (day <= sg_record.day) return;
    TAL_PR_NOTICE("INTAKE day rollover from=%u to=%u", sg_record.day, day);
    if (sg_record.day != 0u) {
        water_daily_close(&sg_record.daily, sg_record.day, sg_record.total_ml, day);
        update_filter_required();
        TAL_PR_NOTICE("DAILY close day=%u ml=%u history=%u alarm_day=%u alarm=%u filter_ml=%u",
                      sg_record.day, sg_record.total_ml, sg_record.daily.count, day,
                      sg_record.daily.alarm, sg_record.daily.filter_used_ml);
        (void)water_event_log("DAY_CLOSE day=%u ml=%u kept=%u n=%u alarm_day=%u alarm=%u used=%u",
                              sg_record.day, sg_record.total_ml, (UINT_T)(sg_record.total_ml >= WATER_DAILY_MIN_ML),
                              (UINT_T)sg_record.daily.count, sg_record.daily.alarm_day,
                              (UINT_T)sg_record.daily.alarm, sg_record.daily.filter_used_ml);
        if (sg_record.total_ml >= WATER_DAILY_MIN_ML) sg_avg_dirty = TRUE;
        sg_daily_dirty = sg_alarm_dirty = sg_filter_alarm_dirty = TRUE;
    }
    sg_record.day = day;
    sg_record.total_ml = 0;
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

VOID_T water_intake_report_add(UINT16_T ml, UINT32_T day, UINT32_T stamp)
{
    load_record();
    advance_day(day);
    if (day < sg_record.day) {
        TAL_PR_WARN("INTAKE stale settlement day=%u active=%u; not added to today", day, sg_record.day);
        return;
    }
    UINT32_T prev_ml = sg_record.total_ml;
    UINT32_T total = sg_record.total_ml + ml;
    sg_record.total_ml = total > WATER_INTAKE_MAX_DAILY_ML ? WATER_INTAKE_MAX_DAILY_ML : total;
    UINT32_T today_ml = sg_record.total_ml;
    UINT32_T delta = today_ml - prev_ml;
    sg_dirty = TRUE;
    /* 累计跨过多轮时可能超过 DP22 单条上限，拆分事件但当日只累计一次。 */
    for (UINT32_T remaining = delta; remaining != 0u;) {
        UINT32_T chunk = remaining > WATER_INTAKE_MAX_ML ? WATER_INTAKE_MAX_ML : remaining;
        remaining -= chunk;
        if (sg_record.count == INTAKE_CAPACITY) {
            TAL_PR_WARN("INTAKE outbox full; drop oldest DP22 day=%u ml=%u",
                        sg_record.events[0].day, sg_record.events[0].ml);
            (void)water_event_log("INTAKE_DROP day=%u ml=%u", sg_record.events[0].day, sg_record.events[0].ml);
            remove_event(0);
        }
        sg_record.events[sg_record.count++] = (INTAKE_EVENT_T){ day, stamp, chunk };
        sg_today_dirty = TRUE;
    }
    TAL_PR_NOTICE("INTAKE settle day=%u ml=%u DP22=%u DP101=%u pending=%u",
                  day, (UINT_T)ml, delta, today_ml, sg_record.count);
    (void)water_event_log("INTAKE day=%u ml=%u delta=%u total=%u pending=%u",
                          day, (UINT_T)ml, delta, today_ml, (UINT_T)sg_record.count);
    (void)save_record();
}

VOID_T water_intake_report_sync(VOID_T)
{
    sg_today_dirty = sg_daily_dirty = sg_avg_dirty = sg_alarm_dirty = sg_filter_alarm_dirty = TRUE;
}

UINT32_T water_intake_filter_replace(VOID_T)
{
    UINT32_T day, stamp;
    load_record();
    if (water_intake_clock(&day, &stamp)) advance_day(day);
    water_daily_replace(&sg_record.daily, sg_record.total_ml);
    update_filter_required();
    /* DP3 由换芯回报批次发送；日常寿命上报仍按原有时间规则。 */
    sg_dirty = sg_filter_alarm_dirty = TRUE;
    sg_daily_dirty = FALSE;
    (void)save_record();
    TAL_PR_NOTICE("DAILY filter replaced baseline_ml=%u history=%u", sg_record.total_ml, sg_record.daily.count);
    (void)water_event_log("FILTER_RESET day=%u base=%u", sg_record.day, sg_record.total_ml);
    UINT32_T days = sg_record.daily.count ? water_daily_days(&sg_record.daily, WATER_FILTER_CAP_ML) : 30u;
    return days > 90u ? 90u : days;
}

static VOID_T publish_daily(UINT32_T day, UINT32_T stamp)
{
    WATER_DAILY_T *daily = &sg_record.daily;
    if (sg_avg_dirty && daily->count) {
        UINT32_T avg = water_daily_sum(daily) / daily->count;
        OPERATE_RET rt = dp_publish_daily_value(WATER_DP_WEEK_AVG, avg > 99999u ? 99999u : avg);
        sg_avg_dirty = rt != OPRT_OK;
        TAL_PR_DEBUG("DAILY DP103 avg_ml=%u rt=%d", avg, rt);
        if (rt == OPRT_OK) (void)water_event_log("AVG_REPORT day=%u n=%u ml=%u", day, (UINT_T)daily->count, avg);
    }
    POSIX_TM_S local;
    BOOL_T after_seven = tal_time_get_local_time_custom(stamp, &local) == OPRT_OK && local.tm_hour >= 7;
    if (daily->count || daily->filter_reset) {
        UINT32_T filter = daily->count ? water_daily_days(daily, WATER_FILTER_CAP_ML - daily->filter_used_ml) : 30u;
        BOOL_T exhausted = filter < 1u;
        /* 不足一天的 DP3=0 和换芯告警都等到本地早 7 点，恢复值则不等待。 */
        if (!exhausted || after_seven) {
            if (sg_daily_dirty) {
                UINT32_T filter_dp = filter > 90u ? 90u : filter;
                OPERATE_RET rt = dp_publish_daily_value(WATER_DP_FILTER_DAYS, filter_dp);
                sg_daily_dirty = rt != OPRT_OK;
                TAL_PR_DEBUG("DAILY DP3 days=%u raw=%u rt=%d", filter_dp, filter, rt);
                if (rt == OPRT_OK) (void)water_event_log("FILTER_DAYS day=%u raw=%u dp3=%u", day, filter, filter_dp);
            }
            /* 换芯后仍不足一天时保留告警；有剩余寿命时只清除换芯位。 */
            if (sg_filter_alarm_dirty) {
                OPERATE_RET rt = dp_publish_filter_alarm(exhausted);
                sg_filter_alarm_dirty = rt != OPRT_OK;
                TAL_PR_DEBUG("DAILY DP23 filter day=%u required=%u rt=%d", day, (UINT_T)exhausted, rt);
                if (rt == OPRT_OK) (void)water_event_log("FILTER_ALARM day=%u active=%u", day, (UINT_T)exhausted);
            }
        }
    }
    UINT32_T level = __atomic_load_n(&sg_level_mailbox, __ATOMIC_ACQUIRE);
    if (daily->count && level != sg_level_done) {
        UINT32_T days = water_daily_days(daily, water_level_to_ml(level & 0xffffu));
        if (dp_publish_daily_value(WATER_DP_USE_TIME, days > 360u ? 360u : days) == OPRT_OK) sg_level_done = level;
        TAL_PR_DEBUG("DAILY DP102 level=%u days=%u", level & 0xffffu, days);
        static UINT32_T last_days = (UINT32_T)-1;
        if (sg_level_done == level && days != last_days) {
            last_days = days;
            (void)water_event_log("WATER_DAYS day=%u level=%u dp102=%u", day, level & 0xffffu, days > 360u ? 360u : days);
        }
    }
    if (sg_alarm_dirty && daily->count == WATER_DAILY_WINDOW && daily->alarm_day == day &&
        after_seven) {
        UINT32_T bits = daily->alarm == WATER_DAILY_HIGH ? WATER_FAULT_EXCESSIVE_INTAKE :
                        daily->alarm == WATER_DAILY_LOW ? WATER_FAULT_LOW_INTAKE : 0u;
        OPERATE_RET rt = dp_publish_intake_alarm(bits);
        if (rt == OPRT_OK) sg_alarm_dirty = FALSE;
        TAL_PR_NOTICE("DAILY DP23 intake day=%u bits=0x%x rt=%d", day, bits, rt);
        if (rt == OPRT_OK) (void)water_event_log("DAY_ALARM day=%u dp23=0x%x", day, bits);
    }
}

VOID_T water_intake_report_poll(VOID_T)
{
    UINT32_T day, stamp;
    static INT_T last_clock = -1;
    BOOL_T clock_ok = water_intake_clock(&day, &stamp);
    if ((INT_T)clock_ok != last_clock) {
        last_clock = clock_ok;
        (void)water_event_log("CLOCK ready=%u day=%u", (UINT_T)clock_ok, clock_ok ? day : 0u);
    }
    if (!clock_ok) {
        /* 首日手动更换即使尚未同步时间，也允许返回默认滤芯天数。 */
        if (sg_loaded && sg_daily_dirty && sg_record.daily.filter_reset && !sg_record.daily.count &&
            !dp_reports_paused() && get_mqc_conn_stat() && save_record() &&
            dp_publish_daily_value(WATER_DP_FILTER_DAYS, 30) == OPRT_OK) sg_daily_dirty = FALSE;
        return;
    }
    load_record();
    advance_day(day);
    /* 首日的结算帧不积压给第二天；有平均值后等下一笔有效取样。 */
    if (!sg_record.daily.count) sg_level_done = __atomic_load_n(&sg_level_mailbox, __ATOMIC_ACQUIRE);
    BOOL_T online = !dp_reports_paused() && get_mqc_conn_stat();
    if (!online || !sg_online) sg_today_dirty = sg_daily_dirty = sg_avg_dirty = sg_filter_alarm_dirty = TRUE;
    if (online && !sg_online) sg_attempted = FALSE;
    sg_online = online;
    UINT32_T now = (UINT32_T)tal_system_get_millisecond();
    if (sg_attempted && now - sg_last_try < INTAKE_RETRY_MS) return;
    sg_attempted = TRUE;
    sg_last_try = now;
    if (!save_record() || !online || day != sg_record.day) return;
    if (sg_today_dirty) {
        INT_T today_ml = (INT_T)(sg_record.total_ml);
        OPERATE_RET rt = dp_publish_daily_value(WATER_DP_TODAY_INTAKE, today_ml);
        TAL_PR_DEBUG("INTAKE DP101 submit day=%u ml=%d rt=%d", day, today_ml, rt);
        if (rt == OPRT_OK) sg_today_dirty = FALSE;
    }
    publish_daily(day, stamp);
    for (UINT_T i = 0; i < sg_record.count; ++i) {
        const INTAKE_EVENT_T *e = &sg_record.events[i];
        if (e->day != day && (!WATER_INTAKE_HISTORY_REPORT || e->day > day)) continue;
        TY_OBJ_DP_S event = { .dpid = WATER_DP_WATER_INTAKE, .type = PROP_VALUE, .time_stamp = e->stamp };
        event.value.dp_value = e->ml;
        /* 只在 DP 线程同步发送，一轮最多一笔；不用普通遥测缓存，也不启用 SDK 自动重传。 */
        OPERATE_RET rt = dp_send_intake_event(&event);
        TAL_PR_NOTICE("INTAKE DP22 send day=%u stamp=%u ml=%u rt=%d", e->day, e->stamp, e->ml, rt);
        static BOOL_T send_failed;
        if (rt == OPRT_OK || !send_failed)
            (void)water_event_log("INTAKE_SEND day=%u ml=%u rt=%d", e->day, e->ml, rt);
        send_failed = rt != OPRT_OK;
        if (rt == OPRT_OK) {
            remove_event(i);
            (void)save_record();
        }
        break;
    }
}
