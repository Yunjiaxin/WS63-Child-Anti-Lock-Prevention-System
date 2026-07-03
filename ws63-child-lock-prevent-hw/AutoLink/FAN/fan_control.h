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

#ifndef FAN_CONTROL_H
#define FAN_CONTROL_H

/**
 * @brief 初始化风扇GPIO（GPIO13，高电平触发转动）
 * @note  风扇接GPIO13（GPIO0-11被QSPI Flash占用，不能用）
 *        输出HIGH=风扇开，LOW=风扇关
 *        初始化时默认关闭风扇（输出LOW）
 *        通过GPIO14按钮控制开关（见button_servo.c）
 */
void fan_init(void);

/**
 * @brief 打开风扇（GPIO13输出HIGH）
 */
void fan_on(void);

/**
 * @brief 关闭风扇（GPIO13输出LOW）
 */
void fan_off(void);

/**
 * @brief 切换风扇状态
 */
void fan_toggle(void);

/**
 * @brief 获取当前风扇状态
 * @return 1: 风扇开启  0: 风扇关闭
 */
int fan_get_status(void);

#endif /* FAN_CONTROL_H */