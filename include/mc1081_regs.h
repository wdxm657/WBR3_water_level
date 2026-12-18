/***********************************************************************************************************************
    @file    cap_afe.h
    @author  FAE Team
    @date    2-2025
    @brief   THIS FILE PROVIDES ALL THE SYSTEM FUNCTIONS.
  **********************************************************************************************************************
    @attention

    <h2><center>&copy; Copyright(c) <2025> <MySentech></center></h2>

      Redistribution and use in source and binary forms, with or without modification, are permitted provided that the
    following conditions are met:
    1. Redistributions of source code must retain the above copyright notice,
       this list of conditions and the following disclaimer.
    2. Redistributions in binary form must reproduce the above copyright notice, this list of conditions and
       the following disclaimer in the documentation and/or other materials provided with the distribution.
    3. Neither the name of the copyright holder nor the names of its contributors may be used to endorse or
       promote products derived from this software without specific prior written permission.

      THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS IS" AND ANY EXPRESS OR IMPLIED WARRANTIES,
    INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE
    DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
    SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR
    SERVICES; LOSS OF USE, DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY THEORY OF LIABILITY,
    WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
    OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
  *********************************************************************************************************************/

#ifndef WATER_MC1081_REGS_H
#define WATER_MC1081_REGS_H

#include "tuya_cloud_types.h"

/* 来自官方 Cap_afe_SingleEnded 的配置定义。保留官方名称、成员顺序和编码，
 * 仅将 u8/u16 替换为同宽的 TuyaOS 类型，避免引入官方示例的 MCU 平台头文件。 */
typedef	enum
{
  FIN_DIV_1 	= 0x00,  	/*!< External oscillator frequency no division */
  FIN_DIV_2 	= 0x01,  	/*!< External oscillator frequency divided by 2 */
  FIN_DIV_4 	= 0x02,   	/*!< External oscillator frequency divided by 4 */
  FIN_DIV_8 	= 0x03,  	/*!< External oscillator frequency divided by 8 */
  FIN_DIV_16 	= 0x04,  	/*!< External oscillator frequency divided by 16 */
  FIN_DIV_32 	= 0x05,		/*!< External oscillator frequency divided by 32 */
  FIN_DIV_64 	= 0x06		/*!< External oscillator frequency divided by 64 */
}MCP1081_findiv_config;

typedef	enum
{

  FREF_DIV_1 	= 0x00,   	/*!< Internal reference clock no division */
  FREF_DIV_2 	= 0x01,   	/*!< Internal reference clock divided by 2 */
  FREF_DIV_4 	= 0x02,   	/*!< Internal reference clock divided by 4 */
  FREF_DIV_8 	= 0x03,   	/*!< Internal reference clock divided by 8 */

}MCP1081_frefdiv_config;

typedef	enum
{

  DRIVE_I_4UA 	= 0x00,   	/*!< Drive current 4uA */
  DRIVE_I_8UA 	= 0x01,   	/*!< Drive current 8uA */
  DRIVE_I_16UA 	= 0x02,   	/*!< Drive current 16uA */
  DRIVE_I_42UA	= 0x03,   	/*!< Drive current 42uA */
  DRIVE_I_100UA  = 0x04,  	/*!< Drive current 100uA */
  DRIVE_I_250UA  = 0x05,	/*!< Drive current 250uA */
  DRIVE_I_500UA  = 0x06,	/*!< Drive current 500uA */
  DRIVE_I_1000UA  = 0x07,	/*!< Drive current 1000uA */
  DRIVE_I_2000UA  = 0x08	/*!< Drive current 2000uA */
}MCP1081_driver_i_config;

typedef	enum
{
	OSC1_AMPLITUDE_0p2V 	= 0x00,   				/*!< Single-ended amplitude 0.2V with internal LDO power */
	OSC1_AMPLITUDE_0p4V 	= 0x01,   				/*!< Single-ended amplitude 0.4V with internal LDO power */
	OSC1_AMPLITUDE_0p8V 	= 0x02,   				/*!< Single-ended amplitude 0.8V with internal LDO power */
	OSC1_AMPLITUDE_1p2V		= 0x03,   				/*!< Single-ended amplitude 1.2V with internal LDO power */
	OSC1_AMPLITUDE_VDD_2p2V  = 0x04,  				/*!< Single-ended amplitude VDD - 2.2V with VDD power */
	OSC1_AMPLITUDE_VDD_1p6V  = 0x05,				/*!< Single-ended amplitude VDD - 1.6V with VDD power */
	OSC1_AMPLITUDE_VDD_1p2V  = 0x06,				/*!< Single-ended amplitude VDD - 1.2V with VDD power */
	OSC1_AMPLITUDE_VDD_0p8V  = 0x07,				/*!< Single-ended amplitude VDD - 0.8V with VDD power */
}MCP1081_osc1_amplitude_config;

typedef	enum
{
	OSC2_AMPLITUDE_0p4V 	= 0x00,   				/*!< Differential amplitude 0.4V with internal LDO power */
	OSC2_AMPLITUDE_0p8V 	= 0x01,   				/*!< Differential amplitude 0.8V with internal LDO power */
	OSC2_AMPLITUDE_1p2V 	= 0x02,   				/*!< Differential amplitude 1.2V with internal LDO power */
	OSC2_AMPLITUDE_1p6V		= 0x03,   				/*!< Differential amplitude 1.6V with internal LDO power */
	OSC2_AMPLITUDE_2p0V 	= 0x04,  				/*!< Differential amplitude 2.0V with internal LDO power */
	OSC2_AMPLITUDE_2p4V  	= 0x05					/*!< Differential amplitude 2.4V with internal LDO power */
}MCP1081_osc2_amplitude_config;

typedef	enum
{
	OSC1 = 0,  										/*!< Single-ended measurement mode */
	OSC2 = 1  										/*!< Differential measurement mode */
}MCP1081_osc_mode;

typedef struct
{
	UINT8_T												MCP1081_CNT_CFG;				/*!< Configure FIN measurement cycle count, range: 0-0xFF */
	MCP1081_findiv_config							MCP1081_FINDIV;					/*!< Configure FIN signal division ratio */
	MCP1081_frefdiv_config							MCP1081_FREFDIV;				/*!< Configure Fref division ratio */
	MCP1081_osc_mode								MCP1081_OSC_MODE;				/*!< Configure measurement mode */
	MCP1081_osc1_amplitude_config					MCP1081_OSC1_AMPLITUDE;			/*!< Configure single-ended measurement amplitude */
	MCP1081_osc2_amplitude_config					MCP1081_OSC2_AMPLITUDE;			/*!< Configure differential measurement amplitude */
	MCP1081_driver_i_config							MCP1081_DRIVEI;					/*!< Configure drive current */
	UINT16_T												MCP1081_OSC1_CHANNEL;			/*!< Configure single-ended measurement channel selection */
	UINT8_T												MCP1081_OSC2_CHANNEL;			/*!< Configure differential measurement channel selection */
}MCP1081_InitStructure;

typedef enum
{
	T_MSB = 0x00,							// Temperature conversion data MSB
	T_LSB = 0x01,							// Temperature conversion data LSB

	D0_MSB = 0x02,							// Single/differential channel 0 conversion data MSB
	D0_LSB = 0x03,							// Single/differential channel 0 conversion data LSB
	D1_MSB = 0x04,   						// Single/differential channel 1 conversion data MSB
	D1_LSB = 0x05,   						// Single/differential channel 1 conversion data LSB
	D2_MSB = 0x06,  						// Single/differential channel 2 conversion data MSB
	D2_LSB = 0x07,   						// Single/differential channel 2 conversion data LSB
	D3_MSB = 0x08,   						// Single/differential channel 3 conversion data MSB
	D3_LSB = 0x09,   						// Single/differential channel 3 conversion data LSB
	D4_MSB = 0x0A,   						// Single/differential channel 4 conversion data MSB
	D4_LSB = 0x0B,   						// Single/differential channel 4 conversion data LSB

	D5_MSB = 0x0C,   						// Single-ended channel 5 conversion data MSB
	D5_LSB = 0x0D,   						// Single-ended channel 5 conversion data LSB
	D6_MSB = 0x0E,   						// Single-ended channel 6 conversion data MSB
	D6_LSB = 0x0F,   						// Single-ended channel 6 conversion data LSB
	D7_MSB = 0x10,   						// Single-ended channel 7 conversion data MSB
	D7_LSB = 0x11,   						// Single-ended channel 7 conversion data LSB
	D8_MSB = 0x12,   						// Single-ended channel 8 conversion data MSB
	D8_LSB = 0x13,   						// Single-ended channel 8 conversion data LSB
	D9_MSB = 0x14,   						// Single-ended channel 9 conversion data MSB
	D9_LSB = 0x15,   						// Single-ended channel 9 conversion data LSB
	DREF_MSB = 0x16,   						// Single/differential reference channel conversion data MSB
	DREF_LSB = 0x17,   						// Single/differential reference channel conversion data LSB

	OSC1_OF_MSB = 0x18,	  					// Single-ended mode overflow flag MSB
	OSC1_OF_LSB = 0x19,	  					// Single-ended mode overflow flag LSB
	OSC2_OF = 0x1A,	  						// Differential mode overflow flag

	STATUS = 0x1B,							// Data conversion flag and overflow flag clear
	T_CMD = 0x1C,							// Temperature measurement control
	C_CMD = 0x1D,							// Capacitance measurement control

	CNT_CFG = 0x1E,							// FIN count cycle setting, range 0~255
	DIV_CFG = 0x1F,							// Clock signal division configuration

	OSC1_CHS_MSB = 0x20,					// Single-ended mode channel selection
	OSC1_CHS_LSB = 0x21,					// Single-ended mode channel selection
	OSC1_MCHS = 0x22,						// Single-ended mutual capacitance channel selection
	OSC1_CFG = 0x23,						// Single-ended mode parameter configuration

	OSC2_DCHS = 0x24,						// Differential mode channel selection
	OSC2_CFG = 0x25,						// Differential mode parameter configuration
	SHLD_CFG = 0x26,						// Shield configuration
	MCP1081_RESET = 0x69,					// Software reset
	CHIP_ID_MSB = 0x7E,   					// Default value 0x10: Chip ID, read-only
	CHIP_ID_LSB = 0x7F,   					// Default value 0x81: Chip ID, read-only
} MCP1081_REG;

/* 官方单端初始化和测量使用的位定义。 */
#define Reset_cmd        0x7au
#define OSC1_Ref_Channel (1u << 10)
#define OSC1_LDO_H       (1u << 7) /* 高功率 LDO。 */
#define CS_GND           (1u << 6) /* 未选中电极接地。 */
#define SHLD_DIS         0x00u
#define SHLD_EN          0x01u
#define OF_CLEAR         (1u << 4)
#define TCV_3MS          (0u << 7)
#define STC              0x01u
#define OSC1_EN          (0u << 7)
#define SLEEP_EN         (1u << 6)
#define CAVG_32          (3u << 4)
#define OS_SD_ONE        0x03u

#define MC1081_CHIP_ID   0x1081u
#define STATUS_CCVT      (1u << 0) /* 电容正在转换。 */
#define STATUS_TCVT      (1u << 1) /* 温度正在转换。 */

#endif
