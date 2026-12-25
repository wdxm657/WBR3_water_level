#include "water_event_log.h"
#include "led_74hc595.h"
#include "board_io.h"
#include "dp_process.h"
#include "water_intake_report.h"
#include "tuya_devos_utils.h"
#include "mqc_app.h"
#include "tal_log.h"
#include "tal_mutex.h"
#include "tal_system.h"
#include "tal_thread.h"
#include "tkl_gpio.h"
#include "water_stack_monitor.h"

#define LED_595_SER TUYA_GPIO_NUM_17 /* 串行数据。 */
#define LED_595_RCK TUYA_GPIO_NUM_18 /* 输出锁存时钟。 */
#define LED_595_SCK TUYA_GPIO_NUM_19 /* 移位时钟。 */
/* 原理图中五路 LED 接 QB～QF，对应 bit1～bit5。 */
#define LED_595_ALARM_R (1u << 1) /* QB */
#define LED_595_ALARM_G (1u << 2) /* QC */
#define LED_595_3MM_R   (1u << 3) /* QD */
#define LED_595_G       (1u << 4) /* QF */
#define LED_595_B       (1u << 5) /* QE */
#define LED_595_MASK (LED_595_ALARM_R | LED_595_ALARM_G | LED_595_3MM_R | LED_595_B | LED_595_G)
#define WATER_595_MOTOR_QG (1u << 6) /* QG */
#define LED_595_TEST_ON_MS 500u
#define LED_595_TEST_OFF_MS 200u

/* 沿用平台 SDK 的微秒延时，留足移位和锁存脉宽。 */
extern void rtw_udelay_os(int us);

/* 影子状态保存逻辑开关值；同一把锁保护状态和完整移位/锁存事务。 */
static MUTEX_HANDLE sg_595_lock;
static UINT8_T sg_595_outputs;

static OPERATE_RET water_595_shift(UINT8_T value)
{
    OPERATE_RET rt;
#if WATER_LED_595_ACTIVE_LOW
    value ^= LED_595_MASK;
#endif
    if (WATER_MOTOR_OFF_LEVEL == TUYA_GPIO_LEVEL_HIGH) value ^= WATER_595_MOTOR_QG;

    TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_RCK, TUYA_GPIO_LEVEL_LOW));
    /* 先发最高位，使 bit0 对应 QA；每次只在 RCK 上升沿更新并行输出。 */
    for (UINT8_T bit = 0x80u; bit != 0; bit >>= 1) {
        TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_SCK, TUYA_GPIO_LEVEL_LOW));
        TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_SER,
                            (value & bit) ? TUYA_GPIO_LEVEL_HIGH : TUYA_GPIO_LEVEL_LOW));
        rtw_udelay_os(1);
        TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_SCK, TUYA_GPIO_LEVEL_HIGH));
        rtw_udelay_os(1);
    }
    TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_SCK, TUYA_GPIO_LEVEL_LOW));
    TUYA_CALL_ERR_RETURN(tkl_gpio_write(LED_595_RCK, TUYA_GPIO_LEVEL_HIGH));
    rtw_udelay_os(1);
    /* 此时并行输出已生效；RCK 留在高电平，下次移位前再拉低。 */
    return OPRT_OK;
}

OPERATE_RET water_595_init(VOID_T)
{
    OPERATE_RET rt;
    const TUYA_GPIO_BASE_CFG_T output = {
        .mode = TUYA_GPIO_PUSH_PULL,
        .direct = TUYA_GPIO_OUTPUT,
        .level = TUYA_GPIO_LEVEL_LOW,
    };
    if (sg_595_lock != NULL) return OPRT_OK;
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_RCK, &output));
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_SCK, &output));
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_SER, &output));
    TUYA_CALL_ERR_RETURN(water_595_shift(0));
    return tal_mutex_create_init(&sg_595_lock);
}

/* 只修改指定输出位：LED 测试不影响水泵，水泵命令也不改变 LED。 */
static OPERATE_RET water_595_update(UINT8_T mask, UINT8_T bits)
{
    OPERATE_RET rt;
    if (sg_595_lock == NULL) return OPRT_RESOURCE_NOT_READY;
    TUYA_CALL_ERR_RETURN(tal_mutex_lock(sg_595_lock));
    UINT8_T next = (sg_595_outputs & ~mask) | (bits & mask);
    rt = water_595_shift(next);
    if (rt == OPRT_OK) sg_595_outputs = next;
    tal_mutex_unlock(sg_595_lock);
    return rt;
}

OPERATE_RET water_595_motor_set(BOOL_T enable)
{
    return water_595_update(WATER_595_MOTOR_QG, enable ? WATER_595_MOTOR_QG : 0u);
}

OPERATE_RET water_595_motor_get(BOOL_T *enable)
{
    OPERATE_RET rt;
    if (enable == NULL) return OPRT_INVALID_PARM;
    if (sg_595_lock == NULL) return OPRT_RESOURCE_NOT_READY;
    TUYA_CALL_ERR_RETURN(tal_mutex_lock(sg_595_lock));
    *enable = (sg_595_outputs & WATER_595_MOTOR_QG) != 0;
    tal_mutex_unlock(sg_595_lock);
    return OPRT_OK;
}

static THREAD_HANDLE sg_led_thread;
#if WATER_LED_595_BLINK_ENABLE

/* 每次只点亮一路 LED，结束后熄灭 LED，始终保留水泵状态。 */
static VOID_T led_595_test_one(UINT8_T mask, const CHAR_T *name)
{
    OPERATE_RET rt = water_595_update(LED_595_MASK, mask);
    if (rt == OPRT_OK) {
        TAL_PR_NOTICE("74HC595 test: %s", name);
        tal_system_sleep(LED_595_TEST_ON_MS);
    } else {
        TAL_PR_ERR("74HC595 test failed: %s rt=%d", name, rt);
    }
    rt = water_595_update(LED_595_MASK, 0);
    if (rt != OPRT_OK) TAL_PR_ERR("74HC595 all off failed rt=%d", rt);
    tal_system_sleep(LED_595_TEST_OFF_MS);
}

static VOID_T led_595_test_alarm_r(VOID_T)
{
    led_595_test_one(LED_595_ALARM_R, "QB LED_Alarm_R");
}

static VOID_T led_595_test_alarm_g(VOID_T)
{
    led_595_test_one(LED_595_ALARM_G, "QC LED_Alarm_G");
}

static VOID_T led_595_test_3mm_r(VOID_T)
{
    led_595_test_one(LED_595_3MM_R, "QD LED_3mm_R");
}

static VOID_T led_595_test_b(VOID_T)
{
    led_595_test_one(LED_595_B, "QE LED_B");
}

static VOID_T led_595_test_g(VOID_T)
{
    led_595_test_one(LED_595_G, "QF LED_G");
}

static VOID_T led_595_blink_task(VOID_T *arg)
{
    (void)arg;
    for (;;) {
        water_stack_monitor_poll("led595");
        /* 单测某一路时，在这里保留对应的函数调用即可。 */
        led_595_test_alarm_r();
        led_595_test_alarm_g();
        led_595_test_3mm_r();
        led_595_test_b();
        led_595_test_g();
    }
}
#else
static VOID_T led_595_status_task(VOID_T *arg)
{
    UINT8_T previous = 0xffu;
    UINT_T last_active = 0xffu, last_mqtt = 2u;
    (void)arg;
    for (;;) {
        water_stack_monitor_poll("led595");
        BOOL_T blink_on = ((UINT32_T)tal_system_get_millisecond() / 500u) % 2u == 0u;
        GW_WORK_STAT_T active = get_gw_active();
        /* get_gw_active 返回注册状态，不能用 GW_STATUS_E 回调事件判定。 */
        BOOL_T paired = active == ACTIVATED;
        BOOL_T mqtt = get_mqc_conn_stat();
        /* 仅在联网相关状态变化时打印，不随闪烁周期刷屏。 */
        if (last_active != (UINT_T)active || last_mqtt != (UINT_T)mqtt) {
            TAL_PR_NOTICE("NET_LED active=%u mqtt=%u target=%s", (UINT_T)active, (UINT_T)mqtt,
                          paired ? (mqtt ? "green-solid" : "green-blink") : "blue-blink");
            last_active = active;
            (void)water_event_log("NET active=%u mqtt=%u led=%s", (UINT_T)active, (UINT_T)mqtt,
                                  paired ? (mqtt ? "green-solid" : "green-blink") : "blue-blink");
            last_mqtt = mqtt;
        }
        UINT8_T lights = paired ? ((mqtt || blink_on) ? LED_595_G : 0u)
                                : (blink_on ? LED_595_B : 0u);
        BOOL_T removed;
        OPERATE_RET hall_rt = water_board_hall_get(&removed);
        /* 告警灯优先级：水仓未安放 > 见底 > 换芯；HALL 未知时不误判在位。 */
        if (hall_rt == OPRT_OK && removed) {
            if (blink_on) lights |= LED_595_ALARM_R;
        } else if (hall_rt == OPRT_OK && dp_low_water()) {
            lights |= LED_595_ALARM_R;
        } else if (blink_on && water_intake_filter_required()) {
            lights |= LED_595_ALARM_G;
        }
        /* 使用掩码更新 LED，仍保留水泵 QG 的输出值。 */
        if (lights != previous && water_595_update(LED_595_MASK, lights) == OPRT_OK) previous = lights;
        tal_system_sleep(100);
    }
}
#endif

OPERATE_RET water_led_595_start(VOID_T)
{
    OPERATE_RET rt;
    TUYA_CALL_ERR_RETURN(water_595_init());
    THREAD_CFG_T cfg = {
        .thrdname = "led595",
        .priority = THREAD_PRIO_1,
        .stackDepth = 2048,
    };
    if (sg_led_thread != NULL) return OPRT_OK;
#if WATER_LED_595_BLINK_ENABLE
    return tal_thread_create_and_start(&sg_led_thread, NULL, NULL, led_595_blink_task, NULL, &cfg);
#else
    return tal_thread_create_and_start(&sg_led_thread, NULL, NULL, led_595_status_task, NULL, &cfg);
#endif
}
