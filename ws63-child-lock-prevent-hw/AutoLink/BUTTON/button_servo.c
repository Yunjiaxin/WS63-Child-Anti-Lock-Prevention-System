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

#include "button_servo.h"
#include "pinctrl.h"
#include "common_def.h"
#include "soc_osal.h"
#include "gpio.h"
#include "hal_gpio.h"
#include "app_init.h"

#define BUTTON_SERVO_GPIO 10 // 舵机控制按钮 GPIO10
#define BUTTON_SMS_GPIO 14   // 短信发送按钮 GPIO14（GPIO0-11被QSPI Flash占用，GPIO5也是QSPI CS不能用）
#define DEBOUNCE_MS 200      // 按键防抖时间

static volatile int g_servo_button_pressed = 0;
static volatile int g_sms_button_pressed = 0;
static uint32_t g_servo_last_press_time = 0;
static uint32_t g_sms_last_press_time = 0;

static void gpio_servo_callback_func(pin_t pin, uintptr_t param)
{
    UNUSED(pin);
    UNUSED(param);
    uint32_t now = osal_jiffies_to_msecs(osal_get_jiffies());
    if ((now - g_servo_last_press_time) >= DEBOUNCE_MS) {
        g_servo_last_press_time = now;
        g_servo_button_pressed = 1;
        printf("Servo button (GPIO10) pressed.\r\n");
    }
}

static void gpio_sms_callback_func(pin_t pin, uintptr_t param)
{
    UNUSED(pin);
    UNUSED(param);
    uint32_t now = osal_jiffies_to_msecs(osal_get_jiffies());
    if ((now - g_sms_last_press_time) >= DEBOUNCE_MS) {
        g_sms_last_press_time = now;
        g_sms_button_pressed = 1;
        printf("SMS button (GPIO14) pressed.\r\n");
    }
}

void button_servo_init(void)
{
    errcode_t ret;

    // 初始化GPIO10按钮（控制舵机）
    uapi_pin_set_mode(BUTTON_SERVO_GPIO, HAL_PIO_FUNC_GPIO);
    gpio_select_core(BUTTON_SERVO_GPIO, CORES_APPS_CORE);
    uapi_gpio_set_dir(BUTTON_SERVO_GPIO, GPIO_DIRECTION_INPUT);
    uapi_pin_set_pull(BUTTON_SERVO_GPIO, PIN_PULL_TYPE_UP); // 内部上拉，按钮按下接地触发下降沿
    ret = uapi_gpio_register_isr_func(BUTTON_SERVO_GPIO, GPIO_INTERRUPT_FALLING_EDGE, gpio_servo_callback_func);
    if (ret != 0) {
        printf("Servo button ISR register FAILED! ret = 0x%X\r\n", ret);
        uapi_gpio_unregister_isr_func(BUTTON_SERVO_GPIO);
    } else {
        printf("Servo button init OK (GPIO10, falling edge, pull-up)\r\n");
    }

    // 初始化GPIO14按钮（控制短信发送）
    uapi_pin_set_mode(BUTTON_SMS_GPIO, HAL_PIO_FUNC_GPIO);
    gpio_select_core(BUTTON_SMS_GPIO, CORES_APPS_CORE);
    uapi_gpio_set_dir(BUTTON_SMS_GPIO, GPIO_DIRECTION_INPUT);
    uapi_pin_set_pull(BUTTON_SMS_GPIO, PIN_PULL_TYPE_UP); // 内部上拉，按钮按下接地触发下降沿
    ret = uapi_gpio_register_isr_func(BUTTON_SMS_GPIO, GPIO_INTERRUPT_FALLING_EDGE, gpio_sms_callback_func);
    if (ret != 0) {
        printf("SMS button ISR register FAILED! ret = 0x%X\r\n", ret);
        uapi_gpio_unregister_isr_func(BUTTON_SMS_GPIO);
    } else {
        printf("SMS button init OK (GPIO14, falling edge, pull-up)\r\n");
    }
}

int button_servo_pressed(void)
{
    if (g_servo_button_pressed) {
        g_servo_button_pressed = 0;
        return 1;
    }
    return 0;
}

int button_sms_pressed(void)
{
    if (g_sms_button_pressed) {
        g_sms_button_pressed = 0;
        return 1;
    }
    return 0;
}