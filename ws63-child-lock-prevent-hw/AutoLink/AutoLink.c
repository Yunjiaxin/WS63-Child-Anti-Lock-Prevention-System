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

#include "pinctrl.h"
#include "common_def.h"
#include "soc_osal.h"
#include "i2c.h"
#include "gpio.h"
#include "osal_debug.h"
#include "OLED/ssd1306_fonts.h"
#include "OLED/ssd1306.h"
#include "SHT30/sht30.h"
#include "SGP30/sgp30.h"
#include "MQTT/mqtt_demo.h"
#include "SLE/sle_server.h"
#include "SG90/sg90_servo.h"
#include "BUTTON/button_servo.h"
#include "FAN/fan_control.h"
#include "HCSR505/hcsr505.h"
#include "LTE_724UG/LTE_724UG.h"

#include "watchdog.h"
#include "app_init.h"

#define CONFIG_I2C_SCL_MASTER_PIN 15
#define CONFIG_I2C_SDA_MASTER_PIN 16
#define CONFIG_I2C_MASTER_PIN_MODE 2
#define I2C_MASTER_ADDR 0x0
#define I2C_SET_BANDRATE 100000 // 使用100kHz提高稳定性（与AutoLinkdemo一致）
#define I2C_TASK_STACK_SIZE 0x1000
#define I2C_TASK_PRIO 17
#define MQTT_REPORT_INTERVAL 5000 // MQTT上报间隔（毫秒）

/* 全局舵机角度状态，供MQTT命令和本地按钮共同维护
 * 取值：0或90（度），其他值会被规整到这两个值
 * MQTT下行命令通过 set_servo_angle_global() 更新此变量 */
volatile int g_servo_angle = 0;

/* 设置全局舵机角度状态（供mqtt_demo.c调用） */
void set_servo_angle_global(int angle)
{
    if (angle <= 0) {
        g_servo_angle = 0;
    } else if (angle >= 90) {
        g_servo_angle = 90;
    } else {
        g_servo_angle = angle;
    }
    printf("[SERVO] Global angle updated to %d (by MQTT command)\r\n", g_servo_angle);
}

/* 获取全局舵机角度状态（供mqtt_demo.c调用） */
int get_servo_angle_global(void)
{
    return g_servo_angle;
}

void app_i2c_init_pin(void)
{
    uapi_pin_set_mode(CONFIG_I2C_SCL_MASTER_PIN, CONFIG_I2C_MASTER_PIN_MODE);
    uapi_pin_set_mode(CONFIG_I2C_SDA_MASTER_PIN, CONFIG_I2C_MASTER_PIN_MODE);
}

// I2C总线恢复：手动产生9个SCL时钟脉冲 + STOP条件，释放被锁死的总线
void i2c_bus_recovery(void)
{
    printf("I2C bus recovery start...\r\n");

    // 将SCL/SDA切换为GPIO模式
    uapi_pin_set_mode(CONFIG_I2C_SCL_MASTER_PIN, HAL_PIO_FUNC_GPIO);
    uapi_pin_set_mode(CONFIG_I2C_SDA_MASTER_PIN, HAL_PIO_FUNC_GPIO);

    // 设置为输出模式
    uapi_gpio_set_dir(CONFIG_I2C_SCL_MASTER_PIN, GPIO_DIRECTION_OUTPUT);
    uapi_gpio_set_dir(CONFIG_I2C_SDA_MASTER_PIN, GPIO_DIRECTION_OUTPUT);

    // 初始状态：SCL和SDA都拉高
    uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
    uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_HIGH);
    osal_msleep(10);

    // 产生9个SCL时钟脉冲
    for (int i = 0; i < 9; i++) {
        uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_LOW);
        osal_msleep(1);
        uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
        osal_msleep(1);
    }

    // 产生STOP条件：SCL高电平时，SDA从低变高
    uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
    uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_LOW);
    osal_msleep(1);
    uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_HIGH);
    osal_msleep(10);

    printf("I2C bus recovery done.\r\n");
}

// I2C诊断：读取SCL/SDA引脚电平 + 总线恢复（不初始化I2C控制器）
void i2c_diagnose(void)
{
    printf("\r\n===== I2C DIAGNOSE START =====\r\n");

    uapi_pin_set_mode(CONFIG_I2C_SCL_MASTER_PIN, HAL_PIO_FUNC_GPIO);
    uapi_pin_set_mode(CONFIG_I2C_SDA_MASTER_PIN, HAL_PIO_FUNC_GPIO);
    uapi_gpio_set_dir(CONFIG_I2C_SCL_MASTER_PIN, GPIO_DIRECTION_INPUT);
    uapi_gpio_set_dir(CONFIG_I2C_SDA_MASTER_PIN, GPIO_DIRECTION_INPUT);
    osal_msleep(10);

    gpio_level_t scl_level = uapi_gpio_get_val(CONFIG_I2C_SCL_MASTER_PIN);
    gpio_level_t sda_level = uapi_gpio_get_val(CONFIG_I2C_SDA_MASTER_PIN);
    printf("SCL(PIN15) level = %d (1=HIGH/3.3V, 0=LOW/0V)\r\n", scl_level);
    printf("SDA(PIN16) level = %d (1=HIGH/3.3V, 0=LOW/0V)\r\n", sda_level);

    if (scl_level == 0 || sda_level == 0) {
        printf("ERROR: SCL or SDA is LOW! Bus is stuck! Trying recovery...\r\n");
        uapi_gpio_set_dir(CONFIG_I2C_SCL_MASTER_PIN, GPIO_DIRECTION_OUTPUT);
        uapi_gpio_set_dir(CONFIG_I2C_SDA_MASTER_PIN, GPIO_DIRECTION_OUTPUT);
        uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
        uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_HIGH);
        osal_msleep(10);
        for (int i = 0; i < 9; i++) {
            uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_LOW);
            osal_msleep(1);
            uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
            osal_msleep(1);
        }
        uapi_gpio_set_val(CONFIG_I2C_SCL_MASTER_PIN, GPIO_LEVEL_HIGH);
        uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_LOW);
        osal_msleep(1);
        uapi_gpio_set_val(CONFIG_I2C_SDA_MASTER_PIN, GPIO_LEVEL_HIGH);
        osal_msleep(10);

        uapi_gpio_set_dir(CONFIG_I2C_SCL_MASTER_PIN, GPIO_DIRECTION_INPUT);
        uapi_gpio_set_dir(CONFIG_I2C_SDA_MASTER_PIN, GPIO_DIRECTION_INPUT);
        osal_msleep(10);
        scl_level = uapi_gpio_get_val(CONFIG_I2C_SCL_MASTER_PIN);
        sda_level = uapi_gpio_get_val(CONFIG_I2C_SDA_MASTER_PIN);
        printf("After recovery: SCL=%d, SDA=%d\r\n", scl_level, sda_level);
        if (scl_level == 0 || sda_level == 0) {
            printf("Recovery FAILED! Hardware issue: device holding SDA LOW.\r\n");
        } else {
            printf("Recovery SUCCESS! Bus released.\r\n");
        }
    } else {
        printf("SCL/SDA both HIGH, pull-up OK.\r\n");
    }
    printf("===== I2C DIAGNOSE END =====\r\n\r\n");
}

// I2C总线扫描（在I2C初始化后调用）
void i2c_scan_bus(void)
{
    printf("Scanning I2C bus (0x01-0x7F)...\r\n");
    int found = 0;
    i2c_data_t scan_data = {0};
    uint8_t dummy = 0;
    scan_data.send_buf = &dummy;
    scan_data.send_len = 1; // 发送1个字节，WS63不支持0长度写
    scan_data.receive_buf = NULL;
    scan_data.receive_len = 0;

    for (uint16_t addr = 1; addr < 0x80; addr++) {
        errcode_t ret = uapi_i2c_master_write(1, addr, &scan_data);
        if (ret == ERRCODE_SUCC) {
            printf("  Found device at address 0x%02X\r\n", addr);
            found++;
        }
    }

    if (found == 0) {
        printf("No I2C device found! Check wiring/power/pull-up.\r\n");
    } else {
        printf("Total %d device(s) found.\r\n", found);
    }
}

void OledTask(void)
{
    printf("OledTask started\r\n");

    // ===== LTE/M100M 初始化（仅初始化模块，短信由GPIO14按钮触发发送） =====
    printf("===== LTE/M100M Init Start =====\r\n");
    air724ug_init();
    osal_msleep(1000);
    int lte_ret = air724ug_module_init();
    if (lte_ret == 0) {
        printf("LTE module init OK, SMS will be sent via GPIO14 button\r\n");
    } else {
        printf("LTE module init failed, ret=%d\r\n", lte_ret);
    }
    printf("===== LTE Init Done, starting MQTT now =====\r\n");

    // LTE完成后才创建MQTT任务（避免UART接收冲突）
    mqtt_init_queue();
    osal_kthread_lock();
    osal_task *mqtt_taskid =
        osal_kthread_create((osal_kthread_handler)mqtt_task, 0, "MqttDemoTask", MQTT_STA_TASK_STACK_SIZE);
    if (mqtt_taskid != NULL) {
        osal_kthread_set_priority(mqtt_taskid, MQTT_STA_TASK_PRIO);
        osal_kfree(mqtt_taskid);
    }
    osal_kthread_unlock();

    // 先执行I2C诊断，检查引脚电平和总线恢复
    i2c_diagnose();

    uint32_t baudrate = I2C_SET_BANDRATE;
    uint32_t hscode = I2C_MASTER_ADDR;

    app_i2c_init_pin();
    errcode_t ret = uapi_i2c_master_init(1, baudrate, hscode);
    if (ret != 0) {
        printf("i2c init failed, ret = %0x\r\n", ret);
        return;
    } else {
        printf("i2c init OK\r\n");
    }

    osal_msleep(100);

    // 扫描I2C总线上的设备
    i2c_scan_bus();

    osal_msleep(200);

    // 初始化SHT30
    ret = sht30_init();
    if (ret != ERRCODE_SUCC) {
        printf("sht30 init failed, ret = 0x%X\r\n", ret);
    } else {
        printf("sht30 init OK\r\n");
    }
    osal_msleep(200);

    // 初始化SGP30
    ret = sgp30_init();
    if (ret != ERRCODE_SUCC) {
        printf("sgp30 init failed, ret = 0x%X\r\n", ret);
    } else {
        printf("sgp30 init OK\r\n");
    }
    osal_msleep(200);

    // 初始化OLED
    ssd1306_Init();
    ssd1306_Fill(Black);
    ssd1306_SetCursor(0, 0);
    ssd1306_DrawString("Sensors Test", Font_7x10, White);
    ssd1306_UpdateScreen();
    osal_msleep(500);

    // 初始化舵机PWM
    sg90_servo_init();
    printf("SG90 servo init done\r\n");
    // 初始化两个按钮（GPIO10控制舵机，GPIO14控制风扇，下降沿触发）
    button_servo_init();
    printf("Buttons init done\r\n");

    // 初始化风扇（GPIO13，高电平触发转动）
    fan_init();
    printf("Fan init done\r\n");

    // 初始化HC-SR505人体红外传感器（GPIO12）
    hcsr505_init();

    // 舵机角度状态改为全局变量，便于MQTT命令同步
    // 0=0°, 1=90°（本地按钮只切换0/90两档）

    // 注意：MQTT队列和任务已在 oled_entry() 中初始化和启动
    // 这里只需要等待MQTT连接建立即可
    osal_msleep(3000); // 等待WiFi连接和MQTT连接建立

    sht30_data_t sht30_data = {0};
    sgp30_data_t sgp30_data = {0};
    char disp_buf[64];
    int motion_detected = 0; // HC-SR505人体检测状态

    // SGP30要求每1秒读取一次，DHT11要求≥2秒间隔
    // 主循环1秒，DHT11每2次读取一次
    static uint32_t dht11_counter = 0;
    static uint32_t mqtt_counter = 0;
    static uint32_t oled_counter = 0;

    while (1) {
        // 每次都读取SGP30（必须1秒间隔，否则基线漂移导致数值累加）
        ret = sgp30_read_air_quality(&sgp30_data);
        if (ret == ERRCODE_SUCC) {
            printf("CO2: %d ppm, TVOC: %d ppb\r\n", sgp30_data.CO2_eq, sgp30_data.TVOC);
        } else {
            printf("SGP30 read failed! ret = 0x%X\r\n", ret);
        }

        // DHT11每2秒读取一次（计数器控制）
        dht11_counter++;
        if (dht11_counter >= 2) {
            dht11_counter = 0;
            ret = sht30_read_data(SHT30_I2C_BUS, &sht30_data);
            if (ret == ERRCODE_SUCC) {
                printf("Humidity: %.1f%%, Temperature: %.1fC\r\n", sht30_data.humidity, sht30_data.temperature);
            } else {
                printf("SHT30 read failed! ret = 0x%X\r\n", ret);
            }
        }

        // 每次读取HC-SR505人体红外传感器
        hcsr505_state_t motion = hcsr505_read();
        int raw_gpio = hcsr505_read_raw();
        if (motion == HCSR505_DETECTED) {
            motion_detected = 1;
            printf("HC-SR505: MOTION DETECTED! (GPIO12=%d)\r\n", raw_gpio);
        } else {
            motion_detected = 0;
            printf("HC-SR505: No motion (GPIO12=%d)\r\n", raw_gpio);
        }

        // OLED每2秒刷新一次
        oled_counter++;
        if (oled_counter >= 2) {
            oled_counter = 0;
            ssd1306_Fill(Black);

            // 第一行：温度
            snprintf(disp_buf, sizeof(disp_buf), "Temp: %.1fC", sht30_data.temperature);
            ssd1306_SetCursor(0, 0);
            ssd1306_DrawString(disp_buf, Font_7x10, White);

            // 第二行：湿度
            snprintf(disp_buf, sizeof(disp_buf), "Humidity: %.1f%%", sht30_data.humidity);
            ssd1306_SetCursor(0, 16);
            ssd1306_DrawString(disp_buf, Font_7x10, White);

            // 第三行：CO2
            snprintf(disp_buf, sizeof(disp_buf), "CO2: %d ppm", sgp30_data.CO2_eq);
            ssd1306_SetCursor(0, 32);
            ssd1306_DrawString(disp_buf, Font_7x10, White);

            // 第四行：TVOC
            snprintf(disp_buf, sizeof(disp_buf), "TVOC: %d ppb", sgp30_data.TVOC);
            ssd1306_SetCursor(0, 48);
            ssd1306_DrawString(disp_buf, Font_7x10, White);

            ssd1306_UpdateScreen();
        }

        // MQTT每5秒上报一次（使用全局舵机状态，确保手机控制不会被覆盖）
        mqtt_counter++;
        if (mqtt_counter >= 5) {
            printf("Sending sensor data to MQTT: temp=%.1f, humi=%.1f, CO2=%d, TVOC=%d, motion=%d, fan=%d\r\n",
                   sht30_data.temperature, sht30_data.humidity, sgp30_data.CO2_eq, sgp30_data.TVOC, motion_detected,
                   fan_get_status());
            int ret = mqtt_send_sensor_data(sht30_data.temperature, sht30_data.humidity, sgp30_data.CO2_eq,
                                            sgp30_data.TVOC, motion_detected);
            if (ret == 0) {
                printf("mqtt_send_sensor_data success\r\n");
            } else {
                printf("mqtt_send_sensor_data failed, ret=%d\r\n", ret);
            }
            mqtt_counter = 0;
        }

        // 检测GPIO10按钮按下，控制舵机切换角度（同时更新全局状态）
        if (button_servo_pressed()) {
            if (g_servo_angle == 0) {
                g_servo_angle = 90;
                printf("Servo button pressed, rotating to 90 degrees.\r\n");
                sg90_set_angle(90);
            } else {
                g_servo_angle = 0;
                printf("Servo button pressed, rotating to 0 degrees.\r\n");
                sg90_set_angle(0);
            }
        }

        // 检测GPIO14按钮按下，发送中文短信（防儿童误锁系统报警）
        if (button_sms_pressed()) {
            printf("SMS button pressed, sending Chinese SMS...\r\n");
            int sms_ret = air724ug_send_sms("18646119819", "警告：防儿童误锁系统已触发，请及时处理！");
            if (sms_ret == 0) {
                printf("Chinese SMS sent successfully via button!\r\n");
            } else {
                printf("Chinese SMS failed via button, ret=%d\r\n", sms_ret);
            }
        }

        osal_msleep(1000); // 1秒间隔，满足SGP30要求
    }
}

void oled_entry(void)
{
    uint32_t ret;
    osal_task *taskid;

    // 关闭看门狗（与官方一致，防止MQTT长操作导致重启）
    uapi_watchdog_disable();

    // 只创建OledTask（LTE初始化和MQTT任务在OledTask内部启动）
    osal_kthread_lock();
    taskid = osal_kthread_create((osal_kthread_handler)OledTask, NULL, "OledTask", I2C_TASK_STACK_SIZE);
    ret = osal_kthread_set_priority(taskid, I2C_TASK_PRIO);
    if (ret != OSAL_SUCCESS) {
        printf("create OledTask failed.\n");
    }
    osal_kthread_unlock();
}

app_run(oled_entry);