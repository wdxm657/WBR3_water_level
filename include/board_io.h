#ifndef WATER_BOARD_IO_H
#define WATER_BOARD_IO_H

#include "tuya_cloud_types.h"

/* WBR3 原理图中的 A_x 对应 RTL8720CF 的 PAx，不是模块焊盘编号。 */
#define WATER_UV_CON_PIN    TUYA_GPIO_NUM_11
#define WATER_HALL_PIN      TUYA_GPIO_NUM_2
#define WATER_RADAR_O_PIN   TUYA_GPIO_NUM_7
#define WATER_K1_PIN        TUYA_GPIO_NUM_12

/* 默认按高电平有效的驱动电路处理；若后级反相，改为 HIGH。 */
#ifndef WATER_MOTOR_OFF_LEVEL
#define WATER_MOTOR_OFF_LEVEL TUYA_GPIO_LEVEL_LOW
#endif
#ifndef WATER_UV_OFF_LEVEL
#define WATER_UV_OFF_LEVEL TUYA_GPIO_LEVEL_LOW
#endif

/* 初始化板载 IO，电机和 UV 默认关闭；K1 由 app_key 模块配置。 */
OPERATE_RET water_board_io_init(VOID_T);

/* TRUE 开启、FALSE 关闭；水泵使用 74HC595 QG，UV 使用 MCU GPIO。 */
OPERATE_RET water_board_motor_set(BOOL_T enable);
OPERATE_RET water_board_uv_set(BOOL_T enable);
/* 发布即时有效水位（单位 0.01%）；仅雷达结束的结算帧携带触发标记。 */
VOID_T water_board_uv_sample(UINT16_T level, UINT32_T tank_epoch, BOOL_T radar_event);
/* 只读取 HALL，避免自动标定逻辑依赖雷达 O 是否初始化成功。 */
OPERATE_RET water_board_hall_get(BOOL_T *hall);
/* 读取当前 IO 状态；输入读取失败时返回对应错误。 */
OPERATE_RET water_board_io_get_status(BOOL_T *hall, BOOL_T *radar, BOOL_T *motor, BOOL_T *uv);

/* 默认由 APP 业务接管水泵；仅台架调试时可设为 1，恢复 UART0 直控。 */
#ifndef WATER_MOTOR_UART_DIRECT_DEBUG
#define WATER_MOTOR_UART_DIRECT_DEBUG 0
#endif

/* 结算票据由 IO 任务发布，采样任务确认；失效世代变化时丢弃旧基准。 */
UINT32_T water_board_tank_epoch(VOID_T);
UINT32_T water_board_intake_epoch(VOID_T);
/* 标定会让标定前的水位和已锁定的饮水基线同时失效。 */
UINT32_T water_board_intake_invalidate(VOID_T);
VOID_T water_board_intake_sample(UINT16_T level, UINT32_T epoch);
UINT16_T water_board_intake_before(UINT32_T ticket, UINT32_T epoch);
UINT32_T water_board_intake_ticket(VOID_T);
VOID_T water_board_intake_ack(UINT32_T ticket);
BOOL_T water_board_intake_allowed(VOID_T);

/* 共用任务每 50 ms 采样 HALL/雷达，并执行水泵状态机。 */
OPERATE_RET water_board_input_start(VOID_T);

#endif
