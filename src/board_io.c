#include "board_io.h"
#include "water_event_log.h"
#include "water_intake.h"
#include "water_daily.h"
#include "water_output_policy.h"
#include "tal_time_service.h"
#include "led_74hc595.h"
#include "dp_process.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_thread.h"
#include "tkl_gpio.h"
#include "water_stack_monitor.h"

#define WATER_INPUT_POLL_MS 50
#define WATER_INPUT_STATUS_LOG_MS 1000u
#define WATER_RADAR_STOP_DELAY_MS 30000u /* 感应出水停泵延时，与饮水量采样的 10 秒独立。 */
#define WATER_MOTOR_RETRY_MS 1000u

/* 分别记录初始化结果，某个 IO 失败不影响其他 IO 的使用。 */
static BOOL_T sg_uv_ready;
static BOOL_T sg_hall_ready;
static BOOL_T sg_radar_ready;
static BOOL_T sg_uv_enabled;
/* 原子邮箱：低 14 位为水位 + 1（0 表示无样本），高位为水仓世代。 */
static UINT32_T sg_uv_level, sg_uv_motion, sg_uv_manual_seq;
#define UV_LEVEL_BITS 14u
#define UV_LEVEL_MASK ((1u << UV_LEVEL_BITS) - 1u)
static THREAD_HANDLE sg_input_thread;

OPERATE_RET water_board_io_init(VOID_T)
{
    static const struct {
        TUYA_GPIO_NUM_E pin;
        const CHAR_T *name;
        TUYA_GPIO_BASE_CFG_T config;
    } pins[] = {
        {WATER_UV_CON_PIN, "UV_CON", { .mode = TUYA_GPIO_PUSH_PULL,
            .direct = TUYA_GPIO_OUTPUT, .level = WATER_UV_OFF_LEVEL }},
        /* HALL 与雷达 O 先按外部电路驱动的输入配置，不加内部上下拉。 */
        {WATER_HALL_PIN, "HALL", { .mode = TUYA_GPIO_HIGH_IMPEDANCE, .direct = TUYA_GPIO_INPUT }},
        {WATER_RADAR_O_PIN, "O", { .mode = TUYA_GPIO_HIGH_IMPEDANCE, .direct = TUYA_GPIO_INPUT }},
        /* K1 由 app_key_init 配置，避免重复初始化。 */
    };
    /* PA7 仅配置为雷达输入；水泵在 74HC595 初始化时默认关闭。 */
    OPERATE_RET result = water_595_init();
    if (result != OPRT_OK) TAL_PR_ERR("74HC595 QG init failed rt=%d", result);
    /* 单个 IO 初始化失败时仍继续配置其他 IO，返回首个错误。 */
    for (UINT_T i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        OPERATE_RET rt = tkl_gpio_init(pins[i].pin, &pins[i].config);
        switch (pins[i].pin) {
        case WATER_UV_CON_PIN:    sg_uv_ready = (rt == OPRT_OK); break;
        case WATER_HALL_PIN:      sg_hall_ready = (rt == OPRT_OK); break;
        case WATER_RADAR_O_PIN:   sg_radar_ready = (rt == OPRT_OK); break;
        default: break;
        }
        if (rt != OPRT_OK) {
            TAL_PR_ERR("board IO init failed: %s PA%u rt=%d", pins[i].name, (unsigned)pins[i].pin, rt);
            if (result == OPRT_OK) result = rt;
        }
    }
    return result;
}

/* 未初始化时不操作硬件；开启电平与各自的关闭电平相反。 */
static OPERATE_RET board_output_set(TUYA_GPIO_NUM_E pin, BOOL_T ready, BOOL_T enable,
                                    TUYA_GPIO_LEVEL_E off_level)
{
    TUYA_GPIO_LEVEL_E on_level = (off_level == TUYA_GPIO_LEVEL_LOW)
                                 ? TUYA_GPIO_LEVEL_HIGH : TUYA_GPIO_LEVEL_LOW;
    if (!ready) return OPRT_RESOURCE_NOT_READY;
    return tkl_gpio_write(pin, enable ? on_level : off_level);
}

OPERATE_RET water_board_motor_set(BOOL_T enable)
{
    OPERATE_RET rt = water_595_motor_set(enable);
    /* 仅在锁存成功后打印状态，避免上位机误显示为已切换。 */
    if (rt == OPRT_OK) {
        TAL_PR_NOTICE("Motor_CON state=%u output=74HC595_QG rt=%d", enable ? 1u : 0u, rt);
    } else {
        TAL_PR_ERR("Motor_CON QG write failed rt=%d", rt);
    }
    return rt;
}

static OPERATE_RET board_uv_write(BOOL_T enable, CONST CHAR_T **reason)
{
    /* 串口手动开启和自动杀菌共用水仓联锁；手动调试额外记录拒绝原因。 */
    if (!sg_uv_ready) {
        if (reason) *reason = "uv_not_initialized";
        return OPRT_RESOURCE_NOT_READY;
    }
    if (enable) {
        BOOL_T removed;
        OPERATE_RET hall_rt = water_board_hall_get(&removed);
        if (hall_rt != OPRT_OK || removed) {
            if (reason) *reason = hall_rt != OPRT_OK ? "hall_unavailable" : "tank_removed";
            return OPRT_RESOURCE_NOT_READY;
        }
    }
    OPERATE_RET rt = board_output_set(WATER_UV_CON_PIN, sg_uv_ready, enable, WATER_UV_OFF_LEVEL);
    /* 输出状态同步打印，方便上位机直接显示紫外灯当前状态。 */
    if (rt == OPRT_OK) __atomic_store_n(&sg_uv_enabled, enable, __ATOMIC_RELEASE);
    if (reason && rt != OPRT_OK) *reason = "gpio_write";
    TAL_PR_NOTICE("UV_CON state=%u rt=%d", enable ? 1u : 0u, rt);
    return rt;
}

/* 串口手动控制取消当前自动周期，到下一个定时节点或雷达事件再接管。 */
OPERATE_RET water_board_uv_set(BOOL_T enable)
{
    CONST CHAR_T *reason = "ok";
    OPERATE_RET rt = board_uv_write(enable, &reason);
    if (rt == OPRT_OK) (void)__atomic_add_fetch(&sg_uv_manual_seq, 1u, __ATOMIC_RELEASE);
    else TAL_PR_WARN("UV_MANUAL on=%u rt=%d reason=%s", (UINT_T)enable, rt, reason);
    (void)water_event_log("UV_MANUAL on=%u rt=%d reason=%s", (UINT_T)enable, rt, reason);
    return rt;
}

/* HALL 高电平表示水箱被拿走，低电平表示水箱已安放。 */
OPERATE_RET water_board_hall_get(BOOL_T *hall)
{
    TUYA_GPIO_LEVEL_E level;
    if (hall == NULL) return OPRT_INVALID_PARM;
    if (!sg_hall_ready) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tkl_gpio_read(WATER_HALL_PIN, &level);
    if (rt == OPRT_OK) *hall = (level == TUYA_GPIO_LEVEL_HIGH);
    return rt;
}

OPERATE_RET water_board_io_get_status(BOOL_T *hall, BOOL_T *radar, BOOL_T *motor, BOOL_T *uv)
{
    TUYA_GPIO_LEVEL_E level;
    if (!hall || !radar || !motor || !uv) return OPRT_INVALID_PARM;
    if (!sg_hall_ready || !sg_radar_ready) return OPRT_RESOURCE_NOT_READY;
    OPERATE_RET rt = tkl_gpio_read(WATER_HALL_PIN, &level);
    if (rt != OPRT_OK) return rt;
    *hall = (level == TUYA_GPIO_LEVEL_HIGH);
    rt = tkl_gpio_read(WATER_RADAR_O_PIN, &level);
    if (rt != OPRT_OK) return rt;
    *radar = (level == TUYA_GPIO_LEVEL_HIGH);
    *uv = __atomic_load_n(&sg_uv_enabled, __ATOMIC_ACQUIRE);
    return water_595_motor_get(motor);
}

typedef struct {
    BOOL_T have_level;
    BOOL_T read_failed;
    TUYA_GPIO_LEVEL_E last_level;
    UINT32_T last_log_ms;
} BOARD_INPUT_STATE_T;

/* 各输入独立记录电平；连续读取失败只报一次，恢复后重新打印。 */
static VOID_T board_input_poll(TUYA_GPIO_NUM_E pin, CONST CHAR_T *name,
                               BOARD_INPUT_STATE_T *state)
{
    TUYA_GPIO_LEVEL_E level;
    OPERATE_RET rt = tkl_gpio_read(pin, &level);
    if (rt != OPRT_OK) {
        if (!state->read_failed) {
            TAL_PR_ERR("%s PA%u read failed: %d", name, (unsigned)pin, rt);
            (void)water_event_log("IO_FAIL name=%s rt=%d", name, rt);
        }
        state->read_failed = TRUE;
        state->have_level = FALSE;
        return;
    }

    state->read_failed = FALSE;
    UINT32_T now_ms = (UINT32_T)tal_system_get_millisecond();
    if (!state->have_level || level != state->last_level ||
        now_ms - state->last_log_ms >= WATER_INPUT_STATUS_LOG_MS) {
        /* 首次、变化和每秒刷新一次，串口工具晚打开也能拿到当前 IO 值。 */
        TAL_PR_NOTICE("%s PA%u level=%d", name, (unsigned)pin,
                      level == TUYA_GPIO_LEVEL_HIGH ? 1 : 0);
        state->last_log_ms = now_ms;
    }
    /* 仅在雷达有效电平翻转时入队；首次读值和读错恢复只建立基准。 */
    if (pin == WATER_RADAR_O_PIN && state->have_level && level != state->last_level) {
        (void)water_event_log("RADAR_TARGET state=%s", level == TUYA_GPIO_LEVEL_HIGH ? "start" : "end");
    }
    state->last_level = level;
    state->have_level = TRUE;
}

#if !WATER_MOTOR_UART_DIRECT_DEBUG
typedef struct {
    BOOL_T motion_active;
    BOOL_T low_timing;
    UINT32_T low_since_ms;
    BOOL_T write_failed;
    BOOL_T failed_target;
    UINT32_T last_write_ms;
} WATER_PUMP_STATE_T;

/* 只由输入任务调用；关机或离开感应模式时丢弃上一次感应与计时。 */
static BOOL_T water_pump_target(WATER_PUMP_STATE_T *state, BOOL_T power, INT_T mode,
                                BOOL_T radar_valid, BOOL_T radar_high, UINT32_T now_ms)
{
    if (!power || mode != WATER_MODE_MOTION || !radar_valid) {
        state->motion_active = FALSE;
        state->low_timing = FALSE;
        return power && mode == WATER_MODE_CONTINUOUS;
    }
    if (radar_high) {
        state->motion_active = TRUE;
        state->low_timing = FALSE;
    } else if (state->motion_active) {
        if (!state->low_timing) {
            state->low_since_ms = now_ms;
            state->low_timing = TRUE;
        } else if (now_ms - state->low_since_ms >= WATER_RADAR_STOP_DELAY_MS) {
            state->motion_active = FALSE;
            state->low_timing = FALSE;
        }
    }
    return state->motion_active;
}

static VOID_T water_pump_poll(WATER_PUMP_STATE_T *state, const BOARD_INPUT_STATE_T *radar)
{
    INT_T configured = WATER_MODE_CONTINUOUS, dnd = 0, start = 0, end = 0;
    BOOL_T ready = dp_get_pump_config(&configured, &dnd, &start, &end) == OPRT_OK;
    BOOL_T temporary = FALSE;
    POSIX_TM_S local;
    if (ready && dnd && tal_time_check_time_sync() == OPRT_OK &&
        tal_time_check_time_zone_sync() == OPRT_OK &&
        tal_time_get_local_time_custom(0, &local) == OPRT_OK) {
        temporary = water_dnd_in_window((unsigned)(local.tm_hour * 60 + local.tm_min),
                                        (unsigned)start, (unsigned)end);
    }
    /* 按键和 APP 修改的是 configured。勿扰不会写 DP2，也不保存旧模式用于恢复。 */
    INT_T effective = water_effective_motion(configured == WATER_MODE_MOTION, temporary)
                      ? WATER_MODE_MOTION : WATER_MODE_CONTINUOUS;
    static INT_T last_mode = -1, last_dnd = -1, last_config = -1;
    if (ready && (effective != last_mode || temporary != last_dnd || configured != last_config)) {
        last_mode = effective;
        last_dnd = temporary;
        last_config = configured;
        (void)water_event_log("PUMP_MODE cfg=%d actual=%d dnd=%d start=%d end=%d",
                              configured, effective, temporary, start, end);
    }
    UINT32_T now_ms = (UINT32_T)tal_system_get_millisecond();
    BOOL_T target = water_pump_target(state, ready, effective, radar->have_level,
                                     radar->last_level == TUYA_GPIO_LEVEL_HIGH, now_ms);
    BOOL_T running;
    if (water_595_motor_get(&running) == OPRT_OK && running == target) {
        state->write_failed = FALSE;
        return;
    }
    /* 输出异常限速重试；切换目标（尤其关机）时不等待重试间隔。 */
    if (state->write_failed && state->failed_target == target &&
        now_ms - state->last_write_ms < WATER_MOTOR_RETRY_MS) return;
    state->last_write_ms = now_ms;
    state->failed_target = target;
    state->write_failed = water_board_motor_set(target) != OPRT_OK;

}
#endif

/* 只在 IO 线程写票据/世代，只在采样线程写确认。 */
static UINT32_T sg_intake_ticket, sg_intake_epoch, sg_intake_ack, sg_tank_epoch;
/* 两个原子快照分别保存低电平采样和事件起点；低 14 位为水位 + 1。 */
#define INTAKE_LEVEL_BITS 14u
#define INTAKE_LEVEL_MASK ((1u << INTAKE_LEVEL_BITS) - 1u)
static UINT32_T sg_intake_sample, sg_intake_start;

UINT32_T water_board_intake_invalidate(VOID_T)
{
    return __atomic_add_fetch(&sg_intake_epoch, 1u, __ATOMIC_ACQ_REL);
}

VOID_T water_board_intake_sample(UINT16_T level, UINT32_T epoch)
{
    UINT32_T sample = level <= 10000u ? (epoch << INTAKE_LEVEL_BITS) | (level + 1u) : 0u;
    __atomic_store_n(&sg_intake_sample, sample, __ATOMIC_RELEASE);
}

UINT16_T water_board_intake_before(UINT32_T ticket, UINT32_T epoch)
{
    UINT32_T start = __atomic_load_n(&sg_intake_start, __ATOMIC_ACQUIRE);
    if (!(ticket & WATER_INTAKE_RADAR_EVENT) || ticket != water_board_intake_ticket() ||
        epoch != water_board_intake_epoch() || (start & ~INTAKE_LEVEL_MASK) != (epoch << INTAKE_LEVEL_BITS) ||
        !(start & INTAKE_LEVEL_MASK)) return WATER_INTAKE_NO_LEVEL;
    return (UINT16_T)((start & INTAKE_LEVEL_MASK) - 1u);
}

UINT32_T water_board_tank_epoch(VOID_T)
{
    return __atomic_load_n(&sg_tank_epoch, __ATOMIC_ACQUIRE);
}

UINT32_T water_board_intake_epoch(VOID_T)
{
    return __atomic_load_n(&sg_intake_epoch, __ATOMIC_ACQUIRE);
}

UINT32_T water_board_intake_ticket(VOID_T)
{
    return __atomic_load_n(&sg_intake_ticket, __ATOMIC_ACQUIRE);
}

VOID_T water_board_intake_ack(UINT32_T ticket)
{
    __atomic_store_n(&sg_intake_ack, ticket, __ATOMIC_RELEASE);
}

/* 消费票据前再次检查 IO，避免使用上一轮轮询的已失效状态。 */
BOOL_T water_board_intake_allowed(VOID_T)
{
    BOOL_T removed;
    TUYA_GPIO_LEVEL_E radar;
    return sg_radar_ready && water_board_hall_get(&removed) == OPRT_OK && !removed &&
           tkl_gpio_read(WATER_RADAR_O_PIN, &radar) == OPRT_OK && radar == TUYA_GPIO_LEVEL_LOW;
}

static VOID_T board_intake_poll(WATER_INTAKE_GATE_T *gate, const BOARD_INPUT_STATE_T *hall,
                               const BOARD_INPUT_STATE_T *radar)
{
    BOOL_T enabled = hall->have_level && hall->last_level == TUYA_GPIO_LEVEL_LOW && radar->have_level;
    BOOL_T invalidate = gate->enabled && !enabled;
    UINT32_T prev = gate->ticket;
    UINT32_T ack = __atomic_load_n(&sg_intake_ack, __ATOMIC_ACQUIRE);
    BOOL_T high = radar->last_level == TUYA_GPIO_LEVEL_HIGH;
    /* 低不足 10 秒再升高仍属同一轮。既有票据时再升高，开始下一轮。 */
    BOOL_T new_motion = enabled && high && (!gate->motion || (prev & WATER_INTAKE_KIND_MASK));
    water_intake_gate_step(gate, enabled, high, (UINT32_T)tal_system_get_millisecond(), ack);
    if (invalidate) water_board_intake_invalidate();
    if (prev != gate->ticket) __atomic_store_n(&sg_intake_ticket, gate->ticket, __ATOMIC_RELEASE);
    if (new_motion) {
        UINT32_T sample = __atomic_load_n(&sg_intake_sample, __ATOMIC_ACQUIRE);
        __atomic_store_n(&sg_intake_start, sample, __ATOMIC_RELEASE);
    }
    if (prev != gate->ticket && (gate->ticket & WATER_INTAKE_KIND_MASK)) {
        TAL_PR_DEBUG("INTAKE ready kind=%u ticket=%u", gate->ticket & WATER_INTAKE_KIND_MASK, gate->ticket);
    }
}

VOID_T water_board_uv_sample(UINT16_T level, UINT32_T tank_epoch, BOOL_T radar_event)
{
    UINT32_T sample = (tank_epoch << UV_LEVEL_BITS) | ((UINT32_T)level + 1u);
    __atomic_store_n(&sg_uv_level, sample, __ATOMIC_RELEASE);
    if (radar_event) __atomic_store_n(&sg_uv_motion, sample, __ATOMIC_RELEASE);
}

/* 取桶会使上一世代的有效帧失效，包括采样线程迟到发布的帧。 */
static BOOL_T board_uv_sample_valid(UINT32_T sample, UINT32_T tank_epoch)
{
    return (sample & UV_LEVEL_MASK) != 0u &&
           (sample & ~UV_LEVEL_MASK) == (tank_epoch << UV_LEVEL_BITS);
}

/* IO 任务统一计算自动输出；先处理到期节点，再写 GPIO，满水时跨周期不会闪灭。 */
static VOID_T board_uv_poll(BOOL_T present)
{
    static INT_T last_mode = -1, last_interval = -1;
    static UINT32_T anchor, started, duration, manual_seen;
    static BOOL_T manual_override, schedule_entry_pending;
    static const UINT32_T intervals_min[] = {40u, 60u, 80u, 100u, 120u};
    UINT32_T now = (UINT32_T)tal_system_get_millisecond();
    UINT32_T motion = __atomic_exchange_n(&sg_uv_motion, 0u, __ATOMIC_ACQ_REL);
    UINT32_T manual = __atomic_load_n(&sg_uv_manual_seq, __ATOMIC_ACQUIRE);
    UINT32_T tank_epoch = water_board_tank_epoch();
    INT_T mode, interval;
    BOOL_T cycle = FALSE;
    UINT32_T sample = 0;
    if (dp_get_uv_config(&mode, &interval) == OPRT_OK &&
        interval >= 0 && (UINT_T)interval < sizeof(intervals_min) / sizeof(intervals_min[0])) {
        if (mode != last_mode || (mode == 0 && interval != last_interval)) {
            /* 定时配置变化后，用当前有效水位重启本轮，再从本轮起点计新间隔。 */
            schedule_entry_pending = mode == 0 && present;
            anchor = now;
            duration = 0;
            manual_override = FALSE;
            motion = 0;
            TAL_PR_DEBUG("UV config mode=%d interval_min=%u", mode, intervals_min[interval]);
            (void)water_event_log("UV_CONFIG mode=%d min=%u", mode, intervals_min[interval]);
        }
        last_mode = mode;
        last_interval = interval;
        if (mode == 0) {
            if (schedule_entry_pending && present) {
                /* 若还没有本次在位的有效水位，等到第一帧再启动并开始计周期。 */
                sample = __atomic_load_n(&sg_uv_level, __ATOMIC_ACQUIRE);
                if (board_uv_sample_valid(sample, tank_epoch)) {
                    schedule_entry_pending = FALSE;
                    anchor = started = now;
                    cycle = TRUE;
                }
            } else if (water_uv_schedule_step(now, intervals_min[interval] * 60000u, &anchor)) {
                /* 错过节点时只按最近一个节点计算，不补跑过去的周期。 */
                cycle = TRUE;
                sample = __atomic_load_n(&sg_uv_level, __ATOMIC_ACQUIRE);
                started = anchor;
            }
        } else if (mode == 1 && board_uv_sample_valid(motion, tank_epoch)) {
            cycle = TRUE;
            sample = motion;
            started = now;
        }
    }
    if (manual != manual_seen) {
        manual_seen = manual;
        schedule_entry_pending = FALSE;
        manual_override = TRUE;
        duration = 0;
        cycle = FALSE;
    }
    if (!present) {
        /* 水仓不在位时立即关灯，并取消尚未启动的首轮。 */
        schedule_entry_pending = FALSE;
        manual_override = FALSE;
        duration = 0;
    } else if (cycle) {
        manual_override = FALSE;
        duration = board_uv_sample_valid(sample, tank_epoch) ?
                   water_daily_uv_ms((UINT16_T)((sample & UV_LEVEL_MASK) - 1u)) : 0u;
        TAL_PR_DEBUG("UV cycle mode=%d duration_ms=%u", last_mode, duration);
        (void)water_event_log("UV_CYCLE mode=%d level=%d ms=%u", last_mode,
                              board_uv_sample_valid(sample, tank_epoch) ? (INT_T)(sample & UV_LEVEL_MASK) - 1 : -1,
                              duration);
    }
    if (duration && now - started >= duration) duration = 0;
    BOOL_T target = present && duration != 0;
    if (!manual_override && target != __atomic_load_n(&sg_uv_enabled, __ATOMIC_ACQUIRE)) {
        static BOOL_T failed;
        OPERATE_RET rt = board_uv_write(target, NULL);
        if (rt == OPRT_OK || !failed)
            (void)water_event_log("UV_OUTPUT on=%u tank=%u rt=%d", (UINT_T)target, (UINT_T)present, rt);
        failed = rt != OPRT_OK;
    }
}

static VOID_T board_input_task(VOID_T *arg)
{
    BOARD_INPUT_STATE_T hall = {0};
    BOARD_INPUT_STATE_T radar = {0};
    WATER_INTAKE_GATE_T intake = {0};
#if !WATER_MOTOR_UART_DIRECT_DEBUG
    WATER_PUMP_STATE_T pump = {0};
#endif
    BOOL_T was_present = FALSE;
    (void)arg;

    for (;;) {
        water_stack_monitor_poll("input_task");
        /* 共用轮询周期；某一路初始化失败时仍检测另一路。 */
        if (sg_hall_ready) board_input_poll(WATER_HALL_PIN, "HALL", &hall);
        /* 记录采样线程可能在 I2C 转换期间错过的取桶或输入失效。 */
        BOOL_T present = hall.have_level && hall.last_level == TUYA_GPIO_LEVEL_LOW;
        if (was_present && !present) (void)__atomic_add_fetch(&sg_tank_epoch, 1u, __ATOMIC_RELEASE);
        was_present = present;
        static INT_T last_tank = -1;
        INT_T tank = hall.have_level ? (INT_T)present : -1;
        if (tank != last_tank) {
            last_tank = tank;
            (void)water_event_log("TANK present=%d", tank);
        }
        if (sg_radar_ready) board_input_poll(WATER_RADAR_O_PIN, "Radar O", &radar);
#if !WATER_MOTOR_UART_DIRECT_DEBUG
        water_pump_poll(&pump, &radar);
#endif
        board_intake_poll(&intake, &hall, &radar);
        board_uv_poll(present);
        tal_system_sleep(WATER_INPUT_POLL_MS);
    }
}

OPERATE_RET water_board_input_start(VOID_T)
{
    THREAD_CFG_T cfg = {
        .thrdname = "input_task",
        .priority = THREAD_PRIO_6,
        .stackDepth = 2048,
    };
    if (sg_input_thread != NULL) return OPRT_OK;
    return tal_thread_create_and_start(&sg_input_thread, NULL, NULL, board_input_task, NULL, &cfg);
}
