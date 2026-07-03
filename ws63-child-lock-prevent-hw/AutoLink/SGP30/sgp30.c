#include <stdio.h>
#include "sgp30.h"
#include "i2c.h"
#include "soc_osal.h"

#define SGP30_I2C_BUS 1
#define POLYNOMIAL 0x31

static uint8_t sgp30_crc8(uint8_t data[], uint8_t nbrOfBytes)
{
    uint8_t bit;
    uint8_t crc = 0xFF;
    uint8_t byteCtr;
    for (byteCtr = 0; byteCtr < nbrOfBytes; byteCtr++) {
        crc ^= (data[byteCtr]);
        for (bit = 8; bit > 0; --bit) {
            if (crc & 0x80)
                crc = (crc << 1) ^ POLYNOMIAL;
            else
                crc = (crc << 1);
        }
    }
    return crc;
}

errcode_t sgp30_init(void)
{
    errcode_t ret;
    uint8_t cmd_buf[2] = {0x20, 0x03};
    i2c_data_t i2c_data;

    osal_msleep(200);

    i2c_data.send_buf = cmd_buf;
    i2c_data.send_len = 2;
    i2c_data.receive_buf = NULL;
    i2c_data.receive_len = 0;

    ret = uapi_i2c_master_write(SGP30_I2C_BUS, SGP30_I2C_ADDR, &i2c_data);
    if (ret != ERRCODE_SUCC) {
        printf("SGP30 init failed! ret=0x%X, addr=0x%X\n", ret, SGP30_I2C_ADDR);
        return ret;
    }

    osal_msleep(100);
    printf("SGP30 init OK!\n");
    return ERRCODE_SUCC;
}

errcode_t sgp30_read_air_quality(sgp30_data_t *data)
{
    if (data == NULL) {
        return ERRCODE_I2C_INVALID_PARAMETER;
    }

    errcode_t ret;
    uint8_t cmd_buf[2] = {0x20, 0x08};
    uint8_t recv_buf[6] = {0};
    i2c_data_t i2c_data;

    i2c_data.send_buf = cmd_buf;
    i2c_data.send_len = 2;
    i2c_data.receive_buf = NULL;
    i2c_data.receive_len = 0;

    ret = uapi_i2c_master_write(SGP30_I2C_BUS, SGP30_I2C_ADDR, &i2c_data);
    if (ret != ERRCODE_SUCC) {
        printf("SGP30 write failed! ret=0x%X\n", ret);
        data->CO2_eq = 400;
        data->TVOC = 0;
        return ret;
    }

    osal_msleep(20);

    i2c_data.send_buf = NULL;
    i2c_data.send_len = 0;
    i2c_data.receive_buf = recv_buf;
    i2c_data.receive_len = 6;

    ret = uapi_i2c_master_read(SGP30_I2C_BUS, SGP30_I2C_ADDR, &i2c_data);
    if (ret != ERRCODE_SUCC) {
        printf("SGP30 read failed! ret=0x%X\n", ret);
        data->CO2_eq = 400;
        data->TVOC = 0;
        return ret;
    }

    printf("SGP30 raw data: [%02X %02X %02X %02X %02X %02X]\n", recv_buf[0], recv_buf[1], recv_buf[2], recv_buf[3],
           recv_buf[4], recv_buf[5]);

    if (sgp30_crc8(&recv_buf[0], 2) != recv_buf[2]) {
        printf("SGP30 CO2 CRC err! calc=0x%X, recv=0x%X\n", sgp30_crc8(&recv_buf[0], 2), recv_buf[2]);
        data->CO2_eq = 400;
        data->TVOC = 0;
        return ERRCODE_I2C_WAIT_EXCEPTION;
    }

    if (sgp30_crc8(&recv_buf[3], 2) != recv_buf[5]) {
        printf("SGP30 TVOC CRC err! calc=0x%X, recv=0x%X\n", sgp30_crc8(&recv_buf[3], 2), recv_buf[5]);
        data->CO2_eq = 400;
        data->TVOC = 0;
        return ERRCODE_I2C_WAIT_EXCEPTION;
    }

    data->CO2_eq = (recv_buf[0] << 8) | recv_buf[1];
    data->TVOC = (recv_buf[3] << 8) | recv_buf[4];

    printf("SGP30: CO2=%d ppm, TVOC=%d ppb\n", data->CO2_eq, data->TVOC);
    return ERRCODE_SUCC;
}

uint8_t sgp30_is_calibrated(void)
{
    return 1;
}