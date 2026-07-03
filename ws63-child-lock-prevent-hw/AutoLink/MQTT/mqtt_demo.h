#ifndef MQTT_DEMO_H
#define MQTT_DEMO_H

typedef enum {
    EN_MSG_PARS = 1,
    EN_MSG_REPORT = 2,
} en_msg_type_t;

typedef struct {
    int msg_type;
    char temp[10];
    char humi[10];
    char CO2[10];
    char TVOC[10];
    char SG90[10];
    char motion[10];
    char fan[10];
    char *receive_payload;
} MQTT_msg;

#define MQTT_STA_TASK_PRIO 24
#define MQTT_STA_TASK_STACK_SIZE 0x1000

void mqtt_init_queue(void);
int mqtt_task(void);
int mqtt_send_sensor_data(float temp, float humi, int co2, int tvoc, int motion_status);

#endif
