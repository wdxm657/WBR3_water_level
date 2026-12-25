/**
 * @file app_key.c
 * @author www.tuya.com
 * @brief app_key module is used to 
 * @version 0.1
 * @date 2022-10-28
 *
 * @copyright Copyright (c) tuya.inc 2022
 *
 */

#include "water_event_log.h"
#include "tkl_gpio.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_thread.h"
#ifdef ENABLE_WIFI_SERVICE
#include "tuya_iot_wifi_api.h"
#else
#include "tuya_iot_base_api.h"
#endif
#include "app_key.h"
#include "dp_process.h"
#include "water_stack_monitor.h"

/***********************************************************
************************macro define************************
***********************************************************/
#define LONG_PRESS_MS 5000u /* 长按 5 秒解绑，不执行应用层恢复出厂。 */

/***********************************************************
***********************typedef define***********************
***********************************************************/


/***********************************************************
********************function declaration********************
***********************************************************/


/***********************************************************
***********************variable define**********************
***********************************************************/
STATIC TUYA_GPIO_NUM_E sg_key_pin_id=0;

/***********************************************************
***********************function define**********************
***********************************************************/

/**
 * @brief key thread task, judge whether the key is pressed, long or short press
 *
 * @param[in] args: Parameters when the task is created
 * 
 * @return none
 */
STATIC VOID_T app_key_task(VOID_T *args)
{
    BOOL_T stable_pressed = FALSE, last_raw = FALSE, long_fired = FALSE;
    UINT32_T raw_since = 0, pressed_since = 0;
    (void)args;
    for (;;) {
        water_stack_monitor_poll("key_task");
        TUYA_GPIO_LEVEL_E level;
        if (tkl_gpio_read(sg_key_pin_id, &level) == OPRT_OK) {
            BOOL_T raw = level == TUYA_GPIO_LEVEL_LOW;
            UINT32_T now = (UINT32_T)tal_system_get_millisecond();
            if (raw != last_raw) {
                last_raw = raw;
                raw_since = now;
            }
            /* 按下与松开均消抖；长按只触发一次，不再补发短按。 */
            if (raw != stable_pressed && now - raw_since >= 30u) {
                stable_pressed = raw;
                if (raw) {
                    pressed_since = raw_since;
                    long_fired = FALSE;
                } else if (!long_fired) {
                    OPERATE_RET rt = dp_toggle_work_mode();
                    if (rt != OPRT_OK) TAL_PR_WARN("K1 mode enqueue failed rt=%d", rt);
                }
            }
            if (stable_pressed && raw && !long_fired && now - pressed_since >= LONG_PRESS_MS) {
                long_fired = TRUE;
                TAL_PR_NOTICE("K1 long press: unbind");
                (void)water_event_log("K1_LONG action=unbind");
#ifdef ENABLE_WIFI_SERVICE
                OPERATE_RET rt = tuya_iot_wf_gw_unactive();
#else
                OPERATE_RET rt = tuya_iot_gw_unactive();
#endif
                if (rt != OPRT_OK) TAL_PR_ERR("K1 unbind failed rt=%d", rt);
            }
        }
        tal_system_sleep(15);
    }
}

/**
 * @brief key gpio init, creat key thread
 *
 * @param[in] pin_id: key pin id
 * 
 * @return none
 */
VOID_T app_key_init(TUYA_GPIO_NUM_E pin_id)
{
    OPERATE_RET rt = OPRT_OK;

    /* init key gpio */
    TUYA_GPIO_BASE_CFG_T key_cfg = {
        .mode = TUYA_GPIO_PULLUP,
        .direct = TUYA_GPIO_INPUT,
        .level = TUYA_GPIO_LEVEL_HIGH
    };
    TUYA_CALL_ERR_LOG(tkl_gpio_init(pin_id, &key_cfg));
    sg_key_pin_id = pin_id;

    /* start key thread */
    THREAD_HANDLE key_task_handle;
    THREAD_CFG_T thread_cfg = {
        .thrdname = "key_task",
        .priority = THREAD_PRIO_6,
        .stackDepth = 4096
    };
    TUYA_CALL_ERR_LOG(tal_thread_create_and_start(&key_task_handle, NULL, NULL, app_key_task, NULL, &thread_cfg));

    return;
}
