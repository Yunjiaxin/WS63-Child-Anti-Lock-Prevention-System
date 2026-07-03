/*
 * Copyright (c) HiSilicon (Shanghai) Technologies Co., Ltd. 2023-2023. All rights reserved.
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef BUTTON_SERVO_H
#define BUTTON_SERVO_H

/**
 * @brief 初始化两个按钮（GPIO10控制舵机，GPIO14控制短信发送，下降沿触发）
 * @note  初始化后，每次按下按钮会设置内部按下标志，通过查询函数获取
 */
void button_servo_init(void);

/**
 * @brief 查询GPIO10按钮（控制舵机）是否被按下
 * @return 1: 已按下  0: 未按下
 */
int button_servo_pressed(void);

/**
 * @brief 查询GPIO14按钮（控制短信发送）是否被按下
 * @return 1: 已按下  0: 未按下
 */
int button_sms_pressed(void);

#endif /* BUTTON_SERVO_H */
