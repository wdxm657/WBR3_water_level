/**
 * @file tuya_iot_diy.h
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

#ifndef __TUYA_IOT_DIY_H__
#define __TUYA_IOT_DIY_H__

#include "tuya_cloud_com_defs.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    /** The key of firmware, assigned by TUYA */
    CHAR_T *firmware_key;
    /** The key of product, assigned by TUYA */
    CHAR_T *product_key;
    /** The version of firmware, format is "x.y.z" */
    CHAR_T *sw_ver;

    /** The count of attach modules */
    UINT_T attr_num;
    /** The attributes of attach modules */
    GW_ATTACH_ATTR_T *attrs;

    /** anti-misoperation mode */
    BOOL_T precaution;

    /** Callbacks used by TUYAOS */
    TY_IOT_CBS_S *cbs;
} DIY_CTX_T;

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
OPERATE_RET tuya_iot_diy_init(DIY_CTX_T *ctx);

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
OPERATE_RET tuya_iot_diy_unactive(BOOL_T factory_reset);

#ifdef __cplusplus
}
#endif

#endif //__TUYA_IOT_DIY_H__
