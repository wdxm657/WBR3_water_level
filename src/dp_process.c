#include "dp_process.h"
#include "tuya_iot_com_api.h"
#include "tal_log.h"
#include "tal_mutex.h"
#include "tal_memory.h"
#include "tal_workq_service.h"

#define FILTER_REPLACE_RAW_MAX 128u

/* 区分可写设置、只读遥测、一次性动作和不缓存的上报事件。 */
typedef enum { DP_SETTING, DP_TELEMETRY, DP_ACTION, DP_EVENT } DP_ROLE_E;

typedef struct {
    WATER_DP_ID_E id;
    DP_PROP_TP_E type;
    DP_ROLE_E role;
    INT_T max;
} DP_SPEC_T;

/* 依据 Debugfile_UV智能宠物饮水机WiFi款_20261208.json 定义对象 DP。
 * 标量下限均为 0；枚举上限是下标，不是枚举名称或字面数值。DP108 为 Raw，单独处理。
 */
#define DP_SPECS(X) \
    X(WATER_DP_SWITCH,       PROP_BOOL,   DP_SETTING,   1) \
    X(WATER_DP_WORK_MODE,    PROP_ENUM,   DP_SETTING,   1) \
    X(WATER_DP_FILTER_DAYS,  PROP_VALUE,  DP_TELEMETRY, 90) \
    X(WATER_DP_PUMP_TIME,    PROP_VALUE,  DP_TELEMETRY, 31) \
    X(WATER_DP_DND,          PROP_BOOL,   DP_SETTING,   1) \
    X(WATER_DP_PUMP_RESET,   PROP_BOOL,   DP_ACTION,    1) \
    X(WATER_DP_FILTER_LIFE,  PROP_VALUE,  DP_SETTING,   90) \
    X(WATER_DP_TIME_CLEAN,   PROP_VALUE,  DP_SETTING,   31) \
    X(WATER_DP_WATER_LEFT,   PROP_VALUE,  DP_TELEMETRY, 100) \
    X(WATER_DP_WATER_INTAKE, PROP_VALUE,  DP_EVENT,     2000) \
    X(WATER_DP_FAULT,        PROP_BITMAP, DP_TELEMETRY, 0x3f) \
    X(WATER_DP_TODAY_INTAKE, PROP_VALUE,  DP_TELEMETRY, 1000000) \
    X(WATER_DP_USE_TIME,     PROP_VALUE,  DP_TELEMETRY, 360) \
    X(WATER_DP_WEEK_AVG,     PROP_VALUE,  DP_TELEMETRY, 99999) \
    X(WATER_DP_UV_MODE,      PROP_ENUM,   DP_SETTING,   1) \
    X(WATER_DP_UV_INTERVAL,  PROP_ENUM,   DP_SETTING,   4) \
    X(WATER_DP_DND_START,    PROP_VALUE,  DP_SETTING,   1440) \
    X(WATER_DP_DND_END,      PROP_VALUE,  DP_SETTING,   1439) \
    X(WATER_DP_FILTER_AGE,   PROP_VALUE,  DP_TELEMETRY, 366)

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

/* 保存动作 DP 的轮询基准；不会把周期上报当作动作命令。 */
STATIC INT_T sg_action_value;

typedef enum { DP_TX_NORMAL, DP_TX_FORCE, DP_TX_QUERY } DP_TX_MODE_E;

/* Raw 日志只显示前 16 字节，避免串口日志过长。 */
#define RAW_PREVIEW_MAX 16u

STATIC VOID_T trace_obj(CONST CHAR_T *direction, CONST CHAR_T *reason,
                        CONST TY_OBJ_DP_S *dp, OPERATE_RET rt)
{
    UINT_T id = dp->dpid;
    switch (dp->type) {
    case PROP_BOOL:
        TAL_PR_DEBUG("DP %s %s id=%u bool=%u rt=%d", direction, reason, id, (UINT_T)dp->value.dp_bool, rt);
        break;
    case PROP_VALUE:
        TAL_PR_DEBUG("DP %s %s id=%u value=%d rt=%d", direction, reason, id, dp->value.dp_value, rt);
        break;
    case PROP_ENUM:
        TAL_PR_DEBUG("DP %s %s id=%u enum_index=%u rt=%d", direction, reason, id, dp->value.dp_enum, rt);
        break;
    case PROP_BITMAP:
        TAL_PR_DEBUG("DP %s %s id=%u bitmap=0x%x rt=%d", direction, reason, id, dp->value.dp_bitmap, rt);
        break;
    default:
        TAL_PR_DEBUG("DP %s %s id=%u type=%u rt=%d", direction, reason, id, (UINT_T)dp->type, rt);
        break;
    }
}

STATIC VOID_T trace_raw(CONST CHAR_T *direction, CONST CHAR_T *reason, UINT8_T dpid,
                        CONST UINT8_T *data, UINT_T len, OPERATE_RET rt)
{
    STATIC CONST CHAR_T digits[] = "0123456789abcdef";
    CHAR_T hex[2 * RAW_PREVIEW_MAX + 1] = {0};
    UINT_T i;
    for (i = 0; data != NULL && i < len && i < RAW_PREVIEW_MAX; ++i) {
        hex[2 * i] = digits[data[i] >> 4];
        hex[2 * i + 1] = digits[data[i] & 0x0f];
    }
    TAL_PR_DEBUG("DP %s %s id=%u raw len=%u hex=%s%s rt=%d", direction, reason,
                 (UINT_T)dpid, len, hex, data != NULL && len > RAW_PREVIEW_MAX ? "..." : "", rt);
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

/* 批量提交后逐条记录 TX；返回码是 SDK 接口结果，不是云端确认。 */
STATIC OPERATE_RET dp_debug_report_obj(CONST CHAR_T *reason, DP_TX_MODE_E mode,
                                CONST TY_OBJ_DP_S *dps, UINT_T count)
{
    OPERATE_RET rt;
    UINT_T i;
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
    return tal_mutex_create_init(&sg_lock);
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
    if (rt != OPRT_OK) {
        TAL_PR_ERR("water DP report failed: %d", rt);
    }
}

VOID_T dp_obj_process(CONST TY_OBJ_DP_S *dps, UINT_T count)
{
    BOOL_T applied[DP_COUNT] = {0};
    TY_OBJ_DP_S reply[DP_COUNT];
    UINT_T i, reply_count = 0;
    BOOL_T reset_clean = FALSE;

    if (dps == NULL || count == 0) {
        return;
    }
    for (i = 0; i < count; ++i) {
        dp_debug_rx_obj(&dps[i]);
    }
    if (tal_mutex_lock(sg_lock) != OPRT_OK) {
        return;
    }
    for (i = 0; i < count; ++i) {
        INT_T value;
        INT_T idx = find_dp((WATER_DP_ID_E)dps[i].dpid);
        if (idx < 0 || (sg_specs[idx].role != DP_SETTING && sg_specs[idx].role != DP_ACTION) ||
            !decode_dp(&sg_specs[idx], &dps[i], &value)) {
            TAL_PR_WARN("rejected water DP: %u, type: %u", (UINT_T)dps[i].dpid, (UINT_T)dps[i].type);
            continue;
        }
        if (idx == IDX_WATER_DP_PUMP_RESET) {
            sg_action_value = value;
            sg_values[idx] = FALSE;
            reset_clean = value != 0;
        } else {
            sg_values[idx] = value;
        }
        applied[idx] = TRUE;
    }
    /* 同一批先处理设置再执行清洗重置，避免 DP6 先于 DP8 导致使用旧值。
     * DP6 下发后回报 false，仅 true 命令重置 DP4。
     */
    if (reset_clean) {
        sg_values[IDX_WATER_DP_PUMP_TIME] = sg_values[IDX_WATER_DP_TIME_CLEAN];
        sg_valid[IDX_WATER_DP_PUMP_TIME] = TRUE;
        applied[IDX_WATER_DP_PUMP_TIME] = TRUE;
    }
    for (i = 0; i < DP_COUNT; ++i) {
        if (applied[i]) {
            reply[reply_count++] = make_dp(i, sg_values[i]);
        }
    }
    tal_mutex_unlock(sg_lock);
    if (reply_count != 0) {
        log_report_error(dp_debug_report_obj("echo", DP_TX_FORCE, reply, reply_count));
    }
}

typedef struct {
    UINT_T len;
    UINT8_T data[];
} DP_RAW_ECHO_T;

STATIC VOID_T report_raw_echo(VOID_T *arg)
{
    DP_RAW_ECHO_T *echo = arg;
    /* 在工作队列中执行阻塞上报，不占用 SDK 下发回调。 */
    OPERATE_RET rt = dev_report_dp_raw_sync_extend(NULL, WATER_DP_FILTER_REPLACE,
                                                  echo->data, echo->len, 5, FALSE);
    trace_raw("TX", "echo", WATER_DP_FILTER_REPLACE, echo->data, echo->len, rt);
    log_report_error(rt);
    tal_free(echo);
}

VOID_T dp_raw_process(UINT8_T dpid, CONST UINT8_T *data, UINT_T len)
{
    DP_RAW_ECHO_T *echo;
    OPERATE_RET rt;
    dp_debug_rx_raw(dpid, data, len);
    if (dpid != WATER_DP_FILTER_REPLACE || data == NULL || len == 0 || len > FILTER_REPLACE_RAW_MAX) {
        TAL_PR_WARN("invalid raw DP: %u, len: %u", (UINT_T)dpid, len);
        return;
    }
    /* SDK 回调结束后原缓冲区可能失效；复制全部字节和长度，不解析或修改数据。 */
    echo = tal_malloc(sizeof(*echo) + len);
    if (echo == NULL) {
        TAL_PR_ERR("DP108 raw echo allocation failed");
        return;
    }
    echo->len = len;
    memcpy(echo->data, data, len);
    rt = tal_workq_schedule(WORKQ_SYSTEM, report_raw_echo, echo);
    if (rt != OPRT_OK) {
        TAL_PR_ERR("DP108 raw echo schedule failed: %d", rt);
        tal_free(echo);
    }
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
    if (count == 0 || dpids != NULL) {
        log_report_error(publish_state(dpids, count, TRUE));
    }
}

OPERATE_RET dp_sync_state(VOID_T)
{
    return publish_state(NULL, 0, FALSE);
}

OPERATE_RET dp_get_setting(WATER_DP_ID_E dpid, INT_T *value)
{
    INT_T i = find_dp(dpid);
    OPERATE_RET rt;
    if (value == NULL || i < 0 || sg_specs[i].role != DP_SETTING) {
        return OPRT_INVALID_PARM;
    }
    rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    *value = sg_values[i];
    tal_mutex_unlock(sg_lock);
    return OPRT_OK;
}

OPERATE_RET dp_report_telemetry(WATER_DP_ID_E dpid, INT_T value)
{
    INT_T i = find_dp(dpid);
    TY_OBJ_DP_S dp;
    OPERATE_RET rt;
    if (i < 0 || (sg_specs[i].role != DP_TELEMETRY && sg_specs[i].role != DP_EVENT) ||
        value < 0 || value > sg_specs[i].max) {
        return OPRT_INVALID_PARM;
    }
    dp = make_dp(i, value);
    /* DP22 是单次饮水事件，强制提交相同数值，不写入状态快照。 */
    if (sg_specs[i].role == DP_EVENT) {
        return dp_debug_report_obj("event", DP_TX_FORCE, &dp, 1);
    }
    rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    sg_values[i] = value;
    sg_valid[i] = TRUE;
    tal_mutex_unlock(sg_lock);
    return dp_debug_report_obj("telemetry", DP_TX_NORMAL, &dp, 1);
}

OPERATE_RET dp_advance_and_report(WATER_DP_ID_E dpid, DP_NEXT_VALUE_CB next_value)
{
    INT_T i = find_dp(dpid);
    INT_T current, next;
    TY_OBJ_DP_S dp;
    OPERATE_RET rt;
    if (i < 0 || next_value == NULL) {
        return OPRT_INVALID_PARM;
    }
    rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    /* 只推进指定 DP，以最近已处理的有效下发值为起点。 */
    current = sg_specs[i].role == DP_ACTION ? sg_action_value : sg_values[i];
    next = next_value(sg_specs[i].type, current, sg_specs[i].max);
    if (next < 0 || next > sg_specs[i].max) {
        tal_mutex_unlock(sg_lock);
        return OPRT_INVALID_PARM;
    }
    sg_values[i] = next;
    if (sg_specs[i].role == DP_ACTION) {
        /* 更新动作上报值，但不执行清洗重置。 */
        sg_action_value = next;
    } else if (sg_specs[i].role == DP_TELEMETRY) {
        sg_valid[i] = TRUE;
    }
    dp = make_dp(i, next);
    tal_mutex_unlock(sg_lock);
    return dp_debug_report_obj("test-tick", DP_TX_FORCE, &dp, 1);
}
