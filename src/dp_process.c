#include "dp_process.h"
#include "tuya_iot_com_api.h"
#include "tal_log.h"
#include "tal_mutex.h"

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
    BOOL_T report_filter_status = FALSE;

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
        if (idx == IDX_WATER_DP_FILTER_REPLACE) {
            /* DP110 是瞬时触发按钮，true 请求重报滤芯状态，按钮回报 false。 */
            report_filter_status |= value != 0;
            sg_values[idx] = FALSE;
        } else {
            sg_values[idx] = value;
        }
        applied[idx] = TRUE;
    }
    if (report_filter_status) {
        /* 重报当前 DP3/DP109，不改写两个计数；DP110 排在同一批回报的末尾。 */
        applied[IDX_WATER_DP_FILTER_DAYS] = TRUE;
        applied[IDX_WATER_DP_FILTER_AGE] = TRUE;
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

VOID_T dp_raw_process(UINT8_T dpid, CONST UINT8_T *data, UINT_T len)
{
    dp_debug_rx_raw(dpid, data, len);
    TAL_PR_WARN("unsupported raw DP: %u, len: %u", (UINT_T)dpid, len);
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

/* 设置和遥测共用范围校验及缓存更新；瞬时动作仅由下发处理。 */
STATIC OPERATE_RET report_state_value(WATER_DP_ID_E dpid, INT_T value, BOOL_T telemetry_only)
{
    INT_T i = find_dp(dpid);
    TY_OBJ_DP_S dp;
    OPERATE_RET rt;
    if (i < 0 || sg_specs[i].role == DP_ACTION ||
        (telemetry_only && sg_specs[i].role != DP_TELEMETRY) ||
        value < 0 || value > sg_specs[i].max) {
        return OPRT_INVALID_PARM;
    }
    dp = make_dp(i, value);
    rt = tal_mutex_lock(sg_lock);
    if (rt != OPRT_OK) {
        return rt;
    }
    sg_values[i] = value;
    if (sg_specs[i].role == DP_TELEMETRY) {
        sg_valid[i] = TRUE;
    }
    tal_mutex_unlock(sg_lock);
    /* 手动设置时强制提交，方便重复验证同一个值。 */
    return dp_debug_report_obj(telemetry_only ? "telemetry" : "set",
                               telemetry_only ? DP_TX_NORMAL : DP_TX_FORCE, &dp, 1);
}

OPERATE_RET dp_report_telemetry(WATER_DP_ID_E dpid, INT_T value)
{
    /* DP22 与其他数值 DP 一样，统一走普通遥测上报。 */
    return report_state_value(dpid, value, TRUE);
}

OPERATE_RET dp_set_and_report(WATER_DP_ID_E dpid, INT_T value)
{
    return report_state_value(dpid, value, FALSE);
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
    return dp_report_telemetry(WATER_DP_WATER_LEFT, value);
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
