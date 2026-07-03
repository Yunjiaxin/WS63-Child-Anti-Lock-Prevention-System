/*
 * Copyright (c) HiSilicon (Shanghai) Technologies Co., Ltd. 2023-2023. All rights reserved.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "fan_control.h"
#include "pinctrl.h"
#include "gpio.h"
#include "hal_gpio.h"
#include "common_def.h"
#include "platform_core.h"
#include "soc_osal.h"

#define FAN_GPIO 13 // 风扇接GPIO13（GPIO0-11被QSPI Flash占用，不能用）
/* 风扇低电平有效：LOW=开，HIGH=关 */

static volatile int g_fan_status = 0;

void fan_init(void)
{
    uapi_pin_set_mode(FAN_GPIO, HAL_PIO_FUNC_GPIO);
    gpio_select_core(FAN_GPIO, CORES_APPS_CORE);
    /* 风扇低电平有效，初始设置为HIGH（关闭）避免上电转动 */
    uapi_gpio_set_val(FAN_GPIO, GPIO_LEVEL_HIGH);
    uapi_gpio_set_dir(FAN_GPIO, GPIO_DIRECTION_OUTPUT);
    uapi_gpio_set_val(FAN_GPIO, GPIO_LEVEL_HIGH);
    /* 再次确认HIGH，防止驱动初始化过程中电平被翻转 */
    osal_msleep(5);
    uapi_gpio_set_val(FAN_GPIO, GPIO_LEVEL_HIGH);
    g_fan_status = 0;
    printf("Fan init OK (GPIO%d, default OFF - GPIO HIGH, active-LOW)\r\n", FAN_GPIO);
}

void fan_on(void)
{
    /* 低电平有效：输出LOW开启风扇 */
    uapi_gpio_set_val(FAN_GPIO, GPIO_LEVEL_LOW);
    osal_msleep(10);
    int val = uapi_gpio_get_val(FAN_GPIO);
    g_fan_status = 1;
    printf("Fan turned ON - GPIO set to LOW, readback=%d (GPIO%d)\r\n", val, FAN_GPIO);
}

void fan_off(void)
{
    /* 低电平有效：输出HIGH关闭风扇 */
    uapi_gpio_set_val(FAN_GPIO, GPIO_LEVEL_HIGH);
    osal_msleep(10);
    int val = uapi_gpio_get_val(FAN_GPIO);
    g_fan_status = 0;
    printf("Fan turned OFF - GPIO set to HIGH, readback=%d (GPIO%d)\r\n", val, FAN_GPIO);
}

void fan_toggle(void)
{
    if (g_fan_status) {
        fan_off();
    } else {
        fan_on();
    }
}

int fan_get_status(void)
{
    return g_fan_status;
}