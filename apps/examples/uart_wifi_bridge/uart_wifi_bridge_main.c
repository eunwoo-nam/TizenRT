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
#include <stdlib.h>
#include <string.h>

#include "bridge_role.h"

static void __print_usage(const char *program)
{
	printf("Usage:\n");
	printf("  %s server | station [--board-id ID]\n", program);
	printf("  %s show\n", program);
	printf("  Server:   %s wifi <ssid> <password>\n", program);
	printf("  Station:  %s wifi ssid <ssid> <password>\n", program);
	printf("  Station:  %s wifi server-mac <mac> <password>\n", program);
}

static int __parse_mac(const char *text, uint8_t *mac)
{
	unsigned int value[6];
	int index;

	if (strlen(text) != 17 || sscanf(text, "%2x:%2x:%2x:%2x:%2x:%2x", &value[0], &value[1], &value[2],
		&value[3], &value[4], &value[5]) != 6) {
		return -1;
	}
	for (index = 0; index < 6; index++) {
		mac[index] = (uint8_t)value[index];
	}
	return 0;
}

static int __run_server_command(int argc, char *argv[])
{
	if (strcmp(argv[1], "server") == 0 && argc == 2) {
		return bridge_server_run();
	}
	if (strcmp(argv[1], "show") == 0 && argc == 2) {
		bridge_server_print_status();
		return 0;
	}
	if (strcmp(argv[1], "wifi") == 0 && argc == 4) {
		return bridge_server_request_wifi(argv[2], argv[3]);
	}
	__print_usage(argv[0]);
	return -1;
}

static int __run_station_command(int argc, char *argv[])
{
	unsigned long board_id = 0;
	int index;

	if (strcmp(argv[1], "station") == 0) {
		for (index = 2; index < argc; index++) {
			if (strcmp(argv[index], "--board-id") == 0 && index + 1 < argc) {
				board_id = strtoul(argv[++index], NULL, 0);
			} else {
				__print_usage(argv[0]);
				return -1;
			}
		}
		if (board_id > 0xffffffffUL) {
			return -1;
		}
		return bridge_station_run((uint32_t)board_id);
	}
	if (strcmp(argv[1], "show") == 0 && argc == 2) {
		bridge_station_print_status();
		return 0;
	}
	if (strcmp(argv[1], "wifi") == 0 && argc == 5 && strcmp(argv[2], "ssid") == 0) {
		return bridge_station_set_wifi(argv[3], argv[4], NULL);
	}
	if (strcmp(argv[1], "wifi") == 0 && argc == 5 && strcmp(argv[2], "server-mac") == 0) {
		uint8_t mac[6];

		if (__parse_mac(argv[3], mac) < 0) {
			return -1;
		}
		return bridge_station_set_wifi("", argv[4], mac);
	}
	__print_usage(argv[0]);
	return -1;
}

#ifdef CONFIG_BUILD_KERNEL
int main(int argc, char *argv[])
#else
int uart_wifi_bridge_main(int argc, char *argv[])
#endif
{
	if (argc < 2) {
#ifdef CONFIG_EXAMPLES_UART_WIFI_BRIDGE_ROLE_SERVER
		return bridge_server_run();
#else
		return bridge_station_run(0);
#endif
	}
#ifdef CONFIG_EXAMPLES_UART_WIFI_BRIDGE_ROLE_SERVER
	return __run_server_command(argc, argv);
#else
	return __run_station_command(argc, argv);
#endif
}
