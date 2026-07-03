#ifndef LTE_724UG_H
#define LTE_724UG_H

#include <stdint.h>

// 初始化UART（配置引脚和波特率）
void air724ug_init(void);

// 初始化4G模块（AT测试、查SIM卡、等网络、设短信模式）
// 返回: 0=成功, 负数=失败
int air724ug_module_init(void);

// 发送中文短信（UCS2编码）
// phone_number: 手机号字符串，如 "13800138000"
// message: 短信内容，支持中文（UTF-8编码）
// 返回: 0=成功, 负数=失败
int air724ug_send_sms(const char *phone_number, const char *message);

// UART通信测试（仅用于调试）
int air724ug_uart_test(void);

#endif // LTE_724UG_H
