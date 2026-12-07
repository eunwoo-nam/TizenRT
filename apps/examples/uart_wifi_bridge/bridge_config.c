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

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "bridge_config.h"
#include "bridge_protocol.h"

#define BRIDGE_CONFIG_MAGIC 0x55574243
#define BRIDGE_CONFIG_VERSION 1

void bridge_config_set_defaults(struct bridge_config *config)
{
	memset(config, 0, sizeof(*config));
	config->magic = BRIDGE_CONFIG_MAGIC;
	config->version = BRIDGE_CONFIG_VERSION;
	config->size = sizeof(*config);
	snprintf(config->ssid, sizeof(config->ssid), "%s", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_SSID);
	snprintf(config->password, sizeof(config->password), "%s", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_PASSWORD);
	config->channel = CONFIG_EXAMPLES_UART_WIFI_BRIDGE_CHANNEL;
}

static int __config_is_valid(struct bridge_config *config)
{
	uint32_t expected_crc;

	if (config->magic != BRIDGE_CONFIG_MAGIC || config->version != BRIDGE_CONFIG_VERSION ||
		config->size != sizeof(*config)) {
		return 0;
	}
	if (memchr(config->ssid, '\0', sizeof(config->ssid)) == NULL ||
		memchr(config->password, '\0', sizeof(config->password)) == NULL) {
		return 0;
	}
	expected_crc = config->crc;
	config->crc = 0;
	if (bridge_frame_crc16((const uint8_t *)config, sizeof(*config)) != expected_crc) {
		return 0;
	}
	config->crc = expected_crc;
	return 1;
}

int bridge_config_load(const char *path, struct bridge_config *config)
{
	FILE *file;
	size_t count;

	bridge_config_set_defaults(config);
	file = fopen(path, "rb");
	if (file == NULL) {
		return -1;
	}
	count = fread(config, 1, sizeof(*config), file);
	fclose(file);
	if (count != sizeof(*config) || !__config_is_valid(config)) {
		bridge_config_set_defaults(config);
		return -1;
	}
	config->reserved_baud = 0;
	return 0;
}

int bridge_config_save(const char *path, const struct bridge_config *config)
{
	struct bridge_config stored;
	char temporary[128];
	FILE *file;
	size_t count;
	int close_result;
	int ret = -1;

	if (strlen(path) + 5 > sizeof(temporary)) {
		return -1;
	}
	memcpy(&stored, config, sizeof(stored));
	stored.magic = BRIDGE_CONFIG_MAGIC;
	stored.version = BRIDGE_CONFIG_VERSION;
	stored.size = sizeof(stored);
	stored.reserved_baud = 0;
	stored.crc = 0;
	stored.crc = bridge_frame_crc16((const uint8_t *)&stored, sizeof(stored));
	snprintf(temporary, sizeof(temporary), "%s.tmp", path);
	file = fopen(temporary, "wb");
	if (file == NULL) {
		return -1;
	}
	count = fwrite(&stored, 1, sizeof(stored), file);
	close_result = fclose(file);
	if (count == sizeof(stored) && close_result == 0) {
		/* SmartFS does not replace an existing destination with rename(). */
		unlink(path);
		ret = rename(temporary, path);
	}
	if (ret < 0) {
		unlink(temporary);
	}
	return ret;
}

void bridge_config_remove(const char *path)
{
	unlink(path);
}
