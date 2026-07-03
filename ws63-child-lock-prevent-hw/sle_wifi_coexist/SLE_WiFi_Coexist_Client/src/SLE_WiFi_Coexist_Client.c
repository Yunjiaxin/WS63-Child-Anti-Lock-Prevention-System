/**
# Copyright (C) 2024 HiHope Open Source Organization .
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
 */
#include "securec.h"
#include "sle_device_discovery.h"
#include "sle_connection_manager.h"
#include "sle_ssap_client.h"
#include "soc_osal.h"
#include "app_init.h"
#include "common_def.h"
#include "cmsis_os2.h"
#include "debug_print.h"
#include "pinctrl.h"
#include "gpio.h"
#include "hal_gpio.h"

#define SLE_MTU_SIZE_DEFAULT 300
#define SLE_SEEK_INTERVAL_DEFAULT 100
#define SLE_SEEK_WINDOW_DEFAULT 100
#define UUID_16BIT_LEN 2
#define UUID_128BIT_LEN 16

/* 舵机控制类型 */
typedef enum {
    EXAMPLE_CONTORL_SERVO_EXIT = 0x00,
    EXAMPLE_CONTORL_SERVO_0 = 0x01,
    EXAMPLE_CONTORL_SERVO_90 = 0x02,
} example_control_servo_type_t;

/* 风扇控制类型 */
typedef enum {
    EXAMPLE_CONTORL_FAN_EXIT = 0x00,
    EXAMPLE_CONTORL_FAN_ON = 0x01,
    EXAMPLE_CONTORL_FAN_OFF = 0x02,
} example_control_fan_type_t;

/* ============ 全局变量 ============ */
static sle_announce_seek_callbacks_t g_seek_cbk = {0};
static sle_connection_callbacks_t g_connect_cbk = {0};
static ssapc_callbacks_t g_ssapc_cbk = {0};
static sle_addr_t g_remote_addr = {0};
static uint16_t g_conn_id = 0;
static ssapc_find_service_result_t g_find_service_result = {0};
static uint16_t g_property_handle = 0; /* 用于写入的 Property Handle */
static volatile uint8_t g_sle_connected = 0;

/* ============ 按钮控制 ============ */
#define BUTTON_GPIO 10
#define BUTTON_FAN_GPIO 14
#define BUTTON_TASK_STACK_SIZE 0x1000
#define BUTTON_TASK_PRIO 17
static volatile uint8_t g_button_pressed = 0;
static volatile uint8_t g_fan_button_pressed = 0;
static volatile uint8_t g_servo_angle = 0; /* 0=0°, 1=90° */
static volatile uint8_t g_fan_state = 0;   /* 0=OFF, 1=ON */

static void button_gpio_callback_func(pin_t pin, uintptr_t param)
{
    UNUSED(pin);
    UNUSED(param);
    if (pin == BUTTON_GPIO) {
        g_button_pressed = 1;
    } else if (pin == BUTTON_FAN_GPIO) {
        g_fan_button_pressed = 1;
    }
}

static errcode_t example_control_serverboard_servo_by_write_req(uint8_t client_id,
                                                                uint16_t conn_id,
                                                                example_control_servo_type_t servo_operation)
{
    ssapc_write_param_t param = {0};
    param.handle = g_property_handle;
    param.type = SSAP_PROPERTY_TYPE_VALUE;

    if (servo_operation == EXAMPLE_CONTORL_SERVO_EXIT) {
        return ERRCODE_SUCC;
    } else if (servo_operation == EXAMPLE_CONTORL_SERVO_90) {
        uint8_t write_req_data[] = {'S', 'E', 'R', 'V', 'O', '_', '9', '0'};
        param.data_len = sizeof(write_req_data);
        param.data = write_req_data;
        PRINT("[SLE Client] Sending SERVO_90, property_handle:0x%x\r\n", param.handle);
    } else if (servo_operation == EXAMPLE_CONTORL_SERVO_0) {
        uint8_t write_req_data[] = {'S', 'E', 'R', 'V', 'O', '_', '0'};
        param.data_len = sizeof(write_req_data);
        param.data = write_req_data;
        PRINT("[SLE Client] Sending SERVO_0, property_handle:0x%x\r\n", param.handle);
    }

    return ssapc_write_req(client_id, conn_id, &param);
}

static errcode_t example_control_serverboard_fan_by_write_req(uint8_t client_id,
                                                              uint16_t conn_id,
                                                              example_control_fan_type_t fan_operation)
{
    ssapc_write_param_t param = {0};
    param.handle = g_property_handle;
    param.type = SSAP_PROPERTY_TYPE_VALUE;

    if (fan_operation == EXAMPLE_CONTORL_FAN_EXIT) {
        return ERRCODE_SUCC;
    } else if (fan_operation == EXAMPLE_CONTORL_FAN_ON) {
        uint8_t write_req_data[] = {'F', 'A', 'N', '_', 'O', 'N'};
        param.data_len = sizeof(write_req_data);
        param.data = write_req_data;
        PRINT("[SLE Client] Sending FAN_ON, property_handle:0x%x\r\n", param.handle);
    } else if (fan_operation == EXAMPLE_CONTORL_FAN_OFF) {
        uint8_t write_req_data[] = {'F', 'A', 'N', '_', 'O', 'F', 'F'};
        param.data_len = sizeof(write_req_data);
        param.data = write_req_data;
        PRINT("[SLE Client] Sending FAN_OFF, property_handle:0x%x\r\n", param.handle);
    }

    return ssapc_write_req(client_id, conn_id, &param);
}

static int button_task(const char *arg)
{
    unused(arg);

    /* 初始化舵机按钮GPIO */
    uapi_pin_set_mode(BUTTON_GPIO, HAL_PIO_FUNC_GPIO);
    gpio_select_core(BUTTON_GPIO, CORES_APPS_CORE);
    uapi_gpio_set_dir(BUTTON_GPIO, GPIO_DIRECTION_INPUT);

    /* 初始化风扇按钮GPIO */
    uapi_pin_set_mode(BUTTON_FAN_GPIO, HAL_PIO_FUNC_GPIO);
    gpio_select_core(BUTTON_FAN_GPIO, CORES_APPS_CORE);
    uapi_gpio_set_dir(BUTTON_FAN_GPIO, GPIO_DIRECTION_INPUT);

    /* 注册两个按钮的中断 */
    errcode_t ret = uapi_gpio_register_isr_func(BUTTON_GPIO, GPIO_INTERRUPT_FALLING_EDGE, button_gpio_callback_func);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Client] button ISR register fail, ret:0x%x\r\n", ret);
        uapi_gpio_unregister_isr_func(BUTTON_GPIO);
    }

    ret = uapi_gpio_register_isr_func(BUTTON_FAN_GPIO, GPIO_INTERRUPT_FALLING_EDGE, button_gpio_callback_func);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Client] fan button ISR register fail, ret:0x%x\r\n", ret);
        uapi_gpio_unregister_isr_func(BUTTON_FAN_GPIO);
    }

    PRINT("[SLE Client] button task started, GPIO%d and GPIO%d\r\n", BUTTON_GPIO, BUTTON_FAN_GPIO);

    while (1) {
        if (g_button_pressed) {
            g_button_pressed = 0;

            PRINT("[SLE Client] Button (GPIO%d) pressed! connected:%d, property_handle:0x%04x\r\n", BUTTON_GPIO,
                  g_sle_connected, g_property_handle);

            if (g_sle_connected && g_property_handle != 0) {
                g_servo_angle = !g_servo_angle;
                if (g_servo_angle) {
                    example_control_serverboard_servo_by_write_req(0, g_conn_id, EXAMPLE_CONTORL_SERVO_90);
                } else {
                    example_control_serverboard_servo_by_write_req(0, g_conn_id, EXAMPLE_CONTORL_SERVO_0);
                }
            } else {
                PRINT("[SLE Client] Not ready to send! connected:%d, property_handle:0x%04x\r\n", g_sle_connected,
                      g_property_handle);
            }

            /* 消抖延时 */
            (void)osal_msleep(200);
        }

        if (g_fan_button_pressed) {
            g_fan_button_pressed = 0;

            PRINT("[SLE Client] Fan button (GPIO%d) pressed! connected:%d, property_handle:0x%04x\r\n", BUTTON_FAN_GPIO,
                  g_sle_connected, g_property_handle);

            if (g_sle_connected && g_property_handle != 0) {
                g_fan_state = !g_fan_state;
                if (g_fan_state) {
                    example_control_serverboard_fan_by_write_req(0, g_conn_id, EXAMPLE_CONTORL_FAN_ON);
                } else {
                    example_control_serverboard_fan_by_write_req(0, g_conn_id, EXAMPLE_CONTORL_FAN_OFF);
                }
            } else {
                PRINT("[SLE Client] Fan button not ready to send! connected:%d, property_handle:0x%04x\r\n",
                      g_sle_connected, g_property_handle);
            }

            /* 消抖延时 */
            (void)osal_msleep(200);
        }

        (void)osal_msleep(50);
    }

    return 0;
}

static void button_init(void)
{
    osal_task *task_handle = NULL;
    osal_kthread_lock();
    task_handle = osal_kthread_create((osal_kthread_handler)button_task, 0, "ButtonTask", BUTTON_TASK_STACK_SIZE);
    if (task_handle != NULL) {
        osal_kthread_set_priority(task_handle, BUTTON_TASK_PRIO);
        osal_kfree(task_handle);
    }
    osal_kthread_unlock();
}

static void example_sle_start_scan(void);

/* ============ SLE 回调函数 ============ */
static void example_sle_enable_cbk(errcode_t status)
{
    if (status == ERRCODE_SUCC) {
        PRINT("[SLE Client] SLE enable success, removing old pairs then scan...\r\n");
        /* 清除旧的配对记录，防止配对被拒绝（0x8000600f PAIRING_REJECT） */
        sle_remove_all_pairs();
        PRINT("[SLE Client] removed all old pairs\r\n");
        example_sle_start_scan();
    }
}

static void example_sle_seek_enable_cbk(errcode_t status)
{
    if (status == ERRCODE_SUCC) {
        PRINT("[SLE Client] Seek enable success\r\n");
    }
}

static void example_sle_seek_disable_cbk(errcode_t status)
{
    if (status == ERRCODE_SUCC) {
        PRINT("[SLE Client] Seek disable success, connecting...\r\n");
        sle_connect_remote_device(&g_remote_addr);
    }
}

static uint8_t g_sle_expected_addr[SLE_ADDR_LEN] = {0x02, 0x01, 0x06, 0x08, 0x06, 0x03};

static void example_sle_seek_result_info_cbk(sle_seek_result_info_t *seek_result_data)
{
    if (seek_result_data == NULL) {
        PRINT("[SLE Client] seek result is NULL\r\n");
        return;
    }

    PRINT("[SLE Client] Found device: %02x:%02x:%02x:%02x:%02x:%02x\r\n", seek_result_data->addr.addr[0],
          seek_result_data->addr.addr[1], seek_result_data->addr.addr[2], seek_result_data->addr.addr[3],
          seek_result_data->addr.addr[4], seek_result_data->addr.addr[5]);

    if (memcmp((void *)seek_result_data->addr.addr, (void *)g_sle_expected_addr, SLE_ADDR_LEN) == 0) {
        PRINT("[SLE Client] Found expected device!\r\n");
        (void)memcpy_s(&g_remote_addr, sizeof(sle_addr_t), &seek_result_data->addr, sizeof(sle_addr_t));
        sle_stop_seek();
    }
}

static void example_sle_seek_cbk_register(void)
{
    g_seek_cbk.sle_enable_cb = example_sle_enable_cbk;
    g_seek_cbk.seek_enable_cb = example_sle_seek_enable_cbk;
    g_seek_cbk.seek_disable_cb = example_sle_seek_disable_cbk;
    g_seek_cbk.seek_result_cb = example_sle_seek_result_info_cbk;
}

static void example_sle_connect_state_changed_cbk(uint16_t conn_id,
                                                  const sle_addr_t *addr,
                                                  sle_acb_state_t conn_state,
                                                  sle_pair_state_t pair_state,
                                                  sle_disc_reason_t disc_reason)
{
    PRINT("[SLE Client] conn state changed conn_id:0x%x, addr:%02x***%02x%02x\r\n", conn_id, addr->addr[0],
          addr->addr[4], addr->addr[5]);
    PRINT("[SLE Client] conn state changed disc_reason:0x%x\r\n", disc_reason);

    if (conn_state == SLE_ACB_STATE_CONNECTED) {
        if (pair_state == SLE_PAIR_NONE) {
            PRINT("[SLE Client] Starting pairing...\r\n");
            sle_pair_remote_device(&g_remote_addr);
        }
        g_conn_id = conn_id;
        g_sle_connected = 1;
    } else if (conn_state == SLE_ACB_STATE_NONE) {
        g_sle_connected = 0;
    }
}

static void example_sle_pair_complete_cbk(uint16_t conn_id, const sle_addr_t *addr, errcode_t status)
{
    PRINT("[SLE Client] pair complete conn_id:0x%x, status:0x%x, addr:%02x***%02x%02x\r\n", conn_id, status,
          addr->addr[0], addr->addr[4], addr->addr[5]);

    if (status == ERRCODE_SUCC) {
        ssap_exchange_info_t info = {0};
        info.mtu_size = SLE_MTU_SIZE_DEFAULT;
        info.version = 1;
        PRINT("[SLE Client] Starting exchange info...\r\n");
        ssapc_exchange_info_req(0, conn_id, &info);
    }
}

static void example_sle_connect_cbk_register(void)
{
    g_connect_cbk.connect_state_changed_cb = example_sle_connect_state_changed_cbk;
    g_connect_cbk.pair_complete_cb = example_sle_pair_complete_cbk;
}

static void example_sle_exchange_info_cbk(uint8_t client_id,
                                          uint16_t conn_id,
                                          ssap_exchange_info_t *param,
                                          errcode_t status)
{
    PRINT("[SLE Client] exchange info cbk client id:0x%x, status:0x%x\r\n", client_id, status);
    PRINT("[SLE Client] exchange mtu, mtu size:0x%x, version:0x%x.\r\n", param->mtu_size, param->version);

    if (status == ERRCODE_SUCC) {
        PRINT("[SLE Client] Starting service discovery...\r\n");
        ssapc_find_structure_param_t find_param = {0};
        find_param.type = SSAP_FIND_TYPE_PRIMARY_SERVICE;
        find_param.start_hdl = 1;
        find_param.end_hdl = 0xFFFF;
        ssapc_find_structure(0, conn_id, &find_param);
    }
}

static void example_sle_find_structure_cbk(uint8_t client_id,
                                           uint16_t conn_id,
                                           ssapc_find_service_result_t *service,
                                           errcode_t status)
{
    PRINT("[SLE Client] find structure cbk client:0x%x conn_id:0x%x status:0x%x\r\n", client_id, conn_id, status);

    if (status == ERRCODE_SUCC) {
        g_find_service_result.start_hdl = service->start_hdl;
        g_find_service_result.end_hdl = service->end_hdl;
        memcpy_s(&g_find_service_result.uuid, sizeof(sle_uuid_t), &service->uuid, sizeof(sle_uuid_t));
        PRINT("[SLE Client] Service found! start_hdl:0x%x, end_hdl:0x%x\r\n", g_find_service_result.start_hdl,
              g_find_service_result.end_hdl);

        /* Property通常紧接着Service注册，handle = start_hdl + 1 */
        g_property_handle = service->start_hdl + 1;
        PRINT("[SLE Client] Property handle set to:0x%x\r\n", g_property_handle);
    }
}

static void example_sle_find_structure_cmp_cbk(uint8_t client_id,
                                               uint16_t conn_id,
                                               ssapc_find_structure_result_t *structure_result,
                                               errcode_t status)
{
    PRINT("[SLE Client] find structure cmp cbk client id:0x%x conn_id:0x%x status:0x%x\r\n", client_id, conn_id,
          status);
    (void)structure_result;
}

static void example_sle_write_cfm_cbk(uint8_t client_id,
                                      uint16_t conn_id,
                                      ssapc_write_result_t *write_result,
                                      errcode_t status)
{
    PRINT("[SLE Client] write cfm cbk client id:0x%x conn_id:0x%x status:0x%x.\r\n", client_id, conn_id, status);
    PRINT("[SLE Client] write cfm handle:0x%x, type:0x%x\r\n", write_result->handle, write_result->type);
}

static void example_sle_read_cfm_cbk(uint8_t client_id,
                                     uint16_t conn_id,
                                     ssapc_handle_value_t *read_data,
                                     errcode_t status)
{
    PRINT("[SLE Client] read cfm cbk client id:0x%x conn id:0x%x status:0x%x\r\n", client_id, conn_id, status);
    (void)read_data;
}

static void example_sle_ssapc_cbk_register(void)
{
    g_ssapc_cbk.exchange_info_cb = example_sle_exchange_info_cbk;
    g_ssapc_cbk.find_structure_cb = example_sle_find_structure_cbk;
    g_ssapc_cbk.find_structure_cmp_cb = example_sle_find_structure_cmp_cbk;
    g_ssapc_cbk.write_cfm_cb = example_sle_write_cfm_cbk;
    g_ssapc_cbk.read_cfm_cb = example_sle_read_cfm_cbk;
}

static void example_sle_start_scan(void)
{
    sle_seek_param_t param = {0};
    param.own_addr_type = 0;
    param.filter_duplicates = 0;
    param.seek_filter_policy = 0;
    param.seek_phys = 1;
    param.seek_type[0] = 0;
    param.seek_interval[0] = SLE_SEEK_INTERVAL_DEFAULT;
    param.seek_window[0] = SLE_SEEK_WINDOW_DEFAULT;
    sle_set_seek_param(&param);
    sle_start_seek();
}

static int example_wifi_sle_coexist_client_task(const char *arg)
{
    unused(arg);

    (void)osal_msleep(5000); /* 延时5s，等待WiFi连接后再启动SLE */

    PRINT("[SLE Client] WiFi should be connected now, starting SLE...\r\n");

    /* 注册回调 */
    example_sle_seek_cbk_register();
    example_sle_connect_cbk_register();
    example_sle_ssapc_cbk_register();

    if (sle_announce_seek_register_callbacks(&g_seek_cbk) != ERRCODE_SUCC) {
        PRINT("[SLE Client] sle announce seek register callbacks fail!\r\n");
        return -1;
    }

    if (sle_connection_register_callbacks(&g_connect_cbk) != ERRCODE_SUCC) {
        PRINT("[SLE Client] sle connection register callbacks fail!\r\n");
        return -1;
    }

    if (ssapc_register_callbacks(&g_ssapc_cbk) != ERRCODE_SUCC) {
        PRINT("[SLE Client] sle ssapc register callbacks fail!\r\n");
        return -1;
    }

    if (enable_sle() != ERRCODE_SUCC) {
        PRINT("[SLE Client] sle enable fail!\r\n");
        return -1;
    }

    /* 启动按钮任务 */
    button_init();

    while (1) {
        (void)osal_msleep(1000);
    }

    return 0;
}

#define WIFI_SLE_COEXIST_CLI_TASK_PRIO 24
#define WIFI_SLE_COEXIST_CLI_STACK_SIZE 0x2000

void example_wifi_sle_coexist_client_entry(void)
{
    osal_task *task_handle = NULL;

    osal_kthread_lock();
    task_handle = osal_kthread_create((osal_kthread_handler)example_wifi_sle_coexist_client_task, 0,
                                      "WiFiSLECoexistClientTask", WIFI_SLE_COEXIST_CLI_STACK_SIZE);
    if (task_handle != NULL) {
        osal_kthread_set_priority(task_handle, WIFI_SLE_COEXIST_CLI_TASK_PRIO);
        osal_kfree(task_handle);
    }
    osal_kthread_unlock();
}