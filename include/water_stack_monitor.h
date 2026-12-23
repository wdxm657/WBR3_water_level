#ifndef WATER_STACK_MONITOR_H
#define WATER_STACK_MONITOR_H

#include "tal_log.h"
#include "tal_system.h"
#include "tkl_thread.h"

/* 每个线程单独记录自己的历史最小剩余栈，避免高频刷屏。 */
static inline VOID_T water_stack_monitor_poll(CONST CHAR_T *thread_name)
{
    // static UINT32_T last_log_ms;
    // UINT32_T now_ms = (UINT32_T)tal_system_get_millisecond();
    // if (last_log_ms != 0 && now_ms - last_log_ms < 5000u) return;
    // last_log_ms = now_ms;

    // TKL_THREAD_HANDLE thread = NULL;
    // UINT_T remain_bytes = 0;
    // OPERATE_RET rt = tkl_thread_get_id(&thread);
    // if (rt == OPRT_OK) rt = tkl_thread_get_watermark(thread, &remain_bytes);
    // if (rt == OPRT_OK) {
    //     TAL_PR_NOTICE("STACK_MIN thread=%s remain=%u bytes", thread_name, remain_bytes);
    // } else {
    //     TAL_PR_WARN("STACK_MIN thread=%s unavailable rt=%d", thread_name, rt);
    // }
}

#endif /* WATER_STACK_MONITOR_H */
