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

#ifndef __APPS_EXAMPLES_UART_WIFI_BRIDGE_PROTOCOL_H
#define __APPS_EXAMPLES_UART_WIFI_BRIDGE_PROTOCOL_H

#include <stddef.h>
#include <stdint.h>

#define BRIDGE_FRAME_VERSION 1
#define BRIDGE_FRAME_HEADER_SIZE 14
#define BRIDGE_FRAME_CRC_SIZE 2
#define BRIDGE_FRAME_OVERHEAD (BRIDGE_FRAME_HEADER_SIZE + BRIDGE_FRAME_CRC_SIZE)
#define BRIDGE_FRAME_MAX_PAYLOAD 512
#define BRIDGE_FRAME_MAX_SIZE (BRIDGE_FRAME_OVERHEAD + BRIDGE_FRAME_MAX_PAYLOAD)

#define BRIDGE_FRAME_TYPE_HELLO 1
#define BRIDGE_FRAME_TYPE_DATA 2
#define BRIDGE_FRAME_TYPE_PING 3
#define BRIDGE_FRAME_TYPE_PONG 4
#define BRIDGE_FRAME_TYPE_INFO 5
#define BRIDGE_FRAME_TYPE_QUERY 6
#define BRIDGE_FRAME_TYPE_SERVER_INFO 7
#define BRIDGE_FRAME_TYPE_BAUD_SET 8
#define BRIDGE_FRAME_TYPE_BAUD_ACK 9
#define BRIDGE_FRAME_TYPE_WIFI_SET 10
#define BRIDGE_FRAME_TYPE_WIFI_PREPARE 11
#define BRIDGE_FRAME_TYPE_WIFI_READY 12
#define BRIDGE_FRAME_TYPE_WIFI_STATUS 13
#define BRIDGE_FRAME_TYPE_WIFI_ABORT 14

#define BRIDGE_MAC_ADDRESS_SIZE 6
#define BRIDGE_STATION_INFO_SIZE (BRIDGE_MAC_ADDRESS_SIZE + 4)

struct bridge_frame {
	uint8_t type;
	uint32_t board_id;
	uint32_t sequence;
	uint16_t length;
	uint8_t payload[BRIDGE_FRAME_MAX_PAYLOAD];
};

struct bridge_parser {
	uint8_t buffer[BRIDGE_FRAME_MAX_SIZE];
	size_t used;
};

typedef int (*bridge_frame_handler)(const struct bridge_frame *frame, void *arg);

void bridge_parser_init(struct bridge_parser *parser);
int bridge_frame_encode(uint8_t type, uint32_t board_id, uint32_t sequence, const uint8_t *payload, uint16_t length, uint8_t *output, size_t capacity);
int bridge_parser_feed(struct bridge_parser *parser, const uint8_t *data, size_t length, bridge_frame_handler handler, void *arg);
uint16_t bridge_frame_crc16(const uint8_t *data, size_t length);
int bridge_wifi_payload_encode(const char *ssid, const char *password, uint8_t *output, size_t capacity);
int bridge_wifi_payload_decode(const uint8_t *input, size_t length, char *ssid, size_t ssid_size, char *password, size_t password_size);
void bridge_payload_write_u32(uint32_t value, uint8_t *output);
uint32_t bridge_payload_read_u32(const uint8_t *input);

#endif
