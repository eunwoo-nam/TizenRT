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

#include <string.h>

#include "bridge_protocol.h"

#define BRIDGE_FRAME_MAGIC_0 0x55
#define BRIDGE_FRAME_MAGIC_1 0xaa

static void __write_u16(uint8_t *output, uint16_t value)
{
	output[0] = (uint8_t)(value >> 8);
	output[1] = (uint8_t)value;
}

static void __write_u32(uint8_t *output, uint32_t value)
{
	output[0] = (uint8_t)(value >> 24);
	output[1] = (uint8_t)(value >> 16);
	output[2] = (uint8_t)(value >> 8);
	output[3] = (uint8_t)value;
}

static uint16_t __read_u16(const uint8_t *input)
{
	return ((uint16_t)input[0] << 8) | input[1];
}

static uint32_t __read_u32(const uint8_t *input)
{
	return ((uint32_t)input[0] << 24) | ((uint32_t)input[1] << 16) |
		((uint32_t)input[2] << 8) | input[3];
}

static void __drop_prefix(struct bridge_parser *parser, size_t length)
{
	if (length >= parser->used) {
		parser->used = 0;
		return;
	}

	parser->used -= length;
	memmove(parser->buffer, parser->buffer + length, parser->used);
}

uint16_t bridge_frame_crc16(const uint8_t *data, size_t length)
{
	uint16_t crc = 0xffff;
	size_t index;
	int bit;

	for (index = 0; index < length; index++) {
		crc ^= (uint16_t)data[index] << 8;
		for (bit = 0; bit < 8; bit++) {
			if ((crc & 0x8000) != 0) {
				crc = (crc << 1) ^ 0x1021;
			} else {
				crc <<= 1;
			}
		}
	}

	return crc;
}

void bridge_parser_init(struct bridge_parser *parser)
{
	memset(parser, 0, sizeof(*parser));
}

int bridge_frame_encode(uint8_t type, uint32_t board_id, uint32_t sequence, const uint8_t *payload, uint16_t length, uint8_t *output, size_t capacity)
{
	size_t total = BRIDGE_FRAME_OVERHEAD + length;
	uint16_t crc;

	if (length > BRIDGE_FRAME_MAX_PAYLOAD || capacity < total || output == NULL) {
		return -1;
	}
	if (length > 0 && payload == NULL) {
		return -1;
	}

	output[0] = BRIDGE_FRAME_MAGIC_0;
	output[1] = BRIDGE_FRAME_MAGIC_1;
	output[2] = BRIDGE_FRAME_VERSION;
	output[3] = type;
	__write_u32(output + 4, board_id);
	__write_u32(output + 8, sequence);
	__write_u16(output + 12, length);
	if (length > 0) {
		memcpy(output + BRIDGE_FRAME_HEADER_SIZE, payload, length);
	}

	crc = bridge_frame_crc16(output + 2, BRIDGE_FRAME_HEADER_SIZE - 2 + length);
	__write_u16(output + BRIDGE_FRAME_HEADER_SIZE + length, crc);
	return (int)total;
}

static int __parse_available(struct bridge_parser *parser, bridge_frame_handler handler, void *arg)
{
	struct bridge_frame frame;
	size_t magic = 0;
	size_t total;
	uint16_t length;
	uint16_t expected_crc;
	uint16_t received_crc;
	int ret;

	while (parser->used >= 2) {
		magic = 0;
		while (magic + 1 < parser->used) {
			if (parser->buffer[magic] == BRIDGE_FRAME_MAGIC_0 && parser->buffer[magic + 1] == BRIDGE_FRAME_MAGIC_1) {
				break;
			}
			magic++;
		}
		if (magic + 1 >= parser->used) {
			parser->used = parser->buffer[parser->used - 1] == BRIDGE_FRAME_MAGIC_0 ? 1 : 0;
			return 0;
		}
		if (magic > 0) {
			__drop_prefix(parser, magic);
		}
		if (parser->used < BRIDGE_FRAME_HEADER_SIZE) {
			return 0;
		}
		if (parser->buffer[2] != BRIDGE_FRAME_VERSION) {
			__drop_prefix(parser, 1);
			continue;
		}

		length = __read_u16(parser->buffer + 12);
		if (length > BRIDGE_FRAME_MAX_PAYLOAD) {
			__drop_prefix(parser, 1);
			continue;
		}
		total = BRIDGE_FRAME_OVERHEAD + length;
		if (parser->used < total) {
			return 0;
		}

		expected_crc = bridge_frame_crc16(parser->buffer + 2, BRIDGE_FRAME_HEADER_SIZE - 2 + length);
		received_crc = __read_u16(parser->buffer + BRIDGE_FRAME_HEADER_SIZE + length);
		if (expected_crc != received_crc) {
			__drop_prefix(parser, 1);
			continue;
		}

		frame.type = parser->buffer[3];
		frame.board_id = __read_u32(parser->buffer + 4);
		frame.sequence = __read_u32(parser->buffer + 8);
		frame.length = length;
		if (length > 0) {
			memcpy(frame.payload, parser->buffer + BRIDGE_FRAME_HEADER_SIZE, length);
		}
		ret = handler(&frame, arg);
		if (ret != 0) {
			return ret;
		}
		__drop_prefix(parser, total);
	}

	return 0;
}

int bridge_parser_feed(struct bridge_parser *parser, const uint8_t *data, size_t length, bridge_frame_handler handler, void *arg)
{
	size_t copy_size;
	int ret;

	if (parser == NULL || handler == NULL || (length > 0 && data == NULL)) {
		return -1;
	}

	while (length > 0) {
		if (parser->used == sizeof(parser->buffer)) {
			__drop_prefix(parser, 1);
		}
		copy_size = sizeof(parser->buffer) - parser->used;
		if (copy_size > length) {
			copy_size = length;
		}
		memcpy(parser->buffer + parser->used, data, copy_size);
		parser->used += copy_size;
		data += copy_size;
		length -= copy_size;

		ret = __parse_available(parser, handler, arg);
		if (ret != 0) {
			return ret;
		}
	}

	return 0;
}

int bridge_wifi_payload_encode(const char *ssid, const char *password, uint8_t *output, size_t capacity)
{
	size_t ssid_length;
	size_t password_length;

	if (ssid == NULL || password == NULL || output == NULL) {
		return -1;
	}
	ssid_length = strlen(ssid);
	password_length = strlen(password);
	if (ssid_length == 0 || ssid_length > 32 || password_length < 8 || password_length > 64 ||
		ssid_length + password_length + 2 > capacity) {
		return -1;
	}
	output[0] = (uint8_t)ssid_length;
	output[1] = (uint8_t)password_length;
	memcpy(output + 2, ssid, ssid_length);
	memcpy(output + 2 + ssid_length, password, password_length);
	return (int)(ssid_length + password_length + 2);
}

int bridge_wifi_payload_decode(const uint8_t *input, size_t length, char *ssid, size_t ssid_size, char *password, size_t password_size)
{
	size_t ssid_length;
	size_t password_length;

	if (input == NULL || ssid == NULL || password == NULL || length < 2) {
		return -1;
	}
	ssid_length = input[0];
	password_length = input[1];
	if (ssid_length == 0 || ssid_length > 32 || password_length < 8 || password_length > 64 ||
		ssid_length + password_length + 2 != length || ssid_length >= ssid_size || password_length >= password_size) {
		return -1;
	}
	memcpy(ssid, input + 2, ssid_length);
	ssid[ssid_length] = '\0';
	memcpy(password, input + 2 + ssid_length, password_length);
	password[password_length] = '\0';
	return 0;
}

void bridge_payload_write_u32(uint32_t value, uint8_t *output)
{
	__write_u32(output, value);
}

uint32_t bridge_payload_read_u32(const uint8_t *input)
{
	return __read_u32(input);
}
