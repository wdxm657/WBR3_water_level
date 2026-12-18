#ifndef WATER_BOARD_IO_H
#define WATER_BOARD_IO_H

#include "tuya_cloud_types.h"

/* WBR3 原理图中的 A_x 对应 RTL8720CF 的 PAx，不是模块焊盘编号。 */
#define WATER_MOTOR_CON_PIN TUYA_GPIO_NUM_7
#define WATER_UV_CON_PIN    TUYA_GPIO_NUM_11
#define WATER_HALL_PIN      TUYA_GPIO_NUM_2
#define WATER_RADAR_O_PIN   TUYA_GPIO_NUM_16
#define WATER_K1_PIN        TUYA_GPIO_NUM_12

/* 默认按高电平有效的驱动电路处理；若后级反相，改为 HIGH。 */
#ifndef WATER_MOTOR_OFF_LEVEL
#define WATER_MOTOR_OFF_LEVEL TUYA_GPIO_LEVEL_LOW
#endif
#ifndef WATER_UV_OFF_LEVEL
#define WATER_UV_OFF_LEVEL TUYA_GPIO_LEVEL_LOW
#endif

/* 初始化开关输出和检测输入，不启动执行器或按键任务。 */
OPERATE_RET water_board_io_init(VOID_T);

#endif
