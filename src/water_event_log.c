#include "water_event_log.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "tal_log.h"
#include "tal_queue.h"
#include "tal_system.h"
#include "tal_time_service.h"
#include "tuya_iot_com_api.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define WATER_EVENT_QUEUE_DEPTH 24u
#define WATER_EVENT_SEND_INTERVAL_MS 5000u
#define WATER_EVENT_RETRY_LIMIT 3u

typedef struct {
    UINT32_T stamp;
    CHAR_T text[WATER_EVENT_LOG_BYTES];
} WATER_EVENT_T;

static QUEUE_HANDLE sg_event_queue;
static UINT32_T sg_lost;

OPERATE_RET water_event_log_init(VOID_T)
{
    if (sg_event_queue) return OPRT_OK;
    return tal_queue_create_init(&sg_event_queue, sizeof(WATER_EVENT_T), WATER_EVENT_QUEUE_DEPTH);
}

OPERATE_RET water_event_log(CONST CHAR_T *format, ...)
{
    if (!format) return OPRT_INVALID_PARM;
    if (!sg_event_queue) return OPRT_RESOURCE_NOT_READY;
    WATER_EVENT_T event = {0};
    UINT32_T up = (UINT32_T)tal_system_get_millisecond() / 1000u;
    if (tal_time_check_time_sync() == OPRT_OK) event.stamp = (UINT32_T)tal_time_get_posix();
    /* UTC 时间未同步时保留启动秒数；离线补报仍用事件发生时的时间戳。 */
    int n = snprintf(event.text, sizeof(event.text), "t=%u up=%u ", event.stamp, up);
    if (n < 0 || (unsigned)n >= sizeof(event.text)) return OPRT_COM_ERROR;
    va_list args;
    va_start(args, format);
    int len = vsnprintf(event.text + n, sizeof(event.text) - (unsigned)n, format, args);
    va_end(args);
    if (len < 0) return OPRT_INVALID_PARM;
    if ((unsigned)len >= sizeof(event.text) - (unsigned)n)
        event.text[sizeof(event.text) - 2u] = '~';
    OPERATE_RET rt = tal_queue_post(sg_event_queue, &event, 0);
    if (rt != OPRT_OK) (void)__atomic_add_fetch(&sg_lost, 1u, __ATOMIC_RELAXED);
    return rt;
}

VOID_T water_event_log_poll(VOID_T)
{
    static WATER_EVENT_T pending;
    static UINT32_T last_ms, attempts, reported_lost;
    static BOOL_T sent, have_pending;
    if (!sg_event_queue || dp_reports_paused() || !get_mqc_conn_stat()) return;
    UINT32_T now = (UINT32_T)tal_system_get_millisecond();
    if (sent && now - last_ms < WATER_EVENT_SEND_INTERVAL_MS) return;
    if (!have_pending) {
        if (tal_queue_fetch(sg_event_queue, &pending, 0) == OPRT_OK) {
            have_pending = TRUE;
        } else {
            UINT32_T lost = __atomic_load_n(&sg_lost, __ATOMIC_RELAXED);
            if (lost != reported_lost) {
                reported_lost = lost;
                (void)water_event_log("LOG_LOSS total=%u", lost);
            }
            return;
        }
    }
    if (dp_reports_paused()) return;
    TY_OBJ_DP_S dp = { .dpid = WATER_DP_EVENT_LOG, .type = PROP_STR, .time_stamp = pending.stamp };
    dp.value.dp_str = pending.text;
    /* 独立事件：只在 DP 线程发送，不参加快照；一轮最多一次，失败不长期阻塞队列。 */
    last_ms = now;
    sent = TRUE;
    OPERATE_RET rt = dev_report_dp_stat_sync_extend(NULL, &dp, 1, 2u, FALSE);
    if (rt == OPRT_OK) {
        TAL_PR_DEBUG("DP199 TX %s", pending.text);
    } else if (++attempts < WATER_EVENT_RETRY_LIMIT) {
        TAL_PR_DEBUG("DP199 retry attempt=%u rt=%d", attempts, rt);
        return;
    } else {
        TAL_PR_WARN("DP199 dropped rt=%d %s", rt, pending.text);
        /* 丢失摘要本身失败时不再制造丢失摘要。 */
        if (!strstr(pending.text, " LOG_LOSS ")) (void)__atomic_add_fetch(&sg_lost, 1u, __ATOMIC_RELAXED);
    }
    attempts = 0;
    have_pending = FALSE;
}
