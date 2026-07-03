#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <stdbool.h>
#include "cJSON.h"
#include "cjson_demo.h"

int string_length(char *str)
{
    if (str == NULL) {
        return 0;
    }
    int len = 0;
    char *temp_str = str;
    while (*temp_str++ != '\0') {
        len++;
    }
    return len;
}

char *combine_strings(int str_amount, char *str1, ...)
{
    int length = string_length(str1) + 1;
    if (length == 1) {
        return NULL;
    }

    char *result = malloc(length);
    if (result == NULL) {
        return NULL;
    }

    strcpy(result, str1);

    va_list args;
    va_start(args, str1);

    char *tem_str;
    while (--str_amount > 0) {
        tem_str = va_arg(args, char *);
        if (tem_str == NULL) {
            continue;
        }
        length += string_length(tem_str);
        result = realloc(result, length);
        if (result == NULL) {
            return NULL;
        }
        strcat(result, tem_str);
    }
    va_end(args);

    return result;
}

char *make_json(char *service_id, char *temperature, char *humidity, char *co2, char *tvoc, char *motion)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *services = cJSON_CreateArray();
    cJSON *service = cJSON_CreateObject();
    cJSON_AddStringToObject(service, "service_id", service_id);

    cJSON *properties = cJSON_CreateObject();
    cJSON_AddStringToObject(properties, "temperature", temperature);
    cJSON_AddStringToObject(properties, "humidity", humidity);
    cJSON_AddStringToObject(properties, "CO2", co2);
    cJSON_AddStringToObject(properties, "TVOC", tvoc);
    cJSON_AddStringToObject(properties, "motion", motion);

    cJSON_AddItemToObject(service, "properties", properties);
    cJSON_AddItemToArray(services, service);
    cJSON_AddItemToObject(root, "services", services);

    char *json_string = cJSON_Print(root);
    cJSON_Delete(root);
    return json_string;
}

char *parse_json(char *json_string)
{
    char *string = NULL;
    cJSON *root = cJSON_Parse(json_string);
    if (root == NULL) {
        printf("Error parsing JSON\n");
        return NULL;
    }
    cJSON *paras = cJSON_GetObjectItem(root, "paras");
    cJSON *beep = cJSON_GetObjectItem(paras, "beep");
    if (beep && cJSON_IsString(beep)) {
        printf("beep: %s\n", beep->valuestring);
        string = beep->valuestring;
    } else {
        printf("beep not found or is not a string\n");
    }
    cJSON_Delete(root);
    return string;
}

/* 全局变量：记录上次处理的影子version和reported状态，避免死循环 */
static int last_shadow_version = -1;
static int last_reported_sg90 = -1;
static int last_reported_fan = -1;

/* 命令执行后调用，更新本地记录的状态，防止下次影子查询又触发同一命令 */
void update_reported_state(int sg90_angle, int fan_status)
{
    if (sg90_angle >= 0) {
        last_reported_sg90 = sg90_angle;
    }
    if (fan_status >= 0) {
        last_reported_fan = fan_status;
    }
    printf("[MQTT CMD] Updated local state: SG90=%d, FAN=%d\n", last_reported_sg90, last_reported_fan);
}

/* 解析华为云IoT下发的命令
 * 支持四种JSON格式：
 * 1. 命令下发（topic: sys/commands/#）: {"paras":{"FAN":"ON"}}
 * 2. 属性设置（topic: sys/properties/set/#）: {"properties":{"FAN":"ON"}} 或直接 {"FAN":"ON"}
 * 3. 设备影子更新（topic: sys/shadow/update/accepted）: {"shadow":[{"desired":{"properties":{"FAN":"ON"}}}]}
 * 4. 设备影子查询响应（topic: sys/shadow/get/response/#）: {"shadow":[{"desired":{"properties":{"FAN":"ON"}}}]}
 *
 * 对于设备影子格式，如果 desired 为空，则从 reported.properties 读取
 * 通过对比reported状态和本地状态，区分是设备自己上报还是手机修改
 *
 * 支持的控制字段：
 *   风扇控制：FAN="ON" 或 FAN="OFF"（也兼容小写）
 *   舵机控制：SG90="90" 或 SG90="0"（字符串或数字）
 */
mqtt_cmd_t parse_mqtt_command(char *json_string)
{
    mqtt_cmd_t result = {CMD_NONE, 0};

    if (json_string == NULL) {
        return result;
    }

    cJSON *root = cJSON_Parse(json_string);
    if (root == NULL) {
        printf("[MQTT CMD] Error parsing JSON: %s\n", json_string);
        return result;
    }

    printf("[MQTT CMD] Received payload: %s\n", json_string);

    cJSON *paras = NULL;
    cJSON *shadow = cJSON_GetObjectItem(root, "shadow");
    if (shadow != NULL && cJSON_IsArray(shadow) && shadow->child != NULL) {
        cJSON *shadow_item = shadow->child;

        /* 提取version */
        cJSON *version_item = cJSON_GetObjectItem(shadow_item, "version");
        int current_version = -1;
        if (version_item && cJSON_IsNumber(version_item)) {
            current_version = version_item->valueint;
        }

        /* 优先从 desired.properties 读取（手机设置的期望值） */
        cJSON *desired = cJSON_GetObjectItem(shadow_item, "desired");
        if (desired != NULL) {
            paras = cJSON_GetObjectItem(desired, "properties");
            if (paras != NULL) {
                printf("[MQTT CMD] Reading from desired.properties (version=%d)\n", current_version);
            }
        }

        /* 如果 desired 为空，从 reported.properties 读取
         * 通过对比状态值判断是否为手机修改 */
        if (paras == NULL) {
            cJSON *reported = cJSON_GetObjectItem(shadow_item, "reported");
            if (reported != NULL) {
                cJSON *reported_props = cJSON_GetObjectItem(reported, "properties");
                if (reported_props != NULL) {
                    printf("[MQTT CMD] Reading from reported.properties (version=%d)\n", current_version);

                    /* 提取reported中的SG90和FAN值 */
                    int reported_sg90 = -1;
                    int reported_fan = -1;
                    cJSON *sg90_item = cJSON_GetObjectItem(reported_props, "SG90");
                    if (sg90_item) {
                        if (cJSON_IsString(sg90_item)) {
                            reported_sg90 = atoi(sg90_item->valuestring);
                        } else if (cJSON_IsNumber(sg90_item)) {
                            reported_sg90 = sg90_item->valueint;
                        }
                    }
                    cJSON *fan_item = cJSON_GetObjectItem(reported_props, "FAN");
                    if (fan_item) {
                        if (cJSON_IsString(fan_item)) {
                            reported_fan = atoi(fan_item->valuestring);
                            if (strcmp(fan_item->valuestring, "ON") == 0)
                                reported_fan = 1;
                            else if (strcmp(fan_item->valuestring, "OFF") == 0)
                                reported_fan = 0;
                        } else if (cJSON_IsNumber(fan_item)) {
                            reported_fan = fan_item->valueint;
                        }
                    }

                    printf("[MQTT CMD] Reported: SG90=%d (last=%d), FAN=%d (last=%d)\n", reported_sg90,
                           last_reported_sg90, reported_fan, last_reported_fan);

                    /* 判断是否为手机修改：状态值与上次记录的不同 */
                    bool is_phone_modified = false;
                    if (reported_sg90 >= 0 && last_reported_sg90 >= 0 && reported_sg90 != last_reported_sg90) {
                        is_phone_modified = true;
                        printf("[MQTT CMD] Phone modified SG90: %d -> %d\n", last_reported_sg90, reported_sg90);
                    }
                    if (reported_fan >= 0 && last_reported_fan >= 0 && reported_fan != last_reported_fan) {
                        is_phone_modified = true;
                        printf("[MQTT CMD] Phone modified FAN: %d -> %d\n", last_reported_fan, reported_fan);
                    }

                    /* 更新记录值 */
                    if (reported_sg90 >= 0)
                        last_reported_sg90 = reported_sg90;
                    if (reported_fan >= 0)
                        last_reported_fan = reported_fan;

                    /* 如果不是手机修改（是设备自己上报的），跳过不处理 */
                    if (!is_phone_modified) {
                        printf("[MQTT CMD] Skipping self-reported shadow (no change)\n");
                        last_shadow_version = current_version;
                        cJSON_Delete(root);
                        return result; /* 返回 CMD_NONE */
                    }

                    /* 是手机修改，使用 reported.properties 作为命令源 */
                    paras = reported_props;
                }
            }
        }

        /* 更新版本号记录 */
        if (current_version > 0) {
            last_shadow_version = current_version;
        }
    }

    /* 如果没有影子格式，尝试从 "paras" 字段取（命令下发格式） */
    if (paras == NULL) {
        paras = cJSON_GetObjectItem(root, "paras");
    }
    /* 如果没有 paras，尝试从 "properties" 字段取（属性设置格式） */
    if (paras == NULL) {
        paras = cJSON_GetObjectItem(root, "properties");
    }
    /* 如果都没有，直接从root取（裸JSON格式） */
    if (paras == NULL) {
        paras = root;
    }

    /* 解析风扇命令 FAN */
    cJSON *fan = cJSON_GetObjectItem(paras, "FAN");
    if (fan == NULL) {
        fan = cJSON_GetObjectItem(paras, "fan"); /* 兼容小写 */
    }
    if (fan && cJSON_IsString(fan)) {
        printf("[MQTT CMD] FAN command: %s\n", fan->valuestring);
        /* 大小写不敏感比较 */
        if (strcmp(fan->valuestring, "ON") == 0 || strcmp(fan->valuestring, "on") == 0) {
            result.cmd_type = CMD_FAN_ON;
        } else if (strcmp(fan->valuestring, "OFF") == 0 || strcmp(fan->valuestring, "off") == 0) {
            result.cmd_type = CMD_FAN_OFF;
        } else {
            printf("[MQTT CMD] Unknown FAN value: %s\n", fan->valuestring);
        }
        cJSON_Delete(root);
        return result;
    }

    /* 解析舵机命令 SG90 */
    cJSON *servo = cJSON_GetObjectItem(paras, "SG90");
    if (servo == NULL) {
        servo = cJSON_GetObjectItem(paras, "sg90"); /* 兼容小写 */
    }
    if (servo) {
        int angle = 0;
        if (cJSON_IsString(servo)) {
            angle = atoi(servo->valuestring);
            printf("[MQTT CMD] SG90 command (string): %s\n", servo->valuestring);
        } else if (cJSON_IsNumber(servo)) {
            angle = servo->valueint;
            printf("[MQTT CMD] SG90 command (number): %d\n", angle);
        }

        if (angle == 0) {
            result.cmd_type = CMD_SERVO_0;
            result.servo_angle = 0;
        } else if (angle == 90) {
            result.cmd_type = CMD_SERVO_90;
            result.servo_angle = 90;
        } else if (angle > 0 && angle <= 180) {
            /* 支持任意角度，统一用CMD_SERVO_90类型保存角度 */
            result.cmd_type = CMD_SERVO_90;
            result.servo_angle = angle;
        } else {
            printf("[MQTT CMD] Invalid SG90 angle: %d\n", angle);
        }
        cJSON_Delete(root);
        return result;
    }

    printf("[MQTT CMD] No FAN or SG90 command found in payload\n");
    cJSON_Delete(root);
    return result;
}
