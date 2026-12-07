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

#ifndef __APPS_EXAMPLES_UART_WIFI_BRIDGE_IO_H
#define __APPS_EXAMPLES_UART_WIFI_BRIDGE_IO_H

#include <stddef.h>
#include <stdint.h>

int bridge_open_uart(const char *path, int baud);
int bridge_set_uart_baud(int fd, int baud);
int bridge_uart_baud_is_supported(int baud);
int bridge_write_all(int fd, const uint8_t *data, size_t length);
int bridge_send_all(int fd, const uint8_t *data, size_t length);

#endif
