#ifndef __SGP30_H__
#define __SGP30_H__

#include <stdint.h>
#include "i2c.h"

/* SGP30 I2C地址 */
#define SGP30_I2C_ADDR 0x58 /* 7位地址 */

/* SGP30命令 */
#define SGP30_CMD_INIT_AIR_QUALITY 0x2003        /* 初始化空气质量测量 */
#define SGP30_CMD_MEASURE_AIR_QUALITY 0x2008     /* 测量空气质量 */
#define SGP30_CMD_GET_BASELINE 0x2015            /* 获取基线值 */
#define SGP30_CMD_SET_BASELINE 0x201e            /* 设置基线值 */
#define SGP30_CMD_GET_FEATURE_SET_VERSION 0x202f /* 获取特性集版本 */
#define SGP30_CMD_MEASURE_TEST 0x2032            /* 测量测试 */

/* SGP30数据结构体 */
typedef struct {
    uint16_t CO2_eq; /* CO2等效值 (ppm) */
    uint16_t TVOC;   /* TVOC值 (ppb) */
} sgp30_data_t;

/**
 * @brief 初始化SGP30传感器
 * @return 错误码（ERRCODE_SUCC表示成功）
 */
errcode_t sgp30_init(void);

/**
 * @brief 检查传感器是否已完成基线校准
 * @return 1=已校准, 0=未校准
 */
uint8_t sgp30_is_calibrated(void);

/**
 * @brief 读取SGP30空气质量数据
 * @param data: 存储数据的指针
 * @return 错误码（ERRCODE_SUCC表示成功）
 */
errcode_t sgp30_read_air_quality(sgp30_data_t *data);

#endif /* __SGP30_H__ */