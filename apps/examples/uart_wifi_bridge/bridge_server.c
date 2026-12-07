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

#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>

#include "bridge_config.h"
#include "bridge_io.h"
#include "bridge_protocol.h"
#include "bridge_role.h"
#include "bridge_wifi.h"

#define BRIDGE_MAX_CLIENTS 3
#define BRIDGE_WORKER_STACK_SIZE 8192
#define BRIDGE_SERVER_CONFIG_PATH "/mnt/uwb_server.cfg"

struct bridge_client {
	int fd;
	uint32_t board_id;
	uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE];
	uint32_t baud;
	int active;
	int registered;
	pthread_mutex_t send_mutex;
};

static struct bridge_client g_clients[BRIDGE_MAX_CLIENTS];
static pthread_mutex_t g_clients_mutex;
static pthread_mutex_t g_usb_mutex;
static int g_usb_fd = -1;
static struct bridge_config g_server_config;
static uint8_t g_server_mac[BRIDGE_MAC_ADDRESS_SIZE];
static struct {
	struct bridge_config config;
	uint32_t id;
	int active;
	int remaining;
	int failed;
	time_t deadline;
} g_wifi_update;
static struct {
	int wifi_pending;
	char ssid[BRIDGE_SSID_MAX_LENGTH + 1];
	char password[BRIDGE_PASSWORD_MAX_LENGTH + 1];
} g_server_request;

static int __create_worker(pthread_t *thread, void *(*entry)(void *), void *arg)
{
	pthread_attr_t attr;
	int ret;

	pthread_attr_init(&attr);
	pthread_attr_setstacksize(&attr, BRIDGE_WORKER_STACK_SIZE);
	ret = pthread_create(thread, &attr, entry, arg);
	pthread_attr_destroy(&attr);
	return ret;
}

static int __send_usb_frame(uint8_t type, uint32_t board_id, uint32_t sequence, const uint8_t *payload, uint16_t length)
{
	uint8_t encoded[BRIDGE_FRAME_MAX_SIZE];
	int encoded_size;
	int ret;

	if (g_usb_fd < 0) {
		return 0;
	}
	encoded_size = bridge_frame_encode(type, board_id, sequence, payload, length, encoded, sizeof(encoded));
	if (encoded_size < 0) {
		return -1;
	}
	pthread_mutex_lock(&g_usb_mutex);
	ret = bridge_write_all(g_usb_fd, encoded, encoded_size);
	pthread_mutex_unlock(&g_usb_mutex);
	return ret;
}

static int __send_client_frame(struct bridge_client *client, uint8_t type, uint32_t sequence, const uint8_t *payload, uint16_t length)
{
	uint8_t encoded[BRIDGE_FRAME_MAX_SIZE];
	int encoded_size;
	int ret;

	encoded_size = bridge_frame_encode(type, client->board_id, sequence, payload, length, encoded, sizeof(encoded));
	if (encoded_size < 0) {
		return -1;
	}
	pthread_mutex_lock(&client->send_mutex);
	ret = bridge_send_all(client->fd, encoded, encoded_size);
	pthread_mutex_unlock(&client->send_mutex);
	return ret;
}

static int __send_station_info(struct bridge_client *client)
{
	uint8_t info[BRIDGE_STATION_INFO_SIZE];

	memcpy(info, client->mac, BRIDGE_MAC_ADDRESS_SIZE);
	bridge_payload_write_u32(client->baud, info + BRIDGE_MAC_ADDRESS_SIZE);
	return __send_usb_frame(BRIDGE_FRAME_TYPE_INFO, client->board_id, 0, info, sizeof(info));
}

static int __send_server_info(void)
{
	uint8_t info[BRIDGE_MAC_ADDRESS_SIZE + 1 + BRIDGE_SSID_MAX_LENGTH];
	size_t ssid_length = strlen(g_server_config.ssid);

	memcpy(info, g_server_mac, BRIDGE_MAC_ADDRESS_SIZE);
	info[BRIDGE_MAC_ADDRESS_SIZE] = (uint8_t)ssid_length;
	memcpy(info + BRIDGE_MAC_ADDRESS_SIZE + 1, g_server_config.ssid, ssid_length);
	return __send_usb_frame(BRIDGE_FRAME_TYPE_SERVER_INFO, 0, 0, info, ssid_length + BRIDGE_MAC_ADDRESS_SIZE + 1);
}

static void __finish_wifi_update(int status)
{
	struct bridge_config config;
	struct bridge_config previous;
	uint32_t id;
	uint8_t response[5];
	int index;

	pthread_mutex_lock(&g_clients_mutex);
	if (!g_wifi_update.active) {
		pthread_mutex_unlock(&g_clients_mutex);
		return;
	}
	g_wifi_update.active = 0;
	memcpy(&config, &g_wifi_update.config, sizeof(config));
	id = g_wifi_update.id;
	pthread_mutex_unlock(&g_clients_mutex);

	bridge_payload_write_u32(id, response);
	if (status == 0) {
		memcpy(&previous, &g_server_config, sizeof(previous));
		memcpy(&g_server_config, &config, sizeof(g_server_config));
		if (bridge_config_save(BRIDGE_SERVER_CONFIG_PATH, &g_server_config) < 0 ||
			bridge_wifi_restart_softap(g_server_config.ssid, g_server_config.password, g_server_config.channel) < 0) {
			status = 1;
			memcpy(&g_server_config, &previous, sizeof(g_server_config));
			bridge_config_save(BRIDGE_SERVER_CONFIG_PATH, &g_server_config);
			bridge_wifi_restart_softap(g_server_config.ssid, g_server_config.password, g_server_config.channel);
		}
	}
	if (status != 0) {
		pthread_mutex_lock(&g_clients_mutex);
		for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
			if (g_clients[index].active && g_clients[index].registered) {
				__send_client_frame(&g_clients[index], BRIDGE_FRAME_TYPE_WIFI_ABORT, 0, response, 4);
			}
		}
		pthread_mutex_unlock(&g_clients_mutex);
	}
	response[4] = (uint8_t)(status == 0 ? 0 : 1);
	__send_usb_frame(BRIDGE_FRAME_TYPE_WIFI_STATUS, 0, id, response, sizeof(response));
	printf("[UWB] Wi-Fi update: SSID=%s status=%s\n", g_server_config.ssid, status == 0 ? "applied" : "failed");
}

int bridge_server_update_wifi(const char *ssid, const char *password)
{
	uint8_t payload[4 + BRIDGE_SSID_MAX_LENGTH + BRIDGE_PASSWORD_MAX_LENGTH + 2];
	int payload_size;
	int index;
	int finish = 0;

	bridge_server_init();
	payload_size = bridge_wifi_payload_encode(ssid, password, payload + 4, sizeof(payload) - 4);
	if (payload_size < 0) {
		return -1;
	}
	pthread_mutex_lock(&g_clients_mutex);
	if (g_wifi_update.active) {
		pthread_mutex_unlock(&g_clients_mutex);
		return -1;
	}
	g_wifi_update.id++;
	if (g_wifi_update.id == 0) {
		g_wifi_update.id = 1;
	}
	memcpy(&g_wifi_update.config, &g_server_config, sizeof(g_wifi_update.config));
	snprintf(g_wifi_update.config.ssid, sizeof(g_wifi_update.config.ssid), "%s", ssid);
	snprintf(g_wifi_update.config.password, sizeof(g_wifi_update.config.password), "%s", password);
	g_wifi_update.remaining = 0;
	g_wifi_update.failed = 0;
	g_wifi_update.active = 1;
	g_wifi_update.deadline = time(NULL) + 5;
	bridge_payload_write_u32(g_wifi_update.id, payload);
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		if (g_clients[index].active && g_clients[index].registered) {
			g_wifi_update.remaining++;
			if (__send_client_frame(&g_clients[index], BRIDGE_FRAME_TYPE_WIFI_PREPARE, g_wifi_update.id,
				payload, payload_size + 4) < 0) {
				g_wifi_update.failed = 1;
				g_wifi_update.remaining--;
			}
		}
	}
	if (g_wifi_update.remaining == 0 || g_wifi_update.failed) {
		finish = 1;
	}
	pthread_mutex_unlock(&g_clients_mutex);
	if (finish) {
		__finish_wifi_update(g_wifi_update.failed);
	}
	return 0;
}

static int __handle_client_frame(const struct bridge_frame *frame, void *arg)
{
	struct bridge_client *client = (struct bridge_client *)arg;
	int index;
	int finish = 0;

	if (frame->type == BRIDGE_FRAME_TYPE_WIFI_READY) {
		if (frame->length != 5) {
			return 0;
		}
		pthread_mutex_lock(&g_clients_mutex);
		if (g_wifi_update.active && bridge_payload_read_u32(frame->payload) == g_wifi_update.id) {
			if (frame->payload[4] != 0) {
				g_wifi_update.failed = 1;
			}
			if (g_wifi_update.remaining > 0) {
				g_wifi_update.remaining--;
			}
			if (g_wifi_update.failed || g_wifi_update.remaining == 0) {
				finish = 1;
			}
		}
		pthread_mutex_unlock(&g_clients_mutex);
		if (finish) {
			__finish_wifi_update(frame->payload[4] != 0);
		}
		return 0;
	}

	if (frame->type == BRIDGE_FRAME_TYPE_PING && client->registered && frame->board_id == client->board_id) {
		return __send_client_frame(client, BRIDGE_FRAME_TYPE_PONG, frame->sequence, NULL, 0);
	}

	if (frame->type == BRIDGE_FRAME_TYPE_HELLO) {
		if (frame->board_id == 0 || frame->length != BRIDGE_STATION_INFO_SIZE) {
			return -1;
		}
		pthread_mutex_lock(&g_clients_mutex);
		for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
			if (&g_clients[index] != client && g_clients[index].active &&
				g_clients[index].registered && g_clients[index].board_id == frame->board_id) {
				printf("[UWB] Replace stale board_id=%u session\n", (unsigned int)frame->board_id);
				g_clients[index].registered = 0;
				shutdown(g_clients[index].fd, SHUT_RDWR);
			}
		}
		client->board_id = frame->board_id;
		memcpy(client->mac, frame->payload, sizeof(client->mac));
		client->baud = bridge_payload_read_u32(frame->payload + BRIDGE_MAC_ADDRESS_SIZE);
		client->registered = 1;
		pthread_mutex_unlock(&g_clients_mutex);
		printf("[UWB] Client registered: board_id=%u MAC=%02x:%02x:%02x:%02x:%02x:%02x\n",
			(unsigned int)frame->board_id, frame->payload[0], frame->payload[1], frame->payload[2],
			frame->payload[3], frame->payload[4], frame->payload[5]);
		return __send_station_info(client);
	}

	if (frame->type == BRIDGE_FRAME_TYPE_BAUD_ACK && client->registered && frame->board_id == client->board_id) {
		if (frame->length == 5) {
			client->baud = bridge_payload_read_u32(frame->payload);
		}
		return __send_usb_frame(frame->type, frame->board_id, frame->sequence, frame->payload, frame->length);
	}

	if (frame->type != BRIDGE_FRAME_TYPE_DATA || !client->registered || frame->board_id != client->board_id) {
		return 0;
	}
	return __send_usb_frame(frame->type, frame->board_id, frame->sequence, frame->payload, frame->length);
}

static void *__client_thread(void *arg)
{
	struct bridge_client *client = (struct bridge_client *)arg;
	struct bridge_parser parser;
	uint8_t input[1024];
	uint32_t board_id;
	ssize_t received;
	int index;
	int notify_disconnect = 1;

	bridge_parser_init(&parser);
	for (;;) {
		received = recv(client->fd, input, sizeof(input), 0);
		if (received < 0 && errno == EINTR) {
			continue;
		}
		if (received <= 0) {
			break;
		}
		if (bridge_parser_feed(&parser, input, received, __handle_client_frame, client) < 0) {
			break;
		}
	}

	pthread_mutex_lock(&g_clients_mutex);
	board_id = client->board_id;
	close(client->fd);
	client->fd = -1;
	client->active = 0;
	client->registered = 0;
	client->board_id = 0;
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		if (g_clients[index].active && g_clients[index].registered && g_clients[index].board_id == board_id) {
			notify_disconnect = 0;
			break;
		}
	}
	pthread_mutex_unlock(&g_clients_mutex);
	if (notify_disconnect && board_id != 0) {
		__send_usb_frame(BRIDGE_FRAME_TYPE_INFO, board_id, 0, NULL, 0);
	}
	printf("[UWB] Client disconnected\n");
	return NULL;
}

static struct bridge_client *__allocate_client(int fd)
{
	int index;

	pthread_mutex_lock(&g_clients_mutex);
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		if (!g_clients[index].active) {
			g_clients[index].fd = fd;
			g_clients[index].active = 1;
			g_clients[index].registered = 0;
			g_clients[index].board_id = 0;
			pthread_mutex_unlock(&g_clients_mutex);
			return &g_clients[index];
		}
	}
	pthread_mutex_unlock(&g_clients_mutex);
	return NULL;
}

static void *__accept_thread(void *arg)
{
	int listen_fd = *(int *)arg;
	struct bridge_client *client;
	struct timeval timeout;
	pthread_t thread;
	int fd;

	timeout.tv_sec = 15;
	timeout.tv_usec = 0;

	for (;;) {
		fd = accept(listen_fd, NULL, NULL);
		if (fd < 0) {
			if (errno == EINTR) {
				continue;
			}
			sleep(1);
			continue;
		}

		if (setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) < 0) {
			close(fd);
			continue;
		}
		client = __allocate_client(fd);
		if (client == NULL) {
			printf("[UWB] Connection rejected: all %d slots are busy\n", BRIDGE_MAX_CLIENTS);
			close(fd);
			continue;
		}
		if (__create_worker(&thread, __client_thread, client) != 0) {
			pthread_mutex_lock(&g_clients_mutex);
			close(client->fd);
			client->fd = -1;
			client->active = 0;
			pthread_mutex_unlock(&g_clients_mutex);
			continue;
		}
		pthread_detach(thread);
	}
	return NULL;
}

static int __route_usb_frame(const struct bridge_frame *frame, void *arg)
{
	char ssid[BRIDGE_SSID_MAX_LENGTH + 1];
	char password[BRIDGE_PASSWORD_MAX_LENGTH + 1];
	int index;
	int ret = 0;

	(void)arg;
	if (frame->type == BRIDGE_FRAME_TYPE_QUERY) {
		if (frame->board_id != 0 || frame->length != 0) {
			return 0;
		}
		ret = __send_server_info();
		pthread_mutex_lock(&g_clients_mutex);
		for (index = 0; ret == 0 && index < BRIDGE_MAX_CLIENTS; index++) {
			if (g_clients[index].active && g_clients[index].registered) {
				ret = __send_station_info(&g_clients[index]);
			}
		}
		pthread_mutex_unlock(&g_clients_mutex);
		return ret;
	}
	if (frame->type == BRIDGE_FRAME_TYPE_WIFI_SET) {
		if (bridge_wifi_payload_decode(frame->payload, frame->length, ssid, sizeof(ssid), password, sizeof(password)) < 0) {
			return 0;
		}
		return bridge_server_update_wifi(ssid, password);
	}
	if (frame->type != BRIDGE_FRAME_TYPE_DATA && frame->type != BRIDGE_FRAME_TYPE_BAUD_SET) {
		return 0;
	}
	pthread_mutex_lock(&g_clients_mutex);
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		if (g_clients[index].active && g_clients[index].registered && g_clients[index].board_id == frame->board_id) {
			ret = __send_client_frame(&g_clients[index], frame->type, frame->sequence, frame->payload, frame->length);
			break;
		}
	}
	pthread_mutex_unlock(&g_clients_mutex);
	return ret;
}


static int __create_listener(void)
{
	struct sockaddr_in address;
	int reuse = 1;
	int fd = socket(AF_INET, SOCK_STREAM, 0);

	if (fd < 0) {
		return -1;
	}
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_addr.s_addr = htonl(INADDR_ANY);
	address.sin_port = htons(CONFIG_EXAMPLES_UART_WIFI_BRIDGE_PORT);
	if (bind(fd, (struct sockaddr *)&address, sizeof(address)) < 0 ||
		listen(fd, BRIDGE_MAX_CLIENTS) < 0) {
		printf("[UWB] TCP listen failed: %d\n", errno);
		close(fd);
		return -1;
	}
	return fd;
}

static int g_server_initialized;

void bridge_server_init(void)
{
	int index;

	if (g_server_initialized) {
		return;
	}
	memset(&g_wifi_update, 0, sizeof(g_wifi_update));
	bridge_config_load(BRIDGE_SERVER_CONFIG_PATH, &g_server_config);
	if (bridge_wifi_get_mac(g_server_mac) < 0) {
		memset(g_server_mac, 0, sizeof(g_server_mac));
	}
	pthread_mutex_init(&g_clients_mutex, NULL);
	pthread_mutex_init(&g_usb_mutex, NULL);
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		g_clients[index].fd = -1;
		pthread_mutex_init(&g_clients[index].send_mutex, NULL);
	}
	g_server_initialized = 1;
}

int bridge_server_request_wifi(const char *ssid, const char *password)
{
	uint8_t encoded[BRIDGE_SSID_MAX_LENGTH + BRIDGE_PASSWORD_MAX_LENGTH + 2];

	bridge_server_init();
	if (bridge_wifi_payload_encode(ssid, password, encoded, sizeof(encoded)) < 0) {
		return -1;
	}
	pthread_mutex_lock(&g_clients_mutex);
	if (g_server_request.wifi_pending) {
		pthread_mutex_unlock(&g_clients_mutex);
		return -1;
	}
	snprintf(g_server_request.ssid, sizeof(g_server_request.ssid), "%s", ssid);
	snprintf(g_server_request.password, sizeof(g_server_request.password), "%s", password);
	g_server_request.wifi_pending = 1;
	pthread_mutex_unlock(&g_clients_mutex);
	return 0;
}

static void __process_server_requests(void)
{
	char ssid[BRIDGE_SSID_MAX_LENGTH + 1];
	char password[BRIDGE_PASSWORD_MAX_LENGTH + 1];
	int wifi_pending;

	pthread_mutex_lock(&g_clients_mutex);
	wifi_pending = g_server_request.wifi_pending;
	if (wifi_pending) {
		snprintf(ssid, sizeof(ssid), "%s", g_server_request.ssid);
		snprintf(password, sizeof(password), "%s", g_server_request.password);
		g_server_request.wifi_pending = 0;
	}
	pthread_mutex_unlock(&g_clients_mutex);
	if (wifi_pending && bridge_server_update_wifi(ssid, password) < 0) {
		printf("[UWB] TASH Wi-Fi request failed\n");
	}
}

int bridge_server_run(void)
{
	struct bridge_parser parser;
	struct pollfd usb_poll;
	pthread_t accept_thread;
	uint8_t input[1024];
	ssize_t received;
	int listen_fd;
	int ret;

	bridge_server_init();

	listen_fd = __create_listener();
	if (listen_fd < 0) {
		return -1;
	}
	if (bridge_wifi_start_softap(g_server_config.ssid, g_server_config.password, g_server_config.channel) < 0) {
		close(listen_fd);
		return -1;
	}
	if (bridge_wifi_get_mac(g_server_mac) < 0) {
		memset(g_server_mac, 0, sizeof(g_server_mac));
	}
	g_usb_fd = open(CONFIG_EXAMPLES_UART_WIFI_BRIDGE_USB_PATH, O_RDWR | O_NOCTTY);
	if (g_usb_fd < 0) {
		printf("[UWB] Failed to open %s: %d\n", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_USB_PATH, errno);
		return -1;
	}
	if (__create_worker(&accept_thread, __accept_thread, &listen_fd) != 0) {
		printf("[UWB] Failed to create accept thread\n");
		return -1;
	}
	pthread_detach(accept_thread);
	printf("[UWB] Server ready on TCP port %d\n", CONFIG_EXAMPLES_UART_WIFI_BRIDGE_PORT);

	bridge_parser_init(&parser);
	usb_poll.fd = g_usb_fd;
	usb_poll.events = POLLIN;
	for (;;) {
		ret = poll(&usb_poll, 1, 1000);
		__process_server_requests();
		if (g_wifi_update.active && time(NULL) >= g_wifi_update.deadline) {
			__finish_wifi_update(1);
		}
		if (ret < 0) {
			if (errno == EINTR) {
				continue;
			}
			sleep(1);
			continue;
		}
		if ((usb_poll.revents & POLLIN) == 0) {
			continue;
		}
		received = read(g_usb_fd, input, sizeof(input));
		if (received < 0) {
			if (errno == EINTR || errno == EAGAIN) {
				continue;
			}
			sleep(1);
			continue;
		}
		if (received > 0) {
			bridge_parser_feed(&parser, input, received, __route_usb_frame, NULL);
		}
	}
}

void bridge_server_print_status(void)
{
	int index;

	bridge_server_init();
	printf("Server: MAC=%02x:%02x:%02x:%02x:%02x:%02x SSID=%s channel=%u\n",
		g_server_mac[0], g_server_mac[1], g_server_mac[2], g_server_mac[3], g_server_mac[4], g_server_mac[5],
		g_server_config.ssid, (unsigned int)g_server_config.channel);
	pthread_mutex_lock(&g_clients_mutex);
	for (index = 0; index < BRIDGE_MAX_CLIENTS; index++) {
		if (g_clients[index].active && g_clients[index].registered) {
			printf("Station: board_id=%u MAC=%02x:%02x:%02x:%02x:%02x:%02x baud=%u\n",
				(unsigned int)g_clients[index].board_id, g_clients[index].mac[0], g_clients[index].mac[1],
				g_clients[index].mac[2], g_clients[index].mac[3], g_clients[index].mac[4], g_clients[index].mac[5],
				(unsigned int)g_clients[index].baud);
		}
	}
	pthread_mutex_unlock(&g_clients_mutex);
}
