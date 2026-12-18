#include "mc1081.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_thread.h"
#include "tkl_gpio.h"
#include "tuya_error_code.h"

/* RTL8720CF SDK 的微秒忙等接口，供 I²C 位时序使用。 */
extern void rtw_udelay_os(int us);

#define MC1081_SCL TUYA_GPIO_NUM_3 /* PA3，时钟。 */
#define MC1081_SDA TUYA_GPIO_NUM_4 /* PA4，数据。 */
#define MC1081_I2C_DELAY_US 5
#define MC1081_SCL_WAIT_STEPS 200u
#define MC1081_CONVERSION_WAIT_MS 1000u

/* 手册第 8 章：转换结果、状态、配置和器件识别寄存器。 */
#define REG_T_MSB        0x00u
#define REG_D0_MSB       0x02u
#define REG_DREF_MSB     0x16u
#define REG_OSC1_OF_MSB  0x18u
#define REG_STATUS       0x1bu
#define REG_T_CMD        0x1cu
#define REG_C_CMD        0x1du
#define REG_CNT_CFG      0x1eu
#define REG_DIV_CFG      0x1fu
#define REG_OSC1_CHS_MSB 0x20u
#define REG_OSC1_CHS_LSB 0x21u
#define REG_OSC1_CFG     0x23u
#define REG_SHLD_CFG     0x26u
#define REG_RESET        0x69u
#define REG_CHIP_ID_MSB  0x7eu
#define MC1081_CHIP_ID   0x1081u
#define MC1081_RESET_CMD 0x7au
#define REF_CHANNEL_BIT  (1u << 10)
#define STATUS_OF_CLEAR  (1u << 4)
#define STATUS_CCVT      (1u << 0)
#define STATUS_TCVT      (1u << 1)
/* TCV=0、STC=1：高分辨率单次温度转换，典型耗时 3 ms。 */
#define CMD_TEMP_ONESHOT 0x01u
#define MC1081_TEMP_WAIT_MS 100u
/* C_CMD：单端、测量后睡眠、32 次平均、单次转换。 */
#define CMD_OSC1_ONESHOT 0x73u

#if WATER_MC1081_ADDR < 0x70 || WATER_MC1081_ADDR > 0x73
#error "WATER_MC1081_ADDR must be 0x70..0x73"
#endif

/* 连续三个电极通道和内部参比一起启动测量。 */
#define ELECTRODE_MASK (((1u << WATER_MC1081_CHANNEL_COUNT) - 1u) << WATER_MC1081_FIRST_CHANNEL)
#define CHANNEL_MASK (REF_CHANNEL_BIT | ELECTRODE_MASK)

/* 驱动内部逐层传递错误，由事务层和采样任务集中打印。 */
#define MC1081_TRY(expr) do {                  \
    OPERATE_RET result = (expr);               \
    if (result != OPRT_OK) return result;       \
} while (0)

static BOOL_T sg_ready;
static THREAD_HANDLE sg_mc1081_thread;

/* 平台 GPIO 输出为推挽。只驱动低电平，高电平切输入靠总线上拉。 */
static OPERATE_RET line_set(TUYA_GPIO_NUM_E pin, BOOL_T release)
{
    const TUYA_GPIO_BASE_CFG_T cfg = {
        .mode = TUYA_GPIO_PUSH_PULL,
        .direct = release ? TUYA_GPIO_INPUT : TUYA_GPIO_OUTPUT,
        .level = TUYA_GPIO_LEVEL_LOW,
    };
    return tkl_gpio_init(pin, &cfg);
}

static OPERATE_RET scl_high(VOID_T)
{
    TUYA_GPIO_LEVEL_E level;
    MC1081_TRY(line_set(MC1081_SCL, TRUE));
    /* 等待总线实际升高；被拉低超过约 1 ms 则退出。 */
    for (UINT_T i = 0; i < MC1081_SCL_WAIT_STEPS; ++i) {
        rtw_udelay_os(MC1081_I2C_DELAY_US);
        MC1081_TRY(tkl_gpio_read(MC1081_SCL, &level));
        if (level == TUYA_GPIO_LEVEL_HIGH) {
            return OPRT_OK;
        }
    }
    return OPRT_OS_ADAPTER_I2C_TIMEOUT;
}

/* 初次 START 和寄存器读所需的重复 START 共用此时序。 */
static OPERATE_RET i2c_start(VOID_T)
{
    TUYA_GPIO_LEVEL_E level;
    MC1081_TRY(line_set(MC1081_SDA, TRUE));
    rtw_udelay_os(MC1081_I2C_DELAY_US);
    MC1081_TRY(scl_high());
    MC1081_TRY(tkl_gpio_read(MC1081_SDA, &level));
    if (level != TUYA_GPIO_LEVEL_HIGH) {
        return OPRT_OS_ADAPTER_I2C_BUS_ERR;
    }
    MC1081_TRY(line_set(MC1081_SDA, FALSE));
    rtw_udelay_os(MC1081_I2C_DELAY_US);
    return line_set(MC1081_SCL, FALSE);
}

static OPERATE_RET i2c_stop(VOID_T)
{
    OPERATE_RET rt = line_set(MC1081_SCL, FALSE);
    if (rt == OPRT_OK) rt = line_set(MC1081_SDA, FALSE);
    rtw_udelay_os(MC1081_I2C_DELAY_US);
    if (rt == OPRT_OK) rt = scl_high();
    /* 即使传输失败也尝试释放两根线。 */
    if (rt != OPRT_OK) (void)line_set(MC1081_SCL, TRUE);
    OPERATE_RET release_rt = line_set(MC1081_SDA, TRUE);
    rtw_udelay_os(MC1081_I2C_DELAY_US);
    return rt == OPRT_OK ? release_rt : rt;
}

/* SCL 低时改变数据，高时读取；sample 为 NULL 时只发出该位。 */
static OPERATE_RET i2c_bit(BOOL_T release, TUYA_GPIO_LEVEL_E *sample)
{
    MC1081_TRY(line_set(MC1081_SDA, release));
    rtw_udelay_os(MC1081_I2C_DELAY_US);
    MC1081_TRY(scl_high());
    if (sample != NULL) {
        MC1081_TRY(tkl_gpio_read(MC1081_SDA, sample));
    }
    return line_set(MC1081_SCL, FALSE);
}

static OPERATE_RET i2c_write_byte(UINT8_T value, BOOL_T address)
{
    TUYA_GPIO_LEVEL_E ack;
    for (UINT8_T mask = 0x80u; mask != 0; mask >>= 1) {
        MC1081_TRY(i2c_bit((value & mask) != 0, NULL));
    }
    MC1081_TRY(i2c_bit(TRUE, &ack));
    if (ack == TUYA_GPIO_LEVEL_LOW) {
        return OPRT_OK;
    }
    return address ? OPRT_OS_ADAPTER_I2C_ADDR_NO_ACK : OPRT_OS_ADAPTER_I2C_TRANS_ERR;
}

static OPERATE_RET i2c_read_byte(UINT8_T *value, BOOL_T last)
{
    UINT8_T data = 0;
    TUYA_GPIO_LEVEL_E bit;
    for (UINT_T i = 0; i < 8; ++i) {
        MC1081_TRY(i2c_bit(TRUE, &bit));
        data = (data << 1) | (bit == TUYA_GPIO_LEVEL_HIGH);
    }
    /* 连读时中间字节回 ACK，最后一字节回 NACK。 */
    MC1081_TRY(i2c_bit(last, NULL));
    *value = data;
    return OPRT_OK;
}

/* len 为 0 时写一个寄存器；否则重复 START 并连续读取 len 字节。 */
static OPERATE_RET register_transfer(UINT8_T reg, UINT8_T value, UINT8_T *data, UINT_T len)
{
    OPERATE_RET rt = i2c_start();
    if (rt == OPRT_OK) rt = i2c_write_byte(WATER_MC1081_ADDR << 1, TRUE);
    if (rt == OPRT_OK) rt = i2c_write_byte(reg, FALSE);
    if (len == 0) {
        if (rt == OPRT_OK) rt = i2c_write_byte(value, FALSE);
    } else {
        if (rt == OPRT_OK) rt = i2c_start();
        if (rt == OPRT_OK) rt = i2c_write_byte((WATER_MC1081_ADDR << 1) | 1u, TRUE);
        for (UINT_T i = 0; rt == OPRT_OK && i < len; ++i) {
            rt = i2c_read_byte(&data[i], i + 1u == len);
        }
    }
    OPERATE_RET stop_rt = i2c_stop();
    if (rt == OPRT_OK) rt = stop_rt;
    if (rt != OPRT_OK) {
        TAL_PR_DEBUG("MC1081 I2C addr=0x%02X reg=0x%02X rt=%d",
                     (unsigned)WATER_MC1081_ADDR, (unsigned)reg, rt);
    }
    return rt;
}

static OPERATE_RET reg_write(UINT8_T reg, UINT8_T value)
{
    return register_transfer(reg, value, NULL, 0);
}

static OPERATE_RET reg_read_u16(UINT8_T reg, UINT16_T *value)
{
    UINT8_T data[2];
    MC1081_TRY(register_transfer(reg, 0, data, sizeof(data)));
    /* 寄存器按高字节、低字节排列。 */
    *value = ((UINT16_T)data[0] << 8) | data[1];
    return OPRT_OK;
}

OPERATE_RET water_mc1081_init(VOID_T)
{
    UINT16_T chip_id;
    sg_ready = FALSE;
    MC1081_TRY(line_set(MC1081_SCL, TRUE));
    MC1081_TRY(line_set(MC1081_SDA, TRUE));
    MC1081_TRY(reg_read_u16(REG_CHIP_ID_MSB, &chip_id));
    if (chip_id != MC1081_CHIP_ID) {
        TAL_PR_ERR("MC1081 unexpected chip id=0x%04X", (unsigned)chip_id);
        return OPRT_COM_ERROR;
    }
    MC1081_TRY(reg_write(REG_RESET, MC1081_RESET_CMD));
    tal_system_sleep(10); /* 复位后留出稳定时间。 */
    /* 沿用官方单端示例：FIN /8，FREF /1，FIN 计数 255。 */
    MC1081_TRY(reg_write(REG_DIV_CFG, 0x30u));
    MC1081_TRY(reg_write(REG_CNT_CFG, 0xffu));
    /* 不开有源屏蔽，未选通道接地；同时选择电极通道和内部参比。 */
    MC1081_TRY(reg_write(REG_SHLD_CFG, 0x40u));
    MC1081_TRY(reg_write(REG_OSC1_CHS_MSB, CHANNEL_MASK >> 8));
    MC1081_TRY(reg_write(REG_OSC1_CHS_LSB, CHANNEL_MASK & 0xffu));
    /* 高功率 LDO，振荡幅度 1.2 V，驱动电流 250 uA。 */
    MC1081_TRY(reg_write(REG_OSC1_CFG, 0xb5u));
    sg_ready = TRUE;
    return OPRT_OK;
}

/* 温度与电容使用 STATUS 中各自的转换标志，完成后才读取数据。 */
static OPERATE_RET wait_conversion(UINT8_T busy_mask, UINT_T timeout_ms)
{
    SYS_TIME_T started = tal_system_get_millisecond();
    for (;;) {
        UINT8_T status;
        tal_system_sleep(5);
        MC1081_TRY(register_transfer(REG_STATUS, 0, &status, 1));
        if ((status & busy_mask) == 0) return OPRT_OK;
        if (tal_system_get_millisecond() - started >= timeout_ms) {
            TAL_PR_ERR("MC1081 conversion timeout mask=0x%02X status=0x%02X",
                       (unsigned)busy_mask, (unsigned)status);
            return OPRT_TIMEOUT;
        }
    }
}

OPERATE_RET water_mc1081_read_temperature(INT32_T *temperature_mc, INT16_T *raw)
{
    UINT16_T data;
    if (temperature_mc == NULL || raw == NULL) return OPRT_INVALID_PARM;
    if (!sg_ready) return OPRT_RESOURCE_NOT_READY;

    MC1081_TRY(reg_write(REG_T_CMD, CMD_TEMP_ONESHOT));
    MC1081_TRY(wait_conversion(STATUS_TCVT, MC1081_TEMP_WAIT_MS));
    MC1081_TRY(reg_read_u16(REG_T_MSB, &data));

    /* 先解码 16 位二补码，再按手册 T = raw / 255 + 28.7 °C 换算。 */
    INT32_T signed_data = (data & 0x8000u) ? (INT32_T)data - 65536 : (INT32_T)data;
    INT32_T scaled = signed_data * 1000;
    *raw = (INT16_T)signed_data;
    *temperature_mc = 28700 + (scaled + (scaled < 0 ? -127 : 127)) / 255;
    return OPRT_OK;
}

OPERATE_RET water_mc1081_read(WATER_MC1081_SAMPLE_T *sample)
{
    UINT16_T overflow;
    WATER_MC1081_SAMPLE_T measured = {0};
    UINT8_T data[2u * WATER_MC1081_CHANNEL_COUNT];
    if (sample == NULL) return OPRT_INVALID_PARM;
    if (!sg_ready) return OPRT_RESOURCE_NOT_READY;

    MC1081_TRY(reg_write(REG_STATUS, STATUS_OF_CLEAR));
    MC1081_TRY(reg_write(REG_C_CMD, CMD_OSC1_ONESHOT));
    MC1081_TRY(wait_conversion(STATUS_CCVT, MC1081_CONVERSION_WAIT_MS));
    MC1081_TRY(reg_read_u16(REG_OSC1_OF_MSB, &overflow));
    if ((overflow & REF_CHANNEL_BIT) != 0) {
        TAL_PR_ERR("MC1081 reference overflow flags=0x%04X", (unsigned)overflow);
        return OPRT_COM_ERROR;
    }
    MC1081_TRY(reg_read_u16(REG_DREF_MSB, &measured.raw_reference));
    if (measured.raw_reference == 0) {
        TAL_PR_ERR("MC1081 invalid reference count=0");
        return OPRT_COM_ERROR;
    }
    /* 转换完成后连续读取 C2～C4 的六字节结果。 */
    MC1081_TRY(register_transfer(REG_D0_MSB + 2u * WATER_MC1081_FIRST_CHANNEL,
                                 0, data, sizeof(data)));
    for (UINT_T i = 0; i < WATER_MC1081_CHANNEL_COUNT; ++i) {
        WATER_MC1081_CHANNEL_SAMPLE_T *ch = &measured.channel[i];
        UINT_T number = WATER_MC1081_FIRST_CHANNEL + i;
        ch->raw = ((UINT16_T)data[2u * i] << 8) | data[2u * i + 1u];
        ch->valid = ch->raw != 0 && (overflow & (1u << number)) == 0;
        if (ch->valid) {
            /* 内部参比法：Cx = 20 pF × Dx / Dref，以 fF 四舍五入。 */
            ch->capacitance_ff = (20000u * ch->raw + measured.raw_reference / 2u)
                                / measured.raw_reference;
        }
    }
    *sample = measured;
    return OPRT_OK;
}

static VOID_T mc1081_task(VOID_T *arg)
{
    (void)arg;
    for (;;) {
        /* 正常启动只配置一次；初始化失败或通信/超时异常才重试。 */
        if (!sg_ready) {
            OPERATE_RET rt = water_mc1081_init();
            if (rt != OPRT_OK) {
                TAL_PR_ERR("MC1081 init failed addr=0x%02X SCL=3 SDA=4 rt=%d",
                           (unsigned)WATER_MC1081_ADDR, rt);
                tal_system_sleep(5000);
                continue;
            }
            TAL_PR_NOTICE("MC1081 ready addr=0x%02X channels=C%u-C%u SCL=3 SDA=4",
                          (unsigned)WATER_MC1081_ADDR, (unsigned)WATER_MC1081_FIRST_CHANNEL,
                          (unsigned)(WATER_MC1081_FIRST_CHANNEL + WATER_MC1081_CHANNEL_COUNT - 1u));
        }
        /* 与官方示例一样，本轮先测芯片温度，再测 C2～C4。 */
        INT16_T temperature_raw;
        INT32_T temperature_mc;
        OPERATE_RET temp_rt = water_mc1081_read_temperature(&temperature_mc, &temperature_raw);
        if (temp_rt == OPRT_OK) {
            unsigned magnitude = (unsigned)(temperature_mc < 0 ? -temperature_mc : temperature_mc);
            TAL_PR_DEBUG("MC1081 temperature raw=%d value=%s%u.%03u C",
                         (int)temperature_raw, temperature_mc < 0 ? "-" : "",
                         magnitude / 1000u, magnitude % 1000u);
        } else {
            TAL_PR_ERR("MC1081 temperature read failed rt=%d", temp_rt);
        }

        WATER_MC1081_SAMPLE_T sample;
        OPERATE_RET rt = water_mc1081_read(&sample);
        if (rt == OPRT_OK) {
            /* 某一路异常时仍打印其他通道的有效电容。 */
            for (UINT_T i = 0; i < WATER_MC1081_CHANNEL_COUNT; ++i) {
                const WATER_MC1081_CHANNEL_SAMPLE_T *ch = &sample.channel[i];
                unsigned number = WATER_MC1081_FIRST_CHANNEL + i;
                if (!ch->valid) {
                    TAL_PR_ERR("MC1081 C%u raw=%u ref=%u invalid (overflow or zero)",
                               number, (unsigned)ch->raw, (unsigned)sample.raw_reference);
                    continue;
                }
                TAL_PR_DEBUG("MC1081 C%u raw=%u ref=%u capacitance=%u.%03u pF",
                             number, (unsigned)ch->raw, (unsigned)sample.raw_reference,
                             (unsigned)(ch->capacitance_ff / 1000u),
                             (unsigned)(ch->capacitance_ff % 1000u));
            }
        } else {
            TAL_PR_ERR("MC1081 read failed rt=%d", rt);
        }
        /* 温度或电容通信失败、转换卡住时，下轮重新配置；计数异常不重置。 */
        if (temp_rt != OPRT_OK || (rt != OPRT_OK && rt != OPRT_COM_ERROR)) {
            sg_ready = FALSE;
        }
        tal_system_sleep(WATER_MC1081_PERIOD_MS);
    }
}

OPERATE_RET water_mc1081_start(VOID_T)
{
    THREAD_CFG_T cfg = {
        .priority = THREAD_PRIO_1,
        .stackDepth = 2048,
        .thrdname = "mc1081",
    };
    if (sg_mc1081_thread != NULL) return OPRT_OK;
    return tal_thread_create_and_start(&sg_mc1081_thread, NULL, NULL, mc1081_task, NULL, &cfg);
}
