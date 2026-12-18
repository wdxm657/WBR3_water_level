#ifndef WATER_MC1081_H
#define WATER_MC1081_H

#include "tuya_cloud_types.h"

/* 改为 0 可关闭开机采样任务。 */
#ifndef WATER_MC1081_ENABLE
#define WATER_MC1081_ENABLE 1
#endif

/* MC1081L 固定为 0x71；MC1081S 按 ADDR 接线选择 0x70～0x73。 */
#ifndef WATER_MC1081_ADDR
#define WATER_MC1081_ADDR 0x71u
#endif

/* 板上三个电极依次接 C2、C3、C4。 */
#define WATER_MC1081_FIRST_CHANNEL 2u
#define WATER_MC1081_CHANNEL_COUNT 3u

#ifndef WATER_MC1081_PERIOD_MS
#define WATER_MC1081_PERIOD_MS 1000u
#endif

typedef struct {
    UINT16_T raw;           /* 电极通道计数。 */
    BOOL_T valid;           /* FALSE 表示通道溢出或计数为零。 */
    UINT32_T capacitance_ff; /* 估算值，单位 fF（1000 fF = 1 pF）。 */
} WATER_MC1081_CHANNEL_SAMPLE_T;

typedef struct {
    UINT16_T raw_reference; /* 三路共用的同次测量内部参比计数。 */
    WATER_MC1081_CHANNEL_SAMPLE_T channel[WATER_MC1081_CHANNEL_COUNT]; /* C2、C3、C4。 */
} WATER_MC1081_SAMPLE_T;

/* 初始化和读取须由同一任务串行调用；使用自动采样时由采样任务独占。 */
OPERATE_RET water_mc1081_init(VOID_T);
OPERATE_RET water_mc1081_read(WATER_MC1081_SAMPLE_T *sample);

/* 读取芯片内部温度；温度单位为毫摄氏度，raw 为有符号寄存器原码。 */
OPERATE_RET water_mc1081_read_temperature(INT32_T *temperature_mc, INT16_T *raw);

/* 启动独立采样任务，在设备启动时调用一次。 */
OPERATE_RET water_mc1081_start(VOID_T);

#endif
