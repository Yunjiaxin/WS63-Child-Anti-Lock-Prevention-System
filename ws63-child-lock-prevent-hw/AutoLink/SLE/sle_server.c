/*
 * SLE Server - 星闪服务端，接收Client端的LED控制指令
 * 基于 sle_wifi_coexist/SLE_WiFi_Coexist_Server 代码
 * 去掉 SoftAP，使用 AutoLink 已有的 WiFi STA + MQTT
 * 保持与 SLE_WiFi_Coexist_Client 完全兼容
 */
#include "securec.h"
#include "errcode.h"
#include "osal_addr.h"
#include "sle_common.h"
#include "sle_errcode.h"
#include "sle_ssap_server.h"
#include "sle_connection_manager.h"
#include "sle_device_discovery.h"
#include "soc_osal.h"
#include "app_init.h"
#include "common_def.h"
#include "debug_print.h"
#include "pinctrl.h"
#include "gpio.h"
#include "sle_server.h"
#include "../BUTTON/button_servo.h"
#include "../SG90/sg90_servo.h"

/* ============ UUID 定义 - 与官方一致 ============ */
#define SLE_UUID_SERVER_SERVICE 0x0000
#define SLE_UUID_SERVER_PROPERTY 0x0000

/* ============ SSAP Server 变量 ============ */
static char g_sle_uuid_app_uuid[2] = {0x0, 0x0};
static char g_sle_property_value[8] = {0x0, 0x0, 0x0, 0x0, 0x0, 0x0};
static uint16_t g_conn_id = 0;
static uint8_t g_server_id = 0;
static uint16_t g_service_handle = 0;
static uint16_t g_property_handle = 0;

/* ============ 广播相关定义 ============ */
#define NAME_MAX_LENGTH 17
#define SLE_CONN_INTV_MIN_DEFAULT 0x64
#define SLE_CONN_INTV_MAX_DEFAULT 0x64
#define SLE_ADV_INTERVAL_MIN_DEFAULT 0xC8
#define SLE_ADV_INTERVAL_MAX_DEFAULT 0xC8
#define SLE_CONN_SUPERVISION_TIMEOUT_DEFAULT 0x1F4
#define SLE_CONN_MAX_LATENCY 0x1F3
#define SLE_ADV_TX_POWER 10
#define SLE_ADV_HANDLE_DEFAULT 1
#define SLE_ADV_CHANNEL_MAP_DEFAULT 0x07
#define SLE_ADV_DATA_LEN_MAX 251

#define OCTET_BIT_LEN 8
#define UUID_LEN_2 2

#define encode2byte_little(_ptr, data)                     \
    do {                                                   \
        *(uint8_t *)((_ptr) + 1) = (uint8_t)((data) >> 8); \
        *(uint8_t *)(_ptr) = (uint8_t)(data);              \
    } while (0)

/* 前向声明 */
static errcode_t example_sle_server_adv_init(void);

/* 广播名称 */
static uint8_t sle_local_name[NAME_MAX_LENGTH] = {'W', 'i', 'F', 'i', '_', 'S', 'L', 'E', '_',
                                                  'C', 'o', 'e', 'x', 'i', 's', 't', '\0'};
static uint8_t g_local_device_name[] = {'W', 'i', 'F', 'i', '_', 'S', 'L', 'E', '_', 'C', 'o', 'e', 'x', 'i', 's', 't'};

/* Server 地址：0x02 开头，与 Client 的 g_sle_expected_addr 匹配 */
static uint8_t g_sle_local_addr[SLE_ADDR_LEN] = {0x02, 0x01, 0x06, 0x08, 0x06, 0x03};

/* ============ SERVO & FAN 控制 ============ */
static void example_servo_write_request_cbk(ssaps_req_write_cb_t *write_cb_para)
{
    PRINT("[SLE Server] Received command, length:%d\r\n", write_cb_para->length);

    /* 打印接收到的数据 */
    for (uint16_t idx = 0; idx < write_cb_para->length; idx++) {
        PRINT("[SLE Server] data[%u] = 0x%02x ('%c')\r\n", idx, write_cb_para->value[idx], write_cb_para->value[idx]);
    }

    /* 处理 SERVO_90 命令 */
    if (write_cb_para->length == 8 && write_cb_para->value[0] == 'S' && write_cb_para->value[1] == 'E' &&
        write_cb_para->value[2] == 'R' && write_cb_para->value[3] == 'V' && write_cb_para->value[4] == 'O' &&
        write_cb_para->value[5] == '_' && write_cb_para->value[6] == '9' && write_cb_para->value[7] == '0') {
        PRINT("[SLE Server] Received SERVO_90 command, setting angle to 90 degrees!\r\n");
        sg90_set_angle(90);
        return;
    }

    /* 处理 SERVO_0 命令 */
    if (write_cb_para->length == 7 && write_cb_para->value[0] == 'S' && write_cb_para->value[1] == 'E' &&
        write_cb_para->value[2] == 'R' && write_cb_para->value[3] == 'V' && write_cb_para->value[4] == 'O' &&
        write_cb_para->value[5] == '_' && write_cb_para->value[6] == '0') {
        PRINT("[SLE Server] Received SERVO_0 command, setting angle to 0 degrees!\r\n");
        sg90_set_angle(0);
        return;
    }

    /* 处理 FAN_ON 命令（风扇低电平有效：LOW=开） */
    if (write_cb_para->length == 6 && write_cb_para->value[0] == 'F' && write_cb_para->value[1] == 'A' &&
        write_cb_para->value[2] == 'N' && write_cb_para->value[3] == '_' && write_cb_para->value[4] == 'O' &&
        write_cb_para->value[5] == 'N') {
        PRINT("[SLE Server] Received FAN_ON command, GPIO13=LOW (active-LOW)!\r\n");
        uapi_pin_set_mode(13, HAL_PIO_FUNC_GPIO);
        uapi_gpio_set_dir(13, GPIO_DIRECTION_OUTPUT);
        uapi_gpio_set_val(13, GPIO_LEVEL_LOW);
        return;
    }

    /* 处理 FAN_OFF 命令（风扇低电平有效：HIGH=关） */
    if (write_cb_para->length == 7 && write_cb_para->value[0] == 'F' && write_cb_para->value[1] == 'A' &&
        write_cb_para->value[2] == 'N' && write_cb_para->value[3] == '_' && write_cb_para->value[4] == 'O' &&
        write_cb_para->value[5] == 'F' && write_cb_para->value[6] == 'F') {
        PRINT("[SLE Server] Received FAN_OFF command, GPIO13=HIGH (active-LOW)!\r\n");
        uapi_pin_set_mode(13, HAL_PIO_FUNC_GPIO);
        uapi_gpio_set_dir(13, GPIO_DIRECTION_OUTPUT);
        uapi_gpio_set_val(13, GPIO_LEVEL_HIGH);
        return;
    }

    PRINT("[SLE Server] Unknown command, ignoring\r\n");
}

/* 保留 LED 控制用于兼容性 */
/* ============ UUID 辅助函数 ============ */
static uint8_t sle_uuid_base[] = {0x37, 0xBE, 0xA8, 0x80, 0xFC, 0x70, 0x11, 0xEA,
                                  0xB7, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

static void example_sle_uuid_set_base(sle_uuid_t *out)
{
    (void)memcpy_s(out->uuid, SLE_UUID_LEN, sle_uuid_base, SLE_UUID_LEN);
    out->len = UUID_LEN_2;
}

static void example_sle_uuid_setu2(uint16_t u2, sle_uuid_t *out)
{
    example_sle_uuid_set_base(out);
    out->len = UUID_LEN_2;
    encode2byte_little(&out->uuid[14], u2);
}

/* ============ SSAP Server 回调 ============ */
static void example_ssaps_read_request_cbk(uint8_t server_id,
                                           uint16_t conn_id,
                                           ssaps_req_read_cb_t *read_cb_para,
                                           errcode_t status)
{
    PRINT("[SLE Server] ssaps read request cbk server_id:0x%x, conn_id:0x%x, handle:0x%x, type:0x%x, status:0x%x\r\n",
          server_id, conn_id, read_cb_para->handle, read_cb_para->type, status);
}

static void example_ssaps_write_request_cbk(uint8_t server_id,
                                            uint16_t conn_id,
                                            ssaps_req_write_cb_t *write_cb_para,
                                            errcode_t status)
{
    PRINT("[SLE Server] ssaps write request cbk server_id:0x%x, conn_id:0x%x, handle:0x%x, status:0x%x\r\n", server_id,
          conn_id, write_cb_para->handle, status);

    for (uint16_t idx = 0; idx < write_cb_para->length; idx++) {
        PRINT("[SLE Server] write request cbk[%u] 0x%02x\r\n", idx, write_cb_para->value[idx]);
    }

    if (status == ERRCODE_SUCC) {
        example_servo_write_request_cbk(write_cb_para);
    }
}

static void example_ssaps_mtu_changed_cbk(uint8_t server_id,
                                          uint16_t conn_id,
                                          ssap_exchange_info_t *mtu_size,
                                          errcode_t status)
{
    PRINT("[SLE Server] ssaps mtu changed cbk server_id:0x%x, conn_id:0x%x, mtu_size:0x%x, status:0x%x\r\n", server_id,
          conn_id, mtu_size->mtu_size, status);
}

static void example_ssaps_start_service_cbk(uint8_t server_id, uint16_t handle, errcode_t status)
{
    PRINT("[SLE Server] start service cbk server_id:0x%x, handle:0x%x, status:0x%x\r\n", server_id, handle, status);
}

static errcode_t example_sle_ssaps_register_cbks(void)
{
    ssaps_callbacks_t ssaps_cbk = {0};
    ssaps_cbk.start_service_cb = example_ssaps_start_service_cbk;
    ssaps_cbk.mtu_changed_cb = example_ssaps_mtu_changed_cbk;
    ssaps_cbk.read_request_cb = example_ssaps_read_request_cbk;
    ssaps_cbk.write_request_cb = example_ssaps_write_request_cbk;
    return ssaps_register_callbacks(&ssaps_cbk);
}

/* ============ SSAP Server 添加 Service/Property ============ */
static errcode_t example_sle_server_service_add(void)
{
    errcode_t ret = ERRCODE_FAIL;
    sle_uuid_t service_uuid = {0};
    example_sle_uuid_setu2(SLE_UUID_SERVER_SERVICE, &service_uuid);
    ret = ssaps_add_service_sync(g_server_id, &service_uuid, true, &g_service_handle);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle uuid add service fail, ret:0x%x\r\n", ret);
        return ERRCODE_FAIL;
    }
    PRINT("[SLE Server] sle uuid add service service_handle: %u\r\n", g_service_handle);
    return ERRCODE_SUCC;
}

static errcode_t example_sle_server_property_add(void)
{
    errcode_t ret = ERRCODE_FAIL;
    ssaps_property_info_t property = {0};
    ssaps_desc_info_t descriptor = {0};
    uint8_t ntf_value[] = {0x01, 0x0};

    property.permissions = SSAP_PERMISSION_READ | SSAP_PERMISSION_WRITE;
    example_sle_uuid_setu2(SLE_UUID_SERVER_PROPERTY, &property.uuid);
    property.value = osal_vmalloc(sizeof(g_sle_property_value));
    property.operate_indication =
        SSAP_OPERATE_INDICATION_BIT_READ | SSAP_OPERATE_INDICATION_BIT_WRITE | SSAP_OPERATE_INDICATION_BIT_NOTIFY;
    if (property.value == NULL) {
        PRINT("[SLE Server] sle property mem fail\r\n");
        return ERRCODE_MALLOC;
    }

    if (memcpy_s(property.value, sizeof(g_sle_property_value), g_sle_property_value, sizeof(g_sle_property_value)) !=
        EOK) {
        osal_vfree(property.value);
        PRINT("[SLE Server] sle property mem cpy fail\r\n");
        return ERRCODE_MEMCPY;
    }
    ret = ssaps_add_property_sync(g_server_id, g_service_handle, &property, &g_property_handle);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle uuid add property fail, ret:0x%x\r\n", ret);
        osal_vfree(property.value);
        return ERRCODE_FAIL;
    }

    PRINT("[SLE Server] sle uuid add property property_handle: %u\r\n", g_property_handle);
    descriptor.permissions = SSAP_PERMISSION_READ | SSAP_PERMISSION_WRITE;
    descriptor.operate_indication = SSAP_OPERATE_INDICATION_BIT_READ | SSAP_OPERATE_INDICATION_BIT_WRITE;
    descriptor.type = SSAP_DESCRIPTOR_USER_DESCRIPTION;
    descriptor.value = ntf_value;
    descriptor.value_len = sizeof(ntf_value);
    if (memcpy_s(descriptor.value, sizeof(ntf_value), ntf_value, sizeof(ntf_value)) != EOK) {
        osal_vfree(property.value);
        osal_vfree(descriptor.value);
        return ERRCODE_MEMCPY;
    }
    ret = ssaps_add_descriptor_sync(g_server_id, g_service_handle, g_property_handle, &descriptor);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle uuid add descriptor fail, ret:0x%x\r\n", ret);
        osal_vfree(property.value);
        osal_vfree(descriptor.value);
        return ERRCODE_FAIL;
    }
    osal_vfree(property.value);
    osal_vfree(descriptor.value);
    return ERRCODE_SUCC;
}

static errcode_t example_sle_server_add(void)
{
    errcode_t ret = ERRCODE_FAIL;
    sle_uuid_t app_uuid = {0};

    PRINT("[SLE Server] sle uuid add service in\r\n");
    app_uuid.len = sizeof(g_sle_uuid_app_uuid);
    if (memcpy_s(app_uuid.uuid, app_uuid.len, g_sle_uuid_app_uuid, sizeof(g_sle_uuid_app_uuid)) != EOK) {
        return ERRCODE_MEMCPY;
    }
    ssaps_register_server(&app_uuid, &g_server_id);

    if (example_sle_server_service_add() != ERRCODE_SUCC) {
        ssaps_unregister_server(g_server_id);
        return ERRCODE_FAIL;
    }

    if (example_sle_server_property_add() != ERRCODE_SUCC) {
        ssaps_unregister_server(g_server_id);
        return ERRCODE_FAIL;
    }
    PRINT("[SLE Server] sle uuid add service, server_id:0x%x, service_handle:0x%x, property_handle:0x%x\r\n",
          g_server_id, g_service_handle, g_property_handle);
    ret = ssaps_start_service(g_server_id, g_service_handle);
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle uuid add service fail, ret:0x%x\r\n", ret);
        return ERRCODE_FAIL;
    }
    PRINT("[SLE Server] sle uuid add service out\r\n");
    return ERRCODE_SUCC;
}

/* ============ 连接管理回调 ============ */
static void example_sle_connect_state_changed_cbk(uint16_t conn_id,
                                                  const sle_addr_t *addr,
                                                  sle_acb_state_t conn_state,
                                                  sle_pair_state_t pair_state,
                                                  sle_disc_reason_t disc_reason)
{
    PRINT("[SLE Server] connect state changed conn_id:0x%02x, conn_state:0x%x, pair_state:0x%x, disc_reason:0x%x\r\n",
          conn_id, conn_state, pair_state, disc_reason);
    PRINT("[SLE Server] connect state changed addr:%02x:**:**:**:%02x:%02x\r\n", addr->addr[0], addr->addr[4],
          addr->addr[5]);
    g_conn_id = conn_id;
}

static void example_sle_pair_complete_cbk(uint16_t conn_id, const sle_addr_t *addr, errcode_t status)
{
    PRINT("[SLE Server] pair complete conn_id:0x%02x, status:0x%x\r\n", conn_id, status);
    PRINT("[SLE Server] pair complete addr:%02x:**:**:**:%02x:%02x\r\n", addr->addr[0], addr->addr[4], addr->addr[5]);
}

static void example_sle_auth_complete_cbk(uint16_t conn_id,
                                          const sle_addr_t *addr,
                                          errcode_t status,
                                          const sle_auth_info_evt_t *evt)
{
    unused(evt);
    PRINT("[SLE Server] auth complete conn_id:0x%02x, status:0x%x\r\n", conn_id, status);
    PRINT("[SLE Server] auth complete addr:%02x:**:**:**:%02x:%02x\r\n", addr->addr[0], addr->addr[4], addr->addr[5]);
}

static errcode_t example_sle_conn_register_cbks(void)
{
    sle_connection_callbacks_t conn_cbks = {0};
    conn_cbks.connect_state_changed_cb = example_sle_connect_state_changed_cbk;
    conn_cbks.pair_complete_cb = example_sle_pair_complete_cbk;
    conn_cbks.auth_complete_cb = example_sle_auth_complete_cbk;
    return sle_connection_register_callbacks(&conn_cbks);
}

/* ============ 广播相关 ============ */
struct sle_adv_common_value {
    uint8_t length;
    uint8_t type;
    uint8_t value;
};

static uint16_t example_sle_set_adv_local_name(uint8_t *adv_data, uint16_t max_len)
{
    errno_t ret = -1;
    uint8_t index = 0;

    uint8_t *local_name = sle_local_name;
    uint8_t local_name_len = (uint8_t)strlen((char *)local_name);
    for (uint8_t i = 0; i < local_name_len; i++) {
        PRINT("[SLE Adv] local_name[%d] = 0x%02x\r\n", i, local_name[i]);
    }

    adv_data[index++] = local_name_len + 1;
    adv_data[index++] = 0x0B; /* SLE_ADV_DATA_TYPE_COMPLETE_LOCAL_NAME */
    ret = memcpy_s(&adv_data[index], max_len - index, local_name, local_name_len);
    if (ret != EOK) {
        PRINT("[SLE Adv] memcpy fail\r\n");
        return 0;
    }
    return (uint16_t)index + local_name_len;
}

static uint16_t example_sle_set_adv_data(uint8_t *adv_data)
{
    size_t len = 0;
    uint16_t idx = 0;
    errno_t ret = 0;

    len = sizeof(struct sle_adv_common_value);
    struct sle_adv_common_value adv_disc_level = {
        .length = len - 1,
        .type = 0x01, /* SLE_ADV_DATA_TYPE_DISCOVERY_LEVEL */
        .value = SLE_ANNOUNCE_LEVEL_NORMAL,
    };
    ret = memcpy_s(&adv_data[idx], SLE_ADV_DATA_LEN_MAX - idx, &adv_disc_level, len);
    if (ret != EOK) {
        PRINT("[SLE Adv] adv_disc_level memcpy fail\r\n");
        return 0;
    }
    idx += len;

    len = sizeof(struct sle_adv_common_value);
    struct sle_adv_common_value adv_access_mode = {
        .length = len - 1,
        .type = 0x02, /* SLE_ADV_DATA_TYPE_ACCESS_MODE */
        .value = 0,
    };
    ret = memcpy_s(&adv_data[idx], SLE_ADV_DATA_LEN_MAX - idx, &adv_access_mode, len);
    if (ret != EOK) {
        PRINT("[SLE Adv] memcpy fail\r\n");
        return 0;
    }
    idx += len;
    return idx;
}

static uint16_t example_sle_set_scan_response_data(uint8_t *scan_rsp_data)
{
    uint16_t idx = 0;
    errno_t ret = -1;
    size_t scan_rsp_data_len = sizeof(struct sle_adv_common_value);

    struct sle_adv_common_value tx_power_level = {
        .length = scan_rsp_data_len - 1,
        .type = 0x0C, /* SLE_ADV_DATA_TYPE_TX_POWER_LEVEL */
        .value = SLE_ADV_TX_POWER,
    };
    ret = memcpy_s(scan_rsp_data, SLE_ADV_DATA_LEN_MAX, &tx_power_level, scan_rsp_data_len);
    if (ret != EOK) {
        PRINT("[SLE Adv] sle scan response data memcpy fail\r\n");
        return 0;
    }
    idx += scan_rsp_data_len;

    idx += example_sle_set_adv_local_name(&scan_rsp_data[idx], SLE_ADV_DATA_LEN_MAX - idx);
    return idx;
}

static void example_sle_set_addr(void)
{
    uint8_t *addr = g_sle_local_addr;
    sle_addr_t sle_addr = {0};
    sle_addr.type = 0;
    if (memcpy_s(sle_addr.addr, SLE_ADDR_LEN, addr, SLE_ADDR_LEN) != EOK) {
        PRINT("[SLE Adv] addr memcpy fail \r\n");
    }
    if (sle_set_local_addr(&sle_addr) == ERRCODE_SUCC) {
        PRINT("[SLE Adv] set sle addr SUCC \r\n");
    }
}

static void example_sle_set_name(void)
{
    errcode_t ret = ERRCODE_SUCC;
    ret = sle_set_local_name(g_local_device_name, sizeof(g_local_device_name));
    if (ret != ERRCODE_SUCC) {
        PRINT("[SLE Adv] set local name fail, ret:%x\r\n", ret);
    }
}

static errcode_t example_sle_set_default_announce_param(void)
{
    sle_announce_param_t param = {0};
    param.announce_mode = SLE_ANNOUNCE_MODE_CONNECTABLE_SCANABLE;
    param.announce_handle = SLE_ADV_HANDLE_DEFAULT;
    param.announce_gt_role = SLE_ANNOUNCE_ROLE_T_CAN_NEGO;
    param.announce_level = SLE_ANNOUNCE_LEVEL_NORMAL;
    param.announce_channel_map = SLE_ADV_CHANNEL_MAP_DEFAULT;
    param.announce_interval_min = SLE_ADV_INTERVAL_MIN_DEFAULT;
    param.announce_interval_max = SLE_ADV_INTERVAL_MAX_DEFAULT;
    param.conn_interval_min = SLE_CONN_INTV_MIN_DEFAULT;
    param.conn_interval_max = SLE_CONN_INTV_MAX_DEFAULT;
    param.conn_max_latency = SLE_CONN_MAX_LATENCY;
    param.conn_supervision_timeout = SLE_CONN_SUPERVISION_TIMEOUT_DEFAULT;

    if (memcpy_s(param.own_addr.addr, SLE_ADDR_LEN, g_sle_local_addr, SLE_ADDR_LEN) != EOK) {
        PRINT("[SLE Adv] set sle adv param memcpy addr fail\r\n");
        return ERRCODE_MEMCPY;
    }

    return sle_set_announce_param(param.announce_handle, &param);
}

static errcode_t example_sle_set_default_announce_data(void)
{
    errcode_t ret = ERRCODE_FAIL;
    uint8_t announce_data_len = 0;
    uint8_t seek_data_len = 0;
    sle_announce_data_t data = {0};
    uint8_t adv_handle = SLE_ADV_HANDLE_DEFAULT;
    uint8_t announce_data[SLE_ADV_DATA_LEN_MAX] = {0};
    uint8_t seek_rsp_data[SLE_ADV_DATA_LEN_MAX] = {0};

    PRINT("[SLE Adv] set adv data default\r\n");
    announce_data_len = example_sle_set_adv_data(announce_data);
    data.announce_data = announce_data;
    data.announce_data_len = announce_data_len;

    seek_data_len = example_sle_set_scan_response_data(seek_rsp_data);
    data.seek_rsp_data = seek_rsp_data;
    data.seek_rsp_data_len = seek_data_len;

    ret = sle_set_announce_data(adv_handle, &data);
    if (ret == ERRCODE_SUCC) {
        PRINT("[SLE Adv] set announce data success.");
    } else {
        PRINT("[SLE Adv] set adv param fail.");
    }
    return ERRCODE_SUCC;
}

void example_sle_announce_enable_cbk(uint32_t announce_id, errcode_t status)
{
    PRINT("[SLE Adv] sle announce enable id:%02x, state:%02x\r\n", announce_id, status);
}

void example_sle_announce_disable_cbk(uint32_t announce_id, errcode_t status)
{
    PRINT("[SLE Adv] sle announce disable id:%02x, state:%02x\r\n", announce_id, status);
}

void example_sle_announce_terminal_cbk(uint32_t announce_id)
{
    PRINT("[SLE Adv] sle announce terminal id:%02x\r\n", announce_id);
}

void example_sle_enable_cbk(errcode_t status)
{
    PRINT("[SLE Server] sle enable callback status:%02x\r\n", status);
    /* SLE使能成功后，在回调中添加服务并启动广播 */
    if (status == ERRCODE_SUCC) {
        if (example_sle_server_add() != ERRCODE_SUCC) {
            PRINT("[SLE Server] sle server add fail !\r\n");
            return;
        }
        example_sle_server_adv_init();
    }
}

void example_sle_announce_register_cbks(void)
{
    sle_announce_seek_callbacks_t seek_cbks = {0};
    seek_cbks.announce_enable_cb = example_sle_announce_enable_cbk;
    seek_cbks.announce_disable_cb = example_sle_announce_disable_cbk;
    seek_cbks.announce_terminal_cb = example_sle_announce_terminal_cbk;
    seek_cbks.sle_enable_cb = example_sle_enable_cbk;
    sle_announce_seek_register_callbacks(&seek_cbks);
}

static errcode_t example_sle_server_adv_init(void)
{
    PRINT("[SLE Adv] example_sle_server_adv_init in\r\n");
    example_sle_announce_register_cbks();
    example_sle_set_default_announce_param();
    example_sle_set_default_announce_data();

    example_sle_set_addr();
    example_sle_set_name();

    sle_start_announce(SLE_ADV_HANDLE_DEFAULT);
    PRINT("[SLE Adv] example_sle_server_adv_init out\r\n");
    return ERRCODE_SUCC;
}

/* ============ SLE Server 主任务 ============ */
static int example_sle_server_task(const char *arg)
{
    unused(arg);

    /* WiFi+SLE共存：延时5s，等待系统稳定后再使能SLE（MQTT已在前面连接成功） */
    (void)osal_msleep(5000);

    PRINT("[SLE Server] try enable (after WiFi+MQTT ready).\r\n");

    /* 1. 使能SLE（同步方式） */
    if (enable_sle() != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle enable fail !\r\n");
        return -1;
    }
    PRINT("[SLE Server] sle enable success\r\n");

    /* 1.1 清除旧的配对记录，防止配对被拒绝（必须在enable_sle之后） */
    sle_remove_all_pairs();
    PRINT("[SLE Server] removed all pairs\r\n");

    /* 2. 注册连接管理回调函数 */
    if (example_sle_conn_register_cbks() != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle conn register cbks fail !\r\n");
        return -1;
    }

    /* 3. 注册 SSAP server 回调函数 */
    if (example_sle_ssaps_register_cbks() != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle ssaps register cbks fail !\r\n");
        return -1;
    }

    /* 4. 注册Server, 添加Service和property, 启动Service */
    if (example_sle_server_add() != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle server add fail !\r\n");
        return -1;
    }

    /* 5. 设置设备公开，并公开设备 */
    if (example_sle_server_adv_init() != ERRCODE_SUCC) {
        PRINT("[SLE Server] sle server adv fail !\r\n");
        return -1;
    }

    PRINT("[SLE Server] init ok\r\n");

    while (1) {
        (void)osal_msleep(1000);
    }

    return 0;
}

#define SLE_SERVER_TASK_PRIO 24
#define SLE_SERVER_TASK_STACK_SIZE 0x2000

void sle_server_init(void)
{
    osal_task *task_handle = NULL;

    PRINT("[SLE Server] sle_server_init() called\r\n");

    osal_kthread_lock();
    task_handle = osal_kthread_create((osal_kthread_handler)example_sle_server_task, 0, "SLEServerTask",
                                      SLE_SERVER_TASK_STACK_SIZE);
    if (task_handle != NULL) {
        osal_kthread_set_priority(task_handle, SLE_SERVER_TASK_PRIO);
        osal_kfree(task_handle);
        PRINT("[SLE Server] task created OK\r\n");
    } else {
        PRINT("[SLE Server] task create FAILED!\r\n");
    }
    osal_kthread_unlock();
}
