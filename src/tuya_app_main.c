/**
 * @file tuya_app_main.c
 * @author www.tuya.com
 * @brief tuya_app_main module is used to 
 * @version 0.1
 * @date 2022-10-28
 *
 * @copyright Copyright (c) tuya.inc 2022
 *
 */

#include "water_event_log.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tuya_cloud_types.h"
#include "tuya_svc_netmgr.h"
#if defined(ENABLE_WIFI_SERVICE) && (ENABLE_WIFI_SERVICE == 1)
#include "tuya_iot_wifi_api.h"
#endif
#if defined(ENABLE_WIRED) && (ENABLE_WIRED == 1)
#include "tuya_iot_base_api.h"
#endif
#include "tuya_iot_com_api.h"
#include "tuya_ws_db.h"

#include "tal_system.h"
#include "tal_thread.h"
#include "tal_log.h"
#include "base_event.h"
#include "mf_test.h"
#include "mqc_app.h"
#if defined(ENABLE_LWIP) && (ENABLE_LWIP == 1)
#include "lwip_init.h"
#endif

#include "tal_uart.h"
#include "dp_process.h"
#include "board_io.h"
#include "app_key.h"
#include "led_74hc595.h"
#include "mc1081.h"
#include "water_stack_monitor.h"
#include "water_app_store.h"

/***********************************************************
************************macro define************************
***********************************************************/

#define PID         "ltglw5kpmemdhndq"
#define UUID        "uuidfbdc62582ce50d78"
#define AUTHKEY     "dsxRffK3cRgxC1qMEzGyKMZbQDAeDtwx"

/* The registration code here does not work, you need to apply for a new one.
 * https://developer.tuya.com/cn/docs/iot/lisence-management?id=Kb4qlem97idl0
 */
// #define UUID     "f998xxxxxxxx2409"
// #define AUTHKEY  "WEHAxxxxxxxxxxxxxxxxxxxxxxxxVVkf"

/* network button, LED pin */

/* 1：独占 UART0 做连续接收测试，跳过 MF；0：恢复原有 MF 初始化流程。 */
#ifndef APP_UART0_TEST_ENABLE
#define APP_UART0_TEST_ENABLE 1
#endif

#if APP_UART0_TEST_ENABLE
#include "dp_uart_debug.h"
#endif

/***********************************************************
***********************typedef define***********************
***********************************************************/


/***********************************************************
********************function declaration********************
***********************************************************/
extern void tuya_ble_enable_debug(bool enable);

/***********************************************************
***********************variable define**********************
***********************************************************/
/* app thread handle */
STATIC THREAD_HANDLE ty_app_thread = NULL;

/***********************************************************
***********************function define**********************
***********************************************************/
// output qrcode when ENABLE_QRCODE_ACTIVE == 1 && ENABLE_WIFI_QRCODE == 0
#if (defined(ENABLE_QRCODE_ACTIVE) && (ENABLE_QRCODE_ACTIVE == 1)) && (!(defined(ENABLE_WIFI_QRCODE) && (ENABLE_WIFI_QRCODE == 1)))
// qrcode打印
extern INT_T qrcode_exec(INT_T argc, CHAR_T **argv);
STATIC INT_T __qrcode_printf(CHAR_T *msg)
{
    CHAR_T *qrcode_argv[] = {
        "qrcode_exec", "-m", "3", "-t", "ansiutf8", msg
    };

    return qrcode_exec(sizeof(qrcode_argv)/sizeof(qrcode_argv[0]), qrcode_argv);
}

// TuyaOS获取到短链接之后调用此接口输出qrcode打印
STATIC VOID __qrcode_active_shourturl_cb(CONST CHAR_T *shorturl)
{
    if (NULL == shorturl) {
        return;
    }

    TAL_PR_DEBUG("shorturl : %s", shorturl);
    ty_cJSON *item = ty_cJSON_Parse(shorturl);
    __qrcode_printf(ty_cJSON_GetObjectItem(item, "shortUrl")->valuestring);
    ty_cJSON_Delete(item);

    return;
}
#endif

/**
 * @brief SOC device upgrade entry
 *
 * @param[in] fw: firmware info
 *
 * @return OPRT_OK on success. Others on error, please refer to "tuya_error_code.h".
 */
STATIC OPERATE_RET __soc_dev_rev_upgrade_info_cb(IN CONST FW_UG_S *fw)
{
    TAL_PR_DEBUG("SOC Rev Upgrade Info");
    TAL_PR_DEBUG("fw->tp:%d", fw->tp);
    TAL_PR_DEBUG("fw->fw_url:%s", fw->fw_url);
    TAL_PR_DEBUG("fw->fw_hmac:%s", fw->fw_hmac);
    TAL_PR_DEBUG("fw->sw_ver:%s", fw->sw_ver);
    TAL_PR_DEBUG("fw->file_size:%u", fw->file_size);

    return OPRT_OK;
}

/**
 * @brief SOC device cloud state change callback
 *
 * @param[in] status: current status
 *
 * @return none
 */
STATIC VOID_T __soc_dev_status_changed_cb(IN CONST GW_STATUS_E status)
{
    TAL_PR_DEBUG("SOC TUYA-Cloud Status:%d", status);
    return;
}


/**
 * @brief SOC device DP query entry
 *
 * @param[in] dp_qry: DP query list
 *
 * @return none
 */
STATIC VOID_T __soc_dev_dp_query_cb(IN CONST TY_DP_QUERY_S *dp_qry)
{
    /* 只处理本机 SoC 的查询；cid 非空表示子设备。 */
    if (dp_qry == NULL || dp_qry->cid != NULL) {
        return;
    }
    dp_query_process(dp_qry->dpid, dp_qry->cnt);
}

/**
 * @brief SOC device format command data delivery entry
 *
 * @param[in] dp: obj dp info
 *
 * @return none
 */
STATIC VOID_T __soc_dev_obj_dp_cmd_cb(IN CONST TY_RECV_OBJ_DP_S *dp)
{

    /* cmd_tp 区分 LAN、MQTT 和蓝牙；能收到 DP 不等于 MQTT 在线。 */
    if (dp == NULL || dp->dps_cnt == 0) return;
    TAL_PR_DEBUG("SOC Rev DP Obj Cmd dpid:%d CNT:%u cmd_tp=%u mqtt=%u",
                 dp->dps->dpid, dp->dps_cnt, (UINT_T)dp->cmd_tp, (UINT_T)get_mqc_conn_stat());

    /* 回调只转发；校验、状态更新和回报由 DP 模块负责。 */
    dp_obj_process(dp->dps, dp->dps_cnt);

    return;
}

/**
 * @brief SOC device transparently transmits command data delivery entry
 *
 * @param[in] dp: raw dp info
 *
 * @return none
 */
STATIC VOID_T __soc_dev_raw_dp_cmd_cb(IN CONST TY_RECV_RAW_DP_S *dp)
{
    TAL_PR_DEBUG("SOC Rev DP Raw Cmd t1:%d t2:%d dpid:%d len:%u", dp->cmd_tp, dp->dtt_tp, dp->dpid, dp->len);

    /* Raw DP 按实际字节长度转发，不按字符串处理。 */
    dp_raw_process(dp->dpid, dp->data, dp->len);

    return;
}

/**
 * @brief  app process when device reset 
 *
 * @param[in] type: gateway reset type
 *
 * @return none
 */
STATIC VOID_T __soc_dev_reset_inform_cb(GW_RESET_TYPE_E type)
{
    TAL_PR_DEBUG("reset type %d", type);
    if (type == GW_REMOTE_UNACTIVE || type == GW_LOCAL_UNACTIVE ||
        type == GW_LOCAL_RESET_FACTORY || type == GW_REMOTE_RESET_FACTORY ||
        type == GW_RESET_DATA_FACTORY) {
        /* APP 解绑和 K1 解绑共用 SDK 回调；同步清理后让 SDK 正常重启。 */
        OPERATE_RET rt = water_app_store_reset();
        TAL_PR_NOTICE("APP unbind cleanup type=%d rt=%d", type, rt);
    }

    return;
}

/**
 * @brief SOC external network status change callback
 * 
 * @param[in/out] data 
 * @return STATIC 
 */
STATIC OPERATE_RET __soc_dev_net_status_cb(VOID *data)
{
    STATIC BOOL_T s_syn_all_status = FALSE;
    OPERATE_RET rt;

    if (!tuya_svc_netmgr_linkage_is_up(LINKAGE_TYPE_DEFAULT) || !get_mqc_conn_stat()) {
        /* 断开后清除同步标记，恢复连接时重新上报快照。 */
        s_syn_all_status = FALSE;
        return OPRT_OK;
    }
    if (!s_syn_all_status) {
        TUYA_CALL_ERR_RETURN(dp_sync_state());
        s_syn_all_status = TRUE;
    }
    return OPRT_OK;
}

/* 串口测试和 MF 共用 8N1 配置；MF 仍使用 SDK 传入的波特率。 */
STATIC OPERATE_RET app_uart0_init(UINT_T baud, UINT_T bufsz)
{
    TAL_UART_CFG_T cfg = {0};
    cfg.base_cfg.baudrate = baud;
    cfg.base_cfg.databits = TUYA_UART_DATA_LEN_8BIT;
    cfg.base_cfg.parity = TUYA_UART_PARITY_TYPE_NONE;
    cfg.base_cfg.stopbits = TUYA_UART_STOP_LEN_1BIT;
    cfg.rx_buffer_size = bufsz;
    return tal_uart_init(TUYA_UART_NUM_0, &cfg);
}

STATIC UINT_T app_uart0_read(CONST CHAR_T *name, BYTE_T *buf, UINT_T len)
{
    INT_T ret = tal_uart_read(TUYA_UART_NUM_0, buf, len);
    if (ret < 0) {
        TAL_PR_WARN("%s read failed: %d", name, ret);
        return 0;
    }
    if (ret > 0) {
        /* 按实际接收长度打印二进制数据，每次预览最多 32 字节。 */
        UINT_T preview = (UINT_T)ret > 32u ? 32u : (UINT_T)ret;
        TAL_PR_NOTICE("%s RX len=%u preview=%u", name, (UINT_T)ret, preview);
        TAL_PR_HEXDUMP_NOTICE(name, buf, preview);
    }
    return (UINT_T)ret;
}

#if APP_UART0_TEST_ENABLE
#define APP_UART0_TEST_BAUD 115200u
#define APP_UART0_TEST_RX_BUF 1024u

STATIC BOOL_T sg_uart0_test_ready;
STATIC THREAD_HANDLE sg_uart0_test_thread = NULL;

STATIC VOID_T uart0_test_poll(VOID_T)
{
    BYTE_T buf[32];
    if (!sg_uart0_test_ready) return;
    /* 一轮只读一片，不在主循环等串口数据或耗尽整个缓冲区。 */
    UINT_T len = app_uart0_read("TEST UART0", buf, sizeof(buf));
    if (len != 0) dp_uart_debug_receive(buf, len);
}

STATIC VOID_T uart0_test_task(VOID_T *arg)
{
    (void)arg;
    /* UART 接收和 DP 命令处理使用独立线程，不延长 SDK app_thread 生命周期。 */
    for (;;) {
        uart0_test_poll();
        tal_system_sleep(10);
    }
}

STATIC OPERATE_RET uart0_test_start(VOID_T)
{
    OPERATE_RET rt = app_uart0_init(APP_UART0_TEST_BAUD, APP_UART0_TEST_RX_BUF);
    TAL_PR_NOTICE("TEST UART0 init baud=%u rx_buf=%u rt=%d",
                  APP_UART0_TEST_BAUD, APP_UART0_TEST_RX_BUF, rt);
    sg_uart0_test_ready = (rt == OPRT_OK);
    if (!sg_uart0_test_ready) return rt;

    THREAD_CFG_T cfg = {
        .priority = THREAD_PRIO_1,
        .stackDepth = 4096,
        .thrdname = "uart0_dp_test",
    };
    rt = tal_thread_create_and_start(&sg_uart0_test_thread, NULL, NULL,
                                     uart0_test_task, NULL, &cfg);
    TAL_PR_NOTICE("TEST UART0 worker start rt=%d", rt);
    if (rt == OPRT_OK) TAL_PR_NOTICE("TEST UART0 DP protocol ready: DP <id> <value>");
    return rt;
}
#else
VOID mf_uart_init_callback(UINT_T baud, UINT_T bufsz)
{
    OPERATE_RET rt = app_uart0_init(baud, bufsz);
    TAL_PR_NOTICE("MF UART0 init baud=%u rx_buf=%u rt=%d", baud, bufsz, rt);
}

/**
 * @brief mf uart free
 *
 * @param[in] none
 *
 * @return none
 */
VOID mf_uart_free_callback(VOID)
{
    OPERATE_RET rt = tal_uart_deinit(TUYA_UART_NUM_0);
    TAL_PR_NOTICE("MF UART0 deinit rt=%d", rt);
    return;
}

/**
 * @brief mf uart send function
 *
 * @param[in] data: send data
 * @param[in] len: send data length
 * 
 * @return none
 */
VOID mf_uart_send_callback(IN BYTE_T *data, IN CONST UINT_T len)
{
    tal_uart_write(TUYA_UART_NUM_0, data, len);
    return;
}

/**
 * @brief mf uart receive function
 *
 * @param[in] buf: receive buffer
 * @param[in] len: receive buffer max length
 *
 * @return receive data length
 */
UINT_T mf_uart_recv_callback(OUT BYTE_T *buf, IN CONST UINT_T len)
{
    return app_uart0_read("MF UART0", buf, len);
}

/**
 * @brief Product test callback function
 *
 * @param[in] cmd: Command
 * @param[in] data: data
 * @param[out] ret_data: Resulting data
 * @param[out] ret_len: Resulting data length
 * 
 * @return OPRT_OK on success. Others on error, please refer to "tuya_error_code.h".
 */
OPERATE_RET mf_user_product_test_callback(USHORT_T cmd, UCHAR_T *data, UINT_T len, OUT UCHAR_T **ret_data, OUT USHORT_T *ret_len)
{
    /* USER todo */
    //gpio  test  refer to tuyaos_demo_examples -> src/examples/service_mf_test

    return OPRT_OK;
}

/**
 * @brief mf configure write callback functions
 *
 * @param[in] none
 *
 * @return none
 */
VOID mf_user_callback(VOID)
{
    return ;
}

/**
 * @brief Callback function before entering the production test
 *
 * @param[in] none
 *
 * @return none
 */
VOID mf_user_enter_mf_callback(VOID)
{
    return ;
}

#endif /* APP_UART0_TEST_ENABLE */

/**
 * @brief SOC device initialization
 *
 * @param[in] none
 *
 * @return OPRT_OK on success. Others on error, please refer to "tuya_error_code.h".
 */
/* 升级成功由 SDK 重启；只在失败后恢复当次运行的应用上报。 */
STATIC OPERATE_RET water_ota_start_cb(VOID *data)
{
    (void)data;
    dp_set_ota_active(TRUE);
    return OPRT_OK;
}

STATIC OPERATE_RET water_ota_failed_cb(VOID *data)
{
    (void)data;
    dp_set_ota_active(FALSE);
    return OPRT_OK;
}

OPERATE_RET __soc_device_init(VOID_T)
{
    OPERATE_RET rt = OPRT_OK;

    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_OTA_START_NOTIFY, "water_ota", water_ota_start_cb, SUBSCRIBE_TYPE_NORMAL));
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_OTA_PROCESS_NOTIFY, "water_ota", water_ota_start_cb, SUBSCRIBE_TYPE_NORMAL));
    TUYA_CALL_ERR_RETURN(ty_subscribe_event(EVENT_OTA_FAILED_NOTIFY, "water_ota", water_ota_failed_cb, SUBSCRIBE_TYPE_NORMAL));
    ty_subscribe_event(EVENT_LINK_UP, "quickstart", __soc_dev_net_status_cb, SUBSCRIBE_TYPE_NORMAL);
    ty_subscribe_event(EVENT_LINK_DOWN, "quickstart", __soc_dev_net_status_cb, SUBSCRIBE_TYPE_NORMAL);
    ty_subscribe_event(EVENT_MQTT_CONNECTED, "quickstart", __soc_dev_net_status_cb, SUBSCRIBE_TYPE_NORMAL);
    /* Wi-Fi 仍在线而 MQTT 单独断开时，也要更新同步状态。 */
    ty_subscribe_event(EVENT_MQTT_DISCONNECTED, "quickstart", __soc_dev_net_status_cb, SUBSCRIBE_TYPE_NORMAL);
    

#if (defined(UUID) && defined(AUTHKEY))
#if APP_UART0_TEST_ENABLE
    /* UART0 由测试任务接管，避免与产测线程同时读同一串口。 */
    TUYA_CALL_ERR_RETURN(uart0_test_start());
#endif
#ifndef ENABLE_KV_FILE
    ws_db_init_mf();
#endif
    /* Set authorization information
     * Note that if you use the default authorization information of the code, there may be problems of multiple users and conflicts, 
     * so try to use all the authorizations purchased from the tuya iot platform.
     * Buying guide: https://developer.tuya.com/cn/docs/iot/lisence-management?id=Kb4qlem97idl0.
     * You can also apply for two authorization codes for free in the five-step hardware development stage of the Tuya IoT platform.
     * Authorization information can also be written through the production testing tool.
     * When the production testing function is started and the authorization is burned with the Tuya Cloud module tool, 
     * please comment out this piece of code.
     */
#ifdef ENABLE_WIFI_SERVICE
    WF_GW_PROD_INFO_S prod_info = {UUID, AUTHKEY};
    TUYA_CALL_ERR_RETURN(tuya_iot_set_wf_gw_prod_info(&prod_info));
#else
    GW_PROD_INFO_S prod_info = {UUID, AUTHKEY};
    TUYA_CALL_ERR_RETURN(tuya_iot_set_gw_prod_info(&prod_info));
#endif

#else
    /*authorization is burned with the Tuya Cloud module tool
     *If you want to get the specific details, such as GPIO TEST, 
     *please refer to the tuyaos_demo_examples -> src/examples/service_mf_test.*/
    MF_IMPORT_INTF_S intf = {0};

    intf.uart_init = mf_uart_init_callback;
    intf.uart_free = mf_uart_free_callback;
    intf.uart_send = mf_uart_send_callback;
    intf.uart_recv = mf_uart_recv_callback;

    intf.mf_user_product_test = mf_user_product_test_callback;
    intf.user_callback = mf_user_callback;
    intf.user_enter_mf_callback = mf_user_enter_mf_callback;
    
    TUYA_CALL_ERR_RETURN(mf_init(&intf, APP_BIN_NAME, USER_SW_VER, TRUE));

    TAL_PR_NOTICE("mf_init successfully");
#endif

    /* Initialize TuyaOS product information */
    TY_IOT_CBS_S iot_cbs = {0};
    iot_cbs.gw_status_cb    = __soc_dev_status_changed_cb;
    iot_cbs.gw_ug_cb        = __soc_dev_rev_upgrade_info_cb;
    iot_cbs.gw_reset_cb     = __soc_dev_reset_inform_cb;
    iot_cbs.dev_obj_dp_cb   = __soc_dev_obj_dp_cmd_cb;
    iot_cbs.dev_raw_dp_cb   = __soc_dev_raw_dp_cmd_cb;
    iot_cbs.dev_dp_query_cb = __soc_dev_dp_query_cb;

#if (defined(ENABLE_QRCODE_ACTIVE) && (ENABLE_QRCODE_ACTIVE == 1)) && (!(defined(ENABLE_WIFI_QRCODE) && (ENABLE_WIFI_QRCODE == 1)))
    iot_cbs.active_shorturl = __qrcode_active_shourturl_cb;
#endif

#ifdef ENABLE_WIFI_SERVICE
    TUYA_CALL_ERR_RETURN(tuya_iot_wf_soc_dev_init(GWCM_OLD, WF_START_AP_FIRST, &iot_cbs, PID, USER_SW_VER));
#ifdef ENABLE_WIRED
    // init wired linkage
    TUYA_CALL_ERR_RETURN(tuya_svc_wired_init());
#endif
#else
    TUYA_CALL_ERR_RETURN(tuya_iot_soc_init(&iot_cbs, PID, USER_SW_VER));
#endif

#ifdef ENABLE_BT_SERVICE
    tuya_ble_enable_debug(false);
#endif

    return 0;
}

/* 设为 0 可恢复 SDK 的 [lr:0x...] 串口日志。保留全局 DEBUG 级别，
 * 这样本项目带文件名、行号的 DP 调试日志仍可查看。
 */
#define APP_HIDE_SDK_LR_LOG 1

#if APP_HIDE_SDK_LR_LOG
STATIC VOID_T app_log_output(CONST CHAR_T *line)
{
    CONST CHAR_T *header_end;
    if (line == NULL) {
        return;
    }
    /* SDK 的日志头格式为 [时间 ty 级别][lr:0x...]。
     * 只检查第一个日志头之后的位置，不误过滤正文中的同名文本。
     */
    header_end = line[0] == '[' ? strchr(line, ']') : NULL;
    if (header_end != NULL && strncmp(header_end + 1, "[lr:0x", sizeof("[lr:0x") - 1) == 0) {
        return;
    }
    printf("%s", line);
}
#endif

STATIC VOID_T user_main(VOID_T)
{
    OPERATE_RET rt = OPRT_OK;

    /* Initialization, because DB initialization takes a long time, 
     * which affects the startup efficiency of some devices, 
     * so special processing is performed during initialization to delay initialization of DB
     */
#if OPERATING_SYSTEM == SYSTEM_LINUX    
    rt= system("mkdir -p ./tuya_db_files/");
    TUYA_CALL_ERR_LOG(tuya_iot_init_params("./tuya_db_files/", NULL));
#else
    TY_INIT_PARAMS_S init_param = {0};
    init_param.init_db = TRUE;
    strcpy(init_param.sys_env, TARGET_PLATFORM);
    TUYA_CALL_ERR_LOG(tuya_iot_init_params(NULL, &init_param));
#endif

#if APP_HIDE_SDK_LR_LOG
    /* SDK 已在初始化时注册 def_output；用同名回调替换默认串口输出。 */
    TUYA_CALL_ERR_LOG(tal_log_add_output_term("def_output", app_log_output));
#endif

    TAL_PR_NOTICE("sdk_info:%s", tuya_iot_get_sdk_info());                        /* print SDK information */
    TAL_PR_NOTICE("name:%s:%s", APP_BIN_NAME, USER_SW_VER);                       /* print the firmware name and version */
    TAL_PR_NOTICE("firmware compiled at %s %s", __DATE__, __TIME__);              /* print firmware compilation time */
    TAL_PR_NOTICE("system reset reason:[%d]", tal_system_get_reset_reason(NULL)); /* print system reboot causes */

    tal_log_set_manage_attr(TAL_LOG_LEVEL_DEBUG);

    /* Initialization device */
    TAL_PR_DEBUG("device_init in");
    /* 首先初始化板级输出，水泵保持关闭，直到恢复用户配置。 */
    TUYA_CALL_ERR_LOG(water_board_io_init());

    /* DB 已初始化，先恢复 DP 设置，再启动水泵控制及 SDK 回调。 */
    TUYA_CALL_ERR_LOG(water_app_store_init());
    if (rt != OPRT_OK) return;
    TUYA_CALL_ERR_LOG(dp_process_init());
    if (rt == OPRT_OK) (void)water_event_log("BOOT fw=%s reset=%d", USER_SW_VER, tal_system_get_reset_reason(NULL));
    if (rt == OPRT_OK) {
        TUYA_CALL_ERR_LOG(water_board_input_start()); /* HALL/雷达、水泵及饮水结算状态机 */
        TUYA_CALL_ERR_LOG(water_mc1081_start());      /* 独立采样线程，不放入 __soc_device_init */
        TUYA_CALL_ERR_LOG(__soc_device_init());
        if (rt == OPRT_OK) {
            app_key_init(WATER_K1_PIN);               /* SDK 和 DP 已就绪。 */
            TUYA_CALL_ERR_LOG(water_led_595_start()); /* 状态灯；逐灯测试仅在显式打开时启用。 */
        }
    }
    (void)rt;
    return;
}

/**
* @brief  task thread
*
* @param[in] arg:Parameters when creating a task
* @return none
*/
STATIC VOID_T tuya_app_thread(VOID_T *arg)
{
    /* Initialization LWIP first!!! */
#if defined(ENABLE_LWIP) && (ENABLE_LWIP == 1)
    TUYA_LwIP_Init();
#endif

    user_main();

    /* 保持 TuyaOS SDK 原有生命周期：初始化完成后释放 app_thread。
     * UART 调试轮询由 uart0_dp_test 独立线程承担。
     */
    tal_thread_delete(ty_app_thread);
    ty_app_thread = NULL;
}

/**
 * @brief user entry function
 *
 * @param[in] none: 
 *
 * @return none
 */
#if OPERATING_SYSTEM == SYSTEM_LINUX
INT_T main(INT_T argc, CHAR_T **argv)
#else
VOID_T tuya_app_main(VOID)
#endif
{
    THREAD_CFG_T thrd_param = {4096, 4, "tuya_app_main"};
    tal_thread_create_and_start(&ty_app_thread, NULL, NULL, tuya_app_thread, NULL, &thrd_param);
#if OPERATING_SYSTEM == SYSTEM_LINUX
    while (1) {
        tal_system_sleep(1000);
    }
#endif
}
