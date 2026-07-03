#ifndef __HCSR505_H__
#define __HCSR505_H__

#include <stdint.h>
#include "errcode.h"

// HC-SR505 人体红外传感器引脚：GPIO14
// GPIO4(S_MGPIO4)与QSPI0_CLK冲突，改用GPIO14

// 传感器状态
typedef enum {
    HCSR505_NO_DETECTION = 0, // 无人
    HCSR505_DETECTED = 1,     // 检测到人体
} hcsr505_state_t;

/**
 * @brief  初始化 HC-SR505 传感器（GPIO4 配置为输入，带内部下拉）
 * @return ERRCODE_SUCC 成功
 */
errcode_t hcsr505_init(void);

/**
 * @brief  读取传感器当前状态（轮询方式）
 * @return HCSR505_DETECTED: 检测到人体, HCSR505_NO_DETECTION: 无人
 * @note   HC-SR505 检测到人体后输出高电平并保持约 8 秒（可重复触发）
 */
hcsr505_state_t hcsr505_read(void);

/**
 * @brief  读取原始电平值（调试用）
 * @return 0: 低电平, 1: 高电平
 */
int hcsr505_read_raw(void);

#endif // __HCSR505_H__
