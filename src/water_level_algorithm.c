#include "water_level_algorithm.h"
#include "water_level_calibration.h"

/* 有效样本按时间顺序存放；窗口未满时直接使用已有样本。 */
static double sg_median[WATER_LEVEL_MEDIAN_WINDOW];
static double sg_average[WATER_LEVEL_AVERAGE_WINDOW];
static unsigned sg_median_count;
static unsigned sg_average_count;

/* DP 上报窗口独立于串口算法，缓存最近 30 个有效算法输出（单位 0.01%）。 */
#define WATER_LEVEL_REPORT_WINDOW 30u
static uint16_t sg_report_levels[WATER_LEVEL_REPORT_WINDOW];
static uint32_t sg_report_sum;
static unsigned sg_report_count;
static unsigned sg_report_next;

static uint16_t push_report_level(uint16_t level)
{
    if (sg_report_count == WATER_LEVEL_REPORT_WINDOW) {
        sg_report_sum -= sg_report_levels[sg_report_next];
    } else {
        ++sg_report_count;
    }
    sg_report_levels[sg_report_next] = level;
    sg_report_sum += level;
    sg_report_next = (sg_report_next + 1u) % WATER_LEVEL_REPORT_WINDOW;
    return level;
}

uint8_t water_level_report_percent(void)
{
    if (sg_report_count == 0) return 0;

    /* 先对窗口求平均，再四舍五入到 DP10 的整数百分比。 */
    uint32_t divisor = 100u * sg_report_count;
    return (uint8_t)((sg_report_sum + divisor / 2u) / divisor);
}

static void push(double *buffer, unsigned *count, unsigned capacity, double value)
{
    if (*count == capacity) {
        for (unsigned i = 1; i < capacity; ++i) buffer[i - 1] = buffer[i];
        --*count;
    }
    buffer[(*count)++] = value;
}

uint16_t water_level_update(const uint32_t cap_ff[WATER_LEVEL_CHANNEL_COUNT])
{
    static const double empty[] = WATER_LEVEL_EMPTY_PF;
    static const double full[] = WATER_LEVEL_FULL_PF;
    double delta = 0.0, span = 0.0;
    double sorted[WATER_LEVEL_MEDIAN_WINDOW];
    for (unsigned i = 0; i < WATER_LEVEL_CHANNEL_COUNT; ++i) {
        delta += (double)cap_ff[i] / 1000.0 - empty[i];
        span += full[i] - empty[i];
    }
    push(sg_median, &sg_median_count, WATER_LEVEL_MEDIAN_WINDOW, delta / span * 100.0);
    /* 排序副本，保留原窗口的采样顺序。 */
    for (unsigned i = 0; i < sg_median_count; ++i) {
        unsigned j = i;
        while (j > 0 && sorted[j - 1] > sg_median[i]) {
            sorted[j] = sorted[j - 1];
            --j;
        }
        sorted[j] = sg_median[i];
    }
    unsigned mid = sg_median_count / 2u;
    double med = sg_median_count % 2u ? sorted[mid] : (sorted[mid - 1] + sorted[mid]) / 2.0;
    push(sg_average, &sg_average_count, WATER_LEVEL_AVERAGE_WINDOW, med);
    double sum = 0.0;
    for (unsigned i = 0; i < sg_average_count; ++i) sum += sg_average[i];
    double percent = sum / sg_average_count;
    if (percent <= 0.0) return push_report_level(0);
    if (percent >= 100.0) return push_report_level(10000);

    /* 与上位机 round(percent * 100) 同口径：恰好一半时取偶数。 */
    double scaled = percent * 100.0;
    uint16_t rounded = (uint16_t)scaled;
    double fraction = scaled - rounded;
    if (fraction > 0.5 || (fraction == 0.5 && (rounded & 1u))) ++rounded;
    return push_report_level(rounded);
}
