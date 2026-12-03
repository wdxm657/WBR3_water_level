/**
 * @file tuya_iot_diy.c
 * @brief Do It Yourself
 * @version 0.1
 * @date 2024-03-14
 * @copyright Copyright (c) 2024 Tuya Inc. All Rights Reserved.
 *
 * Permission is hereby granted, to any person obtaining a copy of this software and
 * associated documentation files (the "Software"), Under the premise of complying 
 * with the license of the third-party open source software contained in the software,
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software.
 * The above copyright notice and this permission notice shall be included
 * in all copies or substantial portions of the Software.
 * 
 */

#include "gw_intf.h"
#include "uni_log.h"
#include "tuya_iot_diy.h"
#include "base_event.h"
#include "tuya_svc_devos.h"
#if defined(ENABLE_ASTRO_TIMER) && (ENABLE_ASTRO_TIMER == 1)
#include "tuya_svc_astro_timer.h"
#endif
#if defined(ENABLE_TUYA_LAN) && (ENABLE_TUYA_LAN == 1)
#include "tuya_svc_lan.h"
#endif
#if defined(ENABLE_LOCAL_KEY_UPDATE) && (ENABLE_LOCAL_KEY_UPDATE == 1)
#include "tuya_devos_localkey_update.h"
#endif
#if defined(ENABLE_WIFI_PROTECT) && (ENABLE_WIFI_PROTECT == 1)
#include "tuya_wifi_protect.h"
#endif
#if defined(ENABLE_WIFI_SERVICE) && (ENABLE_WIFI_SERVICE == 1)
#include "tuya_wifi_link.h"
#include "netcfg_module.h"
#include "user_netcfg.h"
#include "ap_netcfg.h"
#endif
#if defined(ENABLE_BT_SERVICE) && (ENABLE_BT_SERVICE == 1)
#include "tuya_bt.h"
#endif
#include "tuya_devos_service_reg.h"
#include "wf_nw_cfg.h"

//蓝牙遥控器数据接收回调
STATIC VOID __ble_adv_cb(UCHAR_T *data_cmd, UCHAR_T data_len, UCHAR_T type, UCHAR_T *mac)
{
    if (type == 0x16) {
        tuya_debug_hex_dump("ble rc data", 16, (data_cmd + 3), (data_len - 3));
    }
}

/**
 * 监听TuyaOS初始化事件，初始化定制功能集
 */
STATIC OPERATE_RET  __diy_init_evt(VOID *data)
{
    OPERATE_RET rt = OPRT_OK;

    //1. 按需使能蓝牙能力
#if defined(ENABLE_BT_SERVICE) && (ENABLE_BT_SERVICE == 1)
#if defined(ENABLE_BT_CTRL) && (ENABLE_BT_CTRL==1)
    tuya_enable_ble_dp_ctrl(TRUE);//dp控制能力
#endif
#if defined(ENABLE_BT_TIMER) && (ENABLE_BT_TIMER==1)
    tuya_enable_ble_timer(TRUE);//蓝牙定时能力
#endif

#if defined(ENABLE_BT_ACTIVE) && (ENABLE_BT_ACTIVE==1)
    tuya_enable_ble_active(TRUE);//plug_play能力
#endif
#if defined(ENABLE_BT_REMOTE_CTRL) && (ENABLE_BT_REMOTE_CTRL==1)
    tuya_ble_reg_app_scan_adv_cb(__ble_adv_cb); //蓝牙遥控器能力
#endif
#endif

    //2. 按需使能WiFi能力
#if defined(ENABLE_WIFI_SERVICE) && (ENABLE_WIFI_SERVICE == 1)

#endif

    //3. 按需使能其他能力

    return rt;
}

/**
 * 监听TuyaOS解绑/恢复出厂事件
 */
STATIC OPERATE_RET  __diy_reset_evt(VOID *data)
{
    OPERATE_RET rt = OPRT_OK;
    GW_RESET_TYPE_E reset_type = (GW_RESET_TYPE_E)data;

#if defined(ENABLE_ASTRO_TIMER) && (ENABLE_ASTRO_TIMER == 1)
    tuya_astro_timer_reset();
#endif

    return rt;
}

/**
 * 监听TuyaOS状态切换事件，注册定制的配网方式
 */
STATIC OPERATE_RET  __diy_state_evt(VOID *data)
{
    OPERATE_RET rt = OPRT_OK;

    if ((DEVOS_STATE_E)data != DEVOS_STATE_UNREGISTERED) {//仅用于启动定制的配网方式
        return OPRT_OK;
    }

#if defined(ENABLE_BT_SERVICE) && (ENABLE_BT_SERVICE == 1)
#if defined(ENABLE_BT_NETCFG) && (ENABLE_BT_NETCFG==1)
    //bit2：1 – 支持日志采集传输；0 – 不支持。
    //bit1：1 – 支持配网阶段各状态上报；0 – 不支持。
    //bit0：1 – 支持查询 wifi 热点列表；0 – 不支持。
    tuya_enable_ble_combos(0xFFFFffff); //APP配网优化功能
    tuya_enable_ble_netcfg(TRUE);//蓝牙配网能力
#endif
#endif

    return rt;
}

OPERATE_RET __ty_netcfg_reg(void *data)
{
    OPERATE_RET rt = OPRT_OK;
    GW_WF_START_MODE mode = WF_START_SMART_AP_CONCURRENT;

    // 注册AP配网服务
    // tuya_devos_service_reg(SERVICE_REG_NETCFG_AP, ap_netcfg_init, (VOID *)mode);

    // 注册ez配网服务
    tuya_devos_service_reg(SERVICE_REG_NETCFG_EZ, smart_netcfg_init, (VOID *)mode);

    // 注册ffs配网服务
    // tuya_devos_service_reg(SERVICE_REG_NETCFG_FFS, ffs_netcfg_init, (VOID *)start_mode);

    // 注册闪电配网服务
    // tuya_devos_service_reg(SERVICE_REG_NETCFG_PEGASUS, pegasus_netcfg_init, (VOID *)start_mode);

    return rt;
}

/**
 * @brief Initialize the DIY mode for Tuya IoT devices.
 * 
 * This function initializes the DIY mode for Tuya IoT devices, allowing developers
 * to customize and integrate additional functionalities. It sets up the necessary
 * context for DIY operations.
 * 
 * @param ctx Pointer to the context structure for DIY mode operations.
 *            @see DIY_CTX_T for details.
 * 
 * @return OPRT_OK on success. Others on error, please refer to tuya_error_code.h
 */
OPERATE_RET tuya_iot_diy_init(DIY_CTX_T *ctx)
{
    OPERATE_RET rt = OPRT_OK;
    devos_init_t init_param = {0};

    // 1. 注册服务
    #if defined(ENABLE_TUYA_LAN) && (ENABLE_TUYA_LAN == 1)
        rt = tuya_devos_service_reg(SERVICE_REG_WIFI | SERVICE_REG_WIRED, tuya_svc_lan_init, NULL);
    #endif
    #if defined(ENABLE_WIFI_PROTECT) && (ENABLE_WIFI_PROTECT == 1)
        rt += tuya_devos_service_reg(SERVICE_REG_WIFI_PROTECT, tuya_wifi_protect_init, NULL);
    #endif
    #if defined(ENABLE_ASTRO_TIMER) && (ENABLE_ASTRO_TIMER == 1)
        rt += tuya_devos_service_reg(SERVICE_REG_CLOUD_ASTRO_TIMER, tuya_astro_timer_init, NULL);
    #endif
    #if defined(ENABLE_LOCAL_KEY_UPDATE) && (ENABLE_LOCAL_KEY_UPDATE == 1)
        rt += tuya_devos_service_reg(SERVICE_REG_CLOUD, tuya_localkey_update_init, NULL);
    #endif

    // 2. 订阅TuyaOS通用流程事件
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_NETCFG_BEGIN, "pre_app_handle", __ty_netcfg_reg, 0));
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_INIT, "api.diy", __diy_init_evt, SUBSCRIBE_TYPE_ONETIME));
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_RESET, "api.diy", __diy_reset_evt, SUBSCRIBE_TYPE_ONETIME));
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_DEVOS_STATE_CHANGE, "api.diy", __diy_state_evt, SUBSCRIBE_TYPE_ONETIME));

    // 3. 向TuyaOS注册网络连接
#if defined(ENABLE_WIFI_SERVICE) && (ENABLE_WIFI_SERVICE == 1)
    rt = tuya_svc_wifi_init((TUYA_WIFI_CFG_PARAM ){GWCM_OLD, WF_START_SMART_AP_CONCURRENT, FALSE});
    if (OPRT_SVC_WIFI_NEED_FACTORY_RESET == rt) {
        init_param.factory_reset = TRUE;
    }
#endif
#if defined(ENABLE_BT_SERVICE) && (ENABLE_BT_SERVICE == 1)
    // TUYA_CALL_ERR_RETURN(tuya_svc_bt_init_raw());
#endif

    // 4. 设置运行参数
    gw_register_cbs(ctx->cbs); //注册TuyaOS运行时回调

    if(ctx->precaution) { //使能TuyaOS防误触功能
        //该功能与WiFi防误触互斥，即 GW_WF_CFG_MTHD_SEL 只能选择 GWCM_OLD
        tuya_svc_devos_set_auto_recover(10, 60);
    }

    // 5. 启动配网
    GW_WORK_STAT_MAG_S gw_wsm = {0};
    TUYA_CALL_ERR_RETURN(wd_gw_wsm_read(&gw_wsm));
    TUYA_CALL_ERR_RETURN(tuya_iot_netcfg_init(WF_START_SMART_AP_CONCURRENT, &gw_wsm));

    // 6. 启动TuyaOS
    init_param.abi = GW_VIRTUAL;
    init_param.tp = DEV_NM_ATH_SNGL;
    init_param.firmware_key = ctx->firmware_key;
    init_param.product_key = ctx->product_key;
    init_param.sw_ver = ctx->sw_ver;
    init_param.attr_num = ctx->attr_num;
    init_param.attrs = ctx->attrs;
    TUYA_CALL_ERR_RETURN(tuya_svc_devos_init(&init_param));

    return rt;
}

/**
 * @brief Unbinding and factory reset are two common methods used for TUYA
 * IoT devices, each with distinct meanings and impacts:
 *
 * Unbinding is usually done to change the device's binding relationship,
 * allowing it to be associated with a new account, platform, or network,
 * without affecting the device's stored data and configurations.
 *
 * Factory reset, on the other hand, resets the device to its factory state,
 * erasing all user data and settings, which may result in the device
 * losing its association with a specific account, platform, or network.
 *
 * In practical terms, unbinding and factory reset often involve different
 * steps and consequences, so users should clarify their needs and proceed
 * with caution before performing either operation.
 * 
 * @param factory_reset Flag indicating whether to perform a factory reset.
 *  - TRUE: Perform a factory reset, restoring the device to its original factory state.
 *  - FALSE: Only unbind without performing a factory reset.
 *
 * @return OPRT_OK on success. Others on error, please refer to tuya_error_code.h
 */
OPERATE_RET tuya_iot_diy_unactive(BOOL_T factory_reset)
{
    OPERATE_RET rt = OPRT_OK;
    GW_RESET_S rst = {GRT_LOCAL, FALSE};

    if(factory_reset) {
        rt = gw_unregister(&rst);
    } else {
        rt = gw_unactive(&rst);
    }

    return rt;
}
