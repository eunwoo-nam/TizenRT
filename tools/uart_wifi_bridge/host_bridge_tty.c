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

#define _DEFAULT_SOURCE
#define _XOPEN_SOURCE 600

#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include "bridge_protocol.h"

#define BRIDGE_TTY_MAX_BOARDS 3
#define BRIDGE_TTY_QUEUE_CAPACITY 65536
#define BRIDGE_TTY_STDIN_CAPACITY 1024
#define BRIDGE_TTY_SSID_CAPACITY 256
#define BRIDGE_TTY_WIFI_PAYLOAD_CAPACITY (32 + 64 + 2)
#define BRIDGE_TTY_POLL_INTERVAL_MS 100
#define BRIDGE_TTY_DEFAULT_SSID "TIZENRT_UART_BRIDGE"
#define BRIDGE_TTY_PROMPT "uwb) "

struct byte_queue {
	uint8_t data[BRIDGE_TTY_QUEUE_CAPACITY];
	size_t head;
	size_t used;
};

struct bridge_tty_board {
	uint32_t board_id;
	uint32_t sequence;
	uint32_t baud;
	uint32_t pty_baud;
	char pty_path[PATH_MAX];
	uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE];
	int master_fd;
	int slave_fd;
	bool baud_pending;
	bool invalid_pty_baud;
	struct byte_queue pty_tx;
};

struct bridge_tty_daemon {
	int usb_fd;
	const char *usb_path;
	const char *wifi_ssid;
	const char *wifi_password;
	struct bridge_tty_board boards[BRIDGE_TTY_MAX_BOARDS];
	size_t board_count;
	uint8_t filters[BRIDGE_TTY_MAX_BOARDS][BRIDGE_MAC_ADDRESS_SIZE];
	size_t filter_count;
	uint8_t server_mac[BRIDGE_MAC_ADDRESS_SIZE];
	char server_ssid[BRIDGE_TTY_SSID_CAPACITY];
	bool server_info_valid;
	char stdin_buffer[BRIDGE_TTY_STDIN_CAPACITY];
	size_t stdin_length;
	bool stdin_enabled;
	struct byte_queue usb_tx;
	struct bridge_parser parser;
	uint8_t usb_pending[BRIDGE_FRAME_MAX_SIZE];
	size_t usb_pending_length;
};

static volatile sig_atomic_t g_stop;

static size_t __queue_space(const struct byte_queue *queue)
{
	return sizeof(queue->data) - queue->used;
}

static int __queue_append(struct byte_queue *queue, const uint8_t *data, size_t length)
{
	if (length > __queue_space(queue)) {
		return -1;
	}
	if (queue->head > 0 && queue->head + queue->used + length > sizeof(queue->data)) {
		memmove(queue->data, queue->data + queue->head, queue->used);
		queue->head = 0;
	}
	memcpy(queue->data + queue->head + queue->used, data, length);
	queue->used += length;
	return 0;
}

static void __queue_consume(struct byte_queue *queue, size_t length)
{
	queue->head += length;
	queue->used -= length;
	if (queue->used == 0) {
		queue->head = 0;
	}
}

static int __queue_write(int fd, struct byte_queue *queue, size_t limit)
{
	ssize_t written;
	size_t length;

	if (queue->used == 0) {
		return 0;
	}
	length = queue->used;
	if (length > limit) {
		length = limit;
	}
	written = write(fd, queue->data + queue->head, length);
	if (written < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			return 0;
		}
		return -1;
	}
	if (written == 0) {
		errno = EIO;
		return -1;
	}

	__queue_consume(queue, (size_t)written);
	return 0;
}

static int __baud_to_speed(uint32_t baud, speed_t *speed)
{
	switch (baud) {
	case 9600:
		*speed = B9600;
		return 0;
	case 19200:
		*speed = B19200;
		return 0;
	case 38400:
		*speed = B38400;
		return 0;
	case 57600:
		*speed = B57600;
		return 0;
	case 115200:
		*speed = B115200;
		return 0;
	case 230400:
		*speed = B230400;
		return 0;
	case 576000:
		*speed = B576000;
		return 0;
	case 1000000:
		*speed = B1000000;
		return 0;
	case 1500000:
		*speed = B1500000;
		return 0;
	default:
		return -1;
	}
}

static int __speed_to_baud(speed_t speed, uint32_t *baud)
{
	switch (speed) {
	case B9600:
		*baud = 9600;
		return 0;
	case B19200:
		*baud = 19200;
		return 0;
	case B38400:
		*baud = 38400;
		return 0;
	case B57600:
		*baud = 57600;
		return 0;
	case B115200:
		*baud = 115200;
		return 0;
	case B230400:
		*baud = 230400;
		return 0;
	case B576000:
		*baud = 576000;
		return 0;
	case B1000000:
		*baud = 1000000;
		return 0;
	case B1500000:
		*baud = 1500000;
		return 0;
	default:
		return -1;
	}
}

static int __set_tty_baud(int fd, uint32_t baud)
{
	struct termios tty;
	speed_t speed;

	if (__baud_to_speed(baud, &speed) < 0 || tcgetattr(fd, &tty) < 0) {
		return -1;
	}
	if (cfsetispeed(&tty, speed) < 0 || cfsetospeed(&tty, speed) < 0) {
		return -1;
	}
	return tcsetattr(fd, TCSANOW, &tty);
}

static int __configure_tty(int fd, bool flush)
{
	struct termios tty;

	if (tcgetattr(fd, &tty) < 0) {
		return -1;
	}
	cfmakeraw(&tty);
	tty.c_cflag |= CLOCAL | CREAD;
	tty.c_cc[VMIN] = 0;
	tty.c_cc[VTIME] = 0;
	if (flush) {
		tcflush(fd, TCIOFLUSH);
	}
	return tcsetattr(fd, TCSANOW, &tty);
}

static void __close_board(struct bridge_tty_board *board)
{
	if (board->slave_fd >= 0) {
		close(board->slave_fd);
		board->slave_fd = -1;
	}
	if (board->master_fd >= 0) {
		close(board->master_fd);
		board->master_fd = -1;
	}
	board->pty_path[0] = '\0';
	board->pty_baud = 0;
	board->baud_pending = false;
	board->invalid_pty_baud = false;
	memset(&board->pty_tx, 0, sizeof(board->pty_tx));
}

static int __create_board(struct bridge_tty_board *board)
{
	const char *name;
	int saved_errno;

	board->master_fd = posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK);
	board->slave_fd = -1;
	if (board->master_fd < 0) {
		return -1;
	}
	if (grantpt(board->master_fd) < 0 || unlockpt(board->master_fd) < 0) {
		goto error;
	}
	name = ptsname(board->master_fd);
	if (name == NULL) {
		goto error;
	}
	if (strlen(name) >= sizeof(board->pty_path)) {
		errno = ENAMETOOLONG;
		goto error;
	}
	strcpy(board->pty_path, name);
	board->slave_fd = open(board->pty_path, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (board->slave_fd < 0 || __configure_tty(board->slave_fd, false) < 0 ||
		__set_tty_baud(board->slave_fd, board->baud) < 0) {
		goto error;
	}
	board->pty_baud = board->baud;
	return 0;

error:
	saved_errno = errno;
	__close_board(board);
	errno = saved_errno;
	return -1;
}

static struct bridge_tty_board *__find_board(struct bridge_tty_daemon *daemon, uint32_t board_id)
{
	size_t index;

	for (index = 0; index < daemon->board_count; index++) {
		if (daemon->boards[index].board_id == board_id) {
			return &daemon->boards[index];
		}
	}
	return NULL;
}

static bool __station_is_filtered(const struct bridge_tty_daemon *daemon,
	const uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE])
{
	size_t index;

	if (daemon->filter_count == 0) {
		return false;
	}
	for (index = 0; index < daemon->filter_count; index++) {
		if (memcmp(daemon->filters[index], mac, BRIDGE_MAC_ADDRESS_SIZE) == 0) {
			return false;
		}
	}
	return true;
}

static void __print_board_info(const struct bridge_tty_board *board, bool filtered)
{
	printf("board_id=%u wifi_mac=%02x:%02x:%02x:%02x:%02x:%02x baud=%u ",
		(unsigned int)board->board_id, board->mac[0], board->mac[1], board->mac[2],
		board->mac[3], board->mac[4], board->mac[5], (unsigned int)board->baud);
	if (filtered) {
		printf("status=filtered\n");
	} else {
		printf("virtual_com=%s status=connected\n", board->pty_path);
	}
}

static void __print_server_info(const struct bridge_tty_daemon *daemon)
{
	printf("server_mac=%02x:%02x:%02x:%02x:%02x:%02x ssid=%s\n",
		daemon->server_mac[0], daemon->server_mac[1], daemon->server_mac[2],
		daemon->server_mac[3], daemon->server_mac[4], daemon->server_mac[5], daemon->server_ssid);
}

static void __print_filter(const struct bridge_tty_daemon *daemon)
{
	size_t index;

	if (daemon->filter_count == 0) {
		printf("filter=all\n");
		return;
	}
	printf("filter=");
	for (index = 0; index < daemon->filter_count; index++) {
		printf("%s%02x:%02x:%02x:%02x:%02x:%02x", index == 0 ? "" : ",",
			daemon->filters[index][0], daemon->filters[index][1], daemon->filters[index][2],
			daemon->filters[index][3], daemon->filters[index][4], daemon->filters[index][5]);
	}
	printf("\n");
}

static int __queue_frame(struct bridge_tty_daemon *daemon, uint8_t type, uint32_t board_id,
	const uint8_t *payload, uint16_t length)
{
	uint8_t encoded[BRIDGE_FRAME_MAX_SIZE];
	int encoded_size;

	encoded_size = bridge_frame_encode(type, board_id, 0, payload, length, encoded, sizeof(encoded));
	if (encoded_size < 0) {
		return -1;
	}
	return __queue_append(&daemon->usb_tx, encoded, (size_t)encoded_size);
}

static int __send_baud_set(struct bridge_tty_daemon *daemon, struct bridge_tty_board *board, uint32_t baud)
{
	uint8_t payload[4];

	bridge_payload_write_u32(baud, payload);
	return __queue_frame(daemon, BRIDGE_FRAME_TYPE_BAUD_SET, board->board_id, payload, sizeof(payload));
}

static void __request_baud_set(struct bridge_tty_daemon *daemon, struct bridge_tty_board *board,
	uint32_t baud)
{
	if (board->baud_pending) {
		return;
	}
	if (__send_baud_set(daemon, board, baud) < 0) {
		fprintf(stderr, "Failed to queue BAUD_SET for board_id=%u\n", (unsigned int)board->board_id);
		return;
	}
	board->pty_baud = baud;
	board->baud_pending = true;
	printf("baud_set board_id=%u baud=%u status=queued\n",
		(unsigned int)board->board_id, (unsigned int)baud);
}

static void __sync_board_baud(struct bridge_tty_daemon *daemon, struct bridge_tty_board *board)
{
	struct termios tty;
	uint32_t baud;

	if (board->slave_fd < 0 || board->baud_pending) {
		return;
	}
	if (tcgetattr(board->slave_fd, &tty) < 0 || cfgetispeed(&tty) != cfgetospeed(&tty) ||
		__speed_to_baud(cfgetospeed(&tty), &baud) < 0) {
		if (!board->invalid_pty_baud) {
			fprintf(stderr, "Unsupported virtual COM baud for board_id=%u\n",
				(unsigned int)board->board_id);
			board->invalid_pty_baud = true;
		}
		return;
	}
	board->invalid_pty_baud = false;
	if (baud != board->pty_baud) {
		__request_baud_set(daemon, board, baud);
	}
}

static int __send_wifi_set(struct bridge_tty_daemon *daemon, const char *ssid, const char *password)
{
	uint8_t payload[BRIDGE_TTY_WIFI_PAYLOAD_CAPACITY];
	int payload_size;

	payload_size = bridge_wifi_payload_encode(ssid, password, payload, sizeof(payload));
	if (payload_size < 0) {
		fprintf(stderr, "Invalid SSID or password\n");
		return -1;
	}
	if (__queue_frame(daemon, BRIDGE_FRAME_TYPE_WIFI_SET, 0, payload, (uint16_t)payload_size) < 0) {
		fprintf(stderr, "Failed to queue WIFI_SET\n");
		return -1;
	}
	printf("wifi_set ssid=%s status=queued\n", ssid);
	return 0;
}

static void __update_board_pty(struct bridge_tty_daemon *daemon, struct bridge_tty_board *board)
{
	bool filtered = __station_is_filtered(daemon, board->mac);

	if (filtered) {
		__close_board(board);
	} else if (board->master_fd < 0) {
		if (__create_board(board) < 0) {
			perror("create PTY");
			return;
		}
	}
	if (board->master_fd >= 0 && board->pty_baud != board->baud) {
		__request_baud_set(daemon, board, board->pty_baud);
	}
	__print_board_info(board, filtered);
}

static void __apply_filter(struct bridge_tty_daemon *daemon)
{
	size_t index;

	for (index = 0; index < daemon->board_count; index++) {
		__update_board_pty(daemon, &daemon->boards[index]);
	}
	__print_filter(daemon);
}

static void __print_default_ssid_guidance(void)
{
	printf("WARNING: default SSID '%s' is in use.\n", BRIDGE_TTY_DEFAULT_SSID);
	printf("Change it at the uwb) prompt: wifi <new-ssid> <new-password>\n");
	printf("Or restart with: --ssid <new-ssid> --password <new-password>\n");
	printf("Use a unique SSID and a strong password of 8-64 characters.\n");
	printf("All connected stations and the server will reconnect using the new settings.\n");
}

static void __handle_server_info_frame(struct bridge_tty_daemon *daemon, const struct bridge_frame *frame)
{
	size_t ssid_length;

	if (frame->length < BRIDGE_MAC_ADDRESS_SIZE + 1) {
		return;
	}
	ssid_length = frame->payload[BRIDGE_MAC_ADDRESS_SIZE];
	if (ssid_length >= sizeof(daemon->server_ssid) ||
		frame->length != BRIDGE_MAC_ADDRESS_SIZE + 1 + ssid_length) {
		return;
	}
	memcpy(daemon->server_mac, frame->payload, sizeof(daemon->server_mac));
	memcpy(daemon->server_ssid, frame->payload + BRIDGE_MAC_ADDRESS_SIZE + 1, ssid_length);
	daemon->server_ssid[ssid_length] = '\0';
	daemon->server_info_valid = true;
	__print_server_info(daemon);
	if (strcmp(daemon->server_ssid, BRIDGE_TTY_DEFAULT_SSID) == 0) {
		__print_default_ssid_guidance();
	}
}

static void __handle_info_frame(struct bridge_tty_daemon *daemon, const struct bridge_frame *frame)
{
	struct bridge_tty_board *board;
	size_t index;

	if (frame->board_id == 0) {
		return;
	}
	if (frame->length == 0) {
		board = __find_board(daemon, frame->board_id);
		if (board != NULL) {
			index = (size_t)(board - daemon->boards);
			__close_board(board);
			if (index + 1 < daemon->board_count) {
				memmove(board, board + 1, (daemon->board_count - index - 1) * sizeof(*board));
			}
			daemon->board_count--;
			printf("board_id=%u status=disconnected\n", (unsigned int)frame->board_id);
		}
		return;
	}
	if (frame->length != BRIDGE_STATION_INFO_SIZE) {
		return;
	}
	board = __find_board(daemon, frame->board_id);
	if (board == NULL) {
		if (daemon->board_count >= BRIDGE_TTY_MAX_BOARDS) {
			fprintf(stderr, "Ignoring board_id=%u: maximum of %u boards reached\n",
				(unsigned int)frame->board_id, (unsigned int)BRIDGE_TTY_MAX_BOARDS);
			return;
		}
		board = &daemon->boards[daemon->board_count];
		board->board_id = frame->board_id;
		board->sequence = 1;
		board->master_fd = -1;
		board->slave_fd = -1;
		daemon->board_count++;
	}
	memcpy(board->mac, frame->payload, sizeof(board->mac));
	board->baud = bridge_payload_read_u32(frame->payload + BRIDGE_MAC_ADDRESS_SIZE);
	__update_board_pty(daemon, board);
}

static void __handle_baud_ack(struct bridge_tty_daemon *daemon, const struct bridge_frame *frame)
{
	struct bridge_tty_board *board;
	uint32_t baud;

	if (frame->length != 5) {
		return;
	}
	baud = bridge_payload_read_u32(frame->payload);
	printf("baud_ack board_id=%u baud=%u status=%u\n", (unsigned int)frame->board_id,
		(unsigned int)baud, (unsigned int)frame->payload[4]);
	board = __find_board(daemon, frame->board_id);
	if (board == NULL) {
		return;
	}
	board->baud_pending = false;
	if (frame->payload[4] == 0) {
		board->baud = baud;
	}
}

static int __handle_usb_frame(const struct bridge_frame *frame, void *arg)
{
	struct bridge_tty_daemon *daemon = (struct bridge_tty_daemon *)arg;
	struct bridge_tty_board *board;

	if (frame->type == BRIDGE_FRAME_TYPE_SERVER_INFO) {
		__handle_server_info_frame(daemon, frame);
		return 0;
	}
	if (frame->type == BRIDGE_FRAME_TYPE_INFO || frame->type == BRIDGE_FRAME_TYPE_HELLO) {
		__handle_info_frame(daemon, frame);
		return 0;
	}
	if (frame->type == BRIDGE_FRAME_TYPE_BAUD_ACK) {
		__handle_baud_ack(daemon, frame);
		return 0;
	}
	if (frame->type == BRIDGE_FRAME_TYPE_WIFI_STATUS) {
		if (frame->length == 1 || frame->length == 5) {
			printf("wifi_status=%u\n", (unsigned int)frame->payload[frame->length - 1]);
		}
		return 0;
	}
	if (frame->type != BRIDGE_FRAME_TYPE_DATA) {
		return 0;
	}
	board = __find_board(daemon, frame->board_id);
	if (board == NULL || board->master_fd < 0) {
		return 0;
	}
	return __queue_append(&board->pty_tx, frame->payload, frame->length);
}

static int __feed_usb_frames(struct bridge_tty_daemon *daemon, const uint8_t *data, size_t length)
{
	int ret = bridge_parser_feed(&daemon->parser, data, length, __handle_usb_frame, daemon);

	if (ret == 0) {
		daemon->usb_pending_length = 0;
		return 0;
	}
	if (daemon->parser.used == 0 || daemon->parser.used > sizeof(daemon->usb_pending)) {
		return -1;
	}
	memcpy(daemon->usb_pending, daemon->parser.buffer, daemon->parser.used);
	daemon->usb_pending_length = daemon->parser.used;
	bridge_parser_init(&daemon->parser);
	return 1;
}

static int __read_usb(struct bridge_tty_daemon *daemon)
{
	uint8_t input[BRIDGE_FRAME_MAX_SIZE];
	size_t space = sizeof(daemon->parser.buffer) - daemon->parser.used;
	ssize_t received;

	if (space == 0 || daemon->usb_pending_length > 0) {
		return 0;
	}
	received = read(daemon->usb_fd, input, space);
	if (received < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			return 0;
		}
		return -1;
	}
	if (received == 0) {
		errno = EIO;
		return -1;
	}
	return __feed_usb_frames(daemon, input, (size_t)received) < 0 ? -1 : 0;
}

static int __read_board(struct bridge_tty_daemon *daemon, struct bridge_tty_board *board)
{
	uint8_t input[BRIDGE_FRAME_MAX_PAYLOAD];
	uint8_t encoded[BRIDGE_FRAME_MAX_SIZE];
	ssize_t received;
	int encoded_size;

	if (__queue_space(&daemon->usb_tx) < BRIDGE_FRAME_MAX_SIZE) {
		return 0;
	}
	received = read(board->master_fd, input, sizeof(input));
	if (received < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK || errno == EIO) {
			return 0;
		}
		return -1;
	}
	if (received == 0) {
		return 0;
	}
	encoded_size = bridge_frame_encode(BRIDGE_FRAME_TYPE_DATA, board->board_id,
		board->sequence, input, (uint16_t)received, encoded, sizeof(encoded));
	if (encoded_size < 0 || __queue_append(&daemon->usb_tx, encoded, (size_t)encoded_size) < 0) {
		return -1;
	}
	board->sequence++;
	return 0;
}

static int __hex_value(char digit)
{
	if (digit >= '0' && digit <= '9') {
		return digit - '0';
	}
	if (digit >= 'a' && digit <= 'f') {
		return digit - 'a' + 10;
	}
	if (digit >= 'A' && digit <= 'F') {
		return digit - 'A' + 10;
	}
	return -1;
}

static int __parse_mac(const char *text, uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE])
{
	size_t index;
	int high;
	int low;

	if (strlen(text) != (BRIDGE_MAC_ADDRESS_SIZE * 3) - 1) {
		return -1;
	}
	for (index = 0; index < BRIDGE_MAC_ADDRESS_SIZE; index++) {
		if (index < BRIDGE_MAC_ADDRESS_SIZE - 1 && text[(index * 3) + 2] != ':') {
			return -1;
		}
		high = __hex_value(text[index * 3]);
		low = __hex_value(text[(index * 3) + 1]);
		if (high < 0 || low < 0) {
			return -1;
		}
		mac[index] = (uint8_t)((high << 4) | low);
	}
	return 0;
}

static int __add_filter(struct bridge_tty_daemon *daemon,
	const uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE])
{
	size_t index;

	for (index = 0; index < daemon->filter_count; index++) {
		if (memcmp(daemon->filters[index], mac, BRIDGE_MAC_ADDRESS_SIZE) == 0) {
			return 0;
		}
	}
	if (daemon->filter_count >= BRIDGE_TTY_MAX_BOARDS) {
		return -1;
	}
	memcpy(daemon->filters[daemon->filter_count], mac, BRIDGE_MAC_ADDRESS_SIZE);
	daemon->filter_count++;
	return 0;
}

static void __show_status(struct bridge_tty_daemon *daemon)
{
	size_t index;

	if (daemon->server_info_valid) {
		__print_server_info(daemon);
	} else {
		printf("server_info=unavailable\n");
	}
	__print_filter(daemon);
	printf("station_count=%u\n", (unsigned int)daemon->board_count);
	for (index = 0; index < daemon->board_count; index++) {
		__print_board_info(&daemon->boards[index],
			__station_is_filtered(daemon, daemon->boards[index].mac));
	}
}

static void __print_command_usage(void)
{
	printf("commands: show; wifi <ssid> <password>; filter <station-mac|all>; quit\n");
}

static void __handle_command(struct bridge_tty_daemon *daemon, char *line)
{
	char *save = NULL;
	char *command;
	char *first;
	char *second;
	char *extra;
	uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE];

	while (*line == ' ' || *line == '\t') {
		line++;
	}
	command = strtok_r(line, " \t\r\n", &save);
	if (command == NULL) {
		return;
	}
	first = strtok_r(NULL, " \t\r\n", &save);
	second = strtok_r(NULL, " \t\r\n", &save);
	extra = strtok_r(NULL, " \t\r\n", &save);

	if (strcmp(command, "show") == 0 && first == NULL) {
		__show_status(daemon);
		return;
	}
	if (strcmp(command, "quit") == 0 && first == NULL) {
		g_stop = 1;
		return;
	}
	if (strcmp(command, "wifi") == 0 && first != NULL && second != NULL && extra == NULL) {
		__send_wifi_set(daemon, first, second);
		return;
	}
	if (strcmp(command, "filter") == 0 && first != NULL && second == NULL) {
		if (strcmp(first, "all") == 0) {
			daemon->filter_count = 0;
			__apply_filter(daemon);
			return;
		}
		if (__parse_mac(first, mac) < 0) {
			fprintf(stderr, "Invalid station MAC: %s\n", first);
			return;
		}
		daemon->filter_count = 0;
		if (__add_filter(daemon, mac) < 0) {
			fprintf(stderr, "Failed to set station filter\n");
			return;
		}
		__apply_filter(daemon);
		return;
	}
	fprintf(stderr, "Invalid command\n");
	__print_command_usage();
}

static void __print_prompt(void)
{
	if (isatty(STDIN_FILENO)) {
		printf(BRIDGE_TTY_PROMPT);
		fflush(stdout);
	}
}

static void __read_stdin(struct bridge_tty_daemon *daemon)
{
	char input[256];
	char *newline;
	size_t remaining;
	size_t line_length;
	ssize_t received;
	bool line_read = false;

	received = read(STDIN_FILENO, input, sizeof(input));
	if (received < 0) {
		if (errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK) {
			return;
		}
		perror("read stdin");
		daemon->stdin_enabled = false;
		return;
	}
	if (received == 0) {
		if (daemon->stdin_length > 0) {
			daemon->stdin_buffer[daemon->stdin_length] = '\0';
			__handle_command(daemon, daemon->stdin_buffer);
			daemon->stdin_length = 0;
		}
		daemon->stdin_enabled = false;
		return;
	}
	if ((size_t)received >= sizeof(daemon->stdin_buffer) - daemon->stdin_length) {
		fprintf(stderr, "Input line is too long\n");
		daemon->stdin_length = 0;
		__print_prompt();
		return;
	}
	memcpy(daemon->stdin_buffer + daemon->stdin_length, input, (size_t)received);
	daemon->stdin_length += (size_t)received;
	daemon->stdin_buffer[daemon->stdin_length] = '\0';

	while ((newline = memchr(daemon->stdin_buffer, '\n', daemon->stdin_length)) != NULL) {
		*newline = '\0';
		__handle_command(daemon, daemon->stdin_buffer);
		line_read = true;
		line_length = (size_t)(newline - daemon->stdin_buffer) + 1;
		remaining = daemon->stdin_length - line_length;
		memmove(daemon->stdin_buffer, daemon->stdin_buffer + line_length, remaining);
		daemon->stdin_length = remaining;
		daemon->stdin_buffer[daemon->stdin_length] = '\0';
	}
	if (line_read && !g_stop) {
		__print_prompt();
	}
}

static void __handle_signal(int signal_number)
{
	(void)signal_number;
	g_stop = 1;
}

static void __print_usage(const char *program)
{
	fprintf(stderr, "Usage: %s --usb <cdc-acm-device> [--station-mac <MAC>]... "
		"[--ssid <SSID> --password <PASS>]\n", program);
	__print_command_usage();
}

static void __close_daemon(struct bridge_tty_daemon *daemon)
{
	size_t index;

	if (daemon->usb_fd >= 0) {
		close(daemon->usb_fd);
		daemon->usb_fd = -1;
	}
	for (index = 0; index < daemon->board_count; index++) {
		__close_board(&daemon->boards[index]);
	}
}

int main(int argc, char *argv[])
{
	static const struct option options[] = {
		{"usb", required_argument, NULL, 'u'},
		{"station-mac", required_argument, NULL, 'm'},
		{"ssid", required_argument, NULL, 's'},
		{"password", required_argument, NULL, 'p'},
		{"help", no_argument, NULL, 'h'},
		{NULL, 0, NULL, 0}
	};
	struct bridge_tty_daemon daemon;
	struct bridge_tty_board *poll_boards[BRIDGE_TTY_MAX_BOARDS];
	struct pollfd fds[BRIDGE_TTY_MAX_BOARDS + 2];
	uint8_t mac[BRIDGE_MAC_ADDRESS_SIZE];
	size_t index;
	size_t poll_board_count;
	int option;
	int ret = EXIT_FAILURE;

	memset(&daemon, 0, sizeof(daemon));
	daemon.usb_fd = -1;
	daemon.stdin_enabled = true;
	for (index = 0; index < BRIDGE_TTY_MAX_BOARDS; index++) {
		daemon.boards[index].master_fd = -1;
		daemon.boards[index].slave_fd = -1;
	}
	bridge_parser_init(&daemon.parser);
	while ((option = getopt_long(argc, argv, "u:m:s:p:h", options, NULL)) >= 0) {
		switch (option) {
		case 'u':
			daemon.usb_path = optarg;
			break;
		case 'm':
			if (__parse_mac(optarg, mac) < 0 || __add_filter(&daemon, mac) < 0) {
				fprintf(stderr, "Invalid or excessive station MAC filter: %s\n", optarg);
				return EXIT_FAILURE;
			}
			break;
		case 's':
			daemon.wifi_ssid = optarg;
			break;
		case 'p':
			daemon.wifi_password = optarg;
			break;
		case 'h':
			__print_usage(argv[0]);
			return EXIT_SUCCESS;
		default:
			__print_usage(argv[0]);
			return EXIT_FAILURE;
		}
	}
	if (daemon.usb_path == NULL || optind != argc ||
		((daemon.wifi_ssid == NULL) != (daemon.wifi_password == NULL))) {
		__print_usage(argv[0]);
		return EXIT_FAILURE;
	}

	setvbuf(stdout, NULL, _IONBF, 0);
	daemon.usb_fd = open(daemon.usb_path, O_RDWR | O_NOCTTY | O_NONBLOCK);
	if (daemon.usb_fd < 0 || __configure_tty(daemon.usb_fd, true) < 0) {
		perror("open USB CDC ACM");
		goto out;
	}
	signal(SIGPIPE, SIG_IGN);
	signal(SIGINT, __handle_signal);
	signal(SIGTERM, __handle_signal);
	printf("USB bridge: %s\n", daemon.usb_path);
	if (__queue_frame(&daemon, BRIDGE_FRAME_TYPE_QUERY, 0, NULL, 0) < 0) {
		fprintf(stderr, "Failed to queue station query\n");
		goto out;
	}
	if (daemon.wifi_ssid != NULL && __send_wifi_set(&daemon, daemon.wifi_ssid, daemon.wifi_password) < 0) {
		goto out;
	}
	__print_prompt();

	while (!g_stop) {
		for (index = 0; index < daemon.board_count; index++) {
			__sync_board_baud(&daemon, &daemon.boards[index]);
		}
		poll_board_count = 0;
		fds[0].fd = daemon.usb_fd;
		fds[0].events = daemon.usb_tx.used > 0 ? POLLOUT : 0;
		if (daemon.usb_pending_length == 0) {
			fds[0].events |= POLLIN;
		}
		fds[1].fd = daemon.stdin_enabled ? STDIN_FILENO : -1;
		fds[1].events = POLLIN;
		for (index = 0; index < daemon.board_count; index++) {
			if (daemon.boards[index].master_fd < 0) {
				continue;
			}
			poll_boards[poll_board_count] = &daemon.boards[index];
			fds[poll_board_count + 2].fd = daemon.boards[index].master_fd;
			fds[poll_board_count + 2].events = daemon.boards[index].pty_tx.used > 0 ? POLLOUT : 0;
			if (__queue_space(&daemon.usb_tx) >= BRIDGE_FRAME_MAX_SIZE) {
				fds[poll_board_count + 2].events |= POLLIN;
			}
			poll_board_count++;
		}
		if (poll(fds, poll_board_count + 2, BRIDGE_TTY_POLL_INTERVAL_MS) < 0) {
			if (errno == EINTR) {
				continue;
			}
			perror("poll");
			goto out;
		}
		if ((fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) != 0) {
			fprintf(stderr, "USB CDC ACM disconnected\n");
			goto out;
		}
		/* Limit serial bursts to one maximum-size encoded frame. */
		if ((fds[0].revents & POLLOUT) != 0 &&
			__queue_write(daemon.usb_fd, &daemon.usb_tx, BRIDGE_FRAME_MAX_SIZE) < 0) {
			perror("write USB");
			goto out;
		}
		for (index = 0; index < poll_board_count; index++) {
			if ((fds[index + 2].revents & POLLOUT) != 0 &&
				__queue_write(poll_boards[index]->master_fd, &poll_boards[index]->pty_tx,
					BRIDGE_TTY_QUEUE_CAPACITY) < 0) {
				perror("write PTY");
				goto out;
			}
		}
		if (daemon.usb_pending_length > 0 &&
			__feed_usb_frames(&daemon, daemon.usb_pending, daemon.usb_pending_length) < 0) {
			fprintf(stderr, "Failed to resume USB frame parsing\n");
			goto out;
		}
		if ((fds[0].revents & POLLIN) != 0 && __read_usb(&daemon) < 0) {
			perror("read USB");
			goto out;
		}
		for (index = 0; index < poll_board_count; index++) {
			if ((fds[index + 2].revents & POLLIN) != 0 &&
				__read_board(&daemon, poll_boards[index]) < 0) {
				perror("read PTY");
				goto out;
			}
		}
		if ((fds[1].revents & (POLLIN | POLLHUP)) != 0) {
			__read_stdin(&daemon);
		} else if ((fds[1].revents & (POLLERR | POLLNVAL)) != 0) {
			daemon.stdin_enabled = false;
		}
	}
	ret = EXIT_SUCCESS;

out:
	__close_daemon(&daemon);
	return ret;
}
