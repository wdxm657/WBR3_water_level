#include "dp_uart_debug.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "mc1081.h"
#include "water_level_algorithm.h"
#include "tal_uart.h"
#include "tal_log.h"
#include "board_io.h"

#include <stdio.h>
#include <string.h>

/* 上位机协议：DP <编号> <十进制值>\n，兼容 CRLF。 */
STATIC VOID_T uart_reply(CONST CHAR_T *reply)
{
    UINT_T len = (UINT_T)strlen(reply);
    INT_T written = tal_uart_write(TUYA_UART_NUM_0, (CONST BYTE_T *)reply, len);
    /* 在日志串口记录发送结果，便于区分协议问题和 UART0 回程接线问题。 */
    if (written != (INT_T)len) {
        TAL_PR_WARN("TEST UART0 TX incomplete: %d/%u", written, len);
    } else {
        TAL_PR_DEBUG("TEST UART0 TX bytes=%u", len);
    }
}

/* 仅解析协议规定的十进制非负整数，累加前检查溢出。 */
STATIC BOOL_T parse_uart_number(CONST CHAR_T **cursor, INT_T *value)
{
    CONST CHAR_T *p = *cursor;
    INT_T number = 0;

    while (*p == ' ') {
        ++p;
    }
    if (*p < '0' || *p > '9') {
        return FALSE;
    }
    do {
        INT_T digit = *p - '0';
        if (number > (INT32_MAX - digit) / 10) {
            return FALSE;
        }
        number = number * 10 + digit;
        ++p;
    } while (*p >= '0' && *p <= '9');
    *cursor = p;
    *value = number;
    return TRUE;
}

STATIC VOID_T handle_uart_command(CONST CHAR_T *line)
{
    CONST CHAR_T *arg;
    if (strcmp(line, "IO STATUS") == 0) {
        BOOL_T hall, radar, motor, uv;
        CHAR_T status_reply[80];
        OPERATE_RET status_rt = water_board_io_get_status(&hall, &radar, &motor, &uv);
        if (status_rt != OPRT_OK) {
            snprintf(status_reply, sizeof(status_reply), "ERR IO STATUS %d\r\n", status_rt);
        } else {
            snprintf(status_reply, sizeof(status_reply),
                     "OK IO STATUS HALL=%u RADAR=%u MOTOR=%u UV=%u\r\n",
                     hall ? 1u : 0u, radar ? 1u : 0u, motor ? 1u : 0u, uv ? 1u : 0u);
        }
        uart_reply(status_reply);
        return;
    }
    /* 默认不允许调试命令绕过自动水泵逻辑；UV 仍可直接调试。 */
    if (strncmp(line, "IO MOTOR ", 9) == 0 || strncmp(line, "IO UV ", 6) == 0) {
        BOOL_T motor = strncmp(line, "IO MOTOR ", 9) == 0;
        CONST CHAR_T *value_text = line + (motor ? 9 : 6);
        OPERATE_RET io_rt;
        CHAR_T io_reply[48];
        if ((strcmp(value_text, "0") != 0) && (strcmp(value_text, "1") != 0)) {
            uart_reply("ERR IO VALUE\r\n");
            return;
        }
#if !WATER_MOTOR_UART_DIRECT_DEBUG
        if (motor) {
            uart_reply("ERR IO MOTOR APP_CONTROLLED\r\n");
            return;
        }
#endif
        BOOL_T enable = (*value_text == '1');
        io_rt = motor ? water_board_motor_set(enable) : water_board_uv_set(enable);
        if (io_rt == OPRT_OK) {
            snprintf(io_reply, sizeof(io_reply), "OK IO %s %u\r\n",
                     motor ? "MOTOR" : "UV", enable ? 1u : 0u);
        } else {
            snprintf(io_reply, sizeof(io_reply), "ERR IO %s %d\r\n",
                     motor ? "MOTOR" : "UV", io_rt);
        }
        uart_reply(io_reply);
        return;
    }
    /* 标定不依赖 MQTT，由 MC1081 采样任务执行。QUEUED 不代表标定成功。 */
    BOOL_T empty = strcmp(line, "WATER_LEVEL_EMPTY_PF") == 0;
    if (empty || strcmp(line, "WATER_LEVEL_FULL_PF") == 0) {
#if WATER_MC1081_ENABLE
        if (!water_level_request_calibration(empty ? WATER_LEVEL_CAL_EMPTY : WATER_LEVEL_CAL_FULL)) {
            uart_reply("ERR CAL BUSY\r\n");
        } else {
            uart_reply(empty ? "OK WATER_LEVEL_EMPTY_PF QUEUED\r\n"
                             : "OK WATER_LEVEL_FULL_PF QUEUED\r\n");
        }
#else
        uart_reply("ERR CAL DISABLED\r\n");
#endif
        return;
    }
    if (strncmp(line, "DP ", 3) != 0) {
        uart_reply("ERR FORMAT\r\n");
        return;
    }
    arg = line + 3;
    INT_T id, value;
    CHAR_T reply[48];
    OPERATE_RET rt;

    if (!parse_uart_number(&arg, &id) || id < 1 || id > 255 || *arg != ' ' ||
        !parse_uart_number(&arg, &value) || *arg != '\0') {
        uart_reply("ERR FORMAT\r\n");
        return;
    }
    if (!get_mqc_conn_stat()) {
        uart_reply("ERR OFFLINE\r\n");
        return;
    }
    /* 所有可直接设值的 DP 统一走 dp_set_and_report；DP110 仍由 App 触发。 */
    rt = dp_set_and_report((WATER_DP_ID_E)id, value);
    if (rt == OPRT_OK) {
        snprintf(reply, sizeof(reply), "OK DP %d %d\r\n", id, value);
    } else {
        snprintf(reply, sizeof(reply), "ERR DP %d %d\r\n", id, rt);
    }
    uart_reply(reply);
}

VOID_T dp_uart_debug_receive(CONST BYTE_T *data, UINT_T len)
{
    STATIC CHAR_T line[48];
    STATIC UINT_T used;
    STATIC BOOL_T invalid;
    UINT_T i;

    /* 一次读取可能是半条命令，也可能包含几条命令。遇到无效字节或超长行时，
     * 丢弃整条命令，直到下一个换行符再恢复接收。
     */
    for (i = 0; i < len; ++i) {
        BYTE_T ch = data[i];
        if (ch == '\n') {
            if (invalid) {
                uart_reply("ERR FORMAT\r\n");
            } else if (used != 0) {
                if (line[used - 1] == '\r') {
                    --used;
                }
                line[used] = '\0';
                if (used != 0) {
                    handle_uart_command(line);
                }
            }
            used = 0;
            invalid = FALSE;
        } else if (!invalid) {
            if (used == sizeof(line) - 1 || (ch != '\r' && (ch < ' ' || ch > '~'))) {
                invalid = TRUE;
            } else {
                line[used++] = (CHAR_T)ch;
            }
        }
    }
}
