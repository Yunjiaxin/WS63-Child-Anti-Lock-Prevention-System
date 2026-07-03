#include <stdint.h>
#include <stdio.h>
#include "pinctrl.h"
#include "gpio.h"
#include "soc_osal.h"
#include "tcxo.h"
#include "errcode.h"
#include "sht30.h"

// DHT11数据引脚：GPIO11 (S_MGPIO11 = GPIO0_11)
#define DHT11_PIN S_MGPIO11

// 等待引脚电平变化，返回等待的微秒数，超时返回0
static uint32_t dht11_wait_level(gpio_level_t level, uint32_t timeout_us)
{
    uint64_t start = uapi_tcxo_get_us();
    while (uapi_gpio_get_val(DHT11_PIN) == level) {
        if ((uint32_t)(uapi_tcxo_get_us() - start) > timeout_us) {
            return 0; // 超时
        }
    }
    return (uint32_t)(uapi_tcxo_get_us() - start);
}

// 微秒延时
static void dht11_delay_us(uint32_t us)
{
    uint64_t start = uapi_tcxo_get_us();
    while ((uint32_t)(uapi_tcxo_get_us() - start) < us) {
    }
}

// 读取一个字节（8位）
static uint8_t dht11_read_byte(void)
{
    uint8_t dat = 0;
    for (int i = 0; i < 8; i++) {
        // 等待低电平结束（50us的低电平前导）
        if (dht11_wait_level(GPIO_LEVEL_LOW, 100) == 0) {
            return 0xFF;
        }
        // 高电平的持续时间决定数据位：26-28us=0, 70us=1
        uint64_t start = uapi_tcxo_get_us();
        while (uapi_gpio_get_val(DHT11_PIN) == GPIO_LEVEL_HIGH) {
            if ((uint32_t)(uapi_tcxo_get_us() - start) > 100) {
                break;
            }
        }
        uint32_t high_time = (uint32_t)(uapi_tcxo_get_us() - start);
        dat <<= 1;
        if (high_time > 40) {
            dat |= 1;
        }
    }
    return dat;
}

errcode_t sht30_init(void)
{
    uapi_pin_set_mode(DHT11_PIN, HAL_PIO_FUNC_GPIO);
    uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_OUTPUT);
    uapi_gpio_set_val(DHT11_PIN, GPIO_LEVEL_HIGH);
    printf("DHT11 init OK (GPIO11=S_MGPIO11)\r\n");
    return ERRCODE_SUCC;
}

errcode_t sht30_read_data(int bus, sht30_data_t *data)
{
    (void)bus;
    if (data == NULL) {
        return ERRCODE_FAIL;
    }

    uint8_t buf[5] = {0};

    // 1. 主机发送起始信号：拉低至少18ms，然后拉高
    uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_OUTPUT);
    uapi_gpio_set_val(DHT11_PIN, GPIO_LEVEL_LOW);
    osal_msleep(20); // 拉低20ms
    uapi_gpio_set_val(DHT11_PIN, GPIO_LEVEL_HIGH);
    dht11_delay_us(30); // 拉高30us

    // 2. 切换为输入模式，等待DHT11响应
    uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_INPUT);
    dht11_delay_us(10);

    // 3. 检测DHT11响应：低电平80us + 高电平80us
    if (dht11_wait_level(GPIO_LEVEL_LOW, 100) == 0) {
        printf("DHT11 no response (no low)\n");
        return ERRCODE_FAIL;
    }
    if (dht11_wait_level(GPIO_LEVEL_HIGH, 100) == 0) {
        printf("DHT11 no response (no high)\n");
        return ERRCODE_FAIL;
    }

    // 4. 读取40位数据（5字节）
    for (int i = 0; i < 5; i++) {
        buf[i] = dht11_read_byte();
    }

    // 5. 等待总线释放（最后50us低电平）
    dht11_delay_us(50);

    // 恢复输出高电平
    uapi_gpio_set_dir(DHT11_PIN, GPIO_DIRECTION_OUTPUT);
    uapi_gpio_set_val(DHT11_PIN, GPIO_LEVEL_HIGH);

    // 6. 校验
    if (buf[0] + buf[1] + buf[2] + buf[3] != buf[4]) {
        printf("DHT11 CRC error: %d,%d,%d,%d,%d\n", buf[0], buf[1], buf[2], buf[3], buf[4]);
        return ERRCODE_FAIL;
    }

    data->humidity = (float)buf[0] + (float)buf[1] * 0.1f;
    data->temperature = (float)buf[2] + (float)buf[3] * 0.1f;

    return ERRCODE_SUCC;
}

errcode_t sht30_deinit(int bus)
{
    (void)bus;
    return ERRCODE_SUCC;
}
