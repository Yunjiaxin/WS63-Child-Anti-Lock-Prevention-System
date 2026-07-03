#include "hcsr505.h"
#include "pinctrl.h"
#include "gpio.h"
#include "hal_gpio.h"
#include "common_def.h"
#include "soc_osal.h"
#include "app_init.h"

// HC-SR505 数据引脚：GPIO12
#define HCSR505_PIN 12

// 软件去抖配置：连续检测到N次低电平才认为"无人"
// 主循环1秒调用一次，3次=3秒确认离开（避免人短暂静止被误判为离开）
#define HCSR505_LEAVE_CONFIRM_COUNT 3

static volatile int g_last_state = 0;      // 上次检测状态（1=有人,0=无人）
static volatile int g_low_level_count = 0; // 连续低电平计数

errcode_t hcsr505_init(void)
{
    // 配置为 GPIO 功能
    uapi_pin_set_mode(HCSR505_PIN, HAL_PIO_FUNC_GPIO);
    // 选择 APPS 核
    gpio_select_core(HCSR505_PIN, CORES_APPS_CORE);
    // 配置为输入方向
    uapi_gpio_set_dir(HCSR505_PIN, GPIO_DIRECTION_INPUT);
    // 设置内部下拉电阻
    uapi_pin_set_pull(HCSR505_PIN, PIN_PULL_TYPE_DOWN);

    g_last_state = 0;
    g_low_level_count = 0;
    printf("HC-SR505 init OK (GPIO12, input pull-down)\r\n");
    return ERRCODE_SUCC;
}

hcsr505_state_t hcsr505_read(void)
{
    gpio_level_t level = uapi_gpio_get_val(HCSR505_PIN);

    if (level == GPIO_LEVEL_HIGH) {
        // 检测到高电平 = 有人，立即返回，并重置低电平计数
        g_last_state = 1;
        g_low_level_count = 0;
        return HCSR505_DETECTED;
    } else {
        // 低电平：可能是人离开，但需要连续确认
        if (g_last_state == 1) {
            g_low_level_count++;
            if (g_low_level_count >= HCSR505_LEAVE_CONFIRM_COUNT) {
                // 连续N次低电平，确认人已离开
                g_last_state = 0;
                return HCSR505_NO_DETECTION;
            }
            // 仍在确认期内，保持上一次状态（有人）
            return HCSR505_DETECTED;
        } else {
            g_low_level_count = 0;
            return HCSR505_NO_DETECTION;
        }
    }
}

int hcsr505_read_raw(void)
{
    return (int)uapi_gpio_get_val(HCSR505_PIN);
}
