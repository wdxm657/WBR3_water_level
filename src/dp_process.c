#include "dp_process.h"
#include "mqc_app.h"
#include "water_intake.h"
#include "water_intake_report.h"
#include "tuya_iot_com_api.h"
#include "tal_log.h"
#include "tal_mutex.h"
#include "tal_memory.h"
#include "tal_queue.h"
#include "tal_thread.h"
#include "tal_system.h"
#include "water_stack_monitor.h"
#include "tuya_ws_db.h"
#include "water_app_store.h"
#include "water_event_log.h"
#include "water_level_algorithm.h"
#include "mc1081.h"

#include <stddef.h>
#include <string.h>

/* 区分可写设置、只读遥测和一次性动作。 */
typedef enum { DP_SETTING, DP_TELEMETRY, DP_ACTION } DP_ROLE_E;

typedef struct {
    WATER_DP_ID_E id;
    DP_PROP_TP_E type;
    DP_ROLE_E role;
    INT_T max;
} DP_SPEC_T;

/* 依据 Debugfile_UV智能宠物饮水机WiFi款_20261209.json 定义对象 DP。
 * 标量下限均为 0；枚举上限是下标，不是枚举名称或字面数值。
 */
#define DP_SPECS(X) \
    X(WATER_DP_SWITCH,       PROP_BOOL,   DP_SETTING,   1) \
    X(WATER_DP_WORK_MODE,    PROP_ENUM,   DP_SETTING,   1) \
    X(WATER_DP_FILTER_DAYS,  PROP_VALUE,  DP_TELEMETRY, 90) \
    X(WATER_DP_WATER_INTAKE, PROP_VALUE, DP_TELEMETRY, 2000) \
    X(WATER_DP_DND,          PROP_BOOL,   DP_SETTING,   1) \
    X(WATER_DP_WATER_LEFT,   PROP_VALUE,  DP_TELEMETRY, 100) \
    X(WATER_DP_FAULT,        PROP_BITMAP, DP_TELEMETRY, 0x3f) \
    X(WATER_DP_TODAY_INTAKE, PROP_VALUE,  DP_TELEMETRY, 1000000) \
    X(WATER_DP_USE_TIME,     PROP_VALUE,  DP_TELEMETRY, 360) \
    X(WATER_DP_WEEK_AVG,     PROP_VALUE,  DP_TELEMETRY, 99999) \
    X(WATER_DP_UV_MODE,      PROP_ENUM,   DP_SETTING,   1) \
    X(WATER_DP_UV_INTERVAL,  PROP_ENUM,   DP_SETTING,   4) \
    X(WATER_DP_DND_START,    PROP_VALUE,  DP_SETTING,   1440) \
    X(WATER_DP_DND_END,      PROP_VALUE,  DP_SETTING,   1439) \
    X(WATER_DP_WEIGHT_CALIBRATE, PROP_BOOL, DP_ACTION, 1) \
    X(WATER_DP_FILTER_AGE,   PROP_VALUE,  DP_TELEMETRY, 366) \
    X(WATER_DP_FILTER_REPLACE, PROP_BOOL, DP_ACTION,   1)

/* 同一张定义表生成数组索引和规格表，确保二者顺序一致。 */
#define DP_INDEX(id, type, role, max) IDX_##id,
enum { DP_SPECS(DP_INDEX) DP_COUNT };
#undef DP_INDEX
#define DP_SPEC(id, type, role, max) { id, type, role, max },
STATIC CONST DP_SPEC_T sg_specs[DP_COUNT] = { DP_SPECS(DP_SPEC) };
#undef DP_SPEC
#undef DP_SPECS

/* 设置默认值或默认枚举下标为 0；遥测收到有效值后才进入快照。
 * 互斥锁只保护状态读写，提交 SDK 上报前先释放锁。
 */
STATIC INT_T sg_values[DP_COUNT];
STATIC BOOL_T sg_valid[DP_COUNT];
STATIC MUTEX_HANDLE sg_lock;

/* 只保存用户可写设置，按 DP ID 存储，不依赖规格表的排列顺序。 */
#define WATER_SETTINGS_KV_VERSION 1u
#define WATER_SETTINGS_KV_RETRY_MS 5000u

typedef struct {
    UINT32_T version;
    UINT32_T count;
    struct { UINT32_T id; INT32_T value; } entries[DP_COUNT];
    UINT32_T checksum;
} WATER_SETTINGS_RECORD_T;

/* 初始化完成后，只有 DP 分发线程写设置及 KV；读者仍通过 sg_lock 取快照。 */
STATIC BOOL_T sg_settings_dirty;
STATIC UINT32_T sg_settings_last_save_ms;

STATIC UINT32_T settings_checksum(CONST WATER_SETTINGS_RECORD_T *record)
{
    CONST BYTE_T *bytes = (CONST BYTE_T *)record;
    UINT32_T hash = 2166136261u;
    for (size_t i = 0; i < offsetof(WATER_SETTINGS_RECORD_T, checksum); ++i) {
        hash = (hash ^ bytes[i]) * 16777619u;
    }
    return hash;
}

STATIC VOID_T settings_load(VOID_T)
{
    BYTE_T *data = NULL;
    UINT_T len = 0;
    WATER_SETTINGS_RECORD_T record;
    OPERATE_RET rt = wd_common_read(WATER_SETTINGS_KV_KEY, &data, &len);
    if (rt != OPRT_OK || data == NULL || len != sizeof(record)) {
        if (data != NULL) (void)wd_common_free_data(data);
        TAL_PR_NOTICE("Water settings KV unavailable; use defaults rt=%d len=%u", rt, len);
        return;
    }
    memcpy(&record, data, sizeof(record));
    (void)wd_common_free_data(data);
    if (record.version != WATER_SETTINGS_KV_VERSION || record.count > DP_COUNT ||
        record.checksum != settings_checksum(&record)) {
        TAL_PR_WARN("Water settings KV invalid; use defaults");
        return;
    }
    for (UINT_T i = 0; i < record.count; ++i) {
        for (UINT_T j = 0; j < DP_COUNT; ++j) {
            if (sg_specs[j].role == DP_SETTING && record.entries[i].id == (UINT_T)sg_specs[j].id &&
                record.entries[i].value >= 0 && record.entries[i].value <= sg_specs[j].max) {
                sg_values[j] = record.entries[i].value;
                break;
            }
        }
    }
    TAL_PR_NOTICE("Water settings restored power=%d mode=%d",
                  sg_values[IDX_WATER_DP_SWITCH], sg_values[IDX_WATER_DP_WORK_MODE]);
}

STATIC VOID_T settings_save(VOID_T)
{
    static BOOL_T kv_failed;
    if (!sg_settings_dirty) return;
    WATER_SETTINGS_RECORD_T record = { .version = WATER_SETTINGS_KV_VERSION };
    for (UINT_T i = 0; i < DP_COUNT; ++i) {
        if (sg_specs[i].role != DP_SETTING) continue;
        record.entries[record.count].id = sg_specs[i].id;
        record.entries[record.count++].value = sg_values[i];
    }
    record.checksum = settings_checksum(&record);
    sg_settings_last_save_ms = (UINT32_T)tal_system_get_millisecond();
    /* 不持有状态锁写 Flash；失败保留脏标记，供分发线程定时重试。 */
    OPERATE_RET rt = water_app_store_write(WATER_SETTINGS_KV_KEY, (CONST BYTE_T *)&record, sizeof(record));
    if (rt == OPRT_OK) {
        if (kv_failed) (void)water_event_log("SETTINGS_KV rt=0");
        kv_failed = FALSE;
        sg_settings_dirty = FALSE;
        TAL_PR_NOTICE("Water settings saved power=%d mode=%d",
                      sg_values[IDX_WATER_DP_SWITCH], sg_values[IDX_WATER_DP_WORK_MODE]);
    } else {
        if (!kv_failed) (void)water_event_log("SETTINGS_KV rt=%d", rt);
        kv_failed = TRUE;
        TAL_PR_WARN("Water settings KV save failed rt=%d; will retry", rt);
    }
}

typedef enum { DP_TX_NORMAL, DP_TX_FORCE, DP_TX_QUERY } DP_TX_MODE_E;

/* Raw 日志只显示前 16 字节，避免串口日志过长。 */
#define RAW_PREVIEW_MAX 16u
#define DP_QUEUE_DEPTH 8u
#define DP_DISPATCH_STACK_BYTES 4096u

/* 仅保存标量和定长字节，队列不会保留 SDK 回调中的临时指针。 */
typedef struct {
    UINT8_T id;
    UINT8_T type;
    union { INT_T number; UINT_T index; BOOL_T boolean; } value;
} DP_RX_ITEM_T;

typedef enum { DP_MSG_REPORT, DP_MSG_OBJ, DP_MSG_RAW, DP_MSG_QUERY, DP_MSG_SYNC, DP_MSG_INTAKE, DP_MSG_TOGGLE_MODE } DP_MSG_TYPE_E;
typedef struct {
    DP_MSG_TYPE_E type;
    union {
        struct { UINT_T idx; INT_T value; BOOL_T telemetry; } report;
        struct { UINT_T count; DP_RX_ITEM_T items[DP_COUNT]; } obj;
        struct { UINT_T len; UINT8_T id; BOOL_T has_data; UINT8_T bytes[RAW_PREVIEW_MAX]; } raw;
        struct { UINT_T count; UINT8_T ids[DP_COUNT]; } query;
        struct { UINT16_T ml; UINT32_T day, stamp; } intake;
    } data;
} DP_MSG_T;

STATIC QUEUE_HANDLE sg_dp_queue;
STATIC THREAD_HANDLE sg_dp_thread;
STATIC VOID_T dp_dispatch_task(VOID_T *arg);

/* 业务线程与 SDK 回调不等待队列空位；队列满时由入口记录或返回错误。 */
STATIC OPERATE_RET dp_enqueue(DP_MSG_T *msg)
{
    if (sg_dp_queue == NULL) return OPRT_COM_ERROR;
    return tal_queue_post(sg_dp_queue, msg, 0);
}

/* 单笔结算入队；队列满时调用者保留结算基准并重试。 */
OPERATE_RET water_intake_submit(UINT16_T ml, UINT32_T day, UINT32_T stamp)
{
    if (ml == 0 || ml > water_level_to_ml(10000u) || day == 0 || stamp == 0) return OPRT_INVALID_PARM;
    DP_MSG_T msg = { .type = DP_MSG_INTAKE };
    msg.data.intake.ml = ml;
    msg.data.intake.day = day;
    msg.data.intake.stamp = stamp;
    return dp_enqueue(&msg);
}

STATIC VOID_T trace_obj(CONST CHAR_T *direction, CONST CHAR_T *reason,
                        CONST TY_OBJ_DP_S *dp, OPERATE_RET rt)
{
    // UINT_T id = dp->dpid;
    // switch (dp->type) {
    // case PROP_BOOL:
    //     TAL_PR_DEBUG("DP %s %s id=%u bool=%u rt=%d", direction, reason, id, (UINT_T)dp->value.dp_bool, rt);
    //     break;
    // case PROP_VALUE:
    //     TAL_PR_DEBUG("DP %s %s id=%u value=%d rt=%d", direction, reason, id, dp->value.dp_value, rt);
    //     break;
    // case PROP_ENUM:
    //     TAL_PR_DEBUG("DP %s %s id=%u enum_index=%u rt=%d", direction, reason, id, dp->value.dp_enum, rt);
    //     break;
    // case PROP_BITMAP:
    //     TAL_PR_DEBUG("DP %s %s id=%u bitmap=0x%x rt=%d", direction, reason, id, dp->value.dp_bitmap, rt);
    //     break;
    // default:
    //     TAL_PR_DEBUG("DP %s %s id=%u type=%u rt=%d", direction, reason, id, (UINT_T)dp->type, rt);
    //     break;
    // }
}

STATIC VOID_T trace_raw(CONST CHAR_T *direction, CONST CHAR_T *reason, UINT8_T dpid,
                        CONST UINT8_T *data, UINT_T len, OPERATE_RET rt)
{
    // STATIC CONST CHAR_T digits[] = "0123456789abcdef";
    // CHAR_T hex[2 * RAW_PREVIEW_MAX + 1] = {0};
    // UINT_T i;
    // for (i = 0; data != NULL && i < len && i < RAW_PREVIEW_MAX; ++i) {
    //     hex[2 * i] = digits[data[i] >> 4];
    //     hex[2 * i + 1] = digits[data[i] & 0x0f];
    // }
    // TAL_PR_DEBUG("DP %s %s id=%u raw len=%u hex=%s%s rt=%d", direction, reason,
    //              (UINT_T)dpid, len, hex, data != NULL && len > RAW_PREVIEW_MAX ? "..." : "", rt);
}

/* RX 日志仅表示收到数据，是否接受由后续校验决定。 */
STATIC VOID_T dp_debug_rx_obj(CONST TY_OBJ_DP_S *dp)
{
    trace_obj("RX", "received", dp, OPRT_OK);
}

STATIC VOID_T dp_debug_rx_raw(UINT8_T dpid, CONST UINT8_T *data, UINT_T len)
{
    trace_raw("RX", "received", dpid, data, len, OPRT_OK);
}

static UINT32_T sg_ota_active, sg_ota_resync;

VOID_T dp_set_ota_active(BOOL_T active)
{
    UINT32_T previous = __atomic_exchange_n(&sg_ota_active, active ? 1u : 0u, __ATOMIC_ACQ_REL);
    if (previous == (UINT32_T)active) return;
    TAL_PR_NOTICE("APP DP OTA paused=%u", (UINT_T)active);
    (void)water_event_log("OTA paused=%u", (UINT_T)active);
    if (!active) __atomic_store_n(&sg_ota_resync, 1u, __ATOMIC_RELEASE);
}

BOOL_T dp_reports_paused(VOID_T)
{
    return water_app_store_resetting() || __atomic_load_n(&sg_ota_active, __ATOMIC_ACQUIRE) != 0u;
}

OPERATE_RET dp_send_intake_event(CONST TY_OBJ_DP_S *event)
{
    if (dp_reports_paused()) return OPRT_RESOURCE_NOT_READY;
    return dev_report_dp_stat_sync_extend(NULL, event, 1, 2u, FALSE);
}

/* 批量提交后逐条记录 TX；返回码是 SDK 接口结果，不是云端确认。 */
STATIC OPERATE_RET dp_debug_report_obj(CONST CHAR_T *reason, DP_TX_MODE_E mode,
                                CONST TY_OBJ_DP_S *dps, UINT_T count)
{
    OPERATE_RET rt;
    UINT_T i;
    if (dp_reports_paused()) return OPRT_RESOURCE_NOT_READY;
    switch (mode) {
    case DP_TX_NORMAL: rt = dev_report_dp_json_async(NULL, dps, count); break;
    case DP_TX_FORCE:  rt = dev_report_dp_json_async_force(NULL, dps, count); break;
    case DP_TX_QUERY:  rt = dev_query_dp_json_async_force(NULL, dps, count); break;
    default: return OPRT_INVALID_PARM;
    }
    for (i = 0; i < count; ++i) {
        trace_obj("TX", reason, &dps[i], rt);
    }
    return rt;
}

OPERATE_RET dp_process_init(VOID_T)
{
    CONST THREAD_CFG_T cfg = { .stackDepth = DP_DISPATCH_STACK_BYTES,
                               .priority = THREAD_PRIO_1, .thrdname = "dp_dispatch" };
    if (sg_dp_thread != NULL) return OPRT_OK;
    OPERATE_RET rt = tal_mutex_create_init(&sg_lock);
    if (rt != OPRT_OK) return rt;
    OPERATE_RET log_rt = water_event_log_init();
    if (log_rt != OPRT_OK) TAL_PR_WARN("DP199 init failed rt=%d", log_rt);
    settings_load();
    /* 覆盖历史固件保存的关机状态，DP1 仅保留兼容。 */
    sg_values[IDX_WATER_DP_SWITCH] = TRUE;
    rt = tal_queue_create_init(&sg_dp_queue, sizeof(DP_MSG_T), DP_QUEUE_DEPTH);
    if (rt == OPRT_OK) {
        rt = tal_thread_create_and_start(&sg_dp_thread, NULL, NULL,
                                         dp_dispatch_task, NULL, &cfg);
    }
    if (rt != OPRT_OK) {
        if (sg_dp_queue != NULL) tal_queue_free(sg_dp_queue);
        sg_dp_queue = NULL;
        sg_dp_thread = NULL;
        tal_mutex_release(sg_lock);
        sg_lock = NULL;
        return rt;
    }
    TAL_PR_NOTICE("DP dispatcher started stack=%u queue=%u item_bytes=%u",
                  DP_DISPATCH_STACK_BYTES, DP_QUEUE_DEPTH, (UINT_T)sizeof(DP_MSG_T));
    return OPRT_OK;
}

STATIC INT_T find_dp(WATER_DP_ID_E dpid)
{
    UINT_T i;
    for (i = 0; i < DP_COUNT; ++i) {
        if (sg_specs[i].id == dpid) {
            return (INT_T)i;
        }
    }
    return -1;
}

/* 类型匹配后才访问值联合体，并检查产品定义的合法范围。 */
STATIC BOOL_T decode_dp(CONST DP_SPEC_T *spec, CONST TY_OBJ_DP_S *dp, INT_T *value)
{
    if (dp->type != spec->type) {
        return FALSE;
    }
    switch (spec->type) {
    case PROP_BOOL:
        *value = dp->value.dp_bool;
        break;
    case PROP_ENUM:
        if (dp->value.dp_enum > (UINT_T)spec->max) {
            return FALSE;
        }
        *value = (INT_T)dp->value.dp_enum;
        break;
    case PROP_VALUE:
        *value = dp->value.dp_value;
        break;
    default:
        return FALSE;
    }
    return *value >= 0 && *value <= spec->max;
}

/* 将内部缓存的标量编码为 TuyaOS 对象 DP。 */
STATIC TY_OBJ_DP_S make_dp(UINT_T i, INT_T value)
{
    TY_OBJ_DP_S dp = {0};
    dp.dpid = sg_specs[i].id;
    dp.type = sg_specs[i].type;
    switch (dp.type) {
    case PROP_BOOL:   dp.value.dp_bool = value != 0; break;
    case PROP_ENUM:   dp.value.dp_enum = (UINT_T)value; break;
    case PROP_VALUE:  dp.value.dp_value = value; break;
    case PROP_BITMAP: dp.value.dp_bitmap = (UINT_T)value; break;
    }
    return dp;
}

STATIC VOID_T log_report_error(OPERATE_RET rt)
{
    if (rt != OPRT_OK && !dp_reports_paused()) {
        TAL_PR_ERR("water DP report failed: %d", rt);
    }
}

/* DP 线程独占：失败只重试这组回报，绝不重复执行换芯。 */
static BOOL_T sg_filter_reply_pending;
static UINT32_T sg_filter_reply_ms, sg_filter_reply_days;

STATIC VOID_T publish_filter_reply(BOOL_T immediate)
{
    if (!sg_filter_reply_pending || dp_reports_paused()) return;
    UINT32_T now = (UINT32_T)tal_system_get_millisecond();
    if (!immediate && now - sg_filter_reply_ms < 5000u) return;
    sg_filter_reply_ms = now;
    TY_OBJ_DP_S reply[] = {
        make_dp(IDX_WATER_DP_FILTER_DAYS, (INT_T)sg_filter_reply_days),
        make_dp(IDX_WATER_DP_FILTER_AGE, 0),
        make_dp(IDX_WATER_DP_FILTER_REPLACE, FALSE),
    };
    OPERATE_RET rt = dp_debug_report_obj("filter-replace", DP_TX_FORCE, reply, 3);
    TAL_PR_NOTICE("FILTER replace reply DP3=%u DP109=0 DP110=false rt=%d", sg_filter_reply_days, rt);
    static BOOL_T reply_failed;
    if (rt != OPRT_OK) {
        if (!reply_failed) (void)water_event_log("FILTER_REPLY rt=%d", rt);
        reply_failed = TRUE;
        return;
    }
    reply_failed = FALSE;
    sg_filter_reply_pending = FALSE;
    (void)water_event_log("FILTER_REPLY dp3=%u dp109=0 dp110=0 rt=0", sg_filter_reply_days);
    if (tal_mutex_lock(sg_lock) == OPRT_OK) {
        sg_values[IDX_WATER_DP_FILTER_DAYS] = (INT_T)sg_filter_reply_days;
        sg_values[IDX_WATER_DP_FILTER_AGE] = 0;
        sg_valid[IDX_WATER_DP_FILTER_DAYS] = TRUE;
        sg_valid[IDX_WATER_DP_FILTER_AGE] = TRUE;
        tal_mutex_unlock(sg_lock);
    }
}

STATIC VOID_T process_obj(CONST DP_RX_ITEM_T *items, UINT_T count)
{
    BOOL_T applied[DP_COUNT] = {0};
    TY_OBJ_DP_S reply[DP_COUNT];
    UINT_T i, reply_count = 0;
    BOOL_T report_filter_status = FALSE;
    BOOL_T settings_changed = FALSE;

    if (tal_mutex_lock(sg_lock) != OPRT_OK) {
        return;
    }
    for (i = 0; i < count; ++i) {
        TY_OBJ_DP_S dp = { .dpid = items[i].id, .type = items[i].type };
        switch (dp.type) {
        case PROP_BOOL:   dp.value.dp_bool = items[i].value.boolean; break;
        case PROP_VALUE:  dp.value.dp_value = items[i].value.number; break;
        case PROP_ENUM:   dp.value.dp_enum = items[i].value.index; break;
        case PROP_BITMAP: dp.value.dp_bitmap = items[i].value.index; break;
        default: break;
        }
        dp_debug_rx_obj(&dp);
        INT_T value;
        INT_T idx = find_dp((WATER_DP_ID_E)dp.dpid);
        if (idx < 0 || (sg_specs[idx].role != DP_SETTING && sg_specs[idx].role != DP_ACTION) ||
            !decode_dp(&sg_specs[idx], &dp, &value)) {
            TAL_PR_WARN("rejected water DP: %u, type: %u", (UINT_T)dp.dpid, (UINT_T)dp.type);
            continue;
        }
        /* 记录 APP 下发的有效勿扰时间，重复设置同一时间也打印。 */
        if (idx == IDX_WATER_DP_DND_START || idx == IDX_WATER_DP_DND_END) {
            TAL_PR_DEBUG("DND RX dp=%u %s=%02d:%02d raw=%d min", (UINT_T)dp.dpid,
                         idx == IDX_WATER_DP_DND_START ? "start" : "end",
                         value / 60, value % 60, value);
        }
        if (idx == IDX_WATER_DP_SWITCH) {
            /* 忽略旧客户端的关机命令，仍回报开机。 */
            sg_values[idx] = TRUE;
        } else if (idx == IDX_WATER_DP_WEIGHT_CALIBRATE) {
            /* DP108 是瞬时按钮；和串口 WATER_LEVEL_FULL_PF 一样只提交采样请求。 */
            if (value) {
                BOOL_T queued = FALSE;
#if WATER_MC1081_ENABLE
                queued = water_level_request_calibration(WATER_LEVEL_CAL_FULL);
#endif
                TAL_PR_NOTICE("CAL DP108 queued=%u", (UINT_T)queued);
                (void)water_event_log("CAL_REQUEST dp=108 queued=%u", (UINT_T)queued);
            }
            sg_values[idx] = FALSE;
        } else if (idx == IDX_WATER_DP_FILTER_REPLACE) {
            /* DP110 是瞬时触发按钮，true 更换滤芯，按钮回报 false。 */
            report_filter_status |= value != 0;
            sg_values[idx] = FALSE;
        } else if (sg_values[idx] != value) {
            sg_values[idx] = value;
            settings_changed = TRUE;
        }
        applied[idx] = TRUE;
    }
    for (i = 0; i < DP_COUNT; ++i) {
        if (applied[i] && !(report_filter_status && i == IDX_WATER_DP_FILTER_REPLACE)) {
            reply[reply_count++] = make_dp(i, sg_values[i]);
        }
    }
    tal_mutex_unlock(sg_lock);
    if (settings_changed) {
        sg_settings_dirty = TRUE;
        settings_save();
        for (i = 0; i < reply_count; ++i) {
            INT_T idx = find_dp((WATER_DP_ID_E)reply[i].dpid);
            if (idx >= 0 && sg_specs[idx].role == DP_SETTING)
                (void)water_event_log("APP_SET dp=%u value=%d", (UINT_T)reply[i].dpid, sg_values[idx]);
        }
    }
    if (report_filter_status) {
        sg_filter_reply_days = water_intake_filter_replace();
        sg_filter_reply_pending = TRUE;
        sg_filter_reply_ms = (UINT32_T)tal_system_get_millisecond();
        publish_filter_reply(TRUE);
    }
    if (reply_count != 0) {
        log_report_error(dp_debug_report_obj("echo", DP_TX_FORCE, reply, reply_count));
    }
}

VOID_T dp_obj_process(CONST TY_OBJ_DP_S *dps, UINT_T count)
{
    if (dps == NULL || count == 0) return;
    if (count > DP_COUNT) {
        TAL_PR_WARN("DP RX batch too large count=%u", count);
        return;
    }
    DP_MSG_T msg = { .type = DP_MSG_OBJ };
    msg.data.obj.count = count;
    for (UINT_T i = 0; i < count; ++i) {
        DP_RX_ITEM_T *item = &msg.data.obj.items[i];
        item->id = dps[i].dpid;
        item->type = dps[i].type;
        switch (dps[i].type) {
        case PROP_BOOL:   item->value.boolean = dps[i].value.dp_bool; break;
        case PROP_VALUE:  item->value.number = dps[i].value.dp_value; break;
        case PROP_ENUM:   item->value.index = dps[i].value.dp_enum; break;
        case PROP_BITMAP: item->value.index = dps[i].value.dp_bitmap; break;
        default: break; /* 不复制字符串、结构或数组的临时指针。 */
        }
    }
    OPERATE_RET rt = dp_enqueue(&msg);
    if (rt != OPRT_OK) TAL_PR_ERR("DP RX enqueue failed rt=%d", rt);
}

STATIC VOID_T process_raw(UINT8_T dpid, CONST UINT8_T *data, UINT_T len)
{
    dp_debug_rx_raw(dpid, data, len);
    TAL_PR_WARN("unsupported raw DP: %u, len: %u", (UINT_T)dpid, len);
}

VOID_T dp_raw_process(UINT8_T dpid, CONST UINT8_T *data, UINT_T len)
{
    DP_MSG_T msg = { .type = DP_MSG_RAW };
    msg.data.raw.id = dpid;
    msg.data.raw.len = len;
    msg.data.raw.has_data = data != NULL;
    for (UINT_T i = 0; data != NULL && i < len && i < RAW_PREVIEW_MAX; ++i) {
        msg.data.raw.bytes[i] = data[i];
    }
    OPERATE_RET rt = dp_enqueue(&msg);
    if (rt != OPRT_OK) TAL_PR_ERR("DP raw enqueue failed rt=%d", rt);
}

STATIC BOOL_T dp_requested(WATER_DP_ID_E dpid, CONST UINT8_T *ids, UINT_T count)
{
    UINT_T i;
    for (i = 0; i < count; ++i) {
        if (dpid == ids[i]) {
            return TRUE;
        }
    }
    return count == 0;
}

/* 只同步已知状态；按 ID 查询和 MQTT 重连共用快照逻辑。 */
STATIC OPERATE_RET publish_state(CONST UINT8_T *ids, UINT_T count, BOOL_T is_query)
{
    TY_OBJ_DP_S dps[DP_COUNT];
    UINT_T i, n = 0;
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    for (i = 0; i < DP_COUNT; ++i) {
        /* 饮水事件不能随快照重放；当日累计由日期感知的统计模块发送。 */
        if (i == IDX_WATER_DP_WATER_INTAKE || i == IDX_WATER_DP_TODAY_INTAKE) continue;
        if ((sg_specs[i].role == DP_SETTING || sg_specs[i].role == DP_ACTION || sg_valid[i]) &&
            dp_requested(sg_specs[i].id, ids, count)) {
            dps[n++] = make_dp(i, sg_values[i]);
        }
    }
    tal_mutex_unlock(sg_lock);
    if (n == 0) {
        return OPRT_OK;
    }
    return dp_debug_report_obj(is_query ? "query" : "sync",
                               is_query ? DP_TX_QUERY : DP_TX_NORMAL, dps, n);
}

VOID_T dp_query_process(CONST UINT8_T *dpids, UINT_T count)
{
    if (count != 0 && dpids == NULL) return;
    DP_MSG_T msg = { .type = DP_MSG_QUERY };
    /* 只复制本产品支持的 ID 并去重，显式查询无匹配时不能变成查询全部。 */
    for (UINT_T i = 0; count != 0 && i < DP_COUNT; ++i) {
        if (dp_requested(sg_specs[i].id, dpids, count)) {
            msg.data.query.ids[msg.data.query.count++] = sg_specs[i].id;
        }
    }
    if (count != 0 && msg.data.query.count == 0) return;
    OPERATE_RET rt = dp_enqueue(&msg);
    if (rt != OPRT_OK) TAL_PR_ERR("DP query enqueue failed rt=%d", rt);
}

OPERATE_RET dp_sync_state(VOID_T)
{
    DP_MSG_T msg = { .type = DP_MSG_SYNC };
    return dp_enqueue(&msg);
}

OPERATE_RET dp_get_setting(WATER_DP_ID_E dpid, INT_T *value)
{
    INT_T i = find_dp(dpid);
    OPERATE_RET rt;
    if (value == NULL || i < 0 || sg_specs[i].role != DP_SETTING) {
        return OPRT_INVALID_PARM;
    }
    if (sg_lock == NULL) return OPRT_COM_ERROR;
    rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    *value = sg_values[i];
    tal_mutex_unlock(sg_lock);
    return OPRT_OK;
}

/* 同一把锁读取开关和模式，避免 APP 批量下发时读到混合状态。 */
OPERATE_RET dp_get_pump_settings(BOOL_T *power, INT_T *mode)
{
    if (power == NULL || mode == NULL) return OPRT_INVALID_PARM;
    if (sg_lock == NULL) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) return rt;
    *power = TRUE;
    *mode = sg_values[IDX_WATER_DP_WORK_MODE];
    tal_mutex_unlock(sg_lock);
    return OPRT_OK;
}

OPERATE_RET dp_get_uv_config(INT_T *mode, INT_T *interval)
{
    if (!mode || !interval) return OPRT_INVALID_PARM;
    if (!sg_lock) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) return rt;
    *mode = sg_values[IDX_WATER_DP_UV_MODE];
    *interval = sg_values[IDX_WATER_DP_UV_INTERVAL];
    tal_mutex_unlock(sg_lock);
    return OPRT_OK;
}

OPERATE_RET dp_get_pump_config(INT_T *mode, INT_T *dnd, INT_T *start, INT_T *end)
{
    if (!sg_lock) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) return rt;
    *mode = sg_values[IDX_WATER_DP_WORK_MODE];
    *dnd = sg_values[IDX_WATER_DP_DND];
    *start = sg_values[IDX_WATER_DP_DND_START];
    *end = sg_values[IDX_WATER_DP_DND_END];
    tal_mutex_unlock(sg_lock);
    return OPRT_OK;
}

OPERATE_RET dp_toggle_work_mode(VOID_T)
{
    DP_MSG_T msg = { .type = DP_MSG_TOGGLE_MODE };
    return dp_enqueue(&msg);
}

/* 0=尚无有效帧，1=正常，2=低水位。只有采样任务写入。 */
static UINT32_T sg_low_water;

VOID_T dp_update_low_water(BOOL_T low)
{
    __atomic_store_n(&sg_low_water, low ? 2u : 1u, __ATOMIC_RELEASE);
}

BOOL_T dp_low_water(VOID_T)
{
    return __atomic_load_n(&sg_low_water, __ATOMIC_ACQUIRE) == 2u;
}

/* 先校验再入队，非法参数可立即反馈给 UART 或业务调用方。 */
STATIC OPERATE_RET enqueue_report(WATER_DP_ID_E dpid, INT_T value, BOOL_T telemetry)
{
    INT_T i = find_dp(dpid);
    if (i < 0 || sg_specs[i].role == DP_ACTION ||
        (telemetry && sg_specs[i].role != DP_TELEMETRY) ||
        value < 0 || value > sg_specs[i].max) {
        return OPRT_INVALID_PARM;
    }
    DP_MSG_T msg = { .type = DP_MSG_REPORT };
    msg.data.report.idx = (UINT_T)i;
    msg.data.report.value = value;
    msg.data.report.telemetry = telemetry;
    return dp_enqueue(&msg);
}

/* 只有分发线程更新上报缓存并提交 SDK；调用 SDK 时不持锁。 */
STATIC OPERATE_RET process_report(UINT_T i, INT_T value, BOOL_T telemetry)
{
    if (i == IDX_WATER_DP_SWITCH) value = TRUE;
    TY_OBJ_DP_S dp = make_dp(i, value);
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) return rt;
    BOOL_T settings_changed = sg_specs[i].role == DP_SETTING && sg_values[i] != value;
    sg_values[i] = value;
    if (sg_specs[i].role == DP_TELEMETRY) sg_valid[i] = TRUE;
    tal_mutex_unlock(sg_lock);
    if (settings_changed) {
        sg_settings_dirty = TRUE;
        settings_save();
        (void)water_event_log("LOCAL_SET dp=%u value=%d", (UINT_T)dp.dpid, value);
    }
    return dp_debug_report_obj(telemetry ? "telemetry" : "set",
                               telemetry ? DP_TX_NORMAL : DP_TX_FORCE, &dp, 1);
}

OPERATE_RET dp_publish_daily_value(WATER_DP_ID_E id, INT_T value)
{
    INT_T idx = find_dp(id);
    if (idx < 0 || value < 0 || value > sg_specs[idx].max) return OPRT_INVALID_PARM;
    return process_report((UINT_T)idx, value, FALSE);
}

/* 只替换本业务负责的位，保留缺水、饮水异常等其他告警。 */
STATIC OPERATE_RET dp_publish_fault_bits(UINT32_T mask, UINT32_T bits)
{
    OPERATE_RET rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) return rt;
    UINT32_T combined = ((UINT32_T)sg_values[IDX_WATER_DP_FAULT] & ~mask) | (bits & mask);
    tal_mutex_unlock(sg_lock);
    return dp_publish_daily_value(WATER_DP_FAULT, (INT_T)combined);
}

OPERATE_RET dp_publish_intake_alarm(UINT32_T bits)
{
    return dp_publish_fault_bits(WATER_FAULT_LOW_INTAKE | WATER_FAULT_EXCESSIVE_INTAKE, bits);
}

OPERATE_RET dp_publish_filter_alarm(BOOL_T required)
{
    return dp_publish_fault_bits(WATER_FAULT_FILTER_REPLACE, required ? WATER_FAULT_FILTER_REPLACE : 0u);
}

OPERATE_RET dp_report_telemetry(WATER_DP_ID_E dpid, INT_T value)
{
    /* DP22 与其他数值 DP 一样，统一走普通遥测上报。 */
    return enqueue_report(dpid, value, TRUE);
}

OPERATE_RET dp_set_and_report(WATER_DP_ID_E dpid, INT_T value)
{
    return enqueue_report(dpid, value, FALSE);
}

/* 业务层可直接调用的具名 DP 接口，与串口调试无关。 */
/* DP1：总开关，0 关 / 1 开。 */
OPERATE_RET set_power_value(INT_T value)
{
    return dp_set_and_report(WATER_DP_SWITCH, value);
}

/* DP2：出水模式，0 持续 / 1 感应。 */
OPERATE_RET set_work_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_WORK_MODE, value);
}

/* DP3：滤芯剩余天数，0～90。 */
OPERATE_RET set_remain_days(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_DAYS, value);
}

/* DP22：每次饮水量，0～2000 mL，按普通数值 DP 上报。 */
OPERATE_RET set_water_intake(INT_T value)
{
    return dp_set_and_report(WATER_DP_WATER_INTAKE, value);
}

/* DP5：勿扰开关，0 关 / 1 开。 */
OPERATE_RET set_dnd_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND, value);
}

/* DP10：剩余水量百分比，0～100。 */
OPERATE_RET set_water_left(INT_T value)
{
    /* 与 UART DP10 共用强制上报路径。 */
    return dp_set_and_report(WATER_DP_WATER_LEFT, value);
}

/* DP23：故障位图，0～0x3F。 */
OPERATE_RET set_fault_bitmap(INT_T value)
{
    return dp_set_and_report(WATER_DP_FAULT, value);
}

/* DP101：当日饮水量，0～1000000 mL。 */
OPERATE_RET set_today_intake(INT_T value)
{
    return dp_set_and_report(WATER_DP_TODAY_INTAKE, value);
}

/* DP102：剩余水量可用天数，0～360。 */
OPERATE_RET set_use_time(INT_T value)
{
    return dp_set_and_report(WATER_DP_USE_TIME, value);
}

/* DP103：近 7 天平均饮水量，0～99999 mL。 */
OPERATE_RET set_week_avg(INT_T value)
{
    return dp_set_and_report(WATER_DP_WEEK_AVG, value);
}

/* DP104：杀菌模式，传枚举下标 0～1。 */
OPERATE_RET set_uv_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_MODE, value);
}

/* DP105：杀菌间隔，传枚举下标 0～4，对应 40/60/80/100/120 分钟。 */
OPERATE_RET set_uv_interval(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_INTERVAL, value);
}

/* DP106：勿扰开始时间，0～1440 分钟。 */
OPERATE_RET set_dnd_start(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_START, value);
}

/* DP107：勿扰结束时间，0～1439 分钟。 */
OPERATE_RET set_dnd_end(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_END, value);
}

/* DP109：距上次更换滤芯的天数，0～366。 */
OPERATE_RET set_filter_age(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_AGE, value);
}

/* 所有 SDK 对象 DP 上报、下发处理和查询在同一线程串行执行。 */
STATIC VOID_T dp_dispatch_task(VOID_T *arg)
{
    DP_MSG_T msg;
    UINT32_T heap_log_ms = 0, low_sent = 0, low_logged = 0;
    (void)arg;
    for (;;) {
        if (water_app_store_resetting()) { tal_system_sleep(100); continue; }
        if (sg_settings_dirty && (UINT32_T)tal_system_get_millisecond() - sg_settings_last_save_ms >=
                                 WATER_SETTINGS_KV_RETRY_MS) {
            settings_save();
        }
        OPERATE_RET fetch_rt = tal_queue_fetch(sg_dp_queue, &msg, WATER_EVENT_SEND_INTERVAL_MS);
        if (water_app_store_resetting()) continue;
        if (fetch_rt == OPRT_OK) {
            switch (msg.type) {
            case DP_MSG_REPORT:
                log_report_error(process_report(msg.data.report.idx, msg.data.report.value,
                                                msg.data.report.telemetry));
                break;
            case DP_MSG_OBJ:
                process_obj(msg.data.obj.items, msg.data.obj.count);
                break;
            case DP_MSG_RAW:
                process_raw(msg.data.raw.id, msg.data.raw.has_data ? msg.data.raw.bytes : NULL,
                            msg.data.raw.len);
                break;
            case DP_MSG_QUERY:
                if (dp_requested(WATER_DP_TODAY_INTAKE, msg.data.query.ids, msg.data.query.count))
                    water_intake_report_sync();
                log_report_error(publish_state(msg.data.query.ids, msg.data.query.count, TRUE));
                break;
            case DP_MSG_SYNC:
                water_intake_report_sync();
                log_report_error(publish_state(NULL, 0, FALSE));
                break;
            case DP_MSG_INTAKE:
                water_intake_report_add(msg.data.intake.ml, msg.data.intake.day, msg.data.intake.stamp);
                break;
            case DP_MSG_TOGGLE_MODE: {
                INT_T mode;
                if (dp_get_setting(WATER_DP_WORK_MODE, &mode) == OPRT_OK) {
                    mode = mode == WATER_MODE_CONTINUOUS ? WATER_MODE_MOTION : WATER_MODE_CONTINUOUS;
                    TAL_PR_NOTICE("K1 mode=%d", mode);
                    log_report_error(process_report(IDX_WATER_DP_WORK_MODE, mode, FALSE));
                }
                break;
            }
            default:
                TAL_PR_WARN("DP dispatcher unknown msg=%u", (UINT_T)msg.type);
                break;
            }
        }
        if (!dp_reports_paused() && get_mqc_conn_stat() &&
            __atomic_exchange_n(&sg_ota_resync, 0u, __ATOMIC_ACQ_REL)) {
            water_intake_report_sync();
            if (publish_state(NULL, 0, FALSE) != OPRT_OK)
                __atomic_store_n(&sg_ota_resync, 1u, __ATOMIC_RELEASE);
        }
        UINT32_T low = __atomic_load_n(&sg_low_water, __ATOMIC_ACQUIRE);
        if (low && low != low_logged) {
            low_logged = low;
            (void)water_event_log("LOW_WATER active=%u", (UINT_T)(low == 2u));
        }
        if (!get_mqc_conn_stat()) low_sent = 0;
        else if (!dp_reports_paused() && low && low_sent != low) {
            OPERATE_RET rt = dp_publish_fault_bits(WATER_FAULT_LOW_WATER, low == 2u ? WATER_FAULT_LOW_WATER : 0u);
            if (rt == OPRT_OK) low_sent = low;
            TAL_PR_NOTICE("WATER DP23 low=%u rt=%d", (UINT_T)(low == 2u), rt);
        }
        publish_filter_reply(FALSE);
        water_intake_report_poll();
        /* 正常业务优先；日志发送复用已有 4 KB DP 任务。 */
        water_event_log_poll();
        water_stack_monitor_poll("dp_dispatch");
        UINT32_T now = (UINT32_T)tal_system_get_millisecond();
        if (heap_log_ms == 0 || now - heap_log_ms >= 5000u) {
            heap_log_ms = now;
            /* RTOS 当前可用 heap；线程栈已分配部分不计入可用 heap。 */
            // TAL_PR_NOTICE("HEAP_FREE bytes=%d", tal_system_get_free_heap_size());
        }
    }
}
