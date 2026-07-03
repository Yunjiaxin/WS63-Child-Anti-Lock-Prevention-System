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

#ifndef SG90_SERVO_H
#define SG90_SERVO_H

#include <stdint.h>

/**
 * @brief 初始化舵机PWM
 */
void sg90_servo_init(void);

/**
 * @brief 控制舵机转到指定角度
 * @param angle 目标角度 (0~180)
 */
void sg90_set_angle(uint8_t angle);

#endif /* SG90_SERVO_H */
