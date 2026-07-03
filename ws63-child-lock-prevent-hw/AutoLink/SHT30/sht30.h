#ifndef __SHT30_H__
#define __SHT30_H__

#include <stdint.h>

// DHT11使用GPIO11（S_MGPIO11 = GPIO0_11）
// 保持原有接口名称不变，避免修改MQTT和AutoLink.c

// 温湿度数据存储结构体（与原SHT30兼容）
typedef struct {
    float temperature; // 温度（单位：℃）
    float humidity;    // 湿度（单位：%RH）
} sht30_data_t;

// 兼容性定义（AutoLink.c中可能引用）
#define SHT30_I2C_BUS 0

/**
 * @brief  初始化DHT11传感器（GPIO11）
 * @return 错误码（ERRCODE_SUCC表示成功）
 */
errcode_t sht30_init(void);

/**
 * @brief  读取DHT11温湿度数据
 * @param  bus: 兼容参数，DHT11不使用I2C，忽略
 * @param  data: 输出参数，存储温湿度
 * @return 错误码（ERRCODE_SUCC表示成功）
 */
errcode_t sht30_read_data(int bus, sht30_data_t *data);

/**
 * @brief  反初始化（空函数，兼容接口）
 */
errcode_t sht30_deinit(int bus);

#endif // __SHT30_H__
