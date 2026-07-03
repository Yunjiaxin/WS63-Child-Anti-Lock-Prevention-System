#include "uart.h"
#include "LTE_724UG.h"
#include "pinctrl.h"
#include "gpio.h"
#include "common_def.h"
#include "soc_osal.h"
#include "osal_debug.h"
#include "tcxo.h"
#include "los_task.h"
#include <string.h>
#include <stdio.h>
#include <stdbool.h>

// UART 配置 - 使用UART2，引脚GPIO8(TX)/GPIO7(RX)
// GPIO8从舵机按钮释放，舵机按钮改用GPIO10
#define AIR724UG_UART_ID 2
#define AIR724UG_TX_PIN 8
#define AIR724UG_RX_PIN 7
#define AIR724UG_TX_PIN_MODE 2 // UART功能复用模式
#define AIR724UG_RX_PIN_MODE 2
#define AIR724UG_BAUD_RATE 115200
#define UART_RX_BUFFER_SIZE 1024

// AT 命令超时配置
#define AT_CMD_TIMEOUT_DEFAULT 2000
#define AT_CMD_TIMEOUT_LONG 5000
#define SMS_SEND_TIMEOUT 60000 // 延长到60秒，部分网络发送较慢
#define MODULE_BOOT_DELAY 5000 // 增加到5秒
#define NO_DATA_THRESHOLD_MS 100
#define UART_READ_INTERVAL_MS 10

// 重试配置
#define AT_CMD_MAX_RETRIES 5
#define NETWORK_REG_MAX_RETRIES 10
#define NETWORK_REG_RETRY_DELAY 2000

// 响应缓冲区大小
#define AT_RESPONSE_SIZE 256
#define SMS_RESPONSE_SIZE 256
#define AT_COMMAND_SIZE 128

// AT 命令字符串
#define AT_CMD_TEST "AT\r\n"
#define AT_CMD_ECHO_OFF "ATE0\r\n"
#define AT_CMD_CHECK_SIM "AT+CPIN?\r\n"
#define AT_CMD_CHECK_NETWORK "AT+CREG?\r\n"
#define AT_CMD_SMS_TEXT_MODE "AT+CMGF=1\r\n"
#define AT_CMD_SMS_CHARSET "AT+CSCS=\"GSM\"\r\n"
#define AT_CMD_SMS_CHARSET_IRA "AT+CSCS=\"IRA\"\r\n"
#define AT_CMD_SMS_CHARSET_UCS2 "AT+CSCS=\"UCS2\"\r\n"
#define AT_CMD_SMS_CSMP_CN "AT+CSMP=17,167,0,8\r\n" // 中文短信：dcs=8(UCS2)
#define AT_CMD_SMS_CSMP_EN "AT+CSMP=17,11,0,0\r\n"  // 英文短信：dcs=0(GSM)，按PDF手册示例
#define AT_CMD_SMS_CHARSET_QUERY "AT+CSCS?\r\n"     // 查询当前字符集
#define AT_CMD_SMS_CSMP_QUERY "AT+CSMP?\r\n"        // 查询CSMP参数

// 响应字符串
#define AT_RESP_OK "OK"
#define AT_RESP_ERROR "ERROR"
#define AT_RESP_OK_CRLF "OK\r\n"
#define AT_RESP_ERROR_CRLF "ERROR\r\n"
#define AT_RESP_SIM_READY "READY"
#define AT_RESP_NETWORK_REG_HOME ",1"
#define AT_RESP_NETWORK_REG_ROAMING ",5"
#define AT_RESP_SMS_SENT "+CMGS:"
#define AT_RESP_SMS_PROMPT '>'

// 错误码
#define LTE_ERR_MODULE_NO_RESPONSE -1
#define LTE_ERR_SIM_NOT_READY -2
#define LTE_ERR_SMS_MODE_FAILED -3
#define LTE_ERR_NETWORK_TIMEOUT -4

static uint8_t g_uart_rx_buff[UART_RX_BUFFER_SIZE] = {0};
static uart_buffer_config_t g_uart_buffer_config = {.rx_buffer = g_uart_rx_buff, .rx_buffer_size = UART_RX_BUFFER_SIZE};

// 初始化串口
void air724ug_init(void)
{
    osal_printk("[LTE] ========== UART Initialization ==========\r\n");

    // 配置引脚为 UART 模式（复用功能2=UART）
    uapi_pin_set_mode(AIR724UG_TX_PIN, AIR724UG_TX_PIN_MODE);
    uapi_pin_set_mode(AIR724UG_RX_PIN, AIR724UG_RX_PIN_MODE);
    osal_printk("[LTE] Pin configured: TX=GPIO8, RX=GPIO7 (UART2)\r\n");

    // 配置 UART 引脚
    uart_pin_config_t pin_config = {
        .tx_pin = AIR724UG_TX_PIN, .rx_pin = AIR724UG_RX_PIN, .cts_pin = PIN_NONE, .rts_pin = PIN_NONE};

    // 配置 UART 属性
    uart_attr_t attr = {.baud_rate = AIR724UG_BAUD_RATE,
                        .data_bits = UART_DATA_BIT_8,
                        .stop_bits = UART_STOP_BIT_1,
                        .parity = UART_PARITY_NONE,
                        .flow_ctrl = UART_FLOW_CTRL_NONE};

    // 重新初始化 UART
    osal_printk("[LTE] Deinitializing UART%d...\r\n", AIR724UG_UART_ID);
    uapi_uart_deinit(AIR724UG_UART_ID);

    osal_printk("[LTE] Initializing UART%d (Baud=%d)...\r\n", AIR724UG_UART_ID, AIR724UG_BAUD_RATE);
    errcode_t ret = uapi_uart_init(AIR724UG_UART_ID, &pin_config, &attr, NULL, &g_uart_buffer_config);

    if (ret == 0) {
        osal_printk("[LTE] UART initialized successfully\r\n");
    } else {
        osal_printk("[LTE] ERROR: UART init failed, ret=0x%x\r\n", ret);
    }
    osal_printk("[LTE] ==========================================\r\n");
}

// 内部辅助函数：检查字符串末尾是否包含指定子串
static bool check_response_tail(const char *response, int pos, const char *pattern)
{
    if (response == NULL || pattern == NULL || pos < 0) {
        return false;
    }

    int pattern_len = strlen(pattern);
    if (pos < pattern_len) {
        return false;
    }

    // 只检查最后 pattern_len*2 个字符，避免全字符串扫描
    int check_start = (pos > pattern_len * 2) ? (pos - pattern_len * 2) : 0;
    return (strstr(response + check_start, pattern) != NULL);
}

// 内部辅助函数：从UART读取响应
static int uart_read_response(char *response, int response_len, uint32_t timeout_ms)
{
    if (response == NULL || response_len <= 0) {
        return -1;
    }

    uint32_t start_time = uapi_tcxo_get_ms();
    int pos = 0;
    uint32_t no_data_count = 0;
    const uint32_t no_data_threshold = NO_DATA_THRESHOLD_MS / UART_READ_INTERVAL_MS;

    while (uapi_tcxo_get_ms() - start_time < timeout_ms) {
        uint8_t byte;
        if (uapi_uart_read(AIR724UG_UART_ID, &byte, 1, UART_READ_INTERVAL_MS) > 0) {
            response[pos++] = byte;
            no_data_count = 0;

            // 防止缓冲区溢出
            if (pos >= response_len - 1) {
                break;
            }

            // 确保字符串终止
            response[pos] = '\0';

            // 只检查最近接收的数据，避免每次全扫描
            if (check_response_tail(response, pos, AT_RESP_OK_CRLF) ||
                check_response_tail(response, pos, AT_RESP_ERROR_CRLF)) {
                break;
            }
        } else {
            no_data_count++;
            if (pos > 0 && no_data_count > no_data_threshold) {
                break;
            }
            uapi_tcxo_delay_ms(UART_READ_INTERVAL_MS);
        }

        // 添加看门狗喂狗或让出CPU
        if ((uapi_tcxo_get_ms() - start_time) % 100 == 0) {
            LOS_TaskDelay(1); // 每100ms让出一次CPU
        }
    }

    response[pos] = '\0';
    return pos;
}

// 发送 AT 命令并等待响应
int air724ug_send_at_command(const char *command, char *response, int response_len, int timeout_ms)
{
    // 参数校验
    if (command == NULL || response == NULL || response_len <= 0) {
        osal_printk("[LTE] Invalid parameters\r\n");
        return -1;
    }

    // 清空接收缓冲区
    memset(response, 0, response_len);

    // 发送 AT 命令
    osal_printk("[LTE] TX: %s", command);
    uapi_uart_write(AIR724UG_UART_ID, (const uint8_t *)command, strlen(command), 1000);

    // 读取响应
    uint32_t timeout = (timeout_ms > 0) ? (uint32_t)timeout_ms : AT_CMD_TIMEOUT_DEFAULT;
    int bytes_read = uart_read_response(response, response_len, timeout);

    if (bytes_read > 0) {
        osal_printk("[LTE] RX (%d bytes): %s\r\n", bytes_read, response);
    } else {
        osal_printk("[LTE] RX: No response\r\n");
    }

    return (strstr(response, AT_RESP_OK) != NULL) ? 0 : -1;
}

// 初始化 Air724UG 模块
int air724ug_module_init(void)
{

    char response[AT_RESPONSE_SIZE];
    int retry_count;

    osal_printk("[LTE] ========== Module Initialization Start ==========\r\n");

    // 等待模块上电稳定，并清空启动日志
    osal_printk("[LTE] Waiting for module boot (%dms)...\r\n", MODULE_BOOT_DELAY);
    uint32_t boot_start = uapi_tcxo_get_ms();
    int boot_flush_count = 0;
    while (uapi_tcxo_get_ms() - boot_start < MODULE_BOOT_DELAY) {
        uint8_t byte;
        while (uapi_uart_read(AIR724UG_UART_ID, &byte, 1, 10) > 0) {
            boot_flush_count++;
        }
        uapi_tcxo_delay_ms(10);
    }
    osal_printk("[LTE] Flushed %d bytes during boot delay\r\n", boot_flush_count);

    // 1: 测试模块通信
    osal_printk("[LTE] Step 1: Testing module communication...\r\n");
    for (retry_count = 0; retry_count < AT_CMD_MAX_RETRIES; retry_count++) {
        LOS_TaskDelay(10); // 让出CPU，防止阻塞其他任务
        if (air724ug_send_at_command(AT_CMD_TEST, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            osal_printk("[LTE] Module communication OK\r\n");
            break;
        }
        osal_printk("[LTE] Retry %d/%d\r\n", retry_count + 1, AT_CMD_MAX_RETRIES);
        uapi_tcxo_delay_ms(1000);
    }

    if (retry_count >= AT_CMD_MAX_RETRIES) {
        osal_printk("[LTE] ERROR: Module not responding\r\n");
        return LTE_ERR_MODULE_NO_RESPONSE;
    }

    // 2: 关闭回显
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 2: Disabling echo...\r\n");
    if (air724ug_send_at_command(AT_CMD_ECHO_OFF, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) != 0) {
        osal_printk("[LTE] WARNING: Failed to disable echo (non-critical)\r\n");
    }

    // 3: 检查SIM卡状态（带重试，因为SIM卡初始化可能需要时间）
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 3: Checking SIM card...\r\n");
    bool sim_ready = false;
    for (retry_count = 0; retry_count < 5; retry_count++) {
        if (air724ug_send_at_command(AT_CMD_CHECK_SIM, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            if (strstr(response, AT_RESP_SIM_READY) != NULL) {
                osal_printk("[LTE] SIM card ready\r\n");
                sim_ready = true;
                break;
            } else if (strstr(response, "SIM not inserted") != NULL) {
                osal_printk("[LTE] SIM not inserted, retry %d/5 (check SIM card!)...\r\n", retry_count + 1);
            } else {
                osal_printk("[LTE] SIM not ready yet, retry %d/5: %s\r\n", retry_count + 1, response);
            }
        } else {
            osal_printk("[LTE] SIM query failed, retry %d/5...\r\n", retry_count + 1);
        }
        uapi_tcxo_delay_ms(2000); // 等2秒再试
    }
    if (!sim_ready) {
        osal_printk("[LTE] ERROR: SIM card not detected after 5 retries\r\n");
        osal_printk("[LTE] Please check: 1) SIM card inserted? 2) Card direction? 3) Card slot contacts?\r\n");
        return LTE_ERR_SIM_NOT_READY;
    }

    // 4: 等待网络注册（Air780E是Cat.1 LTE模块，纯LTE，不支持2G/3G）
    // 之前+CMS ERROR:331(no network service)的原因不是网络模式，而是网络未稳定/未附着
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4: Waiting for network registration (CS domain)...\r\n");
    bool network_registered = false;
    for (retry_count = 0; retry_count < NETWORK_REG_MAX_RETRIES; retry_count++) {
        LOS_TaskDelay(10); // 让出CPU
        if (air724ug_send_at_command(AT_CMD_CHECK_NETWORK, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            if (strstr(response, AT_RESP_NETWORK_REG_HOME) != NULL ||
                strstr(response, AT_RESP_NETWORK_REG_ROAMING) != NULL) {
                osal_printk("[LTE] CS network registered\r\n");
                network_registered = true;
                break;
            }
        }
        osal_printk("[LTE] Waiting... %d/%d\r\n", retry_count + 1, NETWORK_REG_MAX_RETRIES);
        uapi_tcxo_delay_ms(NETWORK_REG_RETRY_DELAY);
    }

    if (!network_registered) {
        osal_printk("[LTE] ERROR: Network registration timeout\r\n");
        return LTE_ERR_NETWORK_TIMEOUT;
    }

    // 4.1: 确认网络附着（yinerda文档第5步：只有返回1表示基站正常）
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4.1: Checking network attachment (AT+CGATT?)...\r\n");
    bool attached = false;
    for (retry_count = 0; retry_count < NETWORK_REG_MAX_RETRIES; retry_count++) {
        LOS_TaskDelay(10);
        if (air724ug_send_at_command("AT+CGATT?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            if (strstr(response, "+CGATT: 1") != NULL) {
                osal_printk("[LTE] Network attached (CGATT=1)\r\n");
                attached = true;
                break;
            }
        }
        osal_printk("[LTE] Waiting attachment... %d/%d\r\n", retry_count + 1, NETWORK_REG_MAX_RETRIES);
        uapi_tcxo_delay_ms(NETWORK_REG_RETRY_DELAY);
    }
    if (!attached) {
        osal_printk("[LTE] WARNING: Network not attached, SMS may fail\r\n");
    }

    // 4.2: 查询EPS注册状态 (AT+CEREG?) - Air780E是LTE模块
    // stat=6/7是"SMS only"业务，最适合短信；stat=1是普通注册
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4.2: Querying EPS (LTE) registration (AT+CEREG?)...\r\n");
    air724ug_send_at_command("AT+CEREG?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 4.3: 查询运营商信息 (AT+COPS?)
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4.3: Querying operator info...\r\n");
    air724ug_send_at_command("AT+COPS?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 4.4: 等待短信服务激活（关键！Cat.1模块LTE注网后短信服务激活较慢）
    // 每5秒查询一次+CEREG状态，监控短信服务是否就绪
    // stat=6/7是"SMS only"业务（最适合短信），stat=1是普通注册
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4.4: Waiting up to 30s for SMS service to activate...\r\n");
    bool sms_ready = false;
    for (int i = 0; i < 6; i++) {
        LOS_TaskDelay(10);
        osal_printk("[LTE] Check %d/6: ", i + 1);
        if (air724ug_send_at_command("AT+CEREG?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            if (strstr(response, "+CEREG: 0,6") != NULL || strstr(response, "+CEREG: 0,7") != NULL) {
                osal_printk("[LTE] SMS-only service activated!\r\n");
                sms_ready = true;
                break;
            } else if (strstr(response, "+CEREG: 0,1") != NULL) {
                osal_printk("[LTE] Normal registration (stat=1), still waiting...\r\n");
            } else {
                osal_printk("[LTE] Other state: %s\r\n", response);
            }
        }
        uapi_tcxo_delay_ms(5000); // 等待5秒
    }
    if (!sms_ready) {
        osal_printk("[LTE] WARNING: SMS service not in stat=6, trying anyway (stat=1 may still work)\r\n");
    }

    // 4.5: 查询信号强度（诊断用）
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 4.5: Querying signal quality...\r\n");
    if (air724ug_send_at_command("AT+CSQ\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
        osal_printk("[LTE] Signal quality reported above (rssi>=10 OK, <10 weak, 99 no signal)\r\n");
    } else {
        osal_printk("[LTE] WARNING: Failed to query signal quality\r\n");
    }

    // 6: 启用详细错误报告 AT+CMEE=2
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 6: Enabling detailed error reports (AT+CMEE=2)...\r\n");
    air724ug_send_at_command("AT+CMEE=2\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 7: 设置短信文本模式（AT+CMGF=1）
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 7: Setting SMS text mode (AT+CMGF=1)...\r\n");
    if (air724ug_send_at_command(AT_CMD_SMS_TEXT_MODE, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) != 0) {
        osal_printk("[LTE] ERROR: Failed to set SMS text mode\r\n");
        return LTE_ERR_SMS_MODE_FAILED;
    }

    // 8: 设置字符集为IRA（按PDF手册第115-116页中文短信示例：不设置CSCS="UCS2"，保持IRA）
    // 手册示例流程：AT+CMGF=1 → AT+CSMP=17,167,0,8 → AT+CMGS="手机号" → 611F8C22<Ctrl+Z>
    // 注意：设置CSCS="UCS2"会导致模块把手机号和内容都按UCS2解析，反而乱码
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 8: Setting charset to IRA (per PDF manual, no CSCS=UCS2)\r\n");
    air724ug_send_at_command(AT_CMD_SMS_CHARSET_IRA, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 8.1: 设置CSMP参数（中文短信：AT+CSMP=17,167,0,8，dcs=8表示UCS2编码，这是关键）
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 8.1: Setting CSMP=17,167,0,8 (Chinese SMS, dcs=8 UCS2)...\r\n");
    air724ug_send_at_command(AT_CMD_SMS_CSMP_CN, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 9: 查询短信中心号码(SMSC) - 诊断用
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 9: Querying SMSC (SMS center)...\r\n");
    if (air724ug_send_at_command("AT+CSCA?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) != 0) {
        osal_printk("[LTE] WARNING: Failed to query SMSC\r\n");
    }

    // 10: 查询短信服务状态
    LOS_TaskDelay(10);
    osal_printk("[LTE] Step 10: Querying SMS service status...\r\n");
    if (air724ug_send_at_command("AT+CMGF?\r\n", response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) != 0) {
        osal_printk("[LTE] WARNING: Failed to query SMS format\r\n");
    }

    osal_printk("[LTE] ========== Initialization Complete ==========\r\n");
    return 0;
}

// UTF-8转UCS2编码（将UTF-8字符串转换为UCS2原始字节，大端序）
// 输出: ucs2_buf（每个字符占2字节，如"警"→0x8B 0x66）
// 返回: UCS2字节长度（字节数，不含结束符）
static int utf8_to_ucs2(const char *utf8_str, uint8_t *ucs2_buf, int buf_size)
{
    if (utf8_str == NULL || ucs2_buf == NULL || buf_size <= 0) {
        return 0;
    }

    int out_pos = 0;
    int i = 0;
    int len = strlen(utf8_str);

    while (i < len) {
        uint32_t codepoint = 0;
        uint8_t ch = (uint8_t)utf8_str[i];

        if (ch < 0x80) {
            codepoint = ch;
            i += 1;
        } else if ((ch & 0xE0) == 0xC0) {
            codepoint = (ch & 0x1F) << 6;
            if (i + 1 < len) {
                codepoint |= (uint8_t)utf8_str[i + 1] & 0x3F;
            }
            i += 2;
        } else if ((ch & 0xF0) == 0xE0) {
            codepoint = (ch & 0x0F) << 12;
            if (i + 1 < len) {
                codepoint |= ((uint8_t)utf8_str[i + 1] & 0x3F) << 6;
            }
            if (i + 2 < len) {
                codepoint |= (uint8_t)utf8_str[i + 2] & 0x3F;
            }
            i += 3;
        } else if ((ch & 0xF8) == 0xF0) {
            codepoint = (ch & 0x07) << 18;
            if (i + 1 < len) {
                codepoint |= ((uint8_t)utf8_str[i + 1] & 0x3F) << 12;
            }
            if (i + 2 < len) {
                codepoint |= ((uint8_t)utf8_str[i + 2] & 0x3F) << 6;
            }
            if (i + 3 < len) {
                codepoint |= (uint8_t)utf8_str[i + 3] & 0x3F;
            }
            i += 4;
        } else {
            i += 1;
            continue;
        }

        // 大端序写入UCS2字节
        if (out_pos + 2 >= buf_size) {
            break;
        }
        ucs2_buf[out_pos++] = (uint8_t)(codepoint >> 8);   // 高字节
        ucs2_buf[out_pos++] = (uint8_t)(codepoint & 0xFF); // 低字节
    }

    return out_pos;
}

// 发送短信（中文UCS2编码模式）
int air724ug_send_sms(const char *phone_number, const char *message)
{
    // 参数校验
    if (phone_number == NULL || message == NULL) {
        osal_printk("[LTE] ERROR: Invalid parameters\r\n");
        return -1;
    }

    char response[SMS_RESPONSE_SIZE];
    char command[AT_COMMAND_SIZE];
    const int response_size = sizeof(response);
    const int command_size = sizeof(command);

    osal_printk("[LTE] ========== Sending SMS (UCS2 mode) ==========\r\n");
    osal_printk("[LTE] To: %s\r\n", phone_number);
    osal_printk("[LTE] Message: %s\r\n", message);

    // 按PDF手册第115-116页中文短信流程（关键：不要设置CSCS="UCS2"，保持IRA默认）：
    // 1. AT+CMGF=1 (TEXT模式)
    // 2. AT+CSMP=17,167,0,8 (dcs=8表示UCS2，这是关键！)
    // 3. AT+CMGS="手机号" (手机号用普通ASCII，手册示例)
    // 4. 等待">"，发送UCS2十六进制内容 + Ctrl+Z
    // 注意：设置CSCS="UCS2"会导致模块把手机号和内容都按UCS2解析，反而乱码！
    LOS_TaskDelay(20);

    // 1. 设置文本模式
    int retry = 0;
    for (retry = 0; retry < 3; retry++) {
        if (air724ug_send_at_command(AT_CMD_SMS_TEXT_MODE, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            break;
        }
        osal_printk("[LTE] WARNING: Set text mode failed, retry %d\r\n", retry + 1);
        LOS_TaskDelay(20);
    }

    // 2. 设置CSCS="IRA"（恢复IRA模式，手册示例使用默认IRA）
    LOS_TaskDelay(20);
    air724ug_send_at_command(AT_CMD_SMS_CHARSET_IRA, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 3. 设置CSMP参数（关键：dcs=8表示UCS2编码，这是中文短信的关键设置）
    LOS_TaskDelay(20);
    for (retry = 0; retry < 3; retry++) {
        if (air724ug_send_at_command(AT_CMD_SMS_CSMP_CN, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT) == 0) {
            break;
        }
        osal_printk("[LTE] WARNING: Set CSMP failed, retry %d\r\n", retry + 1);
        LOS_TaskDelay(20);
    }

    // 3.1 查询CSMP确认（诊断用）
    LOS_TaskDelay(20);
    air724ug_send_at_command(AT_CMD_SMS_CSMP_QUERY, response, sizeof(response), AT_CMD_TIMEOUT_DEFAULT);

    // 4. 将短信内容从UTF-8转换为UCS2原始字节（大端序，直接发送给模块）
    uint8_t ucs2_buf[256] = {0};
    int ucs2_len = utf8_to_ucs2(message, ucs2_buf, sizeof(ucs2_buf));
    osal_printk("[LTE] UCS2 bytes (len=%d): ", ucs2_len);
    for (int j = 0; j < ucs2_len && j < 32; j++) {
        osal_printk("%02X ", ucs2_buf[j]);
    }
    osal_printk("\r\n");

    // 5. 发送 AT+CMGS 命令（手机号用普通ASCII，按官网示例）
    snprintf(command, command_size, "AT+CMGS=\"%s\"\r\n", phone_number);
    osal_printk("[LTE] TX: %s", command);
    uapi_uart_write(AIR724UG_UART_ID, (const uint8_t *)command, strlen(command), 1000);

    // 等待 ">" 提示符
    uint32_t start_time = uapi_tcxo_get_ms();
    int pos = 0;
    bool prompt_received = false;
    memset(response, 0, response_size);
    uint32_t last_yield_time = start_time;

    while (uapi_tcxo_get_ms() - start_time < AT_CMD_TIMEOUT_LONG) {
        uint8_t byte;
        if (uapi_uart_read(AIR724UG_UART_ID, &byte, 1, UART_READ_INTERVAL_MS) > 0) {
            response[pos++] = byte;
            if (pos >= response_size - 1) {
                break;
            }

            response[pos] = '\0';
            if (strchr(response, AT_RESP_SMS_PROMPT) != NULL) {
                prompt_received = true;
                osal_printk("[LTE] RX: Prompt received\r\n");
                break;
            }
        }

        // 每100ms让出一次CPU，防止长时间占用
        uint32_t current_time = uapi_tcxo_get_ms();
        if (current_time - last_yield_time >= 100) {
            LOS_TaskDelay(1);
            last_yield_time = current_time;
        }

        uapi_tcxo_delay_ms(UART_READ_INTERVAL_MS);
    }

    if (!prompt_received) {
        osal_printk("[LTE] ERROR: No prompt received\r\n");
        osal_printk("[LTE] Response: %s\r\n", response);
        return -1;
    }

    // 收到">"后发送UCS2原始字节 + Ctrl+Z（按官网示例，直接发送中文内容）
    osal_printk("[LTE] Sending UCS2 raw bytes (len=%d)...\r\n", ucs2_len);

    // 构造发送缓冲区：UCS2原始字节 + Ctrl+Z
    uint8_t send_buf[256];
    if (ucs2_len + 2 > (int)sizeof(send_buf)) {
        osal_printk("[LTE] ERROR: Message too long\r\n");
        return -4;
    }
    memcpy(send_buf, ucs2_buf, ucs2_len);
    send_buf[ucs2_len] = 0x1A; // Ctrl+Z 结束符
    int total_send = ucs2_len + 1;

    // 一次性写入UCS2原始字节 + Ctrl+Z
    int write_ret = uapi_uart_write(AIR724UG_UART_ID, send_buf, total_send, 2000);
    osal_printk("[LTE] Write result: %d bytes (expected %d)\r\n", write_ret, total_send);
    osal_printk("[LTE] Ctrl+Z (0x1A) sent\r\n");

    // 等待发送结果
    osal_printk("[LTE] Waiting for confirmation (max %ds)...\r\n", SMS_SEND_TIMEOUT / 1000);
    memset(response, 0, response_size);
    start_time = uapi_tcxo_get_ms();
    last_yield_time = start_time;
    uint32_t last_progress_time = start_time;
    pos = 0;

    while (uapi_tcxo_get_ms() - start_time < SMS_SEND_TIMEOUT) {
        uint8_t byte;
        if (uapi_uart_read(AIR724UG_UART_ID, &byte, 1, UART_READ_INTERVAL_MS) > 0) {
            response[pos++] = byte;
            if (pos >= response_size - 1) {
                break;
            }

            response[pos] = '\0';

            // 实时打印收到的每个字节（十六进制），用于调试
            osal_printk("[LTE] RX byte: 0x%02X ('%c')\r\n", byte, (byte >= 0x20 && byte < 0x7F) ? byte : '.');

            // 模块响应格式: +CMGS: <mr>\r\nOK\r\n
            if (strstr(response, AT_RESP_SMS_SENT) != NULL && strstr(response, AT_RESP_OK_CRLF) != NULL) {
                osal_printk("[LTE] ========== SMS Sent Successfully ==========\r\n");
                osal_printk("[LTE] Response: %s\r\n", response);
                return 0;
            }

            // 检查发送失败 - ERROR
            if (strstr(response, AT_RESP_ERROR_CRLF) != NULL) {
                osal_printk("[LTE] ERROR: SMS send failed\r\n");
                osal_printk("[LTE] Response: %s\r\n", response);
                return -2;
            }

            // 检查发送失败 - +CMS ERROR (短信服务层错误，AT+CMEE=2启用后会有详细原因)
            // 注意：+CMS ERROR: <err> 格式，错误码在冒号后面，需要继续读取
            if (strstr(response, "+CMS ERROR") != NULL) {
                // 等待错误码完整（最多再读500ms）
                uint32_t err_start = uapi_tcxo_get_ms();
                while (uapi_tcxo_get_ms() - err_start < 500) {
                    uint8_t b;
                    if (uapi_uart_read(AIR724UG_UART_ID, &b, 1, 10) > 0) {
                        response[pos++] = b;
                        response[pos] = '\0';
                        if (pos >= response_size - 1) {
                            break;
                        }
                        // 收到换行符表示错误码结束
                        if (b == 0x0A) {
                            break;
                        }
                    }
                    uapi_tcxo_delay_ms(10);
                }
                osal_printk("[LTE] ERROR: SMS service error (CMS ERROR)\r\n");
                osal_printk("[LTE] Full response: %s\r\n", response);
                return -5;
            }
        }

        // 每5秒打印一次等待进度（诊断模块是否完全无响应）
        uint32_t current_time = uapi_tcxo_get_ms();
        if (current_time - last_progress_time >= 5000) {
            osal_printk("[LTE] Still waiting... %ds elapsed, %d bytes received\r\n", (current_time - start_time) / 1000,
                        pos);
            last_progress_time = current_time;
        }

        // 每100ms让出一次CPU，防止长时间占用
        if (current_time - last_yield_time >= 100) {
            LOS_TaskDelay(1);
            last_yield_time = current_time;
        }

        uapi_tcxo_delay_ms(UART_READ_INTERVAL_MS);
    }

    osal_printk("[LTE] ERROR: SMS send timeout\r\n");
    osal_printk("[LTE] Response: %s\r\n", response);
    return -3;
}

// UART 通信测试函数
int air724ug_uart_test(void)
{
    osal_printk("[LTE] ========== UART Test ==========\r\n");

    // 1: 发送简单字符串
    const char *test_str = "AT\r\n";
    osal_printk("[LTE] Test 1: Sending '%s'\r\n", test_str);
    int ret = uapi_uart_write(AIR724UG_UART_ID, (const uint8_t *)test_str, strlen(test_str), 1000);
    osal_printk("[LTE] Write result: %d bytes\r\n", ret);

    // 2: 尝试读取响应
    char rx_buf[64] = {0};
    uapi_tcxo_delay_ms(500);
    int rx_len = uapi_uart_read(AIR724UG_UART_ID, (uint8_t *)rx_buf, sizeof(rx_buf) - 1, 100);
    osal_printk("[LTE] Read result: %d bytes\r\n", rx_len);

    if (rx_len > 0) {
        rx_buf[rx_len] = '\0';
        osal_printk("[LTE] Received: %s\r\n", rx_buf);
        osal_printk("[LTE] Test PASSED - Module responding!\r\n");
        return 0;
    } else {
        osal_printk("[LTE] Test FAILED - No response\r\n");
        osal_printk("[LTE] Possible issues:\r\n");
        osal_printk("[LTE]   1. Check TX/RX wiring (should be crossed)\r\n");
        osal_printk("[LTE]   2. Check module power supply\r\n");
        osal_printk("[LTE]   3. Check baud rate (current: %d)\r\n", AIR724UG_BAUD_RATE);
        osal_printk("[LTE]   4. Check if UART%d is correct port\r\n", AIR724UG_UART_ID);
        return -1;
    }
}
