#ifndef CJSON_DEMO_H
#define CJSON_DEMO_H

#include <stdbool.h>

/* MQTT下行命令类型 */
typedef enum {
    CMD_NONE = 0, /* 无命令 */
    CMD_FAN_ON,   /* 风扇开 */
    CMD_FAN_OFF,  /* 风扇关 */
    CMD_SERVO_0,  /* 舵机转0度 */
    CMD_SERVO_90, /* 舵机转90度 */
} mqtt_cmd_type_t;

/* MQTT下行命令解析结果 */
typedef struct {
    mqtt_cmd_type_t cmd_type; /* 命令类型 */
    int servo_angle;          /* 舵机角度（仅CMD_SERVO_ANGLE时有效） */
} mqtt_cmd_t;

char *make_json(char *service_id, char *temperature, char *humidity, char *co2, char *tvoc, char *motion);
char *parse_json(char *json_string);
char *combine_strings(int str_amount, char *str1, ...);

/* 解析华为云IoT下发的命令，返回命令类型和参数 */
mqtt_cmd_t parse_mqtt_command(char *json_string);

/* 命令执行后更新本地状态记录，防止死循环 */
void update_reported_state(int sg90_angle, int fan_status);

#endif
