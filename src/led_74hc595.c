#include "led_74hc595.h"
#include "tal_log.h"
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
#define LED_595_B       (1u << 4) /* QE */
#define LED_595_G       (1u << 5) /* QF */
#define LED_595_MASK (LED_595_ALARM_R | LED_595_ALARM_G | LED_595_3MM_R | LED_595_B | LED_595_G)
#define LED_595_TEST_ON_MS 500u
#define LED_595_TEST_OFF_MS 200u

/* 沿用平台 SDK 的微秒延时，留足移位和锁存脉宽。 */
extern void rtw_udelay_os(int us);

static OPERATE_RET led_595_write(UINT8_T leds_on)
{
    OPERATE_RET rt;
    UINT8_T value = leds_on & LED_595_MASK;
#if WATER_LED_595_ACTIVE_LOW
    value ^= LED_595_MASK;
#endif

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
    return tkl_gpio_write(LED_595_RCK, TUYA_GPIO_LEVEL_LOW);
}

#if WATER_LED_595_BLINK_ENABLE
static THREAD_HANDLE sg_led_thread;

/* 每次锁存仅置位一路，点亮结束后清屏，便于辨认下一路。 */
static VOID_T led_595_test_one(UINT8_T mask, const CHAR_T *name)
{
    OPERATE_RET rt = led_595_write(mask);
    if (rt == OPRT_OK) {
        TAL_PR_NOTICE("74HC595 test: %s", name);
        tal_system_sleep(LED_595_TEST_ON_MS);
    } else {
        TAL_PR_ERR("74HC595 test failed: %s rt=%d", name, rt);
    }
    rt = led_595_write(0);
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
#endif

OPERATE_RET water_led_595_start(VOID_T)
{
    OPERATE_RET rt;
    const TUYA_GPIO_BASE_CFG_T output = {
        .mode = TUYA_GPIO_PUSH_PULL,
        .direct = TUYA_GPIO_OUTPUT,
        .level = TUYA_GPIO_LEVEL_LOW,
    };
#if WATER_LED_595_BLINK_ENABLE
    THREAD_CFG_T cfg = {
        .thrdname = "led595",
        .priority = THREAD_PRIO_1,
        .stackDepth = 2048,
    };
    if (sg_led_thread != NULL) return OPRT_OK;
#endif
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_RCK, &output));
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_SCK, &output));
    TUYA_CALL_ERR_RETURN(tkl_gpio_init(LED_595_SER, &output));
    TUYA_CALL_ERR_RETURN(led_595_write(0));
#if WATER_LED_595_BLINK_ENABLE
    return tal_thread_create_and_start(&sg_led_thread, NULL, NULL, led_595_blink_task, NULL, &cfg);
#else
    return OPRT_OK;
#endif
}
