#include "dp_test.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "tal_uart.h"
#include "tal_log.h"

#include <stdio.h>

/* DP1：总开关，0 关 / 1 开。 */
OPERATE_RET set_power_value(INT_T value)
{
    return dp_set_and_report(WATER_DP_SWITCH, value);
}

/* DP2：出水模式，0 持续 / 1 感应。 */
OPERATE_RET set_work_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_WORK_MODE, value);
}

/* DP3：滤芯剩余天数，0～90。 */
OPERATE_RET set_remain_days(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_DAYS, value);
}

/* DP22：每次饮水量，0～2000 mL，按普通数值 DP 上报。 */
OPERATE_RET set_water_intake(INT_T value)
{
    return dp_set_and_report(WATER_DP_WATER_INTAKE, value);
}

/* DP5：勿扰开关，0 关 / 1 开。 */
OPERATE_RET set_dnd_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND, value);
}

/* DP10：剩余水量百分比，0～100。 */
OPERATE_RET set_water_left(INT_T value)
{
    return dp_set_and_report(WATER_DP_WATER_LEFT, value);
}

/* DP23：故障位图，0～0x3F。 */
OPERATE_RET set_fault_bitmap(INT_T value)
{
    return dp_set_and_report(WATER_DP_FAULT, value);
}

/* DP101：当日饮水量，0～1000000 mL。 */
OPERATE_RET set_today_intake(INT_T value)
{
    return dp_set_and_report(WATER_DP_TODAY_INTAKE, value);
}

/* DP102：剩余水量可用天数，0～360。 */
OPERATE_RET set_use_time(INT_T value)
{
    return dp_set_and_report(WATER_DP_USE_TIME, value);
}

/* DP103：近 7 天平均饮水量，0～99999 mL。 */
OPERATE_RET set_week_avg(INT_T value)
{
    return dp_set_and_report(WATER_DP_WEEK_AVG, value);
}

/* DP104：杀菌模式，传枚举下标 0～1。 */
OPERATE_RET set_uv_mode(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_MODE, value);
}

/* DP105：杀菌间隔，传枚举下标 0～4，对应 40/60/80/100/120 分钟。 */
OPERATE_RET set_uv_interval(INT_T value)
{
    return dp_set_and_report(WATER_DP_UV_INTERVAL, value);
}

/* DP106：勿扰开始时间，0～1440 分钟。 */
OPERATE_RET set_dnd_start(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_START, value);
}

/* DP107：勿扰结束时间，0～1439 分钟。 */
OPERATE_RET set_dnd_end(INT_T value)
{
    return dp_set_and_report(WATER_DP_DND_END, value);
}

/* DP109：距上次更换滤芯的天数，0～366。 */
OPERATE_RET set_filter_age(INT_T value)
{
    return dp_set_and_report(WATER_DP_FILTER_AGE, value);
}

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

VOID_T dp_test_uart_receive(CONST BYTE_T *data, UINT_T len)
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
