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

#ifndef __APPS_EXAMPLES_UART_WIFI_BRIDGE_CONFIG_H
#define __APPS_EXAMPLES_UART_WIFI_BRIDGE_CONFIG_H

#include <stdint.h>

#define BRIDGE_SSID_MAX_LENGTH 32
#define BRIDGE_PASSWORD_MAX_LENGTH 64
#define BRIDGE_CONFIG_FLAG_SERVER_MAC 0x01

struct bridge_config {
	uint32_t magic;
	uint16_t version;
	uint16_t size;
	uint32_t crc;
	char ssid[BRIDGE_SSID_MAX_LENGTH + 1];
	char password[BRIDGE_PASSWORD_MAX_LENGTH + 1];
	uint32_t reserved_baud;
	uint16_t channel;
	uint8_t flags;
	uint8_t server_mac[6];
	uint8_t reserved[3];
};

void bridge_config_set_defaults(struct bridge_config *config);
int bridge_config_load(const char *path, struct bridge_config *config);
int bridge_config_save(const char *path, const struct bridge_config *config);
void bridge_config_remove(const char *path);

#endif
