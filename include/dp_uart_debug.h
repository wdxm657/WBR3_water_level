#ifndef WATER_LEVEL_DP_UART_DEBUG_H
#define WATER_LEVEL_DP_UART_DEBUG_H

#include "tuya_cloud_types.h"

/* 仅供 UART0 调试任务调用，组装以 LF 结束的命令。 */
VOID_T dp_uart_debug_receive(CONST BYTE_T *data, UINT_T len);

#endif
