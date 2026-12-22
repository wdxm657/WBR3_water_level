#include "board_io.h"
#include "tal_log.h"
#include "tkl_gpio.h"

OPERATE_RET water_board_io_init(VOID_T)
{
    static const struct {
        TUYA_GPIO_NUM_E pin;
        const CHAR_T *name;
        TUYA_GPIO_BASE_CFG_T config;
    } pins[] = {
        {WATER_MOTOR_CON_PIN, "Motor_CON", { .mode = TUYA_GPIO_PUSH_PULL,
            .direct = TUYA_GPIO_OUTPUT, .level = !WATER_MOTOR_OFF_LEVEL }},
        {WATER_UV_CON_PIN, "UV_CON", { .mode = TUYA_GPIO_PUSH_PULL,
            .direct = TUYA_GPIO_OUTPUT, .level = !WATER_UV_OFF_LEVEL }},
        /* HALL 与雷达 O 先按外部电路驱动的输入配置，不加内部上下拉。 */
        {WATER_HALL_PIN, "HALL", { .mode = TUYA_GPIO_HIGH_IMPEDANCE, .direct = TUYA_GPIO_INPUT }},
        {WATER_RADAR_O_PIN, "O", { .mode = TUYA_GPIO_HIGH_IMPEDANCE, .direct = TUYA_GPIO_INPUT }},
        /* K1 按按下接地的方式配置，空闲由内部上拉保持高电平。 */
        {WATER_K1_PIN, "K1", { .mode = TUYA_GPIO_PULLUP, .direct = TUYA_GPIO_INPUT }},
    };
    OPERATE_RET result = OPRT_OK;
    /* 单个 IO 初始化失败时仍继续配置其他 IO，返回首个错误。 */
    for (UINT_T i = 0; i < sizeof(pins) / sizeof(pins[0]); ++i) {
        OPERATE_RET rt = tkl_gpio_init(pins[i].pin, &pins[i].config);
        if (rt != OPRT_OK) {
            TAL_PR_ERR("board IO init failed: %s PA%u rt=%d", pins[i].name, (unsigned)pins[i].pin, rt);
            if (result == OPRT_OK) result = rt;
        }
    }
    return result;
}
