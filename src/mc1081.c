#include <stdio.h>
#include "water_event_log.h"

#include "mc1081.h"
#include "mc1081_regs.h"
#include "dp_process.h"
#include "mqc_app.h"
#include "water_level_algorithm.h"
#include "water_intake.h"
#include "water_output_policy.h"
#include "water_intake_report.h"
#include "water_level_calibration.h"
#include "water_level_calibration_store.h"
#include "board_io.h"
#include "tal_log.h"
#include "tal_system.h"
#include "tal_thread.h"
#include "tkl_gpio.h"
#include "water_stack_monitor.h"
#include "tuya_error_code.h"

/* RTL8720CF SDK 的微秒忙等接口，供 I²C 位时序使用。 */
extern void rtw_udelay_os(int us);

#define MC1081_SCL TUYA_GPIO_NUM_3 /* PA3，时钟。 */
#define MC1081_SDA TUYA_GPIO_NUM_4 /* PA4，数据。 */
#define MC1081_I2C_DELAY_US 5
#define MC1081_SCL_WAIT_STEPS 200u
#define MC1081_CONVERSION_WAIT_MS 1000u

#define MC1081_TEMP_WAIT_MS 100u
/* 传感器持续采样；DP10 整数百分比变化才提交，且两次尝试至少间隔 10 秒。 */
#define WATER_LEVEL_DP_REPORT_MS 10000u
#define WATER_LEVEL_DP_READY_DELAY_MS 2000u
/* 水箱从拿走到重新安放后，稳定等待 5 秒再判断自动满杯标定。 */
#define WATER_TANK_SETTLE_MS 5000u

#if WATER_MC1081_ADDR < 0x70 || WATER_MC1081_ADDR > 0x73
#error "WATER_MC1081_ADDR must be 0x70..0x73"
#endif

/* 连续三个电极通道和内部参比一起启动测量。 */
#define ELECTRODE_MASK (((1u << WATER_MC1081_CHANNEL_COUNT) - 1u) << WATER_MC1081_FIRST_CHANNEL)
#define CHANNEL_MASK (OSC1_Ref_Channel | ELECTRODE_MASK)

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

/* 对应官方 Registers_Init() 的单端分支：先组装位域，再按顺序写入。 */
static OPERATE_RET mc1081_registers_init(const MCP1081_InitStructure *cfg)
{
    /* 结构体保留双端字段供对照，本驱动的采样只支持 OSC1。 */
    if (cfg->MCP1081_OSC_MODE != OSC1) return OPRT_INVALID_PARM;

    UINT8_T div_value = (cfg->MCP1081_FINDIV << 4) | cfg->MCP1081_FREFDIV;
    UINT8_T cfg_value = (cfg->MCP1081_OSC1_AMPLITUDE << 4) | cfg->MCP1081_DRIVEI | OSC1_LDO_H;
    UINT16_T ch_sel = cfg->MCP1081_OSC1_CHANNEL;

    MC1081_TRY(reg_write(MCP1081_RESET, Reset_cmd));
    tal_system_sleep(10); /* 复位后留出稳定时间。 */
    MC1081_TRY(reg_write(DIV_CFG, div_value));
    MC1081_TRY(reg_write(CNT_CFG, cfg->MCP1081_CNT_CFG));
    MC1081_TRY(reg_write(SHLD_CFG, CS_GND | SHLD_DIS));
    MC1081_TRY(reg_write(OSC1_CHS_MSB, ch_sel >> 8));
    MC1081_TRY(reg_write(OSC1_CHS_LSB, ch_sel & 0xffu));
    MC1081_TRY(reg_write(OSC1_CFG, cfg_value));
#ifdef EN_SHLD
    /* 与官方示例一致，完成通道和振荡参数配置后再开启有源屏蔽。 */
    MC1081_TRY(reg_write(SHLD_CFG, CS_GND | SHLD_EN));
#endif
    return OPRT_OK;
}

OPERATE_RET water_mc1081_init(VOID_T)
{
    /* 对应官方 Cap_Afe_Init()：电极通道与采样逻辑共用定义。 */
    const MCP1081_InitStructure cfg = {
        .MCP1081_CNT_CFG = 0xffu,
        .MCP1081_FINDIV = FIN_DIV_8,
        .MCP1081_FREFDIV = FREF_DIV_1,
        .MCP1081_OSC_MODE = OSC1,
        .MCP1081_OSC1_AMPLITUDE = OSC1_AMPLITUDE_1p2V,
        .MCP1081_DRIVEI = DRIVE_I_250UA,
        .MCP1081_OSC1_CHANNEL = CHANNEL_MASK, /* C2、C3、C4 和内部参比。 */
    };
    UINT16_T chip_id;
    sg_ready = FALSE;
    MC1081_TRY(line_set(MC1081_SCL, TRUE));
    MC1081_TRY(line_set(MC1081_SDA, TRUE));
    MC1081_TRY(reg_read_u16(CHIP_ID_MSB, &chip_id));
    if (chip_id != MC1081_CHIP_ID) {
        TAL_PR_ERR("MC1081 unexpected chip id=0x%04X", (unsigned)chip_id);
        return OPRT_COM_ERROR;
    }
    MC1081_TRY(mc1081_registers_init(&cfg));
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
        MC1081_TRY(register_transfer(STATUS, 0, &status, 1));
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

    MC1081_TRY(reg_write(T_CMD, TCV_3MS | STC));
    MC1081_TRY(wait_conversion(STATUS_TCVT, MC1081_TEMP_WAIT_MS));
    MC1081_TRY(reg_read_u16(T_MSB, &data));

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

    MC1081_TRY(reg_write(STATUS, OF_CLEAR));
    MC1081_TRY(reg_write(C_CMD, OSC1_EN | SLEEP_EN | CAVG_32 | OS_SD_ONE));
    MC1081_TRY(wait_conversion(STATUS_CCVT, MC1081_CONVERSION_WAIT_MS));
    MC1081_TRY(reg_read_u16(OSC1_OF_MSB, &overflow));
    if ((overflow & OSC1_Ref_Channel) != 0) {
        TAL_PR_ERR("MC1081 reference overflow flags=0x%04X", (unsigned)overflow);
        return OPRT_COM_ERROR;
    }
    MC1081_TRY(reg_read_u16(DREF_MSB, &measured.raw_reference));
    if (measured.raw_reference == 0) {
        TAL_PR_ERR("MC1081 invalid reference count=0");
        return OPRT_COM_ERROR;
    }
    /* 转换完成后连续读取 C2～C4 的六字节结果。 */
    MC1081_TRY(register_transfer(D0_MSB + 2u * WATER_MC1081_FIRST_CHANNEL,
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
    UINT32_T level_sequence = 0;
    UINT32_T last_log_ms = 0;
    BOOL_T runtime_calibrated = FALSE;
    const char *calibration_source = WATER_LEVEL_CAL_ID;
    UINT32_T last_report_ms = 0;
    UINT32_T mqtt_ready_since_ms = 0;
    BOOL_T report_attempted = FALSE;
    INT_T last_queued_percent = -1; /* 未提交过：首个有效值允许立即提交。 */
    BOOL_T mqtt_ready_timing = FALSE;
    BOOL_T hall_state_known = FALSE;
    BOOL_T hall_removed = FALSE;
    BOOL_T tank_place_pending = FALSE;
    UINT32_T tank_placed_ms = 0;
    UINT32_T consumed_ticket = 0, published_level_ticket = 0, tank_epoch = 0;
    UINT32_T pending_day = 0, pending_stamp = 0;
    UINT16_T pending_ml = 0;
    /* 运行期间保留本段基准；重启后由新雷达窗口开段，当日累计仍从 KV 恢复。 */
    WATER_INTAKE_SEGMENT_T segment = {0};
    BOOL_T sampling = FALSE;
    (void)arg;
    /* TuyaOS DB 已在 app 主流程中初始化；先恢复 KV，再开始计算/打印水位。 */
    if (water_level_calibration_store_load()) {
        runtime_calibrated = TRUE;
        calibration_source = "kv";
    }
    (void)water_event_log("CAL_LOAD source=%s", calibration_source);
    for (;;) {
        water_stack_monitor_poll("mc1081");
        /* 已有效结算的事件不因后续取桶或关机取消；队列满则在本线程保留并重试。 */
        if (pending_ml && water_intake_submit(pending_ml, pending_day, pending_stamp) == OPRT_OK)
            pending_ml = 0;
        UINT32_T epoch = water_board_intake_epoch();
        UINT32_T observed_tank_epoch = water_board_tank_epoch();
        if (observed_tank_epoch != tank_epoch) {
            tank_epoch = observed_tank_epoch;
            water_level_reset_filters();
            water_board_intake_sample(WATER_INTAKE_NO_LEVEL, epoch);
            tank_place_pending = FALSE;
        }
        BOOL_T removed = TRUE;
        OPERATE_RET hall_rt = water_board_hall_get(&removed);
        if (hall_rt != OPRT_OK || removed) {
            if (sampling) {
                TAL_PR_NOTICE("MC1081 sampling suspended HALL=%s", hall_rt == OPRT_OK ? "removed" : "unknown");
                water_level_reset_filters();
            }
            sampling = FALSE;
            water_board_intake_sample(WATER_INTAKE_NO_LEVEL, epoch);
            tank_place_pending = FALSE;
            if (hall_rt == OPRT_OK) {
                hall_state_known = TRUE;
                hall_removed = TRUE;
            }
            tal_system_sleep(WATER_MC1081_PERIOD_MS);
            continue;
        }
        if (!sampling) TAL_PR_NOTICE("MC1081 sampling resumed: tank present");
        sampling = TRUE;
        if (hall_state_known && hall_removed) {
            tank_placed_ms = (UINT32_T)tal_system_get_millisecond();
            tank_place_pending = TRUE;
            TAL_PR_NOTICE("HALL tank placed; full calibration check in %u ms", WATER_TANK_SETTLE_MS);
        }
        hall_state_known = TRUE;
        hall_removed = FALSE;
        /* 正常启动只配置一次；初始化失败或通信/超时异常才重试。 */
        if (!sg_ready) {
            OPERATE_RET rt = water_mc1081_init();
            static BOOL_T init_failed;
            if (rt == OPRT_OK || !init_failed) (void)water_event_log("SENSOR_INIT rt=%d", rt);
            init_failed = rt != OPRT_OK;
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
        /* 同一轮先读芯片温度，再读 C2～C4，最后合成一条日志。 */
        INT16_T temperature_raw;
        INT32_T temperature_mc;
        WATER_MC1081_SAMPLE_T sample;
        char temp_text[32];
        char cap_text[WATER_MC1081_CHANNEL_COUNT][32];
        if (water_board_hall_get(&removed) != OPRT_OK || removed) continue;
        OPERATE_RET temp_rt = water_mc1081_read_temperature(&temperature_mc, &temperature_raw);
        /* 在启动电容转换前锁定票据，避免拿到期前采集的帧结算。 */
        UINT32_T ticket = water_board_intake_ticket();
        if (water_board_hall_get(&removed) != OPRT_OK || removed) continue;
        /* 雷达高期间以及跨越上升沿的帧不能当作饮水前水位。 */
        BOOL_T before_low = water_board_intake_allowed();
        OPERATE_RET rt = water_mc1081_read(&sample);
        hall_rt = water_board_hall_get(&removed);
        if (hall_rt != OPRT_OK || removed || tank_epoch != water_board_tank_epoch()) {
            /* 转换中取桶/读失败：整帧丢弃，不计算、标定或上报。 */
            if (hall_rt == OPRT_OK && removed) hall_removed = TRUE;
            water_level_reset_filters();
            water_board_intake_sample(WATER_INTAKE_NO_LEVEL, epoch);
            tank_place_pending = FALSE;
            tal_system_sleep(WATER_MC1081_PERIOD_MS);
            continue;
        }

        if (temp_rt == OPRT_OK) {
            unsigned magnitude = (unsigned)(temperature_mc < 0 ? -temperature_mc : temperature_mc);
            snprintf(temp_text, sizeof(temp_text), "%s%u.%03u C(raw=%d)",
                     temperature_mc < 0 ? "-" : "", magnitude / 1000u,
                     magnitude % 1000u, (int)temperature_raw);
        } else {
            snprintf(temp_text, sizeof(temp_text), "ERR(%d)", temp_rt);
        }
        for (UINT_T i = 0; i < WATER_MC1081_CHANNEL_COUNT; ++i) {
            const WATER_MC1081_CHANNEL_SAMPLE_T *ch = &sample.channel[i];
            if (rt != OPRT_OK) {
                snprintf(cap_text[i], sizeof(cap_text[i]), "ERR(%d)", rt);
            } else if (!ch->valid) {
                snprintf(cap_text[i], sizeof(cap_text[i]), "invalid(raw=%u)", (unsigned)ch->raw);
            } else {
                snprintf(cap_text[i], sizeof(cap_text[i]), "%u.%03u pF(raw=%u)",
                         (unsigned)(ch->capacitance_ff / 1000u),
                         (unsigned)(ch->capacitance_ff % 1000u), (unsigned)ch->raw);
            }
        }
        /* 水位滤波只接收有效的三通道帧；温度失败不影响电容计算。 */
        BOOL_T level_valid = (rt == OPRT_OK);
        uint32_t caps_ff[WATER_LEVEL_CHANNEL_COUNT];
        for (UINT_T i = 0; level_valid && i < WATER_LEVEL_CHANNEL_COUNT; ++i) {
            level_valid = sample.channel[i].valid;
            caps_ff[i] = sample.channel[i].capacitance_ff;
        }
        char level_text[8] = "--";
        BOOL_T mqtt_ready = get_mqc_conn_stat();
        UINT32_T now_ms = (UINT32_T)tal_system_get_millisecond();
        if (!mqtt_ready) {
            /* 掉线只清连续在线计时，保留自动上报限频和去重状态。 */
            mqtt_ready_timing = FALSE;
        } else if (!mqtt_ready_timing) {
            mqtt_ready_since_ms = now_ms;
            mqtt_ready_timing = TRUE;
            TAL_PR_NOTICE("MC1081 MQTT ready; defer DP10 report for %u ms",
                          (unsigned)WATER_LEVEL_DP_READY_DELAY_MS);
        }
        static BOOL_T frame_failed;
        if ((!level_valid) != frame_failed)
            (void)water_event_log("SENSOR_FRAME valid=%u rt=%d", (UINT_T)level_valid, rt);
        frame_failed = !level_valid;
        if (!level_valid) water_board_intake_sample(WATER_INTAKE_NO_LEVEL, epoch);
        if (level_valid) {
            /* UART 和 DP108 共用标定请求；实际采样和更新基准均在本任务串行完成。 */
            int calibration_request = water_level_take_calibration_request();
            if (calibration_request == WATER_LEVEL_CAL_EMPTY || calibration_request == WATER_LEVEL_CAL_FULL) {
                WATER_LEVEL_CAL_POINT_E point = (WATER_LEVEL_CAL_POINT_E)calibration_request;
                const char *name = point == WATER_LEVEL_CAL_EMPTY ? "EMPTY" : "FULL";
                if (water_level_apply_calibration(caps_ff, point)) {
                    UINT32_T new_epoch = water_board_intake_invalidate();
                    if (point == WATER_LEVEL_CAL_FULL) {
                        UINT32_T cal_day = 0, cal_stamp;
                        if (!water_intake_clock(&cal_day, &cal_stamp)) cal_day = 0;
                        /* 满杯采集成功后立即以 100% 开段；不改 DP101 或已入队饮水事件。 */
                        segment = (WATER_INTAKE_SEGMENT_T){ .day = cal_day, .epoch = new_epoch,
                            .base = 10000u, .last = 10000u, .valid = true };
                        tank_place_pending = FALSE;
                        TAL_PR_NOTICE("INTAKE full calibration base=10000 day=%u", cal_day);
                        (void)water_event_log("INTAKE_BASE reason=full_cal base=10000 day=%u", cal_day);
                    }
                    runtime_calibrated = TRUE;
                    BOOL_T saved = water_level_calibration_store_save();
                    calibration_source = saved ? "kv" : "runtime";
                    TAL_PR_NOTICE("MC1081 calibration captured point=%s persist=%s C2=%u.%03u C3=%u.%03u C4=%u.%03u pF",
                              name, saved ? "kv" : "failed",
                              (unsigned)(caps_ff[0] / 1000u), (unsigned)(caps_ff[0] % 1000u),
                              (unsigned)(caps_ff[1] / 1000u), (unsigned)(caps_ff[1] % 1000u),
                              (unsigned)(caps_ff[2] / 1000u), (unsigned)(caps_ff[2] % 1000u));
                    (void)water_event_log("CAL_MANUAL point=%s saved=%u ff=%u,%u,%u",
                                          name, (UINT_T)saved, caps_ff[0], caps_ff[1], caps_ff[2]);
                } else {
                    TAL_PR_WARN("MC1081 calibration rejected point=%s: invalid span", name);
                    (void)water_event_log("CAL_MANUAL point=%s invalid_span=1", name);
                }
            }
            unsigned level = water_level_update(caps_ff);
            ++level_sequence;
            snprintf(level_text, sizeof(level_text), "%u.%02u", level / 100u, level % 100u);

            if (tank_place_pending && now_ms - tank_placed_ms >= WATER_TANK_SETTLE_MS) {
                /* 使用本帧算法结果，而非 DP10 的 30 帧上报均值。 */
                tank_place_pending = FALSE;
                if (level > 9500u && water_level_apply_calibration(caps_ff, WATER_LEVEL_CAL_FULL)) {
                    water_board_intake_invalidate();
                    runtime_calibrated = TRUE;
                    BOOL_T saved = water_level_calibration_store_save();
                    calibration_source = saved ? "kv" : "runtime";
                    TAL_PR_NOTICE("HALL auto full calibration applied level=%u.%02u persist=%s",
                                  level / 100u, level % 100u, saved ? "kv" : "failed");
                    (void)water_event_log("CAL_AUTO applied=1 level=%u saved=%u", level, (UINT_T)saved);
                    /* 新标定后的首个基准必须使用新标定下的有效值。 */
                    level = water_level_update(caps_ff);
                    snprintf(level_text, sizeof(level_text), "%u.%02u", level / 100u, level % 100u);
                } else {
                    (void)water_event_log("CAL_AUTO applied=0 level=%u", level);
                    TAL_PR_NOTICE("HALL auto full calibration unchanged level=%u.%02u",
                                  level / 100u, level % 100u);
                }
            }
            /* 见底检测使用每个有效帧的即时算法结果，不等待雷达和饮水结算。 */
            dp_update_low_water(water_level_is_low(level));
            unsigned kind = ticket & WATER_INTAKE_KIND_MASK;
            UINT32_T day, stamp;
            BOOL_T clock_ok = water_intake_clock(&day, &stamp);
            if (before_low && epoch == water_board_intake_epoch() &&
                ticket == water_board_intake_ticket() && water_board_intake_allowed())
                water_board_intake_sample((UINT16_T)level, epoch);
            BOOL_T settled_frame = kind != WATER_INTAKE_IDLE &&
                epoch == water_board_intake_epoch() && ticket == water_board_intake_ticket() &&
                water_board_intake_allowed();
            BOOL_T new_settlement = settled_frame && ticket != published_level_ticket;
            water_board_uv_sample((UINT16_T)level, tank_epoch,
                                  new_settlement && (ticket & WATER_INTAKE_RADAR_EVENT));
            if (new_settlement) {
                published_level_ticket = ticket;
                (void)water_event_log("LEVEL_SAMPLE ticket=%u kind=%u level=%u clock=%u",
                                      ticket, kind, level, (UINT_T)clock_ok);
                water_intake_report_level((UINT16_T)level);
            }
            if (settled_frame && ticket != consumed_ticket && (!pending_ml || !clock_ok)) {
                UINT16_T before = water_board_intake_before(ticket, epoch);
                BOOL_T radar_event = (ticket & WATER_INTAKE_RADAR_EVENT) != 0u;
                WATER_INTAKE_SEGMENT_RESULT_E result = WATER_SEGMENT_WAIT;
                UINT16_T ml = clock_ok ? water_intake_segment_step(&segment, day, epoch,
                    radar_event, before, (UINT16_T)level, &result) : 0u;
                INT_T prev = before == WATER_INTAKE_NO_LEVEL ? -1 : (INT_T)before;
                INT_T base = segment.valid ? (INT_T)segment.base : -1;
                TAL_PR_DEBUG("INTAKE sample ticket=%u kind=%u prev=%d base=%d level=%u used=%u ml=%u seg=%u",
                             ticket, kind, prev, base, level, (UINT_T)segment.counted_ml,
                             (UINT_T)ml, (UINT_T)result);
                if (radar_event || result == WATER_SEGMENT_RESET)
                    (void)water_event_log("INTAKE_WINDOW ticket=%u base=%d level=%u used=%u ml=%u seg=%u clock=%u",
                                          ticket, base, level, (UINT_T)segment.counted_ml,
                                          (UINT_T)ml, (UINT_T)result, (UINT_T)clock_ok);
                if (ml && water_intake_submit(ml, day, stamp) != OPRT_OK) {
                    pending_ml = ml;
                    pending_day = day;
                    pending_stamp = stamp;
                    TAL_PR_WARN("INTAKE DP queue busy; retain settlement in MC1081 task");
                }
                consumed_ticket = ticket;
                water_board_intake_ack(ticket);
            }
            INT_T report_percent = water_level_report_percent();
            if (report_percent != last_queued_percent && mqtt_ready && mqtt_ready_timing &&
                !dp_reports_paused() &&
                now_ms - mqtt_ready_since_ms >= WATER_LEVEL_DP_READY_DELAY_MS &&
                (!report_attempted || now_ms - last_report_ms >= WATER_LEVEL_DP_REPORT_MS)) {
                /* 等待期间不积压旧样本，到期直接提交当前的 30 帧均值。 */
                report_attempted = TRUE;
                last_report_ms = now_ms;
                OPERATE_RET report_rt = set_water_left(report_percent);
                if (report_rt == OPRT_OK) last_queued_percent = report_percent;
                TAL_PR_DEBUG("MC1081 DP10 auto percent=%d enqueue_rt=%d", report_percent, report_rt);
            }
        }
        /* 调试输出限速到 5 Hz，不改变传感器采样和 DP 上报频率。 */
        if (now_ms - last_log_ms >= 200u) {
            last_log_ms = now_ms;
            char dp_text[4] = "--";
            if (level_valid) snprintf(dp_text, sizeof(dp_text), "%u", (unsigned)water_level_report_percent());
            /* 每条水位采样日志同时带出当前空杯/满杯标定值，便于上位机核对算法基准。 */
            uint32_t empty_ff[WATER_LEVEL_CHANNEL_COUNT];
            uint32_t full_ff[WATER_LEVEL_CHANNEL_COUNT];
            char empty_text[48];
            char full_text[48];
            water_level_get_calibration(WATER_LEVEL_CAL_EMPTY, empty_ff);
            water_level_get_calibration(WATER_LEVEL_CAL_FULL, full_ff);
            snprintf(empty_text, sizeof(empty_text), "%u.%03u,%u.%03u,%u.%03u",
                     (unsigned)(empty_ff[0] / 1000u), (unsigned)(empty_ff[0] % 1000u),
                     (unsigned)(empty_ff[1] / 1000u), (unsigned)(empty_ff[1] % 1000u),
                     (unsigned)(empty_ff[2] / 1000u), (unsigned)(empty_ff[2] % 1000u));
            snprintf(full_text, sizeof(full_text), "%u.%03u,%u.%03u,%u.%03u",
                     (unsigned)(full_ff[0] / 1000u), (unsigned)(full_ff[0] % 1000u),
                     (unsigned)(full_ff[1] / 1000u), (unsigned)(full_ff[1] % 1000u),
                     (unsigned)(full_ff[2] / 1000u), (unsigned)(full_ff[2] % 1000u));
            TAL_PR_NOTICE("MC1081 C2=%s | C3=%s | C4=%s | Temp=%s | Ref=%u | Level=%s | DP10=%s | Seq=%u | Cal=%s | Empty=%s | Full=%s",
                          cap_text[0], cap_text[1], cap_text[2], temp_text,
                          rt == OPRT_OK ? (unsigned)sample.raw_reference : 0u,
                          level_text, dp_text, (unsigned)level_sequence,
                          runtime_calibrated ? calibration_source : WATER_LEVEL_CAL_ID, empty_text, full_text);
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
        .stackDepth = 4096,
        .thrdname = "mc1081",
    };
    if (sg_mc1081_thread != NULL) return OPRT_OK;
    return tal_thread_create_and_start(&sg_mc1081_thread, NULL, NULL, mc1081_task, NULL, &cfg);
}
