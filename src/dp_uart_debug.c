#include "dp_uart_debug.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "tal_uart.h"
#include "tal_log.h"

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
    CONST CHAR_T *arg = line + 3;
    INT_T id, value;
    CHAR_T reply[48];
    OPERATE_RET rt;

    if (strncmp(line, "DP ", 3) != 0 ||
        !parse_uart_number(&arg, &id) || id < 1 || id > 255 || *arg != ' ' ||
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
