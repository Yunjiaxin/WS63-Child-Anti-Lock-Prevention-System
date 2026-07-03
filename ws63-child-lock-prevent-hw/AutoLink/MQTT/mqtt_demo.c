#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <stdint.h>

#include "MQTTClient.h"
#include "MQTTClientPersistence.h"
#include "osal_debug.h"
#include "MQTTClient.h"
#include "los_memory.h"
#include "los_task.h"
#include "soc_osal.h"
#include "app_init.h"
#include "common_def.h"
#include "wifi_connect.h"
#include "watchdog.h"
#include "cjson_demo.h"
#include "mqtt_demo.h"
#include "../SLE/sle_server.h"
#include "../FAN/fan_control.h"
#include "../SG90/sg90_servo.h"

/* AutoLink.c中定义的全局舵机状态及操作函数 */
extern volatile int g_servo_angle;
void set_servo_angle_global(int angle);
int get_servo_angle_global(void);

#define ADDRESS "tcp://b2305098be.st1.iotda-device.cn-north-4.myhuaweicloud.com"
#define CLIENTID "6a2918decbb0cf6bb9638b99_147852369_0_1_2026063013"
#define TOPIC "MQTT Examples"
#define PAYLOAD "Hello World!"
#define QOS 1

#define CONFIG_WIFI_SSID "iQQO"     // 要连接的WiFi 热点账号
#define CONFIG_WIFI_PWD "lsj159357" // 要连接的WiFi 热点密码
#define MQTT_STA_TASK_PRIO 24
#define MQTT_STA_TASK_STACK_SIZE 0x1000
#define TIMEOUT 10000L
#define MSG_MAX_LEN sizeof(MQTT_msg) // MQTT_msg结构体实际大小
#define MSG_QUEUE_SIZE 32

static unsigned long g_msg_queue;
volatile MQTTClient_deliveryToken deliveredtoken;
char *g_username = "6a2918decbb0cf6bb9638b99_147852369"; // deviceId
char *g_password = "62a056f5f6a7a1c14144ed25fc064cf68e71c7939459b0a10085a31141f7a5dc";
MQTTClient client;
extern int MQTTClient_init(void);

void delivered(void *context, MQTTClient_deliveryToken dt)
{
    unused(context);
    printf("Message with token value %d delivery confirmed\r\n", dt);
    deliveredtoken = dt;
}

int msgArrved(void *context, char *topic_name, int topic_len, MQTTClient_message *message)
{
    unused(context);
    unused(topic_len);
    MQTT_msg *receive_msg = osal_kmalloc(sizeof(MQTT_msg), 0);
    if (receive_msg == NULL) {
        printf("[MQTT] msgArrved: malloc failed\n");
        return 1;
    }
    printf("mqtt_message_arrive() success, the topic is %s, the payload is %s \n", topic_name,
           (char *)message->payload);

    /* 复制payload内容（不能只存指针，MQTT库会在回调返回后释放message）
     * 分配独立内存保存payload，在主循环用完后释放 */
    int payload_len = message->payloadlen;
    if (payload_len <= 0) {
        payload_len = strlen((char *)message->payload);
    }
    char *payload_copy = osal_kmalloc(payload_len + 1, 0);
    if (payload_copy == NULL) {
        printf("[MQTT] msgArrved: payload malloc failed\n");
        osal_kfree(receive_msg);
        return 1;
    }
    memcpy(payload_copy, message->payload, payload_len);
    payload_copy[payload_len] = '\0';

    receive_msg->msg_type = EN_MSG_PARS;
    receive_msg->receive_payload = payload_copy;
    uint32_t ret = osal_msg_queue_write_copy(g_msg_queue, receive_msg, sizeof(MQTT_msg), OSAL_WAIT_FOREVER);
    if (ret != 0) {
        printf("ret = %#x\r\n", ret);
        osal_kfree(payload_copy);
        osal_kfree(receive_msg);
        return -1;
    }
    return 1;
}

void connlost(void *context, char *cause)
{
    unused(context);
    printf("mqtt_connection_lost() error, cause: %s\n", cause);
}

int mqtt_subscribe(const char *topic)
{
    printf("[MQTT] subscribe start: %s, QOS=%d\r\n", topic, QOS);
    int ret = MQTTClient_subscribe(client, topic, QOS);
    if (ret == MQTTCLIENT_SUCCESS) {
        printf("[MQTT] subscribe success: %s\r\n", topic);
    } else {
        printf("[MQTT] subscribe failed: %s, ret=%d\r\n", topic, ret);
    }
    return ret;
}

int mqtt_publish(const char *topic, MQTT_msg *report_msg)
{
    MQTTClient_message pubmsg = MQTTClient_message_initializer;
    MQTTClient_deliveryToken token;
    int rc = 0;
    char *msg = make_json("environment", report_msg->temp, report_msg->humi, report_msg->CO2, report_msg->TVOC,
                          report_msg->motion);
    if (msg == NULL) {
        printf("mqtt_publish: make_json failed\r\n");
        return -1;
    }
    pubmsg.payload = msg;
    pubmsg.payloadlen = (int)strlen(msg);
    pubmsg.qos = QOS;
    pubmsg.retained = 0;
    rc = MQTTClient_publishMessage(client, topic, &pubmsg, &token);
    if (rc != MQTTCLIENT_SUCCESS) {
        printf("mqtt_publish failed\r\n");
    }
    printf("mqtt_publish(), the payload is %s, the topic is %s\r\n", msg, topic);
    osal_kfree(msg);
    msg = NULL;
    return rc;
}

int mqtt_connect(void)
{
    MQTTClient_connectOptions conn_opts = MQTTClient_connectOptions_initializer;
    int rc;
    printf("start mqtt sync subscribe...\r\n");
    printf("[MQTT DEBUG] ADDRESS=%s\r\n", ADDRESS);
    printf("[MQTT DEBUG] CLIENTID=%s\r\n", CLIENTID);
    printf("[MQTT DEBUG] username=%s\r\n", g_username);
    printf("[MQTT DEBUG] password=%s\r\n", g_password);
    MQTTClient_init();
    MQTTClient_create(&client, ADDRESS, CLIENTID, MQTTCLIENT_PERSISTENCE_NONE, NULL);
    conn_opts.keepAliveInterval = 120;
    conn_opts.cleansession = 1;
    if (g_username != NULL) {
        conn_opts.username = g_username;
        conn_opts.password = g_password;
    }
    MQTTClient_setCallbacks(client, NULL, connlost, msgArrved, delivered);
    if ((rc = MQTTClient_connect(client, &conn_opts)) != MQTTCLIENT_SUCCESS) {
        printf("[MQTT ERROR] Failed to connect, return code %d (2=bad auth, 4=bad user/pwd, 5=not auth)\n", rc);
        return -1;
    }
    printf("connect success\r\n");
    return rc;
}

int mqtt_task(void)
{
    MQTT_msg *report_msg = osal_kmalloc(sizeof(MQTT_msg), 0);
    int ret = 0;
    uint32_t resize = sizeof(MQTT_msg);
    wifi_connect(CONFIG_WIFI_SSID, CONFIG_WIFI_PWD);
    // 等待网络稳定
    osal_msleep(3000);
    printf("[MQTT] WiFi connected, try MQTT now...\r\n");
    ret = mqtt_connect();
    if (ret != 0) {
        printf("connect failed, result %d\n", ret);
    } else {
        printf("[MQTT] MQTT connect success\r\n");
    }
    /* SLE Server 独立启动，不受 MQTT 连接影响 */
    printf("[SLE Server] Starting SLE Server...\r\n");
    sle_server_init();
    osal_msleep(1000);
    // 使用combine_strings拼接topic（与官方一致）
    // 订阅命令下发topic（设备命令）
    char *cmd_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/commands/#");
    ret = mqtt_subscribe(cmd_topic);
    if (ret < 0) {
        printf("subscribe cmd_topic error, result %d\n", ret);
    } else {
        printf("[MQTT] Subscribed cmd_topic: %s\r\n", cmd_topic);
    }
    // 订阅属性设置topic（手机端"属性设置"会下发到这里）
    char *props_set_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/properties/set/#");
    ret = mqtt_subscribe(props_set_topic);
    if (ret < 0) {
        printf("subscribe props_set_topic error, result %d\n", ret);
    } else {
        printf("[MQTT] Subscribed props_set_topic: %s\r\n", props_set_topic);
    }
    // 订阅设备影子更新topic（手机修改影子时，平台会下发到这里）
    char *shadow_update_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/shadow/update/accepted");
    ret = mqtt_subscribe(shadow_update_topic);
    if (ret < 0) {
        printf("subscribe shadow_update_topic error, result %d\n", ret);
    } else {
        printf("[MQTT] Subscribed shadow_update_topic: %s\r\n", shadow_update_topic);
    }
    // 订阅设备影子get响应topic（查询影子时的响应）
    char *shadow_get_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/shadow/get/response/#");
    ret = mqtt_subscribe(shadow_get_topic);
    if (ret < 0) {
        printf("subscribe shadow_get_topic error, result %d\n", ret);
    } else {
        printf("[MQTT] Subscribed shadow_get_topic: %s\r\n", shadow_get_topic);
    }
    char *report_topic = combine_strings(3, "$oc/devices/", g_username, "/sys/properties/report");
    printf("mqtt_task: report_topic = %s\r\n", report_topic);

    /* 启动时查询一次影子，获取手机之前设置的期望属性 */
    char request_id[32];
    sprintf(request_id, "%d", osal_get_jiffies());
    char *shadow_get_request_topic =
        combine_strings(5, "$oc/devices/", g_username, "/sys/shadow/get/request_id=", request_id);
    MQTTClient_message shadow_req_msg = MQTTClient_message_initializer;
    shadow_req_msg.payload = (void *)"";
    shadow_req_msg.payloadlen = 0;
    shadow_req_msg.qos = QOS;
    shadow_req_msg.retained = 0;
    MQTTClient_deliveryToken token;
    ret = MQTTClient_publishMessage(client, shadow_get_request_topic, &shadow_req_msg, &token);
    if (ret == MQTTCLIENT_SUCCESS) {
        printf("[MQTT] Initial shadow query sent: %s\r\n", shadow_get_request_topic);
    } else {
        printf("[MQTT] Initial shadow query failed: %d\r\n", ret);
    }

    printf("mqtt_task: entering main loop\r\n");

    int shadow_query_count = 0;
    while (1) {
        /* 每30秒主动查询一次影子，检测手机是否修改了属性 */
        shadow_query_count++;
        if (shadow_query_count >= 30) {
            shadow_query_count = 0;
            char req_id[32];
            sprintf(req_id, "%d", osal_get_jiffies());
            char *shadow_get_req_topic =
                combine_strings(5, "$oc/devices/", g_username, "/sys/shadow/get/request_id=", req_id);
            MQTTClient_message shadow_req = MQTTClient_message_initializer;
            shadow_req.payload = (void *)"";
            shadow_req.payloadlen = 0;
            shadow_req.qos = QOS;
            shadow_req.retained = 0;
            MQTTClient_deliveryToken tok;
            int shadow_ret = MQTTClient_publishMessage(client, shadow_get_req_topic, &shadow_req, &tok);
            if (shadow_ret == MQTTCLIENT_SUCCESS) {
                printf("[MQTT] Periodic shadow query sent\r\n");
            } else {
                printf("[MQTT] Periodic shadow query failed: %d\r\n", shadow_ret);
            }
        }

        ret = osal_msg_queue_read_copy(g_msg_queue, report_msg, &resize, OSAL_WAIT_FOREVER);
        if (ret != 0) {
            printf("queue_read ret = %#x, retrying...\r\n", ret);
            osal_msleep(1000);
            continue;
        }
        if (report_msg != NULL) {
            printf(
                "report_msg->msg_type = %d, temp = %s, humi = %s, CO2 = %s, TVOC = %s, SG90 = %s, motion = %s, fan = "
                "%s\r\n",
                report_msg->msg_type, report_msg->temp, report_msg->humi, report_msg->CO2, report_msg->TVOC,
                report_msg->SG90, report_msg->motion, report_msg->fan);
            switch (report_msg->msg_type) {
                case EN_MSG_PARS: {
                    /* 解析并执行华为云下发的命令 */
                    mqtt_cmd_t cmd = parse_mqtt_command(report_msg->receive_payload);
                    bool cmd_executed = false;
                    switch (cmd.cmd_type) {
                        case CMD_FAN_ON:
                            printf("[MQTT CMD] Executing: FAN ON\n");
                            fan_on();
                            update_reported_state(-1, 1); /* 更新本地状态记录 */
                            cmd_executed = true;
                            break;
                        case CMD_FAN_OFF:
                            printf("[MQTT CMD] Executing: FAN OFF\n");
                            fan_off();
                            update_reported_state(-1, 0); /* 更新本地状态记录 */
                            cmd_executed = true;
                            break;
                        case CMD_SERVO_0:
                            printf("[MQTT CMD] Executing: SERVO -> 0\n");
                            sg90_set_angle(0);
                            set_servo_angle_global(0);    /* 同步全局状态，防止定时上报覆盖 */
                            update_reported_state(0, -1); /* 更新本地状态记录 */
                            cmd_executed = true;
                            break;
                        case CMD_SERVO_90:
                            printf("[MQTT CMD] Executing: SERVO -> %d\n", cmd.servo_angle);
                            sg90_set_angle((uint8_t)cmd.servo_angle);
                            set_servo_angle_global(cmd.servo_angle);    /* 同步全局状态 */
                            update_reported_state(cmd.servo_angle, -1); /* 更新本地状态记录 */
                            cmd_executed = true;
                            break;
                        case CMD_NONE:
                        default:
                            /* 非控制命令，交给原parse_json处理 */
                            {
                                char *beep_status = parse_json(report_msg->receive_payload);
                                unused(beep_status);
                            }
                            break;
                    }
                    /* 命令执行后不再上报风扇/舵机状态（用户要求） */
                    if (cmd_executed) {
                        printf("[MQTT CMD] Command executed successfully\n");
                    }
                    /* 释放msgArrved中分配的payload内存 */
                    if (report_msg->receive_payload != NULL) {
                        osal_kfree(report_msg->receive_payload);
                        report_msg->receive_payload = NULL;
                    }
                    break;
                }
                case EN_MSG_REPORT:
                    mqtt_publish(report_topic, report_msg);
                    break;
                default:
                    break;
            }
        }
        osal_msleep(1000);
    }
    return ret;
}

void mqtt_init_queue(void)
{
    uint32_t ret = osal_msg_queue_create("mqtt_q", MSG_QUEUE_SIZE, &g_msg_queue, 0, MSG_MAX_LEN);
    if (ret != OSAL_SUCCESS) {
        printf("create queue failure!, error:%x\n", ret);
        return;
    }
    printf("create the queue success! queue_id = %d\n", g_msg_queue);
}

int mqtt_send_sensor_data(float temp, float humi, int co2, int tvoc, int motion_status)
{
    MQTT_msg *mqtt_msg = osal_kmalloc(sizeof(MQTT_msg), 0);
    if (mqtt_msg == NULL) {
        printf("mqtt_send_sensor_data: memory allocation failed\r\n");
        return -1;
    }
    memset(mqtt_msg, 0, sizeof(MQTT_msg));
    mqtt_msg->msg_type = EN_MSG_REPORT;
    sprintf(mqtt_msg->temp, "%.2f", temp);
    sprintf(mqtt_msg->humi, "%.2f", humi);
    sprintf(mqtt_msg->CO2, "%d", co2);
    sprintf(mqtt_msg->TVOC, "%d", tvoc);
    sprintf(mqtt_msg->motion, "%d", motion_status);

    printf("mqtt_send: temp=%s, humi=%s, CO2=%s, TVOC=%s, motion=%s\r\n", mqtt_msg->temp, mqtt_msg->humi, mqtt_msg->CO2,
           mqtt_msg->TVOC, mqtt_msg->motion);

    uint32_t ret = osal_msg_queue_write_copy(g_msg_queue, mqtt_msg, sizeof(MQTT_msg), OSAL_WAIT_FOREVER);
    if (ret != 0) {
        printf("mqtt_send_sensor_data: queue write failed, ret = %#x\r\n", ret);
        osal_kfree(mqtt_msg);
        return -1;
    }
    osal_kfree(mqtt_msg);
    return 0;
}
