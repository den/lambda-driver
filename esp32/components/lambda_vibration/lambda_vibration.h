/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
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

#pragma once

#ifdef __cplusplus
extern "C" {
#endif

/* Initializes the ESP-Mosaico vibration motor (GPIO8, active-high), starts
 * its timer/shutdown safety, and registers the standard "vibration"
 * capability when CONFIG_CAPABILITIES_REGISTRY is enabled. Off unless
 * CONFIG_LAMBDA_VIBRATION_ENABLE is enabled. */
void lambda_vibration_init(void);

/* Nonblocking buzz for ms (clamped to 1..1000); <= 0 turns the motor off
 * immediately. A new request replaces a running one. pct is accepted for
 * the board buzz signature and ignored: this simple motor is on or off. */
void lambda_vibration_buzz(int ms, int pct);

#ifdef __cplusplus
}
#endif
