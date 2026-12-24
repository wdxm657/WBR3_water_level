#ifndef WATER_LED_74HC595_H
#define WATER_LED_74HC595_H

#include "tuya_cloud_types.h"

/* 默认显示业务状态；置 1 改为逐灯测试，QG 不受影响。 */
#ifndef WATER_LED_595_BLINK_ENABLE
#define WATER_LED_595_BLINK_ENABLE 0
#endif

/* 默认 LED 高电平点亮；若板上 LED 低电平点亮，改为 1。 */
#ifndef WATER_LED_595_ACTIVE_LOW
#define WATER_LED_595_ACTIVE_LOW 0
#endif

/* 初始化 74HC595，并锁存 LED 全灭、水泵关闭的状态。 */
OPERATE_RET water_595_init(VOID_T);
/* QG 水泵接口；可读取最近一次成功锁存的逻辑状态。 */
OPERATE_RET water_595_motor_set(BOOL_T enable);
OPERATE_RET water_595_motor_get(BOOL_T *enable);
/* 启动状态灯任务或逐灯测试任务。 */
OPERATE_RET water_led_595_start(VOID_T);

#endif
