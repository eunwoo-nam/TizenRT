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

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <wifi_manager/wifi_manager.h>

#include "bridge_config.h"
#include "bridge_io.h"
#include "bridge_protocol.h"
#include "bridge_role.h"
#include "bridge_wifi.h"

#define BRIDGE_STATION_CONFIG_PATH "/mnt/uwb_station.cfg"
#define BRIDGE_STATION_PENDING_PATH "/mnt/uwb_station.pending"
#define BRIDGE_STATION_DEFAULT_BAUD 115200

struct station_session {
	int uart_fd;
	int socket_fd;
	uint32_t board_id;
	uint32_t sequence;
};

static struct bridge_config g_station_config;
static struct bridge_config g_pending_config;
static int g_pending_valid;
static uint32_t g_pending_id;
static int g_station_socket_fd = -1;
static uint32_t g_station_board_id = 1;
static uint32_t g_station_baud = BRIDGE_STATION_DEFAULT_BAUD;
static int g_station_config_loaded;

void bridge_station_init(void)
{
	if (g_station_config_loaded) {
		return;
	}
	bridge_config_load(BRIDGE_STATION_CONFIG_PATH, &g_station_config);
	bridge_config_remove(BRIDGE_STATION_PENDING_PATH);
	g_pending_valid = 0;
	g_station_config_loaded = 1;
}

static int __send_station_frame(struct station_session *session, uint8_t type, const uint8_t *payload, uint16_t length)
{
	uint8_t encoded[BRIDGE_FRAME_MAX_SIZE];
	int encoded_size;

	encoded_size = bridge_frame_encode(type, session->board_id, session->sequence++, payload, length,
		encoded, sizeof(encoded));
	if (encoded_size < 0) {
		return -1;
	}
	return bridge_send_all(session->socket_fd, encoded, encoded_size);
}

static int __handle_baud_set(struct station_session *session, const struct bridge_frame *frame)
{
	uint8_t response[5];
	uint32_t baud;
	int status = 0;

	if (frame->length != 4) {
		return 0;
	}
	baud = bridge_payload_read_u32(frame->payload);
	if (baud > INT32_MAX || bridge_set_uart_baud(session->uart_fd, (int)baud) < 0) {
		status = -1;
	} else {
		g_station_baud = baud;
	}
	bridge_payload_write_u32(baud, response);
	response[4] = (uint8_t)(status == 0 ? 0 : 1);
	printf("[UWB] UART baud=%u status=%s\n", (unsigned int)baud, status == 0 ? "applied" : "failed");
	return __send_station_frame(session, BRIDGE_FRAME_TYPE_BAUD_ACK, response, sizeof(response));
}

static int __handle_wifi_prepare(struct station_session *session, const struct bridge_frame *frame)
{
	uint8_t response[5];
	uint8_t status = 0;
	char ssid[BRIDGE_SSID_MAX_LENGTH + 1];
	char password[BRIDGE_PASSWORD_MAX_LENGTH + 1];

	if (frame->length < 5 || bridge_wifi_payload_decode(frame->payload + 4, frame->length - 4,
		ssid, sizeof(ssid), password, sizeof(password)) < 0) {
		return 0;
	}
	bridge_payload_write_u32(bridge_payload_read_u32(frame->payload), response);
	memcpy(&g_pending_config, &g_station_config, sizeof(g_pending_config));
	snprintf(g_pending_config.ssid, sizeof(g_pending_config.ssid), "%s", ssid);
	snprintf(g_pending_config.password, sizeof(g_pending_config.password), "%s", password);
	if (bridge_config_save(BRIDGE_STATION_PENDING_PATH, &g_pending_config) < 0) {
		status = 1;
	} else {
		g_pending_id = bridge_payload_read_u32(frame->payload);
		g_pending_valid = 1;
	}
	response[4] = status;
	return __send_station_frame(session, BRIDGE_FRAME_TYPE_WIFI_READY, response, sizeof(response));
}

static int __handle_socket_frame(const struct bridge_frame *frame, void *arg)
{
	struct station_session *session = (struct station_session *)arg;

	if (frame->board_id != session->board_id) {
		return 0;
	}
	switch (frame->type) {
	case BRIDGE_FRAME_TYPE_DATA:
		return bridge_write_all(session->uart_fd, frame->payload, frame->length);
	case BRIDGE_FRAME_TYPE_BAUD_SET:
		return __handle_baud_set(session, frame);
	case BRIDGE_FRAME_TYPE_WIFI_PREPARE:
		return __handle_wifi_prepare(session, frame);
	case BRIDGE_FRAME_TYPE_WIFI_ABORT:
		if (frame->length == 4 && bridge_payload_read_u32(frame->payload) == g_pending_id) {
			g_pending_valid = 0;
			bridge_config_remove(BRIDGE_STATION_PENDING_PATH);
		}
		return 0;
	default:
		return 0;
	}
}

static int __connect_server(void)
{
	struct sockaddr_in address;
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0) {
		printf("[UWB] socket failed: %d\n", errno);
		return -1;
	}
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = htons(CONFIG_EXAMPLES_UART_WIFI_BRIDGE_PORT);
	address.sin_addr.s_addr = inet_addr(CONFIG_EXAMPLES_UART_WIFI_BRIDGE_SERVER_IP);
	if (connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
		printf("[UWB] TCP connect failed: %d\n", errno);
		close(fd);
		return -1;
	}
	printf("[UWB] TCP connected to %s:%d\n", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_SERVER_IP,
		CONFIG_EXAMPLES_UART_WIFI_BRIDGE_PORT);
	return fd;
}

static int __run_session(struct station_session *session)
{
	struct bridge_parser parser;
	struct pollfd fds[2];
	uint8_t input[BRIDGE_FRAME_MAX_PAYLOAD];
	uint8_t info[BRIDGE_STATION_INFO_SIZE];
	ssize_t received;
	int ret;

	bridge_parser_init(&parser);
	if (bridge_wifi_get_mac(info) < 0) {
		printf("[UWB] Failed to read wlan0 MAC address\n");
		return -1;
	}
	bridge_payload_write_u32(g_station_baud, info + BRIDGE_MAC_ADDRESS_SIZE);
	if (__send_station_frame(session, BRIDGE_FRAME_TYPE_HELLO, info, sizeof(info)) < 0) {
		return -1;
	}
	printf("[UWB] Station registered: board_id=%u baud=%u\n",
		(unsigned int)session->board_id, (unsigned int)g_station_baud);

	fds[0].fd = session->uart_fd;
	fds[0].events = POLLIN;
	fds[1].fd = session->socket_fd;
	fds[1].events = POLLIN;
	for (;;) {
		ret = poll(fds, 2, 5000);
		if (ret < 0) {
			if (errno == EINTR) {
				continue;
			}
			return -1;
		}
		if (ret == 0) {
			if (__send_station_frame(session, BRIDGE_FRAME_TYPE_PING, NULL, 0) < 0) {
				return -1;
			}
			continue;
		}
		if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0 ||
			(fds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
			return -1;
		}
		if ((fds[0].revents & POLLIN) != 0) {
			received = read(session->uart_fd, input, sizeof(input));
			if (received < 0) {
				if (errno == EINTR || errno == EAGAIN) {
					continue;
				}
				return -1;
			}
			if (received > 0 && __send_station_frame(session, BRIDGE_FRAME_TYPE_DATA, input, received) < 0) {
				return -1;
			}
		}
		if ((fds[1].revents & POLLIN) != 0) {
			received = recv(session->socket_fd, input, sizeof(input), 0);
			if (received <= 0) {
				return -1;
			}
			if (bridge_parser_feed(&parser, input, received, __handle_socket_frame, session) < 0) {
				return -1;
			}
		}
	}
}

static void __commit_pending_config(void)
{
	if (!g_pending_valid) {
		return;
	}
	memcpy(&g_station_config, &g_pending_config, sizeof(g_station_config));
	if (bridge_config_save(BRIDGE_STATION_CONFIG_PATH, &g_station_config) < 0) {
		printf("[UWB] Failed to save pending Wi-Fi configuration\n");
	}
	g_pending_valid = 0;
	bridge_config_remove(BRIDGE_STATION_PENDING_PATH);
}

int bridge_station_run(uint32_t board_id)
{
	struct station_session session;
	int ret = -1;

	bridge_station_init();
	if (board_id != 0) {
		g_station_board_id = board_id;
	}
	if (bridge_wifi_start_sta() < 0) {
		return -1;
	}
	session.uart_fd = bridge_open_uart(CONFIG_EXAMPLES_UART_WIFI_BRIDGE_UART_PATH,
		(int)g_station_baud);
	if (session.uart_fd < 0) {
		printf("[UWB] Failed to open %s: %d\n", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_UART_PATH, errno);
		return -1;
	}
	session.board_id = g_station_board_id;
	session.sequence = 0;

	for (;;) {
		__commit_pending_config();
		if (bridge_set_uart_baud(session.uart_fd, (int)g_station_baud) < 0) {
			printf("[UWB] Failed to apply UART baud=%u\n", (unsigned int)g_station_baud);
			sleep(1);
			continue;
		}
		if ((g_station_config.flags & BRIDGE_CONFIG_FLAG_SERVER_MAC) != 0) {
			if (bridge_wifi_resolve_server_mac(g_station_config.server_mac, g_station_config.ssid,
				sizeof(g_station_config.ssid)) < 0) {
				printf("[UWB] Target server MAC was not found\n");
				sleep(2);
				continue;
			}
		}
		if (bridge_wifi_connect_ap(g_station_config.ssid, g_station_config.password) < 0 ||
			bridge_wifi_wait_connected(30000) < 0) {
			sleep(1);
			continue;
		}
		printf("[UWB] Wi-Fi connected: SSID=%s baud=%u\n",
			g_station_config.ssid, (unsigned int)g_station_baud);
		session.socket_fd = __connect_server();
		if (session.socket_fd < 0) {
			sleep(1);
			continue;
		}
		g_station_socket_fd = session.socket_fd;
		ret = __run_session(&session);
		close(session.socket_fd);
		g_station_socket_fd = -1;
		sleep(1);
	}

	close(session.uart_fd);
	return ret;
}

int bridge_station_set_wifi(const char *ssid, const char *password, const uint8_t *server_mac)
{
	uint8_t encoded[BRIDGE_SSID_MAX_LENGTH + BRIDGE_PASSWORD_MAX_LENGTH + 2];

	bridge_station_init();
	if (server_mac == NULL) {
		if (bridge_wifi_payload_encode(ssid, password, encoded, sizeof(encoded)) < 0) {
			return -1;
		}
	} else if (strlen(password) < 8 || strlen(password) > BRIDGE_PASSWORD_MAX_LENGTH) {
		return -1;
	}
	snprintf(g_station_config.ssid, sizeof(g_station_config.ssid), "%s", ssid);
	snprintf(g_station_config.password, sizeof(g_station_config.password), "%s", password);
	if (server_mac != NULL) {
		memcpy(g_station_config.server_mac, server_mac, sizeof(g_station_config.server_mac));
		g_station_config.flags |= BRIDGE_CONFIG_FLAG_SERVER_MAC;
	} else {
		g_station_config.flags &= ~BRIDGE_CONFIG_FLAG_SERVER_MAC;
	}
	if (bridge_config_save(BRIDGE_STATION_CONFIG_PATH, &g_station_config) < 0) {
		return -1;
	}
	g_pending_valid = 0;
	bridge_config_remove(BRIDGE_STATION_PENDING_PATH);
	wifi_manager_disconnect_ap();
	return 0;
}

void bridge_station_print_status(void)
{
	uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE];

	bridge_station_init();
	printf("Station: board_id=%u SSID=%s baud=%u\n", (unsigned int)g_station_board_id,
		g_station_config.ssid, (unsigned int)g_station_baud);
	if ((g_station_config.flags & BRIDGE_CONFIG_FLAG_SERVER_MAC) != 0) {
		printf("Target server: %02x:%02x:%02x:%02x:%02x:%02x\n",
			g_station_config.server_mac[0], g_station_config.server_mac[1], g_station_config.server_mac[2],
			g_station_config.server_mac[3], g_station_config.server_mac[4], g_station_config.server_mac[5]);
	}
	if (bridge_wifi_get_mac(mac) == 0) {
		printf("Station MAC: %02x:%02x:%02x:%02x:%02x:%02x\n",
			mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
	}
}
