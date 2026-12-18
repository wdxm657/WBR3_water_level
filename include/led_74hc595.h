#ifndef WATER_LED_74HC595_H
#define WATER_LED_74HC595_H

#include "tuya_cloud_types.h"

/* 关闭后仅初始化移位寄存器并写入全灭。 */
#ifndef WATER_LED_595_BLINK_ENABLE
#define WATER_LED_595_BLINK_ENABLE 1
#endif

/* 默认 LED 高电平点亮；若板上 LED 低电平点亮，改为 1。 */
#ifndef WATER_LED_595_ACTIVE_LOW
#define WATER_LED_595_ACTIVE_LOW 0
#endif

/* 上电清屏，随后按配置启动逐灯测试任务。 */
OPERATE_RET water_led_595_start(VOID_T);

#endif
