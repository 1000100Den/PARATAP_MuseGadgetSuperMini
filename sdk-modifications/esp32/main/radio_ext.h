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

// PARATAP radio extension commands (CONFIG_PARATAP_RADIO_EXT): radio.wifi_scan,
// radio.rssi and radio.ble_presence. Built-in antenna only; no external
// sensors. They run one at a time on their own task, like ble_commands, and
// reply through noise_ctrl_send_command_result().

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#ifdef __cplusplus
extern "C" {
#endif

// Start the RSSI sampler. Call once, after wifi_mgr_init().
void radio_ext_init(void);

// Add the commands to link.register's commands_v2 object.
void radio_ext_register(cJSON *commands);

// Whether `command` is one of these.
bool radio_ext_handles(const char *command);

// on_ws_command() for these: queues the command and returns {"_async": true},
// or an error result.
cJSON *radio_ext_handle(const char *command, const cJSON *params,
                        const char *request_id, uint64_t session_generation);

// Whether the BLE presence aggregation scan is running. ble.scan refuses
// while it is: NimBLE allows one discovery procedure at a time.
bool radio_ext_ble_presence_running(void);

#ifdef __cplusplus
}
#endif
