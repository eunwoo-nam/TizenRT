/****************************************************************************
 *
 * Copyright 2026 Samsung Electronics All Rights Reserved.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 * http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 *
 ****************************************************************************/

#ifndef __APPS_EXAMPLES_UART_WIFI_BRIDGE_ROLE_H
#define __APPS_EXAMPLES_UART_WIFI_BRIDGE_ROLE_H

#include <stdint.h>

int bridge_server_run(void);
void bridge_server_init(void);
int bridge_server_update_wifi(const char *ssid, const char *password);
int bridge_server_request_wifi(const char *ssid, const char *password);
void bridge_server_print_status(void);
int bridge_station_run(uint32_t board_id);
void bridge_station_init(void);
int bridge_station_set_wifi(const char *ssid, const char *password, const uint8_t *server_mac);
void bridge_station_print_status(void);

#endif
